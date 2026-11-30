#if defined(DM_PLATFORM_WINDOWS) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif

#define LIB_NAME "Sentinel"
#define MODULE_NAME "sentinel_native"

#include <dmsdk/sdk.h>
#include <dmsdk/graphics/graphics.h>

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#if defined(DM_PLATFORM_WINDOWS)
#include <windows.h>
#include <GL/gl.h>
#include <dxgi.h>
#elif defined(DM_PLATFORM_LINUX)
#include <dirent.h>
#include <dlfcn.h>
#include <strings.h>
#include <stdio.h>
#include <sys/utsname.h>
#include <unistd.h>
#elif defined(DM_PLATFORM_OSX)
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <OpenGL/gl3.h>
#include <sys/sysctl.h>
#endif

#if defined(DM_PLATFORM_OSX)
extern "C" bool SentinelPushMacOSMetalGpuInfo(lua_State* L, bool push_api_fields);
#endif

#if defined(DM_PLATFORM_WINDOWS)
// The system <GL/gl.h> on Windows only declares OpenGL 1.1, so this GL 2.0
// token (used by glGetString below) isn't defined without pulling in glext.h.
#ifndef GL_SHADING_LANGUAGE_VERSION
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#endif
#endif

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

#if defined(DM_PLATFORM_WINDOWS)
static void PushHexField(lua_State* L, const char* key, uint32_t value, uint32_t width)
{
    if (value == 0)
    {
        return;
    }

    char buffer[32];
    snprintf(buffer, sizeof(buffer), "0x%0*x", width, value);
    PushStringField(L, key, buffer);
}
#endif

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

