#include "platform.h"
#include "vendor.h"

#include <cstdio>

#include "const.h"
#include "utils.h"

namespace sentinel
{
    namespace vendor
    {
        const char* IdToName(uint32_t vendor_id)
        {
            switch (vendor_id)
            {
                case constants::VENDOR_ID_AMD:
                    return "AMD";
                case constants::VENDOR_ID_NVIDIA:
                    return "NVIDIA";
                case constants::VENDOR_ID_INTEL:
                    return "Intel";
                case constants::VENDOR_ID_MICROSOFT:
                    return "Microsoft";
                case constants::VENDOR_ID_ARM:
                    return "ARM";
                case constants::VENDOR_ID_QUALCOMM:
                    return "Qualcomm";
                case constants::VENDOR_ID_IMAGINATION:
                    return "Imagination";
                case constants::VENDOR_ID_SAMSUNG:
                    return "Samsung";
                case constants::VENDOR_ID_BROADCOM:
                    return "Broadcom";
                case constants::VENDOR_ID_VIRTIO:
                    return "VirtIO";
                case constants::VENDOR_ID_VMWARE:
                    return "VMware";
                case constants::VENDOR_ID_APPLE:
                    return "Apple";
                default:
                    return 0;
            }
        }

        uint32_t InferIdFromString(const char* value)
        {
            if (utils::ContainsNoCase(value, "NVIDIA") || utils::ContainsNoCase(value, "GeForce") || utils::ContainsNoCase(value, "Quadro"))
            {
                return constants::VENDOR_ID_NVIDIA;
            }
            if (utils::ContainsNoCase(value, "AMD") || utils::ContainsNoCase(value, "Radeon"))
            {
                return constants::VENDOR_ID_AMD;
            }
            if (utils::ContainsNoCase(value, "Intel"))
            {
                return constants::VENDOR_ID_INTEL;
            }
            if (utils::ContainsNoCase(value, "Adreno") || utils::ContainsNoCase(value, "Qualcomm"))
            {
                return constants::VENDOR_ID_QUALCOMM;
            }
            if (utils::ContainsNoCase(value, "Mali"))
            {
                return constants::VENDOR_ID_ARM;
            }
            if (utils::ContainsNoCase(value, "PowerVR"))
            {
                return constants::VENDOR_ID_IMAGINATION;
            }
            if (utils::ContainsNoCase(value, "Apple"))
            {
                return constants::VENDOR_ID_APPLE;
            }
            return 0;
        }

        void FormatPciId(uint32_t value, char* buffer, uint32_t buffer_size)
        {
            snprintf(buffer, buffer_size, "0x%04x", value);
        }

        void SetPciIdIfEmpty(char* dst, uint32_t dst_size, uint32_t value)
        {
            if (value == 0)
            {
                return;
            }

            char buffer[constants::GPU_PCI_ID_SIZE];
            FormatPciId(value, buffer, sizeof(buffer));
            utils::SetStringIfEmpty(dst, dst_size, buffer);
        }
    } // namespace vendor
} // namespace sentinel
