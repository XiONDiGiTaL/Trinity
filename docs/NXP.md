# NXP ABI guide

NXP is the versioned C ABI at the center of Trinity. It lets one plugin source target EmblemWeave, fefw-recomp and ObeliskChamber without making the three hosts share a UI toolkit or a launcher.

NXP v1 is deliberately small. It covers host discovery, logging, a native panel, settings, plugin-scoped files, a frame callback and optional host services (`nxp.notice`, `nxp.input`, `nxp.capture`, `nxp.render`, `nxp.graphics` and game language where a host implements them). It does not expose game memory, GPU handles or gameplay hooks. Those remain host capabilities and a future optional interface.

The separate [`trinity.registry`](REGISTRY.md) service is the optional plugin-to-plugin interface registry. It is not another NXP host interface; plugins reach it through `host->get_interface(host, "trinity.registry", 1)` or the exported `trinity_get_interface` function.

## 1. Entry point

A plugin exports one function:

```c
const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);
```

The host calls it once during load, then checks:

- `desc != NULL`;
- `desc->abi_version == NXP_ABI_VERSION`;
- `desc->size >= NXP_PLUGIN_DESC_V1_SIZE`;
- `desc->init != NULL`.

Only then does the host call `desc->init(host)`.

If the module also exports `nxmod_early`, the legacy loader calls it immediately after load, before the first frame. The compatibility adapter can call the appended descriptor `early` callback from that path; see section 10.

A host that supports orderly shutdown calls `desc->shutdown()` once. A plugin must also tolerate process exit without shutdown. The current loader never unmaps a plugin DLL.

## 2. Descriptor

```c
typedef struct NxpPluginDesc {
    uint32_t abi_version;
    uint32_t size;
    const char* id;
    const char* name;
    const char* version;
    const char* description;
    int (*init)(const NxpHostApi* host);
    void (*shutdown)(void);
    /* Appended after the original v1 descriptor. May be NULL. */
    int (*early)(const NxpHostApi* host);
} NxpPluginDesc;
```

The strings are static and remain valid for the module's lifetime. `id` is a stable identifier such as `org.xion.trinity.core`, not a display name.

`NXP_PLUGIN_DESC_V1_SIZE` remains the original layout ending at `shutdown`. `NXP_PLUGIN_DESC_V1_EARLY_SIZE` includes the appended `early` member. A host must accept both sizes and must check `size >= NXP_PLUGIN_DESC_V1_EARLY_SIZE` before reading `early`. The original ABI version is unchanged; this is an append-only descriptor extension.

`early` runs after the module is loaded but before the game's file system and first frame. It may use logging, settings, files and `get_interface`; it should not add a panel or mutate game state. Returning nonzero declines the plugin, just as a nonzero `init` does.

## 3. Host table

```c
typedef struct NxpHostApi {
    uint32_t abi_version;
    uint32_t size;
    const char* host_id;
    const char* host_name;
    const char* host_version;
    const char* plugin_dir;
    uint32_t capabilities;
    NxpLogFn log;
    NxpGetInterfaceFn get_interface;
} NxpHostApi;
```

`host_id` values currently observed:

- `emblemweave`
- `fefw-recomp`
- `obelisk-chamber`

A compatible host may use another id. Plugins must use capabilities for behaviour, not the host name.

`plugin_dir` is the absolute directory the host loaded the module from. It is UTF-8. A plugin should use `nxp.files` for relative asset access rather than concatenate paths.

`get_interface` is authoritative. Capability bits are a cheap first look.

## 4. Interface lookup

```c
const void* nxp_get_interface(const NxpHostApi* host,
                              const char* name,
                              uint32_t version);
```

A host returns a table whose first two members are `size` and `version`, or `NULL`. Names are ASCII and case-sensitive. A request for a version the host does not implement returns `NULL`; the plugin must degrade.

Version 1 interfaces:

