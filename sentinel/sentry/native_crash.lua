--- Native crashes through Defold's `crash` API: user fields, dumps and the previous crash report.
local data          = require("sentinel.sentry.data")
local utils         = require("sentinel.sentry.utils")
local log           = require("sentinel.sentry.log")
local config        = require("sentinel.sentry.config")
local fields        = require("sentinel.sentry.fields")
local event         = require("sentinel.sentry.event")
local native_frames = require("sentinel.sentry.native_frames")
local capture       = require("sentinel.sentry.capture")

local M             = {}

--- Returns whether the `crash` module and one of its functions are available.
---@param fn_name string
---@return boolean
function M.has_crash_function(fn_name)
    return type(crash) == "table" and type(crash[fn_name]) == "function"
end

--- Returns the crash system fields to read, with the keys used in the report.
---@return table[] items { key, field } pairs
function M.get_sys_fields()
    if type(crash) ~= "table" then
        return {}
    end

    return {
        { key = "android_build_fingerprint", field = crash.SYSFIELD_ANDROID_BUILD_FINGERPRINT },
        { key = "device_language",           field = crash.SYSFIELD_DEVICE_LANGUAGE },
        { key = "device_model",              field = crash.SYSFIELD_DEVICE_MODEL },
        { key = "engine_hash",               field = crash.SYSFIELD_ENGINE_HASH },
        { key = "engine_version",            field = crash.SYSFIELD_ENGINE_VERSION },
        { key = "language",                  field = crash.SYSFIELD_LANGUAGE },
        { key = "manufacturer",              field = crash.SYSFIELD_MANUFACTURER },
        { key = "system_name",               field = crash.SYSFIELD_SYSTEM_NAME },
        { key = "system_version",            field = crash.SYSFIELD_SYSTEM_VERSION },
        { key = "territory",                 field = crash.SYSFIELD_TERRITORY }
    }
end

---@param handle number Crash dump handle
---@return table<string, string>
function M.collect_sys_fields(handle)
    local result = {}
    local sys_fields = M.get_sys_fields()

    for i = 1, #sys_fields do
        local item = sys_fields[i]
        local value = utils.safe_call(crash.get_sys_field, handle, item.field)
        if value ~= nil and value ~= "" then
            result[item.key] = value
        end
    end

    return result
end

---@param handle number Crash dump handle
---@return table<string, string> fields Keyed by the field index as a string
function M.collect_user_fields(handle)
    local result = {}
    local max = config.get_crash_user_field_max()

    for i = 0, max - 1 do
        local value = utils.safe_call(crash.get_user_field, handle, i)
        if value ~= nil and value ~= "" then
            result[tostring(i)] = value
        end
    end

    return result
end

--- Reads everything Sentinel reports from a crash dump.
---@param handle number Crash dump handle
---@return sentinel.CrashReport
function M.build_report(handle)
    local text_limit = config.get_crash_extra_text_limit()
    local backtrace = utils.safe_call(crash.get_backtrace, handle) or {}
    local modules = utils.safe_call(crash.get_modules, handle) or {}
    local user_fields = M.collect_user_fields(handle)
    local sys_fields = M.collect_sys_fields(handle)
    local signum = utils.safe_call(crash.get_signum, handle)

    return {
        signum = signum,
        extra_data = utils.trim_text(utils.safe_call(crash.get_extra_data, handle), text_limit),
        backtrace_json = fields.encode_extra(backtrace, text_limit),
        backtrace_count = utils.count_items(backtrace),
        modules_json = fields.encode_extra(modules, text_limit),
        module_count = utils.count_items(modules),
        sys_fields_json = fields.encode_extra(sys_fields, text_limit),
        user_fields_json = fields.encode_extra(user_fields, text_limit),
        native_frames = native_frames.build_frames(backtrace, modules),
        native_fingerprint = native_frames.build_fingerprint(signum, backtrace, modules)
    }
end

--- Returns the report fields sent in `event.extra`: all but the frames and fingerprint.
---@param report sentinel.CrashReport|nil
---@return table
function M.make_report_extra(report)
    local extra = {}
    if type(report) ~= "table" then
        return extra
    end

    for key, value in pairs(report) do
        if key ~= "native_frames" and key ~= "native_fingerprint" then
            extra[key] = value
        end
    end

    return extra
end

--- Builds the error table for a previous native crash, used for the event and `on_hard_crash`.
---@param report sentinel.CrashReport|nil
---@return sentinel.Error
function M.make_callback_error(report)
    return {
        source = "crash",
        message = "Previous Defold native crash",
        type = "DefoldNativeCrash",
        value = "Previous Defold native crash" .. (report and report.signum and (" signal " .. tostring(report.signum)) or ""),
        traceback = report and report.backtrace_json or nil,
        stacktrace_frames = report and report.native_frames or nil,
        fingerprint = report and report.native_fingerprint or nil,
        event_platform = "c",
        fatal = true,
        extra = M.make_report_extra(report)
    }
