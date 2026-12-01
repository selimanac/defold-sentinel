// Minimal local declarations, so no Vulkan headers or link dependency are
// needed. Only used when the engine runs the Vulkan backend, so the loader is
// already loaded by the engine.
#include "platform.h"
#include "gpu_vulkan.h"

#if defined(SENTINEL_HAS_VULKAN_QUERY)

#include <cstdio>
#include <cstring>

#if defined(DM_PLATFORM_WINDOWS)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "const.h"
#include "utils.h"
#include "vendor.h"

// Calling convention of the Vulkan entry points.
#if defined(DM_PLATFORM_WINDOWS)
#define SENTINEL_VKAPI __stdcall
#else
#define SENTINEL_VKAPI
#endif

namespace sentinel
{
    namespace gpu_vulkan
    {
        namespace
        {
            typedef struct VkInstance_T* VkInstanceHandle;
            typedef struct VkPhysicalDevice_T* VkPhysicalDeviceHandle;
            typedef void(SENTINEL_VKAPI* VkVoidFunctionFn)(void);
            typedef VkVoidFunctionFn(SENTINEL_VKAPI* VkGetInstanceProcAddrFn)(VkInstanceHandle instance, const char* name);
            typedef int32_t(SENTINEL_VKAPI* VkCreateInstanceFn)(const void* create_info, const void* allocator, VkInstanceHandle* instance);
            typedef void(SENTINEL_VKAPI* VkDestroyInstanceFn)(VkInstanceHandle instance, const void* allocator);
            typedef int32_t(SENTINEL_VKAPI* VkEnumeratePhysicalDevicesFn)(VkInstanceHandle instance, uint32_t* count, VkPhysicalDeviceHandle* devices);
            typedef void(SENTINEL_VKAPI* VkGetPhysicalDevicePropertiesFn)(VkPhysicalDeviceHandle device, void* properties);

            struct VkApplicationInfoData
            {
                int32_t sType;
                const void* pNext;
                const char* pApplicationName;
                uint32_t applicationVersion;
                const char* pEngineName;
                uint32_t engineVersion;
                uint32_t apiVersion;
            };

            struct VkInstanceCreateInfoData
            {
                int32_t sType;
                const void* pNext;
                uint32_t flags;
                const VkApplicationInfoData* pApplicationInfo;
                uint32_t enabledLayerCount;
                const char* const* ppEnabledLayerNames;
                uint32_t enabledExtensionCount;
                const char* const* ppEnabledExtensionNames;
            };

            // Leading fields of VkPhysicalDeviceProperties. The trailing buffer is
            // larger than the remainder of the real struct (~824 bytes total) so
            // the driver's full write stays in bounds; uint64_t keeps it 8-byte aligned.
            struct VkPhysicalDevicePropertiesData
            {
                uint32_t apiVersion;
                uint32_t driverVersion;
                uint32_t vendorID;
                uint32_t deviceID;
                int32_t deviceType;
                char deviceName[256];
                uint64_t remainder[256];
            };

            struct alignas(16) VulkanDevice
            {
                uint32_t m_VendorId;
                uint32_t m_DeviceId;
                uint32_t m_ApiVersion;
                uint32_t m_DriverVersion;
                char m_Name[256];
            };

            // Resolves vkGetInstanceProcAddr. `out_module` receives a handle the
            // caller must release with ReleaseLoader (may be null).
            VkGetInstanceProcAddrFn ResolveLoader(void** out_module)
            {
                *out_module = 0;
#if defined(DM_PLATFORM_WINDOWS)
                HMODULE module = GetModuleHandleA("vulkan-1.dll");
                if (!module)
                {
                    module      = LoadLibraryA("vulkan-1.dll");
                    *out_module = (void*)module;
                }
                return module ? (VkGetInstanceProcAddrFn)GetProcAddress(module, "vkGetInstanceProcAddr") : 0;
#else
                VkGetInstanceProcAddrFn fn = (VkGetInstanceProcAddrFn)dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr");
                if (fn)
                {
                    return fn;
                }

                static const char* names[] = { "libvulkan.so.1", "libvulkan.so", 0 };
                for (uint32_t i = 0; names[i] != 0; ++i)
                {
                    void* module = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
                    if (module)
                    {
                        *out_module = module;
                        return (VkGetInstanceProcAddrFn)dlsym(module, "vkGetInstanceProcAddr");
                    }
                }
                return 0;
#endif
            }

            void ReleaseLoader(void* module)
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

