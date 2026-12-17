# Graphics compatibility architecture

Status: December 2026. This page describes the native Linux graphics work in
Trinity and EmblemWeave: static binary analysis, native post-processing, the
shader library, Vulkan layer management, the NXP graphics interface and the
honest limits of each part. It is written from the code and the checks that were
actually run.

## 1. Layers of the system

1. **Discovery.** EmblemWeave's Graphics page finds shipped and user `.fx`
   files, installed Vulkan layer manifests (user, system and Flatpak locations)
   and the state of the game's configuration. Trinity's `trinity-compat` tool
   inspects a file given on the command line.
2. **Binary and shader inspection.** `trinity-compat graphics FILE` reads PE or
   ELF headers, imports, exports and DLL names without loading or executing the
   file. EmblemWeave's FX library reads `.fx` declarations and preprocessor
   structure without compiling arbitrary shader code.
3. **Compatibility analysis.** The analyzer classifies a binary into one of the
   categories in section 2 and explains the dependencies behind the verdict.
   The FX library classifies each effect as native controls, native single-pass
   effect, needs an external layer, unsupported, or a parse error.
4. **Native Linux implementation.** The runtime applies native colour controls
   and two single-pass effects ported from the shipped EW shaders in its Vulkan
   output pass. Existing native upscalers and sharpening remain host-side.
5. **Optional compatibility integrations.** The launcher can select an installed
   Vulkan layer (ReShade, vkBasalt, vkShade, MangoHud, Gamescope or another) for
   one game process by setting the loader's documented enable/disable variables.
   It never installs, removes or rewrites a layer manifest.
6. **Runtime activation.** Graphics settings are read from the game's INI files
   and environment at start; live picture controls and effects reach the next
   presented frame. Per-game profiles are stored by the launcher.
7. **Performance monitoring.** `nxp.graphics` reports the runtime's live
   graphics state and recent presented-frame timing. GPU utilisation, VRAM
   metrics and in-depth profiling are not exposed yet.
8. **Recovery and rollback.** Turning a feature off, choosing a neutral profile
   or deleting a saved profile restores the unmodified path. A layer is optional
   at launch; if it is not selected, the game starts without it.

## 2. DLL and graphics binary analyzer

`trinity-compat graphics FILE [--json]` is a static analyzer. It does not load
PE modules, map sections, call DllMain, resolve forwarders, or execute code.

It reports:

- **Format and architecture.** PE32/PE32+ versus ELF32/ELF64, machine type
  (x86, x86-64, ARM, ARM64 and others), and whether a file is a DLL/shared
  object or an executable.
- **Exports and imports.** Named exports and imported symbols from the PE
  import and delay-import directories, or from the ELF dynamic symbol and
  relocation tables. The DLL names imported are listed as runtime dependencies.
- **API families.** Windows API dependencies, Direct3D (D3D8/9/10/11/12, DXGI,
  D3DCompiler), Vulkan (`vulkan-1`, `libvulkan`), OpenGL/GLES, CLR/.NET
  metadata, Visual C++ runtimes and known graphics runtime DLLs (NVIDIA
  Streamline/DLSS, AMD FidelityFX/FSR, Intel XeSS, ReShade and Vulkan layers).
- **Known integration surfaces.** Graphics APIs, layer DLL names, overlay
  libraries and common hooking libraries are identified by name and imports.
- **Portability signals.** Presence of source-friendly or platform-neutral
  dependencies, a graphics API that already has a Linux path, managed code, or
  Windows-only driver/SDK dependencies.

### Categories

| Category | Meaning |
| --- | --- |
| Native Linux compatible | ELF with no unresolved Windows-only dependency in the inspected tables. |
| Source-portable | Source code could plausibly be rebuilt for Linux; the binary itself is still PE, or depends on portable libraries plus a small Windows shim. |
| Adapter-compatible | A known native adapter exists for the required interface. Reserved for cases the analyzer can prove; current real inputs do not select it automatically. |
| Requires a compatibility runtime | Needs Wine/Proton or an equivalent Windows API runtime. |
| Partially reproducible | Some functionality could be reimplemented natively, but key parts depend on proprietary drivers, models or SDKs. |
| Unsupported | Depends on a Windows-only kernel, driver or vendor interface with no realistic native equivalent in scope. |
| Unknown | The file is malformed, truncated, or has too little import/export information to classify. |

Each result carries reasons: missing architecture support, import families,
runtime DLL names, or notes that only static evidence is available. A PE file is
never claimed to be convertible into an ELF shared library; a matching export
name is not an implementation.

