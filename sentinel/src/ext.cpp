#if defined(DM_PLATFORM_WINDOWS) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif

#define MODULE_NAME "sentinel_native"

#include <dmsdk/sdk.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/mutex.h>
#include <dmsdk/dlib/time.h>
#include <dmsdk/graphics/graphics.h>

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#if defined(DM_PLATFORM_WINDOWS)
#include <windows.h>
#include <GL/gl.h>
#include <dxgi.h>
#include <d3d12.h>
#elif defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID)
#include <dirent.h>
#include <dlfcn.h>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(DM_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif
#elif defined(DM_PLATFORM_OSX)
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <OpenGL/gl3.h>
#include <sys/sysctl.h>
#elif defined(DM_PLATFORM_IOS)
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <sys/sysctl.h>
#endif

// Platform groups.
#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID) || defined(DM_PLATFORM_WINDOWS)
#define SENTINEL_HAS_VULKAN_QUERY 1
#endif
#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID) || defined(DM_PLATFORM_IOS)
#define SENTINEL_HAS_DLSYM_GL 1
#endif
#if defined(DM_PLATFORM_OSX) || defined(DM_PLATFORM_IOS)
#define SENTINEL_HAS_APPLE 1
#endif
#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID)
#define SENTINEL_HAS_PROCFS 1
#endif

#if defined(SENTINEL_HAS_APPLE)
// gpu_info_apple.mm
extern "C" bool SentinelPushMetalGpuInfo(lua_State* L, bool push_api_fields);
#endif

#if defined(DM_PLATFORM_HTML5)
// lib/web/library_sentinel.js
extern "C" int SentinelWebGetGpuInfo(char* buffer, int buffer_size);
extern "C" int SentinelWebGetProcessorCount();
extern "C" double SentinelWebGetDeviceMemoryGB();
#endif

#if defined(DM_PLATFORM_WINDOWS)
// The system <GL/gl.h> on Windows only declares OpenGL 1.1, so this GL 2.0
// token (used by glGetString below) isn't defined without pulling in glext.h.
#ifndef GL_SHADING_LANGUAGE_VERSION
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#endif
#endif

// ---------------------------------------------------------------------------
// Lua table helpers. All push into the table at the top of the stack.
// ---------------------------------------------------------------------------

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