            Result QueryDevice(VulkanDevice* out)
            {
                memset(out, 0, sizeof(*out));

                void* module                                   = 0;
                VkGetInstanceProcAddrFn get_instance_proc_addr = ResolveLoader(&module);
                VkCreateInstanceFn create_instance             = get_instance_proc_addr ? (VkCreateInstanceFn)get_instance_proc_addr(0, "vkCreateInstance") : 0;

                Result result = create_instance ? RESULT_NO_DATA : RESULT_UNAVAILABLE;
                if (create_instance)
                {
                    VkApplicationInfoData app_info;
                    memset(&app_info, 0, sizeof(app_info));
                    app_info.sType            = constants::VULKAN_STRUCTURE_TYPE_APPLICATION_INFO;
                    app_info.pApplicationName = "sentinel";
                    app_info.apiVersion       = constants::VULKAN_API_VERSION_1_0;

                    VkInstanceCreateInfoData create_info;
                    memset(&create_info, 0, sizeof(create_info));
                    create_info.sType            = constants::VULKAN_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
                    create_info.pApplicationInfo = &app_info;

                    VkInstanceHandle instance = 0;
                    if (create_instance(&create_info, 0, &instance) == constants::VULKAN_SUCCESS && instance)
                    {
                        VkDestroyInstanceFn destroy_instance                  = (VkDestroyInstanceFn)get_instance_proc_addr(instance, "vkDestroyInstance");
                        VkEnumeratePhysicalDevicesFn enumerate_devices        = (VkEnumeratePhysicalDevicesFn)get_instance_proc_addr(instance, "vkEnumeratePhysicalDevices");
                        VkGetPhysicalDevicePropertiesFn get_device_properties = (VkGetPhysicalDevicePropertiesFn)get_instance_proc_addr(instance, "vkGetPhysicalDeviceProperties");

                        VkPhysicalDeviceHandle devices[constants::VULKAN_MAX_PHYSICAL_DEVICES];
                        uint32_t device_count = constants::VULKAN_MAX_PHYSICAL_DEVICES;
                        int32_t vk_result     = enumerate_devices ? enumerate_devices(instance, &device_count, devices) : -1;
                        if (get_device_properties && (vk_result == constants::VULKAN_SUCCESS || vk_result == constants::VULKAN_INCOMPLETE) && device_count > 0)
                        {
                            // Defold uses the first suitable device in enumeration
                            // order (verified on Linux), so take the first non-CPU
                            // device; this skips software rasterizers such as
                            // llvmpipe/lavapipe.
                            VkPhysicalDevicePropertiesData properties;
                            for (uint32_t i = 0; i < device_count; ++i)
                            {
                                memset(&properties, 0, sizeof(properties));
                                get_device_properties(devices[i], &properties);
                                bool is_cpu = properties.deviceType == constants::VULKAN_PHYSICAL_DEVICE_TYPE_CPU;
                                if (result != RESULT_OK || !is_cpu)
                                {
                                    properties.deviceName[sizeof(properties.deviceName) - 1] = '\0';
                                    snprintf(out->m_Name, sizeof(out->m_Name), "%s", properties.deviceName);
                                    out->m_VendorId      = properties.vendorID;
                                    out->m_DeviceId      = properties.deviceID;
                                    out->m_ApiVersion    = properties.apiVersion;
                                    out->m_DriverVersion = properties.driverVersion;
                                    result               = RESULT_OK;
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

                ReleaseLoader(module);
                return result;
            }

            Result FormatDriverVersion(uint32_t vendor_id, uint32_t version, char* buffer, uint32_t buffer_size)
            {
#if defined(DM_PLATFORM_WINDOWS)
                // DXGI reports the driver version for every backend on Windows
                // (see gpu_dxgi), so all backends agree.
                (void)vendor_id;
                (void)version;
                (void)buffer;
                (void)buffer_size;
                return RESULT_UNAVAILABLE;
#else
                if (vendor_id == constants::VENDOR_ID_NVIDIA)
                {
                    // NVIDIA packs the driver version as 10.8.8.6 bits, e.g. "550.54.14".
                    snprintf(buffer, buffer_size, "%u.%u.%02u", (version >> 22) & 0x3FF, (version >> 14) & 0xFF, (version >> 6) & 0xFF);
                    return RESULT_OK;
                }

                snprintf(buffer, buffer_size, "%u.%u.%u", (version >> 22) & 0x7F, (version >> 12) & 0x3FF, version & 0xFFF);
                return RESULT_OK;
#endif
            }
        } // namespace

        Result Collect(GpuInfo* info, uint32_t* out_vendor_id, uint32_t* out_device_id)
        {
            VulkanDevice device;
            Result result = QueryDevice(&device);
            if (result != RESULT_OK)
            {
                return result;
            }

            char buffer[64];
            utils::SetString(info->m_Name, sizeof(info->m_Name), device.m_Name);
            utils::SetString(info->m_Renderer, sizeof(info->m_Renderer), device.m_Name);
            utils::SetString(info->m_VendorName, sizeof(info->m_VendorName), vendor::IdToName(device.m_VendorId));
            vendor::SetPciIdIfEmpty(info->m_VendorId, sizeof(info->m_VendorId), device.m_VendorId);
            vendor::SetPciIdIfEmpty(info->m_DeviceId, sizeof(info->m_DeviceId), device.m_DeviceId);
            vendor::SetPciIdIfEmpty(info->m_Id, sizeof(info->m_Id), device.m_DeviceId);

            snprintf(buffer, sizeof(buffer), "%u.%u.%u", (device.m_ApiVersion >> 22) & 0x7F, (device.m_ApiVersion >> 12) & 0x3FF, device.m_ApiVersion & 0xFFF);
            utils::SetString(info->m_Version, sizeof(info->m_Version), buffer);

            if (FormatDriverVersion(device.m_VendorId, device.m_DriverVersion, buffer, sizeof(buffer)) == RESULT_OK)
            {
                utils::SetString(info->m_DriverVersion, sizeof(info->m_DriverVersion), buffer);
            }

            *out_vendor_id = device.m_VendorId;
            *out_device_id = device.m_DeviceId;
            return RESULT_OK;
        }
    } // namespace gpu_vulkan
} // namespace sentinel

#endif // SENTINEL_HAS_VULKAN_QUERY
