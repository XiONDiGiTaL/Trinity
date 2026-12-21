# Trinity 0.4.0

Trinity 0.4.0 hardens and completes the shared player-notice path across
NxModApi 7 and NXP, keeps NxModApi 3–6 compatibility, and packages the updated
core, headers, manifests and notice example plugin. These notes describe the
release-ready 0.4.0 source; publishing the archives is a separate release step.

## Artifacts

- `Trinity-v0.4.0-windows-x64.zip` — `TrinityCore/exefs/Trinity.dll`,
  `TrinityCore/examples/notice_demo/NxpNoticeDemo.dll`, `plugin.json`, the NXP
  and registry headers, the notice demo manifest and public docs
- `Trinity-v0.4.0-linux-x64.tar.gz` — `TrinityCore/lib/libTrinity.so`,
  `TrinityCore/examples/notice_demo/libNxpNoticeDemo.so`, `plugin.json`, the NXP
  and registry headers, the notice demo manifest, public docs and the static
  `trinity-compat` tool
- `SHA256SUMS` and `release.json` with version, NXP ABI, NxModApi and notice
  metadata, component list and artifact hashes

The 0.4.0 packager requires the notice demo on each packaged platform and
verifies that the core and demo binaries carry the notice interface/export
markers. The existing installation layout and update behavior are preserved:
updating replaces payload files, does not touch `.nxp-settings.ini`, and does
not downgrade a newer install. The notice demo lives under
`examples/notice_demo/` and is not auto-loaded beside Trinity Core.

## NxModApi 7 notices and NXP `nxp.notice`

- NxModApi 7 appends
  `void (*notice)(const struct NxModApi* api, int level, const char* text)`
  after `get_interface` without moving earlier members. On x64 `notice` is at
  offset 208 and `sizeof(NxModApi)` is 216.
- Trinity configures and compiles only against an NxModApi 7 header: CMake
  rejects an older `mod_api.h`, and the adapter has compile-time version and
  layout checks. This prevents a stale API 6 checkout from silently compiling
  out notice forwarding.
- The adapter reads every appended NxModApi member only when the runtime's
  declared `size` covers it. One build remains compatible with API 3, 4, 5 and
  6 tables as well as API 7.
- `nxp.notice` version 1 keeps `{ size, version, post }`. Severity values are
  error 0, warning 1, information 2, debug 3 and the optional success style 4;
  unknown values become information, and null/empty text is ignored.
- Forwarding preserves the original per-mod `api` pointer for NxModApi 7 host
  attribution. A host with a valid native `nxp.notice` table is forwarded to
  that table after `size`, `version` and `post` validation. A host with neither
  mechanism gets no `NXP_CAP_NOTICE` bit and `get_interface("nxp.notice", 1)`
  returns `NULL`, so plugins fall back to `host->log`.
- Posting is thread-safe. The host copies and sanitises UTF-8 before returning,
  so callers may reuse their text buffer immediately; the host bounds text,
  lines, pending notices and per-owner notices, coalesces duplicates, prioritises
  errors, expires notices on its presenting thread, and makes shutdown calls
  safe no-ops. The adapter adds no second queue; the host owns the queue.
- The adapter exports optional `nxmod_shutdown` for hosts that end play mode;
  it joins workers and clears retained interface pointers once. Repeated calls
  and declined initialization are safe no-ops.
- Trinity Core discovers and validates `nxp.notice`, reports availability, makes
  Test notice submit a real notice when available, logs a fallback without
  claiming a display when unavailable, and drops retained interface pointers at
  shutdown.
- `examples/notice_demo` shows interface discovery and validation, info, warning,
  error and success notices, a background worker, immediate caller-buffer reuse,
  logging fallback and orderly worker shutdown. It performs no rendering.

## Host compatibility

Checked from public headers and runtime source on 21 December 2026:

- EmblemWeave `v0.1.48-beta.1` and current source are NxModApi 7 and provide
  the per-mod `notice` callback, native `nxp.notice`, a bounded host queue and
  overlay drawing in source. Stable/installed API 6 EmblemWeave runtimes do not
  have notices and correctly take the log fallback.
- fefw-recomp `v0.7.0-beta.1`/master and the packaged 0.2.13 runtime are API 6
  and API 3 respectively. They expose neither an NxModApi 7 notice callback nor
  a native `nxp.notice` table; only the `nxp.nxmod` lookup resolver is present.
- ObeliskChamber `v0.5.0`/master and the packaged 0.3.2 runtime are API 6 and
  API 5 respectively. They expose neither notice mechanism; their lookup
  registers `obeliskchamber.list` and the `nxp.nxmod` resolver.

On 21 December 2026 a copy of the native Linux EmblemWeave developer runtime
was run in a 1280x720 window. On API 7 (`nxmod-api-7`), Trinity Core 0.4.0
logged `nxp.notice available` and the notice demo's error, warning,
background-worker warning, info and success cards appeared over the title
screen in presented-frame captures; the run ended through the runtime's deadline
teardown (exit 124). On an API 6 host-surface copy of the same runtime
(NxModApi version 6, size 208, no notice callback, `nxp.notice` lookup NULL),
Trinity logged `nxmod-api-6` and `nxp.notice unavailable`, the demo used its
log fallback at the matching severities, and no notice card appeared. The
published 0.1.47 API 6 Linux runtime boots the window but its code-mod loader
scans `exefs/*.dll` only, so it cannot load ELF `.so` mods on Linux. Panel
drawing, gameplay past the title screen, exclusive fullscreen, Steam
Deck/Proton, and native notice rendering in ObeliskChamber or fefw-recomp
remain unverified; those hosts still need their own runtime notice
implementation. Full evidence is in [COMPATIBILITY.md](COMPATIBILITY.md)
section 2f.

## Registry, compatibility and tests

All 0.3.0 features remain: `trinity.registry`, the compatibility adapter for
NxModApi 3–6, the exported version/ABI interface, `nxp.input`, `nxp.capture`,
`nxp.render`, `nxp.graphics`, ModWeave, the host harnesses and the Python tools.

The suite adds API-sized tables for NxModApi 3–7, invalid native notice tables,
truncated v7 tables, capability and `get_interface` checks, null/empty text,
unknown severity, UTF-8 forwarding, duplicate/priority ordering, concurrent
posters, immediate buffer reuse, declined initialization, `nxmod_shutdown`,
Trinity Core notice and fallback modes, and notice demo success/fallback/shutdown
paths. The full suite passes on Linux x64, including under AddressSanitizer and
UndefinedBehaviorSanitizer (leak detection disabled for the process-lifetime
host/plugin allocations); the notice concurrency and demo tests also pass under
ThreadSanitizer after the mock host was made thread-safe. On 21 December 2026
the release workflow built and passed 27/27 tests on Windows x64 and 34/34 on
Linux x64, and its packaging job produced both archives with the notice demo,
checksums and release metadata without publishing them.

See [NXP.md](NXP.md) section 4.0 for the interface reference and
[DEVELOPING.md](DEVELOPING.md) for plugin recipes.
