# Rendering hook research

Status: December 2026. **`nxp.render` v1 now exists** (direction C: host-owned,
closed set of effects, plugin sets parameters). Section 10 is the implemented
contract; sections 1-9 remain the measurements and trade-offs behind it, and
section 8's research-first order was followed: the host side was written and
measured before the interface was fixed. Depth of field is **not** served: the
measured depth image is real (section 4a), but no host yet samples it in a
depth-aware pass, so `NXP_RENDER_CAP_DEPTH_OF_FIELD` stays reserved rather than
being claimed by a colour blur.

## 1. What the three hosts share

The three game runtimes are the same lineage, not three independent renderers:

| Capability | Where it is | Same in all three? |
| --- | --- | --- |
| Vulkan renderer with dynamic rendering | `src/gfx/vk_renderer.cpp` | Yes (ObeliskChamber ships `fefw_rt.dll` from the same tree) |
| Async capture of the presented frame | `Renderer::request_screenshot` | Yes |
| RGBA copy of the next frame without a file | `Renderer::capture_next_frame` | EmblemWeave, fefw-recomp; Obelisk's build exposes the screenshot provider path |
| PNG encoding on a detached thread | `end_frame` → worker, `g_png_writes` | Yes |
| HDR→SDR mapping for captures | `request_screenshot` write path (`.hdrmap.png`, `.pfm`) | Same code |
| Overlay/UI composited into the frame | `Overlay`, ImGui | Yes |
| Post-processing hook for third parties | — | **None** |

The last row is the whole problem. Each host draws the game, then its own
overlay, then presents; nothing between "game finished rendering" and "present"
is reachable from outside the runtime. A shared hook therefore requires host-side
work in at least one launcher before any ABI can be honest.

Related, and deliberately out of scope: fefw-recomp's frame generation
(`nvn_framegen.cpp`, DLSS-FG) creates interpolated frames. It is unresolved
whether a capture or a hook should see generated frames; the existing capture
path takes the presented frame, which may include one.

## 2. What a rendering hook would need to know

These are the requirements the design has to answer, in the order they constrain
it:

1. **Frame identity and timing.** One callback per presented frame, on which
   thread, and whether it may block. `nxp.frame` already runs on the game main
   thread; the UI callback runs on the presenting thread. A render hook is a
   third contract.
2. **Images.** Colour is available (BGRA8 or HDR16F). Depth exists for
   depth-tested passes, but its format, sample count and whether it survives to
   the end of the frame are renderer details. MSAA resolve and depth
   downsampling are the host's business, not a plugin's.
3. **Ownership and synchronisation.** The host owns the swapchain and the
   in-flight frames. A plugin must never wait on the GPU from a UI or frame
   callback; any effect has to be recorded into the host's command buffer within
   the host's fence window.
4. **API boundary.** The hosts are Vulkan-only today, but the ABI is C and must
   not leak `VkImage`, `VkDevice` or a queue. A Linux port is Vulkan too, so this
   is a maintainability constraint rather than a portability one: exposing Vulkan
   types makes every future host implementation all-or-nothing.
5. **Cost and failure.** A failing effect must not break presentation, and an
   effect that is slow must degrade to "off", not to dropped frames.
6. **Depth is optional.** Post-process colour effects (tone mapping, colour
   grading, sharpening) need colour only. SSAO, fog and outline effects need
   depth. An interface that requires depth excludes hosts that cannot provide it
   at frame end.

## 3. Candidate designs

### A. Frame-end callback with abstracted images

```c
typedef struct NxpRenderFrame {
    uint32_t width, height;
    uint32_t color_format;      /* NXP_RENDER_RGBA8, NXP_RENDER_RGBA16F */
    uint32_t depth_format;      /* NXP_RENDER_DEPTH_NONE when unavailable */
    uint64_t color_handle;      /* host-defined, opaque to the plugin */
    uint64_t depth_handle;
} NxpRenderFrame;
```

The plugin gets handles it cannot interpret, plus a separate host function to
record its pass. This is only useful if the ABI also exposes a way to *draw*, and
that is where it collapses: recording a pass needs a device, a queue, a command
buffer and shader modules. Either those become part of NXP (a Vulkan-shaped ABI)
or the host runs a fixed set of plugin-provided shaders against a fixed binding
layout (a mini render graph, which none of the hosts has).

