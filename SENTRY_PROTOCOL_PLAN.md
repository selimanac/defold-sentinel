# Sentry protocol review & fixes for `sentinel/sentry.lua`

## Context

You asked me to check our Sentry usage against https://docs.sentry.io/api/. That page documents Sentry's management REST API (organizations, projects, …) and plays no part in sending events. What `sentry.lua` actually speaks is the **ingestion protocol**, documented at develop.sentry.dev (envelopes, transport, rate limiting, event payloads). I compared the code against that protocol and found the problems below. You approved every change in the review questions: platform/IP, fingerprints, tags→contexts, envelope endpoint, `before_send`/`sample_rate`, dedupe, `set_user` and configurable limits.

### Findings (current → problem)

| # | Code today | Problem (per develop.sentry.dev / docs.sentry.io) |
|---|---|---|
| 1 | POSTs to `/api/<id>/store/` (`parse_dsn`) | Docs: "Sending event payloads to the `/api/{PROJECT_ID}/store/` API endpoint is deprecated." Use `/api/<id>/envelope/`. |
| 2 | `request_callback` treats every non-200 the same | No handling of `429`, `Retry-After` or `X-Sentry-Rate-Limits`. The SDK "MUST NOT attempt sending until Retry-After" and should respect `X-Sentry-Rate-Limits` even on 200. Missing headers on a 429 means a 60 s backoff. `413` (too large) isn't reported clearly. |
| 3 | `event.platform = "javascript"` hack to get the user's IP | The documented way is `user.ip_address = "{{auto}}"` plus `sdk.settings.infer_ip = "auto"`. `javascript` also makes the server treat the User-Agent OS as the device OS and applies JS processing. Use `"other"`; native crashes keep `"c"`. |
| 4 | No `sdk` interface; query has no `sentry_client` | `sdk.name`/`sdk.version` are required by the SDK spec. `sentry_client` is recommended. |
| 5 | `STATIC_TAGS`: `application_path`, `engine_info.*`, `sys_info.*` (incl. HTML5 `user_agent`) | Tags are limited to 200 chars, so the user agent overflows. `application_path` contains the user's home path, which is PII and high-cardinality. This data belongs in the `os`/`device`/`app`/`runtime` contexts, which Sentry turns into tags itself. `contexts.device` is also sent without its required `name`. |
| 6 | `merge_kv` calls `tostring()` on everything and has no length limits | Tags need the 200-char key/value limit and must be single-line. `extra` gets flattened to strings, so nested tables are lost. |
| 7 | Fingerprints include release, environment and project title (`make_exception_fingerprint`, `build_native_crash_fingerprint`) | Every release creates a new issue for the same bug, which breaks regression detection and "first seen in release". |
| 8 | Lua exception: `type = message`, `value = traceback` | The spec says `type` = exception class and `value` = message. The current titles are the whole traceback. Manual captures use `err.source` (a filename) as `mechanism.type`; the spec says user captures use `"generic"`. |
| 9 | `add_breadcrumb` mutates the caller's table; the shared array is sent by reference; hardcoded max 10 | The shared table leaks between events. The SDKs default to 100 breadcrumbs, and the documented shape is `{values=[...]}`. |
| 10 | `generate_event_id`: Defold `hash` of time + unseeded `math.random` | Low entropy: two devices with the same timestamp collide, and Sentry drops duplicate IDs. The spec wants lowercase-hex UUID4. |
| 11 | Throttle hardcoded to 10 per 300 s; message says "per minute" | Wrong text, not configurable. One error repeating every frame fills all 10 slots and blocks other errors for 5 minutes. |
| 12 | No `before_send`, `sample_rate`, `set_user` | These are standard SDK features. |
| 13 | `capture_message` doesn't limit message length | The message limit is 8192 chars. |

## Implementation (all in `sentinel/sentry.lua` unless noted)

### Transport
- `parse_dsn`: build both `envelope_uri` (`<path>api/<id>/envelope/`) and `store_uri`. New config `transport = "envelope" | "store"`, default `"envelope"`; `"store"` stays as a fallback for old self-hosted servers.
- New `build_envelope(event_id, json_str)`: header `{"event_id":…, "sent_at": os.date("!%Y-%m-%dT%H:%M:%SZ"), "sdk":{…}}`, then `\n`, then item header `{"type":"event","length":<#json_str bytes>}`, then `\n`, then the event JSON. Content type is `application/x-sentry-envelope`. Compression stays as is: `compress_post_data` applies to the whole body.
- Query string: `sentry_version=7&sentry_key=…&sentry_client=sentinel.defold/<VERSION>`.
- **Rate limits.** New `M.rate_limited_until` (event categories `error`/`default`/all) and `parse_rate_limit_headers(headers)`:
  - Read `resp.headers["x-sentry-rate-limits"]`, format `retry_after:categories:scope:…`, comma-separated. Only entries whose categories are empty or include `error`/`default` apply.
  - On a 429 without that header, use `retry-after` (seconds), else 60 s.
  - Run on every response, 200 included.
  - `capture_*` checks the limit first and fails fast with `"Rate limited by server"`, without building the event.
