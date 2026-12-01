// Compile-time constants: PCI vendor IDs, graphics API tokens, limits and buffer sizes.
#ifndef SENTINEL_CONST_H
#define SENTINEL_CONST_H

#include <cstdint>

namespace sentinel
{
    namespace constants
    {
        // PCI vendor IDs.
        static const uint32_t VENDOR_ID_AMD         = 0x1002;
        static const uint32_t VENDOR_ID_NVIDIA      = 0x10DE;
        static const uint32_t VENDOR_ID_INTEL       = 0x8086;
        static const uint32_t VENDOR_ID_MICROSOFT   = 0x1414;
        static const uint32_t VENDOR_ID_ARM         = 0x13B5;
        static const uint32_t VENDOR_ID_QUALCOMM    = 0x5143;
        static const uint32_t VENDOR_ID_IMAGINATION = 0x1010;
        static const uint32_t VENDOR_ID_SAMSUNG     = 0x144D;
        static const uint32_t VENDOR_ID_BROADCOM    = 0x14E4;
        static const uint32_t VENDOR_ID_VIRTIO      = 0x1AF4;
        static const uint32_t VENDOR_ID_VMWARE      = 0x15AD;
        static const uint32_t VENDOR_ID_APPLE       = 0x106B;

        // glGetString names.
        static const uint32_t GL_TOKEN_VENDOR                   = 0x1F00;
        static const uint32_t GL_TOKEN_RENDERER                 = 0x1F01;
        static const uint32_t GL_TOKEN_VERSION                  = 0x1F02;
        static const uint32_t GL_TOKEN_SHADING_LANGUAGE_VERSION = 0x8B8C;

        // Vulkan values used by the minimal local declarations in gpu_vulkan.cpp.
        static const int32_t VULKAN_STRUCTURE_TYPE_APPLICATION_INFO     = 0;
        static const int32_t VULKAN_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1;
        static const int32_t VULKAN_SUCCESS                             = 0;
        static const int32_t VULKAN_INCOMPLETE                          = 5;
        static const uint32_t VULKAN_API_VERSION_1_0                    = 1u << 22;
        static const int32_t VULKAN_PHYSICAL_DEVICE_TYPE_CPU            = 4;
        static const uint32_t VULKAN_MAX_PHYSICAL_DEVICES               = 16;

        // Limits.
        static const uint32_t MAX_DXGI_ADAPTERS = 64;
        static const int64_t MAX_CPUS           = 256;
        static const uint64_t BYTES_PER_MB      = 1024ULL * 1024ULL;
        static const uint64_t HZ_PER_MHZ        = 1000000ULL;

        // GpuInfo buffer sizes.
        static const uint32_t GPU_API_TYPE_SIZE       = 32;
        static const uint32_t GPU_NAME_SIZE           = 512;
        static const uint32_t GPU_RENDERER_SIZE       = 512;
        static const uint32_t GPU_VERSION_SIZE        = 256;
        static const uint32_t GPU_VENDOR_NAME_SIZE    = 256;
        static const uint32_t GPU_PCI_ID_SIZE         = 16;
        static const uint32_t GPU_ID_SIZE             = 32;
        static const uint32_t GPU_DRIVER_SIZE         = 64;
        static const uint32_t GPU_DRIVER_VERSION_SIZE = 64;
        static const uint32_t GPU_SHADER_LEVEL_SIZE   = 128;

        // DeviceInfo buffer sizes.
        static const uint32_t DEVICE_ARCH_SIZE            = 128;
        static const uint32_t DEVICE_CPU_DESCRIPTION_SIZE = 256;

        // Engine log ring buffer.
        static const uint32_t LOG_CAPACITY     = 64;
        static const uint32_t LOG_DOMAIN_SIZE  = 16;
        static const uint32_t LOG_MESSAGE_SIZE = 256;
    } // namespace constants
} // namespace sentinel

#endif // SENTINEL_CONST_H
