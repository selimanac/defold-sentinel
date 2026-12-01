--
-- Sentinel: Sentry.io for Defold.
-- *******************************
--
-- The latest version available at: https://github.com/indiesoftby/defold-sentinel
-- SDK Development Documentation: https://develop.sentry.dev/sdk/overview/
--

local M                              = {}

local LOG_PREFIX                     = "SENTINEL: "
local LOGGER_NAME                    = "sentinel"
local VERSION                        = "1.4.0"
local USER_AGENT                     = "sentinel-sentry/" .. VERSION
local SDK_NAME                       = "sentinel.defold"
local SENTRY_CLIENT                  = SDK_NAME .. "/" .. VERSION

-- https://develop.sentry.dev/sdk/expected-features/rate-limiting/
local DEFAULT_RATE_LIMIT_SECONDS     = 60
local RATE_LIMIT_CATEGORIES          = { error = true, default = true }

local APP_PATH                       = sys.get_application_path()
local ENGINE_INFO                    = sys.get_engine_info()
local SYS_INFO                       = sys.get_sys_info({ ignore_secure = true })

local DEFAULT_CRASH_EXTRA_TEXT_LIMIT = 8192
local DEFAULT_CRASH_USER_FIELD_SIZE  = 255
local DEFAULT_CRASH_USER_FIELD_MAX   = 32
local DEFAULT_GPU_EXTENSIONS_LIMIT   = 128
local CRASH_FINGERPRINT_FRAME_LIMIT  = 6
local DEFAULT_MAX_BREADCRUMBS        = 100
local DEFAULT_MAX_EVENTS_PER_PERIOD  = 10
local DEFAULT_THROTTLE_PERIOD        = 300 -- seconds

-- Offline cache: events that can't be sent are saved and resent until the server gives a final answer.
-- sys.save output is limited to 512 KB, so the cached JSON stays below OUTBOX_MAX_BYTES.
local DEFAULT_MAX_CACHED_EVENTS      = 30
local DEFAULT_CACHE_MAX_AGE          = 30 * 24 * 60 * 60 -- seconds
local OUTBOX_FILE                    = "sentinel_outbox"
local OUTBOX_VERSION                 = 1
local OUTBOX_MAX_BYTES               = 400 * 1024
local OUTBOX_TICK                    = 1   -- seconds; each tick resends at most one cached event
local RETRY_BACKOFF_MIN              = 30  -- seconds
local RETRY_BACKOFF_MAX              = 300 -- seconds

-- https://develop.sentry.dev/sdk/data-model/event-payloads/
local MAX_MESSAGE_LENGTH             = 8192
local MAX_TAG_LENGTH                 = 200
local MAX_EXTRA_DEPTH                = 8
local UUID_VARIANT_CHARS             = { "8", "9", "a", "b" }

-- Contexts derived from ENGINE_INFO/SYS_INFO never change for the life of the process, so they're computed once here instead of on every event.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/contexts/
local STATIC_CONTEXTS                = {}
do
    -- On HTML5 the server derives the OS and browser from the request's User-Agent.
    if not html5 then
        STATIC_CONTEXTS.os = {
            name = SYS_INFO.system_name,
            version = SYS_INFO.system_version
        }
    end

    -- Desktop platforms report device_model and manufacturer as empty strings.
    local device_model = SYS_INFO.device_model ~= "" and SYS_INFO.device_model or nil
    STATIC_CONTEXTS.device = {
        name = device_model or SYS_INFO.system_name,
        model = device_model,
        manufacturer = SYS_INFO.manufacturer ~= "" and SYS_INFO.manufacturer or nil
    }

    STATIC_CONTEXTS.app = {
        app_name = sys.get_config_string("project.title", ""),
        app_version = sys.get_config_string("project.version", "")
    }

    STATIC_CONTEXTS.runtime = {
        name = "Defold",
        version = ENGINE_INFO.version,
        build = ENGINE_INFO.version_sha1
    }

    local locale = SYS_INFO.language
    if SYS_INFO.territory ~= "" then
        locale = locale .. "-" .. SYS_INFO.territory
    end
    STATIC_CONTEXTS.culture = {
        locale = locale
    }
end
-- Counter and per-process salt that keep event ids unique without touching the game's math.randomseed.
local event_id_counter               = 0
local EVENT_ID_SALT                  = tostring({}) .. tostring(os.time()) .. tostring(os.clock()) .. tostring(socket.gettime())

local state = {
    initialized             = false,
    previous_crash_checked  = false,
    previous_crash_found    = false,
    previous_crash_reported = false,
    previous_crash_skipped  = false,
    last_status             = "Not initialized",
    last_status_success     = false,
    last_event_id           = nil,
    last_error              = nil,
    cached_events           = 0
}

--- Generates a unique event ID suitable for use in Sentry.
-- Hashes the time, a per-process salt (includes a table address, which differs between runs) and a counter,
-- then sets the UUID4 version and variant nibbles.
-- @treturn string 32 lowercase hex characters
local function generate_event_id()
    event_id_counter = event_id_counter + 1
    local seed = EVENT_ID_SALT .. "|" .. tostring(socket.gettime()) .. "|" .. tostring(os.clock()) .. "|" .. tostring(event_id_counter) .. "|" .. tostring(math.random())

    local h = hash_to_hex(hash(seed))
    while string.len(h) < 32 do
        h = h .. hash_to_hex(hash(h .. "|" .. seed))
    end
    h = string.lower(h)

    local variant = UUID_VARIANT_CHARS[(tonumber(string.sub(h, 17, 17), 16) % 4) + 1]
    return string.sub(h, 1, 12) .. "4" .. string.sub(h, 14, 16) .. variant .. string.sub(h, 18, 32)
end

--- Logs a message via `print`. If running in HTML5 and not in debug mode, it uses `console.log`.
-- @tparam any v The value to be logged.
local function log_print(v)
    if html5 and not ENGINE_INFO.is_debug then
        html5.run("console.log(" .. json.encode(LOG_PREFIX .. tostring(v)) .. ")")
    else
        print(LOG_PREFIX .. tostring(v))
    end
end

local function set_status(text, success)
    state.last_status = text
    state.last_status_success = success
    if success then
        state.last_error = nil
    else
        state.last_error = text
    end
end

local function safe_call(fn, ...)
    if type(fn) ~= "function" then
        return nil, "function unavailable"
    end

    local ok, value = pcall(fn, ...)
    if ok then
        return value, nil
    end

    return nil, value
end

local function trim_text(value, limit)
    if value == nil then
        return nil
    end

    local text = tostring(value)
    if string.len(text) <= limit then
        return text
    end

    return string.sub(text, 1, limit) .. "...(truncated)"
end

local function get_crash_extra_text_limit()
    if type(M.config) == "table" and type(M.config.crash_extra_text_limit) == "number" then
        return M.config.crash_extra_text_limit
    end

    return DEFAULT_CRASH_EXTRA_TEXT_LIMIT
end

local function get_crash_user_field_size()
    if type(crash) == "table" and type(crash.USERFIELD_SIZE) == "number" then
        return crash.USERFIELD_SIZE
    end

    return DEFAULT_CRASH_USER_FIELD_SIZE
end

local function get_crash_user_field_max()
    if type(crash) == "table" and type(crash.USERFIELD_MAX) == "number" then
        return crash.USERFIELD_MAX
    end

    return DEFAULT_CRASH_USER_FIELD_MAX
end

--- The crash user field Sentinel reserves for `crash_app_id`: the last one.
-- Defold games can share one crash dump file per user (on Windows
-- `%APPDATA%\Defold\_crash`), so each dump is marked with the app that wrote it.
local function get_crash_app_id_field()
    return get_crash_user_field_max() - 1
end

local function make_default_release()
    local title = sys.get_config_string("project.title", "")
    local version = sys.get_config_string("project.version", "")

    if title ~= "" and version ~= "" then
        return title .. "@" .. version
    end

    if title ~= "" then
        return title
    end

    if version ~= "" then
        return version
    end

    return nil
end

local function encode_extra(value)
    local ok, encoded = pcall(json.encode, value)
    if ok then
        return trim_text(encoded, get_crash_extra_text_limit())
    end

    return trim_text("encode failed: " .. tostring(encoded), get_crash_extra_text_limit())
end

local function wrap_capture_callback(callback)
    return function(id, err)
        if err then
            set_status("Sentry send failed: " .. tostring(err), false)
        else
            state.last_event_id = id
            set_status("Sentry event sent: " .. tostring(id), true)
        end

        if callback then
            local ok, callback_err = pcall(callback, id, err)
            if not ok then
                if type(M.config) == "table" and M.config.debug then
                    log_print("Capture callback error " .. tostring(callback_err))
                end
                set_status("Sentry callback failed: " .. tostring(callback_err), false)
            end
        end
    end
end

--- Returns true when a table is a plain 1..n array, which JSON can encode as a list.
-- @tparam table value
-- @treturn boolean
local function is_sequence(value)
    local count = 0
    for _ in pairs(value) do
        count = count + 1
    end
    return count == #value
end

--- Makes a value safe for `event.extra`: keeps JSON types and nested tables, converts the rest to strings.
-- Tables that are not plain arrays get string keys, so mixed tables still encode.
-- @tparam any value
-- @tparam number depth Current nesting depth, starting at 1
-- @treturn any
local function sanitize_extra(value, depth)
    local value_type = type(value)
    if value_type == "string" or value_type == "number" or value_type == "boolean" then
        return value
    end
    if value_type ~= "table" then
        return tostring(value)
    end
    if depth >= MAX_EXTRA_DEPTH then
        return "[max depth]"
    end

    local result = {}
    local keep_keys = is_sequence(value)
    for key, item in pairs(value) do
        result[keep_keys and key or tostring(key)] = sanitize_extra(item, depth + 1)
    end
    return result
