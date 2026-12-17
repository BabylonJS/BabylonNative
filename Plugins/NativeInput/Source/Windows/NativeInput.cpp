#include "..\Shared\NativeInput.h"
#include <Windows.h>
#include <winapifamily.h>
#include <winrt/Windows.Devices.Input.h>

using namespace winrt::Windows::Devices::Input;

namespace Babylon::Plugins
{
    bool NativeInput::Impl::HasMouse()
    {
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
        // Avoid C++/WinRT's process-wide activation-factory cache on desktop.
        // Sequential embedding runtimes use different JS apartments; reusing
        // the cached MouseCapabilities factory after the first apartment exits
        // can access an invalid COM object.
        return ::GetSystemMetrics(SM_MOUSEPRESENT) != 0;
#else
        return MouseCapabilities::MouseCapabilities().MousePresent() > 0;
#endif
    }
}