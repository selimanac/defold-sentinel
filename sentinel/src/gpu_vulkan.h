// Vulkan physical-device query (Linux, Android, Windows).
#ifndef SENTINEL_GPU_VULKAN_H
#define SENTINEL_GPU_VULKAN_H

#include <cstdint>

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_vulkan
    {
#if defined(SENTINEL_HAS_VULKAN_QUERY)
        // Writes the first non-CPU physical device into `info`. `out_vendor_id`
        // and `out_device_id` receive its PCI IDs for matching OS adapters.
        Result Collect(GpuInfo* info, uint32_t* out_vendor_id, uint32_t* out_device_id);
#endif
    } // namespace gpu_vulkan
} // namespace sentinel

#endif // SENTINEL_GPU_VULKAN_H
