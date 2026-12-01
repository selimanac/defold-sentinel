// Linux: DRM sysfs and pci.ids. Not used on Android: SELinux blocks /sys/class/drm.
#ifndef SENTINEL_GPU_DRM_H
#define SENTINEL_GPU_DRM_H

#include <cstdint>

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_drm
    {
#if defined(DM_PLATFORM_LINUX)
        // Fills fields the graphics API did not provide, from the DRM card that
        // best matches the active adapter (matched IDs, then boot_vga, then lowest index).
        Result Collect(GpuInfo* info, uint32_t want_vendor_id, uint32_t want_device_id);
#endif
    } // namespace gpu_drm
} // namespace sentinel

#endif // SENTINEL_GPU_DRM_H