static void PushNumberField(lua_State* L, const char* key, double value)
{
    if (value > 0)
    {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
}

static bool HasField(lua_State* L, const char* key)
{
    lua_getfield(L, -1, key);
    bool has_field = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return has_field;
}

static void PushStringFieldIfMissing(lua_State* L, const char* key, const char* value)
{
    if (value && value[0] != '\0' && !HasField(L, key))
    {
        PushStringField(L, key, value);
    }
}

// PCI-style IDs are always formatted as "0x%04x" so all platforms agree.
static void FormatPciId(uint32_t value, char* buffer, size_t buffer_size)
{
    snprintf(buffer, buffer_size, "0x%04x", value);
}

static void PushPciIdFieldIfMissing(lua_State* L, const char* key, uint32_t value)
{
    if (value == 0)
    {
        return;
    }

    char buffer[16];
    FormatPciId(value, buffer, sizeof(buffer));
    PushStringFieldIfMissing(L, key, buffer);
}

// ---------------------------------------------------------------------------
// Vendor helpers
// ---------------------------------------------------------------------------

static const char* VendorIdToName(uint32_t vendor_id)
{
    switch (vendor_id)
    {
        case 0x1002:
            return "AMD";
        case 0x10DE:
            return "NVIDIA";
        case 0x8086:
            return "Intel";
        case 0x1414:
            return "Microsoft";
        case 0x13B5:
            return "ARM";
        case 0x5143:
            return "Qualcomm";
        case 0x1010:
            return "Imagination";
        case 0x144D:
            return "Samsung";
        case 0x14E4:
            return "Broadcom";
        case 0x1AF4:
            return "VirtIO";
        case 0x15AD:
            return "VMware";
        case 0x106B:
            return "Apple";
        default:
            return 0;
    }
}

static bool ContainsNoCase(const char* haystack, const char* needle)
{
    if (!haystack || !needle || needle[0] == '\0')
    {
        return false;
    }

    for (const char* h = haystack; *h != '\0'; ++h)
    {
        const char* a = h;
        const char* b = needle;
        while (*a != '\0' && *b != '\0' && tolower((unsigned char)*a) == tolower((unsigned char)*b))
        {
            ++a;
            ++b;
        }
        if (*b == '\0')
        {
            return true;
        }
    }
    return false;
}

// Best-effort PCI vendor ID from a GL vendor/renderer string. Used to match
// the GL adapter against DXGI/DRM adapters on multi-GPU systems.
static uint32_t InferVendorIdFromString(const char* value)
{
    if (ContainsNoCase(value, "NVIDIA") || ContainsNoCase(value, "GeForce") || ContainsNoCase(value, "Quadro"))
    {
        return 0x10DE;
    }
    if (ContainsNoCase(value, "AMD") || ContainsNoCase(value, "Radeon"))
    {
        return 0x1002;
    }
    if (ContainsNoCase(value, "Intel"))
    {
        return 0x8086;
    }
    if (ContainsNoCase(value, "Adreno") || ContainsNoCase(value, "Qualcomm"))
    {
        return 0x5143;
    }
    if (ContainsNoCase(value, "Mali"))
    {
        return 0x13B5;
    }
    if (ContainsNoCase(value, "PowerVR"))
    {
        return 0x1010;
    }
    if (ContainsNoCase(value, "Apple"))
    {
        return 0x106B;
    }
    return 0;
}

static const char* AdapterFamilyToApiType(dmGraphics::AdapterFamily family)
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

static bool IsGLFamily(dmGraphics::AdapterFamily family)
{
    return family == dmGraphics::ADAPTER_FAMILY_OPENGL || family == dmGraphics::ADAPTER_FAMILY_OPENGLES;
}

// ---------------------------------------------------------------------------
// OpenGL / OpenGL ES / WebGL strings
// ---------------------------------------------------------------------------

#define SENTINEL_GL_VENDOR                   0x1F00
#define SENTINEL_GL_RENDERER                 0x1F01
#define SENTINEL_GL_VERSION                  0x1F02
#define SENTINEL_GL_SHADING_LANGUAGE_VERSION 0x8B8C

// Copies a GL renderer string without NVIDIA's bus/CPU suffix, so
// "NVIDIA GeForce GTX 960/PCIe/SSE2" becomes "NVIDIA GeForce GTX 960", the
// name DXGI and Vulkan report for the same GPU.
static void StripGLRendererSuffix(const char* renderer, char* buffer, size_t buffer_size)
{
    snprintf(buffer, buffer_size, "%s", renderer ? renderer : "");

    static const char* suffixes[] = { "/PCIe", "/PCI", "/AGP", "/SSE" };
    char* cut                     = 0;
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i)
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

static bool PushGLStrings(lua_State* L, const char* vendor, const char* renderer, const char* version, const char* shading_language_version, uint32_t* out_vendor_id)
{
    uint32_t vendor_id = InferVendorIdFromString(renderer);
    if (vendor_id == 0)
    {
        vendor_id = InferVendorIdFromString(vendor);
    }

    // `renderer` keeps the raw GL string; `name` and `vendor_name` match what
    // the other backends report for the same GPU ("NVIDIA", not
    // "NVIDIA Corporation"), so Sentry groups them together.
    char name[256];
    StripGLRendererSuffix(renderer, name, sizeof(name));
    const char* vendor_name = VendorIdToName(vendor_id);

    PushStringField(L, "name", name);
    PushStringField(L, "renderer", renderer);
    PushStringField(L, "version", version);
    PushStringField(L, "vendor_name", vendor_name ? vendor_name : vendor);
    PushStringField(L, "graphics_shader_level", shading_language_version);

    if (out_vendor_id)
    {
        *out_vendor_id = vendor_id;
    }

    return (renderer && renderer[0]) || (version && version[0]) || (vendor && vendor[0]) || (shading_language_version && shading_language_version[0]);
}

#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
// Windows and macOS link the GL library directly (see ext.manifest).
static bool CollectLinkedGLGpuInfo(lua_State* L, uint32_t* out_vendor_id)
{
    return PushGLStrings(L,
                         (const char*)glGetString(GL_VENDOR),
                         (const char*)glGetString(GL_RENDERER),
                         (const char*)glGetString(GL_VERSION),
                         (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION),
                         out_vendor_id);
}
#endif

#if defined(SENTINEL_HAS_DLSYM_GL)
// glGetString is resolved at runtime from the GL library the engine already
// loaded, so the extension does not link against it.
typedef const unsigned char* (*SentinelGlGetStringFn)(unsigned int name);

static bool CollectDlsymGLGpuInfo(lua_State* L, uint32_t* out_vendor_id)
{
    SentinelGlGetStringFn gl_get_string = (SentinelGlGetStringFn)dlsym(RTLD_DEFAULT, "glGetString");
#if defined(DM_PLATFORM_ANDROID)
    void* library = 0;
    if (!gl_get_string)
    {
        library = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        if (library)
        {
            gl_get_string = (SentinelGlGetStringFn)dlsym(library, "glGetString");
        }
    }
#endif

    bool has_values = false;
    if (gl_get_string)
    {
        has_values = PushGLStrings(L,
                                   (const char*)gl_get_string(SENTINEL_GL_VENDOR),
                                   (const char*)gl_get_string(SENTINEL_GL_RENDERER),
                                   (const char*)gl_get_string(SENTINEL_GL_VERSION),
                                   (const char*)gl_get_string(SENTINEL_GL_SHADING_LANGUAGE_VERSION),
                                   out_vendor_id);
    }

#if defined(DM_PLATFORM_ANDROID)
    if (library)
    {
        dlclose(library);
    }
#endif
    return has_values;
}
#endif

// ---------------------------------------------------------------------------
// Vulkan physical-device query (Linux, Android, Windows)
//
// Minimal local declarations so no Vulkan headers or link dependency are
// needed. Only used when the engine runs the Vulkan backend, so the loader is
// already loaded by the engine.
// ---------------------------------------------------------------------------

#if defined(SENTINEL_HAS_VULKAN_QUERY)

#if defined(DM_PLATFORM_WINDOWS)
#define SENTINEL_VKAPI __stdcall
#else
#define SENTINEL_VKAPI
#endif

typedef struct SentinelVkInstance_T*       SentinelVkInstance;
typedef struct SentinelVkPhysicalDevice_T* SentinelVkPhysicalDevice;
typedef void(SENTINEL_VKAPI* SentinelVkVoidFunction)(void);
typedef SentinelVkVoidFunction(SENTINEL_VKAPI* SentinelVkGetInstanceProcAddrFn)(SentinelVkInstance instance, const char* name);
typedef int32_t(SENTINEL_VKAPI* SentinelVkCreateInstanceFn)(const void* create_info, const void* allocator, SentinelVkInstance* instance);
typedef void(SENTINEL_VKAPI* SentinelVkDestroyInstanceFn)(SentinelVkInstance instance, const void* allocator);
typedef int32_t(SENTINEL_VKAPI* SentinelVkEnumeratePhysicalDevicesFn)(SentinelVkInstance instance, uint32_t* count, SentinelVkPhysicalDevice* devices);
typedef void(SENTINEL_VKAPI* SentinelVkGetPhysicalDevicePropertiesFn)(SentinelVkPhysicalDevice device, void* properties);

#define SENTINEL_VK_STRUCTURE_TYPE_APPLICATION_INFO     0
#define SENTINEL_VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO 1
#define SENTINEL_VK_SUCCESS                             0
#define SENTINEL_VK_INCOMPLETE                          5
#define SENTINEL_VK_API_VERSION_1_0                     (1u << 22)
#define SENTINEL_VK_PHYSICAL_DEVICE_TYPE_CPU            4
#define SENTINEL_VK_MAX_PHYSICAL_DEVICES                16

struct SentinelVkApplicationInfo
{
    int32_t     sType;
    const void* pNext;
    const char* pApplicationName;
    uint32_t    applicationVersion;
    const char* pEngineName;
    uint32_t    engineVersion;
    uint32_t    apiVersion;
};

struct SentinelVkInstanceCreateInfo
{
    int32_t                          sType;
    const void*                      pNext;
    uint32_t                         flags;
    const SentinelVkApplicationInfo* pApplicationInfo;
    uint32_t                         enabledLayerCount;
    const char* const*               ppEnabledLayerNames;
    uint32_t                         enabledExtensionCount;
    const char* const*               ppEnabledExtensionNames;
};

// Leading fields of VkPhysicalDeviceProperties. The trailing buffer is larger
// than the remainder of the real struct (~824 bytes total) so the driver's
// full write stays in bounds; uint64_t keeps it 8-byte aligned.
struct SentinelVkPhysicalDeviceProperties
{
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    int32_t  deviceType;
    char     deviceName[256];
    uint64_t remainder[256];
};

struct SentinelVulkanDevice
{
    char     name[256];
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t api_version;
    uint32_t driver_version;
};

// Resolves vkGetInstanceProcAddr. `out_module` receives a handle the caller
// must release with ReleaseVulkanLoader (may be null).
static SentinelVkGetInstanceProcAddrFn ResolveVulkanLoader(void** out_module)
{
    *out_module = 0;
#if defined(DM_PLATFORM_WINDOWS)
    HMODULE module = GetModuleHandleA("vulkan-1.dll");
    if (!module)
    {
        module      = LoadLibraryA("vulkan-1.dll");
        *out_module = (void*)module;
    }
    return module ? (SentinelVkGetInstanceProcAddrFn)GetProcAddress(module, "vkGetInstanceProcAddr") : 0;
#else
    SentinelVkGetInstanceProcAddrFn fn = (SentinelVkGetInstanceProcAddrFn)dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr");
    if (fn)
    {
        return fn;
    }

    static const char* names[] = { "libvulkan.so.1", "libvulkan.so", 0 };
    for (int i = 0; names[i] != 0; ++i)
    {
        void* module = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (module)
        {
            *out_module = module;
            return (SentinelVkGetInstanceProcAddrFn)dlsym(module, "vkGetInstanceProcAddr");
        }
    }
    return 0;
#endif
}

static void ReleaseVulkanLoader(void* module)
{
    if (!module)
    {
        return;
    }
#if defined(DM_PLATFORM_WINDOWS)
    FreeLibrary((HMODULE)module);
#else
    dlclose(module);
#endif
}

static bool QueryVulkanDevice(SentinelVulkanDevice* out)
{
    memset(out, 0, sizeof(*out));

    void* module                                           = 0;
    SentinelVkGetInstanceProcAddrFn get_instance_proc_addr = ResolveVulkanLoader(&module);
    SentinelVkCreateInstanceFn create_instance             = get_instance_proc_addr ? (SentinelVkCreateInstanceFn)get_instance_proc_addr(0, "vkCreateInstance") : 0;

    bool found = false;
    if (create_instance)
    {
        SentinelVkApplicationInfo app_info;
        memset(&app_info, 0, sizeof(app_info));
        app_info.sType            = SENTINEL_VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app_info.pApplicationName = "sentinel";
        app_info.apiVersion       = SENTINEL_VK_API_VERSION_1_0;

        SentinelVkInstanceCreateInfo create_info;
        memset(&create_info, 0, sizeof(create_info));
        create_info.sType            = SENTINEL_VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        create_info.pApplicationInfo = &app_info;

        SentinelVkInstance instance = 0;
        if (create_instance(&create_info, 0, &instance) == SENTINEL_VK_SUCCESS && instance)
        {
            SentinelVkDestroyInstanceFn destroy_instance                  = (SentinelVkDestroyInstanceFn)get_instance_proc_addr(instance, "vkDestroyInstance");
            SentinelVkEnumeratePhysicalDevicesFn enumerate_devices        = (SentinelVkEnumeratePhysicalDevicesFn)get_instance_proc_addr(instance, "vkEnumeratePhysicalDevices");
            SentinelVkGetPhysicalDevicePropertiesFn get_device_properties = (SentinelVkGetPhysicalDevicePropertiesFn)get_instance_proc_addr(instance, "vkGetPhysicalDeviceProperties");

            SentinelVkPhysicalDevice devices[SENTINEL_VK_MAX_PHYSICAL_DEVICES];
            uint32_t device_count = SENTINEL_VK_MAX_PHYSICAL_DEVICES;
            int32_t result        = enumerate_devices ? enumerate_devices(instance, &device_count, devices) : -1;
            if (get_device_properties && (result == SENTINEL_VK_SUCCESS || result == SENTINEL_VK_INCOMPLETE) && device_count > 0)
            {
                // Defold uses the first suitable device in enumeration order
                // (verified on Linux), so take the first non-CPU device; this
                // skips software rasterizers such as llvmpipe/lavapipe.
                SentinelVkPhysicalDeviceProperties properties;
                for (uint32_t i = 0; i < device_count; ++i)
                {
                    memset(&properties, 0, sizeof(properties));
                    get_device_properties(devices[i], &properties);
                    bool is_cpu = properties.deviceType == SENTINEL_VK_PHYSICAL_DEVICE_TYPE_CPU;
                    if (!found || !is_cpu)
                    {
                        properties.deviceName[sizeof(properties.deviceName) - 1] = '\0';
                        snprintf(out->name, sizeof(out->name), "%s", properties.deviceName);
                        out->vendor_id      = properties.vendorID;
                        out->device_id      = properties.deviceID;
                        out->api_version    = properties.apiVersion;
                        out->driver_version = properties.driverVersion;
                        found               = true;
                    }
                    if (!is_cpu)
                    {
                        break;
                    }
                }
            }

            if (destroy_instance)
            {
                destroy_instance(instance, 0);
            }
        }
    }

    ReleaseVulkanLoader(module);
    return found;
}

static bool FormatVulkanDriverVersion(uint32_t vendor_id, uint32_t version, char* buffer, size_t buffer_size)
{
#if defined(DM_PLATFORM_WINDOWS)
    // DXGI reports the driver version for every backend on Windows (see
    // FormatWindowsDriverVersion), so all backends agree.
    (void)vendor_id;
    (void)version;
    (void)buffer;
    (void)buffer_size;
    return false;
#else
    if (vendor_id == 0x10DE)
    {
        // NVIDIA packs the driver version as 10.8.8.6 bits, e.g. "550.54.14".
        snprintf(buffer, buffer_size, "%u.%u.%02u", (version >> 22) & 0x3FF, (version >> 14) & 0xFF, (version >> 6) & 0xFF);
        return true;
    }

    snprintf(buffer, buffer_size, "%u.%u.%u", (version >> 22) & 0x7F, (version >> 12) & 0x3FF, version & 0xFFF);
    return true;
#endif
}

static bool CollectVulkanGpuInfo(lua_State* L, uint32_t* out_vendor_id, uint32_t* out_device_id)
{
    SentinelVulkanDevice device;
    if (!QueryVulkanDevice(&device))
    {
        return false;
    }

    char buffer[64];
    PushStringField(L, "name", device.name);
    PushStringField(L, "renderer", device.name);
    PushStringField(L, "vendor_name", VendorIdToName(device.vendor_id));
    PushPciIdFieldIfMissing(L, "vendor_id", device.vendor_id);
    PushPciIdFieldIfMissing(L, "device_id", device.device_id);
    PushPciIdFieldIfMissing(L, "id", device.device_id);

    snprintf(buffer, sizeof(buffer), "%u.%u.%u", (device.api_version >> 22) & 0x7F, (device.api_version >> 12) & 0x3FF, device.api_version & 0xFFF);
    PushStringField(L, "version", buffer);

    if (FormatVulkanDriverVersion(device.vendor_id, device.driver_version, buffer, sizeof(buffer)))
    {
        PushStringField(L, "driver_version", buffer);
    }

    *out_vendor_id = device.vendor_id;
    *out_device_id = device.device_id;
    return true;
}

#endif // SENTINEL_HAS_VULKAN_QUERY

// ---------------------------------------------------------------------------
// Apple (macOS, iOS): sysctl + mach
// ---------------------------------------------------------------------------

#if defined(SENTINEL_HAS_APPLE)
static bool ReadSysctlString(const char* name, char* buffer, size_t buffer_size)
{
    if (!buffer || buffer_size == 0)
    {
        return false;
    }

    size_t size = buffer_size;
    if (sysctlbyname(name, buffer, &size, 0, 0) != 0 || size == 0)
    {
        buffer[0] = '\0';
        return false;
    }

    buffer[buffer_size - 1] = '\0';
    return buffer[0] != '\0';
}

static bool ReadSysctlInt(const char* name, int* value)
{
    size_t size = sizeof(*value);
    return value && sysctlbyname(name, value, &size, 0, 0) == 0;
}

static bool ReadSysctlUInt64(const char* name, uint64_t* value)
{
    size_t size = sizeof(*value);
    return value && sysctlbyname(name, value, &size, 0, 0) == 0;
}

static uint64_t GetMachFreeMemoryBytes()
{
    mach_port_t host    = mach_host_self();
    vm_size_t page_size = 0;
    if (host_page_size(host, &page_size) != KERN_SUCCESS || page_size == 0)
    {
        mach_port_deallocate(mach_task_self(), host);
        return 0;
    }

    vm_statistics64_data_t vm_stat;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm_stat, &count) != KERN_SUCCESS)
    {
        mach_port_deallocate(mach_task_self(), host);
        return 0;
    }

    uint64_t pages = (uint64_t)vm_stat.free_count + (uint64_t)vm_stat.inactive_count + (uint64_t)vm_stat.speculative_count;
    uint64_t bytes = pages * (uint64_t)page_size;
    mach_port_deallocate(mach_task_self(), host);
    return bytes;
}