end

--- Marks this session's crash dump with `config.crash_app_id`, see `config.get_crash_app_id_field`.
function M.mark_app_id()
    if data.config.crash_app_id ~= "" and M.has_crash_function("set_user_field") then
        utils.safe_call(crash.set_user_field, config.get_crash_app_id_field(), data.config.crash_app_id)
    end
end

--- Sets a crash user field. See `sentry.set_crash_user_field`.
---@param index number|string
---@param value any
---@return boolean ok
---@return string|nil err
function M.set_user_field(index, value)
    local resolved_index = index
    if type(index) ~= "number" then
        if type(data.config) == "table" and type(data.config.crash_user_field_names) == "table" then
            resolved_index = data.config.crash_user_field_names[index]
        end
    end

    if type(resolved_index) ~= "number" then
        return false, "crash user field index is invalid"
    end

    if resolved_index == config.get_crash_app_id_field() then
        return false, "crash user field " .. resolved_index .. " is reserved for crash_app_id"
    end

    if not M.has_crash_function("set_user_field") then
        return false, "crash.set_user_field unavailable"
    end

    local text = utils.trim_text(value, config.get_crash_user_field_size()) or ""
    local _, err = utils.safe_call(crash.set_user_field, resolved_index, text)
    if err then
        return false, tostring(err)
    end

    return true, nil
end

--- Writes a native crash dump. See `sentry.write_crash_dump`.
---@return boolean ok
---@return string|nil err
function M.write_dump()
    if not M.has_crash_function("write_dump") then
        log.set_status("Native crash dump failed: crash.write_dump unavailable", false)
        return false, "crash.write_dump unavailable"
    end

    local _, err = utils.safe_call(crash.write_dump)
    if err then
        local message = "Native crash dump failed: " .. tostring(err)
        log.set_status(message, false)
        return false, message
    end

    log.set_status("Native crash dump written", true)
    return true, nil
end

--- Reports the previous native crash dump. See `sentry.report_previous_crash`.
---@param event_overrides table|nil
---@return boolean reported
---@return string|nil err
function M.report_previous(event_overrides)
    local status = data.status
    if type(data.config) ~= "table" then
        log.set_status("Sentry is not initialized", false)
        return false, "initialize first"
    end

    if status.previous_crash_checked then
        log.set_status("Previous native crash already checked", true)
        return false, "previous native crash already checked"
    end

    status.previous_crash_checked = true

    if not M.has_crash_function("load_previous") then
        log.set_status("Previous native crash failed: crash.load_previous unavailable", false)
        return false, "crash.load_previous unavailable"
    end

    local handle, load_err = utils.safe_call(crash.load_previous)
    if not handle then
        if load_err then
            local message = "Previous native crash load failed: " .. tostring(load_err)
            log.set_status(message, false)
            return false, message
        end

        log.set_status("No previous native crash dump", true)
        return false, nil
    end

    status.previous_crash_found = true

    -- A dump marked by another app belongs to another Defold game that shares the
    -- dump file, so it is not reported. The engine already deleted the file when
    -- loading it, so that game won't see it either.
    -- Unmarked dumps (a crash before `sentry.init()`, or an older Sentinel) are reported.
    local dump_app_id = utils.safe_call(crash.get_user_field, handle, config.get_crash_app_id_field())
    if type(dump_app_id) == "string" and dump_app_id ~= "" and data.config.crash_app_id ~= ""
        and dump_app_id ~= data.config.crash_app_id then
        utils.safe_call(crash.release, handle)
        status.previous_crash_skipped = true
        local message = "Previous native crash belongs to another app (" .. dump_app_id .. "), skipped"
        log.set_status(message, true)
        log.debug(message)
        return false, "previous native crash belongs to another app"
    end

    local report = M.build_report(handle)

    local err = M.make_callback_error(report)
    err.previous_crash = true
    err.tags = {
        kind = "defold_crash",
        platform = tostring(data.sys_info.system_name)
    }
    err.extra = M.make_report_extra(report)

    event.apply_overrides(err, data.config.previous_crash_event)
    event.apply_overrides(err, event_overrides)

    -- Release the dump only after the capture: by then the event is in the offline cache,
    -- so a crash reported while offline is not lost.
    local ok, captured = pcall(capture.exception, err)
    utils.safe_call(crash.release, handle)
    if not ok then
        status.previous_crash_reported = false
        local message = "Previous native crash capture failed: " .. tostring(captured)
        log.set_status(message, false)
        return false, message
    end

    status.previous_crash_reported = captured ~= false

    if data.config.on_hard_crash then
        local pstatus, perr = pcall(data.config.on_hard_crash, M.make_callback_error(report))
        if not pstatus then
            log.print("Hard crash callback error " .. tostring(perr))
        end
    end

    if status.previous_crash_reported then
        return true, nil
    end

    return false, status.last_error
end

return M
