#include "js_native_api_javascriptcore.h"
#include "js_native_api_shared.h"
#include <algorithm>
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <Availability.h>
#if (defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000) || \
    (defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED >= 180000) || \
    (defined(__TV_OS_VERSION_MAX_ALLOWED) && __TV_OS_VERSION_MAX_ALLOWED >= 180000) || \
    (defined(__WATCH_OS_VERSION_MAX_ALLOWED) && __WATCH_OS_VERSION_MAX_ALLOWED >= 110000) || \
    (defined(__VISION_OS_VERSION_MAX_ALLOWED) && __VISION_OS_VERSION_MAX_ALLOWED >= 20000)
#define JSR_JSC_HAS_BIGINT_C_API 1
#endif
#endif


struct napi_callback_info__ {
  napi_value newTarget;
  napi_value thisArg;
  napi_value* argv;
  void* data;
  uint16_t argc;
};

namespace {
  size_t jschar_length(const JSChar* str) {
    size_t len = 0;
    while (str[len] != 0) { ++len; }
    return len;
  }

  class JSString {
   public:
    JSString(const JSString&) = delete;

    JSString(JSString&& other) {
      _string = other._string;
      other._string = nullptr;
    }

    JSString(const char* string, size_t length = NAPI_AUTO_LENGTH)
      : _string{CreateUTF8(string, length)} {
    }

    JSString(const JSChar* string, size_t length = NAPI_AUTO_LENGTH)
      : _string{JSStringCreateWithCharacters(string, length == NAPI_AUTO_LENGTH ? jschar_length(string) : length)} {
    }

    ~JSString() {
      if (_string != nullptr) {
        JSStringRelease(_string);
      }
    }

    static JSString Attach(JSStringRef string) {
      return {string};
    }

    operator JSStringRef() const {
      return _string;
    }

    size_t Length() const {
      return JSStringGetLength(_string);
    }

    size_t LengthUTF8() const {
      std::vector<char> buffer(JSStringGetMaximumUTF8CStringSize(_string));
      return JSStringGetUTF8CString(_string, buffer.data(), buffer.size()) - 1;
    }

    size_t LengthLatin1() const {
      // Latin1 has the same length as Unicode.
      return JSStringGetLength(_string);
    }

    void CopyTo(JSChar* buf, size_t bufsize, size_t* result) const {
      size_t length{JSStringGetLength(_string)};
      const JSChar* chars{JSStringGetCharactersPtr(_string)};
      size_t size{std::min(length, bufsize - 1)};
      std::memcpy(buf, chars, size * sizeof(JSChar));
      buf[size] = 0;
      if (result != nullptr) {
        *result = size;
      }
    }

    void CopyToUTF8(char* buf, size_t bufsize, size_t* result) const {
      size_t size{JSStringGetUTF8CString(_string, buf, bufsize)};
      if (result != nullptr) {
        // JSStringGetUTF8CString returns size with null terminator.
        *result = size - 1;
      }
    }

    void CopyToLatin1(char* buf, size_t bufsize, size_t* result) const {
      size_t length{JSStringGetLength(_string)};
      const JSChar* chars{JSStringGetCharactersPtr(_string)};
      size_t size{std::min(length, bufsize - 1)};
      for (int i = 0; i < size; ++i) {
        const JSChar ch{chars[i]};
        buf[i] = (ch < 256) ? ch : '?';
      }
      if (result != nullptr) {
        *result = size;
      }
    }

   private:
    // Decode UTF-8 to UTF-16, replacing invalid sequences with U+FFFD.
    static std::u16string Utf8ToUtf16(const char* str, size_t len) {
      std::u16string result;
      result.reserve(len);
      const auto* s = reinterpret_cast<const unsigned char*>(str);
      const auto* end = s + len;
      while (s < end) {
        uint32_t cp;
        int trail;
        unsigned char lead = *s++;
        if (lead < 0x80) {
          cp = lead; trail = 0;
        } else if ((lead >> 5) == 0x6) {
          cp = lead & 0x1F; trail = 1;
        } else if ((lead >> 4) == 0xE) {
          cp = lead & 0x0F; trail = 2;
        } else if ((lead >> 3) == 0x1E) {
          cp = lead & 0x07; trail = 3;
        } else {
          result.push_back(0xFFFD);
          continue;
        }
        if (s + trail > end) {
          result.push_back(0xFFFD);
          break;
        }
        bool valid = true;
        for (int i = 0; i < trail; ++i) {
          if ((s[i] & 0xC0) != 0x80) { valid = false; break; }
          cp = (cp << 6) | (s[i] & 0x3F);
        }
        if (!valid) {
          result.push_back(0xFFFD);
          continue;
        }
        s += trail;
        // Reject overlong encodings, surrogates, and out-of-range values.
        if ((trail == 1 && cp < 0x80) ||
            (trail == 2 && cp < 0x800) ||
            (trail == 3 && cp < 0x10000) ||
            (cp >= 0xD800 && cp <= 0xDFFF) ||
            cp > 0x10FFFF) {
          result.push_back(0xFFFD);
          continue;
        }
        if (cp <= 0xFFFF) {
          result.push_back(static_cast<char16_t>(cp));
        } else {
          cp -= 0x10000;
          result.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
          result.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        }
      }
      return result;
    }

    static JSStringRef CreateUTF8(const char* string, size_t length) {
      if (length == NAPI_AUTO_LENGTH) {
        return JSStringCreateWithUTF8CString(string);
      }

      std::u16string u16str{Utf8ToUtf16(string, length)};
      return JSStringCreateWithCharacters(reinterpret_cast<JSChar*>(u16str.data()), u16str.size());
    }

    JSString(JSStringRef string)
      : _string{string} {
    }

    JSStringRef _string;
  };

  JSValueRef ToJSValue(const napi_value value) {
    return reinterpret_cast<JSValueRef>(value);
  }

  const JSValueRef* ToJSValues(const napi_value* values) {
    return reinterpret_cast<const JSValueRef*>(values);
  }

  JSObjectRef ToJSObject(napi_env env, const napi_value value) {
    assert(value == nullptr || JSValueIsObject(env->context, reinterpret_cast<JSValueRef>(value)));
    return reinterpret_cast<JSObjectRef>(value);
  }

  JSString ToJSString(napi_env env, napi_value value, JSValueRef* exception) {
    return JSString::Attach(JSValueToStringCopy(env->context, ToJSValue(value), exception));
  }

  napi_value ToNapi(const JSValueRef value) {
    return reinterpret_cast<napi_value>(const_cast<OpaqueJSValue*>(value));
  }

  napi_value* ToNapi(const JSValueRef* values) {
    return reinterpret_cast<napi_value*>(const_cast<OpaqueJSValue**>(values));
  }

  napi_env ToNapi(const JSGlobalContextRef context) {
    return napi_env__::get(context);
  }

  napi_status napi_clear_last_error(napi_env env) {
    env->last_error.error_code = napi_ok;
    env->last_error.engine_error_code = 0;
    env->last_error.engine_reserved = nullptr;
    return napi_ok;
  }

  napi_status napi_set_last_error(napi_env env, napi_status error_code, uint32_t engine_error_code = 0, void* engine_reserved = nullptr) {
    env->last_error.error_code = error_code;
    env->last_error.engine_error_code = engine_error_code;
    env->last_error.engine_reserved = engine_reserved;
    return error_code;
  }

  napi_status napi_set_exception(napi_env env, JSValueRef exception) {
    env->last_exception = exception;
    return napi_set_last_error(env, napi_pending_exception);
  }

  // JSObject* entry points require ToObject conversion, not a cast of a primitive.
  napi_status ToJSObjectCoerced(napi_env env, napi_value value, JSObjectRef* result) {
    CHECK_ARG(env, value);
    JSValueRef exception{};
    *result = JSValueToObject(env->context, ToJSValue(value), &exception);
    if (*result == nullptr) {
      if (exception != nullptr) {
        env->last_exception = exception;
      }
      return napi_set_last_error(env, napi_object_expected);
    }
    CHECK_JSC(env, exception);
    return napi_ok;
  }

  napi_status napi_set_error_code(napi_env env,
                                  napi_value error,
                                  napi_value code,
                                  const char* code_cstring) {
    napi_value code_value{code};
    if (code_value == nullptr) {
      code_value = ToNapi(JSValueMakeString(env->context, JSString(code_cstring)));
    } else {
      RETURN_STATUS_IF_FALSE(env, JSValueIsString(env->context, ToJSValue(code_value)), napi_string_expected);
    }

    CHECK_NAPI(napi_set_named_property(env, error, "code", code_value));
    return napi_ok;
  }

  class NativeClass {
   public:
    NativeClass(const char* name, JSObjectFinalizeCallback finalize) {
      JSClassDefinition definition{kJSClassDefinitionEmpty};
      definition.className = name;
      definition.finalize = finalize;
      _class = JSClassCreate(&definition);
    }

    ~NativeClass() {
      JSClassRelease(_class);
    }

    NativeClass(const NativeClass&) = delete;
    NativeClass& operator=(const NativeClass&) = delete;

    JSClassRef Retain() const {
      return JSClassRetain(_class);
    }

   private:
    JSClassRef _class;
  };

  enum class NativeType {
    Constructor,
    External,
    Function,
    Reference,
    Wrapper,
  };

  class NativeInfo {
   public:
    NativeType Type() const {
      return _type;
    }

    template<typename T>
    static napi_status Link(napi_env env, JSObjectRef target, JSObjectRef sentinel) {
      JSValueRef exception{};
      JSObjectSetPropertyForKey(
        env->context,
        target,
        T::GetKey(env),
        sentinel,
        kJSPropertyAttributeReadOnly | kJSPropertyAttributeDontEnum | kJSPropertyAttributeDontDelete,
        &exception);

      CHECK_JSC(env, exception);
      return napi_ok;
    }

    template<typename T>
    static T* Get(JSObjectRef sentinel) {
      return reinterpret_cast<T*>(JSObjectGetPrivate(sentinel));
    }

    template<typename T>
    static T* Query(napi_env env, JSObjectRef obj, JSValueRef* exception) {
      const auto hasSentinel{JSObjectHasPropertyForKey(env->context, obj, T::GetKey(env), exception)};
      if (*exception || !hasSentinel) {
        return nullptr;
      }

      JSValueRef sentinelValue{JSObjectGetPropertyForKey(env->context, obj, T::GetKey(env), exception)};
      if (*exception) {
        return nullptr;
      }

      JSObjectRef sentinel{JSValueToObject(env->context, sentinelValue, exception)};
      if (*exception) {
        return nullptr;
      }

      return Get<T>(sentinel);
    }

    template<typename T>
    static napi_status Query(napi_env env, JSObjectRef obj, T** info) {
      JSValueRef exception{};
      *info = Query<T>(env, obj, &exception);
      CHECK_JSC(env, exception);
      return napi_ok;
    }

   protected:
    NativeInfo(NativeType type)
      : _type{type} {
    }

   private:
    NativeType _type;
  };

  class ConstructorInfo : public NativeInfo {
   public:
    static const NativeType StaticType = NativeType::Constructor;

    static JSValueRef GetKey(napi_env env) {
      return env->constructor_info_symbol;
    }

    static napi_status Create(napi_env env,
                              const char* utf8name,
                              size_t length,
                              napi_callback cb,
                              void* data,
                              napi_value* result) {
      ConstructorInfo* info{new ConstructorInfo(env, utf8name, length, cb, data)};
      if (info == nullptr) {
        return napi_set_last_error(env, napi_generic_failure);
      }

      // Pass the per-class JSClassRef so JSObjectMakeConstructor assigns a fresh
      // per-class object as the constructor's .prototype property. With a null
      // class JSC defaults .prototype to the global Object.prototype, then
      // installs it with the ReadOnly attribute, which both pollutes
      // Object.prototype (writes to Foo.prototype mutate Object.prototype) and
      // makes the property unwritable after the fact. See #172.
      JSObjectRef constructor{JSObjectMakeConstructor(env->context, info->_class, CallAsConstructor)};

      // Create the sentinel immediately so JSC's GC takes ownership of `info`
      // via Finalize. If any of the prototype wiring below fails, the sentinel
      // becomes garbage and Finalize will free `info`.
      JSObjectRef sentinel{JSObjectMake(env->context, info->_class, info)};

      JSValueRef exception{};
      JSValueRef prototypeValue{JSObjectGetProperty(env->context, constructor, JSString("prototype"), &exception)};
      CHECK_JSC(env, exception);
      JSObjectRef prototype{JSValueToObject(env->context, prototypeValue, &exception)};
      CHECK_JSC(env, exception);
      JSObjectSetProperty(env->context, prototype, JSString("constructor"), constructor,
        kJSPropertyAttributeDontEnum, &exception);
      CHECK_JSC(env, exception);

      CHECK_NAPI(NativeInfo::Link<ConstructorInfo>(env, constructor, sentinel));

      *result = ToNapi(constructor);
      return napi_ok;
    }

