# Node-API extensions

JsRuntimeHost exposes the Node-API version 8 type-tag API independently of
`NAPI_VERSION`: `napi_type_tag`, `napi_type_tag_object`,
`napi_check_object_type_tag`, and their C++ wrappers are available with the
default version 5 headers. This does not enable the other APIs introduced in
versions 6 through 8 or change the version reported by `napi_get_version`.

Use a unique type tag to verify the native type before unwrapping an object.
`napi_unwrap` alone cannot distinguish between different wrapped native types,
and changing a JavaScript object's prototype does not change its type tag.

Tags are invisible to script on every engine: they are not properties, are not
inherited, and cannot be copied to another object, even if script replaced
`WeakMap` or `Function.prototype.call` before `Napi::Attach`.

As in V8, a primitive is tagged through a temporary wrapper, so tagging it
succeeds and checking it returns `false`; `null` and `undefined` throw a
`TypeError`. Hermes's own implementation instead returns
`napi_object_expected` for primitives.

The JSI adapter exposes the C++ type-tag methods, but it does not provide the
C Node-API addon interface.
