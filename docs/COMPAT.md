# Trinity Compat: package analysis and compatibility classes

Status: 20 December 2026. This file describes `include/trinity/compat.h`, the engine in `src/compat/` and the
`trinity-compat` tool. It is the contract a host reads; the evidence for each claim is named where it is made.

## 1. What this is, and what it is not

A mod package made for a Nintendo Switch emulator is not automatically usable by a recompilation project. Some parts
translate, some need the host's build, some need a runtime, and some cannot be used at all. Trinity Compat answers one
question for every host, in the same words:

> What does this package contain, which format is each part in, and what would it take to use it?

It does **not** convert an emulator mod into a native mod. It does not claim that an original executable address means
anything in a translated executable. It reads names, sizes and a bounded prefix of each file, and it never runs
anything from the package.

The engine is a static library (`trinity_compat`) and a command-line tool (`trinity-compat`). It has no host headers and
no NXP dependency, so a launcher can use it without linking the runtime.

## 2. The compatibility classes

| Class | Meaning | Who acts |
| --- | --- | --- |
| `direct` | Install as it is. | The host's existing installer |
| `preparation` | Normalise or convert before installing (for example an Atmosphere content layout). | The host, using the named conversion |
| `build-integration` | The host must apply it while it builds (IPS, IPS32, PCHTXT, hook sites). | The host's build |
| `runtime-integration` | A Trinity runtime capability or native module is needed. | The runtime |
| `native-port-required` | It cannot be translated automatically, but an equivalent could be written. | A person |
| `unsupported` | No reliable integration exists. | Nobody |

A package takes the class of its most demanding installable part. A package with a RomFS tree and an IPS patch is
`build-integration`, because the patch needs the build. A part that cannot be used is listed in `unsupported` and does
not hide the parts that can.

When nothing in a package can be installed, the report names the most recoverable reason: `native-port-required` is
something a person can act on, while `unsupported` is the end of the line. Every refusal is still listed.

## 3. Components

| Kind | What it is | Usual class |
| --- | --- | --- |
| `romfs` | Game files under `romfs/` | `direct` |
| `romfs` (Atmosphere layout) | Game files under `atmosphere/contents/<id>/romfs/` | `preparation` |
| `exefs-patch` | `.ips`, `.ips32`, `.pchtxt` | `build-integration` |
| `exefs-code` | A DLL or `.so` under `exefs/` that exports `nxp_get_plugin`, `nxmod_init` or `nxmod_early` | `runtime-integration` |
| `hook-sites` | A `.sites` file | `build-integration` |
| `native-plugin` | A `plugin.json` package with its module | `runtime-integration` |
| `emulator-plugin` | An `.nro` plugin for an emulator's plugin loader | `native-port-required` |
| `emulator-script` | `.bat`, `.py`, `.sh`, `.exe` and similar | `unsupported` |
| `emulator-config` | `.ini`, `.json`, `.toml` the mod carries | `preparation` |
| `metadata` | Readme, licence, changelog | `direct`, never installed into the game |

A package may hold several kinds at once. That is the normal case, not an exception.

## 4. What the engine reads

- **IPS**: `PATCH` header, 3-byte offsets, 2-byte lengths, `0` length means a run-length record, `EOF` ends it. A file
  that ends exactly at a record boundary is accepted, because some writers omit the marker.
- **IPS32**: `IPS32` header, 4-byte offsets, `EEOF` ends it.
- **PCHTXT**: `@nsobid-<build>` gives the build, `@flag` lines are accepted, `offset data` lines are counted. A file
  with no header or no records is refused.
- **Native modules**: `src/compat/binary.cpp` inspects PE32/PE32+ and ELF32/ELF64 headers, sections, exports, imports,
  delay imports, dependencies, relocations/TLS/exception/CLR metadata and compiler hints without executing the file.
  A module with none of `nxp_get_plugin`, `nxmod_init` or `nxmod_early` is not a code mod. Portability classes and
  host artifact selection are described in [LINUX-CODE-MODS.md](LINUX-CODE-MODS.md).
- **Build ids**: 32 or 40 hex digits in a patch file name, or in a PCHTXT header.

The parsers are total: any byte sequence gives either a valid patch or a reason. They are tested in
`tests/compat_test.cpp`.

## 5. The report

`trinity-compat analyze PATH --json` prints the report. The keys are stable:

