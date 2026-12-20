# ModWeave

ModWeave composes several mods' edits to one game asset when those edits are independent, refuses when they are not, and
records exactly what it did. It lives in Trinity because the rules are not EmblemWeave's: any launcher can call the same
engine. A host owns discovery, orchestration, rebuilds and presentation; Trinity owns identity, adapters, change
representation, three-way comparison, conflicts, determinism and provenance.

- Public contract: `include/trinity/modweave.h`
- Engine: `src/modweave/engine.cpp`
- Adapters: `src/modweave/adapters.cpp`
- Host front end: `trinity-modweave compose ...` (`tools/modweave/main.cpp`)
- Tests: `tests/modweave_test.cpp` (`ctest -R modweave`)

## Asset identity

An asset is identified by its canonical game path, SHA-256 of the exact baseline bytes, the game id, and the adapter
name/version/format that interpreted it. Two files with the same name are never assumed equal: the base hash is part of
the composition fingerprint, and an adapter that finds a different revision refuses instead of guessing.

## Adapters

An adapter is the only format-aware component. It must provide:

| Operation | Requirement |
| --- | --- |
| `probe` | total, cheap, never throws on garbage |
| `diff` | changes from the baseline to a modified file; `DifferentBase`, `Structural`, `Invalid` or `Ambiguous` when it cannot express them |
| `apply` | bounded writes onto a copy of the baseline; rejects anything out of range, overflowed bounds or stale before-bytes |
| `validate` | structural check of the serialized result |
| `semantic` | false for byte-range adapters, whose changes prove nothing about independence |

Two adapters ship today:

- **fixed-record** — a table of fixed-size records at a fixed offset with declared fields (`FieldSpec`: name, offset,
  width) and an optional key field. This is the shape most game data tables take and it is manifest-driven: no format is
  hardcoded in the engine or the adapter. When a key field is declared, its values must be unique in the baseline,
  the modified asset and the composed result. Duplicate keys return `DiffStatus::Ambiguous` or fail validation, so
  record identity is never guessed. A declared table size beyond the asset end is rejected.
- **byte-region** — maximal runs of differing bytes. The engine refuses it unless the caller passes
  `--allow-binary`/`ComposeOptions::allow_binary_regions`, and even then it is a byte-level result, not a semantic one.

Adding a format means adding an adapter (or a `FixedRecordSpec` manifest), not touching the engine.

## Change representation

A change is a record key, a field name, an absolute offset, a width, the baseline bytes and the mod's bytes. Because the
offset is absolute, applying is a bounded write and composition never depends on the order the mods were listed in.

## Composition rules

1. Every mod is diffed against the same baseline. A mod whose asset is another revision fails with `different-base`.
   A baseline or modification with duplicate key-field values fails with `ambiguous`.
2. Changes are grouped by `record/field`:
   - all mods wrote the same bytes → applied once, recorded as `identical`;
   - different bytes → `overlapping-field`; composition stops unless a resolution exists.
3. Chosen writes are sorted by offset; two writes that share a byte are an `overlapping-field` conflict.
4. The result is applied through the adapter, validated, then hashed.
5. Provenance records the base identity, every mod and its asset hash, every applied change, every conflict, the adapter
   identity, the output hash and the fingerprint.

Determinism: inputs are canonically ordered (mods by name), writes are sorted by offset, and the fingerprint covers the
base hash, each mod's hash and version, the adapter name/version/format and the options that affect the result. The same
inputs therefore produce the same bytes and the same fingerprint.

## Conflict classification

`compatible`, `identical`, `overlapping-field`, `structural`, `different-base`, `missing-baseline`,
`unsupported-format`, `invalid-modification`, `ambiguous`. `ambiguous` covers a keyed fixed-record table with duplicate
key values, where record identity cannot be proved. Everything except `compatible` and `identical` blocks
composition until it is settled.

Resolution options (`ComposeOptions::resolution`): prefer a mod for a `record/field` or a whole record, disable a mod, or
`--last-mod-wins` to preserve a host's previous behaviour. Nothing is chosen automatically and no unresolved conflict is
ever reported as a merge.

## Cache

`Cache` stores `<dir>/<fingerprint>.bin` and `<dir>/<fingerprint>.json`, written to a temporary file and renamed so an
interrupted write never replaces a good entry. Loading verifies the stored output hash: a corrupt entry is a miss.
`evict_adapter_version` drops entries produced by a different adapter version. The fingerprint includes every input that
changes the result, so changing one mod, one acpi version or one option only invalidates the compositions that depend on it.

## Firebird's Weave + Weapon Durability: findings

Measured on the installed packages, base `GameData/Item.bin` from the game dump:

| Property | Firebird's Weave 1.00.05 | Weapon Durability |
| --- | --- | --- |
| File | `romfs/GameData/Item.bin` | `romfs/GameData/Item.bin` (+ `Item_P0.bin`, `Item_P1.bin`) |
| Size | 3,018,255 bytes | 1,048,381 bytes (same as base) |
| Change method | whole-file replacement | 562 single-byte edits in place |
| Records | 6,618 × 456-byte records at offset 320 | 2,298 × 456-byte records at offset 320 |
| Fields changed | not a delta at all | one byte per item record, offset 79, all set to 99 |
| Verdict | different asset revision | composable with the base |

`trinity-modweave` composes Weapon Durability alone against the base and reproduces the mod's own file byte-for-byte
(SHA-1 `26f9c5ec…`), which validates the record layout, the field offset and serialization on real data. Combined with
Firebird's Weave it refuses with:

```
Firebird's Weave: the record counts differ (2298 vs 6618): the mod was built on another revision
```

That is the honest result: Firebird ships a different revision of the table (a superset with more items), so applying
Weapon Durability's per-record edits by index would write the wrong items. Rebasing is possible in principle — 99.8% of
the base item names occur in Firebird's file — but it needs a record-identity field that the format does not expose
verifiably. Until an adapter can key records by a stable id, the pair keeps the existing last-mod-wins behaviour and is
reported as `different-base`, not merged.

## Security

Adapters treat every byte as untrusted: no execution, every write bounds-checked with overflow-safe arithmetic, every
size and offset validated before use, stale changes with mismatched baseline bytes rejected, and no file is ever
modified in place (the engine works on copies and the cache writes atomically). Mod archives are not extracted by
ModWeave.

## Tests

`modweave_test` covers separate fields in one record, separate records, identical changes, unresolved overlap,
user preference, legacy last-mod-wins, determinism and order independence, different-base refusal, duplicate key
identity refusal, byte-region refusal/permission, missing baseline, unsupported format, fingerprint invalidation,
cache round-trip and corruption, provenance JSON, oversized table rejection, out-of-bounds and overflowed offsets,
and stale before-byte rejection.