- `request_callback`: accept 200; map 413 to `"Event too large"`; in debug mode, log the response body on errors.

### Event building (`new_event` and helpers)
- `generate_event_id`: hash an entropy string (`socket.gettime()`, `os.clock()`, a per-process counter, `tostring({})`, `math.random()`). Emit 32 lowercase hex chars and set the UUID4 version/variant nibbles. The global `math.randomseed` stays untouched so the game's RNG isn't affected.
- `platform = "other"` (crash path still overrides it with `"c"`). Add `sdk = {name="sentinel.defold", version=VERSION, settings={infer_ip = infer_ip and "auto" or "never"}}`.
- **User / IP.** New config `infer_ip`, default `true`, which keeps today's behavior of recording the IP. When set, `user.ip_address` defaults to `"{{auto}}"`. The event gets a copy of `M.config.user`.
- **Contexts.** Replace `STATIC_TAGS` with `STATIC_CONTEXTS`, computed once:
  - `os`: name and version (non-HTML5).
  - `device`: `name` (`device_model` or `system_name`), `model`, `manufacturer`. Merged with the native device info that `apply_device_info` already adds.
  - `app`: `app_name` = project.title, `app_version` = project.version, `app_build` = dist.
  - `runtime`: name `Defold`, `version` = engine version, `build` = sha1.
  - `culture`: `locale` = language-territory.
  - HTML5 keeps `event.request` for the user agent.
  - `application_path` goes only into `extra`, and only when `infer_ip`/PII is enabled.
  - The only static tag kept is `engine.debug`.
- **Tags:** a new `sanitize_tag(key, value)` (tostring, collapse newlines, truncate key and value to 200 chars) replaces `merge_kv` for tags. Reuse `set_tag_field` for this.
- **Extra:** a new `sanitize_extra(value, depth)` keeps strings, numbers, booleans and tables (depth ≤ 8) and converts only userdata/functions to strings. It replaces `merge_kv` for `extra`.

### Exceptions & grouping
- `make_exception_value`: `type = err.type or "LuaError"`, `value = trim_text(err.value or err.message, 8192)`. When no frames parse from the traceback, the raw traceback goes to `extra.lua_traceback`.
- `mechanism`: `error_handler` gets `{type="defold.error_handler", handled=false}`. Manual `capture_exception` gets `{type="generic", handled=not fatal}`. `source` stays a tag.
- `make_exception_fingerprint`: drop the release, giving `{"lua", type, filename, function, lineno}`.
- `build_native_crash_fingerprint`: drop project title, release and environment, giving `{"native", signum, frames…}`.
- **Dedupe** (config `dedupe = true`): remember the signature of the last captured exception (type, value, top frame file and line). Drop an identical one right after it with `"Duplicate event dropped"`. Previous native crash reports are never deduped.

### Pipeline & public API
- `capture_exception` / `capture_message` order:
  1. initialized?
  2. server rate limit
  3. dedupe (exceptions only)
  4. `sample_rate` (config, default 1.0; `math.random() < rate`; previous native crash reports exempt)
  5. client throttle
  6. build event
  7. `before_send(event, hint)`, called with pcall: `nil` drops the event, an error sends the original and logs the problem
  8. encode
  9. send

  Shared code moves into one `process_and_send(event, hint, callback)` so the two functions stop duplicating it.
- Throttle: config `max_events_per_period` (default 10) and `throttle_period` (default 300 s). Message becomes `"Too many events, throttled"`.
- Breadcrumbs: config `max_breadcrumbs` (default 100). `add_breadcrumb` copies the table and sets `timestamp` only if missing. Events get `breadcrumbs = {values = shallow copy}`.
- `capture_message`: `trim_text(message, 8192)`.
- New `M.set_user(user)`; `nil` clears it.
- `VERSION` becomes `1.4.0`.

### Docs
- `README.md`:
  - New options: `transport`, `infer_ip`, `sample_rate`, `before_send`, `dedupe`, `max_breadcrumbs`, `max_events_per_period`, `throttle_period`.
  - New API: `set_user`.
  - A **"Changes in 1.4"** note: issues regroup once (platform and fingerprint change); the `engine_info.*`/`sys_info.*`/`application_path` tags moved to contexts, so saved searches and alerts need updating.