static bool CollectAppleDeviceInfo(lua_State* L)
{
    bool has_values = false;

#if defined(DM_PLATFORM_IOS)
    // On iOS hw.machine is the model identifier (e.g. "iPhone15,2"), not the
    // architecture, so the architecture comes from the compiler.
#if defined(__arm64__) || defined(__aarch64__)
    PushStringField(L, "arch", "arm64");
#elif defined(__x86_64__)
    PushStringField(L, "arch", "x86_64");
#elif defined(__arm__)
    PushStringField(L, "arch", "armv7");
#endif
    has_values = true;
#else
    char arch[128];
    if (ReadSysctlString("hw.machine", arch, sizeof(arch)))
    {
        PushStringField(L, "arch", arch);
        has_values = true;
    }
#endif

    char cpu_description[256];
    if (ReadSysctlString("machdep.cpu.brand_string", cpu_description, sizeof(cpu_description)) ||
#if defined(DM_PLATFORM_IOS)
        ReadSysctlString("hw.machine", cpu_description, sizeof(cpu_description)) ||
#endif
        ReadSysctlString("hw.model", cpu_description, sizeof(cpu_description)))
    {
        PushStringField(L, "cpu_description", cpu_description);
        has_values = true;
    }

    int logical_cpu = 0;
    if (ReadSysctlInt("hw.logicalcpu", &logical_cpu))
    {
        PushIntegerField(L, "processor_count", logical_cpu);
        has_values = true;
    }

    uint64_t memory_size = 0;
    if (ReadSysctlUInt64("hw.memsize", &memory_size))
    {
        PushNumberField(L, "memory_size", (double)memory_size);
        has_values = true;
    }

    uint64_t cpu_frequency = 0;
    if (ReadSysctlUInt64("hw.cpufrequency", &cpu_frequency) && cpu_frequency > 0)
    {
        PushNumberField(L, "processor_frequency", (double)(cpu_frequency / 1000000ULL));
        has_values = true;
    }

    return has_values;
}
#endif // SENTINEL_HAS_APPLE

// ---------------------------------------------------------------------------
// Windows: DXGI + system info
// ---------------------------------------------------------------------------