static const char* AdapterFamilyToApiType(dmGraphics::AdapterFamily family)
{
    switch (family)
    {
        case dmGraphics::ADAPTER_FAMILY_OPENGL:
            return "OpenGL";
        case dmGraphics::ADAPTER_FAMILY_OPENGLES:
            return "OpenGL ES";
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

#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
static bool CollectOpenGLGpuInfo(lua_State* L, dmGraphics::AdapterFamily family)
{
    const char* api_type = AdapterFamilyToApiType(family);
    if (api_type)
    {
        PushStringField(L, "api_type", api_type);
    }

    const char* renderer                 = (const char*)glGetString(GL_RENDERER);
    const char* version                  = (const char*)glGetString(GL_VERSION);
    const char* vendor                   = (const char*)glGetString(GL_VENDOR);
    const char* shading_language_version = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);

    PushStringField(L, "name", renderer);
    PushStringField(L, "renderer", renderer);
    PushStringField(L, "version", version);
    PushStringField(L, "vendor_name", vendor);
    PushStringField(L, "graphics_shader_level", shading_language_version);

    return renderer || version || vendor || shading_language_version;
}
#endif

#if defined(DM_PLATFORM_OSX)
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

static uint64_t GetMacOSFreeMemoryBytes()
{
    mach_port_t host = mach_host_self();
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

static bool CollectMacOSDeviceInfo(lua_State* L)
{
    bool has_values = false;

    char arch[128];
    if (ReadSysctlString("hw.machine", arch, sizeof(arch)))
    {
        PushStringField(L, "arch", arch);
        has_values = true;
    }

    char cpu_description[256];
    if (ReadSysctlString("machdep.cpu.brand_string", cpu_description, sizeof(cpu_description)) ||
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

    uint64_t free_memory = GetMacOSFreeMemoryBytes();
    if (free_memory > 0)
    {
        PushNumberField(L, "free_memory", (double)free_memory);
        has_values = true;
    }

    return has_values;
}
#endif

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

static bool CollectWindowsDxgiGpuInfo(lua_State* L, bool set_api_type)
{
    IDXGIFactory1* factory = 0;
    HRESULT hr             = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if (FAILED(hr) || !factory)
    {
        return false;
    }

    bool has_values = false;
    for (UINT i = 0;; ++i)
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
        hr = adapter->GetDesc1(&desc);
        if (SUCCEEDED(hr) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
        {
            char name[256];
            if (WideToUtf8(desc.Description, name, sizeof(name)))
            {
                PushStringField(L, "name", name);
                PushStringField(L, "renderer", name);
            }
            if (set_api_type)
            {
                PushStringField(L, "api_type", "DirectX 12");
            }
            const char* vendor_name = VendorIdToName(desc.VendorId);
            PushStringField(L, "vendor_name", vendor_name ? vendor_name : "Unknown");
            PushHexField(L, "vendor_id", desc.VendorId, 4);
            PushHexField(L, "device_id", desc.DeviceId, 4);
            PushHexField(L, "id", desc.DeviceId, 4);
            PushIntegerField(L, "memory_size", (lua_Integer)(desc.DedicatedVideoMemory / (1024ULL * 1024ULL)));
            has_values = true;
            adapter->Release();
            break;
        }

        adapter->Release();
    }

    factory->Release();
    return has_values;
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
    DWORD type = 0;
    DWORD size = buffer_size;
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

static bool CollectWindowsDeviceInfo(lua_State* L)
{
    bool has_values = false;

    MEMORYSTATUSEX memory_status;
    memset(&memory_status, 0, sizeof(memory_status));
    memory_status.dwLength = sizeof(memory_status);
    if (GlobalMemoryStatusEx(&memory_status))
    {
        PushNumberField(L, "memory_size", (double)memory_status.ullTotalPhys);
        PushNumberField(L, "free_memory", (double)memory_status.ullAvailPhys);
        has_values = true;
    }

    SYSTEM_INFO system_info;
    memset(&system_info, 0, sizeof(system_info));
    GetNativeSystemInfo(&system_info);
    PushStringField(L, "arch", WindowsProcessorArchitectureToString(system_info.wProcessorArchitecture));
    PushIntegerField(L, "processor_count", (lua_Integer)system_info.dwNumberOfProcessors);
    has_values = has_values || system_info.dwNumberOfProcessors > 0 || WindowsProcessorArchitectureToString(system_info.wProcessorArchitecture) != 0;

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
#endif

#if defined(DM_PLATFORM_LINUX)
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

static bool ContainsNoCase(const char* haystack, const char* needle)
{
    if (!haystack || !needle || needle[0] == '\0')
    {
        return false;
    }

    size_t needle_length = strlen(needle);
    for (const char* h = haystack; *h != '\0'; ++h)
    {
        if (strncasecmp(h, needle, needle_length) == 0)
        {
            return true;
        }
    }
    return false;
}

// Best-effort PCI vendor ID from a GL vendor/renderer string, used to pick the
// matching DRM card on multi-GPU systems.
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
    return 0;
}

static void FormatPciId(uint32_t value, char* buffer, size_t buffer_size)
{
    snprintf(buffer, buffer_size, "0x%04x", value);
}

// --- OpenGL -----------------------------------------------------------------
// glGetString is resolved at runtime from the already-loaded libGL so the
// extension does not need to link against it.

#define SENTINEL_GL_VENDOR                   0x1F00
#define SENTINEL_GL_RENDERER                 0x1F01
#define SENTINEL_GL_VERSION                  0x1F02
#define SENTINEL_GL_SHADING_LANGUAGE_VERSION 0x8B8C

typedef const unsigned char* (*SentinelGlGetStringFn)(unsigned int name);

static bool CollectLinuxOpenGLGpuInfo(lua_State* L, uint32_t* out_vendor_id)
{
    SentinelGlGetStringFn gl_get_string = (SentinelGlGetStringFn)dlsym(RTLD_DEFAULT, "glGetString");
    if (!gl_get_string)
    {
        return false;
    }

    const char* renderer                 = (const char*)gl_get_string(SENTINEL_GL_RENDERER);
    const char* version                  = (const char*)gl_get_string(SENTINEL_GL_VERSION);
    const char* vendor                   = (const char*)gl_get_string(SENTINEL_GL_VENDOR);
    const char* shading_language_version = (const char*)gl_get_string(SENTINEL_GL_SHADING_LANGUAGE_VERSION);

    PushStringField(L, "name", renderer);
    PushStringField(L, "renderer", renderer);
    PushStringField(L, "version", version);
    PushStringField(L, "vendor_name", vendor);
    PushStringField(L, "graphics_shader_level", shading_language_version);

    if (out_vendor_id)
    {
        *out_vendor_id = InferVendorIdFromString(renderer);
        if (*out_vendor_id == 0)
        {
            *out_vendor_id = InferVendorIdFromString(vendor);
        }
    }

    return renderer || version || vendor || shading_language_version;
}

// --- Vulkan -----------------------------------------------------------------
// Minimal local declarations so no Vulkan headers or link dependency are
// needed. The loader is only used if the engine already has it loaded.

typedef struct SentinelVkInstance_T*       SentinelVkInstance;
typedef struct SentinelVkPhysicalDevice_T* SentinelVkPhysicalDevice;
typedef void (*SentinelVkVoidFunction)(void);
typedef SentinelVkVoidFunction (*SentinelVkGetInstanceProcAddrFn)(SentinelVkInstance instance, const char* name);
typedef int32_t (*SentinelVkCreateInstanceFn)(const void* create_info, const void* allocator, SentinelVkInstance* instance);
typedef void (*SentinelVkDestroyInstanceFn)(SentinelVkInstance instance, const void* allocator);
typedef int32_t (*SentinelVkEnumeratePhysicalDevicesFn)(SentinelVkInstance instance, uint32_t* count, SentinelVkPhysicalDevice* devices);
typedef void (*SentinelVkGetPhysicalDevicePropertiesFn)(SentinelVkPhysicalDevice device, void* properties);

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

static void FormatVulkanDriverVersion(uint32_t vendor_id, uint32_t version, char* buffer, size_t buffer_size)
{
    if (vendor_id == 0x10DE)
    {
        // NVIDIA packs the driver version as 10.8.8.6 bits.
        snprintf(buffer, buffer_size, "%u.%u.%02u", (version >> 22) & 0x3FF, (version >> 14) & 0xFF, (version >> 6) & 0xFF);
        return;
    }

    snprintf(buffer, buffer_size, "%u.%u.%u", (version >> 22) & 0x7F, (version >> 12) & 0x3FF, version & 0xFFF);
}

static bool CollectLinuxVulkanGpuInfo(lua_State* L, uint32_t* out_vendor_id, uint32_t* out_device_id)
{
    void* library = 0;
    SentinelVkGetInstanceProcAddrFn get_instance_proc_addr = (SentinelVkGetInstanceProcAddrFn)dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr");
    if (!get_instance_proc_addr)
    {
        // RTLD_NOLOAD: only succeeds if the engine already loaded the loader.
        library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_NOLOAD);
        if (library)
        {
            get_instance_proc_addr = (SentinelVkGetInstanceProcAddrFn)dlsym(library, "vkGetInstanceProcAddr");
        }
    }

    bool has_values = false;
    SentinelVkCreateInstanceFn create_instance = get_instance_proc_addr ? (SentinelVkCreateInstanceFn)get_instance_proc_addr(0, "vkCreateInstance") : 0;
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
            SentinelVkDestroyInstanceFn destroy_instance               = (SentinelVkDestroyInstanceFn)get_instance_proc_addr(instance, "vkDestroyInstance");
            SentinelVkEnumeratePhysicalDevicesFn enumerate_devices     = (SentinelVkEnumeratePhysicalDevicesFn)get_instance_proc_addr(instance, "vkEnumeratePhysicalDevices");
            SentinelVkGetPhysicalDevicePropertiesFn get_device_properties = (SentinelVkGetPhysicalDevicePropertiesFn)get_instance_proc_addr(instance, "vkGetPhysicalDeviceProperties");

            SentinelVkPhysicalDevice devices[SENTINEL_VK_MAX_PHYSICAL_DEVICES];
            uint32_t device_count = SENTINEL_VK_MAX_PHYSICAL_DEVICES;
            int32_t result = enumerate_devices ? enumerate_devices(instance, &device_count, devices) : -1;
            if (get_device_properties && (result == SENTINEL_VK_SUCCESS || result == SENTINEL_VK_INCOMPLETE) && device_count > 0)
            {
                // Defold uses the first suitable device in enumeration order, so
                // take the first non-CPU device (skips llvmpipe/lavapipe).
                SentinelVkPhysicalDeviceProperties properties;
                SentinelVkPhysicalDeviceProperties selected;
                memset(&selected, 0, sizeof(selected));
                bool has_selected = false;
                for (uint32_t i = 0; i < device_count; ++i)
                {
                    memset(&properties, 0, sizeof(properties));
                    get_device_properties(devices[i], &properties);
                    if (!has_selected || properties.deviceType != SENTINEL_VK_PHYSICAL_DEVICE_TYPE_CPU)
                    {
                        selected     = properties;
                        has_selected = true;
                    }
                    if (properties.deviceType != SENTINEL_VK_PHYSICAL_DEVICE_TYPE_CPU)
                    {
                        break;
                    }
                }

                selected.deviceName[sizeof(selected.deviceName) - 1] = '\0';

                char buffer[64];
                PushStringField(L, "name", selected.deviceName);
                PushStringField(L, "renderer", selected.deviceName);
                PushStringField(L, "vendor_name", VendorIdToName(selected.vendorID));

                FormatPciId(selected.vendorID, buffer, sizeof(buffer));
                PushStringField(L, "vendor_id", buffer);
                FormatPciId(selected.deviceID, buffer, sizeof(buffer));
                PushStringField(L, "device_id", buffer);
                PushStringField(L, "id", buffer);

                snprintf(buffer, sizeof(buffer), "%u.%u.%u", (selected.apiVersion >> 22) & 0x7F, (selected.apiVersion >> 12) & 0x3FF, selected.apiVersion & 0xFFF);
                PushStringField(L, "version", buffer);

                FormatVulkanDriverVersion(selected.vendorID, selected.driverVersion, buffer, sizeof(buffer));
                PushStringField(L, "driver_version", buffer);

                if (out_vendor_id)
                {
                    *out_vendor_id = selected.vendorID;
                }
                if (out_device_id)
                {
                    *out_device_id = selected.deviceID;
                }
                has_values = true;
            }

            if (destroy_instance)
            {
                destroy_instance(instance, 0);
            }
        }
    }

    if (library)
    {
        dlclose(library);
    }
    return has_values;
}

// --- DRM sysfs / pci.ids ----------------------------------------------------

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
                // Vendor line: "10de  NVIDIA Corporation". The file is sorted,
                // so any other top-level line after our vendor ends the block.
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

    char best_card[64] = "";
    int best_score     = -1;
    long best_index    = 0;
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
            snprintf(name, sizeof(name), "%s %s", vendor_name ? vendor_name : (vendor_id_text[0] ? vendor_id_text : "GPU"), device_id_text[0] ? device_id_text : "");
            TrimRight(name);
        }
        PushStringField(L, "name", name);
    }

    return true;
}

