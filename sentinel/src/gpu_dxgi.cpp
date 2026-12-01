#include "platform.h"
#include "gpu_dxgi.h"

#if defined(DM_PLATFORM_WINDOWS)

#include <cstdio>
#include <cstring>

#include <windows.h>
#include <dxgi.h>
#include <d3d12.h>

#include "const.h"
#include "utils.h"
#include "vendor.h"

namespace sentinel
{
    namespace gpu_dxgi
    {
        namespace
        {
            typedef HRESULT(WINAPI* D3D12CreateDeviceFn)(IUnknown* adapter, D3D_FEATURE_LEVEL minimum_level, REFIID riid, void** device);

            Result WideToUtf8(const wchar_t* source, char* buffer, uint32_t buffer_size)
            {
                if (!source || !buffer || buffer_size == 0)
                {
                    return RESULT_UNAVAILABLE;
                }

                int32_t length = (int32_t)WideCharToMultiByte(CP_UTF8, 0, source, -1, buffer, (int)buffer_size, 0, 0);
                if (length <= 0)
                {
                    buffer[0] = '\0';
                    return RESULT_NO_DATA;
                }

                buffer[buffer_size - 1] = '\0';
                return RESULT_OK;
            }

            int32_t ScoreAdapter(const DXGI_ADAPTER_DESC1* desc, uint32_t want_vendor_id, uint32_t want_device_id)
            {
                int32_t score = 0;
                if (want_device_id != 0 && desc->DeviceId == want_device_id)
                {
                    score += 2;
                }
                if (want_vendor_id != 0 && desc->VendorId == want_vendor_id)
                {
                    score += 1;
                }
                return score;
            }

            // Formats the user-mode driver version as users know it. NVIDIA's
            // release number is the last five digits of the Windows version, so
            // "32.0.15.8278" becomes "582.78". Other vendors publish the Windows
            // version itself, e.g. Intel "31.0.101.5186".
            void FormatDriverVersion(uint32_t vendor_id, LARGE_INTEGER umd_version, char* buffer, uint32_t buffer_size)
            {
                uint32_t a = (uint32_t)HIWORD(umd_version.HighPart);
                uint32_t b = (uint32_t)LOWORD(umd_version.HighPart);
                uint32_t c = (uint32_t)HIWORD(umd_version.LowPart);
                uint32_t d = (uint32_t)LOWORD(umd_version.LowPart);

                if (vendor_id == constants::VENDOR_ID_NVIDIA)
                {
                    uint32_t release = (c % 10) * 10000 + d;
                    snprintf(buffer, buffer_size, "%u.%02u", release / 100, release % 100);
                    return;
                }

                snprintf(buffer, buffer_size, "%u.%u.%u.%u", a, b, c, d);
            }

            // Writes the highest Direct3D feature level of `adapter`, e.g. "12_1".
            // Uses the d3d12.dll the DX12 backend already loaded (nothing is
            // linked or loaded here). D3D12 devices are per-adapter singletons, so
            // on the engine's adapter this returns the engine's own device instead
            // of creating a new one.
            Result QueryD3D12FeatureLevel(IDXGIAdapter1* adapter, char* buffer, uint32_t buffer_size)
            {
                HMODULE module                    = GetModuleHandleA("d3d12.dll");
                D3D12CreateDeviceFn create_device = module ? (D3D12CreateDeviceFn)GetProcAddress(module, "D3D12CreateDevice") : 0;
                if (!create_device)
                {
                    return RESULT_UNAVAILABLE;
                }

                ID3D12Device* device = 0;
                if (FAILED(create_device(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&device)) || !device)
                {
                    return RESULT_UNAVAILABLE;
                }

                // Highest first. Runtimes that predate 12_2 reject the whole query
                // when it lists a level they do not know, so retry without it.
                static const D3D_FEATURE_LEVEL levels[] = {
                    D3D_FEATURE_LEVEL_12_2,
                    D3D_FEATURE_LEVEL_12_1,
                    D3D_FEATURE_LEVEL_12_0,
                    D3D_FEATURE_LEVEL_11_1,
                    D3D_FEATURE_LEVEL_11_0,
                };
                const uint32_t level_count = (uint32_t)(sizeof(levels) / sizeof(levels[0]));

                Result result = RESULT_NO_DATA;
                for (uint32_t first = 0; first < 2 && result != RESULT_OK; ++first)
                {
                    D3D12_FEATURE_DATA_FEATURE_LEVELS data;
                    memset(&data, 0, sizeof(data));
                    data.NumFeatureLevels        = (UINT)(level_count - first);
                    data.pFeatureLevelsRequested = levels + first;
                    if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &data, sizeof(data))))
                    {
                        uint32_t level = (uint32_t)data.MaxSupportedFeatureLevel;
                        snprintf(buffer, buffer_size, "%u_%u", (level >> 12) & 0xF, (level >> 8) & 0xF);
                        result = RESULT_OK;
                    }
                }

