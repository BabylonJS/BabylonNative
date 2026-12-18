#include <Babylon/Plugins/NativeEncoding.h>
#include <Babylon/JsRuntime.h>
#include <Babylon/JsRuntimeScheduler.h>
#include <Babylon/Graphics/DeviceContext.h>

#include <napi/napi.h>

#include <bimg/encode.h>
#include <bx/readerwriter.h>

#include <arcana/threading/task.h>
#include <arcana/threading/task_schedulers.h>

#include <exception>

namespace Babylon::Plugins
{
    namespace
    {
        std::shared_ptr<std::vector<std::byte>> EncodePNG(const std::vector<std::byte>& pixelData, uint32_t width, uint32_t height, bool invertY)
        {
            auto memoryBlock{bx::MemoryBlock(&Graphics::DeviceContext::GetDefaultAllocator())};
            auto writer{bx::MemoryWriter(&memoryBlock)};
            auto err{bx::Error()};

            bimg::imageWritePng(&writer, width, height, width * 4, pixelData.data(), bimg::TextureFormat::RGBA8, !invertY, &err);

            auto byteLength{memoryBlock.getSize()};

            if (!err.isOk())
            {
                throw std::runtime_error("Failed to encode PNG image: " + std::string(err.getMessage().getCPtr()));
            }

            if (byteLength == 0)
            {
                throw std::runtime_error("Failed to encode PNG image: output is empty");
            }

            auto result{std::make_shared<std::vector<std::byte>>(byteLength)};
            std::memcpy(result->data(), memoryBlock.more(0), byteLength);

            return result;
        }

        Napi::Value EncodeImageAsync(const Napi::CallbackInfo& info)
        {
            auto buffer{info[0].As<Napi::TypedArray>()}; // ArrayBufferView
            auto width{info[1].As<Napi::Number>().Uint32Value()};
            auto height{info[2].As<Napi::Number>().Uint32Value()};
            auto mimeType{info.Length() > 3 && !info[3].IsUndefined() ? info[3].As<Napi::String>().Utf8Value() : "image/png"};
            auto invertY{info.Length() > 4 && !info[4].IsUndefined() ? info[4].As<Napi::Boolean>().Value() : false};

            auto env{info.Env()};
            auto deferred{Napi::Promise::Deferred::New(env)};

            if (buffer.ByteLength() != width * height * 4)
            {
                deferred.Reject(Napi::Error::New(env, "Buffer byte length does not match RGBA8 format (4 bytes per pixel) of provided dimensions.").Value());
                return deferred.Promise();
            }

            JsRuntimeScheduler runtimeScheduler{JsRuntime::GetFromJavaScript(env)};
            auto start = static_cast<std::byte*>(buffer.ArrayBuffer().Data()) + buffer.ByteOffset();
            auto pixelData{std::vector<std::byte>(start, start + buffer.ByteLength())};
            struct JavaScriptState final
            {
                Napi::Promise::Deferred Deferred;
                Napi::Env Env;
            };
            auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{deferred, env})};

            arcana::make_task(arcana::threadpool_scheduler, arcana::cancellation_source::none(),
                [pixelData{std::move(pixelData)}, width, height, invertY]() {
                    return EncodePNG(pixelData, width, height, invertY);
                })
                .then(arcana::inline_scheduler, arcana::cancellation_source::none(),
                    [runtimeScheduler{std::move(runtimeScheduler)}, jsState{std::move(jsState)}](arcana::expected<std::shared_ptr<std::vector<std::byte>>, std::exception_ptr> result) mutable {
                        runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [result{std::move(result)}](JavaScriptState& jsState) mutable {
                            if (result.has_error())
                            {
                                jsState.Deferred.Reject(Napi::Error::New(jsState.Env, result.error()).Value());
                                return;
                            }

                            try
                            {
                                auto& imageData = result.value();
                                auto arrayBuffer{Napi::ArrayBuffer::New(jsState.Env, imageData->data(), imageData->size(), [imageData](Napi::Env, void*) {})};

                                auto blobCtor = jsState.Env.Global().Get("Blob").As<Napi::Function>();
                                auto blobParts = Napi::Array::New(jsState.Env, 1);
                                blobParts.Set(uint32_t{0}, arrayBuffer);

                                auto options = Napi::Object::New(jsState.Env);
                                options.Set("type", Napi::String::New(jsState.Env, "image/png"));

                                auto blob = blobCtor.New({blobParts, options});

                                jsState.Deferred.Resolve(blob);
                            }
                            catch (...)
                            {
                                jsState.Deferred.Reject(Napi::Error::New(jsState.Env, std::current_exception()).Value());
                            }
                        });
                    });

            return deferred.Promise();
        }
    }
}

namespace Babylon::Plugins::NativeEncoding
{
    void BABYLON_API Initialize(Napi::Env env)
    {
        auto native{JsRuntime::NativeObject::GetFromJavaScript(env)};
        native.Set("EncodeImageAsync", Napi::Function::New(env, EncodeImageAsync, "EncodeImageAsync"));
    }
}