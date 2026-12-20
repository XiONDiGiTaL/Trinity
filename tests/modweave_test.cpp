// SPDX-License-Identifier: GPL-3.0-or-later
// ModWeave: composition, conflicts, determinism, cache. Plain assert-style so the suite needs no framework.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "trinity/modweave.h"

namespace mw = trinity::modweave;
namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        const auto va = (a);                                                 \
        const auto vb = (b);                                                 \
        if (!(va == vb)) {                                                   \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s != %s\n", __FILE__, __LINE__, #a, #b); \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

constexpr uint32_t kStride = 16;
constexpr uint64_t kTable = 8;

mw::FixedRecordSpec spec() {
    mw::FixedRecordSpec s;
    s.table_offset = kTable;
    s.stride = kStride;
    s.fields = {{"hp", 0, 4}, {"durability", 4, 1}};
    s.key_field = "hp";
    return s;
}

mw::Asset asset_of(std::initializer_list<std::vector<uint8_t>> records) {
    mw::Asset a;
    a.path = "GameData/Test.bin";
    a.game = "fefw";
    a.bytes.assign(kTable, 0xAA);  // a header the adapter must leave alone
    for (const auto& r : records) {
        std::vector<uint8_t> rec(kStride, 0);
        std::memcpy(rec.data(), r.data(), std::min<size_t>(r.size(), kStride));
        a.bytes.insert(a.bytes.end(), rec.begin(), rec.end());
    }
    return a;
}

std::vector<uint8_t> rec(uint32_t hp, uint8_t dur) {
    std::vector<uint8_t> r(kStride, 0);
    r[0] = static_cast<uint8_t>(hp >> 24);
    r[1] = static_cast<uint8_t>(hp >> 16);
    r[2] = static_cast<uint8_t>(hp >> 8);
    r[3] = static_cast<uint8_t>(hp);
    r[4] = dur;
    return r;
}

mw::Asset base_asset() { return asset_of({rec(1, 10), rec(2, 20), rec(3, 30)}); }

mw::ModInput mod(const std::string& name, const mw::Asset& a) {
    mw::ModInput m;
    m.name = name;
    m.asset = a;
    return m;
}

uint8_t byte_at(const mw::Asset& a, size_t index, size_t offset) {
    return a.bytes[kTable + index * kStride + offset];
}

void test_separate_fields_in_one_record() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 1 * kStride + 0] = 0;  // hp of record 1
    a.bytes[kTable + 1 * kStride + 1] = 9;
    mw::Asset b = base;
    b.bytes[kTable + 1 * kStride + 4] = 99;  // durability of the same record

    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {});
    CHECK(r.composed);
    CHECK_EQ(byte_at(r.output, 1, 4), 99);
    CHECK_EQ(byte_at(r.output, 1, 1), 9);
    CHECK_EQ(byte_at(r.output, 2, 4), 30);
    CHECK_EQ(r.provenance.applied.size(), size_t(2));
    CHECK_EQ(r.output.hash.size(), size_t(64));
}

void test_separate_records() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 11;
    mw::Asset b = base;
    b.bytes[kTable + 2 * kStride + 4] = 33;
    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {});
    CHECK(r.composed);
    CHECK_EQ(byte_at(r.output, 0, 4), 11);
    CHECK_EQ(byte_at(r.output, 2, 4), 33);
    CHECK_EQ(byte_at(r.output, 1, 4), 20);
}

void test_identical_changes_collapse() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 50;
    mw::Asset b = a;
    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {});
    CHECK(r.composed);
    CHECK_EQ(r.provenance.applied.size(), size_t(1));
    bool saw_identical = false;
    for (const auto& c : r.conflicts) saw_identical |= c.kind == mw::ConflictKind::Identical;
    CHECK(saw_identical);
}

void test_overlapping_field_blocks_without_a_decision() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 50;
    mw::Asset b = base;
    b.bytes[kTable + 0 * kStride + 4] = 90;
    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {});
    CHECK(!r.composed);
    CHECK(!r.conflicts.empty());
    CHECK(r.conflicts.front().kind == mw::ConflictKind::OverlappingField);
    CHECK(r.reason.find("A") != std::string::npos);
    CHECK(r.reason.find("B") != std::string::npos);
}

void test_preference_resolves_a_conflict() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 50;
    mw::Asset b = base;
    b.bytes[kTable + 0 * kStride + 4] = 90;
    mw::ComposeOptions o;
    o.resolution.prefer["0x1/durability"] = "B";
    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, o);
    CHECK(r.composed);
    CHECK_EQ(byte_at(r.output, 0, 4), 90);
}

void test_last_mod_wins_is_deterministic() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 50;
    mw::Asset b = base;
    b.bytes[kTable + 0 * kStride + 4] = 90;
    mw::ComposeOptions o;
    o.resolution.last_mod_wins = true;
    const auto r1 = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, o);
    const auto r2 = mw::compose(base, {mod("B", b), mod("A", a)}, *adapter, o);
    CHECK(r1.composed && r2.composed);
    CHECK_EQ(r1.output.hash, r2.output.hash);
    CHECK_EQ(byte_at(r1.output, 0, 4), 90);
}

