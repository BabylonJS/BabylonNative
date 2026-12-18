#include <napi/env.h>
#include "js_native_api_chakra.h"
#include <jsrt.h>
#include <array>
#include <exception>
#include <memory>
#include <stdexcept>
#include <strsafe.h>

namespace
{
    std::array<napi_ref*, 10> CachedReferences(napi_env env)
    {
        auto& intrinsics{env->property_name_intrinsics};
        auto& wrappers{env->wrapper_intrinsics};
        return {&intrinsics.object_constructor, &intrinsics.own_names,
                &intrinsics.own_descriptor, &intrinsics.prototype,
                &env->has_own_property_reference, &wrappers.weak_map,
                &wrappers.weak_map_has, &wrappers.weak_map_set,
                &wrappers.weak_map_get, &wrappers.weak_map_delete};
    }

    void ThrowIfFailed(JsErrorCode errorCode)
    {
        if (errorCode != JsErrorCode::JsNoError)
        {
            throw std::exception();
        }
    }

    napi_status ReleaseCachedReferences(napi_env env)
    {
        napi_status firstError{napi_ok};
        for (napi_ref* ref : CachedReferences(env))
        {
            if (*ref != nullptr)
            {
                const napi_status status{napi_delete_reference(env, *ref)};
                if (status == napi_ok)
                {
                    *ref = nullptr;
                }
                else if (firstError == napi_ok)
                {
                    firstError = status;
                }
            }
        }
        return firstError;
    }
}

namespace Napi
{
    Env Attach()
    {
        auto env_ptr{std::make_unique<napi_env__>()};
        try
        {
            JsValueRef global;
            ThrowIfFailed(JsGetGlobalObject(&global));
            JsPropertyIdRef propertyId;
            ThrowIfFailed(JsGetPropertyIdFromName(L"Object", &propertyId));
            JsValueRef object;
            ThrowIfFailed(JsGetProperty(global, propertyId, &object));
            JsValueRef prototype;
            ThrowIfFailed(JsGetPrototype(object, &prototype));
            ThrowIfFailed(JsGetPropertyIdFromName(L"hasOwnProperty", &propertyId));
            ThrowIfFailed(JsGetProperty(prototype, propertyId, &env_ptr->has_own_property_function));
            if (napi_create_reference(env_ptr.get(), reinterpret_cast<napi_value>(env_ptr->has_own_property_function), 1, &env_ptr->has_own_property_reference) != napi_ok)
            {
                throw std::runtime_error{"Napi::Attach: failed to retain hasOwnProperty"};
            }
            if (napi_shared::CapturePropertyNameIntrinsics(env_ptr.get(), env_ptr->property_name_intrinsics) != napi_ok)
            {
                throw std::runtime_error{"Napi::Attach: failed to capture property-name intrinsics"};
            }

            JsContextRef context;
            JsRuntimeHandle runtime;
            ThrowIfFailed(JsGetCurrentContext(&context));
            ThrowIfFailed(JsGetRuntime(context, &runtime));
            ThrowIfFailed(JsCreateContext(runtime, &env_ptr->intrinsic_context));
            ThrowIfFailed(JsAddRef(env_ptr->intrinsic_context, nullptr));
            ThrowIfFailed(JsSetCurrentContext(env_ptr->intrinsic_context));
            const napi_status wrapperStatus{
                napi_shared::CaptureWeakMapIntrinsics(env_ptr.get(), env_ptr->wrapper_intrinsics)};
            ThrowIfFailed(JsSetCurrentContext(context));
            if (wrapperStatus != napi_ok)
            {
                throw std::runtime_error{"Napi::Attach: failed to capture wrapper intrinsics"};
            }

            return {env_ptr.release()};
        }
        catch (...)
        {
            if (env_ptr->intrinsic_context != JS_INVALID_REFERENCE)
            {
                JsRelease(env_ptr->intrinsic_context, nullptr);
            }
            if (ReleaseCachedReferences(env_ptr.get()) != napi_ok)
            {
                std::throw_with_nested(std::runtime_error{"Napi::Attach: failed to release cached references"});
            }
            throw;
        }
    }

    void Detach(Env env)
    {
        napi_env env_ptr{env};
        for (napi_ref* ref : CachedReferences(env_ptr))
        {
            if (*ref != nullptr)
            {
                napi_chakra_internal::DiscardReferenceAfterRuntimeDisposal(*ref);
                *ref = nullptr;
            }
        }
        delete env_ptr;
    }
}
