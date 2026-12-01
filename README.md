[![Sentinel Cover](/.github/cover.jpg?raw=true)](https://github.com/indiesoftby/defold-sentinel)

# Sentinel: Sentry.io SDK for Defold

*This is an open-source project. It is not affiliated with Sentry.io.*

[Sentry.io](https://sentry.io/) is an error tracking system. It can track errors and performance issues in any language, framework, and library.

This Defold extension, Sentinel, implements **error tracking** for your **Lua code**. It can also report previous Defold native crash dumps through Defold's `crash` API when that API is available, and it can inject the JavaScript SDK to track HTML5 errors if you need that.

Sentry.io is a paid system, but it has a free plan for developers to track up to 5,000 errors per month. To the point, it was enough to track down all Lua errors in [Puffy Cat](https://poki.com/en/g/puffy-cat) during a test period and release a pretty polished game.

## Supported Platforms

| Platform | Status |
| -------- | ------ |
| Defold Lua errors (all platforms) | Supported ✅ |
| Browser (HTML5) | Loads JavaScript SDK to track non-Lua errors ☑️ |
| Defold native crash dumps | Reports previous crash dumps through Defold's `crash` API when available |
| GPU context | Adds portable Defold adapter data and best-effort desktop native GPU fields |
| Device context | Adds best-effort desktop CPU/RAM fields to `contexts.device` |
| Native minidump/Crashpad-style capture and full symbolication | Not Implemented ❌ |

## Changes in 1.4

Sentinel 1.4 follows the current [Sentry event protocol](https://develop.sentry.dev/sdk/data-model/event-payloads/). Most changes need nothing from you, but a few change how events look on the server:

- **Issues regroup once.** Lua and native-crash fingerprints no longer include the release, the environment or the project title, so the same error stays one issue across releases. After upgrading, existing errors open as new issues one time.
- **Static tags moved to contexts.** The `sys_info.*`, `engine_info.*`, `project.version` and `application_path` tags are gone. Their data is now in `contexts.os`, `contexts.device`, `contexts.app`, `contexts.runtime` and `contexts.culture`, and `application_path` is in `extra` (only when `infer_ip` is on). Saved searches, alerts or dashboards that filter on the old tags must be updated. The only static tag left is `engine.debug`.
- **Exception shape.** Lua errors have the type `LuaError` and the error message as the value, so the issue title is the message instead of the whole traceback. Errors from the Defold error handler use the mechanism `defold.error_handler`. If no Lua frames can be parsed, the raw traceback is in `extra.lua_traceback`.
- **Envelope endpoint.** Events are sent to `/api/<project>/envelope/` with `sentry_client=sentinel.defold/<version>`. The server's rate limits (`X-Sentry-Rate-Limits`, `Retry-After`, 429) are respected. Set `transport = "store"` for old self-hosted servers that have no envelope endpoint.
- **IP address.** With `infer_ip = true` (the default), events ask the server to record the sender's IP as `user.ip_address`. Set `infer_ip = false` to keep IP addresses out of events.
- **Event platform** is `"other"` instead of `"javascript"`, and events include an `sdk` block.
- **Offline caching.** Events that can't be sent (no connection, server error, 429) are saved to disk and resent later, in the same session or after a restart. A previous native crash is no longer lost when the app starts offline. See [Offline Caching](#offline-caching).
- **New options:** `before_send`, `sample_rate`, `dedupe`, `max_breadcrumbs`, `max_events_per_period`, `throttle_period`, `transport`, `infer_ip`, `offline_cache`, `max_cached_events`, `offline_cache_max_age`, `offline_cache_id`, `log_breadcrumbs`, `crash_app_id`. New functions: `sentry.set_user()`, `sentry.flush()`, `sentry.pause_resend()`.
- **Previous native crashes of other Defold games are not reported.** Dumps are marked with `crash_app_id`, which reserves the last crash user field. See [Previous Native Crash Reporting](#previous-native-crash-reporting).
- **HTML5 requests are no longer compressed** by default, because GlitchTip's CORS rules block the `Content-Encoding` header. See `compress_requests`.
- **Breadcrumbs.** Up to 100 are kept (was 10). `add_breadcrumb` copies your table instead of storing it, and keeps a `timestamp` you set.
- Tag keys and values are cut to 200 characters and kept on one line. Messages are cut to 8192 characters. `extra` values such as functions or vectors are sent as strings instead of breaking the JSON encoder.

## Installation & Usage

You can use Sentinel in your own project by adding this project as a [Defold library dependency](http://www.defold.com/manuals/libraries/).

Open your `game.project` file and in the dependencies field under project add the ZIP file of a [specific release](https://github.com/indiesoftby/defold-sentinel/releases).

### Init

```lua
local sentry = require("sentinel.sentry")

function init(self)
    sentry.init({
        -- The DSN tells the SDK where to send the events to.
        -- Example of the DSN url: https://a09cb15ea1224b7db88ff3681c0d574f@o43904.ingest.sentry.io/5395416
        dsn = sys.get_config_string("sentinel.sentry_dsn"),

        debug = sys.get_config_boolean("sentinel.sentry_debug", false),
        dry_run = sys.get_config_boolean("sentinel.sentry_dry_run", false),
        environment = sys.get_config_string("sentinel.sentry_environment", "production"),
        send_timeout = sys.get_config_number("sentinel.sentry_send_timeout", 30),

        -- Installs sys.set_error_handler() and captures uncaught Lua errors.
        set_error_handler = true,

        -- Loads and reports the previous Defold native crash dump on startup.
        load_previous_crash = sys.get_config_boolean("sentinel.sentry_load_previous_crash", true),

        -- Adds contexts.gpu and extra.defold_graphics to every event.
        collect_gpu_info = sys.get_config_boolean("sentinel.sentry_collect_gpu_info", true),
        gpu_extensions_limit = sys.get_config_number("sentinel.sentry_gpu_extensions_limit", 128),

        -- Adds contexts.device CPU/RAM data to every event.
        collect_device_info = sys.get_config_boolean("sentinel.sentry_collect_device_info", true),

        -- Tags and extra data are optional
        tags = {
            ["example_tag"] = "Example Tag Data",
        },
        extra = {
            ["example_extra"] = "Example Extra Data",
        },

        -- Optional. If omitted, Sentinel uses project.title@project.version.
        release = sys.get_config_string("sentinel.sentry_release", ""),

        -- Optional. Look at or change every event before it's sent; return nil to drop it.
        before_send = function(event)
            event.tags.store = "steam"
            return event
        end,

        -- Outgoing Sentry requests are compressed with Defold zlib/deflate by default
        -- (not on HTML5). Set this to false to send plain JSON instead.
        compress_requests = not html5
    })
end
```

### Breadcrumbs, Capturing Messages

```lua
--- Add breadcrumbs, add tags, extras, and capture messages:
sentry.add_breadcrumb(
    {
        category = "log",
        message = "Test breadcrumb message"
    })

sentry.set_tag("my_info", "Amount of gold")
sentry.set_extra("frametime", 100)
sentry.set_extra("cheater", true)

-- Identify the player in every following event. Pass nil to clear it.
sentry.set_user({ id = "12345", username = "player_one" })

sentry.capture_message(
    {
        message = "Test message",
        level = "info",
        -- Sentinel's Sentry client merges globally defined tags/extra with this data,
        -- i.e. you can add tags and extras for different kinds of messages and exceptions.
        extra = {
            example_extra_2 = "Hello!"
        }
    })
```

![Example Sentry Issue](/.github/example_sentry_issue.png?raw=true)

### Engine Log Breadcrumbs

Set `log_breadcrumbs = true` to add the engine's recent warnings and errors to each event, for example a missing resource or a message sent to an instance that doesn't exist. It is off by default.

```lua
sentry.init({
    dsn = "YOUR_DSN_URL",
    log_breadcrumbs = true
})
```

Each line becomes a breadcrumb with `level` `"warning"`, `"error"` or `"fatal"`, a `category` such as `"defold.gameobject"`, and the message text. They are merged with your own breadcrumbs by time, and `max_breadcrumbs` applies to the total. `before_send` sees them, so you can filter them there.

- **Only warnings and errors.** `print()`, `pprint()` and info lines are never recorded.
- **Release builds:** Sentinel raises the engine log level to warnings. Without that, a log listener makes the engine format every `print()` line even in release. With it, `print()` costs the same as with the option off. As a side effect, info lines no longer reach `log.txt` (`project.write_log`) or other log listeners in release. Debug builds keep the normal log level.
- **Memory:** the last 64 lines are kept in a fixed native buffer, read only when an event is captured.
- **Timing:** on desktop and mobile the engine delivers log lines on its log thread, so a line logged in the same frame as an error may arrive too late for that event.
- **Native crashes:** the buffer is in memory, so it doesn't survive a hard crash and isn't added to the previous native crash report.
- **Platforms:** needs the native extension (all supported platforms, including HTML5).

### Runtime State And Crash APIs

Sentinel keeps a small runtime state table for debugging and integrations:

```lua
if sentry.is_initialized() then
    local state = sentry.get_state()
    print(state.last_status, state.last_event_id, state.last_error)
end
```

`sentry.get_state()` returns a copy of:

```lua
{
    initialized = true,
    previous_crash_checked = true,
    previous_crash_found = false,
    previous_crash_reported = false,
    previous_crash_skipped = false, -- the dump belonged to another Defold game
    last_status = "Sentry initialized",
    last_status_success = true,
    last_event_id = "event-id",
    last_error = nil,
    cached_events = 0 -- events waiting in the offline cache
}
```

For native crash context, you can write Defold crash user fields by numeric index before or after `sentry.init()`:

```lua
sentry.set_crash_user_field(0, "my-game@1.0.0")
sentry.set_crash_user_field(1, "production")
sentry.set_crash_user_field(4, "entered_boss_room")
```

The last field (`crash.USERFIELD_MAX - 1`, index 31 by default) is reserved for `crash_app_id`; writing to it returns `false`.

After `sentry.init()`, you can also configure names for those fields:

```lua
sentry.init({
    dsn = "...",
    crash_user_field_names = {
        release = 0,
        environment = 1,
        last_event = 4,
        build_id = 5
    }
})

sentry.set_crash_user_field("last_event", "opened_inventory")
```

Desktop/debug crash helpers:

```lua
-- Writes a Defold crash dump for local testing. Restart the app to report it.
local ok, err = sentry.write_crash_dump()

-- Manually report the previous crash dump, if one exists and was not already checked.
local ok, err = sentry.report_previous_crash({
    tags = {
        source = "manual_debug"
    },
    callback = function(id, err)
        print(id, err)
    end
})
```

All `crash.*` calls are guarded. On platforms where Defold's `crash` module is missing or unavailable, these APIs return `false, err` instead of throwing.

### Lua Error Reporting

When `set_error_handler = true`, Sentinel installs `sys.set_error_handler()` and captures uncaught Lua errors.

Lua errors are sent as Sentry exception events with the type `LuaError`, the error message as the value, and parsed Lua stack frames. Sentinel also sets a custom fingerprint from the error type, file, function, and line so errors from different Lua locations do not group only by the message title. The fingerprint has no release, so the same error stays one issue across releases.

Errors captured by the Defold error handler are marked with:

```lua
mechanism = {
    type = "defold.error_handler",
    handled = false
}
```

Errors sent with `sentry.capture_exception()` use `type = "generic"` and `handled = not fatal`.

With `dedupe = true` (the default), an error that is identical to the previous event (same type, message and top frame) is dropped, so an error raised every frame is sent once.

The Sentry level remains `"error"` unless you explicitly pass `fatal = true` to `sentry.capture_exception()`.

### Previous Native Crash Reporting

When `load_previous_crash = true`, `sentry.init()` calls `sentry.report_previous_crash()` once during startup.

Previous Defold native crash reports are sent as fatal exception events with:

- message: `Previous Defold native crash`
- tag `kind = "defold_crash"`
- tag `platform = sys.get_sys_info().system_name`
- the same cached device and GPU context used by normal Lua events
- native stack frames generated from `crash.get_backtrace()`
- module-relative frame keys generated from `crash.get_modules()`, such as `ntdll.dll+0x9c6a1`: the module's file name without its install path
- a native crash fingerprint based on the signal and top native frames, without the release or the install path, so a crash stays one issue across releases and install folders. The game's own executable is called `app` in it, because the engine shortens long module paths (to 63 characters on Windows), which can cut the executable's name.
- always sent: `sample_rate` and `dedupe` don't apply to it
- only when the dump is this game's (see below)
- extras for `signum`, `extra_data`, `backtrace_json`, `backtrace_count`, `modules_json`, `module_count`, `sys_fields_json`, and `user_fields_json`

Defold games can share one crash dump file per user (on Windows `%APPDATA%\Defold\_crash`, whatever the project title), so a game could pick up another Defold game's crash. Sentinel marks each session's dump with `crash_app_id` (default: `project.title`) in the last crash user field. A dump marked by another app is not reported, and `get_state().previous_crash_skipped` is `true`. The engine deletes the dump when it is loaded, so the other game won't report that crash either. An unmarked dump (a crash before `sentry.init()`, or from an older Sentinel or a game without it) is reported, since there's no way to tell whose it is.

This improves grouping for previous Defold native crash reports. It is not full native symbolication: addresses stored only in extras are not enough for dSYM/PDB symbolication, and Defold's Lua `crash` API does not provide complete Sentry debug-image metadata here.

### GPU Context

By default, Sentinel collects GPU information once during `sentry.init()` and attaches it to every event. Portable data comes from Defold's `graphics.get_adapter_info()`. Desktop builds also expose `sentinel_native.get_gpu_info()` to collect best-effort active adapter strings and IDs from the native backend.

```lua
local gpu_info = sentinel_native.get_gpu_info()
if gpu_info then
    print("GPU: " .. gpu_info.name)
end
```

Whenever `get_gpu_info()` returns a table, `name` and `renderer` are non-empty strings. `get_gpu_info()` and `get_device_info()` collect their data on the first call and cache it, so calling them every frame (e.g. from a debug overlay) is cheap. Each call returns a fresh copy, and `get_device_info().free_memory` is always read live. Per platform:

The active graphics backend is queried first, then missing fields are filled from the OS. No GL or Vulkan library is linked: GL and Vulkan entry points are resolved at runtime from what the engine already loaded.

- **Windows**: OpenGL strings or a Vulkan physical-device query, depending on the backend. Then the DXGI adapter matching that GPU (by vendor/device ID) fills IDs, dedicated `memory_size` and `driver_version` for every backend, so all three report the same version: NVIDIA's release number (e.g. `"582.78"`, from Windows' `32.0.15.8278`), the Windows driver version for other vendors (e.g. Intel `"31.0.101.2115"`). With OpenGL, `name` drops NVIDIA's `/PCIe/SSE2` suffix and `vendor_name` is the short vendor name (`"NVIDIA"`, not `"NVIDIA Corporation"`); `renderer` keeps the raw GL string. DirectX uses the default DXGI adapter and reports its highest Direct3D feature level (e.g. `"12_1"`) as `version`.
- **macOS / iOS**: OpenGL (ES) strings, or the Metal default device for Metal and Vulkan (MoltenVK).
- **Linux**: OpenGL strings or a Vulkan physical-device query (name, IDs, API and driver version). Missing fields come from `/sys/class/drm`: PCI IDs, kernel `driver`, `/sys/module/<driver>/version` and, as a last resort, a name from `pci.ids`. On multi-GPU systems, the DRM card matching the active adapter is preferred, then the `boot_vga` card.
- **Android**: OpenGL ES strings or a Vulkan physical-device query.
- **HTML5**: WebGL vendor/renderer from a short-lived WebGL context (works for the WebGL and WebGPU backends). Chromium and Safari need `WEBGL_debug_renderer_info` for the real renderer; Firefox returns a bucketed name such as `"Intel(R) HD Graphics 400, or similar"`. `api_type` is `"WebGL"` or `"WebGPU"`.

Events include normalized Sentry GPU data in `contexts.gpu`, including `name`, `vendor_name`, `vendor_id`, `id`, `device_id`, `version`, `driver_version`, `api_type`, `memory_size`, `max_texture_size`, `supports_compute_shaders`, and `supports_draw_call_instancing` when available.

Verbose Defold adapter data is stored in `extra.defold_graphics`: `family`, `version_major`, `version_minor`, `limits`, `features`, `extensions`, `extensions_count`, and `extensions_truncated`. `gpu_extensions_limit` defaults to `128` to keep payloads bounded. Set `collect_gpu_info = false` to disable this collection.

Sentinel only adds low-cardinality GPU tags: `gpu.api_type`, `gpu.vendor_name`, and `gpu.vendor_id`. Full renderer names are not tagged unless your app adds its own tag.

### Device Context

By default, Sentinel collects best-effort desktop CPU/RAM information through `sentinel_native.get_device_info()` during `sentry.init()` and attaches it to every event as `contexts.device`.

Device fields follow Sentry's device context schema when available: `arch`, `memory_size`, `free_memory`, `processor_count`, `cpu_description`, and `processor_frequency`. Availability differs per platform:

- **Windows, macOS, Linux**: all fields.
- **Android**: all fields. `cpu_description` comes from `/proc/cpuinfo` or the SoC system properties (e.g. `"QTI SM8550"`), and `processor_frequency` is the highest core's maximum frequency.
- **iOS**: `arch`, `cpu_description` (CPU brand string, or the model identifier such as `"iPhone15,2"`), `processor_count`, `memory_size`, `free_memory`.
- **HTML5**: `arch` (`"wasm"`), `processor_count`, and `memory_size` only where `navigator.deviceMemory` exists (Chromium). Browsers expose no CPU name or free memory.

Only `get_gpu_info().name`/`renderer` are guaranteed; check other fields for `nil`. `memory_size` and `free_memory` are bytes. Static fields are cached during init; `free_memory` is refreshed when each event is created, so previous native-crash reports contain current startup memory rather than historical crash-time memory.

Sentinel does not add CPU/RAM tags. Set `collect_device_info = false` to disable this collection.

### Configuration Options

`sentry.init()` accepts:

```lua
{
    dsn = "YOUR_DSN_URL",
    debug = false,
    dry_run = false,
    transport = "envelope",      -- or "store" for old self-hosted servers
    compress_requests = true,    -- false on HTML5
    infer_ip = true,             -- let the server record the sender's IP as user.ip_address
    sample_rate = 1,             -- fraction of events to send, 0 to 1
    dedupe = true,               -- drop an event identical to the previous one
    before_send = nil,           -- function(event) return event (or nil to drop) end
    max_breadcrumbs = 100,
    log_breadcrumbs = false,     -- add engine warnings and errors as breadcrumbs
    max_events_per_period = 10,  -- client-side throttle...
    throttle_period = 300,       -- ...per this many seconds
    offline_cache = true,        -- save events and resend them when sending fails
    max_cached_events = 30,
    offline_cache_max_age = 2592000, -- 30 days, in seconds
    offline_cache_id = "project-title", -- sys.get_save_file() folder; only ASCII letters, digits, "_" and "-" are kept
    crash_app_id = "project-title", -- marks this game's native crash dumps; dumps of other Defold games are not reported
    collect_gpu_info = true,
    gpu_extensions_limit = 128,
    collect_device_info = true,
    gameanalytics = false,
    send_timeout = 30,
    set_error_handler = true,
    load_previous_crash = true,
    release = "project-title@project-version",
    dist = "optional-dist",
    environment = "production",
    user = {},
    tags = {},
    extra = {},
    crash_extra_text_limit = 8192,
    crash_user_field_names = {},
    previous_crash_event = {}
}
```

`release` is optional. If it is missing or empty, Sentinel defaults to:

```lua
sys.get_config_string("project.title") .. "@" .. sys.get_config_string("project.version")
```

`previous_crash_event` can override or extend the generated previous-crash event:

```lua
sentry.init({
    dsn = "...",
    previous_crash_event = {
        tags = {
            channel = "steam"
        },
        extra = {
            startup_phase = "boot"
        },
        callback = function(id, err)
            print("Previous crash:", id, err)
        end
    }
})
```

An event goes through these steps, and the capture callback gets `nil, reason` when one of them drops it:

1. Server rate limit (`"Rate limited by server"`): set from the server's `X-Sentry-Rate-Limits` or `Retry-After` headers, or 60 seconds after a 429.
2. `dedupe` (`"Duplicate of the previous event"`).
3. `sample_rate` (`"Dropped by sample_rate"`).
4. Client-side throttle (`"Too many events, throttled"`): at most `max_events_per_period` events per `throttle_period` seconds.
5. `before_send` (`"Dropped by before_send"`): it gets a copy of the event and returns the event to send, or `nil` to drop it. If it raises an error, the original event is sent.

A previous native crash skips `dedupe` and `sample_rate`.

### Offline Caching

With `offline_cache = true` (the default), an event that can't be sent is saved to disk (`sys.get_save_file(offline_cache_id, "sentinel_outbox")`, IndexedDB on HTML5) and resent later:

- **No connection, timeout, 5xx or 429:** cached. The capture callback gets the error with `", cached for retry"` appended.
- **Any other error (400, 401/403, 413):** not cached, because sending it again can't succeed.

A send that succeeds never touches the disk. If the app is killed while a request is in flight, that one event is lost.

Cached events are resent oldest first, one per second, so coming back online in the middle of a game doesn't cause a burst of requests. A resend costs well under 1 ms (measured on an M2 Pro). The cache file is not rewritten after each resend: only when the cache is empty, or when resending stops on a failure. If the app quits in between, already sent events are sent again with the same id and Sentry drops the duplicates. Resends start:

- when `sentry.init()` runs, so events from an offline session are sent on the next launch;
- after any successful send;
- by a retry timer: 30 seconds after a failure, doubling up to 5 minutes. On mobile, it waits while `sys.get_connectivity()` reports no network and retries as soon as the network is back;
- when you call `sentry.flush()`.

To keep resends out of a level where every millisecond counts, pause them:

```lua
sentry.pause_resend(true)  -- before the level
-- ...
sentry.pause_resend(false) -- after the level; resending continues on the next tick
```

While paused, new events are still sent as usual, and those that fail are still cached. It can be called before `sentry.init()`.

Resent events keep their original id and timestamp. They don't go through `dedupe`, `sample_rate`, the throttle or `before_send` again, and the capture callback is not called again. While the server's rate limit is active, nothing is resent.

The cache keeps at most `max_cached_events` events and about 400 KB of data, and drops events older than `offline_cache_max_age`. The oldest events are dropped first. Nothing is cached when `dry_run = true`.

A previous native crash is the one event saved before it is sent, because its dump is released right after. A crash is still reported if the next launch is offline.

Notes:

- The retry timer belongs to the script that calls `sentry.init()`. Call it from a script that lives for the whole game (for example a main or loader script). If that script is deleted, cached events are still sent on the next init and after the next successful send, back to back instead of one per second.
- On HTML5, a request blocked by CORS looks the same as no connection, so those events stay cached until they expire. Check the browser console if `cached_events` keeps growing.

Capture callbacks are protected with `pcall()`, so a callback error will not break the HTTP response path. Successful sends update `get_state().last_event_id`; request/decode/status failures update `get_state().last_error`.

### The `game.project` Settings:

```ini
[project]
title = my_game
version = 1.0.0

[sentinel]
sentry_dsn = YOUR_LUA_OR_DESKTOP_DSN_URL_FROM_SENTRY_IO
sentry_dsn_html5 = YOUR_HTML5_DSN_URL_FROM_SENTRY_IO
sentry_environment = production
sentry_enabled = 1
sentry_debug = 0
sentry_dry_run = 0
sentry_send_timeout = 10
sentry_load_previous_crash = 1
sentry_collect_gpu_info = 1
sentry_gpu_extensions_limit = 128
sentry_collect_device_info = 1

# Optional overrides
# sentry_release = my_game@1.0.0
# sentry_build_id = steam-1234
```

`sentry.lua` itself only requires a DSN passed to `sentry.init()`. The `sentinel.*` keys are a convenient project-level convention used by the example test script and by your own integration code.

Setting the `sentinel.sentry_dsn_html5` option initializes Sentry JavaScript SDK in the HTML5 template ([take a look at how it's done](https://github.com/indiesoftby/defold-sentinel/blob/main/sentinel/manifests/web/engine_template.html#L3)). The Lua SDK uses `sentinel.sentry_dsn` when your code passes it to `sentry.init()`.

`sentinel.sentry_release` is optional. If it is omitted, Sentinel uses `project.title@project.version`.

Sentinel compresses Lua `http.request` payloads with Defold's `zlib.deflate()` by default and sends them with
`Content-Encoding: deflate`. Set `compress_requests = false` in `sentry.init()` if you need to disable request
compression.

On HTML5, compression is off by default. A browser can only send `Content-Encoding` to another origin when the server's
CORS preflight allows that header. sentry.io allows it, but GlitchTip (and possibly other self-hosted servers) doesn't,
and the browser then blocks the request. Only set `compress_requests = true` on HTML5 if your server allows it.

Sentinel collects GPU context by default. Set `collect_gpu_info = false` in `sentry.init()` to disable it, or lower
`gpu_extensions_limit` if you want smaller event payloads.

Sentinel collects desktop CPU/RAM device context by default. Set `collect_device_info = false` in `sentry.init()` to
disable it.

### Desktop Test Script

The example project includes `/example/test.script` and attaches it in `/example/main.collection` for local desktop validation. It is a debug harness, not a required SDK helper.

It reads the `sentinel.*` keys from `game.project`, initializes `sentinel.sentry`, and exposes these inputs:

| Input | Action |
| ----- | ------ |
| `M` | send a test message |
| `E` | trigger a delayed Lua error |
| `D` | write a Defold crash dump; restart the app to report it |
| `R` | manually report the previous crash dump |
| `S` | print `sentry.get_state()` |
| touch/click | send a test message |

For runs without a keyboard, `sentinel.autotest` lists steps that run one second apart: `message`, `error`, `warn` (makes the engine log an error, for log breadcrumbs), `crashdump`, `report`, `state`, `gpu`, `flush`, `pause`, `unpause`, `wait:N` and `quit`. Pass it and any other key on the command line, so `game.project` stays unchanged. This works with debug and release builds:

```sh
dmengine.exe build/default/game.projectc --config=sentinel.sentry_dsn=https://key@offline.invalid/1 --config=sentinel.autotest=message,error,wait:3,state,quit
```

Two optional keys are passed to `sentry.init()`: `sentinel.sentry_log_breadcrumbs` and `sentinel.sentry_offline_cache_id`.

Before releasing the example or using the library in a real game, replace test DSNs and either remove this script or point the collection back to your production script.

### GameAnalytics Compatibility

Only one [`sys.set_error_handler`](https://defold.com/ref/sys/#sys.set_error_handler:error_handler) callback can be set. To track Lua errors both in GameAnalytics and Sentinel, use the option, i.e. Sentinel will send captured errors to both, Sentry and GameAnalytics:

```lua
sentry.init({
    --
    -- ... your config ...
    --
    gameanalytics = true
})
```

Plus, look into the `sentinel/sentry.lua` module to find all available configuration options!

## Credits

Artsiom Trubchyk ([@aglitchman](https://github.com/aglitchman)) is the current Sentinel owner within Indiesoft and is responsible for the open source repository.

This project uses the source code of [rxi's JSON](https://github.com/rxi/json.lua). 

Queen's Guard image is by [Chanut is Industries](https://thenounproject.com/chanut-is/).

### License

MIT license.