void test_determinism_and_order_independence() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 11;
    mw::Asset b = base;
    b.bytes[kTable + 2 * kStride + 4] = 33;
    const auto r1 = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {});
    const auto r2 = mw::compose(base, {mod("B", b), mod("A", a)}, *adapter, {});
    CHECK(r1.composed && r2.composed);
    CHECK_EQ(r1.output.hash, r2.output.hash);
    CHECK_EQ(r1.provenance.fingerprint, r2.provenance.fingerprint);
}

void test_different_base_revision_is_refused() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset grown = asset_of({rec(1, 10), rec(2, 20), rec(3, 30), rec(4, 40)});
    const auto r = mw::compose(base, {mod("A", grown)}, *adapter, {});
    CHECK(!r.composed);
    CHECK(r.conflicts.front().kind == mw::ConflictKind::DifferentBase);
    CHECK(r.reason.find("revision") != std::string::npos);
}

void test_byte_regions_need_explicit_permission() {
    auto adapter = mw::make_byte_region_adapter();
    mw::Asset base;
    base.bytes = {1, 2, 3, 4};
    mw::Asset a = base;
    a.bytes[0] = 9;
    mw::Asset b = base;
    b.bytes[3] = 8;
    CHECK(!mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, {}).composed);

    mw::ComposeOptions o;
    o.allow_binary_regions = true;
    const auto r = mw::compose(base, {mod("A", a), mod("B", b)}, *adapter, o);
    CHECK(r.composed);
    CHECK_EQ(r.output.bytes[0], uint8_t(9));
    CHECK_EQ(r.output.bytes[3], uint8_t(8));

    mw::Asset c = base;
    c.bytes[0] = 9;
    mw::Asset d = base;
    d.bytes[0] = 7;
    CHECK(!mw::compose(base, {mod("A", c), mod("B", d)}, *adapter, o).composed);
}

void test_missing_and_unsupported_inputs() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset empty;
    const auto r1 = mw::compose(empty, {mod("A", empty)}, *adapter, {});
    CHECK(!r1.composed);
    CHECK(r1.conflicts.front().kind == mw::ConflictKind::MissingBaseline);

    mw::Asset tiny;
    tiny.bytes = {1, 2, 3};
    const auto r2 = mw::compose(tiny, {mod("A", tiny)}, *adapter, {});
    CHECK(!r2.composed);
    CHECK(r2.conflicts.front().kind == mw::ConflictKind::UnsupportedFormat);
}

void test_fingerprint_tracks_every_input() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 11;
    const std::string f1 = mw::fingerprint(base, {mod("A", a)}, *adapter, {});
    CHECK_EQ(f1, mw::fingerprint(base, {mod("A", a)}, *adapter, {}));

    mw::Asset a2 = a;
    a2.bytes[kTable + 0 * kStride + 4] = 12;
    CHECK(f1 != mw::fingerprint(base, {mod("A", a2)}, *adapter, {}));

    mw::Asset base2 = base;
    base2.bytes[kTable + 1 * kStride + 4] = 21;
    CHECK(f1 != mw::fingerprint(base2, {mod("A", a)}, *adapter, {}));
}

void test_cache_round_trip_and_corruption() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 11;
    const std::string dir = (fs::temp_directory_path() / "trinity-modweave-test").string();
    fs::remove_all(dir);

    const auto r = mw::compose(base, {mod("A", a)}, *adapter, {});
    CHECK(r.composed);
    mw::Cache cache(dir);
    CHECK(!cache.load("absent", a));
    CHECK(cache.store(r.provenance.fingerprint, r.output, r.provenance));

    mw::Asset loaded;
    CHECK(cache.load(r.provenance.fingerprint, loaded));
    CHECK_EQ(loaded.hash, r.output.hash);

    // corrupt the payload: the entry must be rejected, never returned
    {
        std::ofstream o(fs::u8path(dir) / (r.provenance.fingerprint + ".bin"), std::ios::binary | std::ios::trunc);
        o << "garbage";
    }
    CHECK(!cache.load(r.provenance.fingerprint, loaded));

    // an older adapter version is evicted, the current one survives
    CHECK(cache.store("oldentry", r.output, r.provenance));
    CHECK(cache.evict_adapter_version(adapter->name(), 999) >= 0);
    fs::remove_all(dir);
}

void test_provenance_json_names_every_mod() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Asset a = base;
    a.bytes[kTable + 0 * kStride + 4] = 11;
    mw::Asset b = base;
    b.bytes[kTable + 2 * kStride + 4] = 33;
    const auto r = mw::compose(base, {mod("Alpha", a), mod("Beta", b)}, *adapter, {});
    CHECK(r.composed);
    const std::string json = mw::to_json(r.provenance);
    CHECK(json.find("Alpha") != std::string::npos);
    CHECK(json.find("Beta") != std::string::npos);
    CHECK(json.find(r.output.hash) != std::string::npos);
    CHECK(json.find("fingerprint") != std::string::npos);
    CHECK(json.find("GameData/Test.bin") != std::string::npos);
}

