// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity ModWeave: compose independent asset modifications from several mods onto one game asset.
//
// A host (EmblemWeave and, later, other launchers) owns discovery, orchestration and presentation. Trinity owns the
// format-independent part: asset identity, the adapter contract, the change representation, three-way comparison,
// conflict classification, deterministic application, provenance and the composition fingerprint.
//
// An adapter is the only part that knows a format. The engine never reads fields itself, so adding support for a new
// game file means adding an adapter, not changing this header or the engine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace trinity::modweave {

constexpr uint32_t kApiVersion = 1;

// ---- identity ---------------------------------------------------------------------------------------------------------

/// Lower-case hex SHA-256. Used for asset identity, output hashes and the composition fingerprint.
std::string sha256_hex(const void* data, size_t size);
std::string sha256_hex(const std::vector<uint8_t>& bytes);

/// One asset as it sits in memory. `path` is the canonical relative game path ("GameData/Item.bin"); `hash` is filled by
/// `identify` when empty.
struct Asset {
    std::vector<uint8_t> bytes;
    std::string path;
    std::string game;
    std::string hash;
};

/// What an asset is: enough to refuse a comparison between things that only share a filename.
struct AssetIdentity {
    std::string path;            ///< canonical relative game path
    std::string game;            ///< game id, e.g. "fefw"
    std::string hash;            ///< SHA-256 of the exact bytes used as the baseline
    std::string format;          ///< adapter format name, e.g. "fixed-record"
    std::string adapter;         ///< adapter name
    uint32_t adapter_version = 0;
};

// ---- changes -----------------------------------------------------------------------------------------------------------

/// One field of one record changed from `before` to `after`. Offsets are absolute in the asset, so applying a change is
/// always a bounded write and never depends on the order the mods were listed in.
struct Change {
    std::string record;              ///< stable record key (index or key field)
    std::string field;               ///< field name declared by the adapter
    uint64_t offset = 0;             ///< absolute byte offset in the asset
    uint32_t width = 0;              ///< bytes written
    std::vector<uint8_t> before;     ///< the baseline bytes at `offset`
    std::vector<uint8_t> after;      ///< the mod's bytes at `offset`
    std::string mod;                 ///< filled in by the engine: which mod contributed this change
};

// ---- conflicts ---------------------------------------------------------------------------------------------------------

enum class ConflictKind {
    Compatible,           ///< independent changes; composition may proceed
    Identical,            ///< two or more mods wrote the same value; applied once
    OverlappingField,     ///< two mods changed the same field to different values
    Structural,           ///< a change moves data, lengths or counts the other mod relies on
    DifferentBase,        ///< a mod's file is not the baseline revision of this asset
    MissingBaseline,      ///< the original asset is unavailable
    UnsupportedFormat,    ///< no adapter can interpret this format
    InvalidModification,  ///< bounds, hashes or serialization failed
    Ambiguous,            ///< evidence is insufficient for an automatic decision
};

const char* to_string(ConflictKind kind);

struct Conflict {
    ConflictKind kind = ConflictKind::Compatible;
    std::string record;
    std::string field;
    std::vector<std::string> mods;    ///< every mod involved, in deterministic order
    std::string detail;               ///< one sentence a user can read
    bool resolved = false;            ///< settled by the user, identically written, or legacy last-mod-wins
};

// ---- adapters ----------------------------------------------------------------------------------------------------------

struct Diagnostics {
    std::vector<std::string> notes;
    std::vector<std::string> errors;
    bool ok = true;

    void note(const std::string& s) { notes.push_back(s); }
    void error(const std::string& s) {
        errors.push_back(s);
        ok = false;
    }
};

enum class DiffStatus {
    Ok,
    Invalid,          ///< the modified asset cannot be interpreted
    DifferentBase,    ///< it is a valid asset, but of another revision (counts/sizes differ structurally)
    Structural,       ///< a change cannot be expressed in fixed-size field writes
    Ambiguous,        ///< record identity is ambiguous, for example duplicate key-field values
};

/// A format adapter. `probe` must not throw on garbage; `diff`, `apply` and `validate` only touch bounded ranges.
class Adapter {
public:
    virtual ~Adapter() = default;

    virtual std::string name() const = 0;
    virtual uint32_t version() const = 0;
    virtual std::string format() const = 0;

    /// True when this adapter understands the asset. Cheap and total: may return false for any input.
    virtual bool probe(const Asset& asset) const = 0;

    /// Changes from `base` to `modified`, relative to the same baseline revision. On a non-Ok status, `out` is cleared.
    virtual DiffStatus diff(const Asset& base, const Asset& modified, std::vector<Change>& out, Diagnostics& diag) const = 0;

    /// Applies already-validated changes to a copy of `base`. Must reject out-of-bounds writes and leave `out` empty.
    virtual bool apply(const Asset& base, const std::vector<Change>& changes, Asset& out, Diagnostics& diag) const = 0;