   private:
    ConstructorInfo(napi_env env, const char* name, size_t length, napi_callback cb, void* data)
      : NativeInfo{NativeType::Constructor}
      , _env{env}
      , _name{name, (length == NAPI_AUTO_LENGTH ? std::strlen(name) : length)}
      , _cb{cb}
      , _data{data} {
      JSClassDefinition classDefinition{kJSClassDefinitionEmpty};
      classDefinition.className = _name.data();
      classDefinition.finalize = Finalize;
      _class = JSClassCreate(&classDefinition);
    }

    ~ConstructorInfo() {
      JSClassRelease(_class);
    }

    // JSObjectCallAsConstructorCallback
    static JSObjectRef CallAsConstructor(JSContextRef ctx,
                                         JSObjectRef constructor,
                                         size_t argumentCount,
                                         const JSValueRef arguments[],
                                         JSValueRef* exception) {
      napi_env env{ToNapi(JSContextGetGlobalContext(ctx))};
      ConstructorInfo* info = NativeInfo::Query<ConstructorInfo>(env, constructor, exception);
      if (*exception) {
        return nullptr;
      }

      // Make sure any errors encountered last time we were in N-API are gone.
      napi_clear_last_error(env);

      JSObjectRef instance{JSObjectMake(ctx, nullptr, nullptr)};
      JSValueRef prototypeValue{JSObjectGetProperty(ctx, constructor, JSString("prototype"), exception)};
      if (*exception != nullptr) {
        return nullptr;
      }
      JSObjectSetPrototype(ctx, instance, prototypeValue);

      napi_callback_info__ cbinfo{};
      cbinfo.thisArg = ToNapi(instance);
      cbinfo.newTarget = ToNapi(constructor);
      cbinfo.argc = argumentCount;
      cbinfo.argv = ToNapi(arguments);
      cbinfo.data = info->_data;

      napi_value result = info->_cb(env, &cbinfo);

      if (env->last_exception != nullptr) {
        *exception = env->last_exception;
        env->last_exception = nullptr;
        return nullptr;
      }

      return result != nullptr ? ToJSObject(env, result) : instance;
    }

    // JSObjectFinalizeCallback
    static void Finalize(JSObjectRef object) {
      ConstructorInfo* info = NativeInfo::Get<ConstructorInfo>(object);
      assert(info->Type() == NativeType::Constructor);
      delete info;
    }

   private:
    napi_env _env;
    std::string _name;
    napi_callback _cb;
    void* _data;
    JSClassRef _class;
  };

  class FunctionInfo : public NativeInfo {
   public:
    static const NativeType StaticType = NativeType::Function;

    static JSValueRef GetKey(napi_env env) {
      return env->function_info_symbol;
    }

    static napi_status Create(napi_env env,
                              const char* utf8name,
                              size_t length,
                              napi_callback cb,
                              void* data,
                              napi_value* result) {
      FunctionInfo* info{new FunctionInfo(env, cb, data)};
      if (info == nullptr) {
        return napi_set_last_error(env, napi_generic_failure);
      }

      JSObjectRef function{JSObjectMakeFunctionWithCallback(env->context, JSString(utf8name), CallAsFunction)};
      JSObjectRef sentinel{JSObjectMake(env->context, info->_class, info)};
      CHECK_NAPI(NativeInfo::Link<FunctionInfo>(env, function, sentinel));

      *result = ToNapi(function);
      return napi_ok;
    }

   private:
    FunctionInfo(napi_env env, napi_callback cb, void* data)
      : NativeInfo{NativeType::Function}
      , _env{env}
      , _cb{cb}
      , _data{data} {
      // JSC retains per-class context metadata even after the instances are collected.
      // Callback state is per sentinel, so only the immutable class needs sharing.
      static const NativeClass type{"Native", Finalize};
      _class = type.Retain();
    }

    ~FunctionInfo() {
      JSClassRelease(_class);
    }

    // JSObjectCallAsFunctionCallback
    static JSValueRef CallAsFunction(JSContextRef ctx,
                                     JSObjectRef function,
                                     JSObjectRef thisObject,
                                     size_t argumentCount,
                                     const JSValueRef arguments[],
                                     JSValueRef* exception) {
      napi_env env{ToNapi(JSContextGetGlobalContext(ctx))};
      FunctionInfo* info = NativeInfo::Query<FunctionInfo>(env, function, exception);
      if (*exception) {
        return nullptr;
      }

      // Make sure any errors encountered last time we were in N-API are gone.
      napi_clear_last_error(env);

      napi_callback_info__ cbinfo{};
      cbinfo.thisArg = ToNapi(thisObject);
      cbinfo.newTarget = nullptr;
      cbinfo.argc = argumentCount;
      cbinfo.argv = ToNapi(arguments);
      cbinfo.data = info->_data;

      napi_value result = info->_cb(env, &cbinfo);

      if (env->last_exception != nullptr) {
        *exception = env->last_exception;
        env->last_exception = nullptr;
        return nullptr;
      }

      return ToJSValue(result);
    }

    // JSObjectFinalizeCallback
    static void Finalize(JSObjectRef object) {
      FunctionInfo* info = NativeInfo::Get<FunctionInfo>(object);
      assert(info->Type() == NativeType::Function);
      delete info;
    }

    napi_env _env;
    napi_callback _cb;
    void* _data;
    JSClassRef _class;
  };

  template<typename T, NativeType TType>
  class BaseInfoT : public NativeInfo {
   public:
    static const NativeType StaticType = TType;

    ~BaseInfoT() {
      JSClassRelease(_class);
    }

    napi_env Env() const {
      return _env;
    }

    void Data(void* value) {
      _data = value;
    }

    void* Data() const {
      return _data;
    }

    using FinalizerT = std::function<void(T*)>;
    void AddFinalizer(FinalizerT finalizer) {
      _finalizers.push_back(finalizer);
    }

    void RemoveFinalizers() {
      _finalizers.clear();
    }

   protected:
    BaseInfoT(napi_env env, const char* className)
      : NativeInfo{TType}
      , _env{env} {
      static const NativeClass type{className, Finalize};
      _class = type.Retain();
    }

    // JSObjectFinalizeCallback
    static void Finalize(JSObjectRef object) {
      T* info = Get<T>(object);
      assert(info->Type() == TType);
      for (const FinalizerT& finalizer : info->_finalizers) {
        finalizer(info);
      }
      delete info;
    }

    napi_env _env;
    void* _data{};
    std::vector<FinalizerT> _finalizers{};
    JSClassRef _class{};
  };

  class ExternalInfo: public BaseInfoT<ExternalInfo, NativeType::External> {
   public:
    static napi_status Create(napi_env env,
                              void* data,
                              napi_finalize finalize_cb,
                              void* finalize_hint,
                              napi_value* result) {
      ExternalInfo* info = new ExternalInfo(env);
      if (info == nullptr) {
        return napi_set_last_error(env, napi_generic_failure);
      }

      info->Data(data);

      if (finalize_cb != nullptr) {
        info->AddFinalizer([finalize_cb, finalize_hint](ExternalInfo* info) {
          finalize_cb(info->Env(), info->Data(), finalize_hint);
        });
      }

      *result = ToNapi(JSObjectMake(env->context, info->_class, info));
      return napi_ok;
    }

   private:
    ExternalInfo(napi_env env)
      : BaseInfoT{env, "Native (External)"} {
    }
  };

  class ReferenceInfo : public BaseInfoT<ReferenceInfo, NativeType::Reference> {
   public:
    static JSValueRef GetKey(napi_env env) {
      return env->reference_info_symbol;
    }

    static napi_status GetObjectId(napi_env env, napi_value object, std::uintptr_t* id) {
      ReferenceInfo* referenceInfo{};
      CHECK_NAPI(NativeInfo::Query<ReferenceInfo>(env, ToJSObject(env, object), &referenceInfo));
      *id = referenceInfo == nullptr ? 0 : referenceInfo->GetObjectId();
      return napi_ok;
    }

    static napi_status Initialize(napi_env env, napi_value object, FinalizerT finalizer) {
      ReferenceInfo* info = new ReferenceInfo(env);
      if (info == nullptr) {
        return napi_set_last_error(env, napi_generic_failure);
      }

      JSObjectRef sentinel{JSObjectMake(env->context, info->_class, info)};
      CHECK_NAPI(NativeInfo::Link<ReferenceInfo>(env, ToJSObject(env, object), sentinel));
      info->AddFinalizer(finalizer);
      return napi_ok;
    }

    std::uintptr_t GetObjectId() {
      return reinterpret_cast<std::uintptr_t>(this);
    }

   private:
    ReferenceInfo(napi_env env)
      : BaseInfoT{env, "Native (Reference)"} {
    }
  };

  class WrapperInfo : public BaseInfoT<WrapperInfo, NativeType::Wrapper> {
   public:
    static JSValueRef GetKey(napi_env env) {
      return env->wrapper_info_symbol;
    }

    static napi_status Wrap(napi_env env, napi_value object, WrapperInfo** result) {
      RETURN_STATUS_IF_FALSE(env, JSValueIsObject(env->context, ToJSValue(object)), napi_invalid_arg);
      WrapperInfo* info{};
      CHECK_NAPI(Unwrap(env, object, &info));
      if (info == nullptr) {
        info = new WrapperInfo(env);
        if (info == nullptr) {
          return napi_set_last_error(env, napi_generic_failure);
        }

        JSObjectRef sentinel{JSObjectMake(env->context, info->_class, info)};
        CHECK_NAPI(NativeInfo::Link<WrapperInfo>(env, ToJSObject(env, object), sentinel));
      }

      *result = info;
      return napi_ok;
    }

    static napi_status Unwrap(napi_env env, napi_value object, WrapperInfo** result) {
      RETURN_STATUS_IF_FALSE(env, JSValueIsObject(env->context, ToJSValue(object)), napi_invalid_arg);
      CHECK_NAPI(NativeInfo::Query<WrapperInfo>(env, ToJSObject(env, object), result));
      return napi_ok;
    }

   private:
    WrapperInfo(napi_env env)
      : BaseInfoT{env, "Native (Wrapper)"} {
    }
  };

  class ExternalArrayBufferInfo {
   public:
    static napi_status Create(napi_env env,
                              void* external_data,
                              size_t byte_length,
                              napi_finalize finalize_cb,
                              void* finalize_hint,
                              napi_value* result) {
      ExternalArrayBufferInfo* info{new ExternalArrayBufferInfo(env, finalize_cb, finalize_hint)};
      if (info == nullptr) {
        return napi_set_last_error(env, napi_generic_failure);
      }

      JSValueRef exception{};
      *result = ToNapi(JSObjectMakeArrayBufferWithBytesNoCopy(
        env->context,
        external_data,
        byte_length,
        BytesDeallocator,
        info,
        &exception));
      CHECK_JSC(env, exception);

      return napi_ok;
    }

   private:
    ExternalArrayBufferInfo(napi_env env, napi_finalize finalize_cb, void* hint)
      : _env{env}
      , _cb{finalize_cb}
      , _hint{hint} {
    }

    // JSTypedArrayBytesDeallocator
    static void BytesDeallocator(void* bytes, void* deallocatorContext) {
      ExternalArrayBufferInfo* info{reinterpret_cast<ExternalArrayBufferInfo*>(deallocatorContext)};
      if (info->_cb != nullptr) {
        info->_cb(info->_env, bytes, info->_hint);
      }
      delete info;
    }

    napi_env _env;
    napi_finalize _cb;
    void* _hint;
  };
}

struct napi_ref__ {
  napi_ref__() = default;

  // Copy semantics
  napi_ref__(const napi_ref__&) = delete;
  napi_ref__& operator=(const napi_ref__&) = delete;

  // Move semantics
  napi_ref__(napi_ref__&&) noexcept = delete;
  napi_ref__& operator=(napi_ref__&&) noexcept = delete;

  napi_status init(napi_env env, napi_value value, uint32_t count) {
    assert(!_value);
    if (!JSValueIsObject(env->context, ToJSValue(value))) {
      return init_primitive(env, value, count);
    }
    _value = value;
    _count = count;

    // track the ref values to support weak refs
    CHECK_NAPI(ReferenceInfo::GetObjectId(env, _value, &_objectId));
    if (_objectId == 0) {
      CHECK_NAPI(ReferenceInfo::Initialize(env, _value, [state = std::weak_ptr<napi_reference_tracking_state>{env->reference_tracking_state}, value = _value](ReferenceInfo* info) {
        const auto trackingState{state.lock()};
        if (!trackingState) {
          return;
        }
        // NOTE: The finalizer callback is actually on a "sentinel" JS object that is linked to the
        // actual JS object we are trying to track. This means it is possible for the tracked object
        // to be garbage collected and a new object created at the same memory address before we get
        // the callback for the sentinel object finalizer. Guard against this by checking that the
        // tracked object still has the same unique object id.
        auto entry{trackingState->active_ref_values.find(value)};
        if (entry != trackingState->active_ref_values.end() && entry->second == info->GetObjectId()) {
          trackingState->active_ref_values.erase(entry);
        }
      }));

      CHECK_NAPI(ReferenceInfo::GetObjectId(env, _value, &_objectId));
      assert(_objectId);
      env->reference_tracking_state->active_ref_values[_value] = _objectId;
    } else {
      assert(env->reference_tracking_state->active_ref_values.find(_value) != env->reference_tracking_state->active_ref_values.end());
    }

    if (_count != 0) {
      protect(env);
    }

    return napi_ok;
  }