```json
{
  "api_version": 1,
  "name": "birb",
  "status": "runtime-integration",
  "installable": true,
  "platform": "switch",
  "summary": "a code mod + hook sites",
  "target_build": "",
  "unsupported": [],
  "components": [
    {"kind": "exefs-code", "status": "runtime-integration", "needs_runtime": true,
     "reason": "the module exports a mod entry point; the runtime loads it at start", "files": ["exefs/BirdTimeHelper.dll"]}
  ]
}
```

Options: `--host-build ID` refuses a patch made for another build and names both builds; `--host-id ID` checks a
plugin manifest's `hosts` list; `--host-game ID` is accepted for the same purpose; `--source folder|archive|gamebanana`
changes the wording only. `--host-platform` and `--host-arch` override the tool's default (its own build platform),
and `trinity-compat inspect FILE [--json]` reports one DLL or shared object. For `inspect --json`, the package
`status` follows the binary portability: `direct` and installable for `native-linux`, `native-port-required` for a
Windows shim or source-recompile candidate, and `unsupported` for blocked or unreadable files. The v1 JSON keeps all
existing keys and appends `host_platform`, `host_arch`, `selected_artifact`, component `platform`/`arch`/`binary_format`/
`portability`/`portability_reason`/`selected` and the `binaries` array. Each `binaries` entry also appends
`missing_shim_imports`, the imported Win32 APIs with no POSIX shim function.

Exit codes: `0` the package can be installed, `2` it cannot, `1` usage or I/O error.

## 6. Host integration

A host does three things:

1. Extract the package into a staging folder (the host owns archives, paths and limits).
2. Run `trinity-compat analyze <folder> --json` with its own build id and host id.
3. Show the report, and install only the parts it can act on.

EmblemWeave is the first host: `apps/emblemweave/src/compat.rs` runs the tool and parses the report, and
`EmblemWeave --compat PATH` prints it. The launcher keeps no compatibility database of its own.

A host that wants the analysis in-process links `trinity_compat` and calls `trinity::compat::analyze`.

### 6a. Shipping the tool with a host

EmblemWeave embeds the tool and writes it to `<data>/tools/trinity-compat/` on start, so a clean install needs no
Trinity build. The asset is per platform:

| Platform | Asset | Build |
| --- | --- | --- |
| Linux x64 | `assets/compat/trinity-compat` | `g++ -std=c++17 -O2 -static -I include src/compat/compat.cpp src/compat/binary.cpp src/compat/graphics.cpp tools/compat/main.cpp -o trinity-compat` |
| Windows x64 | `assets/compat/trinity-compat.exe` | `cmake --build build --config Release --target trinity-compat` (Visual Studio 2022), or `x86_64-w64-mingw32-g++ -std=c++17 -O2 -static ...` |

A static Linux binary is deliberate: the launcher runs on distributions with different glibc versions. The tool has no
dependency beyond the C++ standard library and the file system.

### 6b. The runtime interface: `trinity.compat`

The runtime publishes the same analysis as a versioned interface, so a plugin asks for it instead of shipping the tool
or a second database. The provider is `trinity.core`, the module's own identity, and the name is `trinity.compat`:

```c
const TrinityRegistryApi* registry = (const TrinityRegistryApi*)
    host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1);
const TrinityCompatApi* compat = (const TrinityCompatApi*)
    registry->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION);
```

The table is in `include/trinity/compat_interface.h` and is published as soon as the module is loaded, through the
registry the module already owns, so a launcher that loads the module to ask a question needs no host table and never
calls `plugin_init`. The init path registers it again, which is idempotent. It has four members:

| Member | Answer |
| --- | --- |
| `analyze(request, folder)` | The JSON report that `trinity-compat analyze --json` prints, or `NULL` |
| `free_report(report)` | Releases a report; `NULL` is allowed |
| `status_of(report)` | The class token, as a static string, or `NULL` for a foreign document |
| `installable(report)` | `1`, `0`, or `-1` for a foreign document |

The request carries what the caller knows: `host_build`, `host_id`, `host_game` and `source`. Every string may be
`NULL`, and a caller written for an older request still works, because the provider reads a member only when `size`
covers it. Version 1 requests have no host platform field: the provider defaults artifact selection to the platform and
architecture of the loaded module (`linux`/`x64` or `windows`/`x64`). The report is the same document the launcher shows, so a plugin, a launcher and a tool cannot disagree.

