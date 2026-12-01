// Windows: memory status, native system info and the CPU registry key.
#include "platform.h"
#include "device_info.h"

#if defined(DM_PLATFORM_WINDOWS)

#include <cstring>

#include <windows.h>

#include "utils.h"

namespace sentinel
{
    namespace device_info
    {
        namespace
        {
            const char* ProcessorArchitectureToString(WORD architecture)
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

            Result ReadRegistryString(HKEY key, const char* name, char* buffer, uint32_t buffer_size)
            {
                DWORD type  = 0;
                DWORD size  = (DWORD)buffer_size;
                LONG result = RegQueryValueExA(key, name, 0, &type, (LPBYTE)buffer, &size);
                if (result != ERROR_SUCCESS || type != REG_SZ || size == 0)
                {
                    if (buffer_size > 0)
                    {
                        buffer[0] = '\0';
                    }
                    return RESULT_UNAVAILABLE;
                }

                buffer[buffer_size - 1] = '\0';
                return buffer[0] != '\0' ? RESULT_OK : RESULT_NO_DATA;
            }

            Result ReadRegistryDword(HKEY key, const char* name, DWORD* out_value)
            {
                DWORD type = 0;
                DWORD size = sizeof(*out_value);
                bool ok    = RegQueryValueExA(key, name, 0, &type, (LPBYTE)out_value, &size) == ERROR_SUCCESS && type == REG_DWORD;
                return ok ? RESULT_OK : RESULT_UNAVAILABLE;
            }
        } // namespace

        Result Collect(DeviceInfo* info)
        {
            memset(info, 0, sizeof(*info));
            bool has_values = false;

            MEMORYSTATUSEX memory_status;
            memset(&memory_status, 0, sizeof(memory_status));
            memory_status.dwLength = sizeof(memory_status);
            if (GlobalMemoryStatusEx(&memory_status))
            {
                info->m_MemorySize = (uint64_t)memory_status.ullTotalPhys;
                has_values         = true;
            }

            SYSTEM_INFO system_info;
            memset(&system_info, 0, sizeof(system_info));
            GetNativeSystemInfo(&system_info);
            const char* arch = ProcessorArchitectureToString(system_info.wProcessorArchitecture);
            utils::SetString(info->m_Arch, sizeof(info->m_Arch), arch);
            info->m_ProcessorCount = (uint32_t)system_info.dwNumberOfProcessors;
            has_values             = has_values || system_info.dwNumberOfProcessors > 0 || arch != 0;

            HKEY cpu_key = 0;
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_QUERY_VALUE, &cpu_key) == ERROR_SUCCESS)
            {
                if (ReadRegistryString(cpu_key, "ProcessorNameString", info->m_CpuDescription, sizeof(info->m_CpuDescription)) == RESULT_OK)
                {
                    has_values = true;
                }

                DWORD mhz = 0;
                if (ReadRegistryDword(cpu_key, "~MHz", &mhz) == RESULT_OK)
                {
                    info->m_ProcessorFrequency = (double)mhz;
                    has_values                 = true;
                }

                RegCloseKey(cpu_key);
            }

            return has_values ? RESULT_OK : RESULT_NO_DATA;
        }

        Result GetFreeMemory(uint64_t* out_bytes)
        {
            MEMORYSTATUSEX memory_status;
            memset(&memory_status, 0, sizeof(memory_status));
            memory_status.dwLength = sizeof(memory_status);
            if (!GlobalMemoryStatusEx(&memory_status))
            {
                *out_bytes = 0;
                return RESULT_UNAVAILABLE;
            }

            *out_bytes = (uint64_t)memory_status.ullAvailPhys;
            return RESULT_OK;
        }
    } // namespace device_info
} // namespace sentinel

#endif // DM_PLATFORM_WINDOWS
