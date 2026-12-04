# NXP input / capture test plugin

A small live test of the two optional interfaces added for Trinity issue #2:

- `nxp.input` — asks the host for exclusive input, then gives it back.
- `nxp.capture` — asks the host for a PNG of the presented frame and polls the
  request id until it is written or failed.

It is not a gameplay mod: it reads no game memory, changes nothing in the game and
holds input only for the few seconds it says it does.

## What it does in a run

One automatic cycle, at the host's frame rate (about 5 s, 6 s and 10 s at 60 fps):

| Frame | Action | What to look for |
| --- | --- | --- |
| 300 | `nxp.input.hold("org.xion.trinity.nxpinputtest")` | the game stops responding to pad, keyboard and mouse; the host log has `nxp.test: input held` |
| 360 | `nxp.capture.request_png("<plugin dir>/nxp-input-test.png")` | the PNG appears next to the plugin; the log has `nxp.test: capture N written -> …` |
| 600 | `nxp.input.release(...)` | play resumes; the log has `nxp.test: input released` |

The panel ("NXP input / capture test") repeats each step with buttons and shows the
counts, so a run can also be driven by hand. If the host has no `nxp.input` or no
`nxp.capture` (for example outside play mode), the plugin logs a warning once and
keeps running.

## Packaging

Build target `nxp_input_test` → `NxpInputTest.dll`. It exports both
`nxp_get_plugin` and, through `hosts/compat/nxmod_adapter.cpp`, `nxmod_init`, so
the EmblemWeave / fefw-recomp / ObeliskChamber loader can load it. A mod folder is:

```
NxpInputTest/
  plugin.json
  emblemweave.json
  exefs/NxpInputTest.dll
```

## Testing without a game

`nxp_host_test` has a mode for it that installs stub `nxp.input`/`nxp.capture`
tables, drives 700 frames and asserts one hold, one capture ending in `.png` and
one release:

```
nxp_host_test NxpInputTest.dll nxpinputtest
```
