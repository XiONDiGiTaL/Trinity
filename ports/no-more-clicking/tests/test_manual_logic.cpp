// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/manual_logic.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace manual_stacking::logic;

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(x) Check((x), #x, __LINE__)

void TestManualClassification() {
    // Stock manual & CompleteManualWithBullion weapon manual (category 54, kind 14, use 15, target 12..24).
    for (uint8_t tgt = 12; tgt <= 24; ++tgt) {
        ItemMeta stock{100, 14, 15, tgt, 1, 20, 54};
        CHECK(IsProficiencyManual(stock));
        CHECK(TargetToMasteryType(tgt) == static_cast<int32_t>(tgt - 12));

        ItemMeta cmwb{200, 14, 15, tgt, 1, 100, 54};
        CHECK(IsProficiencyManual(cmwb));
    }

    // Stat boosters (category 55, target 1..11) must NOT match.
    for (uint8_t tgt = 1; tgt <= 11; ++tgt) {
        ItemMeta booster{300, 14, 15, tgt, 1, 2, 55};
        CHECK(!IsProficiencyManual(booster));
        CHECK(TargetToMasteryType(tgt) == -1);
    }

    // Invalid / edge item metadata.
    CHECK(!IsProficiencyManual(ItemMeta{1, 14, 15, 11, 1, 20, 54}));
    CHECK(!IsProficiencyManual(ItemMeta{1, 14, 15, 25, 1, 20, 54}));
    CHECK(!IsProficiencyManual(ItemMeta{1, 14, 15, 12, 2, 20, 54}));  // multi-use excluded
    CHECK(!IsProficiencyManual(ItemMeta{1, 14, 15, 12, 1, 0, 54}));   // zero power excluded
    CHECK(!IsProficiencyManual(ItemMeta{1, 14, 5, 12, 1, 20, 54}));   // wrong use
    CHECK(!IsProficiencyManual(ItemMeta{1, 3, 15, 12, 1, 20, 54}));   // wrong kind
    CHECK(TargetToMasteryType(25) == -1);
}

void TestPowerAndCanonicalKeys() {
    const uint64_t normal = 0x00000001'00000064ULL;  // id=100, used=0, flags=0, refine=1
    const uint64_t diff_upper_flags = 0x00000001'04000064ULL;  // bits cleared by & ~0x07000000 in flags
    const uint64_t halved = 0x00000001'08000064ULL;  // bit 3 of byte +3 (0x08 << 24)
    const uint64_t used_one = 0x00000001'00010064ULL;  // used_count = 1

    CHECK(UnitItemId(normal) == 100);
    CHECK(UnitItemUsedCount(normal) == 0);
    CHECK(UnitItemUsedCount(used_one) == 1);
    CHECK(!UnitItemIsHalved(normal));
    CHECK(UnitItemIsHalved(halved));

    CHECK(EffectiveManualPower(20, normal) == 20);
    CHECK(EffectiveManualPower(20, halved) == 10);
    CHECK(EffectiveManualPower(100, halved) == 50);

    CHECK(CanonicalItemKey(normal) == CanonicalItemKey(diff_upper_flags));
    CHECK(CanonicalItemKey(normal) != CanonicalItemKey(halved));
    CHECK(CanonicalItemKey(normal) != CanonicalItemKey(used_one));
}

void TestBatchMathAndConservation() {
    // Exact division: 100 needed at 20 XP each = 5 manuals.
    CHECK(ComputeMaxUsable(0, 100, 20, 10) == 5);
    // Partial remainder: 81 XP remaining -> ceil(81/20) = 5 manuals, not 4.
    CHECK(ComputeMaxUsable(19, 100, 20, 10) == 5);
    // Tiny remainder (< 1 manual): 1 XP remaining -> 1 manual.
    CHECK(ComputeMaxUsable(99, 100, 20, 10) == 1);
    // Already at or above cap -> 0 manuals.
    CHECK(ComputeMaxUsable(100, 100, 20, 10) == 0);
    CHECK(ComputeMaxUsable(120, 100, 20, 10) == 0);
    // Bounded by available stock.
    CHECK(ComputeMaxUsable(0, 500, 20, 7) == 7);
    // Bounded by UI 999 cap.
    CHECK(ComputeMaxUsable(0, 30000, 20, 1200) == 999);
    // Invalid inputs -> 0.
    CHECK(ComputeMaxUsable(-1, 100, 20, 10) == 0);
    CHECK(ComputeMaxUsable(0, 100, 0, 10) == 0);
    CHECK(ComputeMaxUsable(0, 100, 20, 0) == 0);

    // Quantity conservation after AddMasteryExp clamps actual gain:
    CHECK(ComputeConsumeCountForActualGain(10, 100, 20) == 5);
    CHECK(ComputeConsumeCountForActualGain(10, 85, 20) == 5);   // partial last manual consumed
    CHECK(ComputeConsumeCountForActualGain(3, 100, 20) == 3);   // never exceeds requested
    CHECK(ComputeConsumeCountForActualGain(5, 0, 20) == 0);     // zero gain consumes zero
    CHECK(ComputeConsumeCountForActualGain(0, 20, 20) == 0);
}

void TestMilestones() {
    uint8_t out[4] = {};
    // Single-rank jump onto a milestone -> 0 intermediate (vanilla handles new_rank).
    CHECK(CrossedIntermediateMilestones(4, 5, out) == 0);
    CHECK(CrossedIntermediateMilestones(8, 9, out) == 0);
    CHECK(CrossedIntermediateMilestones(11, 12, out) == 0);

    // Multi-rank jump skipping 5 and landing on 7 -> intermediate {5}.
    CHECK(CrossedIntermediateMilestones(3, 7, out) == 1);
    CHECK(out[0] == 5);

    // Jump 0 -> 12 (Max) -> intermediate {5, 7, 9} (12 handled by vanilla).
    CHECK(CrossedIntermediateMilestones(0, 12, out) == 3);
    CHECK(out[0] == 5 && out[1] == 7 && out[2] == 9);

    // Jump 4 -> 8 -> {5, 7}.
    CHECK(CrossedIntermediateMilestones(4, 8, out) == 2);
    CHECK(out[0] == 5 && out[1] == 7);

    // Jump 5 -> 9 -> {7}.
    CHECK(CrossedIntermediateMilestones(5, 9, out) == 1);
    CHECK(out[0] == 7);
}

void SimulateRemoveItem(uint64_t slots[6], int32_t idx) {
    CHECK(idx >= 0 && idx < 6 && slots[idx] != 0);
    slots[idx] = 0;
    for (int32_t i = 0; i < 5; ++i) {
        if (slots[i] == 0) {
            for (int32_t j = i + 1; j < 6; ++j) {
                if (slots[j] != 0) {
                    slots[i] = slots[j];
                    slots[j] = 0;
                    break;
                }
            }
        }
    }
}

void TestUnitSlotSelectionDescending() {
    const uint64_t manual = 0x00000001'00000064ULL;
    const uint64_t sword = 0x00000001'00000001ULL;
    const uint64_t used_manual = 0x00000001'00010064ULL;
    const uint64_t key = CanonicalItemKey(manual);

    // Slots: [0]=manual, [1]=sword, [2]=manual(primary), [3]=used_manual, [4]=manual, [5]=manual
    uint64_t slots[6] = {manual, sword, manual, used_manual, manual, manual};
    int32_t out[6] = {};
    int32_t adj_primary = -1;
    const int32_t extra = SelectExtraUnitSlotsDescending(slots, 2, key, 2, out, adj_primary);
    CHECK(extra == 2);
    // Descending order picks [5] then [4], both >= primary(2), so adj_primary stays 2.
    CHECK(out[0] == 5 && out[1] == 4);
    CHECK(adj_primary == 2);

    // Request 3 extras -> [5], [4], [0], so 1 slot below primary removed -> adj_primary becomes 1.
    int32_t out2[6] = {};
    int32_t adj2 = -1;
    const int32_t extra2 = SelectExtraUnitSlotsDescending(slots, 2, key, 3, out2, adj2);
    CHECK(extra2 == 3);
    CHECK(out2[0] == 5 && out2[1] == 4 && out2[2] == 0);
    CHECK(adj2 == 1);

    uint64_t sim[6] = {manual, sword, manual, used_manual, manual, manual};
    for (int32_t i = 0; i < extra2; ++i) {
        SimulateRemoveItem(sim, out2[i]);
    }
    // Verify remaining adjusted primary slot holds our exact manual, followed by sword & used_manual.
    CHECK(sim[adj2] == manual);
    SimulateRemoveItem(sim, adj2);
    CHECK(sim[0] == sword && sim[1] == used_manual && sim[2] == 0);
}

void TestConvoySlotSelection() {
    const uint64_t manual = 0x00000001'00000064ULL;
    const uint64_t other = 0x00000001'00000065ULL;
    const uint64_t used_manual = 0x00000001'00010064ULL;
    const uint64_t key = CanonicalItemKey(manual);

    std::vector<Slot12View> slots = {
        {0, 1, manual},       // primary
        {1, 1, other},        // different item
        {2, 0, manual},       // empty count=0
        {3, 1, used_manual},  // non-zero used_count
        {4, 2, manual},       // count != 1 ignored safely
        {5, 1, manual},       // match #1
        {6, 1, manual},       // match #2
    };
    std::vector<int32_t> picked;
    const int32_t got = SelectExtraConvoySlots(
        slots.data(), static_cast<int32_t>(slots.size()), 0, key, 5, picked);
    CHECK(got == 2);
    CHECK(picked.size() == 2 && picked[0] == 5 && picked[1] == 6);
}

constexpr uint64_t MakeContainerRaw(uint16_t id, uint16_t seed, uint8_t used = 0) {
    return static_cast<uint64_t>(id) |
           (static_cast<uint64_t>(used) << 16) |
           uint64_t{0x00000001'00000000ULL} |
           (static_cast<uint64_t>(seed & 0x3ffu) << 36);
}

void TestContainerClassification() {
    ItemMeta valid_crate{680, 14, 17, 0, 1, 0, 56, true};
    CHECK(IsRandomRewardContainer(valid_crate));
    CHECK(!IsProficiencyManual(valid_crate));

    ItemMeta custom_cat_crate{950, 14, 17, 0, 1, 0, 0, true};
    CHECK(IsRandomRewardContainer(custom_cat_crate));

    ItemMeta no_lottery = valid_crate;
    no_lottery.has_lottery_table = false;
    CHECK(!IsRandomRewardContainer(no_lottery));

    ItemMeta multi_use = valid_crate;
    multi_use.uses = 2;
    CHECK(!IsRandomRewardContainer(multi_use));

    ItemMeta wrong_kind = valid_crate;
    wrong_kind.kind = 4;
    CHECK(!IsRandomRewardContainer(wrong_kind));

    ItemMeta wrong_use = valid_crate;
    wrong_use.use = 15;
    CHECK(!IsRandomRewardContainer(wrong_use));

    ItemMeta manual{100, 14, 15, 12, 1, 10, 54, false};
    CHECK(!IsRandomRewardContainer(manual));
}

void TestContainerSeedsAndGroupingKeys() {
    const uint64_t seed1 = MakeContainerRaw(680, 1);
    const uint64_t seed500 = MakeContainerRaw(680, 500);
    const uint64_t seed1000 = MakeContainerRaw(680, 1000);
    const uint64_t seed0 = MakeContainerRaw(680, 0);
    const uint64_t seed1001 = MakeContainerRaw(680, 1001);
    const uint64_t used_crate = MakeContainerRaw(680, 42, 1);
    const uint64_t zero_id = MakeContainerRaw(0, 42);

    CHECK(ContainerSeed(seed1) == 1);
    CHECK(ContainerSeed(seed500) == 500);
    CHECK(ContainerSeed(seed1000) == 1000);
    CHECK(ContainerSeed(seed0) == 0);
    CHECK(ContainerSeed(seed1001) == 1001);

    CHECK(IsValidContainerInstance(seed1));
    CHECK(IsValidContainerInstance(seed500));
    CHECK(IsValidContainerInstance(seed1000));
    CHECK(!IsValidContainerInstance(seed0));
    CHECK(!IsValidContainerInstance(seed1001));
    CHECK(!IsValidContainerInstance(used_crate));
    CHECK(!IsValidContainerInstance(zero_id));

    const uint64_t volatile_variant = seed500 | (uint64_t{7} << 24);
    CHECK(ContainerGroupKey(seed1) == ContainerGroupKey(seed500));
    CHECK(ContainerGroupKey(seed1) == ContainerGroupKey(volatile_variant));

    const uint64_t other_id = MakeContainerRaw(681, 1);
    CHECK(ContainerGroupKey(seed1) != ContainerGroupKey(other_id));
}

void TestConvoyStackabilityMask() {
    for (uint8_t u : {uint8_t{13}, uint8_t{14}, uint8_t{18}, uint8_t{19}, uint8_t{20}, uint8_t{22}}) {
        CHECK(IsItemStackableInConvoy(14, u));
    }
    for (uint8_t u : {uint8_t{0}, uint8_t{15}, uint8_t{17}, uint8_t{21}, uint8_t{23}, uint8_t{24}, uint8_t{39}, uint8_t{40}}) {
        CHECK(!IsItemStackableInConvoy(14, u));
    }
    CHECK(!IsItemStackableInConvoy(0, 13));
    CHECK(!IsItemStackableInConvoy(13, 18));
    CHECK(!IsItemStackableInConvoy(24, 18));
}

void TestContainerSlotSelection() {
    const uint64_t crate_a = MakeContainerRaw(680, 10);
    const uint64_t crate_b = MakeContainerRaw(680, 250) | (uint64_t{3} << 24);
    const uint64_t crate_c = MakeContainerRaw(680, 999);
    const uint64_t bad_seed = MakeContainerRaw(680, 0);
    const uint64_t other_crate = MakeContainerRaw(681, 55);
    const uint64_t sword = 0x00000001'00000001ULL;
    const uint64_t key = ContainerGroupKey(crate_a);

    const uint64_t bag[kUnitInventoryCap] = {crate_b, bad_seed, crate_a, other_crate, sword, crate_c};
    int32_t extra[kUnitInventoryCap] = {};
    int32_t adj_primary = -1;
    const int32_t picked = SelectExtraContainerUnitSlotsDescending(bag, 2, key, 2, extra, adj_primary);
    CHECK(picked == 2);
    CHECK(extra[0] == 5 && extra[1] == 0);
    CHECK(adj_primary == 1);

    uint64_t sim[kUnitInventoryCap] = {};
    std::copy(std::begin(bag), std::end(bag), std::begin(sim));
    for (int32_t i = 0; i < picked; ++i) {
        SimulateRemoveItem(sim, extra[i]);
    }
    CHECK(sim[adj_primary] == crate_a);
    SimulateRemoveItem(sim, adj_primary);
    CHECK(sim[0] == bad_seed && sim[1] == other_crate && sim[2] == sword && sim[3] == 0);

    std::vector<Slot12View> tp = {
        {0, 1, crate_a},      // primary
        {1, 1, other_crate},  // different item
        {2, 0, crate_b},      // empty
        {3, 2, crate_b},      // count != 1 skipped
        {4, 1, bad_seed},     // seed=0 skipped
        {5, 1, crate_b},      // match #1
        {6, 1, MakeContainerRaw(680, 1001)},  // seed>1000 skipped
        {7, 1, crate_c},      // match #2
    };
    std::vector<int32_t> tp_picked;
    const int32_t tp_got = SelectExtraContainerConvoySlots(
        tp.data(), static_cast<int32_t>(tp.size()), 0, key, 1, tp_picked);
    CHECK(tp_got == 1 && tp_picked.size() == 1 && tp_picked[0] == 5);
}

void TestContainerCapacitySafePrefix() {
    const ContainerRewardCost single_convoy[4] = {{1, 0}, {1, 0}, {1, 0}, {1, 0}};
    CHECK(ComputeContainerCapacitySafePrefix(single_convoy, 4, true, 0, 0) == 4);

    const ContainerRewardCost overflow_convoy[3] = {{1, 0}, {2, 0}, {0, 0}};
    CHECK(ComputeContainerCapacitySafePrefix(overflow_convoy, 3, true, 0, 0) == 1);
    CHECK(ComputeContainerCapacitySafePrefix(overflow_convoy, 3, true, 1, 0) == 3);

    const ContainerRewardCost free_then_bundle[2] = {{0, 0}, {2, 0}};
    CHECK(ComputeContainerCapacitySafePrefix(free_then_bundle, 2, true, 0, 0) == 2);

    const ContainerRewardCost unit_1to1[3] = {{0, 1}, {0, 1}, {0, 1}};
    CHECK(ComputeContainerCapacitySafePrefix(unit_1to1, 3, false, 0, 0) == 3);

    const ContainerRewardCost unit_bundles[4] = {{0, 2}, {0, 2}, {0, 1}, {0, 2}};
    CHECK(ComputeContainerCapacitySafePrefix(unit_bundles, 4, false, 1, 1) == 3);
    CHECK(ComputeContainerCapacitySafePrefix(unit_bundles, 4, false, 1, 1, 2) == 2);
}

uint64_t MakeItemRaw(uint16_t id, uint8_t used = 0, uint8_t flags = 0, uint32_t refine = 0) {
    return (static_cast<uint64_t>(refine) << 32) |
           (static_cast<uint64_t>(flags) << 24) |
           (static_cast<uint64_t>(used) << 16) |
           static_cast<uint64_t>(id);
}

void TestWeaponExclusionAndNonWeaponKinds() {
    for (uint8_t k = 0; k <= 12; ++k) {
        CHECK(IsWeaponKind(k));
        CHECK(!IsNonWeaponStackableKind(k));
        ItemMeta m{};
        m.id = static_cast<uint16_t>(100u + k);
        m.kind = k;
        CHECK(!IsEligibleConvoyVirtualStack(m, MakeItemRaw(m.id, 0, 0), false));
    }

    for (uint8_t k : {uint8_t{13}, uint8_t{14}}) {
        CHECK(!IsWeaponKind(k));
        CHECK(IsNonWeaponStackableKind(k));
        ItemMeta m{};
        m.id = static_cast<uint16_t>(500u + k);
        m.kind = k;
        CHECK(IsEligibleConvoyVirtualStack(m, MakeItemRaw(m.id, 0, 0), false));
        // Natively stacked convoy slots and zero-ID items must never be grouped virtually.
        CHECK(!IsEligibleConvoyVirtualStack(m, MakeItemRaw(m.id, 0, 0), true));
        CHECK(!IsEligibleConvoyVirtualStack(m, 0ULL, false));
    }

    CHECK(!IsWeaponKind(15));
    CHECK(!IsNonWeaponStackableKind(15));
    ItemMeta unk{};
    unk.id = 700u;
    unk.kind = 15;
    CHECK(!IsEligibleConvoyVirtualStack(unk, MakeItemRaw(700u, 0, 0), false));
}

void TestProratedSellPriceAndGoldCap() {
    CHECK(ComputeProratedUnitSellPrice(0u, 3, 0) == 1u);
    CHECK(ComputeProratedUnitSellPrice(500u, 0, 0) == 500u);
    CHECK(ComputeProratedUnitSellPrice(500u, 3, 0) == 500u);
    CHECK(ComputeProratedUnitSellPrice(500u, 3, 1) == 333u);
    CHECK(ComputeProratedUnitSellPrice(500u, 3, 2) == 166u);
    CHECK(ComputeProratedUnitSellPrice(1u, 10, 9) == 1u);

    CHECK(ComputeMultiSellGold(1000u, 250u, 4) == 2000u);
    CHECK(ComputeMultiSellGold(1000u, 250u, 0) == 1000u);
    CHECK(ComputeMultiSellGold(9999000u, 500u, 10) == kMaxPlayerGold);
    CHECK(ComputeMultiSellGold(kMaxPlayerGold + 100u, 1u, 1) == kMaxPlayerGold);
}

void TestSelectMatchingNonStackConvoySlotsAndCapacity65535() {
    CHECK(kMaxConvoySlotsScan == 65535);
    CHECK(kMaxPlayerGold == 9999999u);

    std::vector<Slot12View> slots(10);
    const uint64_t vuln_full = MakeItemRaw(300u, 0, 0);
    const uint64_t vuln_used = MakeItemRaw(300u, 1, 0);
    const uint64_t herb_full = MakeItemRaw(301u, 0, 0);
    slots[0] = {0, 1, herb_full};
    slots[1] = {1, 1, vuln_full};
    slots[2] = {2, 1, vuln_used};
    slots[3] = {3, 1, vuln_full};
    slots[4] = {4, 1, vuln_full};
    slots[5] = {5, 0, vuln_full};  // zero count must be ignored
    slots[6] = {6, 2, vuln_full};  // non-1 count must be ignored

    std::vector<int32_t> picked;
    auto raw_key = [](uint64_t raw) -> uint64_t { return raw; };
    const int32_t n = SelectMatchingNonStackConvoySlots(
        slots.data(), static_cast<int32_t>(slots.size()), 3, vuln_full, 2, raw_key, picked);
    CHECK(n == 2);
    CHECK(picked.size() == 2);
    CHECK(picked[0] == 3);  // primary clicked slot first
    CHECK(picked[1] == 1);  // then matching slots in index order

    const int32_t all = SelectMatchingNonStackConvoySlots(
        slots.data(), static_cast<int32_t>(slots.size()), 3, vuln_full, 10, raw_key, picked);
    CHECK(all == 3);
    CHECK(picked == (std::vector<int32_t>{3, 1, 4}));
}

}  // namespace

int main() {
    TestManualClassification();
    TestPowerAndCanonicalKeys();
    TestBatchMathAndConservation();
    TestMilestones();
    TestUnitSlotSelectionDescending();
    TestConvoySlotSelection();
    TestContainerClassification();
    TestContainerSeedsAndGroupingKeys();
    TestConvoyStackabilityMask();
    TestContainerSlotSelection();
    TestContainerCapacitySafePrefix();
    TestWeaponExclusionAndNonWeaponKinds();
    TestProratedSellPriceAndGoldCap();
    TestSelectMatchingNonStackConvoySlotsAndCapacity65535();

    if (g_failures == 0) {
        std::printf("All Manual-Stacking logic tests PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) FAILED.\n", g_failures);
    return 1;
}
