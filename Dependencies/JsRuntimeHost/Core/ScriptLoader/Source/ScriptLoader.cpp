#include <Babylon/ScriptLoader.h>
#include <UrlLib/UrlLib.h>
#include <arcana/threading/task.h>
#include <arcana/tracing/trace_region.h>
#include <memory>
#include <sstream>
#include "Babylon/DebugTrace.h"

namespace Babylon
{
    namespace
    {
        std::string GetLoadError(const UrlLib::UrlRequest& request, const std::exception_ptr& sendError)
        {
            if (sendError)
            {
                try
                {
                    std::rethrow_exception(sendError);
                }
                catch (const std::exception& exception)
                {
                    return exception.what();
                }
                catch (...)
                {
                    return "unknown error";
                }
            }

            if (!request.ErrorString().empty())
            {
                return std::string{request.ErrorString()};
            }

            const auto statusCode = static_cast<int>(request.StatusCode());
            if (statusCode < 200 || statusCode > 299)
            {
                return "status " + std::to_string(statusCode);
            }

            return {};
        }
    }

    class ScriptLoader::Impl
    {
    public:
        Impl(DispatchFunctionT dispatchFunction)
            : m_dispatchFunction{dispatchFunction}
            , m_task{arcana::task_from_result<std::exception_ptr>()}
        {
        }

        void LoadScript(std::string url)
        {
            UrlLib::UrlRequest request;
            std::string traceName = (std::ostringstream{} << "Loading script at url " << url).str();
            DEBUG_TRACE("%s", traceName.c_str());
            arcana::trace_region requestRegion{traceName.c_str()};
            request.Open(UrlLib::UrlMethod::Get, url);
            request.ResponseType(UrlLib::UrlResponseType::String);
            auto sendError = std::make_shared<std::exception_ptr>();
            const auto requestTask = request.SendAsync().then(arcana::inline_scheduler, arcana::cancellation::none(), [requestRegion{std::move(requestRegion)}, sendError](const arcana::expected<void, std::exception_ptr>& result) {
                if (result.has_error())
                {
                    *sendError = result.error();
                }
            });
            m_task = arcana::when_all(m_task, requestTask).then(arcana::inline_scheduler, arcana::cancellation::none(), [dispatchFunction = m_dispatchFunction, request = std::move(request), url = std::move(url), sendError](auto) mutable {
                arcana::task_completion_source<void, std::exception_ptr> taskCompletionSource{};
                dispatchFunction([taskCompletionSource, request = std::move(request), url = std::move(url), sendError](Napi::Env env) mutable {
                    std::string traceName = (std::ostringstream{} << "Evaluating script at url " << url << " (LoadScript)").str();
                    DEBUG_TRACE("%s", traceName.c_str());
                    arcana::trace_region evalRegion{traceName.c_str()};
                    // Like a NUL in the source, a failed load stops the chain so later scripts that depend on this one don't run.
                    if (const auto loadError = GetLoadError(request, *sendError); !loadError.empty())
                    {
                        throw Napi::Error::New(env, "Failed to load script " + url + ": " + loadError);
                    }
                    const auto source = request.ResponseString();
                    if (source.find('\0') != std::string_view::npos)
                    {
                        throw Napi::TypeError::New(env, "Script source contains a NUL character: " + url);
                    }
                    Napi::Eval(env, source.data(), url.data());
                    taskCompletionSource.complete();
                });
                return taskCompletionSource.as_task();
            });
        }

        void Eval(std::string source, std::string url)
        {
            m_task = m_task.then(arcana::inline_scheduler, arcana::cancellation::none(),
                [dispatchFunction = m_dispatchFunction, source = std::move(source), url = std::move(url)](auto) mutable {
                    arcana::task_completion_source<void, std::exception_ptr> taskCompletionSource{};
                    dispatchFunction([taskCompletionSource, source = std::move(source), url = std::move(url)](Napi::Env env) mutable {
                        std::string traceName = (std::ostringstream{} << "Evaluating script at url " << url << " (Eval)").str();
                        arcana::trace_region evalRegion{traceName.c_str()};
                        if (source.find('\0') != std::string::npos)
                        {
                            throw Napi::TypeError::New(env, "Script source contains a NUL character: " + url);
                        }
                        Napi::Eval(env, source.data(), url.data());
                        taskCompletionSource.complete();
                    });
                    return taskCompletionSource.as_task();
                });
        }

        void Dispatch(std::function<void(Napi::Env)> callback)
        {
            m_task = m_task.then(arcana::inline_scheduler, arcana::cancellation::none(),
                [dispatchFunction = m_dispatchFunction, callback = std::move(callback)](auto) mutable {
                    arcana::task_completion_source<void, std::exception_ptr> taskCompletionSource{};
                    dispatchFunction([taskCompletionSource, callback = std::move(callback)](Napi::Env env) mutable {
                        callback(env);
                        taskCompletionSource.complete();
                    });
                    return taskCompletionSource.as_task();
                });
        }

    private:
        DispatchFunctionT m_dispatchFunction{};
        arcana::task<void, std::exception_ptr> m_task{};
    };

    ScriptLoader::ScriptLoader(DispatchFunctionT dispatchFunction)
        : m_impl{std::make_unique<ScriptLoader::Impl>(std::move(dispatchFunction))}
    {
    }

    ScriptLoader::~ScriptLoader()
    {
    }

    // Move semantics
    ScriptLoader::ScriptLoader(ScriptLoader&&) noexcept = default;
    ScriptLoader& ScriptLoader::operator=(ScriptLoader&&) noexcept = default;

    void ScriptLoader::LoadScript(std::string url)
    {
        m_impl->LoadScript(std::move(url));
    }

    void ScriptLoader::Eval(std::string source, std::string url)
    {
        m_impl->Eval(std::move(source), std::move(url));
    }

    void ScriptLoader::Dispatch(std::function<void BABYLON_API (Napi::Env)> callback)
    {
        m_impl->Dispatch(std::move(callback));
    }
}
