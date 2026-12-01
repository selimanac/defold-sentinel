--- Device, OS, app, runtime and culture contexts.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/contexts/
local const = require("sentinel.sentry.const")
local data  = require("sentinel.sentry.data")
local utils = require("sentinel.sentry.utils")

local M     = {}

--- Builds the contexts derived from engine and system info. They never change for
--- the life of the process, so init builds them once instead of on every event.
---@return table contexts
function M.build_static_contexts()
    local sys_info = data.sys_info
    local engine_info = data.engine_info
    local contexts = {}

    -- On HTML5 the server derives the OS and browser from the request's User-Agent.
    if not html5 then
        contexts.os = {
            name = sys_info.system_name,
            version = sys_info.system_version
        }
    end

    -- Desktop platforms report device_model and manufacturer as empty strings.
    local device_model = sys_info.device_model ~= "" and sys_info.device_model or nil
    contexts.device = {
        name = device_model or sys_info.system_name,
        model = device_model,
        manufacturer = sys_info.manufacturer ~= "" and sys_info.manufacturer or nil
    }

    contexts.app = {
        app_name = sys.get_config_string("project.title", ""),
        app_version = sys.get_config_string("project.version", "")
    }

    contexts.runtime = {
        name = "Defold",
        version = engine_info.version,
        build = engine_info.version_sha1
    }

    local locale = sys_info.language
    if sys_info.territory ~= "" then
        locale = locale .. "-" .. sys_info.territory
    end
    contexts.culture = {
        locale = locale
    }

    return contexts
end

---@return table|nil info `sentinel_native.get_device_info()`, or nil when unavailable
function M.collect_native_device_info()
    local native_module = utils.get_global_table(const.NATIVE_MODULE)
    if not native_module then
        return nil
    end

    local device_info = utils.safe_call(native_module.get_device_info)
    if type(device_info) ~= "table" then
        return nil
    end

    return device_info
end

---@param native_info table|nil
---@param include_free_memory boolean|nil
---@return table|nil context
function M.make_device_context(native_info, include_free_memory)
    if type(native_info) ~= "table" then
        return nil
    end

    local context = {}
    utils.set_present_field(context, "arch", native_info.arch)
    utils.set_present_field(context, "memory_size", native_info.memory_size)
    utils.set_present_field(context, "processor_count", native_info.processor_count)
    utils.set_present_field(context, "cpu_description", native_info.cpu_description)
    utils.set_present_field(context, "processor_frequency", native_info.processor_frequency)
    if include_free_memory ~= false then
        utils.set_present_field(context, "free_memory", native_info.free_memory)
    end

    return next(context) and context or nil
end

--- Collects the native CPU/RAM info once, during init.
---@return table|nil
function M.collect()
    if type(data.config) == "table" and data.config.collect_device_info == false then
        return nil
    end

    return M.make_device_context(M.collect_native_device_info(), false)
end

---@return number|nil free_memory
function M.refresh_free_memory()
    if type(data.config) == "table" and data.config.collect_device_info == false then
        return nil
    end

    local native_info = M.collect_native_device_info()
    if type(native_info) ~= "table" then
        return nil
    end

    return native_info.free_memory
end

--- Sets `event.contexts.device`: the static device context plus the native info and current free memory.
---@param event sentinel.Event
function M.apply(event)
    local device_context = utils.copy_table(data.static_contexts.device)
    if type(data.device_info) == "table" then
        utils.copy_kv(device_context, data.device_info)
        utils.set_present_field(device_context, "free_memory", M.refresh_free_memory())
    end

    event.contexts.device = device_context
end

return M
