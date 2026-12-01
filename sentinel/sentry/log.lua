--- Logging and the status reported by `sentry.get_state()`.
local const = require("sentinel.sentry.const")
local data  = require("sentinel.sentry.data")

local M     = {}

--- Logs a message via `print`. In HTML5 release builds it uses `console.log`.
---@param v any The value to be logged
function M.print(v)
    if html5 and not data.engine_info.is_debug then
        html5.run("console.log(" .. json.encode(const.LOG_PREFIX .. tostring(v)) .. ")")
    else
        print(const.LOG_PREFIX .. tostring(v))
    end
end

--- Returns whether `config.debug` is on.
---@return boolean
function M.is_debug()
    return type(data.config) == "table" and data.config.debug ~= nil and data.config.debug ~= false
end

--- Logs a message only when `config.debug` is on.
--- Build costly text (payloads) behind `log.is_debug()` instead.
---@param v any The value to be logged
function M.debug(v)
    if M.is_debug() then
        M.print(v)
    end
end

--- Records the last status for `sentry.get_state()`.
---@param text string
---@param success boolean
function M.set_status(text, success)
    local status = data.status
    status.last_status = text
    status.last_status_success = success
    if success then
        status.last_error = nil
    else
        status.last_error = text
    end
end

return M