#if defined(DM_PLATFORM_WINDOWS)
static bool WideToUtf8(const wchar_t* source, char* buffer, int buffer_size)
{
    if (!source || !buffer || buffer_size <= 0)
    {
        return false;
    }

    int length = WideCharToMultiByte(CP_UTF8, 0, source, -1, buffer, buffer_size, 0, 0);
    if (length <= 0)
    {
        buffer[0] = '\0';
        return false;
    }

    buffer[buffer_size - 1] = '\0';
    return true;
}

static int ScoreDxgiAdapter(const DXGI_ADAPTER_DESC1& desc, uint32_t want_vendor_id, uint32_t want_device_id)
{
    int score = 0;
    if (want_device_id != 0 && desc.DeviceId == want_device_id)
    {
        score += 2;
    }
    if (want_vendor_id != 0 && desc.VendorId == want_vendor_id)
    {
        score += 1;
    }
    return score;
}

// Formats the user-mode driver version as users know it. NVIDIA's release
// number is the last five digits of the Windows version, so
// "32.0.15.8278" becomes "582.78". Other vendors publish the Windows version
// itself, e.g. Intel "31.0.101.5186".
static void FormatWindowsDriverVersion(uint32_t vendor_id, LARGE_INTEGER umd_version, char* buffer, size_t buffer_size)
{
    unsigned a = HIWORD(umd_version.HighPart);
    unsigned b = LOWORD(umd_version.HighPart);
    unsigned c = HIWORD(umd_version.LowPart);
    unsigned d = LOWORD(umd_version.LowPart);

    if (vendor_id == 0x10DE)
    {
        unsigned release = (c % 10) * 10000 + d;
        snprintf(buffer, buffer_size, "%u.%02u", release / 100, release % 100);
        return;
    }

    snprintf(buffer, buffer_size, "%u.%u.%u.%u", a, b, c, d);
}

typedef HRESULT(WINAPI* SentinelD3D12CreateDeviceFn)(IUnknown* adapter, D3D_FEATURE_LEVEL minimum_level, REFIID riid, void** device);

// Writes the highest Direct3D feature level of `adapter`, e.g. "12_1". Uses
// the d3d12.dll the DX12 backend already loaded (nothing is linked or loaded
// here). D3D12 devices are per-adapter singletons, so on the engine's adapter
// this returns the engine's own device instead of creating a new one.
static bool QueryD3D12FeatureLevel(IDXGIAdapter1* adapter, char* buffer, size_t buffer_size)
{
    HMODULE module                            = GetModuleHandleA("d3d12.dll");
    SentinelD3D12CreateDeviceFn create_device = module ? (SentinelD3D12CreateDeviceFn)GetProcAddress(module, "D3D12CreateDevice") : 0;
    if (!create_device)
    {
        return false;
    }

    ID3D12Device* device = 0;
    if (FAILED(create_device(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&device)) || !device)
    {
        return false;
    }

    // Highest first. Runtimes that predate 12_2 reject the whole query when
    // it lists a level they do not know, so retry without it.
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_12_2,
        D3D_FEATURE_LEVEL_12_1,
        D3D_FEATURE_LEVEL_12_0,
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    const UINT level_count = (UINT)(sizeof(levels) / sizeof(levels[0]));

    bool found = false;
    for (UINT first = 0; first < 2 && !found; ++first)
    {
        D3D12_FEATURE_DATA_FEATURE_LEVELS data;
        memset(&data, 0, sizeof(data));
        data.NumFeatureLevels        = level_count - first;
        data.pFeatureLevelsRequested = levels + first;
        if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &data, sizeof(data))))
        {
            unsigned level = (unsigned)data.MaxSupportedFeatureLevel;
            snprintf(buffer, buffer_size, "%u_%u", (level >> 12) & 0xF, (level >> 8) & 0xF);
            found = true;
        }
    }

    device->Release();
    return found;
}

// Fills fields the graphics API did not provide from the DXGI adapter that
// matches the active one (by IDs, then vendor), else the first hardware
// adapter (the system default, which D3D12 uses). With `query_d3d12`, also
// reports that adapter's Direct3D feature level as `version`.
static bool CollectWindowsDxgiGpuInfo(lua_State* L, uint32_t want_vendor_id, uint32_t want_device_id, bool query_d3d12)
{
    IDXGIFactory1* factory = 0;
    HRESULT hr             = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if (FAILED(hr) || !factory)
    {
        return false;
    }

    IDXGIAdapter1* best_adapter = 0;
    DXGI_ADAPTER_DESC1 best_desc;
    memset(&best_desc, 0, sizeof(best_desc));
    int best_score = -1;

    for (UINT i = 0; i < 64; ++i)
    {
        IDXGIAdapter1* adapter = 0;
        hr                     = factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND)
        {
            break;
        }
        if (FAILED(hr) || !adapter)
        {
            continue;
        }

        DXGI_ADAPTER_DESC1 desc;
        memset(&desc, 0, sizeof(desc));
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
        {
            int score = ScoreDxgiAdapter(desc, want_vendor_id, want_device_id);
            if (score > best_score)
            {
                if (best_adapter)
                {
                    best_adapter->Release();
                }
                best_adapter = adapter;
                best_desc    = desc;
                best_score   = score;
                continue;
            }
        }

        adapter->Release();
    }

    factory->Release();

    if (!best_adapter)
    {
        return false;
    }

    char name[512];
    if (WideToUtf8(best_desc.Description, name, sizeof(name)))
    {
        PushStringFieldIfMissing(L, "name", name);
        PushStringFieldIfMissing(L, "renderer", name);
    }

    const char* vendor_name = VendorIdToName(best_desc.VendorId);
    PushStringFieldIfMissing(L, "vendor_name", vendor_name ? vendor_name : "Unknown");
    PushPciIdFieldIfMissing(L, "vendor_id", best_desc.VendorId);
    PushPciIdFieldIfMissing(L, "device_id", best_desc.DeviceId);
    PushPciIdFieldIfMissing(L, "id", best_desc.DeviceId);

    if (!HasField(L, "memory_size"))
    {
        PushIntegerField(L, "memory_size", (lua_Integer)(best_desc.DedicatedVideoMemory / (1024ULL * 1024ULL)));
    }

    LARGE_INTEGER umd_version;
    if (SUCCEEDED(best_adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd_version)))
    {
        char driver_version[64];
        FormatWindowsDriverVersion(best_desc.VendorId, umd_version, driver_version, sizeof(driver_version));
        PushStringFieldIfMissing(L, "driver_version", driver_version);
    }

    char feature_level[16];
    if (query_d3d12 && !HasField(L, "version") && QueryD3D12FeatureLevel(best_adapter, feature_level, sizeof(feature_level)))
    {
        PushStringField(L, "version", feature_level);
    }

    best_adapter->Release();
    return true;
}

static const char* WindowsProcessorArchitectureToString(WORD architecture)
{
    switch (architecture)
    {
        case PROCESSOR_ARCHITECTURE_AMD64:
            return "x86_64";
        case PROCESSOR_ARCHITECTURE_ARM:
            return "arm";
        case PROCESSOR_ARCHITECTURE_ARM64:
            return "arm64";
        case PROCESSOR_ARCHITECTURE_INTEL:
            return "x86";
        case PROCESSOR_ARCHITECTURE_IA64:
            return "ia64";
        default:
            return 0;
    }
}

static bool ReadWindowsRegistryString(HKEY key, const char* name, char* buffer, DWORD buffer_size)
{
    DWORD type  = 0;
    DWORD size  = buffer_size;
    LONG result = RegQueryValueExA(key, name, 0, &type, (LPBYTE)buffer, &size);
    if (result != ERROR_SUCCESS || type != REG_SZ || size == 0)
    {
        if (buffer_size > 0)
        {
            buffer[0] = '\0';
        }
        return false;
    }

    buffer[buffer_size - 1] = '\0';
    return buffer[0] != '\0';
}

static bool ReadWindowsRegistryDword(HKEY key, const char* name, DWORD* value)
{
    DWORD type = 0;
    DWORD size = sizeof(*value);
    return value && RegQueryValueExA(key, name, 0, &type, (LPBYTE)value, &size) == ERROR_SUCCESS && type == REG_DWORD;
}

