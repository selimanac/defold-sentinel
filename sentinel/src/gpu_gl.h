// OpenGL / OpenGL ES / WebGL strings.
#ifndef SENTINEL_GPU_GL_H
#define SENTINEL_GPU_GL_H

#include <cstdint>

#include "platform.h"
#include "types.h"

namespace sentinel
{
    namespace gpu_gl
    {
        // Writes the GL strings into `info` (overwriting): name (renderer without
        // the bus suffix), renderer, version, vendor_name, graphics_shader_level.
        // `out_vendor_id` receives the PCI vendor inferred from the strings, or 0.
        Result ApplyStrings(GpuInfo* info, const char* vendor, const char* renderer, const char* version, const char* shading_language_version, uint32_t* out_vendor_id);

#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
        // Windows and macOS link the GL library directly (see ext.manifest).
        Result CollectLinked(GpuInfo* info, uint32_t* out_vendor_id);
#endif

#if defined(SENTINEL_HAS_DLSYM_GL)
        // glGetString is resolved at runtime from the GL library the engine
        // already loaded, so the extension does not link against it.
        Result CollectDlsym(GpuInfo* info, uint32_t* out_vendor_id);
#endif
    } // namespace gpu_gl
} // namespace sentinel

#endif // SENTINEL_GPU_GL_H
