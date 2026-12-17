// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/inventory_9999_logic.h"

#include <cstdio>
#include <vector>

using namespace inventory_9999::logic;

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(x) Check((x), #x, __LINE__)

uint64_t MakeItemRaw(uint16_t id, uint8_t used = 0, uint8_t flags = 0, uint32_t refine = 0) {
    return (static_cast<uint64_t>(refine) << 32) |
           (static_cast<uint64_t>(flags) << 24) |
           (static_cast<uint64_t>(used) << 16) |
           static_cast<uint64_t>(id);
}

void TestHeaderValidationAndExpansionCheck() {
    const int32_t stackables = 85;
    TransporterHeaderView vanilla{};
    vanilla.begin = 0x10000000ULL;
    vanilla.end = vanilla.begin + static_cast<uint64_t>(kVanillaNonStackCap + stackables) * sizeof(PackedSlot12);
    vanilla.cap = vanilla.end;
    vanilla.nonstack_capacity = kVanillaNonStackCap;
    vanilla.stackable_count = stackables;
    vanilla.total_slots = kVanillaNonStackCap + stackables;
    vanilla.used_nonstack = 120;
    vanilla.used_stackable = 14;

    CHECK(ValidateExpandableHeader(vanilla));
    CHECK(!IsAlreadyExpandedHeader(vanilla));

    // Corrupt byte span / capacities / pointers must fail safely.
    {
        auto bad = vanilla;
        bad.end -= 12;
        CHECK(!ValidateExpandableHeader(bad));
    }
    {
        auto bad = vanilla;
        bad.nonstack_capacity = 500;
        CHECK(!ValidateExpandableHeader(bad));
    }
    {
        auto bad = vanilla;
        bad.stackable_count = kMaxStackableTypes + 1;
        bad.total_slots = kVanillaNonStackCap + bad.stackable_count;
        bad.end = bad.begin + static_cast<uint64_t>(bad.total_slots) * sizeof(PackedSlot12);
        bad.cap = bad.end;
        CHECK(!ValidateExpandableHeader(bad));
    }
    {
        auto bad = vanilla;
        bad.used_nonstack = kVanillaNonStackCap + 1;
        CHECK(!ValidateExpandableHeader(bad));
    }
    {
        auto bad = vanilla;
        bad.cap = bad.end - 1;
        CHECK(!ValidateExpandableHeader(bad));
    }

    TransporterHeaderView expanded{};
    expanded.begin = 0x20000000ULL;
    expanded.end = expanded.begin + static_cast<uint64_t>(kExpandedNonStackCap + stackables) * sizeof(PackedSlot12);
    expanded.cap = expanded.end;
    expanded.nonstack_capacity = kExpandedNonStackCap;
    expanded.stackable_count = stackables;
    expanded.total_slots = kExpandedNonStackCap + stackables;
    expanded.used_nonstack = 2500;
    expanded.used_stackable = 14;

    CHECK(!ValidateExpandableHeader(expanded));
    CHECK(IsAlreadyExpandedHeader(expanded));
}

void TestBuildExpandedSlotArrayPreservesItemsAndRelocatesStackables() {
    const int32_t S = 42;
    std::vector<PackedSlot12> old_slots(static_cast<size_t>(kVanillaNonStackCap + S));
    for (int32_t i = 0; i < kVanillaNonStackCap + S; ++i) {
        old_slots[static_cast<size_t>(i)].slot_index = static_cast<uint16_t>(i);
    }

    // Put distinct weapons (with used durability + refine/flags) and non-weapons in 0..998.
    old_slots[0] = {0, 1, MakeItemRaw(10u, 7u, 0x01u, 0x00020003u)};
    old_slots[412] = {412, 1, MakeItemRaw(255u, 2u, 0x04u, 0x00010005u)};
    old_slots[998] = {998, 1, MakeItemRaw(499u, 0u, 0x00u, 0u)};

    // Populate stackables at 999..999+S-1 (some count == 0 pre-allocated empty, some > 0).
    old_slots[kVanillaNonStackCap + 0] = {static_cast<uint16_t>(kVanillaNonStackCap + 0), 35, MakeItemRaw(901u)};
    old_slots[kVanillaNonStackCap + 17] = {static_cast<uint16_t>(kVanillaNonStackCap + 17), 0, MakeItemRaw(918u)};
    old_slots[kVanillaNonStackCap + S - 1] = {static_cast<uint16_t>(kVanillaNonStackCap + S - 1), 999, MakeItemRaw(942u)};

    std::vector<PackedSlot12> out;
    CHECK(BuildExpandedSlotArray(
        old_slots.data(), kVanillaNonStackCap, S, kExpandedNonStackCap, out));
    CHECK(static_cast<int32_t>(out.size()) == kExpandedNonStackCap + S);

    // Check preserved non-stackable slots.
    CHECK(out[0].slot_index == 0);
    CHECK(out[0].count == 1);
    CHECK(out[0].item_raw == MakeItemRaw(10u, 7u, 0x01u, 0x00020003u));

    CHECK(out[412].slot_index == 412);
    CHECK(out[412].count == 1);
    CHECK(out[412].item_raw == MakeItemRaw(255u, 2u, 0x04u, 0x00010005u));

    CHECK(out[998].slot_index == 998);
    CHECK(out[998].count == 1);
    CHECK(out[998].item_raw == MakeItemRaw(499u, 0u, 0x00u, 0u));

    // Check newly opened slots [999..9998] are empty with sequential slot_index.
    for (int32_t i = kVanillaNonStackCap; i < kExpandedNonStackCap; ++i) {
        CHECK(out[static_cast<size_t>(i)].slot_index == static_cast<uint16_t>(i));
        CHECK(out[static_cast<size_t>(i)].count == 0);
        CHECK(out[static_cast<size_t>(i)].item_raw == 0ULL);
    }

    // Check relocated stackable slots [9999..9999+S-1].
    CHECK(out[kExpandedNonStackCap + 0].slot_index == static_cast<uint16_t>(kExpandedNonStackCap + 0));
    CHECK(out[kExpandedNonStackCap + 0].count == 35);
    CHECK(out[kExpandedNonStackCap + 0].item_raw == MakeItemRaw(901u));

    CHECK(out[kExpandedNonStackCap + 17].slot_index == static_cast<uint16_t>(kExpandedNonStackCap + 17));
    CHECK(out[kExpandedNonStackCap + 17].count == 0);
    CHECK(out[kExpandedNonStackCap + 17].item_raw == MakeItemRaw(918u));

    CHECK(out[kExpandedNonStackCap + S - 1].slot_index == static_cast<uint16_t>(kExpandedNonStackCap + S - 1));
    CHECK(out[kExpandedNonStackCap + S - 1].count == 999);
    CHECK(out[kExpandedNonStackCap + S - 1].item_raw == MakeItemRaw(942u));

    // Invalid inputs fail safely.
    CHECK(!BuildExpandedSlotArray(nullptr, kVanillaNonStackCap, S, kExpandedNonStackCap, out));
    CHECK(!BuildExpandedSlotArray(old_slots.data(), 500, S, kExpandedNonStackCap, out));
    CHECK(!BuildExpandedSlotArray(old_slots.data(), kVanillaNonStackCap, -1, kExpandedNonStackCap, out));
}

}  // namespace

int main() {
    TestHeaderValidationAndExpansionCheck();
    TestBuildExpandedSlotArrayPreservesItemsAndRelocatesStackables();

    if (g_failures == 0) {
        std::printf("All Inventory-9999 logic tests PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) FAILED.\n", g_failures);
    return 1;
}