static uint64_t GetWindowsFreeMemoryBytes()
{
    MEMORYSTATUSEX memory_status;
    memset(&memory_status, 0, sizeof(memory_status));
    memory_status.dwLength = sizeof(memory_status);
    return GlobalMemoryStatusEx(&memory_status) ? (uint64_t)memory_status.ullAvailPhys : 0;
}

static bool CollectWindowsDeviceInfo(lua_State* L)
{
    bool has_values = false;

    MEMORYSTATUSEX memory_status;
    memset(&memory_status, 0, sizeof(memory_status));
    memory_status.dwLength = sizeof(memory_status);
    if (GlobalMemoryStatusEx(&memory_status))
    {
        PushNumberField(L, "memory_size", (double)memory_status.ullTotalPhys);
        has_values = true;
    }

    SYSTEM_INFO system_info;
    memset(&system_info, 0, sizeof(system_info));
    GetNativeSystemInfo(&system_info);
    const char* arch = WindowsProcessorArchitectureToString(system_info.wProcessorArchitecture);
    PushStringField(L, "arch", arch);
    PushIntegerField(L, "processor_count", (lua_Integer)system_info.dwNumberOfProcessors);
    has_values = has_values || system_info.dwNumberOfProcessors > 0 || arch != 0;

    HKEY cpu_key = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_QUERY_VALUE, &cpu_key) == ERROR_SUCCESS)
    {
        char cpu_description[256];
        if (ReadWindowsRegistryString(cpu_key, "ProcessorNameString", cpu_description, sizeof(cpu_description)))
        {
            PushStringField(L, "cpu_description", cpu_description);
            has_values = true;
        }

        DWORD mhz = 0;
        if (ReadWindowsRegistryDword(cpu_key, "~MHz", &mhz))
        {
            PushIntegerField(L, "processor_frequency", (lua_Integer)mhz);
            has_values = true;
        }

        RegCloseKey(cpu_key);
    }

    return has_values;
}
#endif // DM_PLATFORM_WINDOWS

// ---------------------------------------------------------------------------
// Linux / Android: procfs + sysfs
// ---------------------------------------------------------------------------

#if defined(SENTINEL_HAS_PROCFS)
static bool ReadFirstLine(const char* path, char* buffer, int buffer_size)
{
    FILE* file = fopen(path, "r");
    if (!file)
    {
        return false;
    }

    bool ok = fgets(buffer, buffer_size, file) != 0;
    fclose(file);
    if (!ok)
    {
        return false;
    }

    size_t length = strlen(buffer);
    while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
    {
        buffer[--length] = '\0';
    }
    return length > 0;
}

static char* TrimLeft(char* value)
{
    while (value && (*value == ' ' || *value == '\t'))
    {
        ++value;
    }
    return value;
}

static void TrimRight(char* value)
{
    if (!value)
    {
        return;
    }

    size_t length = strlen(value);
    while (length > 0 && (value[length - 1] == '\n' || value[length - 1] == '\r' || value[length - 1] == ' ' || value[length - 1] == '\t'))
    {
        value[--length] = '\0';
    }
}

// Highest cpuinfo_max_freq across CPUs, in MHz. Used when /proc/cpuinfo has
// no "cpu MHz" line (ARM). Taking the max picks the big cores on big.LITTLE.
static double ReadMaxCpuFrequencyMHz(long processor_count)
{
    double max_khz = 0;
    for (long i = 0; i < processor_count && i < 256; ++i)
    {
        char path[128];
        char buffer[32];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%ld/cpufreq/cpuinfo_max_freq", i);
        if (ReadFirstLine(path, buffer, sizeof(buffer)))
        {
            double khz = strtod(buffer, 0);
            if (khz > max_khz)
            {
                max_khz = khz;
            }
        }
    }
    return max_khz / 1000.0;
}

static bool ParseProcCpuInfo(lua_State* L)
{
    FILE* file = fopen("/proc/cpuinfo", "r");
    if (!file)
    {
        return false;
    }

    bool has_values      = false;
    bool has_description = false;
    bool has_frequency   = false;
    char line[512];
    while (fgets(line, sizeof(line), file) != 0)
    {
        char* separator = strchr(line, ':');
        if (!separator)
        {
            continue;
        }

        *separator = '\0';
        char* key  = TrimLeft(line);
        TrimRight(key);
        char* value = TrimLeft(separator + 1);
        TrimRight(value);

        if (!has_description && (strcmp(key, "model name") == 0 || strcmp(key, "Hardware") == 0))
        {
            PushStringField(L, "cpu_description", value);
            has_description = value && value[0] != '\0';
            has_values      = has_values || has_description;
        }
        else if (!has_frequency && strcmp(key, "cpu MHz") == 0)
        {
            double frequency = strtod(value, 0);
            PushNumberField(L, "processor_frequency", frequency);
            has_frequency = frequency > 0;
            has_values    = has_values || has_frequency;
        }

        if (has_description && has_frequency)
        {
            break;
        }
    }

    fclose(file);
    return has_values;
}

#if defined(DM_PLATFORM_ANDROID)
static bool ReadAndroidProperty(const char* name, char* buffer)
{
    // buffer must be at least PROP_VALUE_MAX bytes.
    return __system_property_get(name, buffer) > 0;
}

// Modern arm64 kernels drop "Hardware" from /proc/cpuinfo, so describe the
// SoC from system properties instead, e.g. "QTI SM8550" or "kalama".
static bool PushAndroidCpuDescription(lua_State* L)
{
    char manufacturer[PROP_VALUE_MAX];
    char model[PROP_VALUE_MAX];
    char description[PROP_VALUE_MAX * 2 + 2];

    if (ReadAndroidProperty("ro.soc.model", model)) // Android 12+
    {
        if (ReadAndroidProperty("ro.soc.manufacturer", manufacturer))
        {
            snprintf(description, sizeof(description), "%s %s", manufacturer, model);
        }
        else
        {
            snprintf(description, sizeof(description), "%s", model);
        }
        PushStringField(L, "cpu_description", description);
        return true;
    }

    if (ReadAndroidProperty("ro.board.platform", model) || ReadAndroidProperty("ro.hardware", model))
    {
        PushStringField(L, "cpu_description", model);
        return true;
    }
    return false;
}
#endif

// MemAvailable (kernel's estimate of memory available without swapping)
// matches Windows ullAvailPhys and macOS free+inactive. MemFree, which
// _SC_AVPHYS_PAGES reports, excludes reclaimable page cache and greatly
// underreports. Falls back to it on kernels without MemAvailable (< 3.14).
static uint64_t GetProcFreeMemoryBytes()
{
    FILE* file = fopen("/proc/meminfo", "r");
    if (file)
    {
        char line[256];
        while (fgets(line, sizeof(line), file) != 0)
        {
            if (strncmp(line, "MemAvailable:", 13) == 0)
            {
                fclose(file);
                return (uint64_t)strtoull(line + 13, 0, 10) * 1024ULL;
            }
        }
        fclose(file);
    }

    long page_size       = sysconf(_SC_PAGESIZE);
    long available_pages = sysconf(_SC_AVPHYS_PAGES);
    if (page_size > 0 && available_pages > 0)
    {
        return (uint64_t)page_size * (uint64_t)available_pages;
    }
    return 0;
}

static bool CollectProcDeviceInfo(lua_State* L)
{
    bool has_values = false;

    struct utsname uts;
    if (uname(&uts) == 0)
    {
        PushStringField(L, "arch", uts.machine);
        has_values = true;
    }

    long page_size      = sysconf(_SC_PAGESIZE);
    long physical_pages = sysconf(_SC_PHYS_PAGES);
    if (page_size > 0 && physical_pages > 0)
    {
        PushNumberField(L, "memory_size", (double)((uint64_t)page_size * (uint64_t)physical_pages));
        has_values = true;
    }

    long processor_count = sysconf(_SC_NPROCESSORS_CONF);
    if (processor_count > 0)
    {
        PushIntegerField(L, "processor_count", (lua_Integer)processor_count);
        has_values = true;
    }

    has_values = ParseProcCpuInfo(L) || has_values;

#if defined(DM_PLATFORM_ANDROID)
    if (!HasField(L, "cpu_description"))
    {
        has_values = PushAndroidCpuDescription(L) || has_values;
    }
#endif

    if (!HasField(L, "processor_frequency") && processor_count > 0)
    {
        double frequency = ReadMaxCpuFrequencyMHz(processor_count);
        if (frequency > 0)
        {
            PushNumberField(L, "processor_frequency", frequency);
            has_values = true;
        }
    }

    return has_values;
}
#endif // SENTINEL_HAS_PROCFS