  void deinit(napi_env env) {
    if (_protected) {
      unprotect(env);
    }

    _value = nullptr;
    _count = 0;
  }

  napi_status ref(napi_env env) {
    if (_value == nullptr) {
      return napi_ok;
    }
    if (_count == 0 && _kind == Kind::Object) {
      bool alive{};
      CHECK_NAPI(IsObjectAlive(env, &alive));
      if (!alive) {
        return napi_ok;
      }
    }
    if (_count++ == 0 && !_protected) {
      protect(env);
    }
    return napi_ok;
  }

  void unref(napi_env env) {
    assert(_value);
    assert(_count != 0);
    if (--_count == 0) {
      if (_kind == Kind::Object) {
        unprotect(env);
      } else if (_kind == Kind::Primitive) {
        unprotect(env);
        _value = nullptr;
      }
    }
  }

  uint32_t count() const {
    return _count;
  }

  napi_status value(napi_env env, napi_value* result) const {
    *result = nullptr;
    if (_value == nullptr) {
      return napi_ok;
    }
    bool alive{true};
    if (_kind == Kind::Object) {
      CHECK_NAPI(IsObjectAlive(env, &alive));
    }
    if (alive) {
      *result = _value;
    }

    return napi_ok;
  }

 private:
  napi_status IsObjectAlive(napi_env env, bool* result) const {
    *result = false;
    if (env->reference_tracking_state->active_ref_values.find(_value) == env->reference_tracking_state->active_ref_values.end()) {
      return napi_ok;
    }
    std::uintptr_t objectId{};
    CHECK_NAPI(ReferenceInfo::GetObjectId(env, _value, &objectId));
    *result = objectId == _objectId;
    return napi_ok;
  }

  enum class Kind { Object, Symbol, Primitive };

  napi_status init_primitive(napi_env env, napi_value value, uint32_t count) {
    const bool symbol{JSValueIsSymbol(env->context, ToJSValue(value))};
#if NAPI_VERSION < 10
    RETURN_STATUS_IF_FALSE(env, symbol, napi_invalid_arg);
#endif
    _kind = symbol ? Kind::Symbol : Kind::Primitive;
    _count = count;
    // The public C API cannot weakly track symbols; retain them for the reference's lifetime.
    // Other primitives (Node-API 10+) lose their value permanently when the count reaches zero.
    if (symbol || count != 0) {
      _value = value;
      protect(env);
    }
    return napi_ok;
  }

  void protect(napi_env env) {
    _iter = env->strong_refs.insert(env->strong_refs.end(), this);
    JSValueProtect(env->context, ToJSValue(_value));
    _protected = true;
  }

  void unprotect(napi_env env) {
    env->strong_refs.erase(_iter);
    JSValueUnprotect(env->context, ToJSValue(_value));
    _protected = false;
  }

  napi_value _value{};
  uint32_t _count{};
  std::uintptr_t _objectId{};
  Kind _kind{Kind::Object};
  bool _protected{false};
  std::list<napi_ref>::iterator _iter{};
};

void napi_env__::deinit_refs() {
  while (!strong_refs.empty()) {
    napi_ref ref{strong_refs.front()};
    ref->deinit(this);
  }
}

void napi_env__::init_symbol(JSValueRef &symbol, const char *description) {
  symbol = JSValueMakeSymbol(context, JSString(description));
  JSValueProtect(context, symbol);
}

void napi_env__::deinit_symbol(JSValueRef symbol) {
  if (symbol != nullptr) {
    JSValueUnprotect(context, symbol);
  }
}

void napi_env__::init_function_prototype_call() {
  JSObjectRef global = JSContextGetGlobalObject(context);
  JSValueRef constructor = JSObjectGetProperty(context, global, JSString("Function"), nullptr);
  JSValueRef prototype = JSObjectGetProperty(context, JSValueToObject(context, constructor, nullptr), JSString("prototype"), nullptr);
  JSValueRef call = JSObjectGetProperty(context, JSValueToObject(context, prototype, nullptr), JSString("call"), nullptr);
  function_prototype_call = JSValueToObject(context, call, nullptr);
  JSValueProtect(context, function_prototype_call);
}

void napi_env__::init_is_bigint_function() {
  // Cache a `typeof v === 'bigint'` predicate so napi_typeof can detect BigInt on JSC builds whose C
  // API does not expose kJSTypeBigInt (e.g. jsc-android). On macOS 15+/iOS 18+ napi_typeof uses the
  // kJSTypeBigInt fast path and this predicate is unused.
  JSStringRef script = JSStringCreateWithUTF8CString("(function (v) { return typeof v === 'bigint'; })");
  JSValueRef exception = nullptr;
  is_bigint_function = JSEvaluateScript(context, script, nullptr, nullptr, 0, &exception);
  JSStringRelease(script);
  if (is_bigint_function != nullptr) {
    JSValueProtect(context, is_bigint_function);
  }
}

namespace {
  JSValueRef GetIntrinsicProperty(JSGlobalContextRef context, JSValueRef holder, const char* name) {
    if (holder == nullptr || !JSValueIsObject(context, holder)) {
      return nullptr;
    }
    JSValueRef exception{};
    JSObjectRef object{JSValueToObject(context, holder, &exception)};
    JSValueRef value{JSObjectGetProperty(context, object, JSString(name), &exception)};
    return exception == nullptr ? value : nullptr;
  }

  JSValueRef ProtectIntrinsicFunction(JSGlobalContextRef context, JSValueRef value) {
    if (value == nullptr || !JSValueIsObject(context, value) ||
        !JSObjectIsFunction(context, JSValueToObject(context, value, nullptr))) {
      return nullptr;
    }
    JSValueProtect(context, value);
    return value;
  }
}

void napi_env__::init_bigint_intrinsics() {
  bigint_constructor = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, JSContextGetGlobalObject(context), "BigInt"));
  bigint_as_int_n = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, bigint_constructor, "asIntN"));
  bigint_as_uint_n = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, bigint_constructor, "asUintN"));
  JSValueRef prototype{GetIntrinsicProperty(context, bigint_constructor, "prototype")};
  bigint_prototype_to_string = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, prototype, "toString"));
  // No BigInt literal syntax: legacy Android JSC must still be able to initialize the env.
  JSValueRef exception{};
  JSValueRef negate{JSEvaluateScript(context, JSString("(function (v) { return -v; })"), nullptr, nullptr, 0, &exception)};
  if (exception == nullptr) {
    bigint_negate = ProtectIntrinsicFunction(context, negate);
  }
  if (bigint_constructor == nullptr || bigint_as_int_n == nullptr || bigint_as_uint_n == nullptr ||
      bigint_prototype_to_string == nullptr || bigint_negate == nullptr || is_bigint_function == nullptr) {
    return;
  }
  JSValueRef one{JSValueMakeNumber(context, 1)};
  JSValueRef probe{JSObjectCallAsFunction(context, JSValueToObject(context, bigint_constructor, nullptr), nullptr, 1, &one, &exception)};
  if (exception != nullptr || probe == nullptr) {
    return;
  }
  JSValueRef supported{JSObjectCallAsFunction(context, JSValueToObject(context, is_bigint_function, nullptr), nullptr, 1, &probe, &exception)};
  bigint_supported = exception == nullptr && supported != nullptr && JSValueToBoolean(context, supported);
#if defined(JSR_JSC_HAS_BIGINT_C_API)
  value_type_reports_bigint = bigint_supported && JSValueGetType(context, probe) == kJSTypeBigInt;
#endif
}

void napi_env__::init_arraybuffer_intrinsics() {
  JSValueRef constructor{GetIntrinsicProperty(context, JSContextGetGlobalObject(context), "ArrayBuffer")};
  JSValueRef prototype{GetIntrinsicProperty(context, constructor, "prototype")};
  arraybuffer_transfer = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, prototype, "transfer"));
  arraybuffer_slice = ProtectIntrinsicFunction(context, GetIntrinsicProperty(context, prototype, "slice"));
  JSValueRef exception{};
  JSValueRef getter{JSEvaluateScript(context, JSString(
      "(function () { var d = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, 'detached');"
      " return d && d.get; })()"), nullptr, nullptr, 0, &exception)};
  if (exception == nullptr) {
    arraybuffer_detached_getter = ProtectIntrinsicFunction(context, getter);
  }
}

// Unary plus is ECMAScript ToNumber, for the values JSValueToNumber gets wrong (see napi_coerce_to_number).
void napi_env__::init_to_number_function() {
  JSValueRef function = JSEvaluateScript(context, JSString("(function (value) { return +value; })"), nullptr, nullptr, 0, nullptr);
  to_number_function = JSValueToObject(context, function, nullptr);
  JSValueProtect(context, to_number_function);
}

// Warning: Keep in-sync with napi_status enum
static const char* error_messages[] = {
  nullptr,
  "Invalid argument",
  "An object was expected",
  "A string was expected",
  "A string or symbol was expected",
  "A function was expected",
  "A number was expected",
  "A boolean was expected",
  "An array was expected",
  "Unknown failure",
  "An exception is pending",
  "The async work item was cancelled",
  "napi_escape_handle already called on scope",
  "Invalid handle scope usage",
  "Invalid callback scope usage",
  "Thread-safe function queue is full",
  "Thread-safe function handle is closing",
  "A bigint was expected",
};

napi_status napi_get_last_error_info(napi_env env,
                                     const napi_extended_error_info** result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  // you must update this assert to reference the last message
  // in the napi_status enum each time a new error message is added.
  // We don't have a napi_status_last as this would result in an ABI
  // change each time a message was added.
  static_assert(
    std::size(error_messages) == napi_bigint_expected + 1,
    "Count of error messages must match count of error values");
  assert(env->last_error.error_code <= napi_callback_scope_mismatch);

  // Wait until someone requests the last error information to fetch the error
  // message string
  env->last_error.error_message =
    error_messages[env->last_error.error_code];

  *result = &env->last_error;
  return napi_ok;
}

napi_status napi_create_function(napi_env env,
                                 const char* utf8name,
                                 size_t length,
                                 napi_callback cb,
                                 void* callback_data,
                                 napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  CHECK_NAPI(FunctionInfo::Create(env, utf8name, length, cb, callback_data, result));
  return napi_ok;
}

napi_status napi_define_class(napi_env env,
                              const char* utf8name,
                              size_t length,
                              napi_callback cb,
                              void* data,
                              size_t property_count,
                              const napi_property_descriptor* properties,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  napi_value constructor{};
  CHECK_NAPI(ConstructorInfo::Create(env, utf8name, length, cb, data, &constructor));

  int instancePropertyCount{0};
  int staticPropertyCount{0};
  for (size_t i = 0; i < property_count; i++) {
    if ((properties[i].attributes & napi_static) != 0) {
      staticPropertyCount++;
    } else {
      instancePropertyCount++;
    }
  }

  std::vector<napi_property_descriptor> staticDescriptors{};
  std::vector<napi_property_descriptor> instanceDescriptors{};
  staticDescriptors.reserve(staticPropertyCount);
  instanceDescriptors.reserve(instancePropertyCount);

  for (size_t i = 0; i < property_count; i++) {
    if ((properties[i].attributes & napi_static) != 0) {
      staticDescriptors.push_back(properties[i]);
    } else {
      instanceDescriptors.push_back(properties[i]);
    }
  }

  if (staticPropertyCount > 0) {
    CHECK_NAPI(napi_define_properties(env,
                                      constructor,
                                      staticDescriptors.size(),
                                      staticDescriptors.data()));
  }

  if (instancePropertyCount > 0) {
    napi_value prototype{};
    // Read the .prototype property directly. napi_get_prototype returns the
    // [[Prototype]] internal slot, which for our constructors is
    // Function.prototype — not where instance methods belong. See #172.
    CHECK_NAPI(napi_get_named_property(env, constructor, "prototype", &prototype));

    CHECK_NAPI(napi_define_properties(env,
                                      prototype,
                                      instanceDescriptors.size(),
                                      instanceDescriptors.data()));
  }

  *result = constructor;
  return napi_ok;
}

