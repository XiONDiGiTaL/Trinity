# Building and testing Trinity

These instructions are for contributors maintaining Trinity for EmblemWeave, fefw-recomp and ObeliskChamber. They are not a guide for unrelated projects to embed or independently integrate Trinity. End users should use their launcher's supported installation path and the prebuilt [release artifacts](INSTALL.md).

The public ABIs are [include/nxp/nxp.h](../include/nxp/nxp.h) and the optional [include/trinity/registry.h](../include/trinity/registry.h). The compatibility adapter compiles against current public host headers from an EmblemWeave checkout. [`docs/REGISTRY.md`](REGISTRY.md) is the registry guide.

## Windows x64

Requirements:

- CMake 3.20 or newer
- Ninja
- Visual Studio 2022 or newer
- The `clang-cl` and `lld-link` binaries used by the development workspace (normally under `EmblemWeave/tools/bin`)

From the workspace root:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Trinity/tools/build-windows.ps1
```

The script imports the Visual Studio developer shell, configures a Release build with Ninja, builds it and runs CTest. Outputs:

```text
Trinity/build/Trinity.dll
Trinity/build/NxpNoticeDemo.dll
Trinity/build/NxpDemo.dll
Trinity/build/TrinityRegistryProvider.dll
Trinity/build/TrinityRegistryConsumer.dll
Trinity/build/nxp_host_test.exe
Trinity/build/nxmod_adapter_test.exe
Trinity/build/registry_test.exe
Trinity/build/registry_module_test.exe
```

The compatibility adapter compiles against `runtime/include/nxrt/mod_api.h` and `recomp/include/nxrecomp/ctx.h` from the current EmblemWeave API 7 headers. This is a build-time dependency so Trinity can recognize the newest appended callback; it does not impose API 7 on the other launchers. At runtime, the adapter checks the host's actual API version and declared structure size before accessing appended members, preserving compatibility with API 3, 4, 5 and 6 hosts. Pass `-DNXP_NXMOD_ROOT=<checkout>/engine/fefw-recomp` when the EmblemWeave checkout is elsewhere. `tools/build-windows.ps1` assumes the default sibling layout.

## Linux x64

Ninja, CMake and a C++17 compiler are enough. The adapter uses `/proc/self/exe` for host detection; the host harness uses `dlopen`.

```bash
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNXP_NXMOD_ROOT=../EmblemWeave/engine/fefw-recomp
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
./build-linux/nxp_host_test ./build-linux/libTrinity.so trinity
```

Outputs:

```text
build-linux/libTrinity.so
build-linux/libNxpDemo.so
build-linux/libTrinityRegistryProvider.so
build-linux/libTrinityRegistryConsumer.so
build-linux/trinity-compat
build-linux/libtrinity_win32_compat.a
build-linux/libNxpNoticeDemo.so
build-linux/ports/port_one_tend.so ... port_level_up_reroll.so
build-linux/nxp_host_test
build-linux/nxmod_adapter_test
build-linux/registry_test
build-linux/registry_module_test
build-linux/compat_test
build-linux/compat_interface_test
build-linux/win32_compat_test
build-linux/port_harness
```

The Linux output is an ELF64 x86-64 shared object. `readelf -h`, `nm -D` and `ldd` are part of the verification; a renamed Windows DLL is not a Linux build. When the EmblemWeave NxModApi headers are present, Linux builds also compile the POSIX Win32 shim and the eight source ports in `ports/` (see [`LINUX-CODE-MODS.md`](LINUX-CODE-MODS.md)). `TRINITY_BUILD_PORTS=OFF` skips them. The static `trinity-compat` tool can be built for an older-distribution launcher with:

```bash
g++ -std=c++17 -O2 -static -I include src/compat/compat.cpp src/compat/binary.cpp src/compat/graphics.cpp tools/compat/main.cpp -o trinity-compat
strip trinity-compat
```

The native Linux EmblemWeave runtime loads ELF `.so` code mods; game-data gameplay with third-party Linux mods is still unverified.

## Tests

```powershell
ctest --test-dir Trinity/build --output-on-failure
node --test Trinity/shared/prefix-core.test.mjs
python Trinity/tools/validate_plugin.py Trinity/plugins/trinity_core/plugin.json --allow-missing-entry
python -m unittest discover -s Trinity/tests -p "test_*.py"
```

The source tree has `plugin.json` but not the built DLLs beside it, so the validator runs with `--allow-missing-entry` for the metadata check. Run it without that flag against an extracted release to verify the entry files are present. Keep the simulated API 3, 4, 5 and 6 table tests: they are the regression barrier that prevents the API 7 build header from becoming a runtime requirement.

The C++ host harness loads the plugin, supplies an NXP host with the service interfaces the test implements, checks discovery and panel registration (including the registry section), exercises settings and reset, runs the frame callback, calls shutdown and checks the final flush. `notice_demo_host_test` checks info, warning, error, success, buffer reuse and the joined background worker through a real `nxp.notice` table; `notice_demo_fallback_host_test` checks every severity logged instead, and that shutdown while the worker is active prevents late calls. `trinity_core_notice_test` presses Test notice against a valid interface; `trinity_core_notice_fallback_test`, `trinity_core_notice_bad_size_test`, `trinity_core_notice_bad_version_test` and `trinity_core_notice_null_post_test` check unavailable/invalid tables and logging fallback. The `registry_state_machine` test covers the registry API directly. The `registry_cross_module` test loads `Trinity`, a separate provider module and a separate consumer module, then exercises missing-Trinity retry, early registration, lookup, size/version validation, rejection and withdrawal. Five compatibility-adapter cases run against simulated `NxModApi` 3, 4, 5, 6 and 7 tables whose declared sizes match each API version; they cover native registry forwarding, v7 notice attribution, native notice table validation (short size, version 0, null callback), truncated v7 tables, unknown severity, null/empty text, UTF-8, duplicate/priority forwarding order, concurrent callers, declined init and `nxmod_shutdown`. Windows and Linux run the same cases plus Linux-only Win32-port and `dlopen` cache tests; [COMPATIBILITY.md](COMPATIBILITY.md) section 2c lists the registered set.

The registry compatibility adapter's `nxmod_early` export is opt-in with `NXP_ENABLE_EARLY`; Trinity Core and the consumer example define it. This avoids colliding with a plugin that already exports its own `nxmod_early`.

## Bounded fefw runs

`tools/check_fefw_deadline.py` runs `fefw.exe` directly and treats the runtime's own exit status `124` at `--max-seconds` as the expected deadline exit. It reports an overrun only when the process is still running at the configured limit and must be killed:

```powershell
python Trinity/tools/check_fefw_deadline.py --exe C:\path\to\fefw-recomp\fefw.exe `
  --max-seconds 25 --ini C:\path\to\fefw-recomp\fefw.ini --headless
```

