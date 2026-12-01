--- Lua errors: traceback parsing, the Sentry exception value, fingerprint and dedupe signature.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/exception/
local const = require("sentinel.sentry.const")
local utils = require("sentinel.sentry.utils")

local M     = {}

--- Prepends a Sentry frame for one traceback line. C frames are skipped.
---@param frames table[] Frames, oldest first
---@param filename string
---@param line string|nil
---@param fn_name string|nil
function M.add_traceback_frame(frames, filename, line, fn_name)
    if filename == "[C]" then
        return
    end

    local lineno = tonumber(line)
    local frame = {
        filename = filename,
        ["function"] = fn_name or "?",
        in_app = true
    }

    if lineno and lineno > 0 then
        frame.lineno = lineno
    end

    table.insert(frames, 1, frame)
end

--- Parses a Lua traceback into Sentry frames, oldest first.
---@param traceback string|nil
---@return table[]|nil frames nil when no frame was found
function M.parse_traceback_frames(traceback)
    if type(traceback) ~= "string" then
        return nil
    end

    local frames = {}
    for line in string.gmatch(traceback, "[^\r\n]+") do
        local filename, lineno, fn_name = string.match(line, "^%s*(.+):(%-?%d+): in function '([^']+)'")
        if not filename then
            filename, lineno, fn_name = string.match(line, "^%s*(.+):(%-?%d+): in function <([^>]+)>")
        end
        if not filename then
            filename, lineno, fn_name = string.match(line, "^%s*(.+):(%-?%d+): in function (.+)$")
        end
        if not filename then
            filename, lineno = string.match(line, "^%s*(.+):(%-?%d+): in main chunk$")
            fn_name = filename and "main chunk" or nil
        end

        if filename then
            M.add_traceback_frame(frames, filename, lineno, fn_name)
        end
    end

    if #frames == 0 then
        return nil
    end

    return frames
end

--- Builds a Sentry exception value from an error table.
---@param err sentinel.Error
---@return table exception
function M.make_exception_value(err)
    local exception = {
        type = err.type or "LuaError",
        value = utils.trim_text(err.value or err.message or "Error", const.MAX_MESSAGE_LENGTH),
        mechanism = err.mechanism or {
            type = "generic",
            handled = not err.fatal
        }
    }

    local frames = err.stacktrace_frames
    if type(frames) ~= "table" then
        frames = M.parse_traceback_frames(err.traceback)
    end
    if frames then
        exception.stacktrace = {
            frames = frames
        }
    end

    return exception
end

--- Returns the error's own fingerprint, or one made from the exception type and top frame.
---@param err sentinel.Error
---@param exception table The exception built by `make_exception_value`
---@return string[]|nil
function M.make_exception_fingerprint(err, exception)
    if type(err.fingerprint) == "table" then
        return err.fingerprint
    end

    if type(err.fingerprint) == "string" then
        return { err.fingerprint }
    end

    local frames = exception.stacktrace and exception.stacktrace.frames
    if type(frames) ~= "table" or #frames == 0 then
        return nil
    end

    -- No release: the same error must stay one issue across releases.
    local frame = frames[#frames]
    return {
        "lua",
        tostring(exception.type or "Error"),
        tostring(frame.filename or ""),
        tostring(frame["function"] or ""),
        tostring(frame.lineno or "")
    }
end

--- Returns a signature that identifies an exception for dedupe: type, value and top frame.
---@param exception table The exception built by `make_exception_value`
---@return string
function M.make_exception_signature(exception)
    local frames = exception.stacktrace and exception.stacktrace.frames
    local top = frames and frames[#frames]
    return table.concat({
        tostring(exception.type),
        tostring(exception.value),
        top and tostring(top.filename) or "",
        top and tostring(top.lineno) or ""
    }, "|")
end

return M
