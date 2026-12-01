// Sentinel native extension: the `sentinel_native` Lua module and the
// extension lifecycle. The work is done in the modules included below.
#include "platform.h"

#include <cassert>
#include <cstdint>

#include <dmsdk/sdk.h>

#include "device_info.h"
#include "gpu_info.h"
#include "log_capture.h"
#include "lua_push.h"
#include "types.h"

namespace sentinel
{
    namespace
    {
        const char* MODULE_NAME            = "sentinel_native";
        const uint32_t MODULE_METHOD_COUNT = 5;

        Context g_Context;
        luaL_reg g_Methods[MODULE_METHOD_COUNT + 1];

        // GPU info and static device info are collected once per Lua state.
        // Collection is expensive (the Vulkan path creates a VkInstance, the
        // Linux fallback scans pci.ids, /proc/cpuinfo is parsed), and callers
        // such as debug overlays may call these every frame. Each call pushes
        // a new table, so callers cannot modify the cache.

        // get_gpu_info(): table or nil.
        int32_t GetGpuInfo(lua_State* L)
        {
            DM_LUA_STACK_CHECK(L, 1);
            Context* ctx = &g_Context;
            if (!ctx->m_GpuCollected)
            {
                ctx->m_GpuHasValues = gpu_info::Collect(&ctx->m_Gpu) == RESULT_OK;
                ctx->m_GpuCollected = true;
            }

            if (ctx->m_GpuHasValues)
            {
                lua_push::PushGpuInfo(L, &ctx->m_Gpu);
            }
            else
            {
                lua_pushnil(L);
            }
            return 1;
        }

        // get_device_info(): table or nil. free_memory is read on every call.
        int32_t GetDeviceInfo(lua_State* L)
        {
            DM_LUA_STACK_CHECK(L, 1);
            Context* ctx = &g_Context;
            if (!ctx->m_DeviceCollected)
            {
                ctx->m_DeviceHasValues = device_info::Collect(&ctx->m_Device) == RESULT_OK;
                ctx->m_DeviceCollected = true;
            }

            if (ctx->m_DeviceHasValues)
            {
                uint64_t free_memory = 0;
                device_info::GetFreeMemory(&free_memory);
                lua_push::PushDeviceInfo(L, &ctx->m_Device, free_memory);
            }
            else
            {
                lua_pushnil(L);
            }
            return 1;
        }

        // start_log_capture(raise_level): true when the capture is running.
        int32_t StartLogCapture(lua_State* L)
        {
            DM_LUA_STACK_CHECK(L, 1);
            bool raise_level = lua_toboolean(L, 1) != 0;
            lua_pushboolean(L, log_capture::Start(raise_level) == RESULT_OK);
            return 1;
        }

        // stop_log_capture()
        int32_t StopLogCapture(lua_State* L)
        {
            DM_LUA_STACK_CHECK(L, 0);
            log_capture::Stop();
            return 0;
        }

        // get_log_breadcrumbs(): the captured lines as Sentry breadcrumbs, oldest first.
        int32_t GetLogBreadcrumbs(lua_State* L)
        {
            DM_LUA_STACK_CHECK(L, 1);
            lua_push::PushLogBreadcrumbs(L);
            return 1;
        }

        void SetMethod(uint32_t index, const char* name, lua_CFunction func)
        {
            g_Methods[index].name = name;
            g_Methods[index].func = func;
        }

        void LuaInit(lua_State* L)
        {
            SetMethod(0, "get_gpu_info", GetGpuInfo);
            SetMethod(1, "get_device_info", GetDeviceInfo);
            SetMethod(2, "start_log_capture", StartLogCapture);
            SetMethod(3, "stop_log_capture", StopLogCapture);
            SetMethod(4, "get_log_breadcrumbs", GetLogBreadcrumbs);
            SetMethod(MODULE_METHOD_COUNT, 0, 0);

            int32_t top = lua_gettop(L);
            luaL_register(L, MODULE_NAME, g_Methods);
            lua_pop(L, 1);
            assert(top == lua_gettop(L));
            (void)top;
        }
    } // namespace
} // namespace sentinel

static ExtensionResult AppInitializeSentinel(ExtensionAppParams* params)
{
    sentinel::log_capture::Init(&sentinel::g_Context.m_LogCapture);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult InitializeSentinel(ExtensionParams* params)
{
    sentinel::LuaInit(params->m_L);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult AppFinalizeSentinel(ExtensionAppParams* params)
{
    sentinel::log_capture::Shutdown();
    return EXTENSION_RESULT_OK;
}

static ExtensionResult FinalizeSentinel(ExtensionParams* params)
{
    // A reboot creates a new Lua state: collect again for it.
    sentinel::g_Context.m_GpuCollected    = false;
    sentinel::g_Context.m_DeviceCollected = false;
    return EXTENSION_RESULT_OK;
}

static ExtensionResult RegisterSentinel(HExtension extension)
{
    ExtensionSetAppInitializeFn(extension, AppInitializeSentinel);
    ExtensionSetAppFinalizeFn(extension, AppFinalizeSentinel);
    ExtensionSetInitializeFn(extension, InitializeSentinel);
    ExtensionSetFinalizeFn(extension, FinalizeSentinel);
    return EXTENSION_RESULT_OK;
}

// The symbol name, "Sentinel", is also the extension name.
DM_DECLARE_EXTENSION(Sentinel, RegisterSentinel, 0)