napi_status napi_get_property_names(napi_env env,
                                    napi_value object,
                                    napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, object);
  CHECK_ARG(env, result);

  // JavaScriptCore's `JSObjectCopyPropertyNames` walks the prototype chain, but
  // it does not apply the shadowing rule: `JSObject::getPropertyNames` calls
  // `getOwnPropertyNames` per level with `DontEnumPropertiesMode::Exclude`, so
  // a non-enumerable own property is never added to the array and so cannot
  // suppress a same-named enumerable property further up the chain. The
  // inherited name is reported where `for...in` correctly omits it. Use the
  // shared prototype-chain walk instead. It is written against the public
  // `napi_*` surface and so cannot reach `napi_set_last_error`; do it here,
  // since `CHECK_NAPI` only propagates the status and the preceding call inside
  // the walk will have cleared the last error. The success path likewise has to
  // clear it, so that a rejection recorded by an earlier call does not survive
  // as the last error of a call that succeeded.
  const napi_status status{napi_shared::GetEnumerablePropertyNames(env, object, result, env->property_name_intrinsics)};
  if (status != napi_ok) {
    return napi_set_last_error(env, status);
  }

  return napi_clear_last_error(env);
}

napi_status napi_set_property(napi_env env,
                              napi_value object,
                              napi_value key,
                              napi_value value) {
  CHECK_ENV(env);
  CHECK_ARG(env, key);
  CHECK_ARG(env, value);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  JSObjectSetPropertyForKey(
    env->context,
    target,
    ToJSValue(key),
    ToJSValue(value),
    kJSPropertyAttributeNone,
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_has_property(napi_env env,
                              napi_value object,
                              napi_value key,
                              bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  CHECK_ARG(env, key);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  *result = JSObjectHasPropertyForKey(
    env->context,
    target,
    ToJSValue(key),
    &exception);
  CHECK_JSC(env, exception);
  return napi_ok;
}

napi_status napi_get_property(napi_env env,
                              napi_value object,
                              napi_value key,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, key);
  CHECK_ARG(env, result);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  *result = ToNapi(JSObjectGetPropertyForKey(
    env->context,
    target,
    ToJSValue(key),
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_delete_property(napi_env env,
                                 napi_value object,
                                 napi_value key,
                                 bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  CHECK_ARG(env, key);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  *result = JSObjectDeletePropertyForKey(
    env->context,
    target,
    ToJSValue(key),
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

NAPI_EXTERN napi_status napi_has_own_property(napi_env env,
                                              napi_value object,
                                              napi_value key,
                                              bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  napi_value global{}, object_ctor{}, function{}, value{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "Object", &object_ctor));
  CHECK_NAPI(napi_get_named_property(env, object_ctor, "hasOwnProperty", &function));
  CHECK_NAPI(napi_call_function(env, object_ctor, function, 0, nullptr, &value));
  *result = JSValueToBoolean(env->context, ToJSValue(value));

  return napi_ok;
}

napi_status napi_set_named_property(napi_env env,
                                    napi_value object,
                                    const char* utf8name,
                                    napi_value value) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, utf8name);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  JSObjectSetProperty(
    env->context,
    target,
    JSString(utf8name),
    ToJSValue(value),
    kJSPropertyAttributeNone,
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_has_named_property(napi_env env,
                                    napi_value object,
                                    const char* utf8name,
                                    bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  CHECK_ARG(env, utf8name);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  *result = JSObjectHasProperty(
    env->context,
    target,
    JSString(utf8name));

  return napi_ok;
}

napi_status napi_get_named_property(napi_env env,
                                    napi_value object,
                                    const char* utf8name,
                                    napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  CHECK_ARG(env, utf8name);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  *result = ToNapi(JSObjectGetProperty(
    env->context,
    target,
    JSString(utf8name),
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_set_element(napi_env env,
                             napi_value object,
                             uint32_t index,
                             napi_value value) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  JSObjectSetPropertyAtIndex(
    env->context,
    target,
    index,
    ToJSValue(value),
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_has_element(napi_env env,
                             napi_value object,
                             uint32_t index,
                             bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  JSValueRef value{JSObjectGetPropertyAtIndex(
    env->context,
    target,
    index,
    &exception)};
  CHECK_JSC(env, exception);

  *result = !JSValueIsUndefined(env->context, value);
  return napi_ok;
}

napi_status napi_get_element(napi_env env,
                             napi_value object,
                             uint32_t index,
                             napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  JSValueRef exception{};
  *result = ToNapi(JSObjectGetPropertyAtIndex(
    env->context,
    target,
    index,
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_delete_element(napi_env env,
                                napi_value object,
                                uint32_t index,
                                bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  JSObjectRef target{};
  CHECK_NAPI(ToJSObjectCoerced(env, object, &target));

  napi_value index_value{ToNapi(JSValueMakeNumber(env->context, index))};

  JSValueRef exception{};
  JSString index_str{ToJSString(env, index_value, &exception)};
  CHECK_JSC(env, exception);

  *result = JSObjectDeleteProperty(
    env->context,
    target,
    index_str,
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_define_properties(napi_env env,
                                   napi_value object,
                                   size_t property_count,
                                   const napi_property_descriptor* properties) {
  CHECK_ENV(env);
  if (property_count > 0) {
    CHECK_ARG(env, properties);
  }

  for (size_t i = 0; i < property_count; i++) {
    const napi_property_descriptor* p{properties + i};

    // ToPropertyDescriptor reads fields through the prototype chain, so a descriptor that inherits
    // from Object.prototype would pick up, and store through, accessors that script defined there.
    napi_value descriptor{};
    CHECK_NAPI(napi_create_object(env, &descriptor));
    JSObjectSetPrototype(env->context, ToJSObject(env, descriptor), JSValueMakeNull(env->context));

    napi_value configurable{};
    CHECK_NAPI(napi_get_boolean(env, (p->attributes & napi_configurable), &configurable));
    CHECK_NAPI(napi_set_named_property(env, descriptor, "configurable", configurable));

    napi_value enumerable{};
    CHECK_NAPI(napi_get_boolean(env, (p->attributes & napi_configurable), &enumerable));
    CHECK_NAPI(napi_set_named_property(env, descriptor, "enumerable", enumerable));

    if (p->getter != nullptr || p->setter != nullptr) {
      if (p->getter != nullptr) {
        napi_value getter{};
        CHECK_NAPI(napi_create_function(env, p->utf8name, NAPI_AUTO_LENGTH, p->getter, p->data, &getter));
        CHECK_NAPI(napi_set_named_property(env, descriptor, "get", getter));
      }
      if (p->setter != nullptr) {
        napi_value setter{};
        CHECK_NAPI(napi_create_function(env, p->utf8name, NAPI_AUTO_LENGTH, p->setter, p->data, &setter));
        CHECK_NAPI(napi_set_named_property(env, descriptor, "set", setter));
      }
    } else if (p->method != nullptr) {
      napi_value method{};
      CHECK_NAPI(napi_create_function(env, p->utf8name, NAPI_AUTO_LENGTH, p->method, p->data, &method));
      CHECK_NAPI(napi_set_named_property(env, descriptor, "value", method));
    } else {
      RETURN_STATUS_IF_FALSE(env, p->value != nullptr, napi_invalid_arg);

      napi_value writable{};
      CHECK_NAPI(napi_get_boolean(env, (p->attributes & napi_writable), &writable));
      CHECK_NAPI(napi_set_named_property(env, descriptor, "writable", writable));

      CHECK_NAPI(napi_set_named_property(env, descriptor, "value", p->value));
    }

    napi_value propertyName{};
    if (p->utf8name == nullptr) {
      propertyName = p->name;
    } else {
      CHECK_NAPI(napi_create_string_utf8(env, p->utf8name, NAPI_AUTO_LENGTH, &propertyName));
    }

    napi_value global{}, object_ctor{}, function{};
    CHECK_NAPI(napi_get_global(env, &global));
    CHECK_NAPI(napi_get_named_property(env, global, "Object", &object_ctor));
    CHECK_NAPI(napi_get_named_property(env, object_ctor, "defineProperty", &function));

    napi_value args[] = { object, propertyName, descriptor };
    CHECK_NAPI(napi_call_function(env, object_ctor, function, 3, args, nullptr));
  }

  return napi_ok;
}

napi_status napi_is_array(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  *result = JSValueIsArray(
    env->context,
    ToJSValue(value));
  return napi_ok;
}

napi_status napi_get_array_length(napi_env env,
                                  napi_value value,
                                  uint32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  RETURN_STATUS_IF_FALSE(env, JSValueIsArray(env->context, ToJSValue(value)), napi_array_expected);

  JSValueRef exception{};
  JSValueRef length = JSObjectGetProperty(
    env->context,
    ToJSObject(env, value),
    JSString("length"),
    &exception);
  CHECK_JSC(env, exception);

  *result = static_cast<uint32_t>(JSValueToNumber(env->context, length, &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_strict_equals(napi_env env,
                               napi_value lhs,
                               napi_value rhs,
                               bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, lhs);
  CHECK_ARG(env, rhs);
  CHECK_ARG(env, result);
  *result = JSValueIsStrictEqual(
    env->context,
    ToJSValue(lhs),
    ToJSValue(rhs));
  return napi_ok;
}

napi_status napi_get_prototype(napi_env env,
                               napi_value object,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, object);
  CHECK_ARG(env, result);

  // `JSObjectGetPrototype` already yields a JSValueRef, and that value is
  // `null` at the top of a prototype chain. Running it through
  // `JSValueToObject` threw "TypeError: null is not an object" there instead of
  // reporting the end of the chain, which made the chain impossible to walk.
  // V8 likewise returns the raw prototype value.
  //
  // The conversion belongs on the argument rather than the result. V8 coerces
  // there (`CHECK_TO_OBJECT`), so a primitive yields its wrapper's prototype
  // and only `null`/`undefined` are rejected. Passing the argument straight to
  // `ToJSObject` instead would assert in debug and, in release, reinterpret a
  // non-object `JSValueRef` as a `JSObjectRef` -- so a primitive was undefined
  // behaviour rather than a status.
  const JSValueRef value{ToJSValue(object)};
  if (JSValueIsNull(env->context, value) || JSValueIsUndefined(env->context, value)) {
    return napi_set_last_error(env, napi_object_expected);
  }

  JSValueRef exception{};
  const JSObjectRef self{JSValueToObject(env->context, value, &exception)};
  CHECK_JSC(env, exception);

  *result = ToNapi(JSObjectGetPrototype(env->context, self));

  return napi_clear_last_error(env);
}

napi_status napi_create_object(napi_env env, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSObjectMake(env->context, nullptr, nullptr));
  return napi_ok;
}

napi_status napi_create_array(napi_env env, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  *result = ToNapi(JSObjectMakeArray(env->context, 0, nullptr, &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_create_array_with_length(napi_env env,
                                          size_t length,
                                          napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  JSObjectRef array = JSObjectMakeArray(
    env->context,
    0,
    nullptr,
    &exception);
  CHECK_JSC(env, exception);

  JSObjectSetProperty(
    env->context,
    array,
    JSString("length"),
    JSValueMakeNumber(env->context, static_cast<double>(length)),
    kJSPropertyAttributeNone,
    &exception);
  CHECK_JSC(env, exception);

  *result = ToNapi(array);
  return napi_ok;
}

napi_status napi_create_string_latin1(napi_env env,
                                      const char* str,
                                      size_t length,
                                      napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeString(
    env->context,
    JSString(str, length)));
  return napi_ok;
}

napi_status napi_create_string_utf8(napi_env env,
                                    const char* str,
                                    size_t length,
                                    napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeString(
    env->context,
    JSString(str, length)));
  return napi_ok;
}

napi_status napi_create_string_utf16(napi_env env,
                                     const char16_t* str,
                                     size_t length,
                                     napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  static_assert(sizeof(char16_t) == sizeof(JSChar));
  *result = ToNapi(JSValueMakeString(
    env->context,
    JSString(reinterpret_cast<const JSChar*>(str), length)));
  return napi_ok;
}

napi_status napi_create_double(napi_env env,
                               double value,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeNumber(env->context, value));
  return napi_ok;
}

napi_status napi_create_int32(napi_env env,
                              int32_t value,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeNumber(env->context, static_cast<double>(value)));
  return napi_ok;
}

napi_status napi_create_uint32(napi_env env,
                               uint32_t value,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeNumber(env->context, static_cast<double>(value)));
  return napi_ok;
}

napi_status napi_create_int64(napi_env env,
                              int64_t value,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeNumber(env->context, static_cast<double>(value)));
  return napi_ok;
}

napi_status napi_get_boolean(napi_env env, bool value, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeBoolean(env->context, value));
  return napi_ok;
}

napi_status napi_create_symbol(napi_env env,
                               napi_value description,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  napi_value global{}, symbol_func{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "Symbol", &symbol_func));
  CHECK_NAPI(napi_call_function(env, global, symbol_func, 1, &description, result));
  return napi_ok;
}

napi_status napi_create_error(napi_env env,
                              napi_value code,
                              napi_value msg,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, msg);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  JSValueRef args[] = { ToJSValue(msg) };
  napi_value error = ToNapi(JSObjectMakeError(env->context, 1, args, &exception));
  CHECK_JSC(env, exception);

  CHECK_NAPI(napi_set_error_code(env, error, code, nullptr));

  *result = error;
  return napi_ok;
}

napi_status napi_create_type_error(napi_env env,
                                   napi_value code,
                                   napi_value msg,
                                   napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, msg);
  CHECK_ARG(env, result);

  napi_value global{}, error_ctor{}, error{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "TypeError", &error_ctor));
  CHECK_NAPI(napi_new_instance(env, error_ctor, 1, &msg, &error));
  CHECK_NAPI(napi_set_error_code(env, error, code, nullptr));

  *result = error;
  return napi_ok;
}

napi_status napi_create_range_error(napi_env env,
                                    napi_value code,
                                    napi_value msg,
                                    napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, msg);
  CHECK_ARG(env, result);

  napi_value global{}, error_ctor{}, error{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "RangeError", &error_ctor));
  CHECK_NAPI(napi_new_instance(env, error_ctor, 1, &msg, &error));
  CHECK_NAPI(napi_set_error_code(env, error, code, nullptr));

  *result = error;
  return napi_ok;
}

napi_status napi_typeof(napi_env env, napi_value value, napi_valuetype* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSType valueType = JSValueGetType(env->context, ToJSValue(value));
  switch (valueType) {
    case kJSTypeUndefined: *result = napi_undefined; break;
    case kJSTypeNull: *result = napi_null; break;
    case kJSTypeBoolean: *result = napi_boolean; break;
    case kJSTypeNumber: *result = napi_number; break;
    case kJSTypeString: *result = napi_string; break;
    case kJSTypeSymbol: *result = napi_symbol; break;
#if defined(JSR_JSC_HAS_BIGINT_C_API)
    case kJSTypeBigInt: *result = napi_bigint; break;
#endif
    default: {
      // Older JSC (e.g. jsc-android) does not report kJSTypeBigInt through JSValueGetType, so detect
      // BigInt with the cached `typeof v === 'bigint'` predicate before treating value as an object.
      if (env->bigint_supported && !env->value_type_reports_bigint && env->is_bigint_function != nullptr) {
        JSValueRef arg = ToJSValue(value);
        JSValueRef exception = nullptr;
        JSObjectRef predicate = JSValueToObject(env->context, env->is_bigint_function, &exception);
        if (exception == nullptr && predicate != nullptr) {
          JSValueRef matched = JSObjectCallAsFunction(env->context, predicate, nullptr, 1, &arg, &exception);
          if (exception == nullptr && JSValueToBoolean(env->context, matched)) {
            *result = napi_bigint;
            break;
          }
        }
      }
      JSObjectRef object{ToJSObject(env, value)};
      // Consult JSObjectIsConstructor in addition to JSObjectIsFunction: some JSC builds (e.g.
      // libjavascriptcoregtk) report constructors created via JSObjectMakeConstructor -- such as
      // node-addon-api DefineClass constructors -- as not-a-function, which would otherwise be
      // classified as napi_object and make Napi IsFunction() reject otherwise-valid constructors
      // (see issue #194).
      if (JSObjectIsFunction(env->context, object) || JSObjectIsConstructor(env->context, object)) {
        *result = napi_function;
      } else {
        NativeInfo* info = NativeInfo::Get<NativeInfo>(object);
        if (info != nullptr && info->Type() == NativeType::External) {
          *result = napi_external;
        } else {
          *result = napi_object;
        }
      }
      break;
    }
  }

  return napi_ok;
}

napi_status napi_get_undefined(napi_env env, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeUndefined(env->context));
  return napi_ok;
}

napi_status napi_get_null(napi_env env, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeNull(env->context));
  return napi_ok;
}

napi_status napi_get_cb_info(napi_env env,              // [in] NAPI environment handle
                             napi_callback_info cbinfo, // [in] Opaque callback-info handle
                             size_t* argc,              // [in-out] Specifies the size of the provided argv array
                                                        // and receives the actual count of args.
                             napi_value* argv,          // [out] Array of values
                             napi_value* this_arg,      // [out] Receives the JS 'this' arg for the call
                             void** data) {             // [out] Receives the data pointer for the callback.
  CHECK_ENV(env);
  CHECK_ARG(env, cbinfo);

  if (argv != nullptr) {
    CHECK_ARG(env, argc);

    size_t i{0};
    size_t min{std::min(*argc, static_cast<size_t>(cbinfo->argc))};

    for (; i < min; i++) {
      argv[i] = cbinfo->argv[i];
    }

    if (i < *argc) {
      for (; i < *argc; i++) {
        argv[i] = ToNapi(JSValueMakeUndefined(env->context));
      }
    }
  }

  if (argc != nullptr) {
    *argc = cbinfo->argc;
  }

  if (this_arg != nullptr) {
    *this_arg = cbinfo->thisArg;
  }

  if (data != nullptr) {
    *data = cbinfo->data;
  }

  return napi_ok;
}

napi_status napi_get_new_target(napi_env env,
                                napi_callback_info cbinfo,
                                napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, cbinfo);
  CHECK_ARG(env, result);

  *result = cbinfo->newTarget;
  return napi_ok;
}

napi_status napi_call_function(napi_env env,
                               napi_value recv,
                               napi_value func,
                               size_t argc,
                               const napi_value* argv,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, recv);
  if (argc > 0) {
    CHECK_ARG(env, argv);
  }

  CHECK_ARG(env, func);
  if (!JSValueIsObject(env->context, ToJSValue(func)) || !JSObjectIsFunction(env->context, ToJSObject(env, func))) {
    return napi_set_last_error(env, napi_function_expected);
  }
  // Avoid a heap allocation for the common small argument counts.
  constexpr size_t kStackArgCount = 16;
  JSValueRef stack_args[kStackArgCount];
  std::vector<JSValueRef> heap_args;
  const size_t call_argc = argc + 1;
  JSValueRef* call_args = stack_args;
  if (call_argc > kStackArgCount) {
    heap_args.resize(call_argc);
    call_args = heap_args.data();
  }
  call_args[0] = ToJSValue(recv);
  for (size_t i = 0; i < argc; ++i) {
    call_args[i + 1] = ToJSValue(argv[i]);
  }

  // The C API accepts only an object receiver and otherwise coerces `this`.
  // The captured intrinsic preserves strict receivers without consulting func.call.
  JSValueRef exception{};
  JSValueRef return_value{JSObjectCallAsFunction(
    env->context,
    env->function_prototype_call,
    ToJSObject(env, func),
    call_argc,
    call_args,
    &exception)};
  CHECK_JSC(env, exception);

  if (result != nullptr) {
    *result = ToNapi(return_value);
  }

  return napi_ok;
}

