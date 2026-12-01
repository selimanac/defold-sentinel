--
-- Sentinel: Sentry.io for Defold.
-- *******************************
--
-- The latest version available at: https://github.com/indiesoftby/defold-sentinel
-- SDK Development Documentation: https://develop.sentry.dev/sdk/overview/
--
-- This file is the public API. The implementation lives in `sentinel/sentry/`.
--

local const        = require("sentinel.sentry.const")
local data         = require("sentinel.sentry.data")
local utils        = require("sentinel.sentry.utils")
local log          = require("sentinel.sentry.log")
local config       = require("sentinel.sentry.config")
local device       = require("sentinel.sentry.device")
local gpu          = require("sentinel.sentry.gpu")
local breadcrumbs  = require("sentinel.sentry.breadcrumbs")
local rate_limit   = require("sentinel.sentry.rate_limit")
local transport    = require("sentinel.sentry.transport")
local outbox       = require("sentinel.sentry.outbox")
local capture      = require("sentinel.sentry.capture")
local native_crash = require("sentinel.sentry.native_crash")

local M            = {}

--- Returns whether Sentinel has been initialized.
---@return boolean initialized True after successful initialization
function M.is_initialized()
    return data.status.initialized
end

--- Returns a copy of Sentinel's runtime state.
---@return sentinel.State state State snapshot
function M.get_state()
    return utils.shallow_copy(data.status)
end

--- Sets a Defold native crash user field.
--- The last field is reserved for `config.crash_app_id`.
---@param index number|string Crash user field index, or a name from `config.crash_user_field_names`
---@param value any Value to store in the native crash user field
---@return boolean ok True when the field was written
---@return string|nil err Error message on failure
function M.set_crash_user_field(index, value)
    return native_crash.set_user_field(index, value)
end

--- Writes a native crash dump through Defold's crash API.
---@return boolean ok True when the dump was written
---@return string|nil err Error message on failure
function M.write_crash_dump()
    return native_crash.write_dump()
end

--- Reports the previous native crash dump, if one exists. Runs once per session.
--- Dumps marked by another app (`config.crash_app_id`) are skipped.
---@param event_overrides table|nil Message, tags, extra, and callback overrides
---@return boolean reported True when a previous crash report was submitted
---@return string|nil err Error message on failure
function M.report_previous_crash(event_overrides)
    return native_crash.report_previous(event_overrides)
end

--- Initialize Sentinel's Sentry Client.
--- Configuration should happen as early as possible in your application's lifecycle.
---
--- Config options (see `sentinel.Config` in `sentinel/sentry/data.lua`):
--- - `dsn` (string, required): The DSN tells the SDK where to send the events
--- - `debug` (false): Turn on to debug and check what data Sentinel sends
--- - `dry_run` (false): If true, don't actually send data to Sentry
--- - `transport` ("envelope"): "envelope", or "store" for old self-hosted servers
--- - `compress_requests` (true, false on HTML5): Compress outgoing Sentry requests with deflate
--- - `collect_gpu_info` (true): Collect Defold/native GPU context once during init
--- - `gpu_extensions_limit` (128): Maximum number of graphics extensions stored in event.extra.defold_graphics
--- - `collect_device_info` (true): Collect native CPU/RAM device context
--- - `gameanalytics` (false): Whether to duplicate errors to GameAnalytics if it's installed
--- - `send_timeout` (30): HTTP request timeout in seconds
--- - `set_error_handler` (true): Install a custom Lua error handler
--- - `load_previous_crash` (true): Load the previous crash dump if it exists
--- - `extra` (table): Extra data to send with every event
--- - `tags` (table): Tags to send with every event
--- - `on_soft_crash` (function): Callback function for soft crashes
--- - `on_hard_crash` (function): Callback function for hard crashes
--- - `release` (project.title@project.version): Project's release ID
--- - `dist` (string): The distribution. Used to disambiguate build or deployment variants
--- - `environment` (string): The environment. This string is freeform. E.g., 'staging' vs 'prod'
--- - `user` (table): User information to include with events
--- - `infer_ip` (true): Let the server record the sender's IP address as user.ip_address; also adds application_path to extra
--- - `dedupe` (true): Drop an event identical to the previous one (same exception or message)
--- - `sample_rate` (1): Fraction of events to send, 0 to 1. A previous native crash is always sent
--- - `before_send` (function): Called with a copy of each event; return the event (changed or not) to send it, or nil to drop it
--- - `max_breadcrumbs` (100): Number of breadcrumbs kept and sent with each event
--- - `log_breadcrumbs` (false): Add the last 64 engine warnings and errors (never print or info lines) to each event's breadcrumbs. In release builds this raises the engine log level to warnings
--- - `max_events_per_period` (10): Client-side throttle: events allowed per throttle_period
--- - `throttle_period` (300): Client-side throttle window in seconds
--- - `offline_cache` (true): Save events to disk and resend them when sending fails (offline, server error, 429)
--- - `max_cached_events` (30): Maximum number of cached events; the oldest are dropped first
--- - `offline_cache_max_age` (2592000): Cached events older than this many seconds are dropped
--- - `offline_cache_id` (project.title): Save-file folder for the cache (sys.get_save_file). Only ASCII letters, digits, "_" and "-" are kept
--- - `crash_app_id` (project.title): Marks this app's native crash dumps (in the last crash user field) so dumps of other Defold games are not reported
--- - `crash_extra_text_limit` (8192): Text limit for encoded native crash fields
--- - `crash_user_field_names` (table): Optional name-to-index mapping for crash user fields
--- - `previous_crash_event` (table): Optional event overrides for previous native crash reports
---@param cfg sentinel.Config Configuration table. Missing values are filled in place
---@return boolean ok
function M.init(cfg)
    assert(type(cfg) == "table", "`config` should be a table.")
    data.config = cfg

    assert(type(cfg.dsn) == "string", "`config.dsn` is required and should be a string.")
    config.apply_defaults(cfg)
    transport.init()

    data.transactions = {}
    data.rate_limited_until = 0
    data.last_signature = nil
    data.breadcrumbs = {}

    data.static_contexts = device.build_static_contexts()
    data.device_info = device.collect()
    data.gpu_info = gpu.collect()
    outbox.init()
    breadcrumbs.init_log_capture()

    if cfg.set_error_handler then
        sys.set_error_handler(capture.error_handler)
    end

    log.debug(const.USER_AGENT .. ", init OK")

    data.status.initialized = true
    log.set_status("Sentry initialized", true)

    native_crash.mark_app_id()

    if cfg.load_previous_crash then
        native_crash.report_previous()
    end

    -- Send events cached by a previous session.
    outbox.flush_next()

    return true
end

--- Resends cached events now instead of waiting for the next retry.
--- The oldest event is sent immediately and the rest follow one per second.
--- Cached events are also resent automatically: at init, after any successful send, and on a retry timer.
--- A server rate limit still applies, and nothing is sent while resending is paused.
---@return boolean started True when a request was started
function M.flush()
    if not data.status.initialized or not outbox.enabled() then
        return false
    end
    outbox.reset_backoff()
    return outbox.flush_next()
end

--- Pauses or resumes resending cached events, for example around a level that needs every millisecond.
--- While paused, new events are still sent as usual, and those that fail are still cached.
--- A resend already in flight finishes. Resending continues on the next retry tick after resume.
--- The setting is kept across init calls and can be set before init.
--- Usage: `sentry.pause_resend(true)` before the level, `sentry.pause_resend(false)` after it.
---@param paused boolean True to pause, false to resume
function M.pause_resend(paused)
    data.outbox.resend_paused = paused == true
    log.debug(data.outbox.resend_paused and "Offline cache: resending paused" or "Offline cache: resending resumed")
end

--- Manually adds a breadcrumb whenever something interesting happens.
--- Sentry uses breadcrumbs to create a trail of events that happened prior to an issue.
--- These events are very similar to traditional logs, but can record more rich structured data.
--- - https://docs.sentry.io/platforms/javascript/guides/vue/enriching-events/breadcrumbs/
--- - https://docs.sentry.io/development/sdk-dev/event-payloads/breadcrumbs/
--- Usage: `sentry.add_breadcrumb({ category = "log", message = "Test breadcrumb message" })`
---@param breadcrumb table Breadcrumb fields such as category, message, level, data
---@return boolean ok false when Sentinel isn't initialized
function M.add_breadcrumb(breadcrumb)
    if type(data.config) ~= "table" then
        return false
    end

    breadcrumbs.add(breadcrumb)
    return true
end

--- Sets the user sent with every following event, replacing `config.user`.
--- With `config.infer_ip`, `ip_address` is filled in by the server unless set here.
--- https://develop.sentry.dev/sdk/data-model/event-payloads/user/
--- Usage: `sentry.set_user({ id = "12345", username = "player_one" })`
---@param user table|nil User fields such as id, username, email, ip_address; nil clears the user
---@return boolean ok false when Sentinel isn't initialized
function M.set_user(user)
    if type(data.config) ~= "table" then
        return false
    end

    data.config.user = utils.copy_table(user)
    return true
end

--- Sets a tag that will be included in all future error reports or messages.
--- Usage: `sentry.set_tag("environment", "production")`
---@param key string The key for the tag
---@param value string|number|boolean The value
---@return boolean ok false when Sentinel isn't initialized
function M.set_tag(key, value)
    if type(data.config) ~= "table" then
        return false
    end

    data.config.tags[key] = value
    return true
end

--- Sets extra data that will be included in all future error reports or messages.
--- Usage: `sentry.set_extra("last_checkpoint", "boss_room")`
---@param key string The key for the extra data
---@param value any The value
---@return boolean ok false when Sentinel isn't initialized
function M.set_extra(key, value)
    if type(data.config) ~= "table" then
        return false
    end

    data.config.extra[key] = value
    return true
end

--- Capture an error, i.e. send data to Sentry about the error.
--- If you set a global error handler, then you don't need to call this function.
--- Usage:
--- ```lua
--- sentry.capture_exception({
---     message = "Division by zero",
---     traceback = debug.traceback(),
---     source = "math_operations.lua",
---     fatal = false,
---     tags = { level = "boss" },
---     extra = { input_value = 0 },
---     callback = function(id, err_str)
---         if id then
---             print("Captured with ID: " .. tostring(id))
---         else
---             print("Failed to capture error: " .. err_str)
---         end
---     end
--- })
--- ```
---@param err sentinel.Error Error information
---@return boolean ok true when the request was started
---@return string|nil err_str Error message on failure
function M.capture_exception(err)
    return capture.exception(err)
end

--- Captures a bare message to be sent to Sentry.
--- Usage:
--- ```lua
--- sentry.capture_message({
---     message = "User performed action X",
---     level = "info",
---     tags = { group = "newbie" },
---     extra = { user_id = "12345", inventory = "sword, shield, potion" },
---     callback = function(id, err) print(id, err) end
--- })
--- ```
---@param msg sentinel.Message A table containing message details
---@return boolean ok true when the request was started
---@return string|nil err_str Error message on failure
function M.capture_message(msg)
    return capture.message(msg)
end

--- Test hook: applies rate limit headers as if they came from a server response.
---@param status number|nil HTTP status
---@param headers table|nil Response headers
---@return number seconds Seconds error events must wait, 0 when not limited
function M._parse_rate_limit_headers(status, headers)
    return rate_limit.apply_headers(status, headers)
end

return M
