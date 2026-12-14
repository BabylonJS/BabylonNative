#include <napi.h>

extern "C" napi_value TestCppTag(napi_env env, napi_callback_info info) {
  const napi_type_tag tag{123, 456};
  Napi::Object object = Napi::Object::New(env);
  object.TypeTag(&tag);
  return Napi::Boolean::New(env, object.CheckTypeTag(&tag));
}
