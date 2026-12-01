#include "platform.h"
#include "gpu_metal.h"

#if defined(SENTINEL_HAS_APPLE)

#include <cstdint>
#include <cstdio>

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "const.h"
#include "utils.h"

namespace sentinel
{
namespace gpu_metal
{
    namespace
    {
        bool Contains(NSString* value, NSString* needle)
        {
            return value && needle && [value rangeOfString:needle options:NSCaseInsensitiveSearch].location != NSNotFound;
        }

        const char* InferVendorName(NSString* name)
        {
            if (Contains(name, @"AMD") || Contains(name, @"Radeon"))
            {
                return "AMD";
            }
            if (Contains(name, @"Intel"))
            {
                return "Intel";
            }
            if (Contains(name, @"NVIDIA") || Contains(name, @"GeForce"))
            {
                return "NVIDIA";
            }
            if (Contains(name, @"Apple"))
            {
                return "Apple";
            }

            return 0;
        }

        // Builds a feature-level string such as "Metal 3 (Apple8)". Family
        // values are raw MTLGPUFamily integers so newer families (Metal4,
        // Apple10) work without requiring the newest SDK; supportsFamily
        // returns NO for values the running OS does not know.
        void FormatVersion(id<MTLDevice> device, char* buffer, uint32_t buffer_size)
        {
            snprintf(buffer, buffer_size, "Metal");

            if (@available(macOS 10.15, iOS 13.0, *))
            {
                // MTLGPUFamilyMetal3 = 5001, MTLGPUFamilyMetal4 = 5002.
                int32_t metal_version = 0;
                for (int32_t v = 4; v >= 3; --v)
                {
                    if ([device supportsFamily:(MTLGPUFamily)(5001 + (v - 3))])
                    {
                        metal_version = v;
                        break;
                    }
                }

                // MTLGPUFamilyApple1 = 1001 ... MTLGPUFamilyApple10 = 1010.
                int32_t apple_family = 0;
                for (int32_t f = 10; f >= 1; --f)
                {
                    if ([device supportsFamily:(MTLGPUFamily)(1000 + f)])
                    {
                        apple_family = f;
                        break;
                    }
                }

                if (metal_version > 0 && apple_family > 0)
                {
                    snprintf(buffer, buffer_size, "Metal %d (Apple%d)", metal_version, apple_family);
                }
                else if (metal_version > 0)
                {
                    snprintf(buffer, buffer_size, "Metal %d", metal_version);
                }
                else if (apple_family > 0)
                {
                    snprintf(buffer, buffer_size, "Metal (Apple%d)", apple_family);
                }
            }
        }

        // Builds the Metal Shading Language version, e.g. "MSL 3.2". The
        // default compile options carry the newest version the OS supports.
        // MTLLanguageVersion packs it as (major << 16) | minor, so newer
        // versions decode without a newer SDK.
        Result FormatShaderLevel(char* buffer, uint32_t buffer_size)
        {
            MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
            if (!options)
            {
                return RESULT_UNAVAILABLE;
            }

            const uint32_t language_version = (uint32_t)[options languageVersion];
#if !__has_feature(objc_arc)
            [options release];
#endif

            const uint32_t major = language_version >> 16;
            const uint32_t minor = language_version & 0xFFFF;
            if (major == 0)
            {
                return RESULT_NO_DATA;
            }

            snprintf(buffer, buffer_size, "MSL %u.%u", major, minor);
            return RESULT_OK;
        }
    } // namespace

    Result Collect(GpuInfo* info, bool fill_api_fields)
    {
        @autoreleasepool
        {
            id<MTLDevice> device = MTLCreateSystemDefaultDevice();
            if (!device)
            {
                return RESULT_UNAVAILABLE;
            }

            NSString* name        = [device name];
            const char* name_utf8 = name ? [name UTF8String] : 0;

            if (fill_api_fields)
            {
                utils::SetString(info->m_ApiType, sizeof(info->m_ApiType), "Metal");
                char version[32];
                FormatVersion(device, version, sizeof(version));
                utils::SetString(info->m_Version, sizeof(info->m_Version), version);
            }
            // Metal device names are e.g. "Apple M2", "AMD Radeon Pro 5500M",
            // "Apple A16 GPU".
            utils::SetString(info->m_Name, sizeof(info->m_Name), name_utf8);
            utils::SetString(info->m_Renderer, sizeof(info->m_Renderer), name_utf8);
            utils::SetString(info->m_VendorName, sizeof(info->m_VendorName), InferVendorName(name));

            // Also for Vulkan: MoltenVK translates shaders to MSL.
            char shader_level[32];
            if (FormatShaderLevel(shader_level, sizeof(shader_level)) == RESULT_OK)
            {
                utils::SetString(info->m_ShaderLevel, sizeof(info->m_ShaderLevel), shader_level);
            }

            if ([device respondsToSelector:@selector(registryID)])
            {
                uint64_t registry_id = [device registryID];
                if (registry_id != 0)
                {
                    char buffer[constants::GPU_ID_SIZE];
                    snprintf(buffer, sizeof(buffer), "0x%llx", (unsigned long long)registry_id);
                    utils::SetString(info->m_Id, sizeof(info->m_Id), buffer);
                }
            }

            if ([device respondsToSelector:@selector(recommendedMaxWorkingSetSize)])
            {
                uint64_t memory_mb = [device recommendedMaxWorkingSetSize] / constants::BYTES_PER_MB;
                if (memory_mb > 0)
                {
                    info->m_MemorySizeMB = (uint32_t)memory_mb;
                }
            }

            return RESULT_OK;
        }
    }
} // namespace gpu_metal
} // namespace sentinel

#endif // SENTINEL_HAS_APPLE