**Trade-off:** smallest surface for colour-only effects, but only if the effect
is expressed as a shader the host compiles and dispatches. That is a real design,
not a hook, and it needs two hosts to agree on the shader stage and bindings.

### B. Shared texture exchange

The host exports the colour (and optionally depth) as a shareable texture —
Vulkan external memory on Linux, a shared NT handle on Windows. The plugin
renders into it with its own device.

**Trade-off:** maximum freedom, and it is what external injectors already do
sideways. It also requires a second Vulkan device or a shared device, cross-API
handle plumbing, and synchronisation the plugin owns. It is the least portable
and the most likely to break under driver updates. Not appropriate for an ABI
that three independent launchers must implement.

### C. Named pass hook with host-owned effects

A closed, named list of effect points (`scene_color`, `ui_over`, `final_color`),
each with a host-defined fixed set of parameters (exposure, saturation, LUT), and
a plugin that *configures* the host's built-in effect instead of drawing.

**Trade-off:** trivially safe, no GPU handles cross the boundary, works on any
renderer including a future non-Vulkan one. It cannot express novel effects. It
is closer to "settings interface" than "rendering API", which may be exactly what
a code mod wants — but it does not satisfy "shared rendering hook" as proposed.

### D. External interop (ReShade-style), documented rather than built

Declare that heavy post-processing belongs to an external injector, and give a
plugin only what it needs to cooperate: renderer identity, frame timing, and a
"the host is not capturing this frame" flag.

**Trade-off:** zero ABI risk, no host work, and it matches what users already do.
It does not give a mod a portable way to add an effect, and it interacts badly
with HDR and frame generation, which an injector also has to understand.

## 4. Responsibilities: host or Trinity

Any design that survives this research has to split work the same way the rest of
NXP does: Trinity defines and versions the contract, the host does everything
that touches the device.

| Responsibility | Owner | Why |
| --- | --- | --- |
| Interface text, version, table size, ABI checks | Trinity (`include/nxp/nxp.h`) | One definition three hosts compile against |
| Forwarding the name from a native bridge to the runtime | Trinity adapter (`hosts/compat/`), when it has the table | The adapter must never answer for a capability it cannot serve |
| Swapchain, in-flight frames, fences, command buffers | Host | Device state cannot cross a C ABI safely |
| MSAA resolve, depth downsampling, HDR→SDR for captures | Host | Renderer details that differ per host and per config |
| Compiling shaders, validating bindings, catching device loss | Host | A plugin must not be able to break presentation |
| Passing images to a plugin | Host, only through an abstracted form the design defines | No `VkImage`, `VkDevice`, queue or handle from a specific backend |
| Enabling, disabling and ordering effects | Host, with plugin intent expressed as data | A plugin cannot own a hook point it might not get back |
| Per-frame allocation, texture upload, resource lifetime | Host | Anything surviving a plugin unload is the host's to free |
| Persisting a plugin's effect settings | `nxp.settings`, not the render interface | Already has a tested storage contract |
| Deciding that an interface exists at all | Trinity, after two hosts agree | The reason this is research and not an ABI |

Two rules follow from the table and constrain every candidate design:

1. **No backend type in a shared table.** The hosts are Vulkan today, which makes
   this a maintainability rule rather than a portability one: a `VkImage` member
   would make every future host all-or-nothing, including a Linux host on the same
   renderer.
2. **No plugin-owned GPU resource.** If a plugin can allocate a texture the host
   samples, the host has to free it when that plugin unloads or crashes, and the
   ABI has to say how. Host-owned resources avoid the question entirely.

## 4a. Measured: what a frame-end callback sees (December 2026)

The first step of section 8 was built and run rather than estimated. The EmblemWeave runtime now carries a
**test-only** frame-end probe (`NXRT_FRAME_END_PROBE=1`, `Renderer::set_frame_end_probe`), and the graphics harness
records what the renderer actually holds when `end_frame` runs. Nothing here is in `nxp.h` and no plugin can reach it.

```text
pwsh runtime/scripts/run_gfx_tests.ps1 gfx_frame_end_probe
```

