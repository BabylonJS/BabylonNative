#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>

#include "XRGamepad.h"

#include <array>
#include <chrono>
#include <future>
#include <memory>

TEST(NativeXrGamepad, ConnectedStateFollowsRetainedAndReplacementGamepads)
{
    auto result = std::make_shared<std::promise<std::array<bool, 4>>>();
    auto completion = result->get_future();
    Babylon::AppRuntime runtime{};

    runtime.Dispatch([result](Napi::Env env) {
        auto inputSource = Napi::Object::New(env);
        auto gamepad = Napi::Object::New(env);
        inputSource.Set("gamepad", gamepad);

        Babylon::Plugins::Internal::SetXRGamepadConnected(inputSource, true);
        const auto connectedWhileActive = gamepad.Get("connected").As<Napi::Boolean>().Value();

        Babylon::Plugins::Internal::SetXRGamepadConnected(inputSource, false);
        const auto connectedAfterRemoval = gamepad.Get("connected").As<Napi::Boolean>().Value();

        auto replacementInputSource = Napi::Object::New(env);
        auto replacementGamepad = Napi::Object::New(env);
        replacementInputSource.Set("gamepad", replacementGamepad);
        Babylon::Plugins::Internal::SetXRGamepadConnected(replacementInputSource, true);

        result->set_value({connectedWhileActive,
            connectedAfterRemoval,
            replacementGamepad.Get("connected").As<Napi::Boolean>().Value(),
            gamepad.Get("connected").As<Napi::Boolean>().Value()});
    });

    ASSERT_EQ(completion.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    const auto [connectedWhileActive, connectedAfterRemoval, replacementConnected, retainedConnected] = completion.get();
    EXPECT_TRUE(connectedWhileActive);
    EXPECT_FALSE(connectedAfterRemoval);
    EXPECT_TRUE(replacementConnected);
    EXPECT_FALSE(retainedConnected);
}
