--- Sentinel constants. Every fixed value used by the SDK lives here.
local M                         = {}

M.LOG_PREFIX                    = "SENTINEL: "
M.LOGGER_NAME                   = "sentinel"
M.VERSION                       = "1.4.0"
M.USER_AGENT                    = "sentinel-sentry/" .. M.VERSION
M.SDK_NAME                      = "sentinel.defold"
M.SENTRY_CLIENT                 = M.SDK_NAME .. "/" .. M.VERSION

-- Name of the global table registered by the native extension (src/ext.cpp).
M.NATIVE_MODULE                 = "sentinel_native"

-- https://develop.sentry.dev/sdk/expected-features/rate-limiting/
M.DEFAULT_RATE_LIMIT_SECONDS    = 60
M.RATE_LIMIT_CATEGORIES         = { error = true, default = true }

M.DEFAULT_SEND_TIMEOUT          = 30 -- seconds
M.DEFAULT_CRASH_EXTRA_TEXT_LIMIT = 8192
M.DEFAULT_CRASH_USER_FIELD_SIZE = 255
M.DEFAULT_CRASH_USER_FIELD_MAX  = 32
M.DEFAULT_GPU_EXTENSIONS_LIMIT  = 128
M.CRASH_FINGERPRINT_FRAME_LIMIT = 6
M.DEFAULT_MAX_BREADCRUMBS       = 100
M.DEFAULT_MAX_EVENTS_PER_PERIOD = 10
M.DEFAULT_THROTTLE_PERIOD       = 300 -- seconds
M.DEFAULT_SAMPLE_RATE           = 1

-- Offline cache: events that can't be sent are saved and resent until the server gives a final answer.
-- sys.save output is limited to 512 KB, so the cached JSON stays below OUTBOX_MAX_BYTES.
M.DEFAULT_MAX_CACHED_EVENTS     = 30
M.DEFAULT_CACHE_MAX_AGE         = 30 * 24 * 60 * 60 -- seconds
M.DEFAULT_CACHE_ID              = "defold"
M.OUTBOX_FILE                   = "sentinel_outbox"
M.OUTBOX_VERSION                = 1
M.OUTBOX_MAX_BYTES              = 400 * 1024
M.OUTBOX_TICK                   = 1   -- seconds; each tick resends at most one cached event
M.RETRY_BACKOFF_MIN             = 30  -- seconds
M.RETRY_BACKOFF_MAX             = 300 -- seconds

-- https://develop.sentry.dev/sdk/data-model/event-payloads/
M.MAX_MESSAGE_LENGTH            = 8192
M.MAX_TAG_LENGTH                = 200
M.MAX_EXTRA_DEPTH               = 8
M.UUID_VARIANT_CHARS            = { "8", "9", "a", "b" }

-- Addresses are 64-bit, but `tonumber(s, 16)` and `string.format("%x")` go
-- through C `unsigned long`, which is 32-bit on Windows: 0x7ff624630000 would
-- become 0xffffffff. Hex helpers split the value into 32-bit halves.
-- 48-bit user-space addresses fit exactly in a Lua number.
M.UINT32                        = 4294967296

M.TRANSPORT_ENVELOPE            = "envelope"
M.TRANSPORT_STORE               = "store"

-- Defold `graphics.get_adapter_info().family` to Sentry `contexts.gpu.api_type`.
M.ADAPTER_API_TYPES             = {
    opengl   = "OpenGL",
    opengles = "OpenGL ES",
    vulkan   = "Vulkan",
    directx  = "DirectX 12",
    metal    = "Metal",
    webgpu   = "WebGPU"
}

-- Config keys filled in by `config.apply_defaults` when missing or of another type.
-- Keys whose default depends on the platform or the project are set in config.lua.
M.CONFIG_DEFAULTS               = {
    { key = "send_timeout",           value = M.DEFAULT_SEND_TIMEOUT },
    { key = "set_error_handler",      value = true },
    { key = "load_previous_crash",    value = true },
    { key = "collect_gpu_info",       value = true },
    { key = "gpu_extensions_limit",   value = M.DEFAULT_GPU_EXTENSIONS_LIMIT },
    { key = "collect_device_info",    value = true },
    { key = "crash_extra_text_limit", value = M.DEFAULT_CRASH_EXTRA_TEXT_LIMIT },
    { key = "infer_ip",               value = true },
    { key = "dedupe",                 value = true },
    { key = "sample_rate",            value = M.DEFAULT_SAMPLE_RATE },
    { key = "max_breadcrumbs",        value = M.DEFAULT_MAX_BREADCRUMBS },
    { key = "log_breadcrumbs",        value = false },
    { key = "max_events_per_period",  value = M.DEFAULT_MAX_EVENTS_PER_PERIOD },
    { key = "throttle_period",        value = M.DEFAULT_THROTTLE_PERIOD },
    { key = "offline_cache",          value = true },
    { key = "max_cached_events",      value = M.DEFAULT_MAX_CACHED_EVENTS },
    { key = "offline_cache_max_age",  value = M.DEFAULT_CACHE_MAX_AGE }
}

return M
