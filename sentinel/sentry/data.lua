--- Sentinel shared data and types.
-- Every module reads and writes the same table, since all scripts share one Lua state.
-- Values that never change for the life of the process are read here once.

---@class sentinel.Config
---@field dsn string The DSN tells the SDK where to send the events
---@field debug boolean|nil Turn on to debug and check what data Sentinel sends
---@field dry_run boolean|nil If true, don't actually send data to Sentry
---@field transport string|nil "envelope" (default) or "store" for old self-hosted servers
---@field compress_requests boolean Compress outgoing requests with deflate. Defaults to true, and to false on HTML5
---@field collect_gpu_info boolean Collect Defold/native GPU context once during init
---@field gpu_extensions_limit number Maximum number of graphics extensions stored in event.extra.defold_graphics
---@field collect_device_info boolean Collect native CPU/RAM device context
---@field gameanalytics boolean|nil Whether to duplicate errors to GameAnalytics if it's installed
---@field send_timeout number HTTP request timeout in seconds
---@field set_error_handler boolean Install a custom Lua error handler
---@field load_previous_crash boolean Load the previous crash dump if it exists
---@field extra table Extra data to send with every event
---@field tags table Tags to send with every event
---@field on_soft_crash fun(err: sentinel.Error)|nil Callback for Lua errors caught by the error handler
---@field on_hard_crash fun(err: sentinel.Error)|nil Callback for a previous native crash
---@field release string|nil Project's release ID. Defaults to project.title@project.version
---@field dist string|nil The distribution, to tell build or deployment variants apart
---@field environment string|nil Freeform environment, e.g. 'staging' or 'prod'
---@field user table|nil User information to include with events
---@field infer_ip boolean Let the server record the sender's IP address; also adds application_path to extra
---@field dedupe boolean Drop an event identical to the previous one
---@field sample_rate number Fraction of events to send, 0 to 1. A previous native crash is always sent
---@field before_send (fun(event: sentinel.Event): sentinel.Event|nil)|nil Return the event to send it, or nil to drop it
---@field max_breadcrumbs number Number of breadcrumbs kept and sent with each event
---@field log_breadcrumbs boolean Add engine warnings and errors to each event's breadcrumbs
---@field max_events_per_period number Client-side throttle: events allowed per throttle_period
---@field throttle_period number Client-side throttle window in seconds
---@field offline_cache boolean Save events to disk and resend them when sending fails
---@field max_cached_events number Maximum number of cached events; the oldest are dropped first
---@field offline_cache_max_age number Cached events older than this many seconds are dropped
---@field offline_cache_id string Save-file folder for the cache (sys.get_save_file)
---@field crash_app_id string Marks this app's native crash dumps so dumps of other Defold games are not reported
---@field crash_extra_text_limit number Text limit for encoded native crash fields
---@field crash_user_field_names table<string, number>|nil Name-to-index mapping for crash user fields
---@field previous_crash_event table|nil Event overrides for previous native crash reports

---@class sentinel.Error
---@field message string|nil Error message
---@field traceback string|nil Error traceback
---@field source string|nil Error source
---@field fatal boolean|nil Whether the error is fatal
---@field tags table|nil Additional tags to include
---@field extra table|nil Additional extra data to include
---@field callback fun(id: string|nil, err_str: string|nil)|nil Called after the event is sent
---@field type string|nil Exception type, "LuaError" by default
---@field value string|nil Exception value, the message by default
---@field mechanism table|nil Sentry exception mechanism
---@field stacktrace_frames table[]|nil Prebuilt Sentry frames, oldest first
---@field fingerprint string|string[]|nil Sentry grouping fingerprint
---@field event_platform string|nil Sentry event platform, "other" by default
---@field previous_crash boolean|nil Marks the report of a previous native crash

---@class sentinel.Message
---@field message string The textual content of the message
---@field level string|nil "fatal", "error", "warning", "info" (default) or "debug"
---@field tags table|nil Additional tags to include
---@field extra table|nil Additional extra data to include
---@field callback fun(id: string|nil, err_str: string|nil)|nil Called after the message is sent

---@class sentinel.Event
---@field event_id string
---@field timestamp number
---@field platform string
---@field logger string
---@field sdk table
---@field release string|nil
---@field dist string|nil
---@field environment string|nil
---@field user table|nil
---@field tags table
---@field extra table|nil
---@field contexts table
---@field request table|nil
---@field level string|nil
---@field message string|nil
---@field exception table|nil
---@field fingerprint string[]|nil
---@field breadcrumbs table|nil

---@class sentinel.State
---@field initialized boolean
---@field previous_crash_checked boolean
---@field previous_crash_found boolean
---@field previous_crash_reported boolean
---@field previous_crash_skipped boolean
---@field last_status string
---@field last_status_success boolean
---@field last_event_id string|nil
---@field last_error string|nil
---@field cached_events number

---@class sentinel.Dsn
---@field protocol string
---@field public_key string
---@field long_host string
---@field host string
---@field port number
---@field path string
---@field project_id string
---@field base_url string
---@field envelope_uri string
---@field store_uri string
---@field request_uri string
---@field server string

---@class sentinel.CrashReport
---@field signum number|nil
---@field extra_data string|nil
---@field backtrace_json string
---@field backtrace_count number
---@field modules_json string
---@field module_count number
---@field sys_fields_json string
---@field user_fields_json string
---@field native_frames table[]|nil
---@field native_fingerprint string[]

---@class sentinel.GpuInfo
---@field context table|nil Sentry `contexts.gpu`
---@field defold_graphics table|nil Copy of graphics.get_adapter_info(), sent in `extra`

---@class sentinel.OutboxEntry
---@field id string Event id
---@field t number os.time() when cached
---@field json string JSON-encoded event

---@class sentinel.Outbox
---@field events sentinel.OutboxEntry[] Cached events, oldest first
---@field sending table<string, boolean> Event ids with a request in flight
---@field path string|nil Save file; nil when the cache is off
---@field dirty boolean Removals not yet written to disk
---@field flushing boolean A resend is in flight
---@field offline boolean The device reported no connection on the last tick
---@field backoff number Current retry backoff in seconds
---@field retry_at number socket.gettime() of the next retry
---@field timer hash|nil Retry timer handle
---@field resend_paused boolean Set by pause_resend; kept across init calls

local M = {
    engine_info        = sys.get_engine_info(),
    sys_info           = sys.get_sys_info({ ignore_secure = true }),
    app_path           = sys.get_application_path(),

    -- Counter and per-process salt that keep event ids unique without touching the game's math.randomseed.
    event_id_counter   = 0,
    event_id_salt      = tostring({}) .. tostring(os.time()) .. tostring(os.clock()) .. tostring(socket.gettime()),

    ---@type sentinel.State
    status             = {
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
    },

    ---@type sentinel.Config|nil
    config             = nil,
    ---@type sentinel.Dsn|nil
    dsn                = nil,
    -- Contexts that never change for the life of the process, built once in init.
    static_contexts    = nil,
    device_info        = nil,
    ---@type sentinel.GpuInfo|nil
    gpu_info           = nil,

    transactions       = {},
    rate_limited_until = 0,
    last_signature     = nil,
    breadcrumbs        = {},
    log_capture        = false,

    ---@type sentinel.Outbox
    outbox             = {
        events        = {},
        sending       = {},
        path          = nil,
        dirty         = false,
        flushing      = false,
        offline       = false,
        backoff       = 0,
        retry_at      = 0,
        timer         = nil,
        resend_paused = false
    }
}

return M