### Limits

- No controlled execution, emulation or decompilation is performed.
- Imports are resolved by name only. Ordinal-only imports, delay-load entries
  that the analyzer does not parse, packed binaries, .NET P/Invoke targets and
  runtime `LoadLibrary` calls can hide dependencies.
- Exports are reported as names; their semantics and calling conventions are
  not proven.
- ELF dependency checks read `DT_NEEDED` and symbol tables; they do not verify
  that a runtime library is installed or ABI-compatible.
- The analyzer is diagnostic. It does not install a compatibility runtime, load
  a Windows DLL into a native process, or bypass licensing or hardware checks.

## 3. Shader library and FX support

EmblemWeave discovers `.fx` files in the shipped `reshade/Shaders` folder and in
the user's shader folder. The library parser handles effect declarations,
techniques and passes, uniforms with annotations, textures, samplers, includes,
simple `#define`/`#ifdef` conditionals, and reports per-file errors without
affecting other files.

Classification is per effect, not global:

| Classification | Behaviour |
| --- | --- |
| Native controls | `EW_Vivid.fx` maps to the native contrast, saturation and black-level controls. No shader is compiled. |
| Native effect | Shipped effects with a matching native single-pass implementation (`EW_RetroCRT.fx`, `EW_GameBoy.fx`) can be enabled from the library. Parameters are clamped and packed into the runtime's effect words. |
| Needs external layer | Other `.fx` files are listed with their parsed techniques, passes, uniforms and textures, and are explained as requiring an installed ReShade-FX-capable Vulkan layer. EmblemWeave does not compile or run them. |
| Unsupported / Error | The file or a specific technique cannot be parsed, or needs a feature the native path does not implement. The error is shown next to that entry. |

The library is not a ReShade FX compiler or runtime. It does not produce SPIR-V
from arbitrary `.fx` source, does not load arbitrary textures for effects, and
does not expose depth or stencil textures to effects. Support is limited to the
native ports that are actually implemented and tested.

### Native post-processing in the runtime

The Vulkan output pass applies, in order for SDR output: the selected native
effect (Retro CRT scanlines/aperture mask/vignette/glow, or Game Boy palette
dithering with optional eight-shade Pocket palette), then the picture controls:
black level, contrast, temperature/tint, vibrance, saturation, gamma and an
optional luma unsharp mask. The pass is skipped when every control is neutral
and the effect is `None`.

- Native effects run in SDR modes 0 and 1 only. HDR scene output ignores them.
- Existing spatial/temporal upscalers, sharpening and HDR output stay in the
  renderer's existing passes; the post-processing pass does not replace them.
- The shaders are generated from `runtime/scripts/gen_extras_shaders.py` and
  include AMD FSR 1 shader code under its MIT license; see the runtime's
  third-party notices. No ReShade code is copied into EmblemWeave.
- The effects in the shipped `.fx` files are the reference for the native
  ports. Shader authors' notices in those files stay in the repository.

## 4. Upscaling, sharpening and frame generation

EmblemWeave's runtime already contains native spatial and temporal upscaling
paths (FSR 1/3/4, NIS, DLSS, XeSS, DLAA, MAKO) and sharpening in its output
passes. The launcher now reports the selected mode and exposes sharpening and
picture controls in one Graphics page; unavailable vendor backends remain
conditional on the user-supplied libraries and the GPU.

### MAKO

MAKO is evaluated as an optional external renderer/upscaler integration, not as
a mandatory dependency or a vendored codebase. No MAKO source or binaries are
copied or redistributed by this work. The runtime keeps its existing MAKO mode
selection where present; this change does not add a new frame-generation
implementation or claim that MAKO runs on every GPU.

### Frame generation

No native Linux frame generation is claimed by this change. The runtime's
existing FSR 3 and DLSS-G paths depend on backend libraries and hardware and are
not verified on this machine's native Linux path; the headless renderer tests
cannot produce interpolated frames. `nxp.graphics` reports the configured
frame-generation mode and active flag as state, not as proof that frames are
being generated. Motion-vector access is not exported through NXP, and depth is
not exposed as a resource. An independent interpolating implementation would
need real frame history, motion information and presentation pacing; it is left
as future work rather than faked with duplication.

## 5. Vulkan layer and display integration