#if defined(DM_PLATFORM_LINUX)
// DRM sysfs and pci.ids. Not used on Android: SELinux blocks /sys/class/drm.

static bool IsDrmCardDevice(const char* name)
{
    // Only "cardN" device directories, not connectors like "card0-DP-1".
    if (strncmp(name, "card", 4) != 0 || name[4] == '\0')
    {
        return false;
    }
    for (const char* c = name + 4; *c != '\0'; ++c)
    {
        if (*c < '0' || *c > '9')
        {
            return false;
        }
    }
    return true;
}

static bool ReadSysfsHexId(const char* card, const char* file, uint32_t* value)
{
    char path[256];
    char buffer[32];
    snprintf(path, sizeof(path), "/sys/class/drm/%s/device/%s", card, file);
    if (!ReadFirstLine(path, buffer, sizeof(buffer)))
    {
        return false;
    }
    *value = (uint32_t)strtoul(buffer, 0, 16);
    return true;
}

static bool ReadDrmCardDriver(const char* card, char* buffer, size_t buffer_size)
{
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/drm/%s/device/uevent", card);
    FILE* file = fopen(path, "r");
    if (!file)
    {
        return false;
    }

    bool found = false;
    char line[256];
    while (fgets(line, sizeof(line), file) != 0)
    {
        if (strncmp(line, "DRIVER=", 7) == 0)
        {
            TrimRight(line);
            snprintf(buffer, buffer_size, "%s", line + 7);
            found = buffer[0] != '\0';
            break;
        }
    }

    fclose(file);
    return found;
}

