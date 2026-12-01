--- The capture pipeline: filter, build, enrich, encode, send and cache events.
local const       = require("sentinel.sentry.const")
local data        = require("sentinel.sentry.data")
local utils       = require("sentinel.sentry.utils")
local log         = require("sentinel.sentry.log")
local fields      = require("sentinel.sentry.fields")
local event       = require("sentinel.sentry.event")
local breadcrumbs = require("sentinel.sentry.breadcrumbs")
local lua_error   = require("sentinel.sentry.lua_error")
local rate_limit  = require("sentinel.sentry.rate_limit")
local transport   = require("sentinel.sentry.transport")
local outbox      = require("sentinel.sentry.outbox")

local M           = {}

--- Wraps the caller's capture callback: records the status, then calls it in protected mode.
---@param callback fun(id: string|nil, err_str: string|nil)|nil
---@return fun(id: string|nil, err: string|nil)
function M.wrap_callback(callback)
    return function(id, err)
        if err then
            log.set_status("Sentry send failed: " .. tostring(err), false)
        else
            data.status.last_event_id = id
            log.set_status("Sentry event sent: " .. tostring(id), true)
        end

        if callback then
            local ok, callback_err = pcall(callback, id, err)
            if not ok then
                log.debug("Capture callback error " .. tostring(callback_err))
                log.set_status("Sentry callback failed: " .. tostring(callback_err), false)
            end
        end
    end
end

--- Reports a dropped or failed capture through the caller's callback, or the status and log.
---@param opts sentinel.Error|sentinel.Message The capture options
---@param callback function The wrapped capture callback
---@param message string The reason
---@return boolean ok false
---@return string message The reason
function M.fail(opts, callback, message)
    if opts.callback then
        callback(nil, message)
    else
        log.set_status("Sentry send failed: " .. message, false)
        log.print("Dropping the event: " .. message)
    end
    return false, message
end

--- Runs the checks that can drop an event before it is built.
--- Order: server rate limit, dedupe, sample_rate, throttle.
--- A previous native crash skips dedupe and sampling: it is reported once and must not be lost.
---@param opts sentinel.Error|sentinel.Message The capture options
---@param signature string Identifies the event for dedupe
---@return string|nil reason The reason to drop the event, or nil to continue
function M.check_allowed(opts, signature)
    if rate_limit.is_limited() then
        return "Rate limited by server"
    end

    local exempt = opts.previous_crash == true

    if data.config.dedupe and not exempt and signature == data.last_signature then
        return "Duplicate of the previous event"
    end

    if not exempt and data.config.sample_rate < 1 and event.random_unit() >= data.config.sample_rate then
        return "Dropped by sample_rate"
    end

    if not rate_limit.add_transaction() then
        return "Too many events, throttled"
    end

    data.last_signature = signature
    return nil
end

--- Runs `config.before_send` on a copy of the event.
---@param evt sentinel.Event The finished event
---@return sentinel.Event|nil evt The event to send, or nil when before_send dropped it
function M.run_before_send(evt)
    local ok, result = pcall(data.config.before_send, utils.copy_table(evt))
    if not ok then
        log.print("before_send error, sending the original event: " .. tostring(result))
        return evt
    end

    if type(result) ~= "table" then
        return nil
    end

    -- The event id travels in the envelope header too, so before_send can't change it.
    result.event_id = evt.event_id
    return result
end

