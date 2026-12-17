#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Plugins/NativeEngine.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <future>

extern Babylon::Graphics::Configuration g_deviceConfig;

TEST(NativeEngineCommands, InlineSubmitFlushesOnlyWhenCommandsMayBePending)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    std::promise<std::array<uint32_t, 4>> completed;
    auto future = completed.get_future();
    {
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                device.AddToJavaScript(env);
                Babylon::Plugins::NativeEngine::Initialize(env);
                auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
                auto scope = context.AcquireFrameCompletionScope();
                const auto engineConstructor = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>();
                const auto engine = engineConstructor.New({});
                uint32_t flushCount{};
                const auto flush = Napi::Function::New(env, [&flushCount](const Napi::CallbackInfo&) {
                    ++flushCount;
                });
                const auto stream = env.Global().Get("_native").As<Napi::Object>().Get("NativeDataStream").As<Napi::Function>().New({flush});
                const auto commandStream = Napi::Object::New(env);
                commandStream.Set("_position", 0);
                commandStream.Set("_nativeDataStream", stream);
                engine.Get("setCommandDataStream").As<Napi::Function>().Call(engine, {commandStream});

                const auto data = Napi::Float32Array::New(env, 3);
                const auto buffer = engine.Get("createVertexBuffer").As<Napi::Function>().Call(engine, {data.ArrayBuffer(), Napi::Number::New(env, 0), Napi::Number::New(env, static_cast<double>(data.ByteLength())), Napi::Boolean::New(env, true)});
                const auto update = engine.Get("updateDynamicVertexBuffer").As<Napi::Function>();
                update.Call(engine, {buffer, data.ArrayBuffer(), Napi::Number::New(env, 0), Napi::Number::New(env, static_cast<double>(data.ByteLength()))});
                const uint32_t emptyFlushes = flushCount;

                commandStream.Set("_position", 1);
                update.Call(engine, {buffer, data.ArrayBuffer(), Napi::Number::New(env, 0), Napi::Number::New(env, static_cast<double>(data.ByteLength()))});
                const uint32_t pendingFlushes = flushCount;

                commandStream.Set("_position", 0);
                const auto command = engineConstructor.Get("COMMAND_SETSTATE").As<Napi::Uint32Array>();
                auto words = Napi::Uint32Array::New(env, command.ElementLength() + 5);
                std::copy(command.Data(), command.Data() + command.ElementLength(), words.Data());
                stream.Get("writeBuffer").As<Napi::Function>().Call(stream, {words.ArrayBuffer(), Napi::Number::New(env, static_cast<double>(words.ElementLength()))});
                update.Call(engine, {buffer, data.ArrayBuffer(), Napi::Number::New(env, 0), Napi::Number::New(env, static_cast<double>(data.ByteLength()))});
                const uint32_t bufferedFlushes = flushCount;

                commandStream.Delete("_position");
                update.Call(engine, {buffer, data.ArrayBuffer(), Napi::Number::New(env, 0), Napi::Number::New(env, static_cast<double>(data.ByteLength()))});
                completed.set_value({emptyFlushes, pendingFlushes, bufferedFlushes, flushCount});
            }
            catch (...)
            {
                completed.set_exception(std::current_exception());
            }
        });

        while (future.wait_for(std::chrono::milliseconds{1}) != std::future_status::ready)
        {
            device.FinishRenderingCurrentFrame();
            device.StartRenderingCurrentFrame();
        }
        ASSERT_NO_THROW({
            const auto flushCounts = future.get();
            EXPECT_EQ(flushCounts, (std::array<uint32_t, 4>{0, 1, 2, 3}));
        });
    }
    device.FinishRenderingCurrentFrame();
}