| Run | Presented colour | Depth target | Samples | Depth size | Layout at frame end | Still attached |
| --- | --- | --- | --- | --- | --- | --- |
| synthetic scene, 640x360, headless | `VK_FORMAT_B8G8R8A8_UNORM` (44) | none | — | — | — | no |
| NVN triangle into a D24S8 target, 64x48 | `VK_FORMAT_B8G8R8A8_UNORM` (44) | `VK_FORMAT_D32_SFLOAT_S8_UINT` (130) | 1 | 64x48 | `DEPTH_STENCIL_ATTACHMENT_OPTIMAL` (3) | no (pass closed) |

What this establishes:

- The frame-end colour image is BGRA8 in SDR on this GPU (AMD Radeon RX 7900 XT), as `FrameInfo` reports it.
- Depth survives to frame end as a normal image, left in `DEPTH_STENCIL_ATTACHMENT_OPTIMAL`, with the pass that used it
  already closed. A hook can sample it, but it must not assume `SHADER_READ_ONLY_OPTIMAL`.
- The depth format is the backend's choice, not a fixed property of the NVN format: `NVN_FORMAT_DEPTH24_STENCIL8` maps to
  the pair `VK_FORMAT_D24_UNORM_S8_UINT` / `VK_FORMAT_D32_SFLOAT_S8_UINT` (`nvn_format.cpp`) and the validation GPU
took the 32-bit float fallback. An ABI that names a depth format has to report what the host has, not what the mod asked for.
- Sample count was 1. MSAA depth (4x/8x) is not measured yet; the probe reports the NVN sample count when a scene uses one.

Limits: both rows are synthetic harness frames, not gameplay. No decoded game dump was available for this validation, so
the real game's depth formats, MSAA use and resize behaviour still need one window run per host.

## 5. Ordering, enable/disable and cleanup

These are the parts a callback alone does not answer, and the ones most likely to
be got wrong silently:

- **Ordering.** Effects run in a host-defined order — registration order within a
  named pass point, with the host's own overlay always last. A plugin cannot ask
  to run after the overlay or after another plugin; if that is ever needed, the
  host adds more pass points rather than letting plugins sort themselves.
- **Enable/disable.** Toggling an effect must be a host-side state change that
  skips recording its pass, not a resource teardown per frame. Disabling is how a
  slow effect degrades: the host measures the pass and turns it off rather than
  dropping frames.
- **Failure.** A plugin effect that throws, returns an error or produces an
  invalid command is disabled for the rest of the session and logged once; the
  frame presents without it. Presentation is never conditional on a plugin.
- **Cleanup.** Effects are released on plugin shutdown, on unload, on game exit
  and on device loss. Because the host owns every resource, cleanup is a host
  operation with no plugin participation required — the same rule `nxp.input`
  already follows for a hold a plugin forgets to release.
- **Persistence.** Which effects are on is host settings, not plugin state; a
  plugin that wants its choice remembered stores it through `nxp.settings`.

## 6. Backends and future hosts

- The ABI is C and versioned; a host that renders with something other than
  Vulkan must be able to implement the same semantics, so the interface may talk
  about *passes*, *formats* and *budgets*, never about a device or a queue.
- A future host that cannot provide depth still implements the colour path; depth
  is an optional member the way `nxp.input`'s readers are.
- Texture exchange between devices (design B) is backend-specific by nature. If a
  host wants it, it belongs in a host-specific interface outside the shared set,
  which is exactly the escape hatch `nxp.render.experimental` in section 8 gives.
- A host that only implements capture (which all three do today) is not required
  to implement a render hook. The two remain separate names.

## 7. Unresolved questions

1. **Generated frames.** fefw-recomp can interpolate frames (frame generation).
   Does a render effect run on the real frame, the generated one, or both? Capture
   currently takes whatever was presented, which may be generated.
2. **HDR.** Effects may want linear HDR; captures are mapped to SDR. One pass
   point cannot be both, so the design needs either two points or a declared
   colour space per point.
3. **Depth at frame end.** Format, sample count and whether the depth image is
   still bound when the overlay runs differ per renderer and are unmeasured.
4. **Cost budget.** What the host does when an effect exceeds its budget is
   decided (disable), but the budget itself is not: milliseconds, a share of the
   frame, or a user setting.
5. **Write access.** Every candidate so far lets a plugin read the frame; whether
   an effect may replace it (and what the overlay then draws on) is open.
