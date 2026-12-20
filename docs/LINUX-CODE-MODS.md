# Linux code-mod compatibility, PE inspection and source porting

Status: 20 December 2026. This document describes the Linux code-mod work in Trinity and its integration with
EmblemWeave's native runtime. Claims use the same evidence levels as the rest of the repository: **C** compiled,
**L** loaded, **I** initialized, **F** functionally exercised, **G** gameplay verified, **N** not done here.

## 1. Architecture and binary formats

Trinity does not execute Windows PE images inside a native Linux process. `trinity-compat` is a bounded, data-only
inspector for:

- PE32 and PE32+ (including DLLs): COFF/optional headers, architecture, subsystem, sections, exports, imports, delay
  imports, dependency DLLs, relocation/TLS/exception/COM-descriptor and CLR directories, and compiler hints.
- ELF32 and ELF64: class, endianness, type, machine, `PT_LOAD` ranges, `PT_INTERP`, `PT_TLS`, `PT_DYNAMIC` needed
  libraries/SONAME, section headers from `.shstrtab`, `.dynsym` exports/imports and `.comment`.

It reads at most 64 MiB of a file, bounds every list and never maps, links, or executes the module. ELF64 x64
shared objects with mod entry points are `native-linux`; Windows x64 mods are classified by their imports:

| Portability class | Meaning | Practical action |
| --- | --- | --- |
| `native-linux` | ELF64 shared object; the runtime loads it with `dlopen` | Install as a code mod |
| `shim-compatible` | Windows x64 mod whose imported DLLs and imported Win32 APIs are covered by the POSIX shim (CRT symbols are supplied by the compiler and libc on rebuild, except explicit Windows-only CRT APIs) | Recompile upstream source on Linux with `-I include/trinity/win32_compat` and link `trinity_win32_compat` |
| `source-recompile` | Windows x64 mod with imports outside the current shim (a missing API, another DLL, or TLS/delay imports) | Port source, extending the shim where needed; inspect `missing_shim_imports` for the exact calls |
| `pe-execution-candidate` | Windows x64 mod with bounded imports, no TLS/delay imports and <=128 imports | Only an evaluation class; no PE loader exists |
| `blocked-windows-specific` | No mod entry, GUI/COM DLLs (`gdi32`, `comctl32`, `ole32`, etc.), or .NET CLR metadata | Rewrite the platform-specific code or keep it Windows-only |
| `fundamentally-incompatible` | PE32/other architecture or a non-ELF64/non-shared object | Cannot run under the current x64 Linux runtime |
| `insufficiently-understood` | Truncated/malformed/unsupported format | Inspect manually |

PE loading/translation was evaluated and rejected as a general solution: mapping a PE image needs a Windows-ABI
loader, TEB/SEH CRT/TLS setup, import resolution including API-set DLLs, and an ABI bridge from MS x64 calls to a
Linux host that also uses the System V ABI. Wine's PE loader is tied to Wine's ntdll/process model and cannot simply
be injected into a mixed ELF runtime; an out-of-process Wine server would not share the game's lifted address space
or hook sites. Managed .NET assemblies are also blocked because no lightweight hosting layer exists in the runtime.
No Mono, .NET, Wine or Proton dependency was added.

## 2. Package analysis and multi-platform artifact selection

`trinity-compat analyze PATH [--json]` defaults `host_platform` and `host_arch` to the platform the tool was built
for; `--host-platform` and `--host-arch` request another host. The runtime `trinity.compat` v1 service defaults to the
loaded module's host platform/arch.

A package may contain both `exefs/Mod.dll` and `exefs/Mod.so` (or `lib/Mod.so`), with a shared `plugin.json` whose
`entry` map names `windows` and `linux` (qualified keys such as `linux-x64`/`linux-arm64` are accepted by the
validator). On Linux x64 the report selects the ELF shared object, reports both in `binaries`, keeps the DLL as an
unselected other-platform component, and does not add it to `unsupported`. On Linux ARM64 an x64 `.so` is not selected.
If no artifact matches the host, the report names the platform/architecture gap and marks the package
`native-port-required` (or `unsupported` for GUI/.NET DLLs), never installable.

New JSON fields appended to the existing v1 report: `host_platform`, `host_arch`, `selected_artifact`, per-component
`platform`, `arch`, `binary_format`, `portability`, `portability_reason`, `selected`, and the top-level `binaries`
array. Each `binaries` entry also appends `missing_shim_imports`: the exact `dll!function` imports with no POSIX shim
function. Older keys are unchanged.

`trinity-compat inspect FILE [--json]` prints the portability report for one DLL/SO. EmblemWeave exposes it as
`EmblemWeave --inspect PATH`. The launcher never executes the file.

## 3. POSIX Win32 shim and portable SDK

`include/trinity/portable_mod.h` provides `TRINITY_MOD_EXPORT`, `TRINITY_PORTABLE_BIND(api)` and
`trinity_portable_bind(api)`. A portable mod uses the normal NxModApi entry points; on Linux it gets input and helper
services from the shim.

