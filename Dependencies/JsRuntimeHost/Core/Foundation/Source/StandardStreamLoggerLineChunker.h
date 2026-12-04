#pragma once

#include <cstddef>
#include <string>

namespace Babylon::StandardStreamLogger::Internal
{
    // Cap mirrored lines below typical platform limits (~4 KiB for
    // OutputDebugStringA / logcat / os_log). Leave headroom under 4096.
    constexpr size_t MAX_PLATFORM_LINE_SIZE{3800};

    // Emits each complete line (without its LF or CRLF terminator) and splits
    // any line longer than MAX_PLATFORM_LINE_SIZE into chunks of that size.
    // Returns the number of bytes consumed; the rest stays pending until more
    // data arrives.
    template<typename TEmitLine>
    size_t ConsumePlatformLines(const std::string& pending, TEmitLine&& emitLine)
    {
        size_t start{};
        for (;;)
        {
            const size_t newline = pending.find('\n', start);
            if (newline != std::string::npos)
            {
                size_t length = newline - start;
                if (length != 0 && pending[newline - 1] == '\r')
                {
                    --length;
                }
                if (length <= MAX_PLATFORM_LINE_SIZE)
                {
                    emitLine(pending.substr(start, length));
                    start = newline + 1;
                    continue;
                }
            }

            size_t available = pending.size() - start;
            if (newline == std::string::npos && available != 0 && pending.back() == '\r')
            {
                // Hold back a trailing CR; it may be half of a CRLF split across reads.
                --available;
            }

            if (available <= MAX_PLATFORM_LINE_SIZE)
            {
                return start;
            }

            emitLine(pending.substr(start, MAX_PLATFORM_LINE_SIZE));
            start += MAX_PLATFORM_LINE_SIZE;
        }
    }
}
