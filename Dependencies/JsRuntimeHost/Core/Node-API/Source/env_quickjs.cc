#include <napi/env.h>
#include "js_native_api_quickjs.h"
#include <memory>
#include <stdexcept>
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#endif
#include <quickjs.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace
{
    // Frees the values Attach creates while capturing intrinsics, including on
    // the paths that throw; captured intrinsics keep their own references.
    struct AttachHandleScope
    {
        napi_env env;
        napi_handle_scope scope{};

        explicit AttachHandleScope(napi_env env)
            : env{env}
        {
            napi_open_handle_scope(env, &scope);
        }

        ~AttachHandleScope()
        {
            Close();
        }

        void Close()
        {
            if (scope != nullptr)
            {
                napi_close_handle_scope(env, scope);
                scope = nullptr;
            }
        }
    };
}

namespace Napi
{
    Env Attach(JSContext* context)
    {
        auto env_ptr{std::make_unique<napi_env__>()};
        env_ptr->context = context;
        env_ptr->current_context = env_ptr->context;
        AttachHandleScope handleScope{env_ptr.get()};

        // Cache Object.prototype.hasOwnProperty for napi_has_own_property's
        // fast path. These lookups are fundamental to any valid context, so a
        // failure here signals a broken context: throw rather than silently
        // leaving has_own_property_function undefined (matching how the other
        // engines fail Attach loudly).
        JSValue global = JS_GetGlobalObject(context);
        JSValue object = JS_GetPropertyStr(context, global, "Object");
        JS_FreeValue(context, global);
        if (JS_IsException(object) || !JS_IsObject(object))
        {
            JS_FreeValue(context, object);
            throw std::runtime_error{"Napi::Attach: failed to resolve the global 'Object' constructor"};
        }

        // Use the constructor's "prototype" property to get Object.prototype.
        // JS_GetPrototype(object) would return the Object *constructor's*
        // [[Prototype]] (Function.prototype), from which hasOwnProperty is only
        // reachable by inheritance - correct by luck, but not by intent.
        JSValue prototype = JS_GetPropertyStr(context, object, "prototype");
        JS_FreeValue(context, object);
        if (JS_IsException(prototype) || !JS_IsObject(prototype))
        {
            JS_FreeValue(context, prototype);
            throw std::runtime_error{"Napi::Attach: failed to resolve Object.prototype"};
        }

        JSValue hasOwnProperty = JS_GetPropertyStr(context, prototype, "hasOwnProperty");
        JS_FreeValue(context, prototype);
        if (JS_IsException(hasOwnProperty) || !JS_IsFunction(context, hasOwnProperty))
        {
            JS_FreeValue(context, hasOwnProperty);
            throw std::runtime_error{"Napi::Attach: failed to resolve Object.prototype.hasOwnProperty"};
        }

        env_ptr->has_own_property_function = hasOwnProperty;
        if (napi_shared::CapturePropertyNameIntrinsics(env_ptr.get(), env_ptr->property_name_intrinsics) != napi_ok)
        {
            JS_FreeValue(context, hasOwnProperty);
            throw std::runtime_error{"Napi::Attach: failed to capture property-name intrinsics"};
        }
        env_ptr->intrinsic_context = JS_NewContext(JS_GetRuntime(context));
        if (env_ptr->intrinsic_context == nullptr)
        {
            napi_shared::ReleasePropertyNameIntrinsics(env_ptr.get(), env_ptr->property_name_intrinsics);
            JS_FreeValue(context, hasOwnProperty);
            throw std::runtime_error{"Napi::Attach: failed to create the intrinsic context"};
        }
        napi_status typeTagStatus{};
        napi_status wrapperStatus{};
        env_ptr->context = env_ptr->intrinsic_context;
        env_ptr->current_context = env_ptr->intrinsic_context;
        typeTagStatus = napi_shared::CaptureWeakMapIntrinsics(env_ptr.get(), env_ptr->type_tag_intrinsics);
        if (typeTagStatus == napi_ok)
        {
            wrapperStatus = napi_shared::CaptureWeakMapIntrinsics(env_ptr.get(), env_ptr->wrapper_intrinsics);
            if (wrapperStatus != napi_ok)
            {
                napi_shared::ReleaseWeakMapIntrinsics(env_ptr.get(), env_ptr->type_tag_intrinsics);
            }
        }
        env_ptr->context = context;
        env_ptr->current_context = context;
        if (typeTagStatus != napi_ok || wrapperStatus != napi_ok)
        {
            handleScope.Close();
            JS_FreeContext(env_ptr->intrinsic_context);
            napi_shared::ReleasePropertyNameIntrinsics(env_ptr.get(), env_ptr->property_name_intrinsics);
            JS_FreeValue(context, hasOwnProperty);
            throw std::runtime_error{"Napi::Attach: failed to capture WeakMap intrinsics"};
        }

        return {env_ptr.release()};
    }

    void Detach(Env env)
    {
        napi_env env_ptr{env};
        if (env_ptr)
        {
            napi_status typeTagStatus{napi_ok};
            napi_status wrapperStatus{napi_ok};
            typeTagStatus = napi_shared::ReleaseWeakMapIntrinsics(env_ptr, env_ptr->type_tag_intrinsics);
            wrapperStatus = napi_shared::ReleaseWeakMapIntrinsics(env_ptr, env_ptr->wrapper_intrinsics);
            const napi_status propertyNameStatus{
                napi_shared::ReleasePropertyNameIntrinsics(env_ptr, env_ptr->property_name_intrinsics)};
            if (typeTagStatus != napi_ok || wrapperStatus != napi_ok || propertyNameStatus != napi_ok)
            {
                throw std::runtime_error{"Napi::Detach: failed to release Node-API intrinsics"};
            }
            // Release every strong napi_ref still outstanding. This mirrors
            // the V8 impl (napi_env__::DeleteMe) and is essential on QuickJS:
            // any surviving strong ref pins a JS value from outside the GC
            // graph, which prevents the teardown cascade in JS_FreeContext
            // from running and triggers list_empty(gc_obj_list) assert in
            // JS_FreeRuntime.
            //
            // Freeing a value can synchronously run a napi_wrap finalizer
            // whose C++ destructor releases *other* embedded napi_refs (e.g.
            // an AbortController destroying its AbortSignal ObjectReference).
            // Those nested napi_delete_reference calls must not perform a real
            // JS_FreeValue - otherwise a value can be freed twice - and must
            // not mutate refs_list while we iterate it. So we first neutralize
            // every ref (count/value zeroed, list cleared) and only then free
            // the snapshotted values. Any finalizer-driven
            // napi_delete_reference then sees count == 0 and is a safe no-op.
            std::vector<JSValue> strongValues;
            strongValues.reserve(env_ptr->refs_list.size());
            for (void* p : env_ptr->refs_list)
            {
                auto* info = reinterpret_cast<RefInfo*>(p);
                if (info->count > 0)
                {
                    strongValues.push_back(info->value);
                }
                info->count = 0;
                info->value = JS_UNDEFINED;
            }
            env_ptr->refs_list.clear();
            env_ptr->detached = true;

            for (JSValue value : strongValues)
            {
                JS_FreeValue(env_ptr->context, value);
            }

            if (!JS_IsUndefined(env_ptr->has_own_property_function))
            {
                JS_FreeValue(env_ptr->context, env_ptr->has_own_property_function);
                env_ptr->has_own_property_function = JS_UNDEFINED;
            }

            // Free all remaining JSValues in the handle scope stack
            for (auto& ptr : env_ptr->handle_scope_stack)
            {
                JS_FreeValue(env_ptr->context, *ptr);
            }
            env_ptr->handle_scope_stack.clear();

            // Handles escaped from scopes that were never closed are held aside
            // rather than on the stack, so free them here too.
            for (auto& entry : env_ptr->escapable_scopes)
            {
                if (entry.second.escaped)
                {
                    JS_FreeValue(env_ptr->context, *entry.second.escaped);
                }
            }
            env_ptr->escapable_scopes.clear();

            // Run the cycle collector so napi_wrap finalizers (which
            // destroy C++ wrapper objects and release any embedded
            // napi_refs) get a chance to execute while the env is still
            // valid. A second pass picks up anything unpinned by the
            // first pass's finalizers.
            JSRuntime* rt = JS_GetRuntime(env_ptr->context);
            JS_RunGC(rt);
            JS_RunGC(rt);

            JS_FreeContext(env_ptr->intrinsic_context);
            env_ptr->intrinsic_context = nullptr;

            // Drop the initial owner reference taken in Attach. If every
            // ExternalData finalizer already ran during the GC passes above,
            // this deletes the env now. If some are deferred to the engine's
            // JS_FreeContext/JS_FreeRuntime teardown cascade (the common case),
            // each still holds a count, so the env survives until the last such
            // finalizer completes and drops the final count - deleting the env
            // exactly once, after its last use, with no leak.
            //
            // NOTE: env_ptr must not be touched after this point; it may have
            // already been deleted.
            env_ptr->Unref();
        }
    }

    JSContext* GetContext(Env env)
    {
        napi_env env_ptr{env};
        return env_ptr->context;
    }
}
