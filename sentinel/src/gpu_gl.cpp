#include "platform.h"
#include "gpu_gl.h"

#include <cstdio>
#include <cstring>

#if defined(DM_PLATFORM_WINDOWS)
#include <windows.h>
#include <GL/gl.h>
#elif defined(DM_PLATFORM_OSX)
#include <OpenGL/gl3.h>
#endif
#if defined(SENTINEL_HAS_DLSYM_GL)
#include <dlfcn.h>
#endif

#include "const.h"
#include "utils.h"
#include "vendor.h"

namespace sentinel
{
    namespace gpu_gl
    {
        namespace
        {
            // Copies a GL renderer string without NVIDIA's bus/CPU suffix, so
            // "NVIDIA GeForce GTX 960/PCIe/SSE2" becomes "NVIDIA GeForce GTX 960",
            // the name DXGI and Vulkan report for the same GPU.
            void StripRendererSuffix(const char* renderer, char* buffer, uint32_t buffer_size)
            {
                snprintf(buffer, buffer_size, "%s", renderer ? renderer : "");

                static const char* suffixes[] = { "/PCIe", "/PCI", "/AGP", "/SSE" };
                const uint32_t suffix_count   = (uint32_t)(sizeof(suffixes) / sizeof(suffixes[0]));
                char* cut                     = 0;
                for (uint32_t i = 0; i < suffix_count; ++i)
                {
                    char* found = strstr(buffer, suffixes[i]);
                    if (found && found != buffer && (!cut || found < cut))
                    {
                        cut = found;
                    }
                }
                if (cut)
                {
                    *cut = '\0';
                }
            }

#if defined(SENTINEL_HAS_DLSYM_GL)
            typedef const uint8_t* (*GlGetStringFn)(uint32_t name);
#endif
        } // namespace

        Result ApplyStrings(GpuInfo* info, const char* vendor, const char* renderer, const char* version, const char* shading_language_version, uint32_t* out_vendor_id)
        {
            uint32_t vendor_id = vendor::InferIdFromString(renderer);
            if (vendor_id == 0)
            {
                vendor_id = vendor::InferIdFromString(vendor);
            }

            // `renderer` keeps the raw GL string; `name` and `vendor_name` match
            // what the other backends report for the same GPU ("NVIDIA", not
            // "NVIDIA Corporation"), so Sentry groups them together.
            char name[256];
            StripRendererSuffix(renderer, name, sizeof(name));
            const char* vendor_name = vendor::IdToName(vendor_id);

            utils::SetString(info->m_Name, sizeof(info->m_Name), name);
            utils::SetString(info->m_Renderer, sizeof(info->m_Renderer), renderer);
            utils::SetString(info->m_Version, sizeof(info->m_Version), version);
            utils::SetString(info->m_VendorName, sizeof(info->m_VendorName), vendor_name ? vendor_name : vendor);
            utils::SetString(info->m_ShaderLevel, sizeof(info->m_ShaderLevel), shading_language_version);

            if (out_vendor_id)
            {
                *out_vendor_id = vendor_id;
            }

            bool has_values = (renderer && renderer[0]) || (version && version[0]) || (vendor && vendor[0]) || (shading_language_version && shading_language_version[0]);
            return has_values ? RESULT_OK : RESULT_NO_DATA;
        }

#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
        Result CollectLinked(GpuInfo* info, uint32_t* out_vendor_id)
        {
            return ApplyStrings(info,
                                (const char*)glGetString((GLenum)constants::GL_TOKEN_VENDOR),
                                (const char*)glGetString((GLenum)constants::GL_TOKEN_RENDERER),
                                (const char*)glGetString((GLenum)constants::GL_TOKEN_VERSION),
                                (const char*)glGetString((GLenum)constants::GL_TOKEN_SHADING_LANGUAGE_VERSION),
                                out_vendor_id);
        }
#endif

#if defined(SENTINEL_HAS_DLSYM_GL)
        Result CollectDlsym(GpuInfo* info, uint32_t* out_vendor_id)
        {
            GlGetStringFn gl_get_string = (GlGetStringFn)dlsym(RTLD_DEFAULT, "glGetString");
#if defined(DM_PLATFORM_ANDROID)
            void* library = 0;
            if (!gl_get_string)
            {
                library = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
                if (library)
                {
                    gl_get_string = (GlGetStringFn)dlsym(library, "glGetString");
                }
            }
#endif

            Result result = RESULT_UNAVAILABLE;
            if (gl_get_string)
            {
                result = ApplyStrings(info,
                                      (const char*)gl_get_string(constants::GL_TOKEN_VENDOR),
                                      (const char*)gl_get_string(constants::GL_TOKEN_RENDERER),
                                      (const char*)gl_get_string(constants::GL_TOKEN_VERSION),
                                      (const char*)gl_get_string(constants::GL_TOKEN_SHADING_LANGUAGE_VERSION),
                                      out_vendor_id);
            }

#if defined(DM_PLATFORM_ANDROID)
            if (library)
            {
                dlclose(library);
            }
#endif
            return result;
        }
#endif
    } // namespace gpu_gl
} // namespace sentinel
