# Trinity integration across the three supported launchers

This document records the integration boundaries for the three projects that share Trinity:
- [EmblemWeave](https://github.com/XiONDiGiTaL/EmblemWeave)
- [fefw-recomp](https://github.com/metrist38/fefw-recomp)
- [ObeliskChamber](https://github.com/xinthefreefallxai/ObeliskChamber)

Trinity is maintained for this three-launcher ecosystem. This is not a generic host-integration tutorial, a reusable recipe for unrelated projects, or a requirement that all three launchers use the same NxModApi version.

## Ownership boundaries

Each launcher owns its application shell, runtime, game state, UI toolkit, settings, update path and release process. Trinity supplies the shared plugin contract, compatibility adapter, common plugin services, registry and ModWeave implementation. A host exposes only capabilities it actually implements.

The launcher discovers and stages the package. The game runtime loads the native module through its existing code-mod loader. The launcher must not load plugin code or treat package metadata as proof of runtime capabilities.

## NxModApi compatibility

The Trinity compatibility adapter is built against EmblemWeave's current NxModApi 7 headers so it can recognize the newest appended member. This is a build-time header dependency, not a runtime requirement for every host.

At runtime, the adapter checks the host's reported API version and declared structure size before accessing appended members. It supports runtime tables 3, 4, 5, 6 and 7. fefw-recomp and ObeliskChamber can remain on API 6; they do not need to adopt API 7 to continue using Trinity.

| Host | Current source API | Expected Trinity behavior |
| --- | ---: | --- |
| EmblemWeave | 7 | Uses the API 7 notice callback when its version, size and function pointer validate. |
| fefw-recomp | 6 | Uses the API 6 compatibility path. API 7-only features remain unavailable. |
| ObeliskChamber | 6 | Uses the API 6 compatibility path. API 7-only features remain unavailable. |

Older packaged runtime versions may expose API 3, 4 or 5. The adapter must continue handling those layouts safely. Never infer an optional feature from a host name or API version alone.

## Optional notice capability

The NXP notice service is optional. It is available only when the host supplies either a validated NxModApi 7 `notice` callback or a compatible native `nxp.notice` table.

EmblemWeave currently supplies the API 7 callback and host-owned notification rendering. The current fefw-recomp and ObeliskChamber API 6 interfaces do not expose an equivalent service. On those hosts, Trinity must leave `NXP_CAP_NOTICE` clear, return `NULL` for `nxp.notice`, and let plugins use the logging fallback.

Installing or updating Trinity cannot create an on-screen notification service inside a host that does not implement one. Do not emulate it with an external window, graphics hook, game-memory patch or another host's private UI.

## Per-launcher integration notes

### EmblemWeave

EmblemWeave owns the native launcher integration and game runtime. Its current API 7 implementation provides the notice callback. The launcher stages the platform-appropriate Trinity runtime into its existing play-mod location and retains its own update and release behavior.

The Windows DLL and Linux ELF shared object are distinct artifacts. Native Linux must load the ELF build; a Windows DLL must not be renamed or loaded as a Linux module.

### fefw-recomp

fefw-recomp retains its API 6 host contract. Trinity's compatibility adapter must continue operating against that table without requiring an API 7 change. Optional capabilities absent from the host remain unavailable.

### ObeliskChamber

ObeliskChamber retains its API 6 host contract. Its host-specific list interface remains host-owned and must be discovered through its explicit interface, not inferred from an NxModApi version or treated as a universal Trinity feature.

## Package and runtime responsibilities

- Keep the platform artifact matched to the runtime that loads it.
- Preserve player settings and existing mod data during updates.
- Do not downgrade a newer installed package.
- Keep optional interfaces absent when a host does not implement them.
- Apply updates on restart where module unloading is unsupported.
- Keep launcher-specific UI and installation conventions in their respective repositories.

The three launchers may use different installation paths and UI conventions. Do not force them into one launcher architecture merely to share Trinity.

## Compatibility evidence

The authoritative host versions, API levels, test evidence and known limitations are maintained in [COMPATIBILITY.md](COMPATIBILITY.md). A build is not a load, a load is not a rendered panel, and a rendered panel is not proof of gameplay behavior.

Update the compatibility matrix when a host implementation or verified runtime result changes. Do not promote a host's status based on a successful Trinity build alone.