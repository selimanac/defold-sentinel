--- Offline cache (outbox).
-- An event is saved only when it fails with no connection, a server error or a 429, so an online
-- send never touches the disk. A previous native crash is saved before it is sent, because its dump
-- is released right after. Cached events are resent later and removed once the server accepts or
-- finally rejects them.
local const      = require("sentinel.sentry.const")
local data       = require("sentinel.sentry.data")
local log        = require("sentinel.sentry.log")
local rate_limit = require("sentinel.sentry.rate_limit")
local transport  = require("sentinel.sentry.transport")

local M          = {}

--- Returns whether the offline cache is active.
---@return boolean enabled True when events are saved to disk
function M.enabled()
    return data.outbox.path ~= nil
end

--- Writes the cached events to disk. A failed write is logged and never blocks sending.
function M.save()
    local outbox = data.outbox
    outbox.dirty = false
    data.status.cached_events = #outbox.events
    local ok, err = pcall(sys.save, outbox.path, { version = const.OUTBOX_VERSION, events = outbox.events })
    if not ok then
        log.print("Offline cache save failed: " .. tostring(err))
    end
end

--- Drops cached events that are too old, then the oldest ones over the count and size caps.
---@return number dropped The number of dropped events
function M.prune()
    local outbox = data.outbox
    local now = os.time()
    local kept = {}
    for i = 1, #outbox.events do
        local entry = outbox.events[i]
        if type(entry) == "table" and type(entry.id) == "string" and type(entry.json) == "string"
            and type(entry.t) == "number" and now - entry.t <= data.config.offline_cache_max_age then
            kept[#kept + 1] = entry
        end
    end

    -- Keep the newest events that fit both caps.
    local first = #kept + 1
    local count = 0
    local bytes = 0
    for i = #kept, 1, -1 do
        count = count + 1
        bytes = bytes + string.len(kept[i].json)
        if count > data.config.max_cached_events or bytes > const.OUTBOX_MAX_BYTES then
            break
        end
        first = i
    end

    local result = {}
    for i = first, #kept do
        result[#result + 1] = kept[i]
    end

    local dropped = #outbox.events - #result
    outbox.events = result
    data.status.cached_events = #outbox.events
    return dropped
end

--- Loads the cached events saved by a previous session.
function M.load()
    local outbox = data.outbox
    local load_ok, saved = pcall(sys.load, outbox.path)
    if not load_ok then
        log.print("Offline cache load failed: " .. tostring(saved))
    elseif saved.version == const.OUTBOX_VERSION and type(saved.events) == "table" then
        outbox.events = saved.events
    end

    local dropped = M.prune()
    if dropped > 0 then
        M.save()
    end
    log.debug("Offline cache file " .. outbox.path)
    if #outbox.events > 0 then
        log.print(string.format("Offline cache: %d events waiting to be sent", #outbox.events))
    end
end

--- Saves an event before it is sent.
---@param event_id string The event id
---@param json_str string The JSON-encoded event
---@return boolean cached True when the event was cached
function M.add(event_id, json_str)
    if string.len(json_str) > const.OUTBOX_MAX_BYTES then
        log.debug("Event too large for the offline cache, sending without it: " .. event_id)
        return false
    end

    local events = data.outbox.events
    events[#events + 1] = {
        id = event_id,
        t = os.time(),
        json = json_str
    }
    local dropped = M.prune()
    if dropped > 0 then
        log.print(string.format("Offline cache full, dropped %d oldest events", dropped))
    end
    M.save()
    return true
end

--- Returns whether the retry timer is still running. It stops when the script that called init is deleted.
---@return boolean alive True when the timer is active
function M.timer_alive()
    if not data.outbox.timer then
        return false
    end
    local ok, info = pcall(timer.get_info, data.outbox.timer)
    return ok and info ~= nil
end

--- Removes an event from the cache.
--- The file is written once the cache is empty, or when resending stops on a failure, not after every
--- removal. If the game quits in between, sent events are sent again with the same id and Sentry drops
--- the duplicates.
---@param event_id string The event id
function M.remove(event_id)
    local outbox = data.outbox
    for i = 1, #outbox.events do
        if outbox.events[i].id == event_id then
            table.remove(outbox.events, i)
            data.status.cached_events = #outbox.events
            outbox.dirty = true
            if #outbox.events == 0 then
                M.save()
            end
            return
        end
    end
end

--- Sends the next cached event after a successful send.
--- While the retry timer runs, its next tick does it, so a backlog goes out one event per tick, not back to back.
function M.continue()
    if not M.timer_alive() then
        M.flush_next()
    end
end

--- Returns whether a failed send should be retried later.
--- No connection (status 0, also a CORS failure on HTML5), a timeout, a rate limit or a server error can succeed later.
--- Any other status (400 bad payload, 401/403 bad DSN, 413 too large) never will.
---@param status number|nil The HTTP status
---@return boolean retry True when the event stays cached
function M.is_retry_status(status)
    return type(status) ~= "number" or status < 200 or status == 408 or status == 429 or status >= 500
end

--- Clears the retry backoff after the server was reached.
function M.reset_backoff()
    data.outbox.backoff = 0
    data.outbox.retry_at = 0
end

--- Schedules the next retry: 30 seconds, doubling up to 5 minutes, and never before a server rate limit ends.
--- Failures while a retry is already pending belong to the same outage and don't extend the backoff.
function M.schedule_retry()
    local outbox = data.outbox
    -- Resending stopped: write the removals made so far.
    if outbox.dirty then
        M.save()
    end

    local now = socket.gettime()
    if outbox.retry_at > now then
        outbox.retry_at = math.max(outbox.retry_at, data.rate_limited_until)
        return
    end

    local backoff = math.max(outbox.backoff, const.RETRY_BACKOFF_MIN)
    outbox.retry_at = math.max(now + backoff, data.rate_limited_until)
    outbox.backoff = math.min(backoff * 2, const.RETRY_BACKOFF_MAX)
    if log.is_debug() then
        log.print(string.format("Offline cache: %d events, next retry in %d seconds", #outbox.events, outbox.retry_at - socket.gettime()))
    end
end

--- Handles the server's answer to a resent event.
---@param event_id string The cached event id
---@param id string|nil The recorded id on success
---@param err_str string|nil The error on failure
---@param status number|nil The HTTP status
function M.resend_done(event_id, id, err_str, status)
    data.outbox.flushing = false
    data.outbox.sending[event_id] = nil

    if id then
        M.remove(event_id)
        M.reset_backoff()
        data.status.last_event_id = id
        log.set_status("Cached event sent: " .. tostring(id), true)
        log.print("Cached event sent: " .. id)
        M.continue()
    elseif M.is_retry_status(status) then
        M.schedule_retry()
    else
        M.remove(event_id)
        log.print("Dropping cached event " .. event_id .. ": " .. tostring(err_str))
        M.continue()
    end
end

--- Resends the oldest cached event that is not already being sent.
--- Each success leads to the next one; the first retryable failure stops until the next retry.
---@return boolean started True when a request was started
function M.flush_next()
    local outbox = data.outbox
    if outbox.resend_paused or outbox.flushing or rate_limit.is_limited() then
        return false
    end

    for i = 1, #outbox.events do
        local entry = outbox.events[i]
        if not outbox.sending[entry.id] then
            outbox.flushing = true
            outbox.sending[entry.id] = true
            log.debug("Resending cached event " .. entry.id)
            transport.send(entry.id, entry.json, function(id, err_str, status)
                M.resend_done(entry.id, id, err_str, status)
            end)
            return true
        end
    end

    return false
end

--- Timer callback: resends one cached event once the backoff has passed and the device is online.
function M.tick()
    local outbox = data.outbox
    if #outbox.events == 0 or outbox.flushing then
        return
    end

    -- Only mobile platforms report a real state; desktop is always connected.
    if sys.get_connectivity() == sys.NETWORK_DISCONNECTED then
        outbox.offline = true
        return
    end
    if outbox.offline then
        outbox.offline = false
        M.reset_backoff()
    end

    if socket.gettime() >= outbox.retry_at then
        M.flush_next()
    end
end

--- Sets up the offline cache during init: loads saved events and starts the retry timer.
--- `resend_paused` is kept, so pause_resend can be called before init.
function M.init()
    local outbox = data.outbox
    if outbox.timer then
        timer.cancel(outbox.timer)
        outbox.timer = nil
    end
    -- Write removals still waiting for a tick before the cache is reloaded.
    if outbox.dirty and outbox.path then
        M.save()
    end

    outbox.events = {}
    outbox.sending = {}
    outbox.path = nil
    outbox.dirty = false
    outbox.flushing = false
    outbox.offline = false
    M.reset_backoff()
    data.status.cached_events = 0

    if not data.config.offline_cache or data.config.dry_run then
        return
    end

    local path_ok, path = pcall(sys.get_save_file, data.config.offline_cache_id, const.OUTBOX_FILE)
    if not path_ok then
        log.print("Offline cache disabled: " .. tostring(path))
        return
    end
    outbox.path = path
    M.load()

    -- The timer belongs to the script that called init and stops when that script is deleted.
    local timer_ok, handle = pcall(timer.delay, const.OUTBOX_TICK, true, M.tick)
    if timer_ok and handle ~= timer.INVALID_TIMER_HANDLE then
        outbox.timer = handle
    else
        log.print("Offline cache retry timer unavailable, cached events are resent on init and after a successful send: " .. tostring(handle))
    end
end

return M