6. **Verification without a window.** Capture and input can be tested headless.
   A render effect cannot, so the acceptance test for `nxp.render` v1 has to
   include one host window run per host.
7. **Naming and version.** Resolved after this list was written: `nxp.render` v1
   is in `nxp.h` and implemented by a host (section 10). The name and version
   are part of the ABI now.

## 8. Recommendation

This section records the research that preceded section 10; steps 1 to 3 were
carried out there. The remaining acceptance criterion is one window run per host:

1. Get one host to expose a *minimal experimental* callback that only reports
   frame end with dimensions and colour format (no handles, no drawing). That
   answers the threading and lifetime questions with real code and no ABI
   commitment.
2. Measure what depth actually looks like at frame end on each renderer: format,
   sample count, whether it is still bound when the overlay runs.
3. Decide between A-with-shaders and C by writing one real effect (a colour
   grade) twice and comparing the host-side code.
4. Only then propose `nxp.render` v1. A candidate name and version are reserved
   in `docs/PREFIXES.md` territory; nothing is added to `nxp.h` until two hosts
   have requirements that agree.

An experimental escape hatch, if a host wants to prototype before the ABI exists:
an interface name outside the versioned set (`nxp.render.experimental`) that a
host may implement and that no plugin may depend on. It must never be documented
as stable, and removing it later must not break a plugin that checks
`get_interface` correctly.

## 9. Explicit non-goals for now

- No GPU handles, Vulkan types or shader modules in `nxp.h`.
- No effect list or parameter schema; those belong to the design that wins.
- No changes to any reference launcher as part of this research.
- No claim that an effect "works" in a host until it has been seen in that host's
  window.

## 10. Implemented: `nxp.render` v1

A host-owned effect table, in the shape direction C predicts. The plugin sets
parameters; the host owns every GPU object, the pass and the ordering.
`include/nxp/nxp.h` is authoritative; the EmblemWeave runtime mirrors the layout
with static asserts (`nxrt/mod_nxp.h`) so a drift becomes a compile error.

```c
typedef struct NxpRenderApi {
    uint32_t size, version;
    uint32_t (*capabilities)(void);
    int (*frame_info)(NxpRenderFrameInfo* out);   /* 1 filled, 0 not known yet */
    int (*set_grade)(const NxpRenderGrade* grade);/* 1 applied, 0 rejected */
    void (*clear_grade)(void);
} NxpRenderApi;
```

The grade carries exposure, contrast, saturation, shadows and highlights (the
original set), then gamma and black level and an `enabled` switch appended
without changing the version. `size` selects which members are meaningful: a
host reads the appended pair only when `size >= NXP_RENDER_GRADE_V1_FULL_SIZE`,
and an older plugin that fills `NXP_RENDER_GRADE_V1_SIZE` still works.

Rules and why they are these rules:

| Rule | Reason |
| --- | --- |
| No image, device, queue or shader in the table | Section 4: a `VkImage` member makes every other host all-or-nothing |
| `set_grade` returns 0 for an effect the host cannot serve | A plugin must learn it is unsupported, not see a silent no-op |
| Out-of-range values reject the whole call | Half-applied grading is harder to diagnose than none |
| The grade runs before the capture copy | A capture has to contain what the player saw |
| The host applies one grade per frame, last call wins | No plugin ordering problems, no unbounded passes |
| `clear_grade` is host-only and needs no plugin | Unload, shutdown and device loss must leave a clean frame |
| Depth is a capability bit, not a texture | The measured depth image exists, but exposing it would leak the backend |

EmblemWeave's first implementation serves `NXP_RENDER_CAP_GRADE` (scene grading
parameters the renderer already applies before its tone map) and
`NXP_RENDER_CAP_PICTURE` (contrast, saturation, black level, gamma in the
present step). It reports no depth capability: its frame-end probe is test-only,
so the interface does not pretend a plugin can reach depth.

Verified: ABI layout and C-header compilation (`tests/nxp_abi_test.cpp`,
`tests/nxp_c_header.c`). Not yet verified: a window run with a real plugin
driving the grade while a capture is taken — that remains section 8's acceptance
criterion for calling the effect "working". Returns to research if a second host
cannot serve grade and picture with the same semantics.
