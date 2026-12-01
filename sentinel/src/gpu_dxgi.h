// Windows: DXGI adapter info and the Direct3D 12 feature level.
#ifndef SENTINEL_GPU_DXGI_H
#define SENTINEL_GPU_DXGI_H

#include <cstdint>

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_dxgi
    {
#if defined(DM_PLATFORM_WINDOWS)
        // Fills fields the graphics API did not provide from the DXGI adapter that
        // matches the active one (by IDs, then vendor), else the first hardware
        // adapter (the system default, which D3D12 uses). With `query_d3d12`, also
        // reports that adapter's Direct3D feature level as `version`.
        Result Collect(GpuInfo* info, uint32_t want_vendor_id, uint32_t want_device_id, bool query_d3d12);
#endif
    } // namespace gpu_dxgi
} // namespace sentinel

#endif // SENTINEL_GPU_DXGI_H