`include/trinity/win32_compat/windows.h`, `bcrypt.h` and `xinput.h` cover the subset used by ported mods:

- synchronisation (`SRWLOCK` acquire/release), atomics/interlocked operations (`InterlockedExchange`, `InterlockedOr`)
- time/tick/module path/process id/local time (`GetTickCount64`, `GetLocalTime`, `GetModuleFileNameA`/`W`,
  `GetCurrentProcessId`, `Sleep`)
- file attributes and enumeration (`GetFileAttributesA`, `GetFileAttributesExA`, `FindFirstFileA`/`FindNextFileA`/
  `FindClose`) with Windows separator normalisation, and `_stricmp`/`_wcsicmp`
- module/symbol lookup (`LoadLibraryA`, `GetProcAddress`, `FreeLibrary`) for the XInput bridge
- input: `GetAsyncKeyState` through `nxp.input.key_down`, XInput `XInputGetState` through `nxp.input.pad`, and
  `GetForegroundWindow`/`GetWindowThreadProcessId` focus queries. `xinput.h` declares `XInputGetState` and the
  standard `XINPUT_STATE`/`XINPUT_GAMEPAD` layout, and the shim exports the function for both static calls and the
  `LoadLibraryA`/`GetProcAddress` bridge. Other XInput exports remain absent.
- `VirtualQuery` from `/proc/self/maps`, `GetLastError`/`SetLastError`
- `BCryptHash` (SHA-256) from `bcrypt.h`

`src/compat/win32_compat.cpp` implements the shim on POSIX. Windows builds do not compile it and keep the Windows
SDK. Unsupported Win32 APIs remain absent, so a port fails at compile time rather than loading with a broken stub.
`trinity-compat` checks each imported function in the kernel32/kernelbase, user32, bcrypt, XInput and CRT families
against this API list. A DLL name alone is not treated as proof: an API such as `KERNEL32.dll!CreateFileW` is listed
in `missing_shim_imports` and the module is classified `source-recompile`, not `shim-compatible`. CRT imports are
supplied by the compiler and libc during a source rebuild, except a list of Windows-only CRT APIs such as `_wfopen`
and `_beginthreadex`, which are rejected into `missing_shim_imports`. user32 GUI imports such as `MessageBoxA` block;
unimplemented user32 input helpers such as `GetKeyState` are listed in `missing_shim_imports` and classified
`source-recompile`.

## 4. Source-porting workflow

1. Obtain the upstream source and license. Record attribution and keep the license file.
2. Run `trinity-compat inspect` on its DLL. Use the portability class and imports to choose shim APIs.
3. Put source under `ports/<name>/src/` and, for shim ports, add `ports/common/win32_port_entry.cpp`. Build with the
   CMake helper:

```cmake
trinity_add_port(port_my_mod ports/my-mod/src/my_mod.cpp SHIM)
```

The helper adds `-fvisibility=hidden` and compiles upstream `nxmod_init` as `trinity_upstream_nxmod_init`; the shared
wrapper exports the real `nxmod_init`. For pure NxModApi mods omit `SHIM`, so the upstream entry is compiled directly.
4. Add the target to `tests/port_harness.cpp` and pure-logic tests to CTest.
5. Verify on the host runtime (`dlopen`/`dlsym`/entry), then with the game build and data for gameplay.

Example:

```bash
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNXP_NXMOD_ROOT=../EmblemWeave/engine/fefw-recomp
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
```

## 5. EmblemWeave runtime integration

- `mods_dll.cpp`: on Linux the loader scans `exefs/` and `lib/` for `.so` and prefers them. When a `.so` exists in a
  mod folder, `.dll` files are kept but not loaded (a log note records the ignored Windows artifact). A DLL-only mod
  still produces a failed load with an explicit reason.
- `mod_nxp_input.cpp`: `nxp.input` now serves optional `pad` and `key_down` readers. Play mode publishes keyboard
  scancode state on key events and one merged gamepad snapshot per poll; focus loss clears the snapshot. With no
  active snapshot, `pad` reports disconnected and `key_down` reports released. `mouse_delta` stays null.
- The launcher parses the appended component/binary fields, shows the host platform/arch, selected artifact and each
  component's format/arch/portability/reason in the Mods page and install review, and keeps runtime load status from
  `fefw.mods.json`. Analysis is cached per folder modification stamp off the UI thread. Game launch itself performs
  no PE parsing.

## 6. Hook sites and runtime compatibility

ELF ports use the same NxModApi hook registration functions (`hook_inline`, `hook_mid`, `hook_entry`), `call_guest`,
`make_function` and `make_writable` as Windows mods. EmblemWeave's existing build pipeline checks `.sites` against the
game build ID, merges required sites, and applies runtime hooks through platform-neutral lifted-site tables. A port
whose required sites or addresses are not present declines at start-up (the harness shows this for Quick Save and
Turn Control without a game). No probe/phone-home, daemon or external service is used.