napi_status napi_get_global(napi_env env, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = ToNapi(JSContextGetGlobalObject(env->context));
  return napi_ok;
}

// Node-API v6: per-environment instance data. The finalizer (if any) runs when the env is torn down
// (see ~napi_env__).
napi_status napi_set_instance_data(napi_env env,
                                   void* data,
                                   napi_finalize finalize_cb,
                                   void* finalize_hint) {
  CHECK_ENV(env);
  env->instance_data = data;
  env->instance_data_finalize_cb = finalize_cb;
  env->instance_data_finalize_hint = finalize_hint;
  return napi_ok;
}

napi_status napi_get_instance_data(napi_env env, void** data) {
  CHECK_ENV(env);
  CHECK_ARG(env, data);
  *data = env->instance_data;
  return napi_ok;
}

//=============================================================================
// Node-API v6 BigInt + v7 ArrayBuffer detach (JavaScriptCore)
//
// The JSC public C API only ships BigInt create functions on macOS 15+/iOS 18+, and ships no
// ArrayBuffer-detach call at all. The JS-level BigInt global, however, has been in JSC since ~2018,
// and ArrayBuffer.prototype.transfer() (ES2024) detaches a buffer -- both reachable through the
// public C API. So: BigInt uses the native C API where available and the JS BigInt global otherwise;
// detach uses transfer(). Extraction (get_value_bigint_*) is always string/round-trip based, since
// the C API has no BigInt readers.
//=============================================================================

namespace {

// Call BigInt.asIntN(64, value) / BigInt.asUintN(64, value); yields the low 64 bits as a BigInt.
// Reported when the underlying JSC build has no BigInt (e.g. jsc-android ~2020). Matches the Chakra
// backend: a JS-catchable ENOTSUP error per the Node-API feature-detection pattern.
napi_status napi_bigint_unsupported(napi_env env) {
  CHECK_NAPI(napi_throw_error(env, "ENOTSUP",
      "BigInt is not supported by the underlying JavaScript engine."));
  return napi_set_last_error(env, napi_pending_exception);
}

napi_status BigIntLow64(napi_env env, napi_value value, JSValueRef method, JSValueRef* low) {
  if (!env->bigint_supported) {
    return napi_bigint_unsupported(env);
  }
  JSValueRef exception{};
  JSObjectRef bigIntObj = JSValueToObject(env->context, env->bigint_constructor, &exception);
  CHECK_JSC(env, exception);
  JSObjectRef fnObj = JSValueToObject(env->context, method, &exception);
  CHECK_JSC(env, exception);
  JSValueRef args[2] = {JSValueMakeNumber(env->context, 64), ToJSValue(value)};
  *low = JSObjectCallAsFunction(env->context, fnObj, bigIntObj, 2, args, &exception);
  CHECK_JSC(env, exception);
  return napi_ok;
}

// value.toString(radix) for a BigInt primitive (boxes the primitive, then calls toString).
napi_status BigIntToString(napi_env env, napi_value value, int radix, std::string* out) {
  if (!env->bigint_supported) {
    return napi_bigint_unsupported(env);
  }
  JSValueRef exception{};
  JSObjectRef boxed = JSValueToObject(env->context, ToJSValue(value), &exception);
  CHECK_JSC(env, exception);
  JSObjectRef toStringFn = JSValueToObject(env->context, env->bigint_prototype_to_string, &exception);
  CHECK_JSC(env, exception);
  JSValueRef radixArg = JSValueMakeNumber(env->context, radix);
  JSValueRef str = JSObjectCallAsFunction(env->context, toStringFn, boxed, 1, &radixArg, &exception);
  CHECK_JSC(env, exception);
  JSStringRef jsStr = JSValueToStringCopy(env->context, str, &exception);
  CHECK_JSC(env, exception);
  size_t cap = JSStringGetMaximumUTF8CStringSize(jsStr);
  out->resize(cap);
  size_t written = JSStringGetUTF8CString(jsStr, out->data(), cap);
  JSStringRelease(jsStr);
  if (written > 0) out->resize(written - 1);  // drop the trailing NUL
  return napi_ok;
}

// Use captured intrinsics rather than consulting the mutable BigInt global.
napi_status BigIntFromString(napi_env env, const std::string& text, bool negate, napi_value* result) {
  if (!env->bigint_supported) {
    return napi_bigint_unsupported(env);
  }
  JSValueRef exception{};
  JSObjectRef constructor = JSValueToObject(env->context, env->bigint_constructor, &exception);
  CHECK_JSC(env, exception);
  JSValueRef argument = JSValueMakeString(env->context, JSString(text.c_str()));
  JSValueRef big = JSObjectCallAsFunction(env->context, constructor, nullptr, 1, &argument, &exception);
  CHECK_JSC(env, exception);
  if (negate) {
    JSObjectRef negateFn = JSValueToObject(env->context, env->bigint_negate, &exception);
    CHECK_JSC(env, exception);
    big = JSObjectCallAsFunction(env->context, negateFn, nullptr, 1, &big, &exception);
    CHECK_JSC(env, exception);
  }
  *result = ToNapi(big);
  return napi_ok;
}

}  // namespace

napi_status napi_create_bigint_int64(napi_env env, int64_t value, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
#if defined(JSR_JSC_HAS_BIGINT_C_API)
  if (__builtin_available(macOS 15.0, iOS 18.0, tvOS 18.0, watchOS 11.0, visionOS 2.0, *)) {
    JSValueRef exception{};
    JSValueRef big = JSBigIntCreateWithInt64(env->context, value, &exception);
    CHECK_JSC(env, exception);
    *result = ToNapi(big);
    return napi_ok;
  }
#endif
  return BigIntFromString(env, std::to_string(value), false, result);
}

napi_status napi_create_bigint_uint64(napi_env env, uint64_t value, napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
#if defined(JSR_JSC_HAS_BIGINT_C_API)
  if (__builtin_available(macOS 15.0, iOS 18.0, tvOS 18.0, watchOS 11.0, visionOS 2.0, *)) {
    JSValueRef exception{};
    JSValueRef big = JSBigIntCreateWithUInt64(env->context, value, &exception);
    CHECK_JSC(env, exception);
    *result = ToNapi(big);
    return napi_ok;
  }
#endif
  return BigIntFromString(env, std::to_string(value), false, result);
}

