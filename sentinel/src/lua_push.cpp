#include "platform.h"
#include "lua_push.h"

#include <cstring>

#include "const.h"
#include "log_capture.h"
#include "utils.h"

namespace sentinel
{
    namespace lua_push
    {
        namespace
        {
            // All push into the table at the top of the stack.

            void PushStringField(lua_State* L, const char* key, const char* value)
            {
                if (value[0] != '\0')
                {
                    lua_pushstring(L, value);
                    lua_setfield(L, -2, key);
                }
            }

            void PushIntegerField(lua_State* L, const char* key, uint64_t value)
            {
                if (value > 0)
                {
                    lua_pushinteger(L, (lua_Integer)value);
                    lua_setfield(L, -2, key);
                }
            }

            void PushNumberField(lua_State* L, const char* key, double value)
            {
                if (value > 0)
                {
                    lua_pushnumber(L, value);
                    lua_setfield(L, -2, key);
                }
            }
        } // namespace

        void PushGpuInfo(lua_State* L, const GpuInfo* info)
        {
            lua_newtable(L);
            PushStringField(L, "api_type", info->m_ApiType);
            PushStringField(L, "name", info->m_Name);
            PushStringField(L, "renderer", info->m_Renderer);
            PushStringField(L, "version", info->m_Version);
            PushStringField(L, "vendor_name", info->m_VendorName);
            PushStringField(L, "vendor_id", info->m_VendorId);
            PushStringField(L, "device_id", info->m_DeviceId);
            PushStringField(L, "id", info->m_Id);
            PushStringField(L, "driver", info->m_Driver);
            PushStringField(L, "driver_version", info->m_DriverVersion);
            PushStringField(L, "graphics_shader_level", info->m_ShaderLevel);
            PushIntegerField(L, "memory_size", info->m_MemorySizeMB);
        }

        void PushDeviceInfo(lua_State* L, const DeviceInfo* info, uint64_t free_memory)
        {
            lua_newtable(L);
            PushStringField(L, "arch", info->m_Arch);
            PushStringField(L, "cpu_description", info->m_CpuDescription);
            PushIntegerField(L, "processor_count", info->m_ProcessorCount);
            PushNumberField(L, "processor_frequency", info->m_ProcessorFrequency);
            PushNumberField(L, "memory_size", (double)info->m_MemorySize);
            // free_memory changes at runtime: the caller reads it fresh.
            PushNumberField(L, "free_memory", (double)free_memory);
        }

        void PushLogBreadcrumbs(lua_State* L)
        {
            lua_newtable(L);
            if (log_capture::Lock() != RESULT_OK)
            {
                return;
            }

            static const char PREFIX[] = "defold.";
            const uint32_t prefix_len  = (uint32_t)(sizeof(PREFIX) - 1);
            char category[sizeof(PREFIX) + constants::LOG_DOMAIN_SIZE];
            uint32_t count = log_capture::GetCount();
            for (uint32_t i = 0; i < count; ++i)
            {
                const LogEntry* entry = log_capture::GetEntry(i);

                memcpy(category, PREFIX, prefix_len);
                uint32_t n = prefix_len;
                for (const char* c = entry->m_Domain; *c != '\0'; ++c)
                {
                    category[n++] = utils::ToLowerAscii(*c);
                }
                category[n] = '\0';

                lua_newtable(L);
                lua_pushnumber(L, entry->m_Timestamp);
                lua_setfield(L, -2, "timestamp");
                lua_pushstring(L, log_capture::SeverityName(entry->m_Severity));
                lua_setfield(L, -2, "level");
                lua_pushstring(L, category);
                lua_setfield(L, -2, "category");
                lua_pushstring(L, entry->m_Message);
                lua_setfield(L, -2, "message");
                lua_rawseti(L, -2, (int)(i + 1));
            }
            log_capture::Unlock();
        }
    } // namespace lua_push
} // namespace sentinel
