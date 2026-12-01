// Device (CPU and RAM) info. One platform source implements each function:
// device_apple.cpp, device_windows.cpp, device_procfs.cpp, device_web.cpp.
#ifndef SENTINEL_DEVICE_INFO_H
#define SENTINEL_DEVICE_INFO_H

#include <cstdint>

#include "types.h"

namespace sentinel
{
    namespace device_info
    {
        // Clears and fills the fields that do not change at runtime.
        // RESULT_NO_DATA when nothing was found (`get_device_info()` then returns nil).
        Result Collect(DeviceInfo* info);

        // Memory available without swapping, in bytes. 0 when unknown.
        Result GetFreeMemory(uint64_t* out_bytes);
    } // namespace device_info
} // namespace sentinel

#endif // SENTINEL_DEVICE_INFO_H
