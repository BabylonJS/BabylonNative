#pragma once

#include <napi/js_native_api.h>
#include <napi/js_native_api_types.h>
#include "js_native_api_shared.h"
#include <JavaScriptCore/JavaScript.h>
#include <memory>
#include <unordered_map>
#include <list>
#include <thread>
#include <cassert>
#include <map>

struct napi_reference_tracking_state {
  std::unordered_map<napi_value, std::uintptr_t> active_ref_values{};
};

struct napi_env__ {
  JSGlobalContextRef context{};
  JSGlobalContextRef intrinsic_context{};
  JSValueRef last_exception{};
  napi_extended_error_info last_error{nullptr, nullptr, 0, napi_ok};
  napi_shared::PropertyNameIntrinsics property_name_intrinsics{};
  napi_shared::WeakMapIntrinsics type_tag_intrinsics{};
  std::shared_ptr<napi_reference_tracking_state> reference_tracking_state{std::make_shared<napi_reference_tracking_state>()};
  std::list<napi_ref> strong_refs{};

  JSValueRef constructor_info_symbol{};
  JSValueRef function_info_symbol{};
  JSValueRef reference_info_symbol{};
  JSValueRef wrapper_info_symbol{};
  JSObjectRef function_prototype_call{};
  JSObjectRef to_number_function{};
  JSObjectRef own_property_descriptor_function{};

  // Escapable scope bookkeeping: token -> whether that scope has escaped. Values
  // are rooted by the engine rather than by a scope here, so this exists only to
  // honour the one-escape-per-scope rule and to reject tokens that are not open.
  // The token is a monotonic counter, never an index into anything, so two scopes
  // can never share one.
  size_t next_escapable_scope_token{0};
  std::map<size_t, bool> open_escapable_scopes{};

  const std::thread::id thread_id{std::this_thread::get_id()};

  napi_env__(JSGlobalContextRef context) : context{context} {
    napi_envs[context] = this;
    JSGlobalContextRetain(context);
    init_symbol(constructor_info_symbol, "BabylonNative_ConstructorInfo");
    init_symbol(function_info_symbol, "BabylonNative_FunctionInfo");
    init_symbol(reference_info_symbol, "BabylonNative_ReferenceInfo");
    init_symbol(wrapper_info_symbol, "BabylonNative_WrapperInfo");
    init_function_prototype_call();
    init_to_number_function();
    type_tag_intrinsics.call = &call_intrinsic;
  }

  ~napi_env__() {
    deinit_refs();
    deinit_symbol(to_number_function);
    deinit_symbol(function_prototype_call);
    deinit_symbol(wrapper_info_symbol);
    deinit_symbol(reference_info_symbol);
    deinit_symbol(function_info_symbol);
    deinit_symbol(constructor_info_symbol);
    deinit_symbol(own_property_descriptor_function);
    if (intrinsic_context) {
      JSGlobalContextRelease(intrinsic_context);
    }
    JSGlobalContextRelease(context);
    napi_envs.erase(context);
  }

  static napi_env get(JSGlobalContextRef context) {
    auto it = napi_envs.find(context);
    if (it != napi_envs.end()) {
      return it->second;
    } else {
      return nullptr;
    }
  }

  static napi_status call_intrinsic(napi_env env, napi_value recv, napi_value func,
                                    size_t argc, const napi_value* argv, napi_value* result);

  // Called by Napi::Attach with `context` switched to intrinsic_context, so
  // reference lookups never pass an object to a function script can replace.
  void init_own_property_descriptor_function();

 private:
  static inline std::unordered_map<JSGlobalContextRef, napi_env> napi_envs{};

  void deinit_refs();
  void init_symbol(JSValueRef& symbol, const char* description);
  void init_function_prototype_call();
  void init_to_number_function();
  void deinit_symbol(JSValueRef symbol);
};

#define RETURN_STATUS_IF_FALSE(env, condition, status) \
  do {                                                 \
    if (!(condition)) {                                \
      return napi_set_last_error((env), (status));     \
    }                                                  \
  } while (0)

#define CHECK_ENV(env)                                    \
  do {                                                    \
    if ((env) == nullptr) {                               \
      return napi_invalid_arg;                            \
    }                                                     \
    assert(env->thread_id == std::this_thread::get_id()); \
  } while (0)

#define CHECK_ARG(env, arg) \
  RETURN_STATUS_IF_FALSE((env), ((arg) != nullptr), napi_invalid_arg)

#define CHECK_JSC(env, exception)                \
  do {                                           \
    if ((exception) != nullptr) {                \
      return napi_set_exception(env, exception); \
    }                                            \
  } while (0)

// This does not call napi_set_last_error because the expression
// is assumed to be a NAPI function call that already did.
#define CHECK_NAPI(expr)                  \
  do {                                    \
    napi_status status = (expr);          \
    if (status != napi_ok) return status; \
  } while (0)