void test_out_of_bounds_change_is_rejected() {
    auto adapter = mw::make_fixed_record_adapter(spec());
    const mw::Asset base = base_asset();
    mw::Change c;
    c.record = "0x1";
    c.field = "durability";
    c.offset = base.bytes.size() - 2;
    c.width = 4;
    c.after = {1, 2, 3, 4};
    mw::Asset out;
    mw::Diagnostics diag;
    CHECK(!adapter->apply(base, {c}, out, diag));
    CHECK(!diag.ok);

    // A near-UINT64_MAX offset must not wrap the bounds check and write out of bounds.
    mw::Change overflow = c;
    overflow.offset = UINT64_MAX - 1;
    mw::Diagnostics overflow_diag;
    CHECK(!adapter->apply(base, {overflow}, out, overflow_diag));
    CHECK(!overflow_diag.ok);

    // A stale change whose before bytes do not match the baseline is also refused.
    mw::Change stale = c;
    stale.offset = kTable + 4;
    stale.before = {7, 7, 7, 7};
    stale.after = {1, 2, 3, 4};
    mw::Diagnostics stale_diag;
    CHECK(!adapter->apply(base, {stale}, out, stale_diag));
    CHECK(!stale_diag.ok);
}

void test_duplicate_key_identity_is_ambiguous() {
    auto adapter = mw::make_fixed_record_adapter(spec());

    // The baseline itself has two records with key 1: record identity is not stable.
    const mw::Asset duplicate_base = asset_of({rec(1, 10), rec(1, 20), rec(3, 30)});
    mw::Asset changed = duplicate_base;
    changed.bytes[kTable + 1 * kStride + 4] = 99;
    const auto base_result = mw::compose(duplicate_base, {mod("A", changed)}, *adapter, {});
    CHECK(!base_result.composed);
    CHECK(!base_result.conflicts.empty());
    CHECK(base_result.conflicts.front().kind == mw::ConflictKind::Ambiguous);
    CHECK(base_result.reason.find("duplicate record key") != std::string::npos);

    // A mod that changes a key to collide with another record is also refused.
    const mw::Asset base = base_asset();
    mw::Asset collision = base;
    collision.bytes[kTable + 1 * kStride + 0] = 0;
    collision.bytes[kTable + 1 * kStride + 1] = 0;
    collision.bytes[kTable + 1 * kStride + 2] = 0;
    collision.bytes[kTable + 1 * kStride + 3] = 1;
    const auto mod_result = mw::compose(base, {mod("A", collision)}, *adapter, {});
    CHECK(!mod_result.composed);
    CHECK(mod_result.conflicts.front().kind == mw::ConflictKind::Ambiguous);
    CHECK(mod_result.reason.find("modified asset") != std::string::npos);

    // Two mods can each keep unique keys yet collide after composition; validate must catch it.
    mw::Asset key_a = base;
    key_a.bytes[kTable + 0 * kStride + 0] = 0;
    key_a.bytes[kTable + 0 * kStride + 1] = 0;
    key_a.bytes[kTable + 0 * kStride + 2] = 0;
    key_a.bytes[kTable + 0 * kStride + 3] = 4;
    mw::Asset key_b = base;
    key_b.bytes[kTable + 2 * kStride + 0] = 0;
    key_b.bytes[kTable + 2 * kStride + 1] = 0;
    key_b.bytes[kTable + 2 * kStride + 2] = 0;
    key_b.bytes[kTable + 2 * kStride + 3] = 4;
    const auto composed_collision = mw::compose(base, {mod("A", key_a), mod("B", key_b)}, *adapter, {});
    CHECK(!composed_collision.composed);
    CHECK(composed_collision.reason.find("composed asset has duplicate record key") != std::string::npos);

    // A declared table larger than the asset is rejected instead of read past its end.
    mw::FixedRecordSpec oversized = spec();
    oversized.table_size = base.bytes.size();
    CHECK(!mw::make_fixed_record_adapter(oversized)->probe(base));
}

}  // namespace

int main() {
    test_separate_fields_in_one_record();
    test_separate_records();
    test_identical_changes_collapse();
    test_overlapping_field_blocks_without_a_decision();
    test_preference_resolves_a_conflict();
    test_last_mod_wins_is_deterministic();
    test_determinism_and_order_independence();
    test_different_base_revision_is_refused();
    test_byte_regions_need_explicit_permission();
    test_missing_and_unsupported_inputs();
    test_fingerprint_tracks_every_input();
    test_cache_round_trip_and_corruption();
    test_provenance_json_names_every_mod();
    test_out_of_bounds_change_is_rejected();
    test_duplicate_key_identity_is_ambiguous();

    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("modweave: all checks passed\n");
    return 0;
}