napi_status napi_create_bigint_words(napi_env env,
                                     int sign_bit,
                                     size_t word_count,
                                     const uint64_t* words,
                                     napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  // Match Node/V8 limits *before* touching the (possibly under-sized) words buffer: beyond INT_MAX
  // it's napi_invalid_arg; beyond the engine's BigInt size limit it's a RangeError.
  if (word_count > static_cast<size_t>(INT_MAX)) {
    return napi_set_last_error(env, napi_invalid_arg);
  }
  if (word_count > (static_cast<size_t>(1) << 24)) {  // ~ kMaxBigIntLengthBits / 64
    napi_throw_range_error(env, nullptr, "Maximum BigInt size exceeded");
    return napi_set_last_error(env, napi_pending_exception);
  }
  if (word_count > 0) {
    CHECK_ARG(env, words);
  }
  // Big-endian hex from the little-endian words (words[0] is the least-significant 64 bits).
  std::string hex;
  for (size_t i = word_count; i-- > 0;) {
    char buf[17];
    snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(words[i]));
    hex += buf;
  }
  if (hex.empty()) {
    hex = "0";
  }
  return BigIntFromString(env, "0x" + hex, sign_bit != 0, result);
}

napi_status napi_get_value_bigint_int64(napi_env env,
                                        napi_value value,
                                        int64_t* result,
                                        bool* lossless) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);
  CHECK_ARG(env, lossless);
  JSValueRef low{};
  CHECK_NAPI(BigIntLow64(env, value, env->bigint_as_int_n, &low));
  std::string decimal;
  CHECK_NAPI(BigIntToString(env, ToNapi(low), 10, &decimal));
  *result = static_cast<int64_t>(strtoll(decimal.c_str(), nullptr, 10));
  *lossless = JSValueIsStrictEqual(env->context, ToJSValue(value), low);
  return napi_ok;
}

napi_status napi_get_value_bigint_uint64(napi_env env,
                                         napi_value value,
                                         uint64_t* result,
                                         bool* lossless) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);
  CHECK_ARG(env, lossless);
  JSValueRef low{};
  CHECK_NAPI(BigIntLow64(env, value, env->bigint_as_uint_n, &low));
  std::string decimal;
  CHECK_NAPI(BigIntToString(env, ToNapi(low), 10, &decimal));
  *result = static_cast<uint64_t>(strtoull(decimal.c_str(), nullptr, 10));
  *lossless = JSValueIsStrictEqual(env->context, ToJSValue(value), low);
  return napi_ok;
}

napi_status napi_get_value_bigint_words(napi_env env,
                                        napi_value value,
                                        int* sign_bit,
                                        size_t* word_count,
                                        uint64_t* words) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, word_count);
  std::string hex;
  CHECK_NAPI(BigIntToString(env, value, 16, &hex));
  bool negative = !hex.empty() && hex[0] == '-';
  std::string digits = negative ? hex.substr(1) : hex;
  if (digits == "0") {
    digits.clear();
  }
  size_t needed = (digits.length() + 15) / 16;
  if (words == nullptr) {
    *word_count = needed;
    return napi_ok;
  }
  if (sign_bit != nullptr) {
    *sign_bit = negative ? 1 : 0;
  }
  size_t capacity = *word_count;
  *word_count = needed;
  for (size_t w = 0; w < needed && w < capacity; ++w) {
    size_t end = digits.length() - w * 16;
    size_t start = end >= 16 ? end - 16 : 0;
    std::string chunk = digits.substr(start, end - start);
    words[w] = static_cast<uint64_t>(strtoull(chunk.c_str(), nullptr, 16));
  }
  return napi_ok;
}

napi_status napi_detach_arraybuffer(napi_env env, napi_value arraybuffer) {
  CHECK_ENV(env);
  CHECK_ARG(env, arraybuffer);
  JSObjectRef ab = ToJSObject(env, arraybuffer);
  JSValueRef exception{};
  if (env->arraybuffer_transfer == nullptr) {
    // ArrayBuffer.prototype.transfer() (ES2024) is the only public-API detach path; if the engine
    // predates it (older jsc-android), throw a catchable ENOTSUP so JS land can polyfill.
    napi_throw_error(env, "ENOTSUP",
                     "ArrayBuffer detach is not supported by the underlying JavaScript engine.");
    return napi_set_last_error(env, napi_pending_exception);
  }
  JSObjectRef transferFn = JSValueToObject(env->context, env->arraybuffer_transfer, &exception);
  CHECK_JSC(env, exception);
  JSObjectCallAsFunction(env->context, transferFn, ab, 0, nullptr, &exception);  // detaches `ab`
  CHECK_JSC(env, exception);

  // Some JSC C-API builds keep an ArrayBuffer attached after its backing
  // pointer has been exposed to native code. Node-API permits engines to impose
  // detachability conditions, but a successful status must mean the requested
  // detach actually happened.
  bool detached = false;
  CHECK_NAPI(napi_is_detached_arraybuffer(env, arraybuffer, &detached));
  if (!detached) {
    return napi_set_last_error(env, napi_detachable_arraybuffer_expected);
  }
  return napi_ok;
}

napi_status napi_is_detached_arraybuffer(napi_env env, napi_value arraybuffer, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, arraybuffer);
  CHECK_ARG(env, result);
  bool is_arraybuffer{};
  CHECK_NAPI(napi_is_arraybuffer(env, arraybuffer, &is_arraybuffer));
  if (!is_arraybuffer) {
    *result = false;
    return napi_ok;
  }
  JSObjectRef ab = ToJSObject(env, arraybuffer);
  JSValueRef exception{};
  if (env->arraybuffer_detached_getter != nullptr) {
    JSObjectRef getter = JSValueToObject(env->context, env->arraybuffer_detached_getter, &exception);
    CHECK_JSC(env, exception);
    JSValueRef detached = JSObjectCallAsFunction(env->context, getter, ab, 0, nullptr, &exception);
    CHECK_JSC(env, exception);
    *result = JSValueToBoolean(env->context, detached);
  } else {
    // Some JSC C-API releases expose transfer() before the standards-track
    // `detached` getter, and may keep returning the former backing-store
    // address after transfer. ArrayBuffer.prototype.slice performs the
    // ECMAScript detached-buffer check before copying; a zero-argument call is
    // non-mutating and still succeeds for a valid attached zero-length buffer.
    JSValueRef sliceException{};
    if (env->arraybuffer_slice == nullptr) {
      return napi_set_last_error(env, napi_generic_failure);
    }
    JSObjectRef sliceFn = JSValueToObject(env->context, env->arraybuffer_slice, &sliceException);
    CHECK_JSC(env, sliceException);
    JSObjectCallAsFunction(env->context, sliceFn, ab, 0, nullptr, &sliceException);
    *result = sliceException != nullptr;
  }
  return napi_ok;
}

napi_status napi_throw(napi_env env, napi_value error) {
  CHECK_ENV(env);
  napi_status status{napi_set_exception(env, ToJSValue(error))};
  assert(status == napi_pending_exception);
  return napi_ok;
}

napi_status napi_throw_error(napi_env env,
                             const char* code,
                             const char* msg) {
  CHECK_ENV(env);
  napi_value code_value{ToNapi(JSValueMakeString(env->context, JSString(code)))};
  napi_value msg_value{ToNapi(JSValueMakeString(env->context, JSString(msg)))};
  napi_value error{};
  CHECK_NAPI(napi_create_error(env, code_value, msg_value, &error));
  return napi_throw(env, error);
}

napi_status napi_throw_type_error(napi_env env,
                                  const char* code,
                                  const char* msg) {
  CHECK_ENV(env);
  napi_value code_value{ToNapi(JSValueMakeString(env->context, JSString(code)))};
  napi_value msg_value{ToNapi(JSValueMakeString(env->context, JSString(msg)))};
  napi_value error{};
  CHECK_NAPI(napi_create_type_error(env, code_value, msg_value, &error));
  return napi_throw(env, error);
}

napi_status napi_throw_range_error(napi_env env,
                                   const char* code,
                                   const char* msg) {
  CHECK_ENV(env);
  napi_value code_value{ToNapi(JSValueMakeString(env->context, JSString(code)))};
  napi_value msg_value{ToNapi(JSValueMakeString(env->context, JSString(msg)))};
  napi_value error{};
  CHECK_NAPI(napi_create_range_error(env, code_value, msg_value, &error));
  return napi_throw(env, error);
}

napi_status napi_is_error(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  napi_value global{}, error_ctor{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "Error", &error_ctor));
  CHECK_NAPI(napi_instanceof(env, value, error_ctor, result));

  return napi_ok;
}

napi_status napi_get_value_double(napi_env env, napi_value value, double* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  *result = JSValueToNumber(env->context, ToJSValue(value), &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_get_value_int32(napi_env env, napi_value value, int32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};

  double num = JSValueToNumber(env->context, ToJSValue(value), &exception);
  CHECK_JSC(env, exception);

  if (std::isfinite(num)) {
    *result = static_cast<int32_t>(num);
  } else {
    *result = 0;
  }
  return napi_ok;
}

napi_status napi_get_value_uint32(napi_env env, napi_value value, uint32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};

  double num = JSValueToNumber(env->context, ToJSValue(value), &exception);
  CHECK_JSC(env, exception);

  if (std::isfinite(num)) {
    *result = static_cast<uint32_t>(num);
  } else {
    *result = 0;
  }
  return napi_ok;
}

napi_status napi_get_value_int64(napi_env env, napi_value value, int64_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  double number = JSValueToNumber(env->context, ToJSValue(value), &exception);
  CHECK_JSC(env, exception);

  if (std::isfinite(number)) {
    *result = static_cast<int64_t>(number);
  } else {
    *result = 0;
  }

  return napi_ok;
}

napi_status napi_get_value_bool(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);
  *result = JSValueToBoolean(env->context, ToJSValue(value));
  return napi_ok;
}

// Copies a JavaScript string into a LATIN-1 string buffer. The result is the
// number of bytes (excluding the null terminator) copied into buf.
// A sufficient buffer size should be greater than the length of string,
// reserving space for null terminator.
// If bufsize is insufficient, the string will be truncated and null terminated.
// If buf is NULL, this method returns the length of the string (in bytes)
// via the result parameter.
// The result argument is optional unless buf is NULL.
napi_status napi_get_value_string_latin1(napi_env env,
                                         napi_value value,
                                         char* buf,
                                         size_t bufsize,
                                         size_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);

  JSValueRef exception{};
  JSString string{ToJSString(env, value, &exception)};
  CHECK_JSC(env, exception);

  if (buf == nullptr) {
    *result = string.LengthLatin1();
  } else if (bufsize == 0) {
    // No room for any character or the null terminator; report zero and write
    // nothing rather than letting the copy helper underflow bufsize - 1.
    if (result != nullptr) {
      *result = 0;
    }
  } else {
    string.CopyToLatin1(buf, bufsize, result);
  }

  return napi_ok;
}

// Copies a JavaScript string into a UTF-8 string buffer. The result is the
// number of bytes (excluding the null terminator) copied into buf.
// A sufficient buffer size should be greater than the length of string,
// reserving space for null terminator.
// If bufsize is insufficient, the string will be truncated and null terminated.
// If buf is NULL, this method returns the length of the string (in bytes)
// via the result parameter.
// The result argument is optional unless buf is NULL.
napi_status napi_get_value_string_utf8(napi_env env,
                                       napi_value value,
                                       char* buf,
                                       size_t bufsize,
                                       size_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);

  JSValueRef exception{};
  JSString string{ToJSString(env, value, &exception)};
  CHECK_JSC(env, exception);

  if (buf == nullptr) {
    *result = string.LengthUTF8();
  } else if (bufsize == 0) {
    // No room for any byte or the null terminator; report zero and write
    // nothing rather than letting the copy helper underflow bufsize - 1.
    if (result != nullptr) {
      *result = 0;
    }
  } else {
    string.CopyToUTF8(buf, bufsize, result);
  }

  return napi_ok;
}

// Copies a JavaScript string into a UTF-16 string buffer. The result is the
// number of 2-byte code units (excluding the null terminator) copied into buf.
// A sufficient buffer size should be greater than the length of string,
// reserving space for null terminator.
// If bufsize is insufficient, the string will be truncated and null terminated.
// If buf is NULL, this method returns the length of the string (in 2-byte
// code units) via the result parameter.
// The result argument is optional unless buf is NULL.
napi_status napi_get_value_string_utf16(napi_env env,
                                        napi_value value,
                                        char16_t* buf,
                                        size_t bufsize,
                                        size_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);

  JSValueRef exception{};
  JSString string{ToJSString(env, value, &exception)};
  CHECK_JSC(env, exception);

  if (buf == nullptr) {
    *result = string.Length();
  } else if (bufsize == 0) {
    // No room for any code unit or the null terminator; report zero and write
    // nothing rather than letting the copy helper underflow bufsize - 1.
    if (result != nullptr) {
      *result = 0;
    }
  } else {
    static_assert(sizeof(char16_t) == sizeof(JSChar));
    string.CopyTo(reinterpret_cast<JSChar*>(buf), bufsize, result);
  }

  return napi_ok;
}

napi_status napi_coerce_to_bool(napi_env env,
                                napi_value value,
                                napi_value* result) {
  CHECK_ARG(env, result);
  *result = ToNapi(JSValueMakeBoolean(env->context,
    JSValueToBoolean(env->context, ToJSValue(value))));
  return napi_ok;
}