| Name | Table | Functions |
| --- | --- | --- |
| `nxp.ui` | `NxpUiApi` | `panel_add`, `panel_visible` |
| `nxp.settings` | `NxpSettingsApi` | `get_int`, `set_int`, `get_string`, `set_string`, `flush` |
| `nxp.files` | `NxpFileApi` | `read_file`, `write_file` |
| `nxp.frame` | `NxpFrameApi` | `on_frame` |
| `nxp.host` | `NxpHostInfoApi` | host id, name, version, ABI version and capabilities |
| `nxp.nxmod` | `NxModApi` (the host's exact table) | hooks, guest calls, memory, file edits and the v6 `get_interface` where present |
| `nxp.input` | `NxpInputApi` | `hold`, `release`, and the optional `mouse_delta`, `pad`, `key_down` |
| `nxp.capture` | `NxpCaptureApi` | `request_png`, `status` |
| `nxp.notice` | `NxpNoticeApi` | `post` — host-rendered, thread-safe player notices; optional, fall back to `log` |
| `nxp.render` | `NxpRenderApi` | host-owned frame effects |
| `nxp.graphics` | `NxpGraphicsApi` | `capabilities`, `info`, `stats` — read-only graphics state and frame timing |
| `trinity.registry` | `TrinityRegistryApi` | `provide`, `lookup`, `withdraw`, `list`, `generation`, `result_text`, `check_name`, `withdraw_provider` |

`nxp.host` v1 is `NxpHostInfoApi`: `uint32_t size`, `uint32_t version`,
`uint32_t api_version`, `uint32_t abi_version`, then `host_id`, `host_name`,
`host_version` and a final `uint32_t capabilities`. `api_version` is the
underlying `NxModApi` version, `0` when the host has none. Its v1 size is
`NXP_HOST_INFO_API_V1_SIZE` (`offsetof(capabilities) + sizeof(uint32_t)`). The
pointers are host-owned and stay valid for the process lifetime.

`game_language` is appended after `capabilities` without a version bump, the
same way `NxpPluginDesc.early` was appended: a reader must check
`size >= NXP_HOST_INFO_API_V1_LANGUAGE_SIZE` before touching it, and a host that
does not know the language publishes the shorter size or leaves the member
`NULL`. The value is the language the **game** is configured to use — never the
operating system locale, which can differ and is not what the game's own text
uses.

Supported values are the canonical tags in `nxp.h`, one per language a
Nintendo title can be launched with. That is the set the reference runtimes
already read: fefw-recomp's `nxrt::Language` follows the `nn::settings` order
(`services.h`), and the launcher's `system.language` is reported to the runtime
through `nn::oe`. A host with a numeric console language maps it instead of
formatting its own spelling.

| Tag | Nintendo language | Tag | Nintendo language |
| --- | --- | --- | --- |
| `ja-JP` | Japanese | `zh-TW` | Taiwanese |
| `en-US` | AmericanEnglish | `en-GB` | BritishEnglish |
| `fr-FR` | French | `fr-CA` | CanadianFrench |
| `de-DE` | German | `es-419` | LatinAmericanSpanish |
| `it-IT` | Italian | `zh-Hans` | SimplifiedChinese |
| `es-ES` | Spanish | `zh-Hant` | TraditionalChinese |
| `zh-CN` | Chinese | `pt-BR` | BrazilianPortuguese |
| `ko-KR` | Korean | `nl-NL` | Dutch |
| `pt-PT` | Portuguese | `ru-RU` | Russian |

Comparison is case-insensitive (`en-us` is `en-US`), per BCP-47. `nxp_language_known()`
returns 1 for exactly these tags and 0 for `NULL`, an empty string and anything
else, so a plugin has one portable check.

Fallback, in order: the tag the host reports; otherwise the plugin's own
default. A host never substitutes the OS locale for an unknown game language,
and a plugin must not either — a German Windows install running the game in
English is normal. Because the member is append-only, a host built before this
field existed stays valid: it publishes `NXP_HOST_INFO_API_V1_SIZE`, readers see
the short size and take the default path. `NXP_CAP_GAME_LANGUAGE` is advisory and
must not be the only check; a host may know the language and leave the bit clear
while older builds catch up.

**Host status.** The compatibility adapter reports `NULL` (unknown): `NxModApi`
has no language member, and reading a config file or the OS locale on the
runtime's behalf would be a guess. A native adapter fills the field from its own
`nn::oe` value.

## 4.0 `nxp.notice` (optional)

A code mod sometimes needs to tell the player that background work finished,
failed or cannot run. The shared NXP contract is `nxp.notice`; on an NxModApi 7
host the same host queue is reached through the appended `NxModApi::notice`
callback. The mod submits text while the host owns rendering, placement, timing,
duration, queueing and shutdown. A mod never creates a window, never draws into
the frame and never hooks Vulkan.

```c
typedef struct NxpNoticeApi {
    uint32_t size;
    uint32_t version;
    void (*post)(int level, const char* text);
} NxpNoticeApi;
```

Check `NXP_CAP_NOTICE` as a hint and `get_interface(host, "nxp.notice", 1)` as the
authority. Validate the table in size-first order: check `table->size >=
NXP_NOTICE_API_V1_SIZE` before reading `version` or `post`, then require
`table->version >= 1` and `table->post != NULL`. A missing interface, an older
table, a short table or a null callback means notices are unavailable; use the
ordinary host log instead.

### Severity levels

| Value | Constant | Meaning |
| ---: | --- | --- |
| 0 | `NXP_LOG_ERROR` | error, highest priority |
| 1 | `NXP_LOG_WARN` | warning |
| 2 | `NXP_LOG_INFO` | information |
| 3 | `NXP_LOG_DEBUG` | diagnostic, lowest priority |
| 4 | `NXP_NOTICE_SUCCESS` | optional positive-result style; does not collide with logging levels |

Unknown values degrade safely to information (`NXP_LOG_INFO`). Logging and
notices are separate channels: detailed diagnostics belong on `host->log`, while
notices carry short player-facing outcomes. The compatibility adapter ignores a
NULL or empty message and normalises an out-of-range level to information before
forwarding; hosts still ignore NULL and sanitise text.

### Text lifetime, UTF-8 and threading

- `post` is thread-safe and may be called from any thread, including a background
  worker that never touches rendering. The host copies and sanitises the UTF-8
  text before `post` returns, so the caller may reuse or free its buffer
  immediately. The adapter passes the caller's pointer straight through to the
  host callback; it does not keep it.
- UTF-8 is sanitised and truncated on code-point boundaries, never in the middle
  of a multibyte character. EmblemWeave's host queue caps text at 512 bytes and
  4 lines. Hosts may set their own limits; a plugin must not assume unlimited
  text.
- Notices are queued for the host's presenting thread. Rendering happens only
  there. Queueing never holds a lock across arbitrary mod callbacks, and calls
  made during host shutdown are safe no-ops or may be discarded.
- Withdrawing or unloading a plugin releases its pending notices. A mod that
  declines initialization has no pending notices. The compatibility adapter
  adds no second queue: it forwards each call in order and leaves coalescing,
  priority and expiry to the host.

### Host queue behaviour

EmblemWeave's host queue (`runtime/src/services/mod_notice.cpp`, with its own
`nxrt_tests mod_notice` cases) implements the reference policy: one notice at a
time; error 8 s, warning 6 s, info/success 4 s, debug 3 s; max 512 bytes and 4
lines per notice; max 32 pending and 8 per owner; identical level/text coalesces
without extending lifetime; errors pre-empt lower-priority active notices and the
active notice returns to the queue with its remaining time; excess notices are
dropped. It is mutex-protected, stops safely at shutdown, and releases an
owner's pending notices. This policy is host-owned, not part of the wire ABI.

