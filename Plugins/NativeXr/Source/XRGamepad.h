#pragma once

#include <napi/napi.h>

namespace Babylon::Plugins::Internal
{
    inline void SetXRGamepadConnected(Napi::Object& inputSource, bool connected)
    {
        if (inputSource.Has("gamepad"))
        {
            auto gamepad = inputSource.Get("gamepad");
            if (gamepad.IsObject())
            {
                gamepad.As<Napi::Object>().Set("connected", Napi::Boolean::New(inputSource.Env(), connected));
            }
        }
    }
}
