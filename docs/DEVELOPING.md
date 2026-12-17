# Trinity mod developer recipes

Short, buildable patterns for NxModApi and NXP code mods. The public headers are
`include/nxp/nxp.h` for native NXP plugins and the host runtime's
`nxrt/mod_api.h` for NxModApi code mods; `hosts/compat/nxmod_adapter.cpp` lets a
plugin built against `nxp/nxp.h` also load on an NxModApi host. Complete
examples live under `examples/` and are built by the Trinity CMake project.

## 1. Informational notice

Check `nxp.notice` before using it and fall back to the log. The host owns the
card, colour, placement, duration and queue; post only the text.

```c
static void tell(const NxpHostApi* host, const NxpNoticeApi* notice, int level, const char* text) {
    if (notice && notice->post) notice->post(level, text);
    else if (host && host->log) host->log(host, level == NXP_NOTICE_SUCCESS ? NXP_LOG_INFO : level, text);
}

tell(host, notice, NXP_LOG_INFO, "Feature enabled.");
```

An NxModApi 7 mod may call `api->notice(api, NX_LOG_INFO, "...")` after
checking `api->version >= 7` and
`api->size >= offsetof(NxModApi, notice) + sizeof(api->notice)`.

## 2. Report an error to the player

```c
tell(host, notice, NXP_LOG_ERROR, "Required resource is missing: data/table.bin");
```

Errors use the 8 s policy in EmblemWeave and pre-empt lower-priority active
notices; because they are more urgent they are not a substitute for fixing or
logging the cause. Keep the full diagnostic in `host->log`.

## 3. Background task completion

Do not block `init`, a panel callback or a frame callback while work runs. Start
a worker, let it post the outcome, and join it during shutdown.

```c
#include <atomic>
#include <thread>

struct ModState {
    const NxpHostApi* host = nullptr;
    const NxpNoticeApi* notice = nullptr;
    std::atomic<bool> stop{false};
    std::thread worker;
} g;

void start_worker() {
    g.stop.store(false);
    g.worker = std::thread([] {
        // ... work that does not touch host UI or renderers ...
        if (g.stop.load()) return;
        tell(g.host, g.notice, NXP_LOG_INFO, "Background check finished.");
    });
}

void plugin_shutdown() {
    g.stop.store(true);
    if (g.worker.joinable()) g.worker.join();
    g.notice = nullptr;
    g.host = nullptr;
}
```

`examples/notice_demo/notice_demo.cpp` is this pattern with a bounded wait.

## 4. Safe asynchronous work and ownership

- Notifications and logs are thread-safe and copy the text before returning.
  Never hand the host a pointer to a stack buffer that dies before the call
  returns, and never expect the host to keep a mod-owned string alive.
- Do not draw, create windows, or hook Vulkan from a worker. The host renders
  notices on its presenting thread.
- Join workers in `shutdown`. A mod that does not export `shutdown` must stop
  its threads before process exit; never detach a worker that can still call
  into a host after shutdown.
- `nxp.settings` and `nxp.files` may be called from a worker, but keep host
  calls short and never hold a mod lock while calling back into the host.
- Use an atomic stop flag or condition variable; never busy-wait on a frame.

## 5. Check optional host capabilities

Capability bits are a cheap first check; `get_interface` is authoritative.
Always validate `size` and `version` before reading an appended member or a new
table.

```c
const NxpNoticeApi* notice = nullptr;
if (host->get_interface) {
    const void* raw = host->get_interface(host, NXP_INTERFACE_NOTICE, 1);
    if (raw) {
        const NxpNoticeApi* table = (const NxpNoticeApi*)raw;
        if (table->size >= NXP_NOTICE_API_V1_SIZE && table->version >= 1 && table->post)
            notice = table;
    }
}
```

The same pattern works for `nxp.input`, `nxp.capture`, `nxp.render`,
`nxp.graphics`, `nxp.host`, `nxp.nxmod` and `trinity.registry`. Unknown names return `NULL`;
missing capability is normal, not a fatal error.

## 6. Keep compatibility with older NxModApi versions

- Keep the exported entry point `nxmod_init(const NxModApi* api, const char* mod_dir)`;
  `nxmod_early` remains optional.
- Never reorder or remove existing `NxModApi` members. New members are appended
  and guarded by both `api->version` and `api->size` (or by a named interface
  through `get_interface`).