### NxModApi 7 callback

NxModApi 7 appends the callback after `get_interface` without moving earlier
members:

```c
void (*notice)(const struct NxModApi* api, int level, const char* text);
```

On the x64 ABI `version` is at offset 0, `size` at 4, `get_interface` at 200 and
`notice` at 208; `sizeof(NxModApi)` is 216. A mod must call it only when all
three checks pass:

```c
if (api->version >= 7 &&
    api->size >= offsetof(NxModApi, notice) + sizeof(api->notice) &&
    api->notice)
    api->notice(api, NXP_LOG_INFO, "Background check finished.");
```

Pass the exact per-mod `api` pointer supplied to `nxmod_init`: EmblemWeave uses
it to attribute the notice to that mod and to release its pending notices when
the mod stops. Never pass another mod's table or a copied table. On API 3–6 the
member is outside `api->size` and must not be read or called.

### How Trinity adapts the three cases

| Case | Host state | Adapter behaviour |
| --- | --- | --- |
| A | NxModApi 7 with non-null `notice` | Exposes `nxp.notice` v1, sets `NXP_CAP_NOTICE`, and forwards each call to `api->notice(original_api, level, text)` so attribution stays correct. |
| B | No v7 callback, but `get_interface("nxp.notice", 1)` returns a valid native table | Validates the native table's `size`, `version` and `post`; if valid, exposes the native table and sets `NXP_CAP_NOTICE`. Invalid tables are rejected. |
| C | Neither mechanism | Does not set `NXP_CAP_NOTICE` and `get_interface("nxp.notice", 1)` returns `NULL`. The plugin logs a fallback; Trinity does not fake a toast. |

If a host has both a v7 callback and a native table, Case A takes precedence so
per-mod attribution is preserved. The compatibility adapter's configuration
fails if it is compiled against an NxModApi header older than 7, and a compile
time `#error`/`static_assert` guards the same layout. The adapter reads every
appended NxModApi member only after checking the runtime's declared `size`.

### Host support status

The full evidence ledger is in [COMPATIBILITY.md](COMPATIBILITY.md). Source
inspection on 21 December 2026 established:

| Host source / release | NxModApi | NxModApi `notice` | Native `nxp.notice` | Trinity adaptation |
| --- | --- | --- | --- | --- |
| EmblemWeave `v0.1.48-beta.1` and current source | 7 | Yes, source | Yes, source | Case A; a 21 December 2026 live native Linux window copy rendered the demo's error, warning, background-warning, info and success cards on the title screen (COMPATIBILITY.md section 2f) |
| EmblemWeave 0.1.43 / 0.1.47 installed/runtime lineage | 6 | No | No | Case C; log fallback only; a 21 December 2026 API 6 host-surface copy confirmed fallback and no card |
| fefw-recomp `v0.7.0-beta.1` and master (0.2.13 runtime is API 3) | 6 (3 in 0.2.13) | No | No (only `nxp.nxmod` lookup) | Case C; log fallback only |
| ObeliskChamber `v0.5.0` and master (0.3.2 runtime is API 5) | 6 (5 in 0.3.2) | No | No (only `obeliskchamber.list` and `nxp.nxmod` lookup) | Case C; log fallback only |

EmblemWeave's API 7 runtime provides the native queue and overlay drawing in
source (`mod_notice.cpp`, `mod_interfaces.cpp`, `mods_dll.cpp`, `gfx/overlay.cpp`).
On 21 December 2026 a copy of the native Linux developer runtime was run in a
1280x720 window: Trinity notices rendered over the title screen on API 7, while
an API 6 host-surface copy took the log fallback and drew no card
([COMPATIBILITY.md](COMPATIBILITY.md) section 2f). Gameplay past the title
screen and exclusive fullscreen were not exercised. Installing Trinity on
ObeliskChamber or fefw-recomp does **not** enable on-screen notices: those hosts
must add equivalently bounded, thread-safe native notice support (the API 7
`notice` callback or a native `nxp.notice` table) and render it through their own
overlay before Trinity can advertise the capability. The shared adapter and
plugins will use it without a plugin rewrite once the host does so.

A complete example is
[`examples/notice_demo/`](../examples/notice_demo/notice_demo.cpp): it discovers and
validates the table, posts info/warn/error/success notices, reuses its text
buffer immediately, posts a background warning, joins its worker during
shutdown, and falls back to the log when the interface is absent. It does not
render.

## 4.1 `nxp.input` (optional)

The host keeps ownership of input routing. `hold(plugin_id)` asks the host to
stop delivering controller, keyboard and mouse input to the game and to serve
the plugin instead; the host decides whether to grant it. `release(plugin_id)`
gives it back.

```c
typedef struct NxpInputApi {
    uint32_t size, version;
    int (*hold)(const char* plugin_id);
    void (*release)(const char* plugin_id);
    void (*mouse_delta)(float* dx, float* dy);
    int (*pad)(uint32_t* buttons, int16_t axes[6]);
    int (*key_down)(uint32_t sdl_scancode);
} NxpInputApi;
```

The rules a host must apply, and the ones `hosts/input/input_owner.cpp`
implements and tests:

- **Exclusive.** One plugin owns input at a time. A second plugin's `hold`
  returns 0; it does not queue, and it does not take input later by itself.
- **Idempotent.** A repeated `hold` by the owner returns 1. One `release` ends
  the hold even after repeated holds, so a dropped call cannot capture input
  for the rest of the process.
- **Not revocable by others.** `release` from a plugin that does not own input
  does nothing. A plugin cannot release another plugin's hold, and a plugin
  cannot `release` the host out of its own ownership.
