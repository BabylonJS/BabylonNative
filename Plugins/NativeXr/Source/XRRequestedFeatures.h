#pragma once

#include <napi/napi.h>
#include <string>
#include <vector>

namespace Babylon::Plugins
{
    // XRSessionInit feature lists are Web IDL sequences, not array-like objects.
    inline std::vector<std::string> GetRequestedFeatures(const Napi::Object& sessionInit, const char* listName)
    {
        const auto env = sessionInit.Env();
        // Read user-controlled properties through Reflect.get: some Node-API backends only handle
        // string keys in napi_get_property, and on JSI/V8Jsi 0.64.33 Napi::Object::Get calls
        // jsi::Object::getProperty directly which terminates on throwing getters via ToLocalChecked().
        const auto reflect = env.Global().Get("Reflect").As<Napi::Object>();
        const auto reflectGet = reflect.Get("get").As<Napi::Function>();
        const auto getProperty = [&](const Napi::Object& target, const Napi::Value& key) {
            return reflectGet.Call(reflect, { target, key });
        };

        const auto list = getProperty(sessionInit, Napi::String::New(env, listName));
        if (list.IsUndefined())
        {
            return {};
        }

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
        const auto method = requireMethod(getProperty(iterable, Napi::Symbol::WellKnown(env, "iterator")));
        const auto iterator = requireObject(method.Call(iterable, {}));
        const auto next = requireMethod(getProperty(iterator, Napi::String::New(env, "next")));

        const auto doneKey = Napi::String::New(env, "done");
        const auto valueKey = Napi::String::New(env, "value");
        const auto stringCtor = env.Global().Get("String").As<Napi::Function>();

        std::vector<std::string> features{};
        for (;;)
        {
            Napi::HandleScope scope{env};
            const auto entry = requireObject(next.Call(iterator, {}));
            if (getProperty(entry, doneKey).ToBoolean().Value())
            {
                return features;
            }
            const auto value = getProperty(entry, valueKey);
            if (value.IsSymbol())
            {
                throw Napi::TypeError::New(env, std::string{"XRSessionInit."} + listName + " cannot contain a Symbol");
            }
            if (value.IsString())
            {
                features.push_back(value.As<Napi::String>().Utf8Value());
            }
            else
            {
                features.push_back(stringCtor.Call(env.Undefined(), { value }).As<Napi::String>().Utf8Value());
            }
        }
    }

    struct XRRequestedSessionFeatures
    {
        Napi::Object FeatureObject{};
        std::vector<std::string> OptionalFeatures{};
        std::vector<std::string> RequiredFeatures{};
    };

    // Parses XRSessionInit (info[1]) for requestSession(). On failure, rejects deferred and returns false
    // so requestSession() returns a rejected Promise rather than throwing synchronously.
    inline bool TryParseRequestedFeaturesForSession(
        Napi::Env env,
        const Napi::Value& init,
        Napi::Promise::Deferred& deferred,
        XRRequestedSessionFeatures& out)
    {
        try
        {
            if (!init.IsNull() && !init.IsUndefined())
            {
                if (!init.IsObject() && !init.IsFunction())
                {
                    throw Napi::TypeError::New(env, "XRSessionInit must be an object");
                }
                out.FeatureObject = init.As<Napi::Object>();
                out.OptionalFeatures = GetRequestedFeatures(out.FeatureObject, "optionalFeatures");
                out.RequiredFeatures = GetRequestedFeatures(out.FeatureObject, "requiredFeatures");
            }
            return true;
        }
        catch (const Napi::Error& error)
        {
            deferred.Reject(error.Value());
            return false;
        }
    }
}
