// macOS, iOS: sysctl + mach.
#include "platform.h"
#include "device_info.h"

#if defined(SENTINEL_HAS_APPLE)

#include <cstring>

#include <mach/mach.h>
#include <mach/mach_host.h>
#include <sys/sysctl.h>

#include "const.h"
#include "utils.h"

namespace sentinel
{
    namespace device_info
    {
        namespace
        {
            Result ReadSysctlString(const char* name, char* buffer, uint32_t buffer_size)
            {
                if (!buffer || buffer_size == 0)
                {
                    return RESULT_UNAVAILABLE;
                }

                size_t size = buffer_size;
                if (sysctlbyname(name, buffer, &size, 0, 0) != 0 || size == 0)
                {
                    buffer[0] = '\0';
                    return RESULT_UNAVAILABLE;
                }

                buffer[buffer_size - 1] = '\0';
                return buffer[0] != '\0' ? RESULT_OK : RESULT_NO_DATA;
            }

            Result ReadSysctlInt32(const char* name, int32_t* out_value)
            {
                size_t size = sizeof(*out_value);
                return sysctlbyname(name, out_value, &size, 0, 0) == 0 ? RESULT_OK : RESULT_UNAVAILABLE;
            }

            Result ReadSysctlUInt64(const char* name, uint64_t* out_value)
            {
                size_t size = sizeof(*out_value);
                return sysctlbyname(name, out_value, &size, 0, 0) == 0 ? RESULT_OK : RESULT_UNAVAILABLE;
            }
        } // namespace

        Result Collect(DeviceInfo* info)
        {
            memset(info, 0, sizeof(*info));
            bool has_values = false;

#if defined(DM_PLATFORM_IOS)
            // On iOS hw.machine is the model identifier (e.g. "iPhone15,2"), not
            // the architecture, so the architecture comes from the compiler.
#if defined(__arm64__) || defined(__aarch64__)
            utils::SetString(info->m_Arch, sizeof(info->m_Arch), "arm64");
#elif defined(__x86_64__)
            utils::SetString(info->m_Arch, sizeof(info->m_Arch), "x86_64");
#elif defined(__arm__)
            utils::SetString(info->m_Arch, sizeof(info->m_Arch), "armv7");
#endif
            has_values = true;
#else
            if (ReadSysctlString("hw.machine", info->m_Arch, sizeof(info->m_Arch)) == RESULT_OK)
            {
                has_values = true;
            }
#endif

            char* cpu_description               = info->m_CpuDescription;
            const uint32_t cpu_description_size = (uint32_t)sizeof(info->m_CpuDescription);
            if (ReadSysctlString("machdep.cpu.brand_string", cpu_description, cpu_description_size) == RESULT_OK ||
#if defined(DM_PLATFORM_IOS)
                ReadSysctlString("hw.machine", cpu_description, cpu_description_size) == RESULT_OK ||
#endif
                ReadSysctlString("hw.model", cpu_description, cpu_description_size) == RESULT_OK)
            {
                has_values = true;
            }
            else
            {
                cpu_description[0] = '\0';
            }

            int32_t logical_cpu = 0;
            if (ReadSysctlInt32("hw.logicalcpu", &logical_cpu) == RESULT_OK)
            {
                info->m_ProcessorCount = logical_cpu > 0 ? (uint32_t)logical_cpu : 0;
                has_values             = true;
            }

            uint64_t memory_size = 0;
            if (ReadSysctlUInt64("hw.memsize", &memory_size) == RESULT_OK)
            {
                info->m_MemorySize = memory_size;
                has_values         = true;
            }

            uint64_t cpu_frequency = 0;
            if (ReadSysctlUInt64("hw.cpufrequency", &cpu_frequency) == RESULT_OK && cpu_frequency > 0)
            {
                info->m_ProcessorFrequency = (double)(cpu_frequency / constants::HZ_PER_MHZ);
                has_values                 = true;
            }

            return has_values ? RESULT_OK : RESULT_NO_DATA;
        }

        Result GetFreeMemory(uint64_t* out_bytes)
        {
            *out_bytes = 0;

            mach_port_t host    = mach_host_self();
            vm_size_t page_size = 0;
            if (host_page_size(host, &page_size) != KERN_SUCCESS || page_size == 0)
            {
                mach_port_deallocate(mach_task_self(), host);
                return RESULT_UNAVAILABLE;
            }

            vm_statistics64_data_t vm_stat;
            mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
            if (host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm_stat, &count) != KERN_SUCCESS)
            {
                mach_port_deallocate(mach_task_self(), host);
                return RESULT_UNAVAILABLE;
            }

            uint64_t pages = (uint64_t)vm_stat.free_count + (uint64_t)vm_stat.inactive_count + (uint64_t)vm_stat.speculative_count;
            *out_bytes     = pages * (uint64_t)page_size;
            mach_port_deallocate(mach_task_self(), host);
            return RESULT_OK;
        }
    } // namespace device_info
} // namespace sentinel

#endif // SENTINEL_HAS_APPLE