- **Validated ids.** The id is the plugin's own stable id (`NxpPluginDesc.id`),
  1 to 96 bytes of `[A-Za-z0-9._-]`. A host that can bind the interface to the
  module it loaded must reject a mismatched id instead of trusting the string;
  the compat adapter cannot, which is one reason it does not expose this
  interface.
- **Recoverable.** The host releases every hold on shutdown, on a plugin's
  failed init and on unload. The current runtimes never unload a plugin, so a
  plugin is responsible for releasing input it no longer needs, and the host is
  responsible for not leaving it captured after shutdown.
- **Thread-safe.** `hold`, `release` and the host's own gate read may come from
  the loader, the game thread and the panel thread. The owner is a mutex-guarded
  value, not a set of flags.
- **Not an SDL event filter.** All three hosts already have one input gate
  (EmblemWeave and ObeliskChamber through their overlay's `handle_event` /
  `blocks_game`, fefw-recomp through `overlay_visible` checks in `play.cpp`). A
  filter would sit below that gate and could not be removed cleanly when the hold
  ends; the gate is the correct place. None of the three installs an SDL event
  filter today.

The optional members are present only when the host fills them; check the table
size and each pointer. `mouse_delta` returns and clears the movement accumulated
since the previous call. `pad` fills SDL gamepad button bits and six SDL-order
axes and returns 1 when a pad is connected. `key_down` reports a held key by SDL
scancode. A host without controller support leaves `pad` null rather than
returning zeros, so a plugin can tell "no pad" from "unsupported".

**Host status.** EmblemWeave's runtime serves `nxp.input` (NxModApi v6, `nxmod::interfaces()`):
its hold closes `Overlay::blocks_game()`, which is the one gate the play layer already
asks before it hands pad, keyboard or mouse button input to the game, and play mode
calls `release_all` when it stops, so a hold cannot outlive the game session. Play mode
publishes a per-frame snapshot through `nxrt/services_api.h`: key events update
`key_down`, each pad poll publishes the merged connected pad's button bits and six
SDL-order axes, and focus loss clears the snapshot. `pad` returns 0 while no pad is
connected (the function is still served), and `key_down` returns 0 with no snapshot;
`mouse_delta` remains null. The compatibility adapter forwards the name to a v6 native
host that implements it and keeps it absent below v6 or when the host has none: the
adapter itself has no input routing to gate, and a hold that returned 1 without stopping
game input would be a false claim. The service in `hosts/input/` is the tested rule set a
host adopts when it wires the interface into its own gate. The play-layer snapshot is
exercised by `nxrt_tests nxmod_nxp`; live gameplay with an input-reading port is not yet
verified.

One limit worth knowing: the gate stops pad, keyboard and mouse **button** input, and
opens an in-flight hold by releasing the relative mouse capture, which stops new aim
motion. Motion the player produced in the frame before the hold can still reach the
camera on the next input tick. No shipped host verifies live gameplay for this yet
(the NxpInputTest plugin exists for that run).

## 4.2 `nxp.capture` (optional)

```c
typedef struct NxpCaptureApi {
    uint32_t size, version;
    uint32_t (*request_png)(const char* utf8_path);
    int (*status)(uint32_t id);
} NxpCaptureApi;
```

`request_png` queues a write of the **presented** frame and returns a nonzero
id, or 0 when the path is rejected or the host cannot capture. It never waits
for the file. `status(id)` returns `NXP_CAPTURE_PENDING`, `NXP_CAPTURE_WRITTEN`,
`NXP_CAPTURE_FAILED` or `NXP_CAPTURE_UNKNOWN`, and never blocks. A request moves
from pending to written or failed exactly once; a host keeps at least the 32
most recent ids.

The completion contract a host follows, in order:

1. `request_png` validates the path and takes an id. It returns before any pixel
   is read, so the game and render threads are never blocked by encoding.
2. The host records the request against its renderer and serves it from the next
   presented frame it can read back. A host with one screenshot slot serializes
   requests rather than dropping them.
3. The host encodes PNG and writes the file on its own thread, then marks the id
   `NXP_CAPTURE_WRITTEN`. The file exists before that state is visible: a plugin
   that sees `WRITTEN` can open the path without a retry loop.
4. A read-back failure, a full disk, a rejected write or stopping play marks the
   id `NXP_CAPTURE_FAILED`; it never stays pending and is never marked twice.
5. The id stays queryable after completion (at least the 32 most recent).

Path rules (`hosts/capture/capture_queue.cpp`): UTF-8, at most 4096 bytes, no
control characters, no `..` component, and a `.png` suffix (case-insensitive).
A host may require an absolute path or resolve a bare name into its own
screenshots folder; it must document which. The host writes the file; the plugin
never does. Capturing the presented frame, not the window, is what keeps the
result identical to what the player sees, including overlays the host draws into
the frame.

**Host status.** All three hosts already capture the presented frame
asynchronously and encode PNG themselves (`Renderer::request_screenshot` in
EmblemWeave and fefw-recomp, the same renderer path in ObeliskChamber's
`fefw_rt.dll`), but that path has one path slot and no request id. The queue in
`hosts/capture/` adds exactly the missing id and status bookkeeping around it.

EmblemWeave's runtime serves `nxp.capture` for the duration of play mode: the
interface is advertised only while a renderer is bound, so a plugin should look it
up when play starts and treat NULL at load time as "ask again later", not as "never".
Requests are serialized through the renderer's single screenshot slot. A request the
host cannot serve — a game screenshot already in flight, a frame that cannot be read
back, a failed PNG write — is reported `NXP_CAPTURE_FAILED` with its id rather than
left pending, and stopping play fails everything still outstanding, including
requests that had not reached the renderer yet. The adapter omits the interface
itself because it runs inside the plugin DLL and has no renderer access; it forwards
the name to a v6 native host that has one.

## 4.3 `nxp.render` (optional)