--- Adds global and per-capture data to a built event, encodes it and sends it.
---@param evt sentinel.Event The event built by `event.new`
---@param opts sentinel.Error|sentinel.Message The capture options
---@param callback function The wrapped capture callback
---@param kind string "Exception" or "Message", used in debug logs
---@return boolean ok true when the request was started
---@return string|nil err Error message on failure
function M.process_and_send(evt, opts, callback, kind)
    local config = data.config
    fields.merge_tags(evt.tags, config.tags)
    fields.merge_extra(evt.extra, config.extra)

    fields.merge_tags(evt.tags, opts.tags)
    fields.merge_extra(evt.extra, opts.extra)

    local event_breadcrumbs = breadcrumbs.collect(opts)
    if #event_breadcrumbs > 0 then
        evt.breadcrumbs = {
            values = utils.shallow_copy(event_breadcrumbs)
        }
    end

    if next(evt.extra) == nil then
        evt.extra = nil
    end

    if config.before_send then
        evt = M.run_before_send(evt)
        if evt == nil then
            return M.fail(opts, callback, "Dropped by before_send")
        end
    end

    local encode_ok, json_str = pcall(json.encode, evt)
    if not encode_ok then
        return M.fail(opts, callback, "Event encode failed: " .. tostring(json_str))
    end

    if log.is_debug() then
        log.print("JSON payload " .. json_str)
    end

    local event_id = evt.event_id
    -- A previous native crash is cached before sending: its dump is released right after this call.
    -- Any other event is cached only if its send fails, so an online send never writes to disk.
    local cached = outbox.enabled() and opts.previous_crash == true and outbox.add(event_id, json_str)
    data.outbox.sending[event_id] = true
    transport.send(event_id, json_str, function(id, err_str, status)
        data.outbox.sending[event_id] = nil

        if id then
            log.debug(kind .. " is recorded as " .. id)
            if cached then
                outbox.remove(event_id)
            end
            -- The server is reachable: send whatever is still cached.
            outbox.reset_backoff()
            outbox.continue()
        elseif outbox.enabled() and outbox.is_retry_status(status) then
            if cached or outbox.add(event_id, json_str) then
                err_str = err_str .. ", cached for retry"
                outbox.schedule_retry()
            end
        elseif cached then
            outbox.remove(event_id)
        end

        callback(id, err_str)
    end)
    return true, nil
end

--- Captures an error. See `sentry.capture_exception`.
---@param err sentinel.Error
---@return boolean ok
---@return string|nil err_str
function M.exception(err)
    if type(data.config) ~= "table" then
        return false, "initialize first"
    end
    assert(type(err) == "table", "`capture_exception` expects a table.")
    err = utils.shallow_copy(err)
    local callback = M.wrap_callback(err.callback)

    local exception = lua_error.make_exception_value(err)
    local drop_reason = M.check_allowed(err, "exception|" .. lua_error.make_exception_signature(exception))
    if drop_reason then
        return M.fail(err, callback, drop_reason)
    end

    local gameanalytics = utils.get_global_table("gameanalytics")
    if data.config.gameanalytics and gameanalytics and type(gameanalytics.addErrorEvent) == "function" then
        gameanalytics.addErrorEvent({
            severity = err.fatal and "Critical" or "Error",
            message = (err.message or "Error") .. "\n" .. tostring(err.traceback or "")
        })
    end

    local evt = event.new()
    if type(err.event_platform) == "string" then
        evt.platform = err.event_platform
    end

    if err.fatal then
        evt.level = "fatal"
    else
        evt.level = "error"
    end

    evt.message = utils.trim_text(err.message or "Error", const.MAX_MESSAGE_LENGTH)
    evt.exception = {
        values = {
            exception
        }
    }
    evt.fingerprint = lua_error.make_exception_fingerprint(err, exception)

    if not exception.stacktrace and type(err.traceback) == "string" then
        evt.extra.lua_traceback = utils.trim_text(err.traceback, const.MAX_MESSAGE_LENGTH)
    end

    fields.set_tag_field(evt.tags, "source", err.source)

    return M.process_and_send(evt, err, callback, "Exception")
end

--- Captures a bare message. See `sentry.capture_message`.
---@param msg sentinel.Message
---@return boolean ok
---@return string|nil err_str
function M.message(msg)
    if type(data.config) ~= "table" then
        return false, "initialize first"
    end
    assert(type(msg) == "table", "`capture_message` expects a table.")
    msg = utils.shallow_copy(msg)
    local callback = M.wrap_callback(msg.callback)

    local message = utils.trim_text(msg.message or "N/A", const.MAX_MESSAGE_LENGTH)
    local level = msg.level or "info"
    local drop_reason = M.check_allowed(msg, "message|" .. level .. "|" .. message)
    if drop_reason then
        return M.fail(msg, callback, drop_reason)
    end

    local evt = event.new()

    evt.message = message
    evt.level = level

    return M.process_and_send(evt, msg, callback, "Message")
end

--- Lua error handler installed with `sys.set_error_handler` when `config.set_error_handler` is on.
---@param source string
---@param message string
---@param traceback string
function M.error_handler(source, message, traceback)
    local error = {
        source = source,
        message = message,
        traceback = traceback,
        mechanism = {
            type = "defold.error_handler",
            handled = false
        }
    }
    local pstatus, perr = pcall(M.exception, error)
    if not pstatus then
        log.print("Exception capture error " .. tostring(perr))
    end

    if data.config.on_soft_crash then
        pstatus, perr = pcall(data.config.on_soft_crash, error)
        if not pstatus then
            log.print("Soft crash callback error " .. tostring(perr))
        end
    end
end

return M
