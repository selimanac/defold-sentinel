--- Server rate limits and the client-side throttle.
-- https://develop.sentry.dev/sdk/expected-features/rate-limiting/
local const = require("sentinel.sentry.const")
local data  = require("sentinel.sentry.data")
local log   = require("sentinel.sentry.log")

local M     = {}

--- Returns true when a rate limit category list applies to error events.
---@param categories string Semicolon-separated categories; empty means all categories
---@return boolean
function M.applies_to_errors(categories)
    if categories == "" then
        return true
    end

    for category in string.gmatch(categories, "[^;]+") do
        if const.RATE_LIMIT_CATEGORIES[category] then
            return true
        end
    end

    return false
end

--- Returns how many seconds error events must wait, based on a server response.
--- `X-Sentry-Rate-Limits` wins over `Retry-After`; a 429 without either waits 60 s.
---@param status number|nil HTTP status
---@param headers table|nil Response headers
---@return number seconds Seconds to wait, 0 when not limited
function M.parse_headers(status, headers)
    local normalized = {}
    if type(headers) == "table" then
        for key, value in pairs(headers) do
            normalized[string.lower(tostring(key))] = tostring(value)
        end
    end

    -- Format: retry_after:categories:scope:reason_code:namespaces[, ...]
    local limits = normalized["x-sentry-rate-limits"]
    if limits and limits ~= "" then
        local wait = 0
        for entry in string.gmatch(limits, "[^,]+") do
            local retry_after, categories = string.match(entry, "^%s*([%d%.]+):([^:]*)")
            local seconds = tonumber(retry_after)
            if seconds and seconds > wait and M.applies_to_errors(categories) then
                wait = seconds
            end
        end
        return wait
    end

    if status == 429 then
        return tonumber(normalized["retry-after"]) or const.DEFAULT_RATE_LIMIT_SECONDS
    end

    return 0
end

--- Applies the server's rate limits from a response to `data.rate_limited_until`.
---@param status number|nil HTTP status
---@param headers table|nil Response headers
---@return number seconds Seconds to wait, 0 when not limited
function M.apply_headers(status, headers)
    local wait = M.parse_headers(status, headers)
    if wait > 0 then
        local limited_until = socket.gettime() + wait
        if limited_until > data.rate_limited_until then
            data.rate_limited_until = limited_until
        end
        log.debug(string.format("Rate limited by server for %d s", math.ceil(wait)))
    end
    return wait
end

--- Returns whether the server rate limit is still running.
---@return boolean
function M.is_limited()
    return socket.gettime() < data.rate_limited_until
end

--- Throttles the events the game sends, so it doesn't spam Sentry servers.
--- Default: `max_events_per_period` (10) events per `throttle_period` (300) seconds.
---@return boolean added True if the event was counted, false if throttled
function M.add_transaction()
    local transactions = data.transactions
    table.insert(transactions, { time = socket.gettime() })

    if #transactions > data.config.max_events_per_period then
        local time = transactions[1].time

        if time > socket.gettime() - data.config.throttle_period then
            -- Throttle!
            table.remove(transactions) -- pop
            return false
        else
            table.remove(transactions, 1) -- shift
        end
    end

    return true
end

return M