```c
typedef struct NxpRenderApi {
    uint32_t size, version;
    uint32_t (*capabilities)(void);
    int (*frame_info)(NxpRenderFrameInfo* out);   /* 1 filled, 0 not known yet */
    int (*set_grade)(const NxpRenderGrade* grade);/* 1 applied, 0 rejected */
    void (*clear_grade)(void);
} NxpRenderApi;
```

Host-owned effects at a named point in the frame. The plugin configures a closed set of effects; the host owns the
shaders, images, command buffer and ordering, and no image, device, queue, shader module or other backend handle
crosses the boundary. That is deliberate: a shared C ABI cannot hand out a renderer's device.

`capabilities()` reports the effect groups the host serves: `NXP_RENDER_CAP_GRADE` (exposure, contrast, saturation,
shadows, highlights), `NXP_RENDER_CAP_PICTURE` (contrast, saturation, black level, gamma on the output signal) and
`NXP_RENDER_CAP_DEPTH` (informational: `frame_info` reports the depth image the host held, it is never handed to a
plugin). `NXP_RENDER_CAP_DEPTH_OF_FIELD` is reserved and no host serves it.

`frame_info` fills `NxpRenderFrameInfo` with the size, colour format, depth format and sample count of the last
presented frame, or returns 0 when the host does not know yet. `set_grade` applies parameters to the next presented
frame; an out-of-range value or an effect the host does not serve rejects the whole call and returns 0. The last call
before a frame wins and a host applies one grade per frame. `clear_grade` returns the frame to neutral; the host
clears it on unload, shutdown and device loss without asking the plugin.

`size` selects which members of `NxpRenderGrade` are meaningful. A plugin fills `NXP_RENDER_GRADE_V1_SIZE` for the
original five parameters and `NXP_RENDER_GRADE_V1_FULL_SIZE` when it sets the appended gamma, black level and
`enabled` switch; a host reads the appended members only when `size` reaches the full value. Neutral is 0 stops,
1, 1, 1, 1 and 1 / 0.

EmblemWeave's runtime serves `NXP_RENDER_CAP_GRADE` and `NXP_RENDER_CAP_PICTURE` and reports no depth capability.
The ABI layout is checked by `tests/nxp_abi_test.cpp`; a window run with a plugin driving the grade has not been
recorded, so the effect is not claimed as working. The design rationale and what remains open are in
[`RENDERING.md`](RENDERING.md) section 10.

## 4.4 `nxp.graphics` (optional)

```c
typedef struct NxpGraphicsApi {
    uint32_t size, version;
    uint32_t (*capabilities)(void);
    int (*info)(NxpGraphicsInfo* out);    /* 1 filled, 0 unavailable/invalid buffer */
    int (*stats)(NxpGraphicsStats* out);  /* 1 filled, 0 invalid buffer */
} NxpGraphicsApi;
```

Read-only graphics capability discovery, presentation state and frame timing. A plugin sets `out->size = sizeof(...)` and
`out->version = 1`; the host rejects a null pointer, a smaller size or another version without changing the buffer. No
image, device, queue, shader or frame handle crosses the table, and no call waits on the GPU.

`capabilities()` and `NxpGraphicsInfo.capabilities` use `NXP_GRAPHICS_CAP_*`: post-processing, sharpening, spatial and
temporal upscale selection, frame-generation state, HDR state, diagnostics and frame timing. `DEPTH_INFO`,
`MOTION_VECTORS`, `PROFILES` and `GPU_METRICS` are reserved; no host currently sets them. `info()` returns the last
requested/bound frame size when the host knows it, output mode (`NXP_GRAPHICS_OUTPUT_*`), active flags, HDR paper-white
and peak nits, and fixed 24-byte NUL-terminated names for renderer, upscaler, frame generation and post-processing effect.
Unknown numeric fields are 0 or the documented unknown constant; unknown strings are empty. `renderer` is `"vulkan"` when a renderer is bound and `"none"` before that; `frame_generation` is `"fsr3"` only when the FSR 3 mode and its switch are both set, otherwise `"off"`.

`stats()` returns total presented frames and recent frame timing from the host's presentation history: `valid` is 1 when
at least two intervals exist, with `avg_ms`, `max_ms`, `fps` and `low1_fps` (slowest 1 % of the window). `gpu_ms` is 0
unless `NXP_GRAPHICS_CAP_GPU_METRICS` is set. Frame-generation flags report the configured state, not a guarantee that
interpolated frames are produced.

EmblemWeave's runtime serves `nxp.graphics` with post-processing, sharpening, upscale, frame-generation, HDR,
diagnostics and frame-timing capabilities. `tests/test_mod_nxp.cpp` covers the runtime service, and `nxp_host_test`
exercises Trinity Core's panel against a stub host. The wider architecture and limits are in
[`GRAPHICS_COMPAT.md`](GRAPHICS_COMPAT.md).


`nxp.nxmod` v1 is the host's existing `NxModApi`, not a new table. Its first two
fields are `version` and `size` (the legacy order), so include
`nxrt/mod_api.h` before reading it. A v3-5 host has no `get_interface`; check
`size` before touching that appended member. A v6/v7 host's lookup forwards to
the same registry as the root `get_interface`.

```c
const NxpHostInfoApi* hi = host->get_interface(host, NXP_INTERFACE_HOST, 1);
if (hi && hi->size >= NXP_HOST_INFO_API_V1_SIZE && hi->version == 1) {
    host->log(host, NXP_LOG_INFO, hi->host_name);
}

const NxModApi* legacy = host->get_interface(host, NXP_INTERFACE_NXMOD, 1);
if (legacy && legacy->size >= offsetof(NxModApi, free_mem) + sizeof(legacy->free_mem)) {
    /* hooks, call_guest, guest memory and edit_file are usable here. */
}
```