- A mod compiled against NxModApi 3, 4 or 6 continues to load without
  recompilation on newer hosts. A newer mod on an older host must fall back:
  check the capability, use `log` when `notice` is absent, and decline cleanly
  if a required hook or memory layout is missing.
- A mod must not infer an optional feature only from a version number; check the
  table size and the function pointer it needs.

## 7. Build Windows and Linux binaries

Trinity's CMake project builds the core, examples and tests. The commands below
assume the EmblemWeave checkout is beside Trinity (or pass
`-DNXP_NXMOD_ROOT=<checkout>/engine/fefw-recomp`).

Linux x64:

```sh
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNXP_NXMOD_ROOT=../EmblemWeave/engine/fefw-recomp
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
# outputs include build-linux/libTrinity.so and build-linux/libNxpNoticeDemo.so
```

Windows x64 (Visual Studio 2022 developer prompt):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
# outputs include build\Release\Trinity.dll and build\Release\NxpNoticeDemo.dll
```

A plugin package can ship both binaries in one folder with `plugin.json`:

```json
{
  "schema": 1,
  "id": "org.example.my-mod",
  "name": "My Mod",
  "version": "1.0.0",
  "entry": { "windows": "MyMod.dll", "linux": "libMyMod.so" },
  "abi": { "min": 1, "max": 1 },
  "hosts": ["emblemweave", "fefw-recomp", "obelisk-chamber"],
  "capabilities": ["nxp.notice"],
  "dependencies": []
}
```

EmblemWeave's compatibility tool selects the matching platform binary and
reports the other as kept for its platform; it never tries to load a Windows PE
DLL on Linux. For an NxModApi-only mod, see `engine/fefw-recomp/runtime/docs/MOD_INTERFACES.md`
and `docs/BUILDING.md`, and use the runtime's loader tests to validate load and
init.

## 8. NxModApi and NXP audit notes (2026-12-17)

The API surface was audited across NxModApi 3–6 and Trinity's NXP interfaces.
Existing members are append-only and preserved: a mod built for version 3, 4 or
6 loads on version 7 without recompilation. The concrete additions in this
change are the NxModApi 7 `notice` member, `nxp.notice` version 1,
`NXP_CAP_NOTICE`, notice forwarding in the compatibility adapter, and the
player-notice overlay/queue in EmblemWeave.

| Area | Finding | Guidance / status |
| --- | --- | --- |
| Logging vs player notices | Previously only `log` existed; logs are not visible while playing. | NxModApi 7 `notice` / `nxp.notice` keep logging and player-facing text separate. Check the version/size or interface, then fall back to `log`. |
| Background work | No host task or progress API is exposed. Mods already use their own threads; host calls are thread-safe. | Use `std::thread`/atomics, keep work off the frame loop, never render from a worker, join in `shutdown`. Notifications and logs copy text before returning. A full host task/cancellation API is future work. |
| Settings | Existing `get_int`/`set_int`/`get_string`/`set_string`/`flush` are untyped strings/ints, host-scoped per plugin, with no schema or migration layer. | Works from any thread through the adapter; mods own validation, defaults, version keys and migration. No breaking change made. |
| Files | `read_file`/`write_file` are plugin-directory scoped and portable; writes are whole-file replacements and atomicity depends on the host. | Keep paths relative, validate inputs, keep settings beside the plugin. A native host should write through a temporary file and rename; the adapter documents its replacement behavior. |
| Game and host discovery | `nxp.host` exposes host id/name/version, build identity and language; NxModApi 7 still has no language member. | Mods must treat `nxp.host` and `game_language` as optional and check table size. Unknown fields stay absent rather than guessed. |
| Events, input and rendering | Only frame callbacks, optional input hold/readers and host-owned render effects exist; there is no reliable game-event subscription API. | No invented game events were added. Use `on_frame` polling only where a runtime fact is actually readable, and check optional interfaces before use. |
| Diagnostics | `nxrt`'s mods report records NxModApi version, platform and notice availability (`fefw.mods.json`); the Mods page shows capability/status distinctions. | Keep reports honest about loaded vs initialized vs failed vs unsupported; gameplay is never inferred from a successful load. |

Optional future work (intentionally not added to the first notice contract): persistent or dismissable
notifications, per-mod preferences, categories/duplicate keys, notice sounds, a host task API, and
settings schema migration helpers. Adding them later must stay append-only and capability-gated.