The launcher scans layer manifests in user and system locations (including
Flatpak export paths when present), reads `name`, `description`, `type`,
`library_path`, `enable_environment` and `disable_environment`, and resolves
the current state from the process environment. It detects common conflicts,
including two post-processing layers active at once and Gamescope sessions
where layer ordering is controlled by the compositor.

For each game, the launcher can force a layer on or off by adding the manifest's
documented environment switch to the game process environment. It does not
write manifests, change system-wide loader configuration, install layers, or
require root. Gamescope, MangoHud, Steam Overlay, vkBasalt, vkShade, ReShade and
MAKO are shown as detected; combinations are not assumed to work and the UI
asks for one post-processing layer at a time. `nxp.graphics` does not report
which external layer loaded; the loader's own diagnostics remain authoritative.

## 6. Trinity NXP graphics interface

`nxp.graphics` version 1 is a read-only, versioned interface for compatible
hosts:

- `capabilities()` returns a bitmask of what the host can report: post-processing,
  sharpening, spatial/temporal upscale state, frame-generation state, HDR state,
  diagnostics strings, frame timing, plus reserved bits for depth, motion
  vectors, profiles and GPU metrics that no host currently claims.
- `info(NxpGraphicsInfo*)` copies a fixed-size snapshot: renderer/backend and
  upscaler/effect names, output mode, last bound frame size, active flags and
  HDR paper-white/peak levels. Unknown fields are zero or the documented unknown
  constant, never guesses.
- `stats(NxpGraphicsStats*)` reports total presented frames and recent frame
  time statistics (average, worst, FPS, slowest 1 % of the window). GPU time is
  zero unless the host advertises GPU metrics.

No image, device, queue, shader module or frame handle crosses the interface;
there is nothing for a plugin to free or keep alive. Existing NxModApi 3–7 mods
and plugins are unaffected, and the interface is optional for hosts. Trinity
Core's panel shows the capability bits, state and frame timing when its host
serves the interface, and says so when the host does not.

## 7. Profiles, recovery and startup safety

The launcher stores named per-game graphics profiles inside the existing
configuration file and applies or deletes them without touching game files.
Restoring defaults resets the graphics controls and layer overrides. The runtime
clamps effect parameters, rejects malformed configuration values, skips the
post-processing pass when neutral, and keeps working when shader or texture
assets are missing. A graphics enhancement is never required to start the game.

The launcher's existing configuration save path remains the rollback mechanism:
profiles, layer selections and picture controls are ordinary configuration
values. Backups of the runtime configuration files follow the runtime's existing
backup rules; this work does not add a background service or silent installer.

## 8. Verification and limits

Verified in this repository's Linux test environment:

- `trinity-compat graphics` on synthetic PE32/PE32+ and ELF32/ELF64 files,
  including invalid and truncated inputs; `graphics_compat` and CTest pass.
- `nxp.graphics` ABI sizes/offsets and runtime service tests: live state, frame
  binding, invalid buffers, refused reserved capabilities; `nxp_host_test`
  exercises the Trinity Core panel with a stub graphics interface.
- Runtime shader generation validates with `glslc` and `spirv-val`; headless
  Vulkan output tests verify the native Game Boy and Retro CRT effects and the
  existing picture controls.
- Launcher unit tests cover layer manifest parsing, conflict/state resolution,
  process-environment selection, FX discovery/parsing/classification, native
  effect round-trips into INI files, and graphics profile save/apply/delete.

Not verified here:

- A native Linux game build with the real game data: the proprietary game data
  and a native engine executable are not available in this environment. No
  in-game frame-rate, latency or visual-quality claim is made.
- Windows builds after these changes: no Windows compiler/SDK was available;
  the changed code keeps the existing platform conditionals, but a Windows
  compile and run remain to be checked.
- Real ReShade, vkBasalt, vkShade, MAKO, Gamescope, HDR display, VRR or
  frame-generation runs on the available hardware: none were performed, so no
  compatibility or performance claim is made for those combinations.
- Native frame interpolation: not implemented or verified, and not claimed.

## 9. Licensing

- EmblemWeave's runtime is GPL-3.0-or-later; Trinity is GPL-3.0-or-later.
- AMD FidelityFX shader headers vendored by the runtime remain under their MIT
  license with their notice preserved.
- No ReShade, vkBasalt, vkShade, MAKO, vendor SDK, proprietary DLL or model
  file is redistributed by this work.
- The shipped `.fx` files remain the work of their authors with their notices
  intact; the native effects are independent ports of their effect math.
- Users supply any external layer or vendor runtime DLL themselves under that
  project's terms.
