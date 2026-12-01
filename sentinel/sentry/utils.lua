--- Generic helpers with no Sentry knowledge.
local const = require("sentinel.sentry.const")

local M = {}

--- Calls `fn` in protected mode.
---@param fn function|nil
---@param ... any Arguments for `fn`
---@return any value The first return value, or nil on failure
---@return any|nil err The error, or "function unavailable" when `fn` is not a function
function M.safe_call(fn, ...)
    if type(fn) ~= "function" then
        return nil, "function unavailable"
    end

    local ok, value = pcall(fn, ...)
    if ok then
        return value, nil
    end

    return nil, value
end

--- Converts a value to text and cuts it at `limit` characters.
---@param value any
---@param limit number
---@return string|nil text nil when `value` is nil
function M.trim_text(value, limit)
    if value == nil then
        return nil
    end

    local text = tostring(value)
    if string.len(text) <= limit then
        return text
    end

    return string.sub(text, 1, limit) .. "...(truncated)"
end

--- Returns true when a table is a plain 1..n array, which JSON can encode as a list.
---@param value table
---@return boolean
function M.is_sequence(value)
    local count = 0
    for _ in pairs(value) do
        count = count + 1
    end
    return count == #value
end

--- Returns a one-level copy of a table, or an empty table for nil.
---@param value table|nil
---@return table
function M.shallow_copy(value)
    local copied = {}
    if not value then
        return copied
    end

    for key, item in pairs(value) do
        copied[key] = item
    end
    return copied
end

--- Returns a deep copy of a table. Other values are returned as they are.
---@param value any
---@return any
function M.copy_table(value)
    if type(value) ~= "table" then
        return value
    end

    local copied = {}
    for key, item in pairs(value) do
        copied[key] = M.copy_table(item)
    end
    return copied
end

--- Copies the keys of `src` into `dest`. Does nothing when `src` is not a table.
---@param dest table
---@param src table|nil
function M.copy_kv(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        dest[key] = value
    end
end

--- Sets `dest[key]` unless the value is nil or an empty string.
---@param dest table
---@param key string
---@param value any
function M.set_present_field(dest, key, value)
    if value == nil then
        return
    end
    if type(value) == "string" and value == "" then
        return
    end

    dest[key] = value
end

--- Returns the length of an array, or 0 for a non-table.
---@param value any
---@return number
function M.count_items(value)
    if type(value) ~= "table" then
        return 0
    end

    return #value
end

--- Keeps only ASCII letters, digits, "_" and "-". Defold creates save folders
--- with the ANSI file API on Windows, so a UTF-8 name such as "Çağrı" would
--- become a garbled folder name.
---@param value any
---@return string
function M.make_folder_safe(value)
    return (string.gsub(tostring(value or ""), "[^%w_%-]", ""))
end

--- Returns a global table by name, or nil when it is missing or not a table.
--- Native extensions and optional engine modules register themselves as globals.
---@param name string
---@return table|nil
function M.get_global_table(name)
    local value = rawget(_G, name)
    if type(value) ~= "table" then
        return nil
    end
    return value
end

--- Formats an address as lowercase "0x..." hex. Accepts a number or a hex string.
--- Numbers above 32 bits are formatted in two halves, see `const.UINT32`.
---@param value any
---@return string|nil
function M.normalize_hex_address(value)
    if type(value) == "number" then
        if value >= const.UINT32 then
            local high = math.floor(value / const.UINT32)
            return string.format("0x%x%08x", high, value - high * const.UINT32)
        end
        return string.format("0x%x", value)
    end

    if type(value) ~= "string" then
        return nil
    end

    local hex = string.match(value, "0[xX]([0-9a-fA-F]+)")
    if not hex then
        hex = string.match(value, "^%s*([0-9a-fA-F]+)%s*$")
    end

    if not hex then
        return nil
    end

    return "0x" .. string.lower(hex)
end

--- Parses an address into a number. Hex strings above 32 bits are parsed in two halves, see `const.UINT32`.
---@param value any
---@return number|nil
function M.parse_hex_address(value)
    if type(value) == "number" then
        return value
    end

    local normalized = M.normalize_hex_address(value)
    if not normalized then
        return nil
    end

    local hex = string.gsub(string.sub(normalized, 3), "^0+(%x)", "%1")
    if #hex > 8 then
        return tonumber(string.sub(hex, 1, -9), 16) * const.UINT32 + tonumber(string.sub(hex, -8), 16)
    end
    return tonumber(hex, 16)
end

return M