`trinity.registry` has its own public header, [`include/trinity/registry.h`](../include/trinity/registry.h), and its own guide, [`docs/REGISTRY.md`](REGISTRY.md). It is optional. The table begins with `size` and `version`; check both before use. `host->get_interface` returns `NULL` when Trinity is not loaded, when the caller asks for a newer major version, or when the adapter cannot resolve the module.

The UI canvas is `NxpUiCanvas`. It has 14 functions:

```text
text, text_disabled, text_colored, checkbox, slider_float, slider_int,
button, same_line, separator, begin_disabled, end_disabled, tree_node,
tree_pop, tooltip
```

The host owns the canvas for the duration of the callback. The plugin must close any `begin_disabled` or `tree_node` it opens. The EmblemWeave path already does this on the host side.

### Why there is no canvas v2 yet

`heading`, `selectable` and `progress` are compositions of v1 calls, not host
primitives:

- `heading` is `separator(text)`;
- `selectable` is `button()` with a `[x]`/`[ ]` marker and the plugin's own
  selected state;
- `progress` is `begin_disabled(1)`, a 0-100 `slider_float()` and
  `end_disabled()`.

Every v1 canvas already supports these patterns. A new canvas version for them
would only add a capability gate: a portable plugin would have to fall back on
hosts that do not expose v2, even though their v1 canvas can render the same
thing. Raising the canvas version also changes what strict v1 plugins see; one
that checks `version == 1` would stop accepting the canvas. A real v2 is
reserved for host primitives the v1 canvas cannot express, such as text input
and images, and will be designed when a host provides them.

## 5. Capabilities

| Bit | Meaning |
| --- | --- |
| `NXP_CAP_HOST_INFO` | Host identity is present |
| `NXP_CAP_LOG` | `log` is present |
| `NXP_CAP_UI_PANEL` | A panel can be added |
| `NXP_CAP_UI_WIDGETS` | The v1 canvas widgets are available |
| `NXP_CAP_SETTINGS` | Settings are available |
| `NXP_CAP_FILES` | Plugin-scoped files are available |
| `NXP_CAP_FRAME` | A frame callback is available |
| `NXP_CAP_REGISTRY` | The loaded Trinity module exposes a compatible registry |
| `NXP_CAP_NXMOD` | `nxp.nxmod` returns the host's underlying `NxModApi` table |
| `NXP_CAP_INPUT` | `nxp.input` can lend input to one plugin at a time |
| `NXP_CAP_CAPTURE` | `nxp.capture` can write the presented frame to PNG |
| `NXP_CAP_GAME_LANGUAGE` | `nxp.host` carries the game's configured language |
| `NXP_CAP_RENDER` | `nxp.render` can apply host-owned frame effects |
| `NXP_CAP_NOTICE` | `nxp.notice` (or a forwarded NxModApi 7 `notice` callback) is actually available; absent or invalid interfaces leave the bit clear |
| `NXP_CAP_GRAPHICS` | `nxp.graphics` reports read-only graphics state and frame timing |

`NXP_CAP_REGISTRY` is advisory. `get_interface("trinity.registry", ...)` is authoritative; the module can be loaded after the capability table was built.

A bit may be broader than a particular table version. Always check the table size and the function pointer you need.

## 6. Thread contract

| Entry point | Thread |
| --- | --- |
| `nxp_get_plugin` | Any thread, called once during load |
| `init` / `shutdown` | Loader or game main thread |
| `nxp.ui` panel callback | Presenting thread while visible |
| `nxp.frame` callback | Game main thread once per presented frame |
| `nxp.settings` | Any thread; the adapter serializes access |
| `nxp.files` | Any thread; host-defined synchronization |
| `trinity.registry` | Any thread; internally locked, no provider callbacks |
| `nxp.host` | Any thread; the returned table is process-lifetime and immutable |
| `nxp.nxmod` | Follows the host `NxModApi` contract; `get_interface` any thread when version 6, allocation follows the host's allocator rules |
| `nxp.input` | `hold` / `release` any thread; the optional readers on the game thread while the caller holds input |
| `nxp.capture` | `request_png` / `status` any thread; the write completes on a host thread |
| `nxp.notice` | `post` any thread; the host copies text before returning and renders on its presenting thread |
| `nxp.graphics` | `capabilities` / `info` / `stats` any thread; fixed-size copies only, no GPU wait |

A panel callback must not block or mutate game state. Queue that work for `nxp.frame`. The panel thread may read and write plugin-local state.

## 7. Memory and ownership

- No C++ object, exception, RTTI type, `std::string`, allocator pointer or `FILE*` crosses the boundary.
- No allocation crosses the boundary unless an interface says so.
- The plugin frees memory it allocates with its own allocator.
- The host copies any plugin string it keeps.
- The plugin does not retain a temporary host string after the call.
- The host owns the UI canvas and host table for the documented lifetime.
- The compatibility adapter keeps the host table in static storage for the process lifetime. This fixes a real bug where a stack-local table left the panel with garbage host strings.
- A registry table is provider-owned, immutable after publication and process-lifetime. The registry never copies, interprets or frees it. See the registry guide for the withdrawal rules.
- `nxp.nxmod` is the exact `NxModApi` the host passed to `nxmod_init`, not a copy or a second wrapper. It is host-owned and valid for the process lifetime. Include `nxrt/mod_api.h` to read it, and check `version` and `size` before reading members. Its first two fields are version then size, the one bridged table with that existing layout.
- `nxp.nxmod`'s `get_interface` forwards to the underlying version 6 lookup. It is absent (the member is not in `size`) below version 6, and never invents a table. This is the same discovery model as the root `get_interface`, not a second namespace.

## 8. Settings

