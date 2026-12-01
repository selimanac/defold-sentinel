// Builds the Lua tables returned by `sentinel_native`. The only module that
// touches Lua besides ext.cpp.
#ifndef SENTINEL_LUA_PUSH_H
#define SENTINEL_LUA_PUSH_H

#include <cstdint>

#include <dmsdk/sdk.h>

#include "types.h"

namespace sentinel
{
    namespace lua_push
    {
        // Pushes a new table with the non-empty fields of `info`.
        void PushGpuInfo(lua_State* L, const GpuInfo* info);

        // Pushes a new table with the non-empty fields of `info` plus `free_memory`.
        void PushDeviceInfo(lua_State* L, const DeviceInfo* info, uint64_t free_memory);

        // Pushes an array of the captured engine log lines as Sentry breadcrumbs,
        // oldest first: { timestamp, level, category = "defold.<domain>", message }.
        void PushLogBreadcrumbs(lua_State* L);
    } // namespace lua_push
} // namespace sentinel

#endif // SENTINEL_LUA_PUSH_H
