#pragma once

#include <XR.h>
#include <napi/env.h>

#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace Babylon::Plugins
{
    // What JavaScript threw while a dictionary member was read or converted. It carries the thrown
    // value itself, which may be a primitive, so the promise is rejected with exactly that value.
    class DictionaryMemberException final : public std::exception
    {
    public:
        explicit DictionaryMemberException(Napi::Value thrown)
            : m_thrown{std::move(thrown)}
        {
        }

        const Napi::Value& Thrown() const
        {
            return m_thrown;
        }

        const char* what() const noexcept override
        {
            return "JavaScript threw while a dictionary member was read.";
        }

    private:
        Napi::Value m_thrown;
    };

    // Reads members of a dictionary supplied by the page, as WebIDL dictionary conversion does: Get(),
    // then ToNumber() for a numeric member, and an exception thrown by either is propagated
    // (https://webidl.spec.whatwg.org/#js-dictionary). The read runs in a script function that catches
    // the exception and hands it back as a value, so no JavaScript exception ever unwinds into native
    // code. Native property access cannot be used for this on every backend: the JavaScript Interface
    // (JSI) runtime pinned for Windows aborts the process when a getter throws under getProperty(),
    // and reports a failed conversion as a new Error that has lost the original object.
    //
    // A typed array is read the way WebIDL reads a buffer source: from its internal slots, never
    // from its properties (https://webidl.spec.whatwg.org/#js-buffer-source-types). The Node-API
    // layer over JSI has no access to those slots and reads "constructor", "length", "byteOffset" and
    // "buffer" as ordinary properties, which the page can shadow on the array with accessors that
    // throw or with values that lie. The script functions call the %TypedArray%.prototype getters
    // instead, captured when the reader is made and bound so that a call looks nothing up, and hand
    // native code the ArrayBuffer itself with the view's offset and length as numbers.
    class DictionaryReader final
    {
    public:
        struct Bytes
        {
            const uint8_t* Data{};
            size_t Size{};
        };

        explicit DictionaryReader(Napi::Env env)
            : m_env{env}
        {
            const auto functions{Napi::Eval(env, SOURCE, "NativeXr.readDictionaryMember.js").As<Napi::Array>()};
            m_read = functions.Get(uint32_t{0}).As<Napi::Function>();
            m_typedArrayName = functions.Get(uint32_t{1}).As<Napi::Function>();
            m_viewedBytes = functions.Get(uint32_t{2}).As<Napi::Function>();
        }

        Napi::Value Get(const Napi::Object& dictionary, const char* name) const
        {
            return Read(dictionary, Napi::String::New(m_env, name), false);
        }

        Napi::Value Get(const Napi::Object& sequence, uint32_t index) const
        {
            return Read(sequence, Napi::Number::New(m_env, index), false);
        }

        double GetNumber(const Napi::Object& dictionary, const char* name) const
        {
            return Read(dictionary, Napi::String::New(m_env, name), true).As<Napi::Number>().DoubleValue();
        }

        // The name of the typed array type of value, "Uint8Array" for example, or an empty string if
        // value is not a typed array. A Proxy around a typed array is not one. Runs no page code.
        std::string TypedArrayName(const Napi::Value& value) const
        {
            const auto name{m_typedArrayName.Call({value})};
            return name.IsString() ? name.As<Napi::String>().Utf8Value() : std::string{};
        }

        // The bytes that a typed array views, valid until JavaScript runs again. Size is zero if the
        // buffer is detached. Throws the engine's TypeError if view is not a typed array or its
        // buffer is shared. Runs no page code.
        Bytes ViewedBytes(const Napi::Value& view) const
        {
            const auto result{Unwrap(m_viewedBytes.Call({view}))};
            const auto size{static_cast<size_t>(result.Get(uint32_t{3}).As<Napi::Number>().DoubleValue())};
            if (size == 0)
            {
                return {};
            }
            const auto offset{static_cast<size_t>(result.Get(uint32_t{2}).As<Napi::Number>().DoubleValue())};
            const auto buffer{result.Get(uint32_t{1}).As<Napi::ArrayBuffer>()};
            return {static_cast<const uint8_t*>(buffer.Data()) + offset, size};
        }

    private:
        // Each function returns what it caught as [false, thrown]. Unary plus is ToNumber(): it throws
        // a TypeError for a Symbol or a BigInt, as WebIDL requires. The ArrayBuffer byteLength getter
        // throws a TypeError for a SharedArrayBuffer, which a buffer source must not be.
        static constexpr const char* SOURCE{
            "(function () {"
            " var uncurryThis = Function.prototype.bind.bind(Function.prototype.call);"
            " var getter = function (prototype, name) {"
            "  return uncurryThis(Object.getOwnPropertyDescriptor(prototype, name).get); };"
            " var typedArrayPrototype = Object.getPrototypeOf(Uint8Array.prototype);"
            " var typedArrayName = getter(typedArrayPrototype, Symbol.toStringTag);"
            " var viewedBuffer = getter(typedArrayPrototype, 'buffer');"
            " var byteOffset = getter(typedArrayPrototype, 'byteOffset');"
            " var byteLength = getter(typedArrayPrototype, 'byteLength');"
            " var bufferByteLength = getter(ArrayBuffer.prototype, 'byteLength');"
            " return ["
            "  function (object, key, toNumber) {"
            "   try { var value = object[key]; return [true, toNumber ? +value : value]; }"
            "   catch (thrown) { return [false, thrown]; } },"
            "  function (value) {"
            "   try { return typedArrayName(value); } catch (thrown) { return undefined; } },"
            "  function (view) {"
            "   try { var buffer = viewedBuffer(view); bufferByteLength(buffer);"
            "    return [true, buffer, byteOffset(view), byteLength(view)]; }"
            "   catch (thrown) { return [false, thrown]; } }"
            " ];"
            " })()"};

        // result is [true, ...] or [false, thrown]; what was thrown is rethrown for RejectOnException.
        static Napi::Object Unwrap(const Napi::Value& result)
        {
            auto values{result.As<Napi::Object>()};
            if (!values.Get(uint32_t{0}).As<Napi::Boolean>().Value())
            {
                throw DictionaryMemberException{values.Get(uint32_t{1})};
            }
            return values;
        }

        Napi::Value Read(const Napi::Object& object, const Napi::Value& key, bool toNumber) const
        {
            return Unwrap(m_read.Call({object, key, Napi::Boolean::New(m_env, toNumber)})).Get(uint32_t{1});
        }

        Napi::Env m_env;
        Napi::Function m_read;
        Napi::Function m_typedArrayName;
        Napi::Function m_viewedBytes;
    };

    // Runs callable and returns true if it completes. Any failure rejects the promise instead of
    // escaping to the caller: what the page's own code threw rejects with that value, a Napi::Error
    // rejects with the JavaScript value it carries, and any other exception is converted with
    // Napi::Error::New. No exception is left pending on the environment either way.
    template<typename CallableT>
    bool RejectOnException(const Napi::Promise::Deferred& deferred, CallableT&& callable)
    {
        Napi::Env env{deferred.Env()};
        try
        {
            callable();
            if (!env.IsExceptionPending())
            {
                return true;
            }
            deferred.Reject(env.GetAndClearPendingException().Value());
        }
        catch (const DictionaryMemberException& exception)
        {
            deferred.Reject(exception.Thrown());
        }
        catch (const std::exception&)
        {
            const auto thrown{std::current_exception()};
            if (env.IsExceptionPending())
            {
                env.GetAndClearPendingException();
            }
            deferred.Reject(Napi::Error::New(env, thrown).Value());
        }
        return false;
    }

    // The value must be checked before As<Napi::Object>(): the conversion itself is unchecked.
    inline xr::System::Session::ImageTrackingRequest CreateImageTrackingRequest(const Napi::Value& value, const DictionaryReader& reader)
    {
        const auto env{value.Env()};
        if (!value.IsObject())
        {
            throw Napi::TypeError::New(env, "Tracked image entries must be objects.");
        }
        const auto request{value.As<Napi::Object>()};
        const auto imageValue{reader.Get(request, "image")};
        if (!imageValue.IsObject())
        {
            throw Napi::TypeError::New(env, "Tracked image entries must have an image object.");
        }
        const auto image{imageValue.As<Napi::Object>()};
        // Only the typed array's internal slots are consulted: a property of the same name on the
        // array, or a Proxy around one, has no say.
        const auto data{reader.Get(image, "data")};
        const auto dataType{reader.TypedArrayName(data)};
        if (dataType.empty())
        {
            throw Napi::TypeError::New(env, "Tracked image data must be a byte typed array.");
        }

        const auto readDimension = [&image, &reader, env](const char* name) {
            const double value{reader.GetNumber(image, name)};
            if (!std::isfinite(value) || value <= 0 || std::floor(value) != value || value > std::numeric_limits<int32_t>::max())
            {
                throw Napi::RangeError::New(env, "Tracked image dimensions must be positive integers within the native image limits.");
            }
            return static_cast<uint32_t>(value);
        };
        const auto width{readDimension("width")};
        const auto height{readDimension("height")};
        const auto depth{readDimension("depth")};
        // widthInMeters is a WebIDL float: a non-finite value is a TypeError, as in a browser.
        const auto measuredWidth{static_cast<float>(reader.GetNumber(request, "widthInMeters"))};
        if (!std::isfinite(measuredWidth))
        {
            throw Napi::TypeError::New(env, "Tracked image widthInMeters must be a finite number.");
        }
        if (measuredWidth < 0)
        {
            throw Napi::RangeError::New(env, "Tracked image widthInMeters must not be negative.");
        }

        // Property access above may run getters that detach the pixel buffer, so the view is read
        // only now. No JavaScript runs between this and the copy below.
        const auto bytes{reader.ViewedBytes(data)};
        const auto size{bytes.Size};
        const bool isByteArray{dataType == "Uint8Array" || dataType == "Uint8ClampedArray" || dataType == "Int8Array"};
        if (!isByteArray || size == 0 || size > std::numeric_limits<uint32_t>::max())
        {
            throw Napi::RangeError::New(env, "Tracked image data must be a non-empty byte typed array smaller than 4 GiB.");
        }
        if (depth != 1 || size % height != 0)
        {
            throw Napi::RangeError::New(env, "Tracked image dimensions do not match its pixel data.");
        }

        const auto stride{size / height};
        const auto pixelStride{stride / width};
        if (stride > std::numeric_limits<int32_t>::max() || stride % width != 0 ||
            (pixelStride != 1 && pixelStride != 2 && pixelStride != 3 && pixelStride != 4 && pixelStride != 6 && pixelStride != 8))
        {
            throw Napi::RangeError::New(env, "Tracked image rows do not contain a supported tightly packed pixel layout.");
        }

        auto pixels{std::make_shared<std::vector<uint8_t>>(bytes.Data, bytes.Data + size)};
        return {std::move(pixels), width, height, depth, static_cast<uint32_t>(stride), measuredWidth};
    }

    inline xr::System::Session::ImageTrackingRequest CreateImageTrackingRequest(const Napi::Value& value)
    {
        return CreateImageTrackingRequest(value, DictionaryReader{value.Env()});
    }

    // Reads trackedImages from the requestSession() options. Absent options or an absent member
    // request no images; anything else that is not an array of valid entries throws.
    inline std::vector<xr::System::Session::ImageTrackingRequest> CreateImageTrackingRequests(const Napi::Value& options)
    {
        std::vector<xr::System::Session::ImageTrackingRequest> requests{};
        if (options.IsUndefined() || options.IsNull())
        {
            return requests;
        }

        const auto env{options.Env()};
        if (!options.IsObject())
        {
            throw Napi::TypeError::New(env, "XR session options must be an object.");
        }

        const DictionaryReader reader{env};
        const auto trackedImagesValue{reader.Get(options.As<Napi::Object>(), "trackedImages")};
        if (trackedImagesValue.IsUndefined())
        {
            return requests;
        }
        if (!trackedImagesValue.IsArray())
        {
            throw Napi::TypeError::New(env, "trackedImages must be an array.");
        }

        const auto trackedImages{trackedImagesValue.As<Napi::Array>()};
        const auto length{trackedImages.Length()};
        requests.reserve(length);
        for (uint32_t idx = 0; idx < length; idx++)
        {
            requests.push_back(CreateImageTrackingRequest(reader.Get(trackedImages, idx), reader));
        }
        return requests;
    }
}
