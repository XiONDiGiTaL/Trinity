# Linux source ports of existing NxModApi code mods

These directories hold upstream Fire Emblem: Fortune's Weave code-mod sources, copied without logic changes so they
can be built as Linux ELF shared objects against the public `NxModApi` (`engine/fefw-recomp/runtime/include/nxrt/mod_api.h`)
and Trinity's POSIX Win32 shim (`include/trinity/win32_compat/` and `src/compat/win32_compat.cpp`). Each directory
keeps its upstream license file.

| Port | Upstream mod and credits | License | Linux build path |
| --- | --- | --- | --- |
| `one-tend/` | One Tend Max Mount Affinity; credits in upstream README.txt | GPL-3.0-or-later | Pure NxModApi, unchanged source; exports `nxmod_init` |
| `inventory-9999/` | Inventory 9,999 by ebati900 (`ebo900`) | GPL-3.0-or-later | Pure NxModApi; upstream logic tests included |
| `auto-travel/` | Just Take Me There! by ebati900 (`ebo900`) | GPL-3.0-or-later | Pure NxModApi; upstream logic tests included |
| `no-more-clicking/` | Please, No More Clicking! by ebati900 (`ebo900`) | GPL-3.0-or-later | Pure NxModApi; upstream logic tests included |
| `carry-weight/` | Carry Weight by ebati900 (`ebo900`) | GPL-3.0-or-later | Windows API shim; exports `nxmod_early` and `nxmod_init`; logic tests included |
| `quicksave/` | Quick Save by Mikel | GPL-3.0-or-later | Windows API shim; exports `nxmod_init` |
| `turn-control/` | Turn Control (menu edition), upstream GPL source | GPL-3.0-or-later | Windows API shim; exports `nxmod_init` |
| `level-up-reroll/` | Level-Up Reroll by TSChampion, EmblemWeave port by javado; RuntimePatcher by Ronnoc / kybconnor | MIT (see `LICENSE.txt`) | Windows API shim; exports `nxmod_init` |

The copied sources are the exact upstream files. The only adaptation is at build time: a shim port compiles its
upstream `nxmod_init`/`nxmod_early` under an internal name and links `ports/common/win32_port_entry.cpp`, which binds
the host table with `TRINITY_PORTABLE_BIND(api)` and re-exports the standard entry points with
`TRINITY_MOD_EXPORT`. Pure NxModApi ports compile directly with `-fdeclspec` (Clang) or `-D__declspec(x)=` (GCC) and
default symbol visibility.

## Build and test

```bash
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNXP_NXMOD_ROOT=../EmblemWeave/engine/fefw-recomp
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
```

`build-linux/ports/port_*.so` are the eight Linux modules. Install `port_level_up_reroll.so` as
`exefs/level_up_reroll.so` together with its upstream `exefs/level_up_reroll.sites` file (kept at
`ports/level-up-reroll/exefs/level_up_reroll.sites`); EmblemWeave merges that file into the native build.
The harness also validates the `.sites` file's `@nsobid` and hook-site entries. `port_inventory_logic`, `port_auto_travel_logic`,
`port_no_more_clicking_logic` and `port_carry_weight_logic` run the upstream pure-logic tests.
`port_harness` `dlopen`s every port and enters `nxmod_early` (when exported) and `nxmod_init` with a synthetic
NxModApi v6 table and no mapped game. On Arch Linux x64 with GCC 16.2.1 all eight modules loaded and their entries were
entered: `CarryWeight` returned `early=0 init=1`; the pure/shim mods that only need the API returned `init=1`;
`QuickSave` and `TurnControl` returned `init=-2` because the synthetic host has no valid Fortune's Weave build to hook.
`Quicksave`'s panel opens only after a real save call in the game, which this harness does not provide.

That harness proves compilation, ELF loading, symbol resolution and safe entry. It does **not** prove in-game
functionality: no game executable, decoded game data or lifted hook sites were available on this machine, so none of
these ports is gameplay-verified. A port can still decline at start-up on a game build whose addresses it does not
recognise.

## Porting another mod

1. Check that the upstream license permits redistribution and keep its notice.
2. Read its imports with `trinity-compat inspect Mod.dll`. `shim-compatible` means the DLL's Win32 surface is covered
   by the shim for a source rebuild; it does **not** mean the DLL can be loaded directly.
3. Add its source under `ports/<name>/`, add a `trinity_add_port(...)` line in `CMakeLists.txt`, and add the target to
   the `port_harness` test.
4. For new Win32 APIs, extend `include/trinity/win32_compat/` and `src/compat/win32_compat.cpp` rather than editing
   upstream source, and add a check to `tests/win32_compat_test.cpp`.
5. Test with `port_harness`, then with the actual host runtime and game data.

## Remaining mods

- **Native Appearance / Wardrobe**: source is available, but the module includes the Windows GUI stack (`windows.h`,
  `commctrl.h`, `commdlg.h`, `bcrypt.h`, COM controls); it is classified `blocked-windows-specific` and needs a port
  of its UI to the host's UI API. It is not included here.
- **BustScaler**: a packaged x64 DLL whose imports pass the bounded inspector as `shim-compatible`, but no public
  source was present in the compatibility inventory, so it was not recompiled or tested. It stays Windows-only
  until source is available.
- Mods with no public source cannot be ported under this workflow; PE execution on native Linux is not implemented.