                device->Release();
                return result;
            }
        } // namespace

        Result Collect(GpuInfo* info, uint32_t want_vendor_id, uint32_t want_device_id, bool query_d3d12)
        {
            IDXGIFactory1* factory = 0;
            HRESULT hr             = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
            if (FAILED(hr) || !factory)
            {
                return RESULT_UNAVAILABLE;
            }

            IDXGIAdapter1* best_adapter = 0;
            DXGI_ADAPTER_DESC1 best_desc;
            memset(&best_desc, 0, sizeof(best_desc));
            int32_t best_score = -1;

            for (uint32_t i = 0; i < constants::MAX_DXGI_ADAPTERS; ++i)
            {
                IDXGIAdapter1* adapter = 0;
                hr                     = factory->EnumAdapters1((UINT)i, &adapter);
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
                if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
                {
                    int32_t score = ScoreAdapter(&desc, want_vendor_id, want_device_id);
                    if (score > best_score)
                    {
                        if (best_adapter)
                        {
                            best_adapter->Release();
                        }
                        best_adapter = adapter;
                        best_desc    = desc;
                        best_score   = score;
                        continue;
                    }
                }

                adapter->Release();
            }

            factory->Release();

            if (!best_adapter)
            {
                return RESULT_NO_DATA;
            }

            char name[512];
            if (WideToUtf8(best_desc.Description, name, sizeof(name)) == RESULT_OK)
            {
                utils::SetStringIfEmpty(info->m_Name, sizeof(info->m_Name), name);
                utils::SetStringIfEmpty(info->m_Renderer, sizeof(info->m_Renderer), name);
            }

            const char* vendor_name = vendor::IdToName(best_desc.VendorId);
            utils::SetStringIfEmpty(info->m_VendorName, sizeof(info->m_VendorName), vendor_name ? vendor_name : "Unknown");
            vendor::SetPciIdIfEmpty(info->m_VendorId, sizeof(info->m_VendorId), best_desc.VendorId);
            vendor::SetPciIdIfEmpty(info->m_DeviceId, sizeof(info->m_DeviceId), best_desc.DeviceId);
            vendor::SetPciIdIfEmpty(info->m_Id, sizeof(info->m_Id), best_desc.DeviceId);

            if (info->m_MemorySizeMB == 0)
            {
                info->m_MemorySizeMB = (uint32_t)((uint64_t)best_desc.DedicatedVideoMemory / constants::BYTES_PER_MB);
            }

            LARGE_INTEGER umd_version;
            if (SUCCEEDED(best_adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd_version)))
            {
                char driver_version[64];
                FormatDriverVersion(best_desc.VendorId, umd_version, driver_version, sizeof(driver_version));
                utils::SetStringIfEmpty(info->m_DriverVersion, sizeof(info->m_DriverVersion), driver_version);
            }

            char feature_level[16];
            if (query_d3d12 && info->m_Version[0] == '\0' && QueryD3D12FeatureLevel(best_adapter, feature_level, sizeof(feature_level)) == RESULT_OK)
            {
                utils::SetString(info->m_Version, sizeof(info->m_Version), feature_level);
            }

            best_adapter->Release();
            return RESULT_OK;
        }
    } // namespace gpu_dxgi
} // namespace sentinel

#endif // DM_PLATFORM_WINDOWS
