--- Sanitizing and merging of event tags and extra data.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/
local const = require("sentinel.sentry.const")
local utils = require("sentinel.sentry.utils")

local M     = {}

--- Makes a value safe for `event.extra`: keeps JSON types and nested tables, converts the rest to strings.
--- Tables that are not plain arrays get string keys, so mixed tables still encode.
---@param value any
---@param depth number Current nesting depth, starting at 1
---@return any
function M.sanitize_extra(value, depth)
    local value_type = type(value)
    if value_type == "string" or value_type == "number" or value_type == "boolean" then
        return value
    end
    if value_type ~= "table" then
        return tostring(value)
    end
    if depth >= const.MAX_EXTRA_DEPTH then
        return "[max depth]"
    end

    local result = {}
    local keep_keys = utils.is_sequence(value)
    for key, item in pairs(value) do
        result[keep_keys and key or tostring(key)] = M.sanitize_extra(item, depth + 1)
    end
    return result
end

--- Merges `src` into `event.extra`, keeping nested tables.
---@param dest table The destination table to merge into
---@param src table|nil The source table to merge from
function M.merge_extra(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        dest[tostring(key)] = M.sanitize_extra(value, 1)
    end
end

--- Makes a tag key or value single-line and at most `MAX_TAG_LENGTH` characters.
---@param value any
---@return string
function M.sanitize_tag_text(value)
    local text = (string.gsub(tostring(value), "[\r\n]+", " "))
    if string.len(text) > const.MAX_TAG_LENGTH then
        text = string.sub(text, 1, const.MAX_TAG_LENGTH)
    end
    return text
end

--- Sets a sanitized tag unless the value is nil or empty.
---@param tags table
---@param key any
---@param value any
function M.set_tag_field(tags, key, value)
    if value == nil then
        return
    end

    local text = M.sanitize_tag_text(value)
    if text == "" then
        return
    end

    tags[M.sanitize_tag_text(key)] = text
end

--- Merges `src` into `event.tags` through `set_tag_field`.
---@param dest table The destination table to merge into
---@param src table|nil The source table to merge from
function M.merge_tags(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        M.set_tag_field(dest, key, value)
    end
end

--- Encodes a value as JSON for `event.extra`, cut at `limit` characters.
---@param value any
---@param limit number
---@return string
function M.encode_extra(value, limit)
    local ok, encoded = pcall(json.encode, value)
    if ok then
        return utils.trim_text(encoded, limit)
    end

    return utils.trim_text("encode failed: " .. tostring(encoded), limit)
end

return M
