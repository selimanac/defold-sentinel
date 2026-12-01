#include "platform.h"
#include "gpu_drm.h"

#if defined(DM_PLATFORM_LINUX)

#include <cstdio>
#include <cstring>

#include <dirent.h>

#include "const.h"
#include "utils.h"
#include "vendor.h"

namespace sentinel
{
    namespace gpu_drm
    {
        namespace
        {
            bool IsCardDevice(const char* name)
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

            // The sysfs files hold "0x10de". An unparsable file still counts as
            // read, with the value 0.
            Result ReadSysfsHexId(const char* card, const char* file, uint32_t* out_value)
            {
                char path[256];
                char buffer[32];
                snprintf(path, sizeof(path), "/sys/class/drm/%s/device/%s", card, file);
                Result result = utils::ReadFirstLine(path, buffer, sizeof(buffer));
                if (result != RESULT_OK)
                {
                    return result;
                }

                const char* end = 0;
                utils::ParseHexU32(buffer, out_value, &end);
                return RESULT_OK;
            }

            Result ReadCardDriver(const char* card, char* buffer, uint32_t buffer_size)
            {
                char path[256];
                snprintf(path, sizeof(path), "/sys/class/drm/%s/device/uevent", card);
                FILE* file = fopen(path, "r");
                if (!file)
                {
                    return RESULT_UNAVAILABLE;
                }

                Result result = RESULT_NO_DATA;
                char line[256];
                while (fgets(line, sizeof(line), file) != 0)
                {
                    if (strncmp(line, "DRIVER=", 7) == 0)
                    {
                        utils::TrimRight(line);
                        snprintf(buffer, buffer_size, "%s", line + 7);
                        result = buffer[0] != '\0' ? RESULT_OK : RESULT_NO_DATA;
                        break;
                    }
                }

                fclose(file);
                return result;
            }

            Result LookupPciIdsDeviceName(uint32_t vendor_id, uint32_t device_id, char* buffer, uint32_t buffer_size)
            {
                static const char* paths[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids", 0 };

                for (uint32_t p = 0; paths[p] != 0; ++p)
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

                        const char* end = 0;
                        uint32_t id     = 0;
                        if (line[0] != '\t')
                        {
                            // Vendor line: "10de  NVIDIA Corporation". Any other
                            // top-level line after our vendor ends its block.
                            if (in_vendor)
                            {
                                break;
                            }
                            utils::ParseHexU32(line, &id, &end);
                            in_vendor = end == line + 4 && id == vendor_id;
                            continue;
                        }

                        // Device line: "\t1401  GM206 [GeForce GTX 960]". Skip
                        // subsystem lines, which start with two tabs.
                        if (!in_vendor || line[1] == '\t')
                        {
                            continue;
                        }

                        utils::ParseHexU32(line + 1, &id, &end);
                        if (end != line + 5 || id != device_id)
                        {
                            continue;
                        }

                        char* name = utils::TrimLeft(line + 5);
                        utils::TrimRight(name);
                        snprintf(buffer, buffer_size, "%s", name);
                        found = buffer[0] != '\0';
                        break;
                    }

                    fclose(file);
                    if (found)
                    {
                        return RESULT_OK;
                    }
                }

                return RESULT_NO_DATA;
            }
        } // namespace

        Result Collect(GpuInfo* info, uint32_t want_vendor_id, uint32_t want_device_id)
        {
            DIR* dir = opendir("/sys/class/drm");
            if (!dir)
            {
                return RESULT_UNAVAILABLE;
            }

            char best_card[64];
            best_card[0]            = '\0';
            int32_t best_score      = -1;
            uint64_t best_index     = 0;
            uint32_t best_vendor_id = 0;
            uint32_t best_device_id = 0;
            bool best_has_vendor    = false;
            bool best_has_device    = false;

            struct dirent* entry = 0;
            while ((entry = readdir(dir)) != 0)
            {
                if (!IsCardDevice(entry->d_name))
                {
                    continue;
                }

                uint32_t vendor_id = 0;
                uint32_t device_id = 0;
                bool has_vendor    = ReadSysfsHexId(entry->d_name, "vendor", &vendor_id) == RESULT_OK;
                bool has_device    = ReadSysfsHexId(entry->d_name, "device", &device_id) == RESULT_OK;
                if (!has_vendor && !has_device)
                {
                    continue;
                }

                uint32_t boot_vga = 0;
                int32_t score     = 0;
                if (want_device_id != 0 && has_device && device_id == want_device_id)
                {
                    score += 8;
                }
                if (want_vendor_id != 0 && has_vendor && vendor_id == want_vendor_id)
                {
                    score += 4;
                }
                if (ReadSysfsHexId(entry->d_name, "boot_vga", &boot_vga) == RESULT_OK && boot_vga == 1)
                {
                    score += 2;
                }

                uint64_t index = 0;
                utils::ParseDecimalU64(entry->d_name + 4, &index);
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
                return RESULT_NO_DATA;
            }

            char vendor_id_text[constants::GPU_PCI_ID_SIZE];
            char device_id_text[constants::GPU_PCI_ID_SIZE];
            vendor_id_text[0] = '\0';
            device_id_text[0] = '\0';
            if (best_has_vendor)
            {
                vendor::FormatPciId(best_vendor_id, vendor_id_text, sizeof(vendor_id_text));
            }
            if (best_has_device)
            {
                vendor::FormatPciId(best_device_id, device_id_text, sizeof(device_id_text));
            }

            utils::SetStringIfEmpty(info->m_VendorId, sizeof(info->m_VendorId), vendor_id_text);
            utils::SetStringIfEmpty(info->m_DeviceId, sizeof(info->m_DeviceId), device_id_text);
            utils::SetStringIfEmpty(info->m_Id, sizeof(info->m_Id), device_id_text);

            const char* vendor_name = best_has_vendor ? vendor::IdToName(best_vendor_id) : 0;
            utils::SetStringIfEmpty(info->m_VendorName, sizeof(info->m_VendorName), vendor_name);

            char driver[64];
            if (ReadCardDriver(best_card, driver, sizeof(driver)) == RESULT_OK)
            {
                utils::SetStringIfEmpty(info->m_Driver, sizeof(info->m_Driver), driver);

                char path[256];
                char driver_version[64];
                snprintf(path, sizeof(path), "/sys/module/%s/version", driver);
                if (utils::ReadFirstLine(path, driver_version, sizeof(driver_version)) == RESULT_OK)
                {
                    utils::SetStringIfEmpty(info->m_DriverVersion, sizeof(info->m_DriverVersion), driver_version);
                }
            }

            if (info->m_Name[0] == '\0')
            {
                char device_name[256];
                char name[384];
                if (best_has_vendor && best_has_device && LookupPciIdsDeviceName(best_vendor_id, best_device_id, device_name, sizeof(device_name)) == RESULT_OK)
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
                    utils::TrimRight(name);
                }
                utils::SetString(info->m_Name, sizeof(info->m_Name), name);
            }

            return RESULT_OK;
        }
    } // namespace gpu_drm
} // namespace sentinel

#endif // DM_PLATFORM_LINUX
