#include <js_native_api.h>
#include "../common.h"
#include "../entry_point.h"

#if NAPI_VERSION != 5
#error Type tags must be available with the default version 5 headers.
#endif

static const napi_type_tag tags[] = {
    {0x123456789abcdef0ULL, 0xfedcba9876543210ULL},
    {0x123456789abcdef0ULL, 0xfedcba9876543211ULL},
    {0, 0},
    {0x123456789abcdef1ULL, 0xfedcba9876543210ULL},
};
static int native_values[] = {41, 42};

EXTERN_C_START
napi_value TestCppTag(napi_env env, napi_callback_info info);
EXTERN_C_END

static napi_value Construct(napi_env env, napi_callback_info info) {
  napi_value self;
  void* data;
  NODE_API_CALL(env, napi_get_cb_info(env, info, NULL, NULL, &self, &data));
  int index = (int)(intptr_t)data;
  NODE_API_CALL(env, napi_wrap(env, self, &native_values[index], NULL, NULL, NULL));
  NODE_API_CALL(env, napi_type_tag_object(env, self, &tags[index]));
  return self;
}

static napi_value ReadA(napi_env env, napi_callback_info info) {
  napi_value self;
  bool matches;
  void* native;
  NODE_API_CALL(env, napi_get_cb_info(env, info, NULL, NULL, &self, NULL));
  NODE_API_CALL(env, napi_check_object_type_tag(env, self, &tags[0], &matches));
  if (!matches) {
    NODE_API_CALL(env, napi_throw_type_error(env, NULL, "Wrong native type"));
    return NULL;
  }
  NODE_API_CALL(env, napi_unwrap(env, self, &native));
  napi_value result;
  NODE_API_CALL(env, napi_create_int32(env, *(int*)native, &result));
  return result;
}

static napi_value Tag(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2];
  uint32_t index;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, args, NULL, NULL));
  NODE_API_ASSERT(env, argc == 2, "Expected object and tag index");
  NODE_API_CALL(env, napi_get_value_uint32(env, args[1], &index));
  NODE_API_ASSERT(env, index < 4, "Invalid tag index");
  napi_type_tag tag = tags[index];
  napi_status status = napi_type_tag_object(env, args[0], &tag);
  tag.lower = 0;
  tag.upper = 0;
  napi_value result;
  NODE_API_CALL(env, napi_create_int32(env, status, &result));
  return result;
}

static napi_value Check(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2], result;
  uint32_t index;
  bool matches;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, args, NULL, NULL));
  NODE_API_ASSERT(env, argc == 2, "Expected object and tag index");
  NODE_API_CALL(env, napi_get_value_uint32(env, args[1], &index));
  NODE_API_ASSERT(env, index < 4, "Invalid tag index");
  NODE_API_CALL(env, napi_check_object_type_tag(env, args[0], &tags[index], &matches));
  NODE_API_CALL(env, napi_get_boolean(env, matches, &result));
  return result;
}

static napi_value IsWrapped(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value value, result;
  void* native;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, &value, NULL, NULL));
  NODE_API_ASSERT(env, argc == 1, "Expected object");
  bool wrapped = napi_unwrap(env, value, &native) == napi_ok;
  NODE_API_CALL(env, napi_get_boolean(env, wrapped, &result));
  return result;
}

static napi_value External(napi_env env, napi_callback_info info) {
  napi_value result;
  NODE_API_CALL(env, napi_create_external(env, &native_values[0], NULL, NULL, &result));
  return result;
}

static napi_value RemoveWrap(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value object;
  void* native;
  NODE_API_CALL(env, napi_get_cb_info(env, info, &argc, &object, NULL, NULL));
  NODE_API_ASSERT(env, argc == 1, "Expected object");
  NODE_API_CALL(env, napi_remove_wrap(env, object, &native));
  NODE_API_ASSERT(env, native == &native_values[0], "Unexpected native pointer");
  return object;
}

static napi_value InvalidArguments(napi_env env, napi_callback_info info) {
  napi_value object;
  bool result;
  NODE_API_CALL(env, napi_create_object(env, &object));
  NODE_API_ASSERT(env, napi_type_tag_object(env, NULL, &tags[0]) == napi_invalid_arg,
                  "Null object must be rejected");
  NODE_API_ASSERT(env, napi_type_tag_object(env, object, NULL) == napi_invalid_arg,
                  "Null tag must be rejected");
  NODE_API_ASSERT(env, napi_check_object_type_tag(env, NULL, &tags[0], &result) == napi_invalid_arg,
                  "Null object must be rejected");
  NODE_API_ASSERT(env, napi_check_object_type_tag(env, object, NULL, &result) == napi_invalid_arg,
                  "Null tag must be rejected");
  NODE_API_ASSERT(env, napi_check_object_type_tag(env, object, &tags[0], NULL) == napi_invalid_arg,
                  "Null result must be rejected");
  return object;
}

EXTERN_C_START
napi_value Init(napi_env env, napi_value exports) {
  napi_property_descriptor method = DECLARE_NODE_API_PROPERTY("read", ReadA);
  napi_value a, b;
  NODE_API_CALL(env, napi_define_class(env, "A", NAPI_AUTO_LENGTH, Construct,
                                     (void*)(intptr_t)0, 1, &method, &a));
  NODE_API_CALL(env, napi_define_class(env, "B", NAPI_AUTO_LENGTH, Construct,
                                     (void*)(intptr_t)1, 1, &method, &b));
  NODE_API_CALL(env, napi_set_named_property(env, exports, "A", a));
  NODE_API_CALL(env, napi_set_named_property(env, exports, "B", b));
  napi_property_descriptor properties[] = {
      DECLARE_NODE_API_PROPERTY("tag", Tag),
      DECLARE_NODE_API_PROPERTY("check", Check),
      DECLARE_NODE_API_PROPERTY("isWrapped", IsWrapped),
      DECLARE_NODE_API_PROPERTY("external", External),
      DECLARE_NODE_API_PROPERTY("removeWrap", RemoveWrap),
      DECLARE_NODE_API_PROPERTY("invalidArguments", InvalidArguments),
      DECLARE_NODE_API_PROPERTY("cppTag", TestCppTag),
  };
  NODE_API_CALL(env, napi_define_properties(env, exports,
      sizeof(properties) / sizeof(*properties), properties));
  return exports;
}
EXTERN_C_END
