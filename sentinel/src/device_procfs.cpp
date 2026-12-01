// Linux, Android: procfs, sysfs, sysconf and (Android) system properties.
#include "platform.h"
#include "device_info.h"

#if defined(SENTINEL_HAS_PROCFS)

#include <cstdio>
#include <cstring>

#include <sys/utsname.h>
#include <unistd.h>
#if defined(DM_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif

#include "const.h"
#include "utils.h"

namespace sentinel
{
    namespace device_info
    {
        namespace
        {
            // Highest cpuinfo_max_freq across CPUs, in MHz. Used when /proc/cpuinfo
            // has no "cpu MHz" line (ARM). Taking the max picks the big cores on big.LITTLE.
            double ReadMaxCpuFrequencyMHz(int64_t processor_count)
            {
                double max_khz = 0;
                for (int64_t i = 0; i < processor_count && i < constants::MAX_CPUS; ++i)
                {
                    char path[128];
                    char buffer[32];
                    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%lld/cpufreq/cpuinfo_max_freq", (long long)i);
                    if (utils::ReadFirstLine(path, buffer, sizeof(buffer)) == RESULT_OK)
                    {
                        double khz = 0;
                        utils::ParseDouble(buffer, &khz);
                        if (khz > max_khz)
                        {
                            max_khz = khz;
                        }
                    }
                }
                return max_khz / 1000.0;
            }

            Result ParseProcCpuInfo(DeviceInfo* info)
            {
                FILE* file = fopen("/proc/cpuinfo", "r");
                if (!file)
                {
                    return RESULT_UNAVAILABLE;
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
                    char* key  = utils::TrimLeft(line);
                    utils::TrimRight(key);
                    char* value = utils::TrimLeft(separator + 1);
                    utils::TrimRight(value);

                    if (!has_description && (strcmp(key, "model name") == 0 || strcmp(key, "Hardware") == 0))
                    {
                        utils::SetString(info->m_CpuDescription, sizeof(info->m_CpuDescription), value);
                        has_description = value && value[0] != '\0';
                        has_values      = has_values || has_description;
                    }
                    else if (!has_frequency && strcmp(key, "cpu MHz") == 0)
                    {
                        double frequency = 0;
                        utils::ParseDouble(value, &frequency);
                        if (frequency > 0)
                        {
                            info->m_ProcessorFrequency = frequency;
                        }
                        has_frequency = frequency > 0;
                        has_values    = has_values || has_frequency;
                    }

                    if (has_description && has_frequency)
                    {
                        break;
                    }
                }

                fclose(file);
                return has_values ? RESULT_OK : RESULT_NO_DATA;
            }

#if defined(DM_PLATFORM_ANDROID)
            // `buffer` must be at least PROP_VALUE_MAX bytes.
            bool ReadAndroidProperty(const char* name, char* buffer)
            {
                return __system_property_get(name, buffer) > 0;
            }

            // Modern arm64 kernels drop "Hardware" from /proc/cpuinfo, so describe
            // the SoC from system properties instead, e.g. "QTI SM8550" or "kalama".
            Result ReadAndroidCpuDescription(DeviceInfo* info)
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
                    utils::SetString(info->m_CpuDescription, sizeof(info->m_CpuDescription), description);
                    return RESULT_OK;
                }

                if (ReadAndroidProperty("ro.board.platform", model) || ReadAndroidProperty("ro.hardware", model))
                {
                    utils::SetString(info->m_CpuDescription, sizeof(info->m_CpuDescription), model);
                    return RESULT_OK;
                }
                return RESULT_NO_DATA;
            }
#endif
        } // namespace

        Result Collect(DeviceInfo* info)
        {
            memset(info, 0, sizeof(*info));
            bool has_values = false;

            struct utsname uts;
            if (uname(&uts) == 0)
            {
                utils::SetString(info->m_Arch, sizeof(info->m_Arch), uts.machine);
                has_values = true;
            }

            int64_t page_size      = (int64_t)sysconf(_SC_PAGESIZE);
            int64_t physical_pages = (int64_t)sysconf(_SC_PHYS_PAGES);
            if (page_size > 0 && physical_pages > 0)
            {
                info->m_MemorySize = (uint64_t)page_size * (uint64_t)physical_pages;
                has_values         = true;
            }

            int64_t processor_count = (int64_t)sysconf(_SC_NPROCESSORS_CONF);
            if (processor_count > 0)
            {
                info->m_ProcessorCount = (uint32_t)processor_count;
                has_values             = true;
            }

            has_values = ParseProcCpuInfo(info) == RESULT_OK || has_values;

#if defined(DM_PLATFORM_ANDROID)
            if (info->m_CpuDescription[0] == '\0')
            {
                has_values = ReadAndroidCpuDescription(info) == RESULT_OK || has_values;
            }
#endif

            if (info->m_ProcessorFrequency <= 0 && processor_count > 0)
            {
                double frequency = ReadMaxCpuFrequencyMHz(processor_count);
                if (frequency > 0)
                {
                    info->m_ProcessorFrequency = frequency;
                    has_values                 = true;
                }
            }

            return has_values ? RESULT_OK : RESULT_NO_DATA;
        }

        // MemAvailable (kernel's estimate of memory available without swapping)
        // matches Windows ullAvailPhys and macOS free+inactive. MemFree, which
        // _SC_AVPHYS_PAGES reports, excludes reclaimable page cache and greatly
        // underreports. Falls back to it on kernels without MemAvailable (< 3.14).
        Result GetFreeMemory(uint64_t* out_bytes)
        {
            *out_bytes = 0;

            FILE* file = fopen("/proc/meminfo", "r");
            if (file)
            {
                char line[256];
                while (fgets(line, sizeof(line), file) != 0)
                {
                    if (strncmp(line, "MemAvailable:", 13) == 0)
                    {
                        fclose(file);
                        uint64_t kilobytes = 0;
                        utils::ParseDecimalU64(line + 13, &kilobytes);
                        *out_bytes = kilobytes * 1024ULL;
                        return RESULT_OK;
                    }
                }
                fclose(file);
            }

            int64_t page_size       = (int64_t)sysconf(_SC_PAGESIZE);
            int64_t available_pages = (int64_t)sysconf(_SC_AVPHYS_PAGES);
            if (page_size > 0 && available_pages > 0)
            {
                *out_bytes = (uint64_t)page_size * (uint64_t)available_pages;
                return RESULT_OK;
            }
            return RESULT_UNAVAILABLE;
        }
    } // namespace device_info
} // namespace sentinel

#endif // SENTINEL_HAS_PROCFS
