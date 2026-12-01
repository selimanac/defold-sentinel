// GPU info orchestration: the active graphics API first, then the OS.
#ifndef SENTINEL_GPU_INFO_H
#define SENTINEL_GPU_INFO_H

#include "types.h"

namespace sentinel
{
    namespace gpu_info
    {
        // Clears and fills `info`. RESULT_NO_DATA when nothing was found
        // (`sentinel_native.get_gpu_info()` then returns nil).
        Result Collect(GpuInfo* info);
    } // namespace gpu_info
} // namespace sentinel

#endif // SENTINEL_GPU_INFO_H