napi_status napi_coerce_to_number(napi_env env,
                                  napi_value value,
                                  napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef jsValue{ToJSValue(value)};
  const JSType type{JSValueGetType(env->context, jsValue)};
  if (type == kJSTypeNumber) {
    *result = value;
    return napi_ok;
  }

  // ECMAScript ToNumber (ECMA-262 7.1.4) throws a TypeError for a BigInt, including one an object's valueOf
  // returns, but JSValueToNumber converts it. So objects and BigInts take unary plus instead.
  // kJSTypeBigInt (macOS 15, iOS 18) follows kJSTypeSymbol and is missing from older headers; older
  // engines report a BigInt as an object.
  JSValueRef exception{};
  if (type == kJSTypeObject || type == static_cast<JSType>(kJSTypeSymbol + 1)) {
    JSValueRef number{JSObjectCallAsFunction(env->context, env->to_number_function, nullptr, 1, &jsValue, &exception)};
    CHECK_JSC(env, exception);
    *result = ToNapi(number);
    return napi_ok;
  }

  double number{JSValueToNumber(env->context, jsValue, &exception)};
  CHECK_JSC(env, exception);

  *result = ToNapi(JSValueMakeNumber(env->context, number));
  return napi_ok;
}

napi_status napi_coerce_to_object(napi_env env,
                                  napi_value value,
                                  napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  *result = ToNapi(JSValueToObject(env->context, ToJSValue(value), &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_coerce_to_string(napi_env env,
                                  napi_value value,
                                  napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  JSString string{ToJSString(env, value, &exception)};
  CHECK_JSC(env, exception);

  *result = ToNapi(JSValueMakeString(env->context, string));
  return napi_ok;
}

napi_status napi_wrap(napi_env env,
                      napi_value js_object,
                      void* native_object,
                      napi_finalize finalize_cb,
                      void* finalize_hint,
                      napi_ref* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, js_object);
  if (result != nullptr) {
    CHECK_ARG(env, finalize_cb);
  }

  WrapperInfo* info{};
  CHECK_NAPI(WrapperInfo::Wrap(env, js_object, &info));
  RETURN_STATUS_IF_FALSE(env, info->Data() == nullptr, napi_invalid_arg);

  info->Data(native_object);

  if (finalize_cb != nullptr) {
    info->AddFinalizer([finalize_cb, finalize_hint](WrapperInfo* info) {
        finalize_cb(info->Env(), info->Data(), finalize_hint);
    });
  }

  if (result != nullptr) {
    CHECK_NAPI(napi_create_reference(env, js_object, 0, result));
  }

  return napi_ok;
}

napi_status napi_unwrap(napi_env env, napi_value js_object, void** result) {
  CHECK_ENV(env);
  CHECK_ARG(env, js_object);

  WrapperInfo* info{};
  CHECK_NAPI(WrapperInfo::Unwrap(env, js_object, &info));
  RETURN_STATUS_IF_FALSE(env, info != nullptr && info->Data() != nullptr, napi_invalid_arg);

  *result = info->Data();
  return napi_ok;
}

napi_status napi_remove_wrap(napi_env env, napi_value js_object, void** result) {
  CHECK_ENV(env);
  CHECK_ARG(env, js_object);

  // REVIEW: Should we remove the wrapper if we are removing finalizers anyway?

  WrapperInfo* info{};
  CHECK_NAPI(WrapperInfo::Unwrap(env, js_object, &info));
  RETURN_STATUS_IF_FALSE(env, info != nullptr && info->Data() != nullptr, napi_invalid_arg);

  if (result)
  {
    *result = info->Data();
  }

  info->Data(nullptr);
  info->RemoveFinalizers();

  return napi_ok;
}

napi_status napi_create_external(napi_env env,
                                 void* data,
                                 napi_finalize finalize_cb,
                                 void* finalize_hint,
                                 napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  CHECK_NAPI(ExternalInfo::Create(env, data, finalize_cb, finalize_hint, result));
  return napi_ok;
}

napi_status napi_get_value_external(napi_env env, napi_value value, void** result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  RETURN_STATUS_IF_FALSE(env, JSValueIsObject(env->context, ToJSValue(value)), napi_invalid_arg);

  ExternalInfo* info = NativeInfo::Get<ExternalInfo>(ToJSObject(env, value));
  *result = (info != nullptr && info->Type() == NativeType::External) ? info->Data() : nullptr;
  return napi_ok;
}

// Set initial_refcount to 0 for a weak reference, >0 for a strong reference.
napi_status napi_create_reference(napi_env env,
                                  napi_value value,
                                  uint32_t initial_refcount,
                                  napi_ref* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  std::unique_ptr<napi_ref__> ref{new napi_ref__{}};
  CHECK_NAPI(ref->init(env, value, initial_refcount));
  *result = ref.release();

  return napi_ok;
}

// Deletes a reference. The referenced value is released, and may be GC'd
// unless there are other references to it.
napi_status napi_delete_reference(napi_env env, napi_ref ref) {
  CHECK_ENV(env);
  CHECK_ARG(env, ref);

  ref->deinit(env);
  delete ref;

  return napi_ok;
}

// Increments the reference count, optionally returning the resulting count.
// After this call the reference will be a strong reference because its refcount
// is >0, and the referenced object is effectively "pinned". If a weak target is
// unavailable, the reference stays at zero and still resolves to NULL.
napi_status napi_reference_ref(napi_env env, napi_ref ref, uint32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, ref);

  CHECK_NAPI(ref->ref(env));
  if (result != nullptr) {
    *result = ref->count();
  }

  return napi_ok;
}

// Decrements the reference count, optionally returning the resulting count.
// If the result is 0 the reference is now weak and the object may be GC'd at
// any time if there are no other references. Calling this when the refcount
// is already 0 results in an error.
napi_status napi_reference_unref(napi_env env, napi_ref ref, uint32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, ref);
  RETURN_STATUS_IF_FALSE(env, ref->count() != 0, napi_generic_failure);

  ref->unref(env);
  if (result != nullptr) {
    *result = ref->count();
  }

  return napi_ok;
}

// Attempts to get a referenced value. If the reference is weak, the value
// might no longer be available, in that case the call is still successful but
// the result is NULL.
napi_status napi_get_reference_value(napi_env env,
                                     napi_ref ref,
                                     napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, ref);
  CHECK_ARG(env, result);

  CHECK_NAPI(ref->value(env, result));
  return napi_ok;
}

// Stub implementation of handle scope apis for JSC.
napi_status napi_open_handle_scope(napi_env env,
                                   napi_handle_scope* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = reinterpret_cast<napi_handle_scope>(1);
  return napi_ok;
}

// Stub implementation of handle scope apis for JSC.
napi_status napi_close_handle_scope(napi_env env,
                                    napi_handle_scope scope) {
  CHECK_ENV(env);
  CHECK_ARG(env, scope);
  return napi_ok;
}

// Stub implementation of handle scope apis for JSC.
napi_status napi_open_escapable_handle_scope(napi_env env,
                                             napi_escapable_handle_scope* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  const size_t token = ++env->next_escapable_scope_token;
  env->open_escapable_scopes.emplace(token, false);
  *result = reinterpret_cast<napi_escapable_handle_scope>(token);
  return napi_ok;
}

// Stub implementation of handle scope apis for JSC.
napi_status napi_close_escapable_handle_scope(napi_env env,
                                              napi_escapable_handle_scope scope) {
  CHECK_ENV(env);
  CHECK_ARG(env, scope);
  const auto it = env->open_escapable_scopes.find(reinterpret_cast<size_t>(scope));
  if (it == env->open_escapable_scopes.end()) {
    return napi_set_last_error(env, napi_invalid_arg);
  }
  env->open_escapable_scopes.erase(it);
  return napi_ok;
}

// JSC roots values independently of any scope, so the escapee is returned as
// is. The scope is still tracked so a second escape is rejected as Node-API
// requires.
napi_status napi_escape_handle(napi_env env,
                               napi_escapable_handle_scope scope,
                               napi_value escapee,
                               napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, scope);
  CHECK_ARG(env, escapee);
  CHECK_ARG(env, result);
  const auto it = env->open_escapable_scopes.find(reinterpret_cast<size_t>(scope));
  if (it == env->open_escapable_scopes.end()) {
    return napi_set_last_error(env, napi_invalid_arg);
  }
  if (it->second) {
    return napi_set_last_error(env, napi_escape_called_twice);
  }
  it->second = true;
  *result = escapee;
  return napi_ok;
}