    /// Structural validation of a freshly serialized asset.
    virtual bool validate(const Asset& asset, Diagnostics& diag) const = 0;

    /// False for adapters that can only describe byte ranges. Their changes prove nothing about independence, so the
    /// engine refuses them unless the caller explicitly allows binary-region composition.
    virtual bool semantic() const { return true; }
};

/// A byte-range adapter: every maximal run of differing bytes is one change. Useful as a fallback and as a test double;
/// it never claims semantic independence.
std::unique_ptr<Adapter> make_byte_region_adapter();

/// One declared field inside a fixed-size record.
struct FieldSpec {
    std::string name;
    uint32_t offset = 0;    ///< relative to the record start
    uint32_t width = 0;     ///< 1, 2, 4 or 8
};

/// A table of fixed-size records at a fixed offset: the shape most game data tables take.
struct FixedRecordSpec {
    uint64_t table_offset = 0;      ///< first record
    uint64_t table_size = 0;        ///< bytes of the table; 0 means "up to the end of the asset"
    uint32_t stride = 0;            ///< record size in bytes
    std::vector<FieldSpec> fields;
    std::string key_field;          ///< field whose value names the record; values must be unique; empty means index
};

std::unique_ptr<Adapter> make_fixed_record_adapter(FixedRecordSpec spec);

// ---- composition -------------------------------------------------------------------------------------------------------

struct ModInput {
    std::string name;    ///< the mod's folder/addon name, used in provenance and conflict text
    std::string version; ///< the mod's version, when known
    Asset asset;         ///< the mod's version of the shared asset
};

/// How to settle a conflict the engine will not settle by itself. Empty by default: nothing is guessed.
struct Resolution {
    /// "record\x1ffield" or "record" (whole record) -> the mod to prefer. A preferred mod is applied, the others dropped.
    std::map<std::string, std::string> prefer;
    /// Mods to leave out of this composition entirely.
    std::vector<std::string> disable;
    /// Preserve the host's old last-mod-wins behaviour instead of composing.
    bool last_mod_wins = false;
};

struct ComposeOptions {
    /// Accept byte-range adapters (only when the caller knows the format is a flat blob).
    bool allow_binary_regions = false;
    /// Explicit user decisions. Without them every unresolved conflict blocks composition.
    Resolution resolution;
};

struct Provenance {
    AssetIdentity base;
    std::vector<std::pair<std::string, std::string>> mods; ///< name, asset hash, in deterministic order
    std::vector<Change> applied;
    std::vector<Conflict> conflicts;
    std::string adapter;
    uint32_t adapter_version = 0;
    std::string output_hash;
    std::string fingerprint;
};

struct ComposeResult {
    bool composed = false;
    Asset output;                         ///< valid only when `composed`
    Provenance provenance;
    std::vector<Conflict> conflicts;      ///< empty when composed without notes
    std::string reason;                   ///< why composition did not happen, for the host's message
};

/// Three-way composition: `base` is the original asset, each `ModInput::asset` is that mod's version of it.
ComposeResult compose(const Asset& base, const std::vector<ModInput>& mods, const Adapter& adapter,
                      const ComposeOptions& options);

/// The composition fingerprint: base hash, every mod asset hash and version, adapter identity/version, and the options
/// that change the result. Identical inputs produce an identical fingerprint and therefore an identical output.
std::string fingerprint(const Asset& base, const std::vector<ModInput>& mods, const Adapter& adapter,
                         const ComposeOptions& options);

/// True when `kind` blocks composition without a resolution.
bool blocks(ConflictKind kind);

// ---- cache -------------------------------------------------------------------------------------------------------------

/// Content-addressed composition cache: `<dir>/<fingerprint>.bin` plus `.json` provenance, written atomically through a
/// temporary file and rename. A corrupt or mismatched entry is a miss, never a wrong answer.
class Cache {
public:
    explicit Cache(std::string dir);
    ~Cache();
    Cache(const Cache&) = delete;
    Cache& operator=(const Cache&) = delete;
    Cache(Cache&&) noexcept;
    Cache& operator=(Cache&&) noexcept;

    /// true when a verified entry was loaded into `out`
    bool load(const std::string& fingerprint, Asset& out) const;
    /// writes the output and its provenance; false on I/O failure, never leaves a partial entry behind
    bool store(const std::string& fingerprint, const Asset& output, const Provenance& provenance) const;
    /// removes one entry
    bool evict(const std::string& fingerprint) const;
    /// removes every entry produced by an adapter version other than `version` (the file records it)
    size_t evict_adapter_version(const std::string& adapter, uint32_t version) const;
    const std::string& dir() const { return dir_; }

private:
    std::string dir_;
};

// ---- reporting ---------------------------------------------------------------------------------------------------------

/// Provenance as JSON, for a host's UI and for `<log>.modweave.json`.
std::string to_json(const Provenance& provenance);

}  // namespace trinity::modweave