- Update the `M.init` doc comment.

## Files
- `sentinel/sentry.lua`: all logic above.
- `README.md`: docs.
- `example/test.script`: only a temporary verification snippet; reverted afterwards.

## Verification
Run everything through the running editor's HTTP API (`/command/run` for Linux, `/bob` + headless Firefox for HTML5), as before. `game.project` already has `sentry_debug = 1`, which prints the JSON payload.

1. **Envelope send.** Add a temporary `sentry.capture_message(...)` and a `sentry.capture_exception{message=…, traceback=debug.traceback()}` to `init` in `example/test.script`, then run on Linux. In the console, check:
   - The URL ends in `/envelope/?…&sentry_client=…`.
   - The body has the envelope header, the item header with the correct `length`, `platform:"other"`, `sdk`, `user.ip_address:"{{auto}}"`, contexts `os/device/app/runtime/culture/gpu`, no `sys_info.*` tags, and `breadcrumbs.values`.
   - The callback receives an event id, i.e. GlitchTip accepted it with a 200.
2. **Store fallback:** set `transport = "store"` and check it still gets a 200 with an id.
3. **Lua error path:** schedule an error with the existing `trigger_test_lua_error` (call it from `init` temporarily). Check `type:"LuaError"`, the value is the message, frames parse, and the fingerprint has no release. Trigger the same error twice in a row and check the second is logged as a dedupe drop.
4. **Rate limit:** in the same temporary snippet, call the internal header parser through a debug hook (`M._parse_rate_limit_headers`, exposed only for tests) with sample `X-Sentry-Rate-Limits` / `Retry-After` values. Confirm the next capture fails fast with "Rate limited by server".
5. **`before_send` / `sample_rate`:**
   - `before_send` returning nil → event dropped.
   - `before_send` that edits a tag → the edit shows up in the payload.
   - `sample_rate = 0` → dropped.
   - The previous native crash report is still sent: press D, restart, and check the report arrives. This needs a manual restart, so I'll ask you to do it or skip it.
6. **HTML5:** bundle with `/bob` and run in headless Firefox. Check the payload has `request.headers.User-Agent`, no oversized tags, and a 200 response with an id.
7. Revert the temporary snippet in `example/test.script`.

## Native extension checks still open (not tied to the Lua changes)

Already verified on Linux (2026-11-30, Intel HD 530 + NVIDIA GTX 960 / driver 580.178.04):
- OpenGL and Vulkan on both GPUs. The right card is picked, and `driver_version` is correct (sysfs on OpenGL, Vulkan's packed version on NVIDIA Vulkan).
- Caching: 1000 calls take ~1.5 ms.
- `free_memory` matches `MemAvailable`.
- HTML5 runs in headless Firefox.
- Windows, Android, iOS and macOS compile.

To check on macOS (and on devices where available):
1. **macOS runtime.**
   - `get_gpu_info()` on Metal returns the name, Apple vendor and memory size. Vulkan (MoltenVK) goes through the same Metal path.
   - If you have a build with the OpenGL backend: it returns the GL strings.
   - `get_device_info()` returns arch, CPU brand, core count, memory and live `free_memory`.
2. **Previous native crash report, end to end.**
   1. Press **D** to write a dump.
   2. Quit and restart. `load_previous_crash` should report it once.
   3. Confirm the event arrives in GlitchTip with `level: fatal`, native frames, and a fingerprint without release/env (after the plan's fingerprint fix).
   4. Restart again; it must not be reported twice.
3. **Cache reset on reboot.** Call `sys.reboot()` (e.g. temporarily from a key in `example/test.script`). After the reboot, `get_gpu_info()`/`get_device_info()` must still return tables. That confirms `FinalizeSentinel` released the old registry refs and the new Lua state collects fresh data.
4. **Horde mower SYS tab.**
   1. Run **Project ▸ Fetch Libraries** in horde mower.
   2. Open the debug panel's SYS tab on macOS (Metal) and on HTML5. No Lua errors or ImGui "Missing End()" aborts; missing fields show `n/a`.
5. **Windows and Android/iOS devices** when you have them. Windows: the crash you mentioned, plus `driver_version` from DXGI. Mobile: GPU name from GLES/Vulkan/Metal, and Android `cpu_description` from SoC properties.
6. **Low priority, Linux only:** the `pci.ids` name fallback (temporarily make the GL/Vulkan lookup return false).
