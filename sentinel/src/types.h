// Shared data: the result enum, the collected GPU/device structs, the engine
// log ring buffer and the extension context that owns them.
#ifndef SENTINEL_TYPES_H
#define SENTINEL_TYPES_H

#include <cstdint>

#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/mutex.h>

#include "const.h"

namespace sentinel
{
    enum Result : uint8_t
    {
        RESULT_OK          = 0, // Values were read or written.
        RESULT_NO_DATA     = 1, // The source exists but gave nothing.
        RESULT_UNAVAILABLE = 2, // The source (API, file, library) is missing.
    };

    // `sentinel_native.get_gpu_info()`. Empty strings and zero numbers are
    // not pushed to Lua.
    struct alignas(16) GpuInfo
    {
        uint32_t m_MemorySizeMB;
        char m_Name[constants::GPU_NAME_SIZE];
        char m_Renderer[constants::GPU_RENDERER_SIZE];
        char m_Version[constants::GPU_VERSION_SIZE];
        char m_VendorName[constants::GPU_VENDOR_NAME_SIZE];
        char m_ShaderLevel[constants::GPU_SHADER_LEVEL_SIZE];
        char m_Driver[constants::GPU_DRIVER_SIZE];
        char m_DriverVersion[constants::GPU_DRIVER_VERSION_SIZE];
        char m_ApiType[constants::GPU_API_TYPE_SIZE];
        char m_Id[constants::GPU_ID_SIZE];
        char m_VendorId[constants::GPU_PCI_ID_SIZE];
        char m_DeviceId[constants::GPU_PCI_ID_SIZE];
    };

    // The static fields of `sentinel_native.get_device_info()`. Empty strings
    // and zero numbers are not pushed to Lua.
    struct alignas(16) DeviceInfo
    {
        uint64_t m_MemorySize;       // Bytes.
        double m_ProcessorFrequency; // MHz.
        uint32_t m_ProcessorCount;
        char m_Arch[constants::DEVICE_ARCH_SIZE];
        char m_CpuDescription[constants::DEVICE_CPU_DESCRIPTION_SIZE];
    };

    struct alignas(16) LogEntry
    {
        double m_Timestamp;
        uint32_t m_Severity;
        char m_Domain[constants::LOG_DOMAIN_SIZE];
        char m_Message[constants::LOG_MESSAGE_SIZE];
    };

    struct alignas(16) LogCapture
    {
        LogEntry m_Entries[constants::LOG_CAPACITY];
        dmMutex::HMutex m_Mutex;
        uint32_t m_Next;
        uint32_t m_Count;
        LogSeverity m_SavedLevel;
        bool m_Registered;
        bool m_LevelRaised;
    };

    // Everything the extension keeps between calls. GPU and device info are
    // collected once per Lua state: collection is expensive (a VkInstance,
    // pci.ids, /proc/cpuinfo) and callers may ask every frame.
    struct alignas(16) Context
    {
        LogCapture m_LogCapture;
        GpuInfo m_Gpu;
        DeviceInfo m_Device;
        bool m_GpuCollected;
        bool m_GpuHasValues;
        bool m_DeviceCollected;
        bool m_DeviceHasValues;
    };
} // namespace sentinel

#endif // SENTINEL_TYPES_H