static bool ParseProcCpuInfo(lua_State* L)
{
    FILE* file = fopen("/proc/cpuinfo", "r");
    if (!file)
    {
        return false;
    }

    bool has_values = false;
    bool has_description = false;
    bool has_frequency = false;
    char line[512];
    while (fgets(line, sizeof(line), file) != 0)
    {
        char* separator = strchr(line, ':');
        if (!separator)
        {
            continue;
        }

        *separator = '\0';
        char* key = TrimLeft(line);
        TrimRight(key);
        char* value = TrimLeft(separator + 1);
        TrimRight(value);

        if (!has_description && (strcmp(key, "model name") == 0 || strcmp(key, "Hardware") == 0))
        {
            PushStringField(L, "cpu_description", value);
            has_description = value && value[0] != '\0';
            has_values = has_values || has_description;
        }
        else if (!has_frequency && strcmp(key, "cpu MHz") == 0)
        {
            double frequency = strtod(value, 0);
            PushNumberField(L, "processor_frequency", frequency);
            has_frequency = frequency > 0;
            has_values = has_values || has_frequency;
        }

        if (has_description && has_frequency)
        {
            break;
        }
    }

    fclose(file);
    return has_values;
}

static bool CollectLinuxDeviceInfo(lua_State* L)
{
    bool has_values = false;

    struct utsname uts;
    if (uname(&uts) == 0)
    {
        PushStringField(L, "arch", uts.machine);
        has_values = true;
    }

    long page_size = sysconf(_SC_PAGESIZE);
    long physical_pages = sysconf(_SC_PHYS_PAGES);
    long available_pages = sysconf(_SC_AVPHYS_PAGES);
    if (page_size > 0 && physical_pages > 0)
    {
        PushNumberField(L, "memory_size", (double)((uint64_t)page_size * (uint64_t)physical_pages));
        has_values = true;
    }
    if (page_size > 0 && available_pages > 0)
    {
        PushNumberField(L, "free_memory", (double)((uint64_t)page_size * (uint64_t)available_pages));
        has_values = true;
    }

    long processor_count = sysconf(_SC_NPROCESSORS_ONLN);
    if (processor_count > 0)
    {
        PushIntegerField(L, "processor_count", (lua_Integer)processor_count);
        has_values = true;
    }

    has_values = ParseProcCpuInfo(L) || has_values;
    return has_values;
}
#endif