The compatibility adapter stores settings in `.nxp-settings.ini` inside the plugin directory. Keys are ASCII identifiers `[A-Za-z0-9_.-]`. Values are UTF-8 without embedded newlines.

The adapter serializes the map with a mutex. It flushes on every set in v1. A slider drag therefore causes more disk writes than necessary; debouncing is a known improvement, not a compatibility change.

A native adapter should use a stable per-plugin data directory rather than code-adjacent storage.

## 9. Files

`read_file` returns the whole file size, even when the buffer is smaller, or `-1`. A caller can pass `NULL` with capacity `0` to query the size.

`write_file` replaces the file and returns `1` on success.

The adapter resolves paths relative to `plugin_dir` and rejects:

- absolute paths;
- drive paths;
- `.` components;
- `..` components;
- empty path components.

This is accident prevention, not a security sandbox. A native DLL can call the platform file APIs directly.

## 10. Compatibility adapter

The adapter lives at `hosts/compat/nxmod_adapter.cpp`. It is linked into a plugin DLL and exports `nxmod_init`, which the existing runtimes already call.

It:

1. detects the host id from the module path;
2. builds `NxpHostApi` from `NxModApi`;
3. exposes only the interfaces the host actually has;
4. exports `nxp_get_plugin` from the plugin source;
5. keeps a static host table for the process lifetime;
6. forwards `trinity.registry` to a native `NxModApi` v6 `get_interface` when present, otherwise to the already-loaded Trinity module.
7. publishes `nxp.host` with the detected identity and the same capabilities as the root table.
8. publishes `nxp.nxmod` as the host table pointer itself; on version 6 its `get_interface` forwards to the host lookup.
9. publishes `nxp.notice` when the host has NxModApi 7 `notice` or a validated native `nxp.notice` interface: on v7 each mod's `api->notice` is forwarded so the host attributes the notice to that mod; a host without a v7 callback may supply a native table, which is accepted only when its `size`, `version` and `post` are valid; on hosts without either, the name returns `NULL` and `NXP_CAP_NOTICE` is clear.
10. size-guards every appended NxModApi member before reading it, so a runtime whose declared size stops at API 3, 4, 5 or 6 is never read out of bounds even when compiling against the API 7 header.
11. exports the optional EmblemWeave play-mode-stop symbol `nxmod_shutdown`, which calls the plugin's `shutdown` once (joining workers and dropping retained interface pointers) and is a no-op if repeated or if init declined.

On `NxModApi` v3 it exposes settings, files and frame, but no UI. On v4 and v5 it exposes `nxp.ui` through `add_panel` and `panel_visible`. Version 6 hosts get the registry forwarding path when their table has `get_interface`. Version 7 hosts also expose `nxp.notice` through `notice`. Older NxModApi mods need no changes: existing entry points and members stay in place. Trinity configures only against an NxModApi 7 header: `CMakeLists.txt` rejects an older header before compiling, and the adapter has a compile-time version check and layout assertions for the appended `notice` member.

The adapter's `nxmod_early` export is opt-in with `NXP_ENABLE_EARLY`. Define it when building a plugin whose descriptor carries the appended `early` callback. This avoids a duplicate `nxmod_early` symbol in a plugin that already exports its own. Trinity Core and the registry consumer example define it; older plugins do not need to.

The path-derived host identity is not the only source of truth: `nxp.host` and the root `host_id` carry the same value from the adapter. A native host should fill both from its real identity. A plugin must still use capabilities and `get_interface` rather than branching on the host name.

The adapter does not unload. It installs an `atexit` shutdown hook and also
exports `nxmod_shutdown` for hosts that call the optional play-mode-stop entry.
After shutdown it drops the retained host and interface pointers; calls made
later have no interface to reach.

The adapter forwards `nxp.input`, `nxp.capture`, `nxp.render` and `nxp.graphics`
to a native v6 `get_interface` when present, but does not invent any of them. It
runs inside the plugin DLL and receives only `NxModApi`, which has no input gate
and no renderer handle; returning a table that could not stop game input or read
a frame would be worse than returning `NULL`, because the plugin would believe
the capability existed. A native adapter that owns the host's input path and
renderer can expose those tables directly or through its own lookup.

`tests/compat_adapter_test.cpp` links the adapter and a probe plugin into one
executable and runs it with simulated API 3, 4, 5, 6 and 7 tables whose declared
sizes match those versions. It checks that v3 exposes settings, files and frame
but no UI; that v4 and v5 expose the panel; that v6 forwards a native registry
table and validates native notice tables; that v7 forwards `notice` with the
original per-mod `api` pointer, normalises unknown levels, ignores null/empty
text, preserves duplicate and priority order for the host queue, and reports
`NXP_CAP_NOTICE` only when the callback exists within `api->size`; that invalid
native notice tables (short size, version 0, null callback) are rejected; that
settings and files round-trip; that panel and frame callbacks cross the
trampolines; that deferred init, concurrent notices and buffer reuse are safe;
and that `nxmod_shutdown` runs once and removes the notice table. The core and
demo host harnesses exercise matching and fallback notices through a real host
harness. These are mapping tests, not a game runtime test.

The path-derived host id is a known limitation. A native adapter must pass the true identity. A future adapter could accept an injected host id or probe a host-provided interface.

## 11. Reference plugin

`plugins/trinity_core/trinity_plugin.cpp` implements:

- descriptor validation and host discovery;
- a native Trinity panel;
- two persisted settings;
- a frame heartbeat;
- the prefix catalog check;
- a plugin interface registry section showing generation, provider/name/version records and recent rejected registrations.

The panel is registered as **Trinity** under the host's Mods surface. On EmblemWeave it appears in F1 > Advanced > Mods. Trinity Core discovers and validates `nxp.notice` during initialization (size first, then version and `post`), reports availability in its panel and log, and its **Test notice** button submits an informational notice when the interface is available. When the interface is absent or invalid, the panel reports that notices fall back to the log and the button logs a warning instead of claiming a notification was displayed. On shutdown it clears its retained interface pointers.

