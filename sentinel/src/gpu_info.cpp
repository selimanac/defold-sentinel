#include "platform.h"
#include "gpu_info.h"

#include <cstdint>
#include <cstring>

#include <dmsdk/graphics/graphics.h>

#include "gpu_drm.h"
#include "gpu_dxgi.h"
#include "gpu_gl.h"
#include "gpu_metal.h"
#include "gpu_vulkan.h"
#include "gpu_web.h"
#include "utils.h"

namespace sentinel
{
    namespace gpu_info
    {
        namespace
        {
            const char* AdapterFamilyToApiType(dmGraphics::AdapterFamily family)
            {
                switch (family)
                {
#if defined(DM_PLATFORM_HTML5)
                    // Defold reports WebGL as the OpenGL family on web.
                    case dmGraphics::ADAPTER_FAMILY_OPENGL:
                    case dmGraphics::ADAPTER_FAMILY_OPENGLES:
                        return "WebGL";
#else
                    case dmGraphics::ADAPTER_FAMILY_OPENGL:
                        return "OpenGL";
                    case dmGraphics::ADAPTER_FAMILY_OPENGLES:
                        return "OpenGL ES";
#endif
                    case dmGraphics::ADAPTER_FAMILY_VULKAN:
                        return "Vulkan";
                    case dmGraphics::ADAPTER_FAMILY_DIRECTX:
                        return "DirectX 12";
                    case dmGraphics::ADAPTER_FAMILY_METAL:
                        return "Metal";
                    case dmGraphics::ADAPTER_FAMILY_WEBGPU:
                        return "WebGPU";
                    default:
                        return 0;
                }
            }

            bool IsGLFamily(dmGraphics::AdapterFamily family)
            {
                return family == dmGraphics::ADAPTER_FAMILY_OPENGL || family == dmGraphics::ADAPTER_FAMILY_OPENGLES;
            }

            // Keeps RESULT_OK once any source reported values.
            Result Merge(Result current, Result next)
            {
                return (current == RESULT_OK || next == RESULT_OK) ? RESULT_OK : RESULT_NO_DATA;
            }
        } // namespace

        Result Collect(GpuInfo* info)
        {
            memset(info, 0, sizeof(*info));

            dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
            Result result                    = RESULT_NO_DATA;
            uint32_t api_vendor_id           = 0;
            uint32_t api_device_id           = 0;
            (void)api_vendor_id;
            (void)api_device_id;

            const char* api_type = AdapterFamilyToApiType(family);
            if (api_type)
            {
                utils::SetString(info->m_ApiType, sizeof(info->m_ApiType), api_type);
                result = RESULT_OK;
            }

            // 1. The active graphics API.
#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
            if (IsGLFamily(family))
            {
                result = Merge(result, gpu_gl::CollectLinked(info, &api_vendor_id));
            }
#elif defined(SENTINEL_HAS_DLSYM_GL)
            if (IsGLFamily(family))
            {
                result = Merge(result, gpu_gl::CollectDlsym(info, &api_vendor_id));
            }
#else
            (void)IsGLFamily;
#endif

#if defined(SENTINEL_HAS_VULKAN_QUERY)
            if (family == dmGraphics::ADAPTER_FAMILY_VULKAN)
            {
                result = Merge(result, gpu_vulkan::Collect(info, &api_vendor_id, &api_device_id));
            }
#endif

#if defined(SENTINEL_HAS_APPLE)
            // Metal backend, or Vulkan through MoltenVK (which runs on Metal).
            if (family == dmGraphics::ADAPTER_FAMILY_METAL || family == dmGraphics::ADAPTER_FAMILY_VULKAN)
            {
                result = Merge(result, gpu_metal::Collect(info, family == dmGraphics::ADAPTER_FAMILY_METAL));
            }
#endif

#if defined(DM_PLATFORM_HTML5)
            // WebGL or WebGPU: both report the adapter through a WebGL context.
            result = Merge(result, gpu_web::Collect(info));
#endif

            // 2. Fill whatever the API did not provide from the OS.
#if defined(DM_PLATFORM_WINDOWS)
            result = Merge(result, gpu_dxgi::Collect(info, api_vendor_id, api_device_id, family == dmGraphics::ADAPTER_FAMILY_DIRECTX));
#elif defined(DM_PLATFORM_LINUX)
            result = Merge(result, gpu_drm::Collect(info, api_vendor_id, api_device_id));
#endif

            if (result != RESULT_OK)
            {
                return RESULT_NO_DATA;
            }

            // Sentry requires contexts.gpu.name, and callers concatenate it.
            utils::SetStringIfEmpty(info->m_Name, sizeof(info->m_Name), "Unknown");
            utils::SetStringIfEmpty(info->m_Renderer, sizeof(info->m_Renderer), info->m_Name);
            return RESULT_OK;
        }
    } // namespace gpu_info
} // namespace sentinel
