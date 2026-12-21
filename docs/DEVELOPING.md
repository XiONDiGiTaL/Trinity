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

Only an NxModApi 7 host exposes the appended `notice` callback. A mod must check both
`api->version >= 7` and `api->size >= offsetof(NxModApi, notice) + sizeof(api->notice)`.
This is an optional EmblemWeave capability; fefw-recomp and ObeliskChamber remain
compatible on API 6 and use the log fallback.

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
- The Trinity adapter supports runtime NxModApi 3, 4, 5, 6 and 7 tables. Its
  build uses the current EmblemWeave API 7 headers, but this does not require the
  other two launchers to upgrade. A mod compiled against NxModApi 3, 4, 5 or 6
  continues to load without recompilation on newer hosts. A newer mod on an older host must fall back:
  check the capability, use `log` when `notice` is absent, and decline cleanly
  if a required hook or memory layout is missing.
- A mod must not infer an optional feature only from a version number; check the
  table size and the function pointer it needs.

## 7. Maintainer builds for Windows and Linux

These commands are for contributors maintaining the shared Trinity repository, not third-party projects to embed it.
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

## 8. Compatibility and the three supported hosts

Existing NxModApi members are append-only and preserved. Trinity supports runtime tables 3, 4, 5, 6 and 7. Its adapter
is compiled against EmblemWeave's current API 7 headers but validates the runtime version and size, so fefw-recomp and
ObeliskChamber do not need to adopt API 7. NxModApi 7 adds the
`notice` callback after `get_interface`; NXP exposes the same host-owned service
as `nxp.notice` version 1 and `NXP_CAP_NOTICE`. The compatibility adapter
size-checks every appended NxModApi member and validates a native `nxp.notice`
table before advertising it.

| Area | Guidance / status |
| --- | --- |
| Logging vs player notices | Logs are diagnostics; notices are short player-facing outcomes. Check the version/size or interface, then fall back to `log`. Unknown notice levels become information; null and empty text are ignored. |
| Background work | There is no host task or cancellation API. Use `std::thread`/atomics, keep work off the frame loop, never render from a worker, and join workers in `shutdown`. Notifications and logs copy text before returning. |
| Settings | Existing `get_int`/`set_int`/`get_string`/`set_string`/`flush` are host-scoped per plugin, with no schema or migration layer. Mods own validation, defaults, version keys and migration. |
| Files | `read_file`/`write_file` are plugin-directory scoped and portable; writes are whole-file replacements. Keep paths relative, validate inputs and keep settings beside the plugin. |
| Game and host discovery | `nxp.host` exposes host id/name/version, build identity and optional language; NxModApi 7 has no language member. Treat `nxp.host` and `game_language` as optional and check table size. |
| Events, input and rendering | Frame callbacks, optional input hold/readers and host-owned render effects are available; there is no general game-event subscription API. Check optional interfaces before use. |
| Host notice support | EmblemWeave API 7 source (`v0.1.48-beta.1`) provides the callback, native interface, bounded queue and overlay; live Trinity notice rendering was not observed. ObeliskChamber `v0.5.0`/master and fefw-recomp `v0.7.0-beta.1`/master are API 6 and expose neither mechanism, so plugins log their fallback there. Installing Trinity alone does not add an overlay to a host. |

Optional future work (not part of the first notice contract): persistent or
dismissable notifications, per-mod preferences, categories/duplicate keys, notice
sounds, a host task API, and settings schema migration helpers. Additions must
stay append-only and capability-gated.
