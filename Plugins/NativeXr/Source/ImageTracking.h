#pragma once

#include <XR.h>
#include <napi/napi.h>

#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <vector>

namespace Babylon::Plugins
{
    // Runs callable and returns true if it completes. Any failure rejects the promise instead of
    // escaping to the caller: a Napi::Error rejects with the JavaScript value it carries, and any other
    // exception is converted with Napi::Error::New. On the JavaScript Interface (JSI) backend a failed
    // conversion or a throwing getter surfaces as jsi::JSError, which is not a Napi::Error, so it is
    // caught here as std::exception. No exception is left pending on the environment either way.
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
    inline xr::System::Session::ImageTrackingRequest CreateImageTrackingRequest(const Napi::Value& value)
    {
        const auto env{value.Env()};
        if (!value.IsObject())
        {
            throw Napi::TypeError::New(env, "Tracked image entries must be objects.");
        }
        const auto request{value.As<Napi::Object>()};
        const auto imageValue{request.Get("image")};
        if (!imageValue.IsObject())
        {
            throw Napi::TypeError::New(env, "Tracked image entries must have an image object.");
        }
        const auto image{imageValue.As<Napi::Object>()};
        const auto data{image.Get("data")};
        if (!data.IsTypedArray())
        {
            throw Napi::TypeError::New(env, "Tracked image data must be a byte typed array.");
        }

        const auto readDimension = [&image, env](const char* name) {
            const double value{image.Get(name).ToNumber().DoubleValue()};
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
        const float measuredWidth{request.Get("widthInMeters").ToNumber().FloatValue()};
        if (!std::isfinite(measuredWidth))
        {
            throw Napi::TypeError::New(env, "Tracked image widthInMeters must be a finite number.");
        }
        if (measuredWidth < 0)
        {
            throw Napi::RangeError::New(env, "Tracked image widthInMeters must not be negative.");
        }

        // Property access above may run getters that detach the pixel buffer.
        const auto buffer{data.As<Napi::TypedArray>()};
        const auto size{buffer.ByteLength()};
        if (buffer.ElementSize() != 1 || size == 0 || size > std::numeric_limits<uint32_t>::max())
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

        auto pixels{std::make_shared<std::vector<uint8_t>>(size)};
        const auto* source{static_cast<const uint8_t*>(buffer.ArrayBuffer().Data()) + buffer.ByteOffset()};
        std::memcpy(pixels->data(), source, size);
        return {std::move(pixels), width, height, depth, static_cast<uint32_t>(stride), measuredWidth};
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

        const auto trackedImagesValue{options.As<Napi::Object>().Get("trackedImages")};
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
            requests.push_back(CreateImageTrackingRequest(trackedImages.Get(idx)));
        }
        return requests;
    }
}