## 7. Real mod results

Environment: Arch Linux x64, GCC 16.2.1, Clang available, CMake/Ninja. No game executable or decoded game data was
present on this machine.

| Mod | DLL inspection | Linux build | Loaded (harness) | Initialized (harness) | Logic tests | Gameplay |
| --- | --- | --- | --- | --- | --- | --- |
| One Tend Max Mount Affinity | `shim-compatible` (no Win32 DLL deps) | C | L | I (`nxmod_init`=1) | not applicable | G: not tested |
| Inventory 9,999 | `shim-compatible` | C | L | I (1) | F (upstream tests) | G: not tested |
| AutoTravel v2.1.0 | `shim-compatible` | C | L | I (1) | F (17 checks) | G: not tested |
| Please, No More Clicking! | `shim-compatible` | C | L | I (1) | F | G: not tested |
| Carry Weight | `shim-compatible` (bcrypt/USER32/KERNEL32) | C | L | I (`nxmod_early`=0, `nxmod_init`=1) | F | G: not tested |
| Quick Save | `shim-compatible` (USER32/KERNEL32) | C | L | I declined (-2: no game build) | not applicable | G: not tested |
| Turn Control | `shim-compatible` (USER32/KERNEL32) | C | L | I declined (-2: no game build) | not applicable | G: not tested |
| Level-Up Reroll | `shim-compatible` (USER32/KERNEL32) | C (+ upstream `.sites`) | L | I (1) | not applicable | G: not tested |
| BustScaler | packaged DLL: `shim-compatible` | not ported (source not present) | - | - | - | Windows-only |
| Native Appearance / Wardrobe | source uses Windows GUI/COM; `blocked-windows-specific` | not ported (GUI rewrite required) | - | - | - | Windows-only |

No Windows DLL was executed, converted, or loaded by the native Linux runtime. All eight Linux ports were compiled,
`dlopen`ed, symbol-resolved and entered with a synthetic NxModApi v6 table via `port_harness`; that is not proof of
in-game behavior. On 17 December 2026 EmblemWeave's runtime loader test also staged each of the eight ports one at a
time through the real `dlopen` loader path (`NXRT_TEST_REAL_PORT`): each loaded and was recorded as loaded/waiting with
no error in `fefw.mods.json`, then cleaned up. The rebuilt `libTrinity.so` (NxModApi 7 notice support) loaded through
the same test path. That proves detection, packaging path and loading; it does not run `nxmod_init` in a game.

## 8. Testing and dependencies

Trinity CTest covers `compat_analysis` (synthetic PE32/PE32+, PE32+ with covered shim APIs, missing shim APIs and
GUI/CLR/no-entry cases, separate NRO plugin and script components, truncated PE and ELF, synthetic ELF64 with
section/symbol/compiler checks, host artifact selection for dual/DLL-only/wrong-arch/multi-platform plugin manifests
including qualified `linux-x64` entries and Linux arm64 refusal), `win32_compat_shim`, `port_loader_harness` (all
eight ports plus the Level-Up Reroll `.sites` file), `notice_demo_host_test` / `notice_demo_fallback_host_test`,
`nxmod_adapter_api3` to `api7`, and four upstream logic tests. The full suite passed 28/28 on Linux x64 on
2026-12-20. Notice rendering on Linux is covered by EmblemWeave's headless overlay frame test; live gameplay and
Windows builds remain unverified here. Python tests (37 cases) cover the manifest validator, mod package
classification, fefw deadline classification and installer checksum, extraction, special-entry, size-limit and
upgrade protections.
EmblemWeave tests cover the Linux loader's `.so` preference and the `nxp.input` snapshot readers; setting
`NXRT_TEST_REAL_PORT` additionally stages the real One Tend port through the runtime's `mods_dll` loader path.
Linux release packaging builds `trinity-compat` statically so it runs without a matching host libstdc++.

Dependencies introduced: none. C++17 standard library, `libdl`/pthreads on Linux and the existing zstd/SDL/Vulkan
host stack; Python standard library for the validator. No Wine/Proton/.NET/Mono, no background daemon, no root or
system changes, no network access.

## 9. Limitations and next steps

- No Linux gameplay verification: a built Fortune's Weave runtime with matching lifted sites and decoded data is
  required to exercise the ports and confirm hook stability.
- Windows regression tests were not run on this Linux machine (no Windows SDK/MinGW); Windows CI builds
  `Trinity.dll` and tests the existing adapter paths unchanged.
- No PE execution layer; `pe-execution-candidate` is informational only.
- Managed .NET mods and GUI/COM-heavy mods need native rewrites.
- The shim API surface is explicit and small. A mod that imports an unsupported Win32 API is reported as
  `source-recompile` with `missing_shim_imports`; it is not claimed as shim-compatible.
- Physical Steam Deck testing is still pending.
- Linux ARM64 is an allowed manifest token and host-arch filter, but no ARM64 mods were built or tested.
