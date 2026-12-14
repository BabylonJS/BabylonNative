#include <napi/env.h>
#include <napi/js_native_api_types.h>
#include "js_native_api_javascriptcore.h"
#include <memory>
#include <stdexcept>

namespace
{
    struct ContextScope
    {
        napi_env env;
        JSGlobalContextRef previous;

        ContextScope(napi_env env, JSGlobalContextRef context)
            : env{env}, previous{env->context}
        {
            env->context = context;
        }

        ~ContextScope()
        {
            env->context = previous;
        }
    };
}

namespace Napi
{
    Napi::Env Attach(JSGlobalContextRef context)
    {
        // On any throw below, env_ptr's destructor releases what was acquired.
        auto env_ptr{std::make_unique<napi_env__>(context)};
        env_ptr->intrinsic_context = JSGlobalContextCreateInGroup(JSContextGetGroup(context), nullptr);
        if (!env_ptr->intrinsic_context)
        {
            throw std::runtime_error{"Napi::Attach: failed to create the intrinsic context"};
        }
        napi_status typeTagStatus{};
        {
            ContextScope scope{env_ptr.get(), env_ptr->intrinsic_context};
            env_ptr->init_own_property_descriptor_function();
            typeTagStatus = napi_shared::CaptureWeakMapIntrinsics(env_ptr.get(), env_ptr->type_tag_intrinsics);
        }
        if (typeTagStatus != napi_ok)
        {
            throw std::runtime_error{"Napi::Attach: failed to capture type-tag intrinsics"};
        }
        if (napi_shared::CapturePropertyNameIntrinsics(env_ptr.get(), env_ptr->property_name_intrinsics) != napi_ok)
        {
            napi_shared::ReleaseWeakMapIntrinsics(env_ptr.get(), env_ptr->type_tag_intrinsics);
            throw std::runtime_error{"Napi::Attach: failed to capture property-name intrinsics"};
        }
        return {env_ptr.release()};
    }

    void Detach(Napi::Env env)
    {
        napi_env env_ptr{env};
        napi_status typeTagStatus{napi_ok};
        typeTagStatus = napi_shared::ReleaseWeakMapIntrinsics(env_ptr, env_ptr->type_tag_intrinsics);
        const napi_status propertyNameStatus{
            napi_shared::ReleasePropertyNameIntrinsics(env_ptr, env_ptr->property_name_intrinsics)};
        if (typeTagStatus != napi_ok || propertyNameStatus != napi_ok)
        {
            throw std::runtime_error{"Napi::Detach: failed to release Node-API intrinsics"};
        }
        delete env_ptr;
    }

    JSGlobalContextRef GetContext(Napi::Env env)
    {
        napi_env env_ptr{env};
        return env_ptr->context;
    }
}
