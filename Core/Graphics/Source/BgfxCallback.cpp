#include <Babylon/Graphics/BgfxCallback.h>
#include <bgfx/bgfx.h>
#include <bx/bx.h>
#include <bx/debug.h>
#include <bx/string.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <stdarg.h>
#include <stdexcept>
#include <system_error>

#if BX_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif // WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace Babylon::Graphics
{
    std::exception_ptr ReadbackCanceled()
    {
        static const auto error = std::make_exception_ptr(std::system_error(std::make_error_code(std::errc::operation_canceled)));
        return error;
    }

    BgfxCallback::BgfxCallback(std::function<void(const CaptureData&)> captureCallback)
        : m_captureCallback{std::move(captureCallback)}
    {
    }

    bool BgfxCallback::IsDeviceLost() const
    {
        return m_deviceLost.load();
    }

    void BgfxCallback::ClearDeviceLost()
    {
        m_deviceLost.store(false);
    }

    void BgfxCallback::SimulateDeviceLost()
    {
        m_deviceLost.store(true);
    }

    void BgfxCallback::SetDeviceLostCallback(std::function<void()> callback)
    {
        m_deviceLostCallback = std::move(callback);
    }

    void BgfxCallback::AddScreenShotCallback(ScreenShotCallback callback)
    {
        m_submittedScreenShotCallbacks.emplace(std::move(callback));
    }

    bool BgfxCallback::HasPendingScreenShotCallbacks() const
    {
        return !m_submittedScreenShotCallbacks.empty();
    }

    void BgfxCallback::CancelScreenShots()
    {
        const auto error = ReadbackCanceled();
        m_captureScreenShot = false;
        std::queue<ScreenShotCallback> submittedCallbacks;
        submittedCallbacks.swap(m_submittedScreenShotCallbacks);
        while (!submittedCallbacks.empty())
        {
            auto callback = std::move(submittedCallbacks.front());
            submittedCallbacks.pop();
            callback(arcana::make_unexpected(error));
        }
    }

    void BgfxCallback::CaptureNextScreenShot()
    {
        m_captureScreenShot = true;
    }

    void BgfxCallback::CompleteScreenShot(const CaptureData& data)
    {
        screenShot("", data.Width, data.Height, data.Pitch, data.Format, data.Data, data.DataSize, data.YFlip);
    }

    void BgfxCallback::SetDiagnosticOutput(std::function<void(const char* output)> outputFunction)
    {
        m_outputFunction = std::move(outputFunction);
    }

    void BgfxCallback::fatal(const char* filePath, uint16_t line, bgfx::Fatal::Enum code, const char* str)
    {
        // Always log first. trace() routes only to OutputDebugString +
        // optional console hook -- write to stderr too so CI captures it.
        trace(filePath, line, "BGFX FATAL 0x%08x: %s\n", code, str);
        std::fprintf(stderr, "[BgfxCallback] FATAL 0x%08x at %s(%u): %s\n",
            static_cast<unsigned>(code),
            filePath != nullptr ? filePath : "(null)",
            static_cast<unsigned>(line),
            str != nullptr ? str : "(null)");
        std::fflush(stderr);

        if (code == bgfx::Fatal::DeviceLost)
        {
            m_deviceLost.store(true);
            if (m_deviceLostCallback)
            {
                m_deviceLostCallback();
            }
            return;
        }

        if (bgfx::Fatal::DebugCheck == code)
        {
#if BX_PLATFORM_WINDOWS
            // Only break when a debugger is attached; otherwise the BP
            // exception escapes as STATUS_BREAKPOINT and we lose our exit
            // code + callstack.
            if (::IsDebuggerPresent())
            {
                bx::debugBreak();
            }
#else
            bx::debugBreak();
#endif
        }

        // All fatal errors other than device loss still abort so the
        // SIGABRT handler in Diagnostics.cpp produces a callstack and exit code 3.
        BX_UNUSED(code, str);
        std::abort();
    }

    void BgfxCallback::traceVargs(const char* filePath, uint16_t line, const char* format, va_list argList)
    {
#if BABYLON_NATIVE_BGFX_TRACE
        output(filePath, line, format, argList);
#else
        BX_UNUSED(filePath, line, format, argList);
#endif
    }

    void BgfxCallback::output(const char* filePath, uint16_t line, const char* format, va_list argList)
    {
        char temp[2048];
        char* out = temp;
        va_list argListCopy;
        va_copy(argListCopy, argList);
        int32_t len = bx::snprintf(out, sizeof(temp), "%s (%d): ", filePath, line);
        int32_t total = len + bx::vsnprintf(out + len, sizeof(temp) - len, format, argListCopy);
        va_end(argListCopy);
        if ((int32_t)sizeof(temp) < total)
        {
            out = (char*)alloca(total + 1);
            bx::memCopy(out, temp, len);
            bx::vsnprintf(out + len, total - len, format, argList);
        }
        out[total] = '\0';
        bx::debugOutput(out);
        if (m_outputFunction)
        {
            m_outputFunction(out);
        }
    }

    void BgfxCallback::profilerBegin(const char* /*name*/, uint32_t /*abgr*/, const char* /*filePath*/, uint16_t /*line*/)
    {
    }

    void BgfxCallback::profilerBeginLiteral(const char* /*name*/, uint32_t /*abgr*/, const char* /*filePath*/, uint16_t /*line*/)
    {
    }

    void BgfxCallback::profilerEnd()
    {
    }

    uint32_t BgfxCallback::cacheReadSize(uint64_t /*id*/)
    {
        return 0;
    }

    bool BgfxCallback::cacheRead(uint64_t /*id*/, void* /*data*/, uint32_t /*size*/)
    {
        return false;
    }

    void BgfxCallback::cacheWrite(uint64_t /*id*/, const void* /*data*/, uint32_t /*size*/)
    {
    }

    void BgfxCallback::screenShot(const char* /*filePath*/, uint32_t width, uint32_t height, uint32_t pitch, bgfx::TextureFormat::Enum format, const void* data, uint32_t size, bool yflip)
    {
        // DeviceImpl retires failed requests after bgfx::frame has finished using their buffers.
        if (IsDeviceLost())
        {
            return;
        }
        assert(m_captureScreenShot || !m_submittedScreenShotCallbacks.empty());
        if (m_captureScreenShot)
        {
            m_captureScreenShot = false;
            m_captureCallback(CaptureData{width, height, pitch, format, yflip, data, size});
        }
        if (m_submittedScreenShotCallbacks.empty())
        {
            return;
        }

        std::vector<uint8_t> array(width * height * 4); // do not use pitch to define output size because it's padded
        uint8_t* bitmap{array.data()};

        if (format == bgfx::TextureFormat::BGRA8)
        {
            for (uint32_t py = 0; py < height; py++)
            {
                const uint8_t* ptr = static_cast<const uint8_t*>(data) + (yflip ? (height - py - 1) : py) * pitch;
                for (uint32_t px = 0; px < width; px++)
                {
                    // bgfx screenshot is BGRA
                    *bitmap++ = ptr[px * 4 + 2];
                    *bitmap++ = ptr[px * 4 + 1];
                    *bitmap++ = ptr[px * 4 + 0];
                    *bitmap++ = ptr[px * 4 + 3];
                }
            }
        }
        else if (format == bgfx::TextureFormat::RGBA8)
        {
            for (uint32_t py = 0; py < height; py++)
            {
                const uint8_t* ptr = static_cast<const uint8_t*>(data) + (yflip ? (height - py - 1) : py) * pitch;
                for (uint32_t px = 0; px < width; px++)
                {
                    // bgfx screenshot is RGBA
                    *bitmap++ = ptr[px * 4 + 0];
                    *bitmap++ = ptr[px * 4 + 1];
                    *bitmap++ = ptr[px * 4 + 2];
                    *bitmap++ = ptr[px * 4 + 3];
                }
            }
        }
        else
        {
            throw std::runtime_error{"Unsupported format for screenshot"};
        }

        const auto count = m_submittedScreenShotCallbacks.size();
        for (size_t i = 0; i < count; ++i)
        {
            auto callback = std::move(m_submittedScreenShotCallbacks.front());
            m_submittedScreenShotCallbacks.pop();
            callback(i + 1 == count ? std::move(array) : array);
        }
    }

    void BgfxCallback::captureBegin(uint32_t width, uint32_t height, uint32_t pitch, bgfx::TextureFormat::Enum format, bool yflip)
    {
        m_captureData.Width = width;
        m_captureData.Height = height;
        m_captureData.Pitch = pitch;
        m_captureData.Format = format;
        m_captureData.YFlip = yflip;
    }

    void BgfxCallback::captureEnd()
    {
    }

    void BgfxCallback::captureFrame(const void* data, uint32_t size)
    {
        if (IsDeviceLost())
        {
            return;
        }
        m_captureData.Data = data;
        m_captureData.DataSize = size;

        m_captureCallback(m_captureData);
    }

    void BgfxCallback::trace(const char* _filePath, uint16_t _line, const char* _format, ...)
    {
        va_list argList;
        va_start(argList, _format);

        output(_filePath, _line, _format, argList);

        va_end(argList);
    }
}
