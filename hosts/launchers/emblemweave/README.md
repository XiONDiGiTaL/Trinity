# EmblemWeave launcher adapter

EmblemWeave's launcher is native egui/Rust. It cannot import the HTML/CSS surface used by the two Tauri launchers.

The integration contract is:

1. Trinity is a folded section of the Mods page: `apps/emblemweave/src/pages/mods.rs` calls `trinity::section(...)`. Do not add a `Page::Trinity` variant or a `NavGroup::Trinity` group.
2. Keep the host's navigation tests passing. `nav_groups_cover_every_page_once` still holds because no page is added, and `trinity_has_no_sidebar_destination` asserts Trinity has neither a page label nor a navigation group.
3. Embed `shared/catalog.json` and `shared/prefixes.json` as `apps/emblemweave/src/pages/trinity_catalog.json` and `trinity_prefixes.json`, and read them with `include_str!` and `serde_json`.
4. Draw host cards, the listing table and the prefix table with the existing `widgets` and palette. Do not import a second design system.
5. Keep check, update and runtime-evidence work in `trinity_update.rs`; the section must not load plugin DLLs.
6. Add the native NXP adapter in the runtime separately.

No EmblemWeave source file has been changed by this repository. The section is a host integration task, not a shared UI file. The exact egui implementation belongs in the EmblemWeave checkout and its review process.

The shared data files are stable inputs. A launcher can embed them, fetch them at build time, or copy them through a release script; it must not edit them at runtime.
