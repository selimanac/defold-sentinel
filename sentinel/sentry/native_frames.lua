--- Native crash stack frames and fingerprints, from a crash dump's backtrace and modules.
local const = require("sentinel.sentry.const")
local utils = require("sentinel.sentry.utils")

local M     = {}

---@param module table|nil
---@return string|nil
function M.get_module_name(module)
    if type(module) ~= "table" then
        return nil
    end

    return module.name or module.module or module.path or module.filename
end

---@param module table|nil
---@return string|number|nil
function M.get_module_address(module)
    if type(module) ~= "table" then
        return nil
    end

    return module.address or module.image_addr or module.base_address
end

--- Finds the module that contains an address: the one with the highest base at or below it.
---@param modules table[]|nil
---@param address number|nil
---@return table|nil module
---@return number|nil base
function M.find_crash_module(modules, address)
    if type(modules) ~= "table" or type(address) ~= "number" then
        return nil, nil
    end

    local best_module = nil
    local best_base = nil
    for i = 1, #modules do
        local base = utils.parse_hex_address(M.get_module_address(modules[i]))
        if base and base <= address and (not best_base or base > best_base) then
            best_module = modules[i]
            best_base = base
        end
    end

    return best_module, best_base
end

--- Returns the file name of a module path ("C:\Game\game.exe" -> "game.exe").
---@param module_name any
---@return string
function M.get_module_basename(module_name)
    return string.match(tostring(module_name), "([^/\\]+)[/\\]*$") or tostring(module_name)
end

--- Returns a stable "module+offset" key for a native frame, or the address.
--- The key has no install path, so the same crash groups together wherever the
--- game is installed. The engine truncates module paths (63 characters on
--- Windows), which can cut the executable's own file name, so the first
--- module (the executable on Windows) is always called "app" in the fingerprint.
---@param address string|number The frame address
---@param modules table[]|nil The crash modules
---@param for_fingerprint boolean|nil Use "app" for the executable
---@return string|nil
function M.make_frame_key(address, modules, for_fingerprint)
    local normalized = utils.normalize_hex_address(address)
    if not normalized then
        return nil
    end

    local number_address = utils.parse_hex_address(address)
    local module, module_base = M.find_crash_module(modules, number_address)
    local module_name = M.get_module_name(module)
    if module_name and module_base and number_address then
        local offset = number_address - module_base
        if offset >= 0 then
            local name = M.get_module_basename(module_name)
            if for_fingerprint and type(modules) == "table" and module == modules[1] then
                name = "app"
            end
            return name .. "+" .. utils.normalize_hex_address(offset)
        end
    end

    return normalized
end

--- Builds Sentry frames from a native backtrace, oldest first.
---@param backtrace table|nil Addresses, newest first
---@param modules table[]|nil
---@return table[]|nil frames
function M.build_frames(backtrace, modules)
    if type(backtrace) ~= "table" then
        return nil
    end

    local frames = {}
    for i = #backtrace, 1, -1 do
        local instruction_addr = utils.normalize_hex_address(backtrace[i])
        if instruction_addr then
            local number_address = utils.parse_hex_address(backtrace[i])
            local module, module_base = M.find_crash_module(modules, number_address)
            local module_name = M.get_module_name(module)
            local frame = {
                instruction_addr = instruction_addr,
                ["function"] = M.make_frame_key(backtrace[i], modules) or instruction_addr,
                in_app = false
            }

            if module_name then
                frame.module = tostring(module_name)
                frame.package = tostring(module_name)
                frame.filename = tostring(module_name)
            end
            if module_base then
                frame.image_addr = utils.normalize_hex_address(module_base)
                frame.addr_mode = "abs"
            end

            table.insert(frames, frame)
        end
    end

    if #frames == 0 then
        return nil
    end

    return frames
end

--- Builds a fingerprint from the signal and the top frames.
---@param signum number|nil
---@param backtrace table|nil
---@param modules table[]|nil
---@return string[]
function M.build_fingerprint(signum, backtrace, modules)
    -- No release or environment: the same crash must stay one issue across releases.
    local fingerprint = {
        "native",
        tostring(signum or "")
    }

    if type(backtrace) == "table" then
        local added = 0
        for i = 1, #backtrace do
            local key = M.make_frame_key(backtrace[i], modules, true)
            if key then
                table.insert(fingerprint, key)
                added = added + 1
                if added >= const.CRASH_FINGERPRINT_FRAME_LIMIT then
                    break
                end
            end
        end
    end

    return fingerprint
end

return M