The default grace window is 15 seconds past the deadline, matching the runtime's bounded teardown. A shell wrapper that checks only `$?` cannot distinguish the deadline exit from GNU `timeout`'s own `124`.

## Releases

Push a `v*` tag. [`.github/workflows/release.yml`](../.github/workflows/release.yml) pins the EmblemWeave API 7 header at `v0.1.48-beta.1`, builds and tests `Trinity.dll`, `NxpNoticeDemo.dll`, `libTrinity.so`, `libNxpNoticeDemo.so` and the examples on `windows-latest` and `ubuntu-latest`, packages both archives with `tools/package_release.py`, and publishes the release with the two archives, their `SHA256SUMS` and `release.json`. After publication, the same job downloads the live release and runs `tools/verify_published_release.py`, which checks the uploaded asset list, sizes and GitHub digests, `SHA256SUMS`, `release.json`, both archive layouts and binary markers, and rejects stale release-status wording in packaged documentation (such as an older "latest published release" or text saying the packaged version is not yet published). A failed post-publish check turns the tag run red after the release is live. A manual `workflow_dispatch` run performs the same builds, tests and packaging without publishing. You do not build by hand on either platform.

Before you tag, keep the release version consistent: `project(trinity VERSION ...)` in [`CMakeLists.txt`](../CMakeLists.txt) supplies `TRINITY_VERSION_STRING` to the plugin; `version` in [`plugins/trinity_core/plugin.json`](../plugins/trinity_core/plugin.json) must match the tag/package version. The workflow stops if the tag and `plugin.json` differ. The packager also checks that the binaries carry `nxp.notice`, `nxmod_init`, `nxmod_shutdown` and the version/ABI marker, and requires the notice demo for 0.4.0 or later.

The launcher installs a release only when the asset name ends in `-windows-x64.zip`, the archive holds `TrinityCore/plugin.json` and `TrinityCore/exefs/Trinity.dll`, and `SHA256SUMS` names that file. The packager writes that layout and refuses a DLL that does not carry `trinity.compat`, so a tag on a commit that predates the service fails in CI.

To package by hand (from an extracted repository at the release version):

```text
python tools/package_release.py --version 0.4.0 \
  --windows build/Release/Trinity.dll \
  --notice-demo-windows build/Release/NxpNoticeDemo.dll \
  --linux build-linux/libTrinity.so \
  --notice-demo-linux build-linux/libNxpNoticeDemo.so \
  --out dist
```

For 0.4.0 and later, add the matching `--notice-demo-*` argument for each packaged platform; the packager rejects a 0.4.0 archive that lacks the demo or a binary that lacks the notice adapter/export strings. `--linux` is optional, so a host that needs only the Windows runtime can package one archive; the workflow always passes both. The original 0.3.0 Windows DLL remains available only through the legacy 0.3.0 fallback path.

## What the tests do not prove

The harnesses exercise the ABI, the adapter and the reference plugin. They do not prove a game runtime, a rendered panel in every host, or gameplay. Record runtime results in [COMPATIBILITY.md](COMPATIBILITY.md) at the level actually observed.
