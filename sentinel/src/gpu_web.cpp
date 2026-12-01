#include "platform.h"
#include "gpu_web.h"

#if defined(DM_PLATFORM_HTML5)

#include <cstdint>
#include <cstring>

#include "gpu_gl.h"
#include "utils.h"
#include "vendor.h"

// lib/web/library_sentinel.js. int32_t is int on wasm.
extern "C" int32_t SentinelWebGetGpuInfo(char* buffer, int32_t buffer_size);

namespace sentinel
{
    namespace gpu_web
    {
        namespace
        {
            char* NextLine(char** cursor)
            {
                char* line = *cursor;
                if (!line)
                {
                    return 0;
                }

                char* newline = strchr(line, '\n');
                if (newline)
                {
                    *newline = '\0';
                    *cursor  = newline + 1;
                }
                else
                {
                    *cursor = 0;
                }
                return line;
            }
        } // namespace

        Result Collect(GpuInfo* info)
        {
            // "vendor\nrenderer\nversion\nshading language version", from a WebGL
            // context (unmasked renderer where the browser allows it).
            char buffer[1024];
            buffer[0] = '\0';
            if (!SentinelWebGetGpuInfo(buffer, (int32_t)sizeof(buffer)))
            {
                return RESULT_UNAVAILABLE;
            }

            char* cursor         = buffer;
            const char* vendor   = NextLine(&cursor);
            const char* renderer = NextLine(&cursor);
            const char* version  = NextLine(&cursor);
            const char* glsl     = NextLine(&cursor);
            uint32_t vendor_id   = 0;
            Result result        = gpu_gl::ApplyStrings(info, vendor, renderer, version, glsl, &vendor_id);

            // Browsers report themselves as the GL vendor ("Mozilla", "WebKit",
            // "Google Inc. (NVIDIA)"), so prefer the vendor named in the renderer.
            utils::SetString(info->m_VendorName, sizeof(info->m_VendorName), vendor::IdToName(vendor_id));
            return result;
        }
    } // namespace gpu_web
} // namespace sentinel

#endif // DM_PLATFORM_HTML5
