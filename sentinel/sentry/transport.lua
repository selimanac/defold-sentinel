--- DSN parsing and HTTP transport (envelope or legacy store endpoint).
local const      = require("sentinel.sentry.const")
local data       = require("sentinel.sentry.data")
local log        = require("sentinel.sentry.log")
local rate_limit = require("sentinel.sentry.rate_limit")

local M          = {}

--- Parses a host and port from a given host string.
---@param protocol string The protocol being used (e.g., 'http' or 'https')
---@param host string The host string, which may include a port number
---@return string|nil host The parsed host name, or nil if parsing fails
---@return number|nil port The parsed port number, or nil if parsing fails
---@return string|nil err An error message if parsing fails, or nil on success
function M.parse_host_port(protocol, host)
    local i = string.find(host, ":")
    if not i then
        return host, protocol == 'https' and 443 or 80
    end

    local port_str = string.sub(host, i + 1)
    local port = tonumber(port_str)
    if not port then
        return nil, nil, "illegal port: " .. port_str
    end

    return string.sub(host, 1, i - 1), port
end

--- Parses a DSN string.
---@param dsn string The DSN string to parse
---@param obj table|nil The table to store the parsed DSN fields
---@return sentinel.Dsn|nil dsn The parsed DSN table, or nil if parsing fails
---@return string|nil err An error message if parsing fails, or nil on success
function M.parse_dsn(dsn, obj)
    if not obj then
        obj = {}
    end
    assert(type(obj) == "table")

    -- '{PROTOCOL}://{PUBLIC_KEY}@{HOST}/{PATH}{PROJECT_ID}'
    obj.protocol, obj.public_key, obj.long_host, obj.path, obj.project_id =
        string.match(dsn, "^([^:]+)://([^@]+)@([^/]+)(.*/)(.+)$")

    if obj.protocol and obj.public_key and obj.long_host and obj.project_id then
        local host, port, err = M.parse_host_port(obj.protocol, obj.long_host)

        if not host then
            return nil, err
        end

        obj.host = host
        obj.port = port

        obj.base_url = string.format("%s://%s:%d", obj.protocol, obj.host, obj.port)
        obj.envelope_uri = string.format("%sapi/%s/envelope/", obj.path, obj.project_id)
        -- Deprecated by Sentry, kept as a fallback for old self-hosted servers.
        obj.store_uri = string.format("%sapi/%s/store/", obj.path, obj.project_id)

        return obj
    end

    return nil, "failed to parse DSN string"
end

--- Parses `config.dsn` into `data.dsn` and picks the endpoint for `config.transport`.
--- Asserts on an invalid DSN.
function M.init()
    local dsn, err = M.parse_dsn(data.config.dsn)
    assert(dsn ~= nil, "Invalid DSN url: " .. tostring(err))

    if data.config.transport == const.TRANSPORT_ENVELOPE then
        dsn.request_uri = dsn.envelope_uri
    else
        dsn.request_uri = dsn.store_uri
    end
    dsn.server = dsn.base_url .. dsn.request_uri
    data.dsn = dsn
end

--- Generates a callback function for handling Sentry API responses.
---@param event_id string The id of the sent event, used when the response body has none
---@param on_done fun(id: string|nil, err_str: string|nil, status: number|nil) Called with (id, nil, status) on success or (nil, err_str, status) on failure
---@return function callback The http.request callback
function M.request_callback(event_id, on_done)
    return function(self, id, resp)
        local status = resp and resp.status
        rate_limit.apply_headers(status, resp and resp.headers)

        if status == 200 then
            -- The envelope endpoint may answer without a body: the event is accepted either way.
            local ok, retval = pcall(json.decode, resp.response)
            if ok and type(retval) == "table" and type(retval.id) == "string" then
                on_done(retval.id, nil, status)
            else
                on_done(event_id, nil, status)
            end
            return
        end

        local message
        if status == 413 then
            message = "Event too large"
        elseif status == 429 then
            message = "Rate limited by server"
        else
            message = "Response status " .. tostring(status)
        end

        log.debug("Request failed: " .. message .. ", response: " .. tostring(resp and resp.response))
        on_done(nil, message, status)
    end
end

--- Deflates the request body when `config.compress_requests` is on and zlib is available.
---@param post_data string
---@param headers table Request headers; gets Content-Encoding when compressed
---@return string post_data The body to send
function M.compress_post_data(post_data, headers)
    if not data.config.compress_requests then
        return post_data
    end

    if type(zlib) ~= "table" or type(zlib.deflate) ~= "function" then
        log.debug("Request compression unavailable: zlib.deflate is missing")
        return post_data
    end

    local ok, compressed_data = pcall(zlib.deflate, post_data)
    if not ok then
        log.debug("Request compression failed: " .. tostring(compressed_data))
        return post_data
    end
    if type(compressed_data) ~= "string" then
        log.debug("Request compression failed: zlib.deflate returned " .. type(compressed_data))
        return post_data
    end

    headers["Content-Encoding"] = "deflate"
    if log.is_debug() then
        log.print(string.format(
            "Compressed request payload: %d -> %d bytes",
            string.len(post_data),
            string.len(compressed_data)
        ))
    end
    return compressed_data
end

--- Wraps an event payload in a Sentry envelope.
--- https://develop.sentry.dev/sdk/data-model/envelopes/
---@param event_id string The event id
---@param json_str string The JSON-encoded event
---@return string envelope The envelope body
function M.build_envelope(event_id, json_str)
    local envelope_header = json.encode({
        event_id = event_id,
        sent_at = os.date("!%Y-%m-%dT%H:%M:%SZ"),
        sdk = {
            name = const.SDK_NAME,
            version = const.VERSION
        }
    })
    local item_header = json.encode({
        type = "event",
        length = string.len(json_str)
    })
    return envelope_header .. "\n" .. item_header .. "\n" .. json_str .. "\n"
end

--- Sends the JSON-encoded event data to the Sentry server.
---@param event_id string The id of the event being sent
---@param json_str string The JSON-encoded event data to send
---@param callback fun(id: string|nil, err_str: string|nil, status: number|nil) Called with (id, nil, status) on success or (nil, err_str, status) on failure
function M.send(event_id, json_str, callback)
    local config = data.config
    local dsn = data.dsn
    local url = dsn.server .. "?sentry_version=7&sentry_key=" .. dsn.public_key .. "&sentry_client=" .. const.SENTRY_CLIENT
    local method = "POST"
    local headers = {}
    local post_data
    if config.transport == const.TRANSPORT_ENVELOPE then
        headers["Content-Type"] = "application/x-sentry-envelope"
        post_data = M.build_envelope(event_id, json_str)
    else
        headers["Content-Type"] = "application/json"
        post_data = json_str
    end
    if not html5 then
        headers["User-Agent"] = const.USER_AGENT
    end
    local options = {
        timeout = config.send_timeout
    }

    if log.is_debug() and config.transport == const.TRANSPORT_ENVELOPE then
        log.print("Envelope headers " .. string.sub(post_data, 1, string.len(post_data) - string.len(json_str) - 1))
    end

    local cb_handler = M.request_callback(event_id, callback)
    if config.dry_run then
        log.debug("Sending http request (dry run) to " .. url)
        cb_handler(dsn, "(dry run)", { response = json.encode({ id = "(dry run)" }), status = 200 })
    else
        post_data = M.compress_post_data(post_data, headers)
        log.debug("Sending event to " .. url)
        http.request(url, method, cb_handler, headers, post_data, options)
    end
end

return M
