--- Event ids and the base event payload.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/
local const  = require("sentinel.sentry.const")
local data   = require("sentinel.sentry.data")
local utils  = require("sentinel.sentry.utils")
local device = require("sentinel.sentry.device")
local gpu    = require("sentinel.sentry.gpu")

local M      = {}

--- Generates a unique event ID suitable for use in Sentry.
--- Hashes the time, a per-process salt (includes a table address, which differs between runs) and a counter,
--- then sets the UUID4 version and variant nibbles.
---@return string id 32 lowercase hex characters
function M.generate_event_id()
    data.event_id_counter = data.event_id_counter + 1
    local seed = data.event_id_salt .. "|" .. tostring(socket.gettime()) .. "|" .. tostring(os.clock()) .. "|" .. tostring(data.event_id_counter) .. "|" .. tostring(math.random())

    local h = hash_to_hex(hash(seed))
    while string.len(h) < 32 do
        h = h .. hash_to_hex(hash(h .. "|" .. seed))
    end
    h = string.lower(h)

    local variant = const.UUID_VARIANT_CHARS[(tonumber(string.sub(h, 17, 17), 16) % 4) + 1]
    return string.sub(h, 1, 12) .. "4" .. string.sub(h, 14, 16) .. variant .. string.sub(h, 18, 32)
end

--- Returns a number in [0, 1) without touching the game's math.randomseed.
--- Unseeded math.random repeats the same sequence every run, so it can't be used for sampling.
---@return number
function M.random_unit()
    return tonumber(string.sub(M.generate_event_id(), 1, 8), 16) / 0x100000000
end

--- Copies `overrides` into an event. Tags and extra are merged, every other key replaces the event's.
---@param event table
---@param overrides table|nil
function M.apply_overrides(event, overrides)
    if type(overrides) ~= "table" then
        return
    end

    for key, value in pairs(overrides) do
        if key ~= "tags" and key ~= "extra" then
            event[key] = value
        end
    end

    event.tags = event.tags or {}
    event.extra = event.extra or {}
    utils.copy_kv(event.tags, overrides.tags)
    utils.copy_kv(event.extra, overrides.extra)
end

--- Creates a new event with the SDK, release, user, contexts, device and GPU info.
--- https://develop.sentry.dev/sdk/event-payloads/
---@return sentinel.Event
function M.new()
    local config = data.config
    local event = {}
    event.event_id = M.generate_event_id()
    event.timestamp = socket.gettime()
    event.platform = "other"
    event.logger = const.LOGGER_NAME
    event.sdk = {
        name = const.SDK_NAME,
        version = const.VERSION,
        settings = {
            infer_ip = config.infer_ip and "auto" or "never"
        }
    }

    event.release = config.release
    event.dist = config.dist
    event.environment = config.environment

    -- https://develop.sentry.dev/sdk/data-model/event-payloads/user/#automatic-ip-addresses
    local user = utils.copy_table(config.user) or {}
    if config.infer_ip and user.ip_address == nil then
        user.ip_address = "{{auto}}"
    end
    if next(user) ~= nil then
        event.user = user
    end

    event.tags = {
        ["engine.debug"] = tostring(data.engine_info.is_debug)
    }
    event.extra = {}
    if config.infer_ip and data.app_path ~= "" then
        event.extra.application_path = data.app_path
    end

    event.contexts = utils.copy_table(data.static_contexts)
    if config.dist then
        event.contexts.app.app_build = config.dist
    end

    if html5 then
        event.request = {
            url = html5.run("window.location.href"),
            headers = {
                ["User-Agent"] = html5.run("window.navigator.userAgent")
            }
        }
    end

    device.apply(event)
    gpu.apply(event)

    return event
end

return M
