#include <dmsdk/sdk.h>

#include <stdio.h>

#if defined(DM_PLATFORM_OSX) || defined(DM_PLATFORM_IOS)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

static void PushStringField(lua_State* L, const char* key, const char* value)
{
    if (value && value[0] != '\0')
    {
        lua_pushstring(L, value);
        lua_setfield(L, -2, key);
    }
}

static void PushIntegerField(lua_State* L, const char* key, lua_Integer value)
{
    if (value > 0)
    {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
}

static bool Contains(NSString* value, NSString* needle)
{
    return value && needle && [value rangeOfString:needle options:NSCaseInsensitiveSearch].location != NSNotFound;
}

static const char* InferVendorName(NSString* name)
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

// Builds a feature-level string such as "Metal 3 (Apple8)". Family values are
// raw MTLGPUFamily integers so newer families (Metal4, Apple10) work without
// requiring the newest SDK; supportsFamily returns NO for values the running
// OS does not know.
static void FormatMetalVersion(id<MTLDevice> device, char* buffer, size_t buffer_size)
{
    snprintf(buffer, buffer_size, "Metal");

    if (@available(macOS 10.15, iOS 13.0, *))
    {
        // MTLGPUFamilyMetal3 = 5001, MTLGPUFamilyMetal4 = 5002.
        int metal_version = 0;
        for (int v = 4; v >= 3; --v)
        {
            if ([device supportsFamily:(MTLGPUFamily) (5001 + (v - 3))])
            {
                metal_version = v;
                break;
            }
        }

        // MTLGPUFamilyApple1 = 1001 ... MTLGPUFamilyApple10 = 1010.
        int apple_family = 0;
        for (int f = 10; f >= 1; --f)
        {
            if ([device supportsFamily:(MTLGPUFamily) (1000 + f)])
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

// Builds the Metal Shading Language version, e.g. "MSL 3.2". The default
// compile options carry the newest version the OS supports. MTLLanguageVersion
// packs it as (major << 16) | minor, so newer versions decode without a newer SDK.
static bool FormatMetalShaderLevel(char* buffer, size_t buffer_size)
{
    MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
    if (!options)
    {
        return false;
    }

    const uint32_t language_version = (uint32_t) [options languageVersion];
#if !__has_feature(objc_arc)
    [options release];
#endif

    const uint32_t major = language_version >> 16;
    const uint32_t minor = language_version & 0xFFFF;
    if (major == 0)
    {
        return false;
    }

    snprintf(buffer, buffer_size, "MSL %u.%u", major, minor);
    return true;
}

extern "C" bool SentinelPushMetalGpuInfo(lua_State* L, bool push_api_fields)
{
    @autoreleasepool
    {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device)
        {
            return false;
        }

        NSString* name = [device name];
        const char* name_utf8 = name ? [name UTF8String] : 0;

        if (push_api_fields)
        {
            PushStringField(L, "api_type", "Metal");
            char version[32];
            FormatMetalVersion(device, version, sizeof(version));
            PushStringField(L, "version", version);
        }
        // Metal device names are e.g. "Apple M2", "AMD Radeon Pro 5500M",
        // "Apple A16 GPU".
        PushStringField(L, "name", name_utf8);
        PushStringField(L, "renderer", name_utf8);
        PushStringField(L, "vendor_name", InferVendorName(name));

        // Also for Vulkan: MoltenVK translates shaders to MSL.
        char shader_level[32];
        if (FormatMetalShaderLevel(shader_level, sizeof(shader_level)))
        {
            PushStringField(L, "graphics_shader_level", shader_level);
        }

        if ([device respondsToSelector:@selector(registryID)])
        {
            uint64_t registry_id = [device registryID];
            if (registry_id != 0)
            {
                char buffer[32];
                snprintf(buffer, sizeof(buffer), "0x%llx", (unsigned long long) registry_id);
                PushStringField(L, "id", buffer);
            }
        }

        if ([device respondsToSelector:@selector(recommendedMaxWorkingSetSize)])
        {
            uint64_t memory_size = [device recommendedMaxWorkingSetSize];
            PushIntegerField(L, "memory_size", (lua_Integer) (memory_size / (1024ULL * 1024ULL)));
        }

        return true;
    }
}
#else
extern "C" bool SentinelPushMetalGpuInfo(lua_State* L, bool push_api_fields)
{
    return false;
}
#endif
