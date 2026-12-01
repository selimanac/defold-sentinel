// GPU vendor names and PCI ID formatting.
#ifndef SENTINEL_VENDOR_H
#define SENTINEL_VENDOR_H

#include <cstdint>

namespace sentinel
{
    namespace vendor
    {
        // "NVIDIA", "AMD", ... or 0 for an unknown vendor.
        const char* IdToName(uint32_t vendor_id);

        // Best-effort PCI vendor ID from a GL vendor/renderer string, or 0. Used to
        // match the GL adapter against DXGI/DRM adapters on multi-GPU systems.
        uint32_t InferIdFromString(const char* value);

        // PCI-style IDs are always formatted as "0x%04x" so all platforms agree.
        void FormatPciId(uint32_t value, char* buffer, uint32_t buffer_size);

        // Writes the formatted ID into `dst` while it is empty. A zero ID is skipped.
        void SetPciIdIfEmpty(char* dst, uint32_t dst_size, uint32_t value);
    } // namespace vendor
} // namespace sentinel

#endif // SENTINEL_VENDOR_H
