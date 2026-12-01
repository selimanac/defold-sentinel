// HTML5: GPU strings from a WebGL context (lib/web/library_sentinel.js).
#ifndef SENTINEL_GPU_WEB_H
#define SENTINEL_GPU_WEB_H

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_web
    {
#if defined(DM_PLATFORM_HTML5)
        Result Collect(GpuInfo* info);
#endif
    } // namespace gpu_web
} // namespace sentinel

#endif // SENTINEL_GPU_WEB_H
