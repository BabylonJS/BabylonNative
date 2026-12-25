# Node-API extensions

JsRuntimeHost exposes the Node-API version 7 ArrayBuffer detach API
independently of `NAPI_VERSION`: `napi_detach_arraybuffer`,
`napi_is_detached_arraybuffer`, and `Napi::ArrayBuffer::Detach()` /
`IsDetached()` are available with the default version 5 headers. This does not
enable other APIs introduced in versions 6 or 7 or change the version reported
by `napi_get_version`.

Engines use real detachment where supported (V8, Hermes, QuickJS, and
JavaScriptCore / JSI builds that provide ES2024
`ArrayBuffer.prototype.transfer()`). After detachment, `IsDetached()` returns
`true`, `ByteLength()` returns `0`, `Data()` returns `nullptr`, and existing
`Napi::ArrayBuffer` wrappers observe the updated metadata.

On engines without a detach mechanism (in-box Chakra and older JavaScriptCore
or JSI builds without `ArrayBuffer.prototype.transfer()`, such as
`jsc-android` and UWP V8JSI), `napi_detach_arraybuffer` and
`Napi::ArrayBuffer::Detach()` throw a catchable JavaScript error with
`code === "ENOTSUP"`. `napi_is_detached_arraybuffer` / `IsDetached()` returns
`false`, and the original `ArrayBuffer` remains intact and usable (its
`byteLength` and bytes are unchanged), unlike what the ECMAScript, WebGPU, and
HTML Worker specifications require. Callers that need portable behavior on those
engines use copy-backed mapped ranges for WebGPU and copy buffers for Worker
transfers.

The JSI adapter exposes the C++ `Napi::ArrayBuffer::Detach()` and
`IsDetached()` methods, but it does not provide the C Node-API addon interface.
