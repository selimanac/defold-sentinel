// HTML5: navigator.hardwareConcurrency and navigator.deviceMemory.
#include "platform.h"
#include "device_info.h"

#if defined(DM_PLATFORM_HTML5)

#include <cstring>

#include "utils.h"

// lib/web/library_sentinel.js. int32_t is int on wasm.
extern "C" int32_t SentinelWebGetProcessorCount();
extern "C" double SentinelWebGetDeviceMemoryGB();

namespace sentinel
{
    namespace device_info
    {
        Result Collect(DeviceInfo* info)
        {
            memset(info, 0, sizeof(*info));
            utils::SetString(info->m_Arch, sizeof(info->m_Arch), "wasm");

            int32_t processor_count = SentinelWebGetProcessorCount();
            info->m_ProcessorCount  = processor_count > 0 ? (uint32_t)processor_count : 0;

            // navigator.deviceMemory: Chromium only, in GiB, rounded and capped.
            double memory_bytes = SentinelWebGetDeviceMemoryGB() * 1024.0 * 1024.0 * 1024.0;
            info->m_MemorySize  = memory_bytes > 0 ? (uint64_t)memory_bytes : 0;
            return RESULT_OK;
        }

        Result GetFreeMemory(uint64_t* out_bytes)
        {
            *out_bytes = 0;
            return RESULT_UNAVAILABLE;
        }
    } // namespace device_info
} // namespace sentinel

#endif // DM_PLATFORM_HTML5