napi_status napi_new_instance(napi_env env,
                              napi_value constructor,
                              size_t argc,
                              const napi_value* argv,
                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, constructor);
  if (argc > 0) {
    CHECK_ARG(env, argv);
  }
  CHECK_ARG(env, result);
  RETURN_STATUS_IF_FALSE(env,
    JSValueIsObject(env->context, ToJSValue(constructor)) &&
      JSObjectIsConstructor(env->context, ToJSObject(env, constructor)),
    napi_function_expected);

  JSValueRef exception{};
  *result = ToNapi(JSObjectCallAsConstructor(
    env->context,
    ToJSObject(env, constructor),
    argc,
    ToJSValues(argv),
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_instanceof(napi_env env,
                            napi_value object,
                            napi_value constructor,
                            bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, object);
  CHECK_ARG(env, constructor);
  CHECK_ARG(env, result);
  RETURN_STATUS_IF_FALSE(env,
    JSValueIsObject(env->context, ToJSValue(constructor)) &&
      (JSObjectIsFunction(env->context, ToJSObject(env, constructor)) ||
       JSObjectIsConstructor(env->context, ToJSObject(env, constructor))),
    napi_function_expected);

  JSValueRef exception{};
  *result = JSValueIsInstanceOfConstructor(
    env->context,
    ToJSValue(object),
    ToJSObject(env, constructor),
    &exception);
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_is_exception_pending(napi_env env, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  *result = (env->last_exception != nullptr);
  return napi_ok;
}

napi_status napi_get_and_clear_last_exception(napi_env env,
                                              napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  if (env->last_exception == nullptr) {
    return napi_get_undefined(env, result);
  } else {
    *result = ToNapi(env->last_exception);
    env->last_exception = nullptr;
  }

  return napi_clear_last_error(env);
}

napi_status napi_is_arraybuffer(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  JSTypedArrayType type{JSValueGetTypedArrayType(env->context, ToJSValue(value), &exception)};
  CHECK_JSC(env, exception);

  *result = (type == kJSTypedArrayTypeArrayBuffer);
  return napi_ok;
}

napi_status napi_create_arraybuffer(napi_env env,
                                    size_t byte_length,
                                    void** data,
                                    napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  *data = malloc(byte_length);
  JSValueRef exception{};
  *result = ToNapi(JSObjectMakeArrayBufferWithBytesNoCopy(
    env->context,
    *data,
    byte_length,
    [](void* bytes, void* deallocatorContext) {
      free(bytes);
    },
    nullptr,
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_create_external_arraybuffer(napi_env env,
                                             void* external_data,
                                             size_t byte_length,
                                             napi_finalize finalize_cb,
                                             void* finalize_hint,
                                             napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);

  CHECK_NAPI(ExternalArrayBufferInfo::Create(env, external_data, byte_length, finalize_cb, finalize_hint, result));
  return napi_ok;
}

napi_status napi_get_arraybuffer_info(napi_env env,
                                      napi_value arraybuffer,
                                      void** data,
                                      size_t* byte_length) {
  CHECK_ENV(env);
  CHECK_ARG(env, arraybuffer);

  // JSObjectGetArrayBufferBytesPtr may keep returning the former backing-store
  // address after ArrayBuffer.prototype.transfer() detaches a buffer. Normalize
  // the observable Node-API state before consulting those JavaScriptCore C APIs
  // so wrappers cannot retain a dangling pointer.
  bool detached = false;
  CHECK_NAPI(napi_is_detached_arraybuffer(env, arraybuffer, &detached));
  if (detached) {
    if (data != nullptr) {
      *data = nullptr;
    }
    if (byte_length != nullptr) {
      *byte_length = 0;
    }
    return napi_ok;
  }

  JSValueRef exception{};

  if (data != nullptr) {
    *data = JSObjectGetArrayBufferBytesPtr(env->context, ToJSObject(env, arraybuffer), &exception);
    CHECK_JSC(env, exception);
  }

  if (byte_length != nullptr) {
    *byte_length = JSObjectGetArrayBufferByteLength(env->context, ToJSObject(env, arraybuffer), &exception);
    CHECK_JSC(env, exception);
  }

  return napi_ok;
}

napi_status napi_is_typedarray(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  JSValueRef exception{};
  JSTypedArrayType type{JSValueGetTypedArrayType(env->context, ToJSValue(value), &exception)};
  CHECK_JSC(env, exception);

  *result = (type != kJSTypedArrayTypeNone && type != kJSTypedArrayTypeArrayBuffer);
  return napi_ok;
}

napi_status napi_create_typedarray(napi_env env,
                                   napi_typedarray_type type,
                                   size_t length,
                                   napi_value arraybuffer,
                                   size_t byte_offset,
                                   napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, arraybuffer);
  CHECK_ARG(env, result);

  JSTypedArrayType jsType{};
  switch (type) {
    case napi_int8_array:
      jsType = kJSTypedArrayTypeInt8Array;
      break;
    case napi_uint8_array:
      jsType = kJSTypedArrayTypeUint8Array;
      break;
    case napi_uint8_clamped_array:
      jsType = kJSTypedArrayTypeUint8ClampedArray;
      break;
    case napi_int16_array:
      jsType = kJSTypedArrayTypeInt16Array;
      break;
    case napi_uint16_array:
      jsType = kJSTypedArrayTypeUint16Array;
      break;
    case napi_int32_array:
      jsType = kJSTypedArrayTypeInt32Array;
      break;
    case napi_uint32_array:
      jsType = kJSTypedArrayTypeUint32Array;
      break;
    case napi_float32_array:
      jsType = kJSTypedArrayTypeFloat32Array;
      break;
    case napi_float64_array:
      jsType = kJSTypedArrayTypeFloat64Array;
      break;
#if defined(JSR_JSC_HAS_BIGINT_TYPED_ARRAYS)
    case napi_bigint64_array:
      jsType = kJSTypedArrayTypeBigInt64Array;
      break;
    case napi_biguint64_array:
      jsType = kJSTypedArrayTypeBigUint64Array;
      break;
#endif
    default:
      return napi_set_last_error(env, napi_invalid_arg);
  }

  JSValueRef exception{};
  *result = ToNapi(JSObjectMakeTypedArrayWithArrayBufferAndOffset(
    env->context,
    jsType,
    ToJSObject(env, arraybuffer),
    byte_offset,
    length,
    &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_get_typedarray_info(napi_env env,
                                     napi_value typedarray,
                                     napi_typedarray_type* type,
                                     size_t* length,
                                     void** data,
                                     napi_value* arraybuffer,
                                     size_t* byte_offset) {
  CHECK_ENV(env);
  CHECK_ARG(env, typedarray);

  JSValueRef exception{};

  JSObjectRef object{ToJSObject(env, typedarray)};

  if (type != nullptr) {
    JSTypedArrayType typedArrayType{JSValueGetTypedArrayType(env->context, object, &exception)};
    CHECK_JSC(env, exception);

    switch (typedArrayType) {
      case kJSTypedArrayTypeInt8Array:
        *type = napi_int8_array;
        break;
      case kJSTypedArrayTypeUint8Array:
        *type = napi_uint8_array;
        break;
      case kJSTypedArrayTypeUint8ClampedArray:
        *type = napi_uint8_clamped_array;
        break;
      case kJSTypedArrayTypeInt16Array:
        *type = napi_int16_array;
        break;
      case kJSTypedArrayTypeUint16Array:
        *type = napi_uint16_array;
        break;
      case kJSTypedArrayTypeInt32Array:
        *type = napi_int32_array;
        break;
      case kJSTypedArrayTypeUint32Array:
        *type = napi_uint32_array;
        break;
      case kJSTypedArrayTypeFloat32Array:
        *type = napi_float32_array;
        break;
      case kJSTypedArrayTypeFloat64Array:
        *type = napi_float64_array;
        break;
#if defined(JSR_JSC_HAS_BIGINT_TYPED_ARRAYS)
      case kJSTypedArrayTypeBigInt64Array:
        *type = napi_bigint64_array;
        break;
      case kJSTypedArrayTypeBigUint64Array:
        *type = napi_biguint64_array;
        break;
#endif
      default:
        return napi_set_last_error(env, napi_generic_failure);
    }
  }

  if (length != nullptr) {
    *length = JSObjectGetTypedArrayLength(env->context, object, &exception);
    CHECK_JSC(env, exception);
  }

  if (data != nullptr || byte_offset != nullptr) {
    size_t data_byte_offset{JSObjectGetTypedArrayByteOffset(env->context, object, &exception)};
    CHECK_JSC(env, exception);

    if (data != nullptr) {
      *data = static_cast<uint8_t*>(JSObjectGetTypedArrayBytesPtr(env->context, object, &exception)) + data_byte_offset;
      CHECK_JSC(env, exception);
    }

    if (byte_offset != nullptr) {
      *byte_offset = data_byte_offset;
    }
  }

  if (arraybuffer != nullptr) {
    *arraybuffer = ToNapi(JSObjectGetTypedArrayBuffer(env->context, object, &exception));
    CHECK_JSC(env, exception);
  }

  return napi_ok;
}

napi_status napi_create_dataview(napi_env env,
                                 size_t byte_length,
                                 napi_value arraybuffer,
                                 size_t byte_offset,
                                 napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, arraybuffer);
  CHECK_ARG(env, result);

  napi_value global{}, dataview_ctor{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "DataView", &dataview_ctor));

  napi_value byte_offset_value{}, byte_length_value{};
  napi_create_double(env, static_cast<double>(byte_offset), &byte_offset_value);
  napi_create_double(env, static_cast<double>(byte_length), &byte_length_value);
  napi_value args[] = { arraybuffer, byte_offset_value, byte_length_value };
  CHECK_NAPI(napi_new_instance(env, dataview_ctor, 3, args, result));

  return napi_ok;
}

napi_status napi_is_dataview(napi_env env, napi_value value, bool* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, value);
  CHECK_ARG(env, result);

  napi_value global{}, dataview_ctor{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "DataView", &dataview_ctor));
  CHECK_NAPI(napi_instanceof(env, value, dataview_ctor, result));

  return napi_ok;
}

napi_status napi_get_dataview_info(napi_env env,
                                   napi_value dataview,
                                   size_t* byte_length,
                                   void** data,
                                   napi_value* arraybuffer,
                                   size_t* byte_offset) {
  CHECK_ENV(env);
  CHECK_ARG(env, dataview);

  if (byte_length != nullptr) {
    napi_value value{};
    double doubleValue{};
    CHECK_NAPI(napi_get_named_property(env, dataview, "byteLength", &value));
    CHECK_NAPI(napi_get_value_double(env, value, &doubleValue));
    *byte_length = static_cast<size_t>(doubleValue);
  }

  if (data != nullptr) {
    napi_value value{};
    CHECK_NAPI(napi_get_named_property(env, dataview, "buffer", &value));
    CHECK_NAPI(napi_get_arraybuffer_info(env, value, data, nullptr));
  }

  if (arraybuffer != nullptr) {
    CHECK_NAPI(napi_get_named_property(env, dataview, "buffer", arraybuffer));
  }

  if (byte_offset != nullptr) {
    napi_value value{};
    double doubleValue{};
    CHECK_NAPI(napi_get_named_property(env, dataview, "byteOffset", &value));
    CHECK_NAPI(napi_get_value_double(env, value, &doubleValue));
    *byte_offset = static_cast<size_t>(doubleValue);
  }

  return napi_ok;
}

napi_status napi_get_version(napi_env env, uint32_t* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, result);
  *result = NAPI_VERSION;
  return napi_ok;
}

napi_status napi_create_promise(napi_env env,
                                napi_deferred* deferred,
                                napi_value* promise) {
  CHECK_ENV(env);
  CHECK_ARG(env, deferred);
  CHECK_ARG(env, promise);

  napi_value global{}, promise_ctor{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "Promise", &promise_ctor));

  struct Wrapper {
    napi_value resolve{};
    napi_value reject{};

    static napi_value Callback(napi_env env, napi_callback_info cbinfo) {
      Wrapper* wrapper = reinterpret_cast<Wrapper*>(cbinfo->data);
      wrapper->resolve = cbinfo->argv[0];
      wrapper->reject = cbinfo->argv[1];
      return nullptr;
    }
  } wrapper;

  napi_value executor{};
  CHECK_NAPI(napi_create_function(env, "executor", NAPI_AUTO_LENGTH, Wrapper::Callback, &wrapper, &executor));
  CHECK_NAPI(napi_new_instance(env, promise_ctor, 1, &executor, promise));

  napi_value deferred_value{};
  CHECK_NAPI(napi_create_object(env, &deferred_value));
  CHECK_NAPI(napi_set_named_property(env, deferred_value, "resolve", wrapper.resolve));
  CHECK_NAPI(napi_set_named_property(env, deferred_value, "reject", wrapper.reject));

  napi_ref deferred_ref{};
  CHECK_NAPI(napi_create_reference(env, deferred_value, 1, &deferred_ref));
  *deferred = reinterpret_cast<napi_deferred>(deferred_ref);

  return napi_ok;
}

napi_status napi_resolve_deferred(napi_env env,
                                  napi_deferred deferred,
                                  napi_value resolution) {
  CHECK_ENV(env);
  CHECK_ARG(env, deferred);

  napi_ref deferred_ref{reinterpret_cast<napi_ref>(deferred)};
  napi_value undefined{}, deferred_value{}, resolve{};
  CHECK_NAPI(napi_get_undefined(env, &undefined));
  CHECK_NAPI(napi_get_reference_value(env, deferred_ref, &deferred_value));
  CHECK_NAPI(napi_get_named_property(env, deferred_value, "resolve", &resolve));
  CHECK_NAPI(napi_call_function(env, undefined, resolve, 1, &resolution, nullptr));
  CHECK_NAPI(napi_delete_reference(env, deferred_ref));

  return napi_ok;
}

napi_status napi_reject_deferred(napi_env env,
                                 napi_deferred deferred,
                                 napi_value rejection) {
  CHECK_ENV(env);
  CHECK_ARG(env, deferred);

  napi_ref deferred_ref{reinterpret_cast<napi_ref>(deferred)};
  napi_value undefined{}, deferred_value{}, reject{};
  CHECK_NAPI(napi_get_undefined(env, &undefined));
  CHECK_NAPI(napi_get_reference_value(env, deferred_ref, &deferred_value));
  CHECK_NAPI(napi_get_named_property(env, deferred_value, "reject", &reject));
  CHECK_NAPI(napi_call_function(env, undefined, reject, 1, &rejection, nullptr));
  CHECK_NAPI(napi_delete_reference(env, deferred_ref));

  return napi_ok;
}

napi_status napi_is_promise(napi_env env,
                            napi_value promise,
                            bool* is_promise) {
  CHECK_ENV(env);
  CHECK_ARG(env, promise);
  CHECK_ARG(env, is_promise);

  napi_value global{}, promise_ctor{};
  CHECK_NAPI(napi_get_global(env, &global));
  CHECK_NAPI(napi_get_named_property(env, global, "Promise", &promise_ctor));
  CHECK_NAPI(napi_instanceof(env, promise, promise_ctor, is_promise));

  return napi_ok;
}

napi_status napi_run_script(napi_env env,
                            napi_value script,
                            napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, script);
  CHECK_ARG(env, result);

  JSValueRef exception{};

  JSString script_str{ToJSString(env, script, &exception)};
  CHECK_JSC(env, exception);

  *result = ToNapi(JSEvaluateScript(
    env->context, script_str, nullptr, nullptr, 0, &exception));
  CHECK_JSC(env, exception);

  return napi_ok;
}

napi_status napi_run_script(napi_env env,
                            napi_value script,
                            const char* source_url,
                            napi_value* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, script);
  CHECK_ARG(env, result);

  JSValueRef exception{};

  JSString script_str{ToJSString(env, script, &exception)};
  CHECK_JSC(env, exception);

  JSValueRef return_value{JSEvaluateScript(
    env->context, script_str, nullptr, JSString(source_url), 0, &exception)};
  CHECK_JSC(env, exception);

  if (result != nullptr) {
    *result = ToNapi(return_value);
  }

  return napi_ok;
}

napi_status napi_add_finalizer(napi_env env,
                               napi_value js_object,
                               void* finalize_data,
                               napi_finalize finalize_cb,
                               void* finalize_hint,
                               napi_ref* result) {
  CHECK_ENV(env);
  CHECK_ARG(env, js_object);
  CHECK_ARG(env, finalize_cb);

  WrapperInfo* info{};
  CHECK_NAPI(WrapperInfo::Wrap(env, js_object, &info));

  info->AddFinalizer([finalize_cb, finalize_data, finalize_hint](WrapperInfo* info) {
    finalize_cb(info->Env(), finalize_data, finalize_hint);
  });

  if (result != nullptr) {
    CHECK_NAPI(napi_create_reference(env, js_object, 0, result));
  }

  return napi_ok;
}

napi_status napi_adjust_external_memory(napi_env env,
                                        int64_t change_in_bytes,
                                        int64_t* adjusted_value) {
  CHECK_ENV(env);
  CHECK_ARG(env, adjusted_value);

  // TODO: Determine if JSC needs or is able to do anything here
  // For now, we can lie and say that we always adjusted more memory
  *adjusted_value = change_in_bytes;

  return napi_ok;
}
