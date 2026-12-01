--- Config defaults and config-derived limits.
local const = require("sentinel.sentry.const")
local data  = require("sentinel.sentry.data")
local utils = require("sentinel.sentry.utils")
local log   = require("sentinel.sentry.log")

local M     = {}

--- Returns `project.title@project.version`, or whichever of the two is set.
---@return string|nil
function M.make_default_release()
    local title = sys.get_config_string("project.title", "")
    local version = sys.get_config_string("project.version", "")

    if title ~= "" and version ~= "" then
        return title .. "@" .. version
    end

    if title ~= "" then
        return title
    end

    if version ~= "" then
        return version
    end

    return nil
end

--- Makes the default offline cache id from the project title.
---@return string id A folder-safe id
function M.make_default_cache_id()
    local title = utils.make_folder_safe(sys.get_config_string("project.title", ""))
    if title == "" then
        return const.DEFAULT_CACHE_ID
    end
    return title
end

---@return number
function M.get_crash_extra_text_limit()
    if type(data.config) == "table" and type(data.config.crash_extra_text_limit) == "number" then
        return data.config.crash_extra_text_limit
    end

    return const.DEFAULT_CRASH_EXTRA_TEXT_LIMIT
end

---@return number
function M.get_crash_user_field_size()
    if type(crash) == "table" and type(crash.USERFIELD_SIZE) == "number" then
        return crash.USERFIELD_SIZE
    end

    return const.DEFAULT_CRASH_USER_FIELD_SIZE
end

---@return number
function M.get_crash_user_field_max()
    if type(crash) == "table" and type(crash.USERFIELD_MAX) == "number" then
        return crash.USERFIELD_MAX
    end

    return const.DEFAULT_CRASH_USER_FIELD_MAX
end

--- The crash user field Sentinel reserves for `crash_app_id`: the last one.
--- Defold games can share one crash dump file per user (on Windows
--- `%APPDATA%\Defold\_crash`), so each dump is marked with the app that wrote it.
---@return number
function M.get_crash_app_id_field()
    return M.get_crash_user_field_max() - 1
end

---@return number
function M.get_gpu_extensions_limit()
    if type(data.config) == "table" and type(data.config.gpu_extensions_limit) == "number" then
        return math.max(0, math.floor(data.config.gpu_extensions_limit))
    end

    return const.DEFAULT_GPU_EXTENSIONS_LIMIT
end

--- Fills in missing or mistyped config values, in place.
---@param config sentinel.Config
function M.apply_defaults(config)
    local defaults = const.CONFIG_DEFAULTS
    for i = 1, #defaults do
        local item = defaults[i]
        if type(config[item.key]) ~= type(item.value) then
            config[item.key] = item.value
        end
    end

    if type(config.compress_requests) ~= "boolean" then
        -- In a browser, Content-Encoding needs the server's CORS preflight to allow it; GlitchTip's doesn't.
        config.compress_requests = not html5
    end

    if type(config.offline_cache_id) == "string" then
        local safe_id = utils.make_folder_safe(config.offline_cache_id)
        if safe_id ~= config.offline_cache_id then
            log.print("offline_cache_id changed to a folder-safe name: " .. safe_id)
        end
        config.offline_cache_id = safe_id
    end
    if type(config.offline_cache_id) ~= "string" or config.offline_cache_id == "" then
        config.offline_cache_id = M.make_default_cache_id()
    end

    if type(config.crash_app_id) ~= "string" or config.crash_app_id == "" then
        config.crash_app_id = sys.get_config_string("project.title", "")
    end
    config.crash_app_id = utils.trim_text(config.crash_app_id, M.get_crash_user_field_size()) or ""

    assert(config.before_send == nil or type(config.before_send) == "function", "`config.before_send` should be a function.")

    if type(config.release) ~= "string" or config.release == "" then
        config.release = M.make_default_release()
    end

    if config.transport ~= const.TRANSPORT_STORE then
        config.transport = const.TRANSPORT_ENVELOPE
    end

    config.extra = config.extra or {}
    config.tags = config.tags or {}
end

return M
