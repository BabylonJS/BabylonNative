#include <napi.h>

#if NAPI_VERSION != 5
#error ArrayBuffer detach must be available with the default version 5 headers.
#endif

extern "C" napi_value TestCppDetach(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value arg = nullptr;
  if (napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr) != napi_ok || argc != 1) {
    napi_throw_type_error(env, nullptr, "Expected an ArrayBuffer argument");
    return nullptr;
  }
  try {
    Napi::ArrayBuffer buffer(env, arg);
    const size_t beforeLength = buffer.ByteLength();
    buffer.Detach();
    Napi::Object result = Napi::Object::New(env);
    result.Set("beforeLength", Napi::Number::New(env, static_cast<double>(beforeLength)));
    result.Set("detached", Napi::Boolean::New(env, buffer.IsDetached()));
    result.Set("byteLength", Napi::Number::New(env, static_cast<double>(buffer.ByteLength())));
    result.Set("hasData", Napi::Boolean::New(env, buffer.Data() != nullptr));
    return result;
  } catch (const Napi::Error& error) {
    error.ThrowAsJavaScriptException();
    return nullptr;
  }
}
