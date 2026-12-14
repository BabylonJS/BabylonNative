#pragma once

#include <napi/js_native_api_types.h>

// Engine-agnostic pieces of the Node-API surface, implemented purely in terms
// of the public `napi_*` entry points so that every backend behaves the same.
// Backends whose engine offers a faithful native equivalent should keep using
// it; these helpers exist for the ones that do not.
namespace napi_shared {
  // Strong references keep these built-ins independent of later changes to
  // globalThis.Object and its static methods.
  struct PropertyNameIntrinsics {
    napi_ref object_constructor{};
    napi_ref own_names{};
    napi_ref own_descriptor{};
    napi_ref prototype{};
  };

  using IntrinsicCall = napi_status (*)(napi_env env, napi_value recv, napi_value func,
                                        size_t argc, const napi_value* argv, napi_value* result);

  struct WeakMapIntrinsics {
    // Calls the captured methods on the captured map. Null means
    // napi_call_function; an engine whose napi_call_function consults
    // script-replaceable state must supply a direct call instead.
    IntrinsicCall call{};
    napi_ref weak_map{};
    napi_ref weak_map_has{};
    napi_ref weak_map_set{};
    napi_ref weak_map_get{};
    napi_ref weak_map_delete{};
  };

  napi_status CapturePropertyNameIntrinsics(napi_env env, PropertyNameIntrinsics& intrinsics);
  napi_status ReleasePropertyNameIntrinsics(napi_env env, PropertyNameIntrinsics& intrinsics);
  napi_status CaptureWeakMapIntrinsics(napi_env env, WeakMapIntrinsics& intrinsics);
  napi_status ReleaseWeakMapIntrinsics(napi_env env, WeakMapIntrinsics& intrinsics);

  // Implements `napi_get_property_names` semantics: the names of all
  // enumerable string-keyed properties of `object` and of its prototype chain,
  // as an array of strings, matching a `for...in` enumeration.
  //
  // V8 gets this from a single `GetPropertyNames` call configured with
  // `kIncludePrototypes | ONLY_ENUMERABLE | SKIP_SYMBOLS`. JavaScriptCore,
  // Chakra and QuickJS have no equivalent, so this walks the prototype
  // chain explicitly. See https://github.com/BabylonJS/JsRuntimeHost/issues/216.
  //
  // Primitives are wrapped with the captured Object constructor, matching
  // V8's `CHECK_TO_OBJECT`. Callers validate `env` and `result`.
  napi_status GetEnumerablePropertyNames(napi_env env, napi_value object, napi_value* result,
                                         const PropertyNameIntrinsics& intrinsics);

  napi_status TypeTagObject(napi_env env, napi_value object, const napi_type_tag* type_tag,
                            const WeakMapIntrinsics& intrinsics);
  napi_status CheckObjectTypeTag(napi_env env, napi_value object, const napi_type_tag* type_tag,
                                 bool* result, const WeakMapIntrinsics& intrinsics);
}
