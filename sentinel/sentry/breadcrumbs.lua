--- Manual breadcrumbs and engine log breadcrumbs (`config.log_breadcrumbs`).
-- https://develop.sentry.dev/sdk/data-model/event-payloads/breadcrumbs/
local const = require("sentinel.sentry.const")
local data  = require("sentinel.sentry.data")
local utils = require("sentinel.sentry.utils")
local log   = require("sentinel.sentry.log")

local M     = {}

--- Starts or stops recording engine warnings and errors as breadcrumbs (`config.log_breadcrumbs`).
--- Release builds raise the engine log level to warnings, so print() and info lines stay as cheap as without a listener.
function M.init_log_capture()
    local native_module = utils.get_global_table(const.NATIVE_MODULE)
    data.log_capture = false
    if not native_module then
        if data.config.log_breadcrumbs then
            log.debug("Log breadcrumbs unavailable: sentinel_native is missing")
        end
        return
    end

    if data.config.log_breadcrumbs then
        data.log_capture = utils.safe_call(native_module.start_log_capture, not data.engine_info.is_debug) == true
    else
        -- A capture started before sys.reboot may still be registered.
        utils.safe_call(native_module.stop_log_capture)
    end
end

---@param a table
---@param b table
---@return boolean
function M.by_timestamp(a, b)
    return (tonumber(a.timestamp) or 0) < (tonumber(b.timestamp) or 0)
end

--- Returns the breadcrumbs for an event: the manual ones, plus the captured engine log lines when enabled.
---@param opts sentinel.Error|sentinel.Message The capture options
---@return table[] breadcrumbs Oldest first, at most `max_breadcrumbs`. Shares entries with `data.breadcrumbs`
function M.collect(opts)
    -- The previous native crash belongs to another session; the log buffer holds this one.
    if not data.log_capture or opts.previous_crash == true then
        return data.breadcrumbs
    end

    local log_breadcrumbs = utils.safe_call(utils.get_global_table(const.NATIVE_MODULE).get_log_breadcrumbs)
    if type(log_breadcrumbs) ~= "table" or #log_breadcrumbs == 0 then
        return data.breadcrumbs
    end

    for i = 1, #data.breadcrumbs do
        log_breadcrumbs[#log_breadcrumbs + 1] = data.breadcrumbs[i]
    end
    table.sort(log_breadcrumbs, M.by_timestamp)

    local overflow = #log_breadcrumbs - data.config.max_breadcrumbs
    if overflow <= 0 then
        return log_breadcrumbs
    end
    local trimmed = {}
    for i = overflow + 1, #log_breadcrumbs do
        trimmed[#trimmed + 1] = log_breadcrumbs[i]
    end
    return trimmed
end

--- Stores a copy of a breadcrumb, keeping at most `max_breadcrumbs`.
---@param breadcrumb table
function M.add(breadcrumb)
    -- Copy so the caller can reuse its table without changing stored breadcrumbs.
    local stored = utils.copy_table(breadcrumb)
    if type(stored) ~= "table" then
        stored = {}
    end
    if stored.timestamp == nil then
        stored.timestamp = socket.gettime()
    end

    table.insert(data.breadcrumbs, stored)
    while #data.breadcrumbs > data.config.max_breadcrumbs do
        table.remove(data.breadcrumbs, 1)
    end
end

return M
