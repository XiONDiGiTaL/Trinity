# Rendering hook research

Status: December 2026. **Research only.** No rendering API is defined, committed
or promised here. Issue #2 chose direction C (a shared rendering hook) as the
preferred long-term shape, but explicitly deferred its design. This document
records what the reference hosts can and cannot offer, the candidate designs
with their trade-offs, and the questions that must be answered before an
interface is written.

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

## 4. Recommendation

Keep researching; do not finalise. The concrete next steps, in order:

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

## 5. Explicit non-goals for now

- No GPU handles, Vulkan types or shader modules in `nxp.h`.
- No effect list or parameter schema; those belong to the design that wins.
- No changes to any reference launcher as part of this research.
- No claim that an effect "works" in a host until it has been seen in that host's
  window.