The call reads files and may take a few milliseconds. Do not call it from a panel callback; call it from a worker and
show the result on the next frame. The service is optional: a plugin that cannot find the registry, the name or a
compatible version must continue without it.

`trinity` is a reserved namespace. The core is the one provider allowed inside it, and its names start with `trinity.`
rather than with its provider string. Every other provider is refused there with `TRINITY_REGISTRY_ERR_NAMESPACE`.

## 7. Limits

- **No conversion.** The engine classifies and names the conversion; it does not perform one. Applying an IPS patch to
  a translated executable is the host's build step, and the addresses in the patch are the original executable's.
- **No emulator runtime.** An `.nro` plugin, an emulator memory patch or an emulator-only API is reported as
  `native-port-required` or `unsupported`. Nothing here makes it work.
- **No Lichii claim.** A package that happens to use the Lichii folder layout is classified by what its files are, not
  by the name of the layout. Recognising a directory is not compatibility.
- **Archives are the host's job.** The engine reads a folder. ZIP, 7z and RAR handling stays in the host, which already
  has bounded, tested readers.
- **Manifest reading is shallow.** `plugin.json`, `emblemweave.json` and `mod.toml` are read for a few flat keys. A
  manifest the reader does not understand gives no metadata, never a wrong one.
- **Not a security boundary.** The engine refuses links out of the package and bounds its reads, but a native module
  that a host installs still runs with the host's rights.

## 8. Evidence

| Claim | Level | Where |
| --- | --- | --- |
| The engine builds and its tests pass on Linux x64 | C, R | `ctest` in `build-compat`: 13/13, including `compat_analysis` and `compat_interface` |
| The runtime publishes `trinity.compat` v1 and a plugin gets the same report | C, R | `tests/compat_interface_test.cpp`, and `nxp_host_test libTrinity.so trinity` prints the class it returns |
| The core is the only provider inside the reserved `trinity` namespace | C, R | `tests/registry_test.cpp` |
| IPS, IPS32 and PCHTXT parsing, including refusals | C, R | `tests/compat_test.cpp` |
| A RomFS package is `direct`; a mixed package takes its most demanding part | C, R | `tests/compat_test.cpp` |
| A patch for another build is refused and both builds are named | C, R | `tests/compat_test.cpp` |
| An Atmosphere layout is `preparation` with the normalisation named | C, R | `tests/compat_test.cpp` |
| An NRO-only package is `native-port-required` and not installable | C, R | `tests/compat_test.cpp` |
| A plugin manifest with the wrong ABI is refused with the range | C, R | `tests/compat_test.cpp` |
| A link out of the package is skipped and reported | C, R | `tests/compat_test.cpp` |
| Real GameBanana packages classify as expected | C, R | `trinity-compat analyze` on the extracted `Bigger Bonuses` ZIP, the installed `birb` code mod and the installed `Gift Helper (Lichii)` PCHTXT patch |
| Synthetic PE32/PE32+ and ELF64 inspection, dependency classification, host artifact selection and refusals | C, R | `tests/compat_test.cpp`; 27/27 CTest cases pass on Arch Linux x64 on 2026-12-17 |
| Eight real mod DLLs inspected without execution | C, R | `trinity-compat inspect` in `docs/LINUX-CODE-MODS.md` section 7 |
| Eight Linux source ports compiled, loaded and entered with a synthetic host | C, L, I | `port_loader_harness`; also loaded through EmblemWeave's runtime loader test one by one (loaded/waiting, no error) on 2026-12-17; no game data, so not gameplay-verified |
| Linux Trinity Core build carries NxModApi 7 notice forwarding and plugin notice test button | C, R | `ctest` 27/27; `nxmod_adapter_api7`, `notice_demo_host_test`, `notice_demo_fallback_host_test`; rebuilt `libTrinity.so` copied to EmblemWeave assets |
| Windows Trinity build | N | Not built in the Linux verification environment (no Windows SDK/compiler); checked-in DLL is legacy 0.3.0 |
| EmblemWeave shows the same answer | C, R | `EmblemWeave --compat PATH` on the same three folders |
| Windows build | N | Not built here |
| A package documented as fefw-recomp compatible, end to end | N | The patch build id matches the host build, but no build was run |