static bool LookupPciIdsDeviceName(uint32_t vendor_id, uint32_t device_id, char* buffer, size_t buffer_size)
{
    static const char* paths[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids", 0 };

    for (int p = 0; paths[p] != 0; ++p)
    {
        FILE* file = fopen(paths[p], "r");
        if (!file)
        {
            continue;
        }

        bool found     = false;
        bool in_vendor = false;
        char line[512];
        while (fgets(line, sizeof(line), file) != 0)
        {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            {
                continue;
            }

            char* end = 0;
            if (line[0] != '\t')
            {
                // Vendor line: "10de  NVIDIA Corporation". Any other top-level
                // line after our vendor ends its block.
                if (in_vendor)
                {
                    break;
                }
                unsigned long id = strtoul(line, &end, 16);
                in_vendor        = end == line + 4 && id == vendor_id;
                continue;
            }

            // Device line: "\t1401  GM206 [GeForce GTX 960]". Skip subsystem
            // lines, which start with two tabs.
            if (!in_vendor || line[1] == '\t')
            {
                continue;
            }

            unsigned long id = strtoul(line + 1, &end, 16);
            if (end != line + 5 || id != device_id)
            {
                continue;
            }

            char* name = TrimLeft(end);
            TrimRight(name);
            snprintf(buffer, buffer_size, "%s", name);
            found = buffer[0] != '\0';
            break;
        }

        fclose(file);
        if (found)
        {
            return true;
        }
    }

    return false;
}

// Fills fields the graphics API did not provide, from the DRM card that best
// matches the active adapter (matched IDs, then boot_vga, then lowest index).
static bool CollectLinuxDrmGpuInfo(lua_State* L, uint32_t want_vendor_id, uint32_t want_device_id)
{
    DIR* dir = opendir("/sys/class/drm");
    if (!dir)
    {
        return false;
    }

    char best_card[64]      = "";
    int best_score          = -1;
    long best_index         = 0;
    uint32_t best_vendor_id = 0;
    uint32_t best_device_id = 0;
    bool best_has_vendor    = false;
    bool best_has_device    = false;

    struct dirent* entry = 0;
    while ((entry = readdir(dir)) != 0)
    {
        if (!IsDrmCardDevice(entry->d_name))
        {
            continue;
        }

        uint32_t vendor_id = 0;
        uint32_t device_id = 0;
        bool has_vendor    = ReadSysfsHexId(entry->d_name, "vendor", &vendor_id);
        bool has_device    = ReadSysfsHexId(entry->d_name, "device", &device_id);
        if (!has_vendor && !has_device)
        {
            continue;
        }

        uint32_t boot_vga = 0;
        int score         = 0;
        if (want_device_id != 0 && has_device && device_id == want_device_id)
        {
            score += 8;
        }
        if (want_vendor_id != 0 && has_vendor && vendor_id == want_vendor_id)
        {
            score += 4;
        }
        if (ReadSysfsHexId(entry->d_name, "boot_vga", &boot_vga) && boot_vga == 1)
        {
            score += 2;
        }

        long index = strtol(entry->d_name + 4, 0, 10);
        if (score > best_score || (score == best_score && index < best_index))
        {
            snprintf(best_card, sizeof(best_card), "%s", entry->d_name);
            best_score      = score;
            best_index      = index;
            best_vendor_id  = vendor_id;
            best_device_id  = device_id;
            best_has_vendor = has_vendor;
            best_has_device = has_device;
        }
    }
    closedir(dir);

    if (best_score < 0)
    {
        return false;
    }

    char vendor_id_text[16] = "";
    char device_id_text[16] = "";
    if (best_has_vendor)
    {
        FormatPciId(best_vendor_id, vendor_id_text, sizeof(vendor_id_text));
    }
    if (best_has_device)
    {
        FormatPciId(best_device_id, device_id_text, sizeof(device_id_text));
    }

    PushStringFieldIfMissing(L, "vendor_id", vendor_id_text);
    PushStringFieldIfMissing(L, "device_id", device_id_text);
    PushStringFieldIfMissing(L, "id", device_id_text);

    const char* vendor_name = best_has_vendor ? VendorIdToName(best_vendor_id) : 0;
    PushStringFieldIfMissing(L, "vendor_name", vendor_name);

    char driver[64];
    if (ReadDrmCardDriver(best_card, driver, sizeof(driver)))
    {
        PushStringFieldIfMissing(L, "driver", driver);

        char path[256];
        char driver_version[64];
        snprintf(path, sizeof(path), "/sys/module/%s/version", driver);
        if (ReadFirstLine(path, driver_version, sizeof(driver_version)))
        {
            PushStringFieldIfMissing(L, "driver_version", driver_version);
        }
    }

    if (!HasField(L, "name"))
    {
        char device_name[256];
        char name[384];
        if (best_has_vendor && best_has_device && LookupPciIdsDeviceName(best_vendor_id, best_device_id, device_name, sizeof(device_name)))
        {
            if (vendor_name)
            {
                snprintf(name, sizeof(name), "%s %s", vendor_name, device_name);
            }
            else
            {
                snprintf(name, sizeof(name), "%s", device_name);
            }
        }
        else
        {
            snprintf(name, sizeof(name), "%s %s", vendor_name ? vendor_name : (vendor_id_text[0] ? vendor_id_text : "GPU"), device_id_text);
            TrimRight(name);
        }
        PushStringField(L, "name", name);
    }

    return true;
}
#endif // DM_PLATFORM_LINUX

// ---------------------------------------------------------------------------
// HTML5
// ---------------------------------------------------------------------------

#if defined(DM_PLATFORM_HTML5)
static char* NextLine(char** cursor)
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

static bool CollectWebGpuInfo(lua_State* L)
{
    // "vendor\nrenderer\nversion\nshading language version", from a WebGL
    // context (unmasked renderer where the browser allows it).
    char buffer[1024];
    buffer[0] = '\0';
    if (!SentinelWebGetGpuInfo(buffer, (int)sizeof(buffer)))
    {
        return false;
    }

    char* cursor          = buffer;
    const char* vendor    = NextLine(&cursor);
    const char* renderer  = NextLine(&cursor);
    const char* version   = NextLine(&cursor);
    const char* glsl      = NextLine(&cursor);
    uint32_t vendor_id    = 0;
    bool has_values       = PushGLStrings(L, vendor, renderer, version, glsl, &vendor_id);

    // Browsers report themselves as the GL vendor ("Mozilla", "WebKit",
    // "Google Inc. (NVIDIA)"), so prefer the vendor named in the renderer.
    PushStringField(L, "vendor_name", VendorIdToName(vendor_id));
    return has_values;
}

static bool CollectWebDeviceInfo(lua_State* L)
{
    PushStringField(L, "arch", "wasm");

    int processor_count = SentinelWebGetProcessorCount();
    PushIntegerField(L, "processor_count", processor_count);

    // navigator.deviceMemory: Chromium only, in GiB, rounded and capped.
    double memory_gb = SentinelWebGetDeviceMemoryGB();
    PushNumberField(L, "memory_size", memory_gb * 1024.0 * 1024.0 * 1024.0);
    return true;
}
#endif // DM_PLATFORM_HTML5

// ---------------------------------------------------------------------------
// Collectors
// ---------------------------------------------------------------------------

// Pushes a table of GPU info, or nil.
static void CollectGpuInfo(lua_State* L)
{
    lua_newtable(L);

    dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
    bool has_values                  = false;
    uint32_t api_vendor_id           = 0;
    uint32_t api_device_id           = 0;
    (void)api_vendor_id;
    (void)api_device_id;

    const char* api_type = AdapterFamilyToApiType(family);
    if (api_type)
    {
        PushStringField(L, "api_type", api_type);
        has_values = true;
    }

    // 1. The active graphics API.
#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
    if (IsGLFamily(family))
    {
        has_values = CollectLinkedGLGpuInfo(L, &api_vendor_id) || has_values;
    }
#elif defined(SENTINEL_HAS_DLSYM_GL)
    if (IsGLFamily(family))
    {
        has_values = CollectDlsymGLGpuInfo(L, &api_vendor_id) || has_values;
    }
#endif

#if defined(SENTINEL_HAS_VULKAN_QUERY)
    if (family == dmGraphics::ADAPTER_FAMILY_VULKAN)
    {
        has_values = CollectVulkanGpuInfo(L, &api_vendor_id, &api_device_id) || has_values;
    }
#endif

#if defined(SENTINEL_HAS_APPLE)
    // Metal backend, or Vulkan through MoltenVK (which runs on Metal).
    if (family == dmGraphics::ADAPTER_FAMILY_METAL || family == dmGraphics::ADAPTER_FAMILY_VULKAN)
    {
        has_values = SentinelPushMetalGpuInfo(L, family == dmGraphics::ADAPTER_FAMILY_METAL) || has_values;
    }
#endif

#if defined(DM_PLATFORM_HTML5)
    // WebGL or WebGPU: both report the adapter through a WebGL context.
    has_values = CollectWebGpuInfo(L) || has_values;
#endif

    // 2. Fill whatever the API did not provide from the OS.
#if defined(DM_PLATFORM_WINDOWS)
    has_values = CollectWindowsDxgiGpuInfo(L, api_vendor_id, api_device_id, family == dmGraphics::ADAPTER_FAMILY_DIRECTX) || has_values;
#elif defined(DM_PLATFORM_LINUX)
    has_values = CollectLinuxDrmGpuInfo(L, api_vendor_id, api_device_id) || has_values;
#endif

    if (!has_values)
    {
        lua_pop(L, 1);
        lua_pushnil(L);
        return;
    }

    // Sentry requires contexts.gpu.name, and callers concatenate it.
    PushStringFieldIfMissing(L, "name", "Unknown");

    char name[512] = "";
    lua_getfield(L, -1, "name");
    const char* value = lua_tostring(L, -1);
    snprintf(name, sizeof(name), "%s", value ? value : "");
    lua_pop(L, 1);
    PushStringFieldIfMissing(L, "renderer", name);
}

// Pushes a table of the device fields that do not change at runtime, or nil.
static void CollectStaticDeviceInfo(lua_State* L)
{
    lua_newtable(L);

    bool has_values = false;

#if defined(SENTINEL_HAS_APPLE)
    has_values = CollectAppleDeviceInfo(L) || has_values;
#elif defined(DM_PLATFORM_WINDOWS)
    has_values = CollectWindowsDeviceInfo(L) || has_values;
#elif defined(SENTINEL_HAS_PROCFS)
    has_values = CollectProcDeviceInfo(L) || has_values;
#elif defined(DM_PLATFORM_HTML5)
    has_values = CollectWebDeviceInfo(L) || has_values;
#endif

    if (!has_values)
    {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
}

static uint64_t GetFreeMemoryBytes()
{
#if defined(SENTINEL_HAS_APPLE)
    return GetMachFreeMemoryBytes();
#elif defined(DM_PLATFORM_WINDOWS)
    return GetWindowsFreeMemoryBytes();
#elif defined(SENTINEL_HAS_PROCFS)
    return GetProcFreeMemoryBytes();
#else
    return 0;
#endif
}

// ---------------------------------------------------------------------------
// Cache + Lua API
//
// GPU info and static device info are collected once and cached in the Lua
// registry. Collection is expensive (the Vulkan path creates a VkInstance,
// the Linux fallback scans pci.ids, /proc/cpuinfo is parsed), and callers
// such as debug overlays may call these every frame.
// ---------------------------------------------------------------------------

static int g_GpuInfoRef    = LUA_NOREF;
static int g_DeviceInfoRef = LUA_NOREF;

// Pushes a shallow copy of the table at `index`, so callers cannot modify the cache.
static void PushShallowCopy(lua_State* L, int index)
{
    if (index < 0)
    {
        index = lua_gettop(L) + index + 1;
    }

    lua_newtable(L);
    lua_pushnil(L);
    while (lua_next(L, index) != 0)
    {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_settable(L, -4);
    }
}

// Pushes a copy of the cached value for `ref`, collecting it first if needed.
// Returns false (and pushes nil) when the collector produced nil.
static bool PushCachedTable(lua_State* L, int* ref, void (*collect)(lua_State*))
{
    if (*ref == LUA_NOREF)
    {
        collect(L);
        *ref = luaL_ref(L, LUA_REGISTRYINDEX); // nil yields LUA_REFNIL
    }

    if (*ref == LUA_REFNIL)
    {
        lua_pushnil(L);
        return false;
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, *ref);
    PushShallowCopy(L, -1);
    lua_remove(L, -2);
    return true;
}

static void ReleaseCachedTable(lua_State* L, int* ref)
{
    if (*ref != LUA_NOREF && *ref != LUA_REFNIL)
    {
        luaL_unref(L, LUA_REGISTRYINDEX, *ref);
    }
    *ref = LUA_NOREF;
}

static int GetGpuInfo(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    PushCachedTable(L, &g_GpuInfoRef, CollectGpuInfo);
    return 1;
}

static int GetDeviceInfo(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    if (PushCachedTable(L, &g_DeviceInfoRef, CollectStaticDeviceInfo))
    {
        // free_memory changes at runtime: always read it fresh.
        PushNumberField(L, "free_memory", (double)GetFreeMemoryBytes());
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Engine log breadcrumbs
//
// A dmLog listener keeps the last warnings and errors in a fixed ring buffer.
// Lua reads the buffer only when an event is captured. The listener runs on
// the log thread (desktop, mobile) or synchronously (HTML5), so it never
// touches Lua and only copies into the buffer under a mutex.
//
// A registered listener makes the engine format every line that passes the
// global log level, even in release. Release builds therefore raise the level
// to warnings, so print() and info lines still stop at one comparison.
// ---------------------------------------------------------------------------

static const uint32_t LOG_CAPACITY     = 64;
static const uint32_t LOG_DOMAIN_SIZE  = 16;
static const uint32_t LOG_MESSAGE_SIZE = 256;

struct LogEntry
{
    double   m_Timestamp;
    uint32_t m_Severity;
    char     m_Domain[LOG_DOMAIN_SIZE];
    char     m_Message[LOG_MESSAGE_SIZE];
};

struct LogCapture
{
    LogEntry        m_Entries[LOG_CAPACITY];
    dmMutex::HMutex m_Mutex;
    uint32_t        m_Next;
    uint32_t        m_Count;
    LogSeverity     m_SavedLevel;
    bool            m_Registered;
    bool            m_LevelRaised;
};

static LogCapture g_LogCapture;

static void CopyTruncated(char* dst, uint32_t dst_size, const char* src, uint32_t src_len)
{
    uint32_t n = src_len < dst_size - 1 ? src_len : dst_size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

// Skips the "SEVERITY:DOMAIN: " prefix the engine adds to every line.
static const char* SkipLogPrefix(const char* text, const char* domain)
{
    const char* colon = strchr(text, ':');
    if (!colon)
    {
        return text;
    }
    size_t domain_len = strlen(domain);
    const char* after = colon + 1;
    if (strncmp(after, domain, domain_len) == 0 && after[domain_len] == ':' && after[domain_len + 1] == ' ')
    {
        return after + domain_len + 2;
    }
    return text;
}

static void OnLogLine(LogSeverity severity, const char* domain, const char* formatted_string)
{
    if (severity < LOG_SEVERITY_WARNING || !formatted_string)
    {
        return;
    }
    if (!domain)
    {
        domain = "";
    }

    const char* message = SkipLogPrefix(formatted_string, domain);
    uint32_t message_len = (uint32_t)strlen(message);
    while (message_len > 0 && (message[message_len - 1] == '\n' || message[message_len - 1] == '\r'))
    {
        --message_len;
    }
    double timestamp = (double)dmTime::GetTime() / 1000000.0;

    dmMutex::Lock(g_LogCapture.m_Mutex);
    LogEntry* entry = &g_LogCapture.m_Entries[g_LogCapture.m_Next];
    entry->m_Timestamp = timestamp;
    entry->m_Severity  = (uint32_t)severity;
    CopyTruncated(entry->m_Domain, LOG_DOMAIN_SIZE, domain, (uint32_t)strlen(domain));
    CopyTruncated(entry->m_Message, LOG_MESSAGE_SIZE, message, message_len);
    g_LogCapture.m_Next = (g_LogCapture.m_Next + 1) % LOG_CAPACITY;
    if (g_LogCapture.m_Count < LOG_CAPACITY)
    {
        ++g_LogCapture.m_Count;
    }
    dmMutex::Unlock(g_LogCapture.m_Mutex);
}

static void StopLogCaptureInternal()
{
    if (g_LogCapture.m_Registered)
    {
        dmLogUnregisterListener(OnLogLine);
        g_LogCapture.m_Registered = false;
    }
    if (g_LogCapture.m_LevelRaised)
    {
        dmLogSetLevel(g_LogCapture.m_SavedLevel);
        g_LogCapture.m_LevelRaised = false;
    }
}

// start_log_capture(raise_level): registers the listener once and clears the buffer.
// raise_level (release builds) lifts the global log level to warnings.
static int StartLogCapture(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    bool raise_level = lua_toboolean(L, 1) != 0;

    if (!g_LogCapture.m_Mutex)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    dmMutex::Lock(g_LogCapture.m_Mutex);
    g_LogCapture.m_Next  = 0;
    g_LogCapture.m_Count = 0;
    dmMutex::Unlock(g_LogCapture.m_Mutex);

    if (raise_level && !g_LogCapture.m_LevelRaised)
    {
        LogSeverity level = dmLogGetLevel();
        if (level < LOG_SEVERITY_WARNING)
        {
            g_LogCapture.m_SavedLevel  = level;
            g_LogCapture.m_LevelRaised = true;
            dmLogSetLevel(LOG_SEVERITY_WARNING);
        }
    }

    if (!g_LogCapture.m_Registered)
    {
        dmLogRegisterListener(OnLogLine);
        g_LogCapture.m_Registered = true;
    }

    lua_pushboolean(L, 1);
    return 1;
}

static int StopLogCapture(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);
    StopLogCaptureInternal();
    return 0;
}

static const char* LogSeverityName(uint32_t severity)
{
    switch (severity)
    {
        case LOG_SEVERITY_WARNING: return "warning";
        case LOG_SEVERITY_ERROR:   return "error";
        case LOG_SEVERITY_FATAL:   return "fatal";
        default:                   return "info";
    }
}

// get_log_breadcrumbs(): the captured lines as Sentry breadcrumbs, oldest first.
static int GetLogBreadcrumbs(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    lua_newtable(L);
    if (!g_LogCapture.m_Mutex)
    {
        return 1;
    }

    char category[sizeof("defold.") + LOG_DOMAIN_SIZE];
    dmMutex::Lock(g_LogCapture.m_Mutex);
    uint32_t count = g_LogCapture.m_Count;
    uint32_t first = (g_LogCapture.m_Next + LOG_CAPACITY - count) % LOG_CAPACITY;
    for (uint32_t i = 0; i < count; ++i)
    {
        const LogEntry* entry = &g_LogCapture.m_Entries[(first + i) % LOG_CAPACITY];

        memcpy(category, "defold.", 7);
        uint32_t n = 7;
        for (const char* c = entry->m_Domain; *c != '\0'; ++c)
        {
            category[n++] = (char)tolower((unsigned char)*c);
        }
        category[n] = '\0';

        lua_newtable(L);
        lua_pushnumber(L, entry->m_Timestamp);
        lua_setfield(L, -2, "timestamp");
        lua_pushstring(L, LogSeverityName(entry->m_Severity));
        lua_setfield(L, -2, "level");
        lua_pushstring(L, category);
        lua_setfield(L, -2, "category");
        lua_pushstring(L, entry->m_Message);
        lua_setfield(L, -2, "message");
        lua_rawseti(L, -2, (int)(i + 1));
    }
    dmMutex::Unlock(g_LogCapture.m_Mutex);
    return 1;
}

static const luaL_reg SentinelNative_methods[] = {
    { "get_gpu_info", GetGpuInfo },
    { "get_device_info", GetDeviceInfo },
    { "start_log_capture", StartLogCapture },
    { "stop_log_capture", StopLogCapture },
    { "get_log_breadcrumbs", GetLogBreadcrumbs },
    { 0, 0 }
};

static void LuaInit(lua_State* L)
{
    int top = lua_gettop(L);
    luaL_register(L, MODULE_NAME, SentinelNative_methods);
    lua_pop(L, 1);
    assert(top == lua_gettop(L));
}

static ExtensionResult AppInitializeSentinel(ExtensionAppParams* params)
{
    memset(&g_LogCapture, 0, sizeof(g_LogCapture));
    g_LogCapture.m_Mutex = dmMutex::New();
    return EXTENSION_RESULT_OK;
}

static ExtensionResult InitializeSentinel(ExtensionParams* params)
{
    LuaInit(params->m_L);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult AppFinalizeSentinel(ExtensionAppParams* params)
{
    // Unregistering waits for a listener call in progress, so the mutex can go after it.
    StopLogCaptureInternal();
    if (g_LogCapture.m_Mutex)
    {
        dmMutex::Delete(g_LogCapture.m_Mutex);
        g_LogCapture.m_Mutex = 0;
    }
    return EXTENSION_RESULT_OK;
}

static ExtensionResult FinalizeSentinel(ExtensionParams* params)
{
    // Registry refs belong to this Lua state; a reboot creates a new one.
    ReleaseCachedTable(params->m_L, &g_GpuInfoRef);
    ReleaseCachedTable(params->m_L, &g_DeviceInfoRef);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult RegisterSentinel(HExtension extension)
{
    ExtensionSetAppInitializeFn(extension, AppInitializeSentinel);
    ExtensionSetAppFinalizeFn(extension, AppFinalizeSentinel);
    ExtensionSetInitializeFn(extension, InitializeSentinel);
    ExtensionSetFinalizeFn(extension, FinalizeSentinel);
    return EXTENSION_RESULT_OK;
}

// The symbol name, "Sentinel", is also the extension name.
DM_DECLARE_EXTENSION(Sentinel, RegisterSentinel, 0)