## 12. Build

From the workspace root:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Trinity/tools/build-windows.ps1
```

The build expects:

```text
../EmblemWeave/engine/fefw-recomp/runtime/include/nxrt/mod_api.h
../EmblemWeave/engine/fefw-recomp/recomp/include/nxrecomp/ctx.h
```

Pass `-DNXP_NXMOD_ROOT=<checkout>/engine/fefw-recomp` for a different layout. Configuration fails when the selected `mod_api.h` is older than NxModApi 7, so an old external checkout cannot silently compile out the notice member.

Outputs:

```text
Trinity/build/Trinity.dll
Trinity/build/NxpNoticeDemo.dll
Trinity/build/NxpDemo.dll
Trinity/build/TrinityRegistryProvider.dll
Trinity/build/TrinityRegistryConsumer.dll
Trinity/build/nxp_host_test.exe
Trinity/build/registry_test.exe
Trinity/build/registry_module_test.exe
```

On Linux the equivalent outputs are `build-linux/libTrinity.so`, `build-linux/libNxpNoticeDemo.so`, `build-linux/libNxpDemo.so`, `build-linux/libTrinityRegistryProvider.so`, `build-linux/libTrinityRegistryConsumer.so`, `build-linux/nxp_host_test`, `build-linux/registry_test`, `build-linux/registry_module_test` and the `notice_demo_host_test` / `notice_demo_fallback_host_test` cases; the same cases pass on both platforms, with `registry_client_cache` extra on Linux; [COMPATIBILITY.md](COMPATIBILITY.md) section 2c lists the registered set.

## 13. Installing for an EmblemWeave runtime test

```text
%APPDATA%\EmblemWeave\play\mods\TrinityCore\exefs\Trinity.dll
%APPDATA%\EmblemWeave\play\mods\TrinityCore\plugin.json
```

The runtime discovers mod folders under `[fs] mods`. A folder beginning with `_` or `-` is disabled. EmblemWeave builds that contain the bundle install this folder on first start; the manual path is for older launchers and development builds.

The installed EmblemWeave play executable from 15 November 2026 lacks `nxmod_init`. Use a development build that contains the code-mod loader.

## 14. What is not in v1

- Gameplay hooks, guest memory, `call_guest`, file edits;
- composite UI such as tabs, tables, selects, text inputs and dialogs;
- registry diagnostics through the public ABI (the panel uses an internal snapshot);
- dependency resolution or load ordering;
- in-process reload or unload;
- exception containment by the host;
- notice rendering in actual gameplay past the EmblemWeave title screen, in exclusive fullscreen, or on ObeliskChamber/fefw-recomp (live title-screen notice cards on a native Linux EmblemWeave API 7 copy and API 6 host-surface fallback were observed on 21 December 2026; see COMPATIBILITY.md section 2f);
- on-screen notices on ObeliskChamber or fefw-recomp until those host runtimes implement an API 7 `notice` callback or a compatible native `nxp.notice` table and render it; Trinity alone does not add an overlay to a host;
- persistent or dismissible notices, per-mod notice preferences, categories, duplicate keys and notice sounds (future work; the first contract is non-interactive and host-controlled);
- package signing or a registry;
- plugin-owned rendering: `nxp.render` applies host-owned effects only, and no
  image, device, queue or shader crosses the boundary;
- a verified live run of `nxp.input` or `nxp.capture`. Both interfaces and their
  host-side services are versioned and tested, and EmblemWeave's runtime serves
  them during play, but no gameplay session has held input or captured a frame
  through a plugin yet;
- depth effects: `NXP_RENDER_CAP_DEPTH_OF_FIELD` is reserved and unserved.

These are roadmap items. A plugin that needs them is host-specific until an optional interface exists.

## 14.1 Developer recipes

See [`docs/DEVELOPING.md`](DEVELOPING.md) for short examples covering: informational notice, error notice, background task completion, safe asynchronous work, checking optional host capabilities, maintaining compatibility with older NxModApi versions, and building Windows and Linux mod binaries. The ready-made example plugins are:

- [`examples/hello_panel/`](../examples/hello_panel/hello_panel.cpp) — panel, settings, files and frame;
- [`examples/notice_demo/`](../examples/notice_demo/notice_demo.cpp) — all notice levels, capability fallback and a joined background worker;
- [`examples/nxp_input_test/`](../examples/nxp_input_test/nxp_input_test.cpp) — optional input hold and readers;
- [`examples/registry_provider/`](../examples/registry_provider/registry_provider.cpp) and [`examples/registry_consumer/`](../examples/registry_consumer/registry_consumer.cpp) — `trinity.registry` provider/consumer.

## 15. Rules for a native host adapter

1. Include `include/nxp/nxp.h` only.
2. Load the platform module and resolve `nxp_get_plugin`.
3. Validate the descriptor before calling `init`.
4. Build a host table with the true id, name, version and plugin directory.
5. Return only interfaces the host actually implements.
6. Check table sizes before reading newer members.
7. Drive panel and frame callbacks on the documented threads.
8. Close any UI group a plugin left open.
9. Contain exceptions at the boundary.
10. Keep `nxmod_init` working for legacy mods.
11. Do not bump a host API version merely to advertise NXP.
12. Forward `trinity.registry` to the loaded Trinity module if the host does not implement it natively; never create a second registry.
13. Expose notices only when a real host-owned queue and overlay can render them, through NxModApi 7 `notice` or a validated native `nxp.notice` table; callbacks must copy UTF-8 safely, be callable from any thread, bound queue growth and expire notices.
14. Record the exact host version and test result in `COMPATIBILITY.md`.
