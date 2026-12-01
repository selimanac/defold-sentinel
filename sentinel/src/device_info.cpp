// Fallback for platforms without a device source.
#include "platform.h"
#include "device_info.h"

#if !defined(SENTINEL_HAS_APPLE) && !defined(DM_PLATFORM_WINDOWS) && !defined(SENTINEL_HAS_PROCFS) && !defined(DM_PLATFORM_HTML5)

#include <cstring>

namespace sentinel
{
    namespace device_info
    {
        Result Collect(DeviceInfo* info)
        {
            memset(info, 0, sizeof(*info));
            return RESULT_UNAVAILABLE;
        }

        Result GetFreeMemory(uint64_t* out_bytes)
        {
            *out_bytes = 0;
            return RESULT_UNAVAILABLE;
        }
    } // namespace device_info
} // namespace sentinel

#endif
