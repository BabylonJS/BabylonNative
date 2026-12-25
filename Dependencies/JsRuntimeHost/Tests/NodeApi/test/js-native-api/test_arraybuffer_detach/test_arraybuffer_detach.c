#include <js_native_api.h>
#include "../common.h"
#include "../entry_point.h"

#if NAPI_VERSION != 5
#error ArrayBuffer detach must be available with the default version 5 headers.
#endif

EXTERN_C_START
napi_value TestCppDetach(napi_env env, napi_callback_info info);
EXTERN_C_END

static napi_value Detach(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value arg = NULL;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, &arg, NULL, NULL));
  NODE_API_ASSERT(env, argc == 1, "Expected one argument");

  napi_status status = napi_detach_arraybuffer(env, arg);
  if (status == napi_pending_exception) {
    return NULL;
  }

  napi_value result = NULL;
  NODE_API_CALL(env, napi_create_int32(env, (int32_t)status, &result));
  return result;
}

static napi_value IsDetached(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value arg = NULL;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, &arg, NULL, NULL));
  NODE_API_ASSERT(env, argc == 1, "Expected one argument");

  bool detached = false;
  NODE_API_CALL(env, napi_is_detached_arraybuffer(env, arg, &detached));

  napi_value result = NULL;
  NODE_API_CALL(env, napi_get_boolean(env, detached, &result));
  return result;
}

static napi_value Info(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value arg = NULL;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, &arg, NULL, NULL));
  NODE_API_ASSERT(env, argc == 1, "Expected one argument");

  void* data = NULL;
  size_t byte_length = 0;
  NODE_API_CALL(env, napi_get_arraybuffer_info(env, arg, &data, &byte_length));

  napi_value result = NULL;
  napi_value has_data = NULL;
  napi_value length = NULL;
  NODE_API_CALL(env, napi_create_object(env, &result));
  NODE_API_CALL(env, napi_get_boolean(env, data != NULL, &has_data));
  NODE_API_CALL(env, napi_create_uint32(env, (uint32_t)byte_length, &length));
  NODE_API_CALL(env, napi_set_named_property(env, result, "hasData", has_data));
  NODE_API_CALL(env, napi_set_named_property(env, result, "byteLength", length));
  return result;
}

static napi_value InvalidArguments(napi_env env, napi_callback_info info) {
  (void)info;
  napi_value buffer = NULL;
  void* data = NULL;
  bool detached = false;
  NODE_API_CALL(env, napi_create_arraybuffer(env, 8, &data, &buffer));
  NODE_API_ASSERT(env, napi_detach_arraybuffer(env, NULL) == napi_invalid_arg,
                  "Null arraybuffer must be rejected");
  NODE_API_ASSERT(env, napi_is_detached_arraybuffer(env, NULL, &detached) == napi_invalid_arg,
                  "Null value must be rejected");
  NODE_API_ASSERT(env, napi_is_detached_arraybuffer(env, buffer, NULL) == napi_invalid_arg,
                  "Null result must be rejected");

  napi_value obj = NULL;
  NODE_API_CALL(env, napi_create_object(env, &obj));
  NODE_API_ASSERT(env, napi_detach_arraybuffer(env, obj) == napi_arraybuffer_expected,
                  "Non-ArrayBuffer must return napi_arraybuffer_expected");
  const napi_extended_error_info* error_info = NULL;
  NODE_API_CALL(env, napi_get_last_error_info(env, &error_info));
  NODE_API_ASSERT(env, error_info != NULL && error_info->error_message != NULL,
                  "Last error info must include a message");
  return buffer;
}

EXTERN_C_START
napi_value Init(napi_env env, napi_value exports) {
  napi_property_descriptor properties[] = {
      DECLARE_NODE_API_PROPERTY("detach", Detach),
      DECLARE_NODE_API_PROPERTY("isDetached", IsDetached),
      DECLARE_NODE_API_PROPERTY("info", Info),
      DECLARE_NODE_API_PROPERTY("invalidArguments", InvalidArguments),
      DECLARE_NODE_API_PROPERTY("cppDetach", TestCppDetach),
  };
  NODE_API_CALL(env, napi_define_properties(
      env, exports, sizeof(properties) / sizeof(*properties), properties));
  return exports;
}
EXTERN_C_END