end

--- Merges `src` into `event.extra`, keeping nested tables.
-- @tparam table dest The destination table to merge into.
-- @tparam table|nil src The source table to merge from.
local function merge_extra(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        dest[tostring(key)] = sanitize_extra(value, 1)
    end
end

local function clone_event(event)
    local cloned = {}
    if not event then
        return cloned
    end

    for key, value in pairs(event) do
        cloned[key] = value
    end
    return cloned
end

local function copy_kv(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        dest[key] = value
    end
end

local function apply_event_overrides(event, overrides)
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
    copy_kv(event.tags, overrides.tags)
    copy_kv(event.extra, overrides.extra)
end

local function copy_table(value)
    if type(value) ~= "table" then
        return value
    end

    local copied = {}
    for key, item in pairs(value) do
        copied[key] = copy_table(item)
    end
    return copied
end

local function set_present_field(dest, key, value)
    if value == nil then
        return
    end
    if type(value) == "string" and value == "" then
        return
    end

    dest[key] = value
end

--- Makes a tag key or value single-line and at most 200 characters.
-- @tparam any value
-- @treturn string
local function sanitize_tag_text(value)
    local text = (string.gsub(tostring(value), "[\r\n]+", " "))
    if string.len(text) > MAX_TAG_LENGTH then
        text = string.sub(text, 1, MAX_TAG_LENGTH)
    end
    return text
end

local function set_tag_field(tags, key, value)
    if value == nil then
        return
    end

    local text = sanitize_tag_text(value)
    if text == "" then
        return
    end

    tags[sanitize_tag_text(key)] = text
end

--- Merges `src` into `event.tags` through `set_tag_field`.
-- @tparam table dest The destination table to merge into.
-- @tparam table|nil src The source table to merge from.
local function merge_tags(dest, src)
    if type(src) ~= "table" then
        return
    end

    for key, value in pairs(src) do
        set_tag_field(dest, key, value)
    end
end

local function get_gpu_extensions_limit()
    if type(M.config) == "table" and type(M.config.gpu_extensions_limit) == "number" then
        return math.max(0, math.floor(M.config.gpu_extensions_limit))
    end

    return DEFAULT_GPU_EXTENSIONS_LIMIT
end

local function adapter_family_to_api_type(family)
    if family == "opengl" then
        return "OpenGL"
    end
    if family == "opengles" then
        return "OpenGL ES"
    end
    if family == "vulkan" then
        return "Vulkan"
    end
    if family == "directx" then
        return "DirectX 12"
    end
    if family == "metal" then
        return "Metal"
    end
    if family == "webgpu" then
        return "WebGPU"
    end

    return nil
end

local function make_adapter_version(adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    local major = adapter_info.version_major
    local minor = adapter_info.version_minor
    if type(major) == "number" and type(minor) == "number" then
        return tostring(major) .. "." .. tostring(minor)
    end

    return nil
end

local function has_feature(features, feature_id)
    if type(features) ~= "table" or feature_id == nil then
        return nil
    end

    for i = 1, #features do
        if features[i] == feature_id then
            return true
        end
    end

    return false
end

local function copy_defold_graphics_info(adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    local info = {}
    set_present_field(info, "family", adapter_info.family)
    set_present_field(info, "version_major", adapter_info.version_major)
    set_present_field(info, "version_minor", adapter_info.version_minor)

    if type(adapter_info.limits) == "table" then
        info.limits = copy_table(adapter_info.limits)
    end
    if type(adapter_info.features) == "table" then
        info.features = copy_table(adapter_info.features)
    end

    local extensions = adapter_info.extensions
    local extensions_count = type(extensions) == "table" and #extensions or 0
    local limit = get_gpu_extensions_limit()
    info.extensions_count = extensions_count
    info.extensions_truncated = extensions_count > limit

    if extensions_count > 0 and limit > 0 then
        info.extensions = {}
        for i = 1, math.min(extensions_count, limit) do
            info.extensions[i] = extensions[i]
        end
    end

    return next(info) and info or nil
end

local function collect_defold_graphics_info()
    local graphics_module = rawget(_G, "graphics")
    if type(graphics_module) ~= "table" then
        return nil
    end

    local adapter_info = safe_call(graphics_module.get_adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    return adapter_info
end

local function collect_native_gpu_info()
    local native_module = rawget(_G, "sentinel_native")
    if type(native_module) ~= "table" then
        return nil
    end

    local gpu_info = safe_call(native_module.get_gpu_info)
    if type(gpu_info) ~= "table" then
        return nil
    end

    return gpu_info
end

local function collect_native_device_info()
    local native_module = rawget(_G, "sentinel_native")
    if type(native_module) ~= "table" then
        return nil
    end

    local device_info = safe_call(native_module.get_device_info)
    if type(device_info) ~= "table" then
        return nil
    end

    return device_info
end

--- Starts or stops recording engine warnings and errors as breadcrumbs (`config.log_breadcrumbs`).
-- Release builds raise the engine log level to warnings, so print() and info lines stay as cheap as without a listener.
local function log_capture_init()
    local native_module = rawget(_G, "sentinel_native")
    M.log_capture = false
    if type(native_module) ~= "table" then
        if M.config.log_breadcrumbs and M.config.debug then
            log_print("Log breadcrumbs unavailable: sentinel_native is missing")
        end
        return
    end

    if M.config.log_breadcrumbs then
        M.log_capture = safe_call(native_module.start_log_capture, not ENGINE_INFO.is_debug) == true
    else
        -- A capture started before sys.reboot may still be registered.
        safe_call(native_module.stop_log_capture)
    end
end

local function by_timestamp(a, b)
    return (tonumber(a.timestamp) or 0) < (tonumber(b.timestamp) or 0)
end

--- Returns the breadcrumbs for an event: the manual ones, plus the captured engine log lines when enabled.
-- @tparam table opts The capture options (`err` or `msg` table)
-- @treturn table Breadcrumbs, oldest first, at most `max_breadcrumbs`. Shares entries with `M.breadcrumbs`
local function collect_breadcrumbs(opts)
    -- The previous native crash belongs to another session; the log buffer holds this one.
    if not M.log_capture or opts.previous_crash == true then
        return M.breadcrumbs
    end

    local log_breadcrumbs = safe_call(rawget(_G, "sentinel_native").get_log_breadcrumbs)
    if type(log_breadcrumbs) ~= "table" or #log_breadcrumbs == 0 then
        return M.breadcrumbs
    end

    for i = 1, #M.breadcrumbs do
        log_breadcrumbs[#log_breadcrumbs + 1] = M.breadcrumbs[i]
    end
    table.sort(log_breadcrumbs, by_timestamp)

    local overflow = #log_breadcrumbs - M.config.max_breadcrumbs
    if overflow <= 0 then
        return log_breadcrumbs
    end
    local trimmed = {}
    for i = overflow + 1, #log_breadcrumbs do
        trimmed[#trimmed + 1] = log_breadcrumbs[i]
    end
    return trimmed
end

local function make_device_context(native_info, include_free_memory)
    if type(native_info) ~= "table" then
        return nil
    end

    local context = {}
    set_present_field(context, "arch", native_info.arch)
    set_present_field(context, "memory_size", native_info.memory_size)
    set_present_field(context, "processor_count", native_info.processor_count)
    set_present_field(context, "cpu_description", native_info.cpu_description)
    set_present_field(context, "processor_frequency", native_info.processor_frequency)
    if include_free_memory ~= false then
        set_present_field(context, "free_memory", native_info.free_memory)
    end

    return next(context) and context or nil
end

local function collect_device_info()
    if type(M.config) == "table" and M.config.collect_device_info == false then
        return nil
    end

    return make_device_context(collect_native_device_info(), false)
end

local function refresh_device_free_memory()
    if type(M.config) == "table" and M.config.collect_device_info == false then
        return nil
    end

    local native_info = collect_native_device_info()
    if type(native_info) ~= "table" then
        return nil
    end

    return native_info.free_memory
end

local function make_gpu_context(adapter_info, native_info)
    local context = {}
    native_info = type(native_info) == "table" and native_info or {}

    set_present_field(context, "name", native_info.name or native_info.renderer)
    set_present_field(context, "vendor_name", native_info.vendor_name)
    set_present_field(context, "vendor_id", native_info.vendor_id)
    set_present_field(context, "id", native_info.id or native_info.device_id)
    set_present_field(context, "device_id", native_info.device_id)
    set_present_field(context, "version", native_info.version or make_adapter_version(adapter_info))
    set_present_field(context, "driver_version", native_info.driver_version)
    set_present_field(context, "api_type", native_info.api_type or adapter_family_to_api_type(adapter_info and adapter_info.family))
    set_present_field(context, "memory_size", native_info.memory_size)
    set_present_field(context, "graphics_shader_level", native_info.graphics_shader_level)

    if type(adapter_info) == "table" then
        if type(adapter_info.limits) == "table" then
            set_present_field(context, "max_texture_size", adapter_info.limits.max_texture_size_2d)
        end

        local graphics_module = rawget(_G, "graphics")
        local features = adapter_info.features
        local compute_id = type(graphics_module) == "table" and graphics_module.CONTEXT_FEATURE_COMPUTE_SHADER or nil
        local instancing_id = type(graphics_module) == "table" and graphics_module.CONTEXT_FEATURE_INSTANCING or nil
        set_present_field(context, "supports_compute_shaders", has_feature(features, compute_id))
        set_present_field(context, "supports_draw_call_instancing", has_feature(features, instancing_id))
    end

    return next(context) and context or nil
end

local function collect_gpu_info()
    if type(M.config) == "table" and M.config.collect_gpu_info == false then
        return nil
    end

    local adapter_info = collect_defold_graphics_info()
    local native_info = collect_native_gpu_info()
    local gpu_context = make_gpu_context(adapter_info, native_info)
    local defold_graphics = copy_defold_graphics_info(adapter_info)

    if not gpu_context and not defold_graphics then
        return nil
    end

    return {
        context = gpu_context,
        defold_graphics = defold_graphics
    }
end

local function apply_device_info(event)
    local device_context = copy_table(STATIC_CONTEXTS.device)
    if type(M.device_info) == "table" then
        copy_kv(device_context, M.device_info)
        set_present_field(device_context, "free_memory", refresh_device_free_memory())
    end

    event.contexts.device = device_context
end

local function apply_gpu_info(event)
    local gpu_info = M.gpu_info
    if type(gpu_info) ~= "table" then
        return
    end

    if type(gpu_info.context) == "table" and next(gpu_info.context) ~= nil then
        event.contexts = event.contexts or {}
        event.contexts.gpu = copy_table(gpu_info.context)

        set_tag_field(event.tags, "gpu.api_type", gpu_info.context.api_type)
        set_tag_field(event.tags, "gpu.vendor_name", gpu_info.context.vendor_name)
        set_tag_field(event.tags, "gpu.vendor_id", gpu_info.context.vendor_id)
    end

    if type(gpu_info.defold_graphics) == "table" and next(gpu_info.defold_graphics) ~= nil then
        event.extra = event.extra or {}
        event.extra.defold_graphics = copy_table(gpu_info.defold_graphics)
    end
end

local function get_crash_sys_fields()
    if type(crash) ~= "table" then
        return {}
    end

    return {
        { key = "android_build_fingerprint", field = crash.SYSFIELD_ANDROID_BUILD_FINGERPRINT },
        { key = "device_language",           field = crash.SYSFIELD_DEVICE_LANGUAGE },
        { key = "device_model",              field = crash.SYSFIELD_DEVICE_MODEL },
        { key = "engine_hash",               field = crash.SYSFIELD_ENGINE_HASH },
        { key = "engine_version",            field = crash.SYSFIELD_ENGINE_VERSION },
        { key = "language",                  field = crash.SYSFIELD_LANGUAGE },
        { key = "manufacturer",              field = crash.SYSFIELD_MANUFACTURER },
        { key = "system_name",               field = crash.SYSFIELD_SYSTEM_NAME },
        { key = "system_version",            field = crash.SYSFIELD_SYSTEM_VERSION },
        { key = "territory",                 field = crash.SYSFIELD_TERRITORY }
    }
end

local function collect_crash_sys_fields(handle)
    local fields = {}
    local sys_fields = get_crash_sys_fields()

    for i = 1, #sys_fields do
        local item = sys_fields[i]
        local value = safe_call(crash.get_sys_field, handle, item.field)
        if value ~= nil and value ~= "" then
            fields[item.key] = value
        end
    end

    return fields
end

local function collect_crash_user_fields(handle)
    local fields = {}
    local max = get_crash_user_field_max()

    for i = 0, max - 1 do
        local value = safe_call(crash.get_user_field, handle, i)
        if value ~= nil and value ~= "" then
            fields[tostring(i)] = value
        end
    end

    return fields
end

local function count_items(value)
    if type(value) ~= "table" then
        return 0
    end

    return #value
end

-- Addresses are 64-bit, but `tonumber(s, 16)` and `string.format("%x")` go
-- through C `unsigned long`, which is 32-bit on Windows: 0x7ff624630000 would
-- become 0xffffffff. Both helpers below split the value into 32-bit halves.
-- 48-bit user-space addresses fit exactly in a Lua number.
local UINT32 = 4294967296

local function normalize_hex_address(value)
    if type(value) == "number" then
        if value >= UINT32 then
            local high = math.floor(value / UINT32)
            return string.format("0x%x%08x", high, value - high * UINT32)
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

local function parse_hex_address(value)
    if type(value) == "number" then
        return value
    end

    local normalized = normalize_hex_address(value)
    if not normalized then
        return nil
    end

    local hex = string.gsub(string.sub(normalized, 3), "^0+(%x)", "%1")
    if #hex > 8 then
        return tonumber(string.sub(hex, 1, -9), 16) * UINT32 + tonumber(string.sub(hex, -8), 16)
    end
    return tonumber(hex, 16)
end

local function get_module_name(module)
    if type(module) ~= "table" then
        return nil
    end

    return module.name or module.module or module.path or module.filename
end

local function get_module_address(module)
    if type(module) ~= "table" then
        return nil
    end

    return module.address or module.image_addr or module.base_address
end

local function find_crash_module(modules, address)
    if type(modules) ~= "table" or type(address) ~= "number" then
        return nil, nil
    end

    local best_module = nil
    local best_base = nil
    for i = 1, #modules do
        local base = parse_hex_address(get_module_address(modules[i]))
        if base and base <= address and (not best_base or base > best_base) then
            best_module = modules[i]
            best_base = base
        end
    end

    return best_module, best_base
end

--- Returns the file name of a module path ("C:\Game\game.exe" -> "game.exe").
local function get_module_basename(module_name)
    return string.match(tostring(module_name), "([^/\\]+)[/\\]*$") or tostring(module_name)
end

--- Returns a stable "module+offset" key for a native frame, or the address.
-- The key has no install path, so the same crash groups together wherever the
-- game is installed. The engine truncates module paths (63 characters on
-- Windows), which can cut the executable's own file name, so the first
-- module (the executable on Windows) is always called "app" in the fingerprint.
-- @tparam string|number address The frame address
-- @tparam table modules The crash modules
-- @tparam boolean for_fingerprint Use "app" for the executable
local function make_native_frame_key(address, modules, for_fingerprint)
    local normalized = normalize_hex_address(address)
    if not normalized then
        return nil
    end

    local number_address = parse_hex_address(address)
    local module, module_base = find_crash_module(modules, number_address)
    local module_name = get_module_name(module)
    if module_name and module_base and number_address then
        local offset = number_address - module_base
        if offset >= 0 then
            local name = get_module_basename(module_name)
            if for_fingerprint and type(modules) == "table" and module == modules[1] then
                name = "app"
            end
            return name .. "+" .. normalize_hex_address(offset)
        end
    end

    return normalized
end

local function build_native_crash_frames(backtrace, modules)
    if type(backtrace) ~= "table" then
        return nil
    end

    local frames = {}
    for i = #backtrace, 1, -1 do
        local instruction_addr = normalize_hex_address(backtrace[i])
        if instruction_addr then
            local number_address = parse_hex_address(backtrace[i])
            local module, module_base = find_crash_module(modules, number_address)
            local module_name = get_module_name(module)
            local frame = {
                instruction_addr = instruction_addr,
                ["function"] = make_native_frame_key(backtrace[i], modules) or instruction_addr,
                in_app = false
            }

            if module_name then
                frame.module = tostring(module_name)
                frame.package = tostring(module_name)
                frame.filename = tostring(module_name)
            end
            if module_base then
                frame.image_addr = normalize_hex_address(module_base)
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

local function build_native_crash_fingerprint(signum, backtrace, modules)
    -- No release or environment: the same crash must stay one issue across releases.
    local fingerprint = {
        "native",
        tostring(signum or "")
    }

    if type(backtrace) == "table" then
        local added = 0
        for i = 1, #backtrace do
            local key = make_native_frame_key(backtrace[i], modules, true)
            if key then
                table.insert(fingerprint, key)
                added = added + 1
                if added >= CRASH_FINGERPRINT_FRAME_LIMIT then
                    break
                end
            end
        end
    end

    return fingerprint
end

local function build_crash_report(handle)
    local backtrace = safe_call(crash.get_backtrace, handle) or {}
    local modules = safe_call(crash.get_modules, handle) or {}
    local user_fields = collect_crash_user_fields(handle)
    local sys_fields = collect_crash_sys_fields(handle)
    local signum = safe_call(crash.get_signum, handle)

    return {
        signum = signum,
        extra_data = trim_text(safe_call(crash.get_extra_data, handle), get_crash_extra_text_limit()),
        backtrace_json = encode_extra(backtrace),
        backtrace_count = count_items(backtrace),
        modules_json = encode_extra(modules),
        module_count = count_items(modules),
        sys_fields_json = encode_extra(sys_fields),
        user_fields_json = encode_extra(user_fields),
        native_frames = build_native_crash_frames(backtrace, modules),
        native_fingerprint = build_native_crash_fingerprint(signum, backtrace, modules)
    }
end

local function make_crash_report_extra(report)
    local extra = {}
    if type(report) ~= "table" then
        return extra
    end

    for key, value in pairs(report) do
        if key ~= "native_frames" and key ~= "native_fingerprint" then
            extra[key] = value
        end
    end

    return extra
end

local function make_hard_crash_callback_error(report)
    return {
        source = "crash",
        message = "Previous Defold native crash",
        type = "DefoldNativeCrash",
        value = "Previous Defold native crash" .. (report and report.signum and (" signal " .. tostring(report.signum)) or ""),
        traceback = report and report.backtrace_json or nil,
        stacktrace_frames = report and report.native_frames or nil,
        fingerprint = report and report.native_fingerprint or nil,
        event_platform = "c",
        fatal = true,
        extra = make_crash_report_extra(report)
    }
end

local function add_lua_traceback_frame(frames, filename, line, fn_name)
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

local function parse_lua_traceback_frames(traceback)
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
            add_lua_traceback_frame(frames, filename, lineno, fn_name)
        end
    end

    if #frames == 0 then
        return nil
    end

    return frames
end

local function make_exception_value(err)
    -- https://develop.sentry.dev/sdk/data-model/event-payloads/exception/
    local exception = {
        type = err.type or "LuaError",
        value = trim_text(err.value or err.message or "Error", MAX_MESSAGE_LENGTH),
        mechanism = err.mechanism or {
            type = "generic",
            handled = not err.fatal
        }
    }

    local frames = err.stacktrace_frames
    if type(frames) ~= "table" then
        frames = parse_lua_traceback_frames(err.traceback)
    end
    if frames then
        exception.stacktrace = {
            frames = frames
        }
    end

    return exception
end

local function make_exception_fingerprint(err, exception)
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
-- @tparam table exception The exception built by `make_exception_value`
-- @treturn string
local function make_exception_signature(exception)
    local frames = exception.stacktrace and exception.stacktrace.frames
    local top = frames and frames[#frames]
    return table.concat({
        tostring(exception.type),
        tostring(exception.value),
        top and tostring(top.filename) or "",
        top and tostring(top.lineno) or ""
    }, "|")
end

--- Returns a number in [0, 1) without touching the game's math.randomseed.
-- Unseeded math.random repeats the same sequence every run, so it can't be used for sampling.
-- @treturn number
local function random_unit()
    return tonumber(string.sub(generate_event_id(), 1, 8), 16) / 0x100000000
end

--- This function helps to throttle the amount of messages your game is sending to not spam Sentry servers.
-- Default rate limit: `max_events_per_period` (10) events per `throttle_period` (300) seconds.
-- @tparam table transactions A table containing transaction entries
-- @treturn boolean Returns true if the transaction was added, false if throttled
local function add_transaction(transactions)
    table.insert(transactions, { time = socket.gettime() })

    if #transactions > M.config.max_events_per_period then
        local time = transactions[1].time

        if time > socket.gettime() - M.config.throttle_period then
            -- Throttle!
            table.remove(transactions) -- pop
            return false
        else
            table.remove(transactions, 1) -- shift
        end
    end

    return true
end

--- Parses a host and port from a given host string.
-- @tparam string protocol The protocol being used (e.g., 'http' or 'https')
-- @tparam string host The host string, which may include a port number
-- @treturn string|nil The parsed host name, or nil if parsing fails
-- @treturn number|nil The parsed port number, or nil if parsing fails
-- @treturn string|nil An error message if parsing fails, or nil on success
local function parse_host_port(protocol, host)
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

--- Parses DSN string
-- @tparam string dsn The DSN string to parse
-- @tparam[opt] table obj The table to store the parsed DSN fields
-- @treturn table|nil The parsed DSN table, or nil if parsing fails
-- @treturn string|nil An error message if parsing fails, or nil on success
local function parse_dsn(dsn, obj)
    if not obj then
        obj = {}
    end
    assert(type(obj) == "table")

    -- '{PROTOCOL}://{PUBLIC_KEY}@{HOST}/{PATH}{PROJECT_ID}'
    obj.protocol, obj.public_key, obj.long_host, obj.path, obj.project_id =
        string.match(dsn, "^([^:]+)://([^@]+)@([^/]+)(.*/)(.+)$")

    if obj.protocol and obj.public_key and obj.long_host and obj.project_id then
        local host, port, err = parse_host_port(obj.protocol, obj.long_host)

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

--- Returns true when a rate limit category list applies to error events.
-- @tparam string categories Semicolon-separated categories; empty means all categories
-- @treturn boolean
local function rate_limit_applies_to_errors(categories)
    if categories == "" then
        return true
    end

    for category in string.gmatch(categories, "[^;]+") do
        if RATE_LIMIT_CATEGORIES[category] then
            return true
        end
    end

    return false
end

--- Returns how many seconds error events must wait, based on a server response.
-- `X-Sentry-Rate-Limits` wins over `Retry-After`; a 429 without either waits 60 s.
-- @tparam number|nil status HTTP status
-- @tparam table|nil headers Response headers
-- @treturn number Seconds to wait, 0 when not limited
local function parse_rate_limit_headers(status, headers)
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
            if seconds and seconds > wait and rate_limit_applies_to_errors(categories) then
                wait = seconds
            end
        end
        return wait
    end

    if status == 429 then
        return tonumber(normalized["retry-after"]) or DEFAULT_RATE_LIMIT_SECONDS
    end

    return 0
end

--- Applies the server's rate limits from a response to `M.rate_limited_until`.
-- @tparam number|nil status HTTP status
-- @tparam table|nil headers Response headers
-- @treturn number Seconds to wait, 0 when not limited
local function apply_rate_limit_headers(status, headers)
    local wait = parse_rate_limit_headers(status, headers)
    if wait > 0 then
        local limited_until = socket.gettime() + wait
        if limited_until > M.rate_limited_until then
            M.rate_limited_until = limited_until
        end
        if M.config.debug then
            log_print(string.format("Rate limited by server for %d s", math.ceil(wait)))
        end
    end
    return wait
end

--- Generates a callback function for handling Sentry API responses
-- @tparam string event_id The id of the sent event, used when the response body has none
-- @tparam function on_done Called with (id, nil, status) on success or (nil, err_str, status) on failure
-- @treturn function The generated callback function
local function request_callback(event_id, on_done)
    return function(self, id, resp)
        local status = resp and resp.status
        apply_rate_limit_headers(status, resp and resp.headers)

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

        if M.config.debug then
            log_print("Request failed: " .. message .. ", response: " .. tostring(resp and resp.response))
        end
        on_done(nil, message, status)
    end
end

--- Creates a new event structure for Sentry reporting.
-- https://develop.sentry.dev/sdk/event-payloads/
-- @treturn table A new event table with initialized fields
local function new_event()
    local event = {}
    event.event_id = generate_event_id()
    event.timestamp = socket.gettime()
    event.platform = "other"
    event.logger = LOGGER_NAME
    event.sdk = {
        name = SDK_NAME,
        version = VERSION,
        settings = {
            infer_ip = M.config.infer_ip and "auto" or "never"
        }
    }

    event.release = M.config.release
    event.dist = M.config.dist
    event.environment = M.config.environment

    -- https://develop.sentry.dev/sdk/data-model/event-payloads/user/#automatic-ip-addresses
    local user = copy_table(M.config.user) or {}
    if M.config.infer_ip and user.ip_address == nil then
        user.ip_address = "{{auto}}"
    end
    if next(user) ~= nil then
        event.user = user
    end

    event.tags = {
        ["engine.debug"] = tostring(ENGINE_INFO.is_debug)
    }
    event.extra = {}
    if M.config.infer_ip and APP_PATH ~= "" then
        event.extra.application_path = APP_PATH
    end

    event.contexts = copy_table(STATIC_CONTEXTS)
    if M.config.dist then
        event.contexts.app.app_build = M.config.dist
    end

    if html5 then
        event.request = {
            url = html5.run("window.location.href"),
            headers = {
                ["User-Agent"] = html5.run("window.navigator.userAgent")
            }
        }
    end

    apply_device_info(event)
    apply_gpu_info(event)

    return event
end

local function compress_post_data(post_data, headers)
    if not M.config.compress_requests then
        return post_data
    end

    if type(zlib) ~= "table" or type(zlib.deflate) ~= "function" then
        if M.config.debug then
            log_print("Request compression unavailable: zlib.deflate is missing")
        end
        return post_data
    end

    local ok, compressed_data = pcall(zlib.deflate, post_data)
    if not ok then
        if M.config.debug then
            log_print("Request compression failed: " .. tostring(compressed_data))
        end
        return post_data
    end
    if type(compressed_data) ~= "string" then
        if M.config.debug then
            log_print("Request compression failed: zlib.deflate returned " .. type(compressed_data))
        end
        return post_data
    end

    headers["Content-Encoding"] = "deflate"
    if M.config.debug then
        log_print(string.format(
            "Compressed request payload: %d -> %d bytes",
            string.len(post_data),
            string.len(compressed_data)
        ))
    end
    return compressed_data
end

--- Wraps an event payload in a Sentry envelope.
-- https://develop.sentry.dev/sdk/data-model/envelopes/
-- @tparam string event_id The event id
-- @tparam string json_str The JSON-encoded event
-- @treturn string The envelope body
local function build_envelope(event_id, json_str)
    local envelope_header = json.encode({
        event_id = event_id,
        sent_at = os.date("!%Y-%m-%dT%H:%M:%SZ"),
        sdk = {
            name = SDK_NAME,
            version = VERSION
        }
    })
    local item_header = json.encode({
        type = "event",
        length = string.len(json_str)
    })
    return envelope_header .. "\n" .. item_header .. "\n" .. json_str .. "\n"
end

--- Sends the JSON-encoded event data to the Sentry server.
-- @tparam string event_id The id of the event being sent.
-- @tparam string json_str The JSON-encoded event data to send.
-- @tparam function callback Called with (id, nil, status) on success or (nil, err_str, status) on failure.
local function send(event_id, json_str, callback)
    local url = M.obj.server .. "?sentry_version=7&sentry_key=" .. M.obj.public_key .. "&sentry_client=" .. SENTRY_CLIENT
    local method = "POST"
    local headers = {}
    local post_data
    if M.config.transport == "envelope" then
        headers["Content-Type"] = "application/x-sentry-envelope"
        post_data = build_envelope(event_id, json_str)
    else
        headers["Content-Type"] = "application/json"
        post_data = json_str
    end
    if not html5 then
        headers["User-Agent"] = USER_AGENT
    end
    local options = {
        timeout = M.config.send_timeout
    }

    if M.config.debug and M.config.transport == "envelope" then
        log_print("Envelope headers " .. string.sub(post_data, 1, string.len(post_data) - string.len(json_str) - 1))
    end

    local cb_handler = request_callback(event_id, callback)
    if M.config.dry_run then
        if M.config.debug then
            log_print("Sending http request (dry run) to " .. url)
        end
        cb_handler(M.obj, "(dry run)", { response = json.encode({ id = "(dry run)" }), status = 200 })
    else
        post_data = compress_post_data(post_data, headers)
        if M.config.debug then
            log_print("Sending event to " .. url)
        end
        http.request(url, method, cb_handler, headers, post_data, options)
    end
end

--- Reports a dropped or failed capture through the caller's callback, or the status and log.
-- @tparam table opts The capture options (`err` or `msg` table)
-- @tparam function callback The wrapped capture callback
-- @tparam string message The reason
-- @treturn boolean false
-- @treturn string The reason
local function fail_capture(opts, callback, message)
    if opts.callback then
        callback(nil, message)
    else
        set_status("Sentry send failed: " .. message, false)
        log_print("Dropping the event: " .. message)
    end
    return false, message
end

--- Runs the checks that can drop an event before it is built.
-- Order: server rate limit, dedupe, sample_rate, throttle.
-- A previous native crash skips dedupe and sampling: it is reported once and must not be lost.
-- @tparam table opts The capture options (`err` or `msg` table)
-- @tparam string signature Identifies the event for dedupe
-- @treturn string|nil The reason to drop the event, or nil to continue
local function check_capture_allowed(opts, signature)
    if socket.gettime() < M.rate_limited_until then
        return "Rate limited by server"
    end

    local exempt = opts.previous_crash == true

    if M.config.dedupe and not exempt and signature == M.last_signature then
        return "Duplicate of the previous event"
    end

    if not exempt and M.config.sample_rate < 1 and random_unit() >= M.config.sample_rate then
        return "Dropped by sample_rate"
    end

    if not add_transaction(M.transactions) then
        return "Too many events, throttled"
    end

    M.last_signature = signature
    return nil
end

--- Runs `config.before_send` on a copy of the event.
-- @tparam table event The finished event
-- @treturn table|nil The event to send, or nil when before_send dropped it
local function run_before_send(event)
    local ok, result = pcall(M.config.before_send, copy_table(event))
    if not ok then
        log_print("before_send error, sending the original event: " .. tostring(result))
        return event
    end

    if type(result) ~= "table" then
        return nil
    end

    -- The event id travels in the envelope header too, so before_send can't change it.
    result.event_id = event.event_id
    return result
end

---
--- OFFLINE CACHE (OUTBOX)
--- An event is saved only when it fails with no connection, a server error or a 429, so an online
--- send never touches the disk. A previous native crash is saved before it is sent, because its dump
--- is released right after. Cached events are resent later and removed once the server accepts or
--- finally rejects them.
---

local outbox_flush_next

--- Returns whether the offline cache is active.
-- @treturn boolean True when events are saved to disk
local function outbox_enabled()
    return M.outbox_path ~= nil
end

--- Writes the cached events to disk. A failed write is logged and never blocks sending.
local function outbox_save()
    M.outbox_dirty = false
    state.cached_events = #M.outbox
    local ok, err = pcall(sys.save, M.outbox_path, { version = OUTBOX_VERSION, events = M.outbox })
    if not ok then
        log_print("Offline cache save failed: " .. tostring(err))
    end
end

--- Drops cached events that are too old, then the oldest ones over the count and size caps.
-- @treturn number The number of dropped events
local function outbox_prune()
    local now = os.time()
    local kept = {}
    for i = 1, #M.outbox do
        local entry = M.outbox[i]
        if type(entry) == "table" and type(entry.id) == "string" and type(entry.json) == "string"
            and type(entry.t) == "number" and now - entry.t <= M.config.offline_cache_max_age then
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
        if count > M.config.max_cached_events or bytes > OUTBOX_MAX_BYTES then
            break
        end
        first = i
    end

    local result = {}
    for i = first, #kept do
        result[#result + 1] = kept[i]
    end

    local dropped = #M.outbox - #result
    M.outbox = result
    state.cached_events = #M.outbox
    return dropped
end

--- Loads the cached events saved by a previous session.
local function outbox_load()
    local load_ok, data = pcall(sys.load, M.outbox_path)
    if not load_ok then
        log_print("Offline cache load failed: " .. tostring(data))
    elseif data.version == OUTBOX_VERSION and type(data.events) == "table" then
        M.outbox = data.events
    end

    local dropped = outbox_prune()
    if dropped > 0 then
        outbox_save()
    end
    if M.config.debug then
        log_print("Offline cache file " .. M.outbox_path)
    end
    if #M.outbox > 0 then
        log_print(string.format("Offline cache: %d events waiting to be sent", #M.outbox))
    end
end

--- Saves an event before it is sent.
-- @tparam string event_id The event id
-- @tparam string json_str The JSON-encoded event
-- @treturn boolean True when the event was cached
local function outbox_add(event_id, json_str)
    if string.len(json_str) > OUTBOX_MAX_BYTES then
        if M.config.debug then
            log_print("Event too large for the offline cache, sending without it: " .. event_id)
        end
        return false
    end

    M.outbox[#M.outbox + 1] = {
        id = event_id,
        t = os.time(),
        json = json_str
    }
    local dropped = outbox_prune()
    if dropped > 0 then
        log_print(string.format("Offline cache full, dropped %d oldest events", dropped))
    end
    outbox_save()
    return true
end

--- Returns whether the retry timer is still running. It stops when the script that called init is deleted.
-- @treturn boolean True when the timer is active
local function outbox_timer_alive()
    if not M.outbox_timer then
        return false
    end
    local ok, info = pcall(timer.get_info, M.outbox_timer)
    return ok and info ~= nil
end

--- Removes an event from the cache.
-- The file is written once the cache is empty, or when resending stops on a failure, not after every
-- removal. If the game quits in between, sent events are sent again with the same id and Sentry drops
-- the duplicates.
-- @tparam string event_id The event id
local function outbox_remove(event_id)
    for i = 1, #M.outbox do
        if M.outbox[i].id == event_id then
            table.remove(M.outbox, i)
            state.cached_events = #M.outbox
            M.outbox_dirty = true
            if #M.outbox == 0 then
                outbox_save()
            end
            return
        end
    end
end

--- Sends the next cached event after a successful send.
-- While the retry timer runs, its next tick does it, so a backlog goes out one event per tick, not back to back.
local function outbox_continue()
    if not outbox_timer_alive() then
        outbox_flush_next()
    end
end

--- Returns whether a failed send should be retried later.
-- No connection (status 0, also a CORS failure on HTML5), a timeout, a rate limit or a server error can succeed later.
-- Any other status (400 bad payload, 401/403 bad DSN, 413 too large) never will.
-- @tparam number status The HTTP status
-- @treturn boolean True when the event stays cached
local function is_retry_status(status)
    return type(status) ~= "number" or status < 200 or status == 408 or status == 429 or status >= 500
end

--- Clears the retry backoff after the server was reached.
local function outbox_reset_backoff()
    M.outbox_backoff = 0
    M.outbox_retry_at = 0
end

--- Schedules the next retry: 30 seconds, doubling up to 5 minutes, and never before a server rate limit ends.
-- Failures while a retry is already pending belong to the same outage and don't extend the backoff.
local function outbox_schedule_retry()
    -- Resending stopped: write the removals made so far.
    if M.outbox_dirty then
        outbox_save()
    end

    local now = socket.gettime()
    if M.outbox_retry_at > now then
        M.outbox_retry_at = math.max(M.outbox_retry_at, M.rate_limited_until)
        return
    end

    local backoff = math.max(M.outbox_backoff, RETRY_BACKOFF_MIN)
    M.outbox_retry_at = math.max(now + backoff, M.rate_limited_until)
    M.outbox_backoff = math.min(backoff * 2, RETRY_BACKOFF_MAX)
    if M.config.debug then
        log_print(string.format("Offline cache: %d events, next retry in %d seconds", #M.outbox, M.outbox_retry_at - socket.gettime()))
    end
end

--- Handles the server's answer to a resent event.
-- @tparam string event_id The cached event id
-- @tparam string|nil id The recorded id on success
-- @tparam string|nil err_str The error on failure
-- @tparam number status The HTTP status
local function outbox_resend_done(event_id, id, err_str, status)
    M.outbox_flushing = false
    M.sending[event_id] = nil

    if id then
        outbox_remove(event_id)
        outbox_reset_backoff()
        state.last_event_id = id
        set_status("Cached event sent: " .. tostring(id), true)
        log_print("Cached event sent: " .. id)
        outbox_continue()
    elseif is_retry_status(status) then
        outbox_schedule_retry()
    else
        outbox_remove(event_id)
        log_print("Dropping cached event " .. event_id .. ": " .. tostring(err_str))
        outbox_continue()
    end
end

--- Resends the oldest cached event that is not already being sent.
-- Each success leads to the next one; the first retryable failure stops until the next retry.
-- @treturn boolean True when a request was started
outbox_flush_next = function()
    if M.resend_paused or M.outbox_flushing or socket.gettime() < M.rate_limited_until then
        return false
    end

    for i = 1, #M.outbox do
        local entry = M.outbox[i]
        if not M.sending[entry.id] then
            M.outbox_flushing = true
            M.sending[entry.id] = true
            if M.config.debug then
                log_print("Resending cached event " .. entry.id)
            end
            send(entry.id, entry.json, function(id, err_str, status)
                outbox_resend_done(entry.id, id, err_str, status)
            end)
            return true
        end
    end

    return false
end

--- Timer callback: resends one cached event once the backoff has passed and the device is online.
local function outbox_tick()
    if #M.outbox == 0 or M.outbox_flushing then
        return
    end

    -- Only mobile platforms report a real state; desktop is always connected.
    if sys.get_connectivity() == sys.NETWORK_DISCONNECTED then
        M.outbox_offline = true
        return
    end
    if M.outbox_offline then
        M.outbox_offline = false
        outbox_reset_backoff()
    end

    if socket.gettime() >= M.outbox_retry_at then
        outbox_flush_next()
    end
end

--- Sets up the offline cache during init: loads saved events and starts the retry timer.
local function outbox_init()
    if M.outbox_timer then
        timer.cancel(M.outbox_timer)
        M.outbox_timer = nil
    end
    -- Write removals still waiting for a tick before the cache is reloaded.
    if M.outbox_dirty and M.outbox_path then
        outbox_save()
    end

    M.outbox = {}
    M.sending = {}
    M.outbox_path = nil
    M.outbox_dirty = false
    M.outbox_flushing = false
    M.outbox_offline = false
    outbox_reset_backoff()
    state.cached_events = 0

    if not M.config.offline_cache or M.config.dry_run then
        return
    end

    local path_ok, path = pcall(sys.get_save_file, M.config.offline_cache_id, OUTBOX_FILE)
    if not path_ok then
        log_print("Offline cache disabled: " .. tostring(path))
        return
    end
    M.outbox_path = path
    outbox_load()

    -- The timer belongs to the script that called init and stops when that script is deleted.
    local timer_ok, handle = pcall(timer.delay, OUTBOX_TICK, true, outbox_tick)
    if timer_ok and handle ~= timer.INVALID_TIMER_HANDLE then
        M.outbox_timer = handle
    else
        log_print("Offline cache retry timer unavailable, cached events are resent on init and after a successful send: " .. tostring(handle))
    end
end

--- Makes the default offline cache id from the project title.
-- @treturn string A folder-safe id
--- Keeps only ASCII letters, digits, "_" and "-". Defold creates save folders
-- with the ANSI file API on Windows, so a UTF-8 name such as "Çağrı" would
-- become a garbled folder name.
-- @tparam string value
-- @treturn string
local function make_folder_safe(value)
    return (string.gsub(tostring(value or ""), "[^%w_%-]", ""))
end

local function make_default_cache_id()
    local title = make_folder_safe(sys.get_config_string("project.title", ""))
    if title == "" then
        return "defold"
    end
    return title
end

--- Adds global and per-capture data to a built event, encodes it and sends it.
-- @tparam table event The event built by `new_event`
-- @tparam table opts The capture options (`err` or `msg` table)
-- @tparam function callback The wrapped capture callback
-- @tparam string kind "Exception" or "Message", used in debug logs
-- @treturn boolean true when the request was started
-- @treturn string|nil Error message on failure
local function process_and_send(event, opts, callback, kind)
    merge_tags(event.tags, M.config.tags)
    merge_extra(event.extra, M.config.extra)

    merge_tags(event.tags, opts.tags)
    merge_extra(event.extra, opts.extra)

    local breadcrumbs = collect_breadcrumbs(opts)
    if #breadcrumbs > 0 then
        event.breadcrumbs = {
            values = clone_event(breadcrumbs)
        }
    end

    if next(event.extra) == nil then
        event.extra = nil
    end

    if M.config.before_send then
        event = run_before_send(event)
        if event == nil then
            return fail_capture(opts, callback, "Dropped by before_send")
        end
    end

    local encode_ok, json_str = pcall(json.encode, event)
    if not encode_ok then
        return fail_capture(opts, callback, "Event encode failed: " .. tostring(json_str))
    end

    if M.config.debug then
        log_print("JSON payload " .. json_str)
    end

    local event_id = event.event_id
    -- A previous native crash is cached before sending: its dump is released right after this call.
    -- Any other event is cached only if its send fails, so an online send never writes to disk.
    local cached = outbox_enabled() and opts.previous_crash == true and outbox_add(event_id, json_str)
    M.sending[event_id] = true
    send(event_id, json_str, function(id, err_str, status)
        M.sending[event_id] = nil

        if id then
            if M.config.debug then
                log_print(kind .. " is recorded as " .. id)
            end
            if cached then
                outbox_remove(event_id)
            end
            -- The server is reachable: send whatever is still cached.
            outbox_reset_backoff()
            outbox_continue()
        elseif outbox_enabled() and is_retry_status(status) then
            if cached or outbox_add(event_id, json_str) then
                err_str = err_str .. ", cached for retry"
                outbox_schedule_retry()
            end
        elseif cached then
            outbox_remove(event_id)
        end

        callback(id, err_str)
    end)
    return true, nil
end

local function error_handler(source, message, traceback)
    local error = {
        source = source,
        message = message,
        traceback = traceback,
        mechanism = {
            type = "defold.error_handler",
            handled = false
        }
    }
    local pstatus, perr = pcall(M.capture_exception, error)
    if not pstatus then
        log_print("Exception capture error " .. tostring(perr))
    end

    if M.config.on_soft_crash then
        pstatus, perr = pcall(M.config.on_soft_crash, error)
        if not pstatus then
            log_print("Soft crash callback error " .. tostring(perr))
        end
    end
end

---
--- PUBLIC API
---

--- Returns whether Sentinel has been initialized.
-- @treturn boolean True after successful initialization
function M.is_initialized()
    return state.initialized
end

--- Returns a copy of Sentinel's runtime state.
-- @treturn table State snapshot
function M.get_state()
    local copy = {}
    for key, value in pairs(state) do
        copy[key] = value
    end
    return copy
end

--- Sets a Defold native crash user field.
-- @tparam number|string index Crash user field index, or a configured name
-- @tparam any value Value to store in the native crash user field
-- @treturn boolean True when the field was written
-- @treturn string|nil Error message on failure
function M.set_crash_user_field(index, value)
    local resolved_index = index
    if type(index) ~= "number" then
        if type(M.config) == "table" and type(M.config.crash_user_field_names) == "table" then
            resolved_index = M.config.crash_user_field_names[index]
        end
    end

    if type(resolved_index) ~= "number" then
        return false, "crash user field index is invalid"
    end

    if resolved_index == get_crash_app_id_field() then
        return false, "crash user field " .. resolved_index .. " is reserved for crash_app_id"
    end

    if type(crash) ~= "table" or type(crash.set_user_field) ~= "function" then
        return false, "crash.set_user_field unavailable"
    end

    local text = trim_text(value, get_crash_user_field_size()) or ""
    local _, err = safe_call(crash.set_user_field, resolved_index, text)
    if err then
        return false, tostring(err)
    end

    return true, nil
end

--- Writes a native crash dump through Defold's crash API.
-- @treturn boolean True when the dump was written
-- @treturn string|nil Error message on failure
function M.write_crash_dump()
    if type(crash) ~= "table" or type(crash.write_dump) ~= "function" then
        set_status("Native crash dump failed: crash.write_dump unavailable", false)
        return false, "crash.write_dump unavailable"
    end

    local _, err = safe_call(crash.write_dump)
    if err then
        local message = "Native crash dump failed: " .. tostring(err)
        set_status(message, false)
        return false, message
    end

    set_status("Native crash dump written", true)
    return true, nil
end

--- Reports the previous native crash dump, if one exists.
-- @tparam[opt] table event_overrides Message, tags, extra, and callback overrides
-- @treturn boolean True when a previous crash report was submitted
-- @treturn string|nil Error message on failure
function M.report_previous_crash(event_overrides)
    if type(M.config) ~= "table" then
        set_status("Sentry is not initialized", false)
        return false, "initialize first"
    end

    if state.previous_crash_checked then
        set_status("Previous native crash already checked", true)
        return false, "previous native crash already checked"
    end

    state.previous_crash_checked = true

    if type(crash) ~= "table" or type(crash.load_previous) ~= "function" then
        set_status("Previous native crash failed: crash.load_previous unavailable", false)
        return false, "crash.load_previous unavailable"
    end

    local handle, load_err = safe_call(crash.load_previous)
    if not handle then
        if load_err then
            local message = "Previous native crash load failed: " .. tostring(load_err)
            set_status(message, false)
            return false, message
        end

        set_status("No previous native crash dump", true)
        return false, nil
    end

    state.previous_crash_found = true

    -- A dump marked by another app belongs to another Defold game that shares the
    -- dump file, so it is not reported. The engine already deleted the file when
    -- loading it, so that game won't see it either.
    -- Unmarked dumps (a crash before `sentry.init()`, or an older Sentinel) are reported.
    local dump_app_id = safe_call(crash.get_user_field, handle, get_crash_app_id_field())
    if type(dump_app_id) == "string" and dump_app_id ~= "" and M.config.crash_app_id ~= ""
        and dump_app_id ~= M.config.crash_app_id then
        safe_call(crash.release, handle)
        state.previous_crash_skipped = true
        local message = "Previous native crash belongs to another app (" .. dump_app_id .. "), skipped"
        set_status(message, true)
        if M.config.debug then
            log_print(message)
        end
        return false, "previous native crash belongs to another app"
    end

    local report = build_crash_report(handle)

    local event = make_hard_crash_callback_error(report)
    event.previous_crash = true
    event.tags = {
        kind = "defold_crash",
        platform = tostring(SYS_INFO.system_name)
    }
    event.extra = make_crash_report_extra(report)

    apply_event_overrides(event, M.config.previous_crash_event)
    apply_event_overrides(event, event_overrides)

    -- Release the dump only after the capture: by then the event is in the offline cache,
    -- so a crash reported while offline is not lost.
    local ok, captured = pcall(M.capture_exception, event)
    safe_call(crash.release, handle)
    if not ok then
        state.previous_crash_reported = false
        local message = "Previous native crash capture failed: " .. tostring(captured)
        set_status(message, false)
        return false, message
    end

    state.previous_crash_reported = captured ~= false

    if M.config.on_hard_crash then
        local pstatus, perr = pcall(M.config.on_hard_crash, make_hard_crash_callback_error(report))
        if not pstatus then
            log_print("Hard crash callback error " .. tostring(perr))
        end
    end

    if state.previous_crash_reported then
        return true, nil
    end

    return false, state.last_error
end

--- Initialize Sentinel's Sentry Client.
-- Configuration should happen as early as possible in your application's lifecycle.
-- @tparam table config Configuration table
-- @tparam string config.dsn The DSN tells the SDK where to send the events
-- @tparam[opt=false] boolean config.debug Turn on to debug and check what data Sentinel sends
-- @tparam[opt=false] boolean config.dry_run If true, don't actually send data to Sentry
-- @tparam[opt="envelope"] string config.transport "envelope" (default) or "store" for old self-hosted servers
-- @tparam[opt] boolean config.compress_requests Compress outgoing Sentry requests with deflate. Defaults to true, and to false on HTML5
-- @tparam[opt=true] boolean config.collect_gpu_info Collect Defold/native GPU context once during init
-- @tparam[opt=128] number config.gpu_extensions_limit Maximum number of graphics extensions stored in event.extra.defold_graphics
-- @tparam[opt=true] boolean config.collect_device_info Collect native CPU/RAM device context
-- @tparam[opt=false] boolean config.gameanalytics Whether to duplicate errors to GameAnalytics if it's installed
-- @tparam[opt=30] number config.send_timeout HTTP request timeout
-- @tparam[opt=true] boolean config.set_error_handler Install a custom Lua error handler
-- @tparam[opt=true] boolean config.load_previous_crash Load the previous crash dump if it exists
-- @tparam[opt] table config.extra Extra data to send with every event
-- @tparam[opt] table config.tags Tags to send with every event
-- @tparam[opt] function config.on_soft_crash Callback function for soft crashes
-- @tparam[opt] function config.on_hard_crash Callback function for hard crashes
-- @tparam[opt] string config.release Project's release ID. Defaults to project.title@project.version
-- @tparam[opt] string config.dist The distribution. Used to disambiguate build or deployment variants
-- @tparam[opt] string config.environment The environment. This string is freeform. E.g., 'staging' vs 'prod'
-- @tparam[opt] table config.user User information to include with events
-- @tparam[opt=true] boolean config.infer_ip Let the server record the sender's IP address as user.ip_address; also adds application_path to extra
-- @tparam[opt=true] boolean config.dedupe Drop an event identical to the previous one (same exception or message)
-- @tparam[opt=1] number config.sample_rate Fraction of events to send, 0 to 1. A previous native crash is always sent
-- @tparam[opt] function config.before_send Called with a copy of each event; return the event (changed or not) to send it, or nil to drop it
-- @tparam[opt=100] number config.max_breadcrumbs Number of breadcrumbs kept and sent with each event
-- @tparam[opt=false] boolean config.log_breadcrumbs Add the last 64 engine warnings and errors (never print or info lines) to each event's breadcrumbs. In release builds this raises the engine log level to warnings
-- @tparam[opt=10] number config.max_events_per_period Client-side throttle: events allowed per throttle_period
-- @tparam[opt=300] number config.throttle_period Client-side throttle window in seconds
-- @tparam[opt=true] boolean config.offline_cache Save events to disk and resend them when sending fails (offline, server error, 429)
-- @tparam[opt=30] number config.max_cached_events Maximum number of cached events; the oldest are dropped first
-- @tparam[opt=2592000] number config.offline_cache_max_age Cached events older than this many seconds are dropped
-- @tparam[opt] string config.offline_cache_id Save-file folder for the cache (sys.get_save_file). Defaults to project.title. Only ASCII letters, digits, "_" and "-" are kept
-- @tparam[opt] string config.crash_app_id Marks this app's native crash dumps (in the last crash user field) so dumps of other Defold games are not reported. Defaults to project.title
-- @tparam[opt=8192] number config.crash_extra_text_limit Text limit for encoded native crash fields
-- @tparam[opt] table config.crash_user_field_names Optional name-to-index mapping for crash user fields
-- @tparam[opt] table config.previous_crash_event Optional event overrides for previous native crash reports
function M.init(config)
    assert(type(config) == "table", "`config` should be a table.")
    M.config = config

    assert(type(M.config.dsn) == "string", "`config.dsn` is required and should be a string.")

    -- Default settings
    if type(M.config.send_timeout) ~= "number" then
        M.config.send_timeout = 30 -- seconds
    end
    if type(M.config.set_error_handler) ~= "boolean" then
        M.config.set_error_handler = true
    end
    if type(M.config.load_previous_crash) ~= "boolean" then
        M.config.load_previous_crash = true
    end
    if type(M.config.compress_requests) ~= "boolean" then
        -- In a browser, Content-Encoding needs the server's CORS preflight to allow it; GlitchTip's doesn't.
        M.config.compress_requests = not html5
    end
    if type(M.config.collect_gpu_info) ~= "boolean" then
        M.config.collect_gpu_info = true
    end
    if type(M.config.gpu_extensions_limit) ~= "number" then
        M.config.gpu_extensions_limit = DEFAULT_GPU_EXTENSIONS_LIMIT
    end
    if type(M.config.collect_device_info) ~= "boolean" then
        M.config.collect_device_info = true
    end
    if type(M.config.crash_extra_text_limit) ~= "number" then
        M.config.crash_extra_text_limit = DEFAULT_CRASH_EXTRA_TEXT_LIMIT
    end
    if type(M.config.infer_ip) ~= "boolean" then
        M.config.infer_ip = true
    end
    if type(M.config.dedupe) ~= "boolean" then
        M.config.dedupe = true
    end
    if type(M.config.sample_rate) ~= "number" then
        M.config.sample_rate = 1
    end
    if type(M.config.max_breadcrumbs) ~= "number" then
        M.config.max_breadcrumbs = DEFAULT_MAX_BREADCRUMBS
    end
    if type(M.config.log_breadcrumbs) ~= "boolean" then
        M.config.log_breadcrumbs = false
    end
    if type(M.config.max_events_per_period) ~= "number" then
        M.config.max_events_per_period = DEFAULT_MAX_EVENTS_PER_PERIOD
    end
    if type(M.config.throttle_period) ~= "number" then
        M.config.throttle_period = DEFAULT_THROTTLE_PERIOD
    end
    if type(M.config.offline_cache) ~= "boolean" then
        M.config.offline_cache = true
    end
    if type(M.config.max_cached_events) ~= "number" then
        M.config.max_cached_events = DEFAULT_MAX_CACHED_EVENTS
    end
    if type(M.config.offline_cache_max_age) ~= "number" then
        M.config.offline_cache_max_age = DEFAULT_CACHE_MAX_AGE
    end
    if type(M.config.offline_cache_id) == "string" then
        local safe_id = make_folder_safe(M.config.offline_cache_id)
        if safe_id ~= M.config.offline_cache_id then
            log_print("offline_cache_id changed to a folder-safe name: " .. safe_id)
        end
        M.config.offline_cache_id = safe_id
    end
    if type(M.config.offline_cache_id) ~= "string" or M.config.offline_cache_id == "" then
        M.config.offline_cache_id = make_default_cache_id()
    end
    if type(M.config.crash_app_id) ~= "string" or M.config.crash_app_id == "" then
        M.config.crash_app_id = sys.get_config_string("project.title", "")
    end
    M.config.crash_app_id = trim_text(M.config.crash_app_id, get_crash_user_field_size()) or ""
    assert(M.config.before_send == nil or type(M.config.before_send) == "function", "`config.before_send` should be a function.")
    if type(M.config.release) ~= "string" or M.config.release == "" then
        M.config.release = make_default_release()
    end

    --
    if M.config.transport ~= "store" then
        M.config.transport = "envelope"
    end

    local err
    M.obj, err = parse_dsn(M.config.dsn)
    assert(M.obj ~= nil, "Invalid DSN url: " .. tostring(err))

    if M.config.transport == "envelope" then
        M.obj.request_uri = M.obj.envelope_uri
    else
        M.obj.request_uri = M.obj.store_uri
    end
    M.obj.server = M.obj.base_url .. M.obj.request_uri

    M.transactions = {}
    M.rate_limited_until = 0
    M.last_signature = nil
    M.breadcrumbs = {}

    M.config.extra = M.config.extra or {}
    M.config.tags = M.config.tags or {}
    M.device_info = collect_device_info()
    M.gpu_info = collect_gpu_info()
    outbox_init()
    log_capture_init()

    if M.config.set_error_handler then
        sys.set_error_handler(error_handler)
    end

    if M.config.debug then
        log_print(USER_AGENT .. ", init OK")
    end

    state.initialized = true
    set_status("Sentry initialized", true)

    -- Mark this session's crash dump with the app, see `get_crash_app_id_field`.
    if M.config.crash_app_id ~= "" and type(crash) == "table" and type(crash.set_user_field) == "function" then
        safe_call(crash.set_user_field, get_crash_app_id_field(), M.config.crash_app_id)
    end

    if M.config.load_previous_crash then
        M.report_previous_crash()
    end

    -- Send events cached by a previous session.
    outbox_flush_next()

    return true
end

--- Resends cached events now instead of waiting for the next retry.
-- The oldest event is sent immediately and the rest follow one per second.
-- Cached events are also resent automatically: at init, after any successful send, and on a retry timer.
-- A server rate limit still applies, and nothing is sent while resending is paused.
-- @treturn boolean True when a request was started
function M.flush()
    if not state.initialized or not outbox_enabled() then
        return false
    end
    outbox_reset_backoff()
    return outbox_flush_next()
end

--- Pauses or resumes resending cached events, for example around a level that needs every millisecond.
-- While paused, new events are still sent as usual, and those that fail are still cached.
-- A resend already in flight finishes. Resending continues on the next retry tick after resume.
-- The setting is kept across init calls and can be set before init.
-- @tparam boolean paused True to pause, false to resume
-- @usage sentry.pause_resend(true) -- before the level
-- @usage sentry.pause_resend(false) -- after the level
function M.pause_resend(paused)
    M.resend_paused = paused == true
    if M.config and M.config.debug then
        log_print(M.resend_paused and "Offline cache: resending paused" or "Offline cache: resending resumed")
    end
end

--- Manually adds a breadcrumb whenever something interesting happens.
-- Sentry uses breadcrumbs to create a trail of events that happened prior to an issue.
-- These events are very similar to traditional logs, but can record more rich structured data.
-- - https://docs.sentry.io/platforms/javascript/guides/vue/enriching-events/breadcrumbs/
-- - https://docs.sentry.io/development/sdk-dev/event-payloads/breadcrumbs/
-- @tparam table breadcrumb A table containing breadcrumb information
-- @tparam string breadcrumb.category The category of the breadcrumb
-- @tparam string breadcrumb.message The message content of the breadcrumb
-- @usage sentry.add_breadcrumb({ category = "log", message = "Test breadcrumb message" })
function M.add_breadcrumb(breadcrumb)
    if type(M.config) ~= "table" then
        return false
    end

    -- Copy so the caller can reuse its table without changing stored breadcrumbs.
    local stored = copy_table(breadcrumb)
    if type(stored) ~= "table" then
        stored = {}
    end
    if stored.timestamp == nil then
        stored.timestamp = socket.gettime()
    end

    table.insert(M.breadcrumbs, stored)
    while #M.breadcrumbs > M.config.max_breadcrumbs do
        table.remove(M.breadcrumbs, 1)
    end

    return true
end

--- Sets the user sent with every following event, replacing `config.user`.
-- With `config.infer_ip`, `ip_address` is filled in by the server unless set here.
-- https://develop.sentry.dev/sdk/data-model/event-payloads/user/
---@param user table|nil User fields such as id, username, email, ip_address; nil clears the user
---@return boolean ok false when Sentinel isn't initialized
-- @usage sentry.set_user({ id = "12345", username = "player_one" })
function M.set_user(user)
    if type(M.config) ~= "table" then
        return false
    end

    M.config.user = copy_table(user)
    return true
end

--- Set a globally defined tag.
-- This function allows you to set a tag that will be included in all future error reports or messages.
-- @tparam string key The key for the tag.
-- @tparam string|number|boolean value The value.
-- @usage sentry.set_tag("environment", "production")
-- @usage sentry.set_tag("user_id", 12345)
function M.set_tag(key, value)
    if type(M.config) ~= "table" then
        return false
    end

    M.config.tags[key] = value
    return true
end

--- Sets globally defined extra data.
-- This function allows you to set extra data that will be included in all future error reports or messages.
-- @tparam string key The key for the extra data.
-- @tparam string|number|boolean value The value.
-- @usage sentry.set_extra("user_level", 42)
-- @usage sentry.set_extra("last_checkpoint", "boss_room")
function M.set_extra(key, value)
    if type(M.config) ~= "table" then
        return false
    end

    M.config.extra[key] = value
    return true
end

--- Capture an error, i.e. send data to Sentry about the error.
-- If you set a global error handler, then you don't need to call this function.
-- @tparam table err Error information
-- @tparam string err.message Error message
-- @tparam[opt] string err.traceback Error traceback
-- @tparam[opt] string err.source Error source
-- @tparam[opt] boolean err.fatal Whether the error is fatal
-- @tparam[opt] table err.tags Additional tags to include
-- @tparam[opt] table err.extra Additional extra data to include
-- @tparam[opt] function err.callback A function to be called after the message is sent, with parameters (id, err_str)
-- @usage
-- local err = {
--     message = "Division by zero",
--     traceback = debug.traceback(),
--     source = "math_operations.lua",
--     fatal = false,
--     tags = {level = "boss"},
--     extra = {input_value = 0},
--     callback = function(id, err_str)
--         if id then
--             print("Captured with ID: " .. tostring(id))
--         else
--             print("Failed to capture error: " .. err_str)
--         end
--     end
-- }
-- sentry.capture_exception(err)
function M.capture_exception(err)
    if type(M.config) ~= "table" then
        return false, "initialize first"
    end
    assert(type(err) == "table", "`capture_exception` expects a table.")
    err = clone_event(err)
    local callback = wrap_capture_callback(err.callback)

    local exception = make_exception_value(err)
    local drop_reason = check_capture_allowed(err, "exception|" .. make_exception_signature(exception))
    if drop_reason then
        return fail_capture(err, callback, drop_reason)
    end

    local gameanalytics = rawget(_G, "gameanalytics")
    if M.config.gameanalytics and type(gameanalytics) == "table" and type(gameanalytics.addErrorEvent) == "function" then
        gameanalytics.addErrorEvent({
            severity = err.fatal and "Critical" or "Error",
            message = (err.message or "Error") .. "\n" .. tostring(err.traceback or "")
        })
    end

    local event = new_event()
    if type(err.event_platform) == "string" then
        event.platform = err.event_platform
    end

    if err.fatal then
        event.level = "fatal"
    else
        event.level = "error"
    end

    event.message = trim_text(err.message or "Error", MAX_MESSAGE_LENGTH)
    event.exception = {
        values = {
            exception
        }
    }
    event.fingerprint = make_exception_fingerprint(err, exception)

    if not exception.stacktrace and type(err.traceback) == "string" then
        event.extra.lua_traceback = trim_text(err.traceback, MAX_MESSAGE_LENGTH)
    end

    set_tag_field(event.tags, "source", err.source)

    return process_and_send(event, err, callback, "Exception")
end

--- Captures a bare message to be sent to Sentry.
-- @tparam table msg A table containing message details
-- @tparam string msg.message The textual content of the message
-- @tparam[opt="info"] string msg.level The severity level of the message. Can be "fatal", "error", "warning", "info", or "debug"
-- @tparam[opt] table msg.tags Additional tags to include
-- @tparam[opt] table msg.extra Additional extra data to include
-- @tparam[opt] function msg.callback A function to be called after the message is sent, with parameters (id, err_str)
-- @usage
-- sentry.capture_message({
--     message = "User performed action X",
--     level = "info",
--     tags = {group = "newbie"},
--     extra = {user_id = "12345", inventory = "sword, shield, potion"},
--     callback = function(id, err) print(id, err) end
-- })
function M.capture_message(msg)
    if type(M.config) ~= "table" then
        return false, "initialize first"
    end
    assert(type(msg) == "table", "`capture_message` expects a table.")
    msg = clone_event(msg)
    local callback = wrap_capture_callback(msg.callback)

    local message = trim_text(msg.message or "N/A", MAX_MESSAGE_LENGTH)
    local level = msg.level or "info"
    local drop_reason = check_capture_allowed(msg, "message|" .. level .. "|" .. message)
    if drop_reason then
        return fail_capture(msg, callback, drop_reason)
    end

    local event = new_event()

    event.message = message
    event.level = level

    return process_and_send(event, msg, callback, "Message")
end

--- Test hook: applies rate limit headers as if they came from a server response.
-- @tparam number|nil status HTTP status
-- @tparam table|nil headers Response headers
-- @treturn number Seconds error events must wait, 0 when not limited
function M._parse_rate_limit_headers(status, headers)
    return apply_rate_limit_headers(status, headers)
end

return M
