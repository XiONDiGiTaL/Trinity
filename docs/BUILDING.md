# Building and testing Trinity

These instructions are for contributors to Trinity and for host developers who want to build the plugin from source. Launchers and end users should consume the prebuilt [release artifacts](INSTALL.md) instead.

The public ABIs are [include/nxp/nxp.h](../include/nxp/nxp.h) and the optional [include/trinity/registry.h](../include/trinity/registry.h). A native host needs only those headers; the compatibility adapter additionally compiles against public host headers from an EmblemWeave checkout. [`docs/REGISTRY.md`](REGISTRY.md) is the registry guide.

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
Trinity/build/NxpDemo.dll
Trinity/build/TrinityRegistryProvider.dll
Trinity/build/TrinityRegistryConsumer.dll
Trinity/build/nxp_host_test.exe
Trinity/build/nxmod_adapter_test.exe
Trinity/build/registry_test.exe
Trinity/build/registry_module_test.exe
```

The compatibility adapter compiles against `runtime/include/nxrt/mod_api.h` and `recomp/include/nxrecomp/ctx.h` from an EmblemWeave checkout. Pass `-DNXP_NXMOD_ROOT=<checkout>/engine/fefw-recomp` when the checkout is elsewhere. `tools/build-windows.ps1` assumes the default sibling layout.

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

The native Linux EmblemWeave runtime loads ELF `.so` code mods; game-data gameplay with third-party Linux mods is still unverified on this machine.

## Tests

```powershell
ctest --test-dir Trinity/build --output-on-failure
node --test Trinity/shared/prefix-core.test.mjs
python Trinity/tools/validate_plugin.py Trinity/plugins/trinity_core/plugin.json --allow-missing-entry
python -m unittest discover -s Trinity/tests -p "test_*.py"
```

The source tree has `plugin.json` but not the built DLLs beside it, so the validator runs with `--allow-missing-entry` for the metadata check. Run it without that flag against an extracted release to verify the entry files are present.

The C++ host harness loads the plugin, supplies an NXP host with the service interfaces the test implements, checks discovery and panel registration (including the registry section), exercises settings and reset, runs the frame callback, calls shutdown and checks the final flush. `notice_demo_host_test` checks notice delivery for all levels and the background worker through a real `nxp.notice` table; `notice_demo_fallback_host_test` checks that a host without the interface is logged instead. The `registry_state_machine` test covers the registry API directly. The `registry_cross_module` test loads `Trinity`, a separate provider module and a separate consumer module, then exercises missing-Trinity retry, early registration, lookup, size/version validation, rejection and withdrawal. Five compatibility-adapter cases run against simulated `NxModApi` 3, 4, 5, 6 and 7 tables; the v6 case checks native registry forwarding and the v7 case checks `notice` forwarding and capability absence when unavailable. Windows and Linux run the same cases plus the Linux-only `registry_client_cache`; [COMPATIBILITY.md](COMPATIBILITY.md) section 2c lists the registered set.

The registry compatibility adapter's `nxmod_early` export is opt-in with `NXP_ENABLE_EARLY`; Trinity Core and the consumer example define it. This avoids colliding with a plugin that already exports its own `nxmod_early`.

## Bounded fefw runs

`tools/check_fefw_deadline.py` runs `fefw.exe` directly and treats the runtime's own exit status `124` at `--max-seconds` as the expected deadline exit. It reports an overrun only when the process is still running at the configured limit and must be killed:

```powershell
python Trinity/tools/check_fefw_deadline.py --exe C:\path\to\fefw-recomp\fefw.exe `
  --max-seconds 25 --ini C:\path\to\fefw-recomp\fefw.ini --headless
```

The default grace window is 15 seconds past the deadline, matching the runtime's bounded teardown. A shell wrapper that checks only `$?` cannot distinguish the deadline exit from GNU `timeout`'s own `124`.

## Releases

Push a `v*` tag. [`.github/workflows/release.yml`](../.github/workflows/release.yml) builds `Trinity.dll` on `windows-latest` and `libTrinity.so` on `ubuntu-latest`, packages both with `tools/package_release.py`, and publishes the release with the two archives and their `SHA256SUMS`. You do not build by hand on either platform.

Before you tag, set the same version in both places: `kPluginVersion` in [`plugins/trinity_core/trinity_plugin.cpp`](../plugins/trinity_core/trinity_plugin.cpp) and `version` in [`plugins/trinity_core/plugin.json`](../plugins/trinity_core/plugin.json). The workflow stops if the tag and `plugin.json` differ.

The launcher installs a release only when the asset name ends in `-windows-x64.zip`, the archive holds `TrinityCore/plugin.json` and `TrinityCore/exefs/Trinity.dll`, and `SHA256SUMS` names that file. The packager writes that layout and refuses a DLL that does not carry `trinity.compat`, so a tag on a commit that predates the service fails in CI.

To package by hand:

```text
python tools/package_release.py --version 0.4.0 --windows build/Release/Trinity.dll --out dist
```

Add `--linux build-linux/libTrinity.so` to write the Linux archive as well. `--linux` is optional, so a host that needs only the Windows runtime can package one archive; the workflow always passes both.

## What the tests do not prove

The harnesses exercise the ABI, the adapter and the reference plugin. They do not prove a game runtime, a rendered panel in every host, or gameplay. Record runtime results in [COMPATIBILITY.md](COMPATIBILITY.md) at the level actually observed.
