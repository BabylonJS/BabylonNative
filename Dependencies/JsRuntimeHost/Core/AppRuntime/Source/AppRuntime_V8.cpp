#include "AppRuntime.h"
#include "AppRuntime_PromiseRejection.h"
#include "V8Platform.h"
#include <napi/env.h>
#include "js_native_api_v8.h"

#include <libplatform/libplatform.h>

#ifdef ENABLE_V8_INSPECTOR
#include <V8InspectorAgent.h>
#endif

#include <memory>
#include <optional>
#include <stdexcept>

namespace Babylon
{
    namespace
    {
        struct RuntimeNapiEnv final : napi_env__
        {
            RuntimeNapiEnv(v8::Local<v8::Context> context, AppRuntime& runtime)
                : napi_env__{context, NAPI_VERSION}
                , m_runtime{runtime}
            {
            }

            void EnqueueFinalizer(v8impl::RefTracker* finalizer) override
            {
                napi_env__::EnqueueFinalizer(finalizer);
                if (!m_finalizationScheduled && !m_destructing)
                {
                    m_finalizationScheduled = true;
                    m_runtime.Dispatch([this](Napi::Env) {
                        m_finalizationScheduled = false;
                        DrainFinalizerQueue();
                    });
                }
            }

            void DeleteMe() override
            {
                m_destructing = true;
                DrainFinalizerQueue();
                napi_env__::DeleteMe();
            }

        private:
            void DrainFinalizerQueue()
            {
                // Finalizers can enqueue or delete other finalizers.
                while (!pending_finalizers.empty())
                {
                    auto* finalizer = *pending_finalizers.begin();
                    pending_finalizers.erase(finalizer);
                    finalizer->Finalize();
                }
            }

            AppRuntime& m_runtime;
            bool m_finalizationScheduled = false;
            bool m_destructing = false;
        };

        class Module final
        {
        public:
            Module(const char* executablePath)
            {
                v8::V8::InitializeICUDefaultLocation(executablePath);
                v8::V8::InitializeExternalStartupData(executablePath);
                m_platform = std::make_unique<Internal::V8Platform>(v8::platform::NewDefaultPlatform());
                v8::V8::InitializePlatform(m_platform.get());
                v8::V8::Initialize();
            }

            ~Module()
            {
                v8::V8::Dispose();
                v8::V8::DisposePlatform();
            }

            static void Initialize(const char* executablePath)
            {
                if (s_module == nullptr)
                {
                    s_module = std::make_unique<Module>(executablePath);
                }
            }

            static Module& Instance()
            {
                if (!s_module)
                {
                    throw std::runtime_error{"Module not available"};
                }

                return *s_module;
            }

            Internal::V8Platform& Platform()
            {
                return *m_platform;
            }

        private:
            std::unique_ptr<Internal::V8Platform> m_platform;

            static std::unique_ptr<Module> s_module;
        };

        std::unique_ptr<Module> Module::s_module;

        class V8Rejection final
        {
        public:
            V8Rejection(v8::Isolate* isolate, v8::Local<v8::Promise> promise, v8::Local<v8::Value> reason)
                : m_isolate{isolate}
                , m_promise{isolate, promise}
                , m_reason{isolate, reason}
            {
            }

            napi_value Promise() const
            {
                return v8impl::JsValueFromV8LocalValue(m_promise.Get(m_isolate));
            }

            napi_value Reason() const
            {
                return v8impl::JsValueFromV8LocalValue(m_reason.Get(m_isolate));
            }

        private:
            v8::Isolate* m_isolate;
            v8::Global<v8::Promise> m_promise;
            v8::Global<v8::Value> m_reason;
        };

        using V8RejectionTracker = Internal::PromiseRejectionTracker<V8Rejection>;

        // V8's callback has no user data. Each AppRuntime runs its isolate on its own thread, and V8
        // calls back on that thread.
        thread_local V8RejectionTracker* t_rejectionTracker{};

        void OnPromiseReject(v8::PromiseRejectMessage message)
        {
            v8::Isolate* isolate{v8::Isolate::GetCurrent()};
            v8::HandleScope scope{isolate};
            const v8::Local<v8::Promise> promise{message.GetPromise()};

            switch (message.GetEvent())
            {
                case v8::kPromiseRejectWithNoHandler:
                {
                    t_rejectionTracker->Add({isolate, promise, message.GetValue()});
                    break;
                }
                case v8::kPromiseHandlerAddedAfterReject:
                {
                    t_rejectionTracker->Remove([promise](const V8Rejection& rejection) {
                        return v8impl::V8LocalValueFromJsValue(rejection.Promise()) == promise;
                    });
                    break;
                }
                default:
                {
                    // Settling an already settled promise again doesn't make it unhandled.
                    break;
                }
            }
        }
    }

    void AppRuntime::RunEnvironmentTier(const char* executablePath)
    {
        Module::Initialize(executablePath);
        auto& platform = Module::Instance().Platform();

        v8::Isolate::CreateParams create_params;
        create_params.array_buffer_allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator();
        v8::Isolate* isolate = v8::Isolate::Allocate();
        // Initialization can post foreground work, so register before it starts.
        platform.RegisterHost(isolate, *this, GetDelayedTaskScheduler());
        v8::Isolate::Initialize(isolate, create_params);

        {
            v8::Isolate::Scope isolate_scope{isolate};
            v8::HandleScope isolate_handle_scope{isolate};
            v8::Local<v8::Context> context = v8::Context::New(isolate);
            v8::Context::Scope context_scope{context};

            Napi::Env env{new RuntimeNapiEnv{context, *this}};

            std::optional<V8RejectionTracker> rejectionTracker{};
            rejectionTracker.emplace(*this, [this](Napi::Value promise, Napi::Value reason) {
                OnUnhandledRejection(promise, reason);
            });
            t_rejectionTracker = &rejectionTracker.value();
            isolate->SetPromiseRejectCallback(OnPromiseReject);

#ifdef ENABLE_V8_INSPECTOR
            std::optional<V8InspectorAgent> agent;
            if (m_options.EnableDebugger)
            {
                agent.emplace(platform, isolate, context, "JsRuntimeHost");
                agent->Start(5643, "JsRuntimeHost");

                if (m_options.WaitForDebugger)
                {
                    agent->WaitForDebugger();
                }
            }
#endif

            Run(env);

#ifdef ENABLE_V8_INSPECTOR
            if (agent.has_value())
            {
                agent->Stop();
            }
#endif

            isolate->SetPromiseRejectCallback(nullptr);
            t_rejectionTracker = nullptr;
            rejectionTracker.reset();

            Napi::Detach(env);
        }

        // todo : GetArrayBufferAllocator not available?
        // delete isolate->GetArrayBufferAllocator();
        isolate->Dispose();
    }

    bool AppRuntime::SupportsUnhandledRejectionTracking()
    {
        return true;
    }

    void AppRuntime::ShutdownEnvironment(Napi::Env)
    {
        Module::Instance().Platform().UnregisterHost(v8::Isolate::GetCurrent());
    }

    void AppRuntime::DrainMicrotasks(Napi::Env)
    {
        // V8 auto-drains microtasks. Foreground tasks run on AppRuntime's dispatcher.
    }

    void AppRuntime::RunDispatchLoop()
    {
        RunDispatcher();
    }
}
