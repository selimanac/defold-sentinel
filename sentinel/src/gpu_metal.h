// macOS / iOS: Metal device info (gpu_metal.mm).
#ifndef SENTINEL_GPU_METAL_H
#define SENTINEL_GPU_METAL_H

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_metal
    {
#if defined(SENTINEL_HAS_APPLE)
        // Writes the system default Metal device into `info` (overwriting).
        // `fill_api_fields` also writes api_type and version: only for the Metal
        // backend, not for Vulkan through MoltenVK.
        Result Collect(GpuInfo* info, bool fill_api_fields);
#endif
    } // namespace gpu_metal
} // namespace sentinel

#endif // SENTINEL_GPU_METAL_H