static int GetGpuInfo(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    lua_newtable(L);

    bool has_values                  = false;
    bool has_backend_values          = false;
    dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
    const char* api_type             = AdapterFamilyToApiType(family);
    if (api_type)
    {
        PushStringField(L, "api_type", api_type);
        has_values = true;
    }

#if defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_OSX)
    if (family == dmGraphics::ADAPTER_FAMILY_OPENGL || family == dmGraphics::ADAPTER_FAMILY_OPENGLES)
    {
        has_backend_values = CollectOpenGLGpuInfo(L, family) || has_backend_values;
        has_values         = has_backend_values || has_values;
    }
#endif

#if defined(DM_PLATFORM_WINDOWS)
    if (family == dmGraphics::ADAPTER_FAMILY_DIRECTX || !has_backend_values)
    {
        has_backend_values = CollectWindowsDxgiGpuInfo(L, family == dmGraphics::ADAPTER_FAMILY_DIRECTX) || has_backend_values;
        has_values         = has_backend_values || has_values;
    }
#endif

#if defined(DM_PLATFORM_LINUX)
    {
        uint32_t api_vendor_id = 0;
        uint32_t api_device_id = 0;
        if (family == dmGraphics::ADAPTER_FAMILY_OPENGL || family == dmGraphics::ADAPTER_FAMILY_OPENGLES)
        {
            has_backend_values = CollectLinuxOpenGLGpuInfo(L, &api_vendor_id) || has_backend_values;
        }
        else if (family == dmGraphics::ADAPTER_FAMILY_VULKAN)
        {
            has_backend_values = CollectLinuxVulkanGpuInfo(L, &api_vendor_id, &api_device_id) || has_backend_values;
        }

        // Always runs: fills only the fields the graphics API did not provide.
        has_backend_values = CollectLinuxDrmGpuInfo(L, api_vendor_id, api_device_id) || has_backend_values;
        has_values         = has_backend_values || has_values;
    }
#endif

#if defined(DM_PLATFORM_OSX)
    if (family == dmGraphics::ADAPTER_FAMILY_METAL)
    {
        has_backend_values = SentinelPushMacOSMetalGpuInfo(L, true) || has_backend_values;
        has_values         = has_backend_values || has_values;
    }
    else if (family == dmGraphics::ADAPTER_FAMILY_VULKAN && !has_backend_values)
    {
        has_backend_values = SentinelPushMacOSMetalGpuInfo(L, false) || has_backend_values;
        has_values         = has_backend_values || has_values;
    }
#endif

    if (!has_values)
    {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
    else
    {
        // Sentry requires contexts.gpu.name, and callers concatenate it.
        PushStringFieldIfMissing(L, "name", "Unknown");
    }

    return 1;
}

static int GetDeviceInfo(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    lua_newtable(L);

    bool has_values = false;

#if defined(DM_PLATFORM_OSX)
    has_values = CollectMacOSDeviceInfo(L) || has_values;
#elif defined(DM_PLATFORM_WINDOWS)
    has_values = CollectWindowsDeviceInfo(L) || has_values;
#elif defined(DM_PLATFORM_LINUX)
    has_values = CollectLinuxDeviceInfo(L) || has_values;
#endif

    if (!has_values)
    {
        lua_pop(L, 1);
        lua_pushnil(L);
    }

    return 1;
}

static const luaL_reg SentinelNative_methods[] = {
    { "get_gpu_info", GetGpuInfo },
    { "get_device_info", GetDeviceInfo },
    { 0, 0 }
};

static void LuaInit(lua_State* L)
{
    int top = lua_gettop(L);
    luaL_register(L, MODULE_NAME, SentinelNative_methods);
    lua_pop(L, 1);
    assert(top == lua_gettop(L));
}

static dmExtension::Result AppInitializeSentinel(dmExtension::AppParams* params)
{
    return dmExtension::RESULT_OK;
}

static dmExtension::Result InitializeSentinel(dmExtension::Params* params)
{
    LuaInit(params->m_L);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeSentinel(dmExtension::AppParams* params)
{
    return dmExtension::RESULT_OK;
}

static dmExtension::Result FinalizeSentinel(dmExtension::Params* params)
{
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(Sentinel, LIB_NAME, AppInitializeSentinel, AppFinalizeSentinel, InitializeSentinel, NULL, NULL, FinalizeSentinel)
