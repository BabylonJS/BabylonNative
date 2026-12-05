#pragma once

#include <napi/napi.h>
#include <string>
#include <vector>

namespace Babylon::Plugins
{
    // XRSessionInit feature lists are Web IDL sequences, not array-like objects.
    inline std::vector<std::string> GetRequestedFeatures(const Napi::Object& sessionInit, const char* listName)
    {
        const auto list = sessionInit.Get(listName);
        if (list.IsUndefined())
        {
            return {};
        }

        const auto env = sessionInit.Env();
        const auto requireObject = [&](const Napi::Value& value) {
            if (!value.IsObject() && !value.IsFunction())
            {
                throw Napi::TypeError::New(env, std::string{"XRSessionInit."} + listName + " must be a sequence of strings");
            }
            return value.As<Napi::Object>();
        };
        const auto requireMethod = [&](const Napi::Value& value) {
            if (!value.IsFunction())
            {
                throw Napi::TypeError::New(env, std::string{"XRSessionInit."} + listName + " must be iterable");
            }
            return value.As<Napi::Function>();
        };
        const auto iterable = requireObject(list);
        // Some Node-API backends only handle string keys in napi_get_property.
        const auto reflect = env.Global().Get("Reflect").As<Napi::Object>();
        const auto method = requireMethod(reflect.Get("get").As<Napi::Function>().Call(reflect, { iterable, Napi::Symbol::WellKnown(env, "iterator") }));
        const auto iterator = requireObject(method.Call(iterable, {}));
        const auto next = requireMethod(iterator.Get("next"));

        std::vector<std::string> features{};
        for (;;)
        {
            Napi::HandleScope scope{env};
            const auto entry = requireObject(next.Call(iterator, {}));
            if (entry.Get("done").ToBoolean().Value())
            {
                return features;
            }
            const auto value = entry.Get("value");
            if (value.IsSymbol())
            {
                throw Napi::TypeError::New(env, std::string{"XRSessionInit."} + listName + " cannot contain a Symbol");
            }
            features.push_back(value.ToString().Utf8Value());
        }
    }
}
