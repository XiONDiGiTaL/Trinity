// SPDX-License-Identifier: GPL-3.0-or-later
// Pure batch-calculation and inventory-selection logic for
// Please, No More Clicking! — Manual Stacking & Batch Use (Option B).
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace manual_stacking::logic {

inline constexpr int32_t kMaxUiStack = 999;
inline constexpr int32_t kMaxConvoySlotsScan = 65535;
inline constexpr uint32_t kMaxPlayerGold = 9999999u;
inline constexpr int32_t kNumMasteryTypes = 13;
inline constexpr int32_t kUnitInventoryCap = 6;

// Matches ItemData fields in Fire Emblem: Fortune's Weave (Update 131072).
struct ItemMeta {
    uint16_t id = 0;
    uint8_t kind = 0;      // ItemData +0x48 (0..12 = weapons, 13 = shield/staff/accessory, 14 = consumable/misc)
    uint8_t use = 0;       // ItemData +0x49 (15 = stat booster / proficiency manual, 17 = random crate)
    uint8_t target = 0;    // ItemData +0x4a (1..11 = stats, 12..24 = mastery 0..12)
    uint8_t uses = 0;      // ItemData +0x57 (1 for single-use manuals & containers)
    uint8_t power = 0;     // ItemData +0x58 (mastery XP per manual)
    uint8_t category = 0;  // ItemData +0x190 (54 = proficiency manuals, 55 = stat boosters, 56 = crates)
    bool has_lottery_table = false;  // ItemData +0x178 != nullptr (LotteryTable*)
    uint32_t base_price = 0;         // ItemData +0x50 (gold base price)
    uint32_t flags = 0;              // ItemData +0x150 (bit 2 = unsellable)
};

// Lightweight view of a 12-byte Convoy slot (Transporter::Slot12).
struct Slot12View {
    uint16_t slot_index = 0;
    uint16_t count = 0;
    uint64_t item_raw = 0;
};

/// Returns true for weapon/skill proficiency manuals and treatises (including RomFS-added manuals).
inline bool IsProficiencyManual(const ItemMeta& m) noexcept {
    return m.kind == 14 &&
           m.use == 15 &&
           m.category == 54 &&
           m.target >= 12 &&
           m.target <= 24 &&
           m.uses == 1 &&
           m.power > 0;
}

/// Maps ItemData::target (12..24) to Mastery index (0..12), or -1 if invalid.
inline int32_t TargetToMasteryType(uint8_t target) noexcept {
    if (target < 12 || target > 24) return -1;
    return static_cast<int32_t>(target - 12);
}

/// Returns the canonical Transporter match key (matching Transporter::Find at 0x8a24e4).
inline uint64_t CanonicalItemKey(uint64_t unit_item_raw) noexcept {
    return unit_item_raw & 0xfffffffff8ffffffULL;
}

inline uint16_t UnitItemId(uint64_t unit_item_raw) noexcept {
    return static_cast<uint16_t>(unit_item_raw & 0xffffu);
}

inline uint8_t UnitItemUsedCount(uint64_t unit_item_raw) noexcept {
    return static_cast<uint8_t>((unit_item_raw >> 16) & 0xffu);
}

inline bool UnitItemIsHalved(uint64_t unit_item_raw) noexcept {
    return ((unit_item_raw >> 27) & 1u) != 0;
}

/// Computes effective XP granted by one manual (respecting UnitItem halved flag bit 3 at +0x03).
inline int32_t EffectiveManualPower(uint8_t base_power, uint64_t unit_item_raw) noexcept {
    const uint32_t shift = UnitItemIsHalved(unit_item_raw) ? 1u : 0u;
    return static_cast<int32_t>(base_power >> shift);
}

/// Returns how many identical manuals can be used without wasting any past cap_exp.
inline int32_t ComputeMaxUsable(int32_t cur_exp,
                                int32_t cap_exp,
                                int32_t eff_power,
                                int32_t available,
                                int32_t ui_cap = kMaxUiStack) noexcept {
    if (eff_power <= 0 || available <= 0 || ui_cap <= 0 || cur_exp < 0 || cap_exp <= cur_exp) {
        return 0;
    }
    const int64_t remaining = static_cast<int64_t>(cap_exp) - static_cast<int64_t>(cur_exp);
    const int64_t needed = (remaining + eff_power - 1) / eff_power;
    int64_t best = std::min<int64_t>(needed, available);
    best = std::min<int64_t>(best, ui_cap);
    return best > 0 ? static_cast<int32_t>(best) : 0;
}

/// Computes exact manuals consumed given actual XP gained after AddMasteryExp clamping.
inline int32_t ComputeConsumeCountForActualGain(int32_t requested_count,
                                                int32_t actual_gain,
                                                int32_t eff_power) noexcept {
    if (requested_count <= 0 || actual_gain <= 0 || eff_power <= 0) {
        return 0;
    }
    const int64_t needed = (static_cast<int64_t>(actual_gain) + eff_power - 1) / eff_power;
    const int64_t clamped = std::min<int64_t>(requested_count, needed);
    return clamped > 0 ? static_cast<int32_t>(clamped) : 0;
}

/// Collects intermediate achievement milestone ranks in {5, 7, 9, 12} crossed below new_rank.
/// Note: new_rank itself is handled by vanilla ProcGrowSeq::Execute (0x7ffbbc).
inline int32_t CrossedIntermediateMilestones(uint8_t old_rank,
                                             uint8_t new_rank,
                                             uint8_t out_ranks[4]) noexcept {
    static constexpr uint8_t kMilestones[4] = {5, 7, 9, 12};
    int32_t count = 0;
    for (uint8_t r : kMilestones) {
        if (old_rank < r && r < new_rank) {
            out_ranks[count++] = r;
        }
    }
    return count;
}

/// Selects up to extra_needed other identical Unit Inventory slots in strictly descending order,
/// and computes the adjusted index of primary_slot after those slots are sequentially removed.
inline int32_t SelectExtraUnitSlotsDescending(const uint64_t slots[kUnitInventoryCap],
                                              int32_t primary_slot,
                                              uint64_t canonical_key,
                                              int32_t extra_needed,
                                              int32_t out_indices[kUnitInventoryCap],
                                              int32_t& out_adjusted_primary) noexcept {
    out_adjusted_primary = primary_slot;
    if (primary_slot < 0 || primary_slot >= kUnitInventoryCap || extra_needed <= 0) {
        return 0;
    }
    if (slots[primary_slot] == 0 || CanonicalItemKey(slots[primary_slot]) != canonical_key) {
        return 0;
    }

    int32_t selected = 0;
    int32_t below_primary = 0;
    for (int32_t i = kUnitInventoryCap - 1; i >= 0 && selected < extra_needed; --i) {
        if (i == primary_slot) continue;
        const uint64_t raw = slots[i];
        if (raw == 0 || UnitItemUsedCount(raw) != 0) continue;
        if (CanonicalItemKey(raw) != canonical_key) continue;
        out_indices[selected++] = i;
        if (i < primary_slot) {
            ++below_primary;
        }
    }
    // Loop ran kUnitInventoryCap-1 down to 0, so out_indices is already strictly descending.
    out_adjusted_primary = primary_slot - below_primary;
    return selected;
}

/// Selects up to extra_needed other identical Convoy slots (count == 1, used_count == 0).
inline int32_t SelectExtraConvoySlots(const Slot12View* slots,
                                      int32_t slot_count,
                                      int32_t primary_slot,
                                      uint64_t canonical_key,
                                      int32_t extra_needed,
                                      std::vector<int32_t>& out_indices) {
    out_indices.clear();
    if (!slots || slot_count <= 0 || primary_slot < 0 || primary_slot >= slot_count || extra_needed <= 0) {
        return 0;
    }
    const Slot12View& primary = slots[primary_slot];
    if (primary.count == 0 || primary.item_raw == 0 || CanonicalItemKey(primary.item_raw) != canonical_key) {
        return 0;
    }

    out_indices.reserve(static_cast<size_t>(extra_needed));
    for (int32_t i = 0; i < slot_count && static_cast<int32_t>(out_indices.size()) < extra_needed; ++i) {
        if (i == primary_slot) continue;
        const Slot12View& s = slots[i];
        if (s.count != 1 || s.item_raw == 0 || UnitItemUsedCount(s.item_raw) != 0) continue;
        if (CanonicalItemKey(s.item_raw) != canonical_key) continue;
        out_indices.push_back(i);
    }
    return static_cast<int32_t>(out_indices.size());
}

/// Returns true for single-use random-reward containers (crates/boxes, including RomFS-added use=17 items).
inline bool IsRandomRewardContainer(const ItemMeta& m) noexcept {
    return m.kind == 14 &&
           m.use == 17 &&
           m.uses == 1 &&
           m.has_lottery_table;
}

/// Extracts the 10-bit pre-rolled lottery seed (bits 36..45 of packed 64-bit UnitItem).
inline uint16_t ContainerSeed(uint64_t unit_item_raw) noexcept {
    return static_cast<uint16_t>((unit_item_raw >> 36) & 0x3ffu);
}

/// Returns true if a UnitItem represents an unopened container with a valid 1..1000 seed.
inline bool IsValidContainerInstance(uint64_t unit_item_raw) noexcept {
    const uint16_t seed = ContainerSeed(unit_item_raw);
    return UnitItemId(unit_item_raw) != 0 &&
           UnitItemUsedCount(unit_item_raw) == 0 &&
           seed >= 1 &&
           seed <= 1000;
}

/// Returns the Convoy grouping key for containers: masks canonical volatile bits (24..26)
/// AND per-instance 10-bit seed bits (36..45) so identical crates group together.
inline uint64_t ContainerGroupKey(uint64_t unit_item_raw) noexcept {
    return unit_item_raw & 0xffffc00ff8ffffffULL;
}

/// Matches Transporter::Add (0x8a25c0) stackable-region predicate exactly:
/// kind == 14 and use in {13, 14, 18, 19, 20, 22}.
inline bool IsItemStackableInConvoy(uint8_t kind, uint8_t use) noexcept {
    if (kind >= 24 || use >= 40) return false;
    const uint64_t mask = (1ULL << use) | (0x10000000000ULL << kind);
    return (mask & 0xffbfffffffa39fffULL) == 0;
}

/// Selects up to extra_needed other valid identical container slots in a Unit's 6-slot bag
/// in strictly descending order, and computes the adjusted index of primary_slot.
inline int32_t SelectExtraContainerUnitSlotsDescending(const uint64_t slots[kUnitInventoryCap],
                                                        int32_t primary_slot,
                                                        uint64_t group_key,
                                                        int32_t extra_needed,
                                                        int32_t out_indices[kUnitInventoryCap],
                                                        int32_t& out_adjusted_primary) noexcept {
    out_adjusted_primary = primary_slot;
    if (primary_slot < 0 || primary_slot >= kUnitInventoryCap || extra_needed <= 0) {
        return 0;
    }
    if (!IsValidContainerInstance(slots[primary_slot]) ||
        ContainerGroupKey(slots[primary_slot]) != group_key) {
        return 0;
    }

    int32_t selected = 0;
    int32_t below_primary = 0;
    for (int32_t i = kUnitInventoryCap - 1; i >= 0 && selected < extra_needed; --i) {
        if (i == primary_slot) continue;
        const uint64_t raw = slots[i];
        if (!IsValidContainerInstance(raw)) continue;
        if (ContainerGroupKey(raw) != group_key) continue;
        out_indices[selected++] = i;
        if (i < primary_slot) {
            ++below_primary;
        }
    }
    out_adjusted_primary = primary_slot - below_primary;
    return selected;
}

/// Selects up to extra_needed other valid identical Convoy container slots (count == 1).
inline int32_t SelectExtraContainerConvoySlots(const Slot12View* slots,
                                                int32_t slot_count,
                                                int32_t primary_slot,
                                                uint64_t group_key,
                                                int32_t extra_needed,
                                                std::vector<int32_t>& out_indices) {
    out_indices.clear();
    if (!slots || slot_count <= 0 || primary_slot < 0 || primary_slot >= slot_count || extra_needed <= 0) {
        return 0;
    }
    const Slot12View& primary = slots[primary_slot];
    if (primary.count == 0 ||
        !IsValidContainerInstance(primary.item_raw) ||
        ContainerGroupKey(primary.item_raw) != group_key) {
        return 0;
    }

    out_indices.reserve(static_cast<size_t>(extra_needed));
    for (int32_t i = 0; i < slot_count && static_cast<int32_t>(out_indices.size()) < extra_needed; ++i) {
        if (i == primary_slot) continue;
        const Slot12View& s = slots[i];
        if (s.count != 1 || !IsValidContainerInstance(s.item_raw)) continue;
        if (ContainerGroupKey(s.item_raw) != group_key) continue;
        out_indices.push_back(i);
    }
    return static_cast<int32_t>(out_indices.size());
}

/// Estimated non-stackable Convoy & Unit slot consumption for one opened container's reward.
struct ContainerRewardCost {
    int32_t convoy_nonstack_slots = 0;
    int32_t unit_destined_slots = 0;
};

/// Returns how many containers from costs[0..count-1] can be opened cleanly without
/// overflowing the Convoy non-stackable region (which would trigger vanilla eviction).
inline int32_t ComputeContainerCapacitySafePrefix(const ContainerRewardCost* costs,
                                                  int32_t count,
                                                  bool from_convoy,
                                                  int32_t free_nonstack_convoy,
                                                  int32_t unit_free_before,
                                                  int32_t ui_cap = kMaxUiStack) noexcept {
    if (!costs || count <= 0 || ui_cap <= 0 || free_nonstack_convoy < 0 || unit_free_before < 0) {
        return 0;
    }

    const int32_t limit = std::min(count, ui_cap);
    int64_t cum_convoy_nonstack = 0;
    int64_t cum_unit_destined = 0;
    int32_t safe_count = 0;

    for (int32_t i = 0; i < limit; ++i) {
        const int64_t c_cost = std::max<int32_t>(0, costs[i].convoy_nonstack_slots);
        const int64_t u_cost = std::max<int32_t>(0, costs[i].unit_destined_slots);
        const int64_t next_convoy_nonstack = cum_convoy_nonstack + c_cost;
        const int64_t next_unit_destined = cum_unit_destined + u_cost;
        const int64_t opened = static_cast<int64_t>(i) + 1;

        if (from_convoy) {
            // Each opened Convoy container frees its own 1 non-stackable slot before rewards are added.
            if (static_cast<int64_t>(free_nonstack_convoy) + opened < next_convoy_nonstack) {
                break;
            }
        } else {
            // Each opened Unit container frees 1 Unit Inventory slot; overflow goes to Convoy non-stackables.
            const int64_t unit_cap_now = static_cast<int64_t>(unit_free_before) + opened;
            const int64_t unit_overflow = std::max<int64_t>(0, next_unit_destined - unit_cap_now);
            if (static_cast<int64_t>(free_nonstack_convoy) < next_convoy_nonstack + unit_overflow) {
                break;
            }
        }

        cum_convoy_nonstack = next_convoy_nonstack;
        cum_unit_destined = next_unit_destined;
        safe_count = i + 1;
    }

    return safe_count;
}

/// Returns true for all weapon kinds (0..12). Weapons must NEVER be stacked anywhere.
inline constexpr bool IsWeaponKind(uint8_t kind) noexcept {
    return kind <= 12u;
}

/// Returns true for non-weapon item kinds eligible for Convoy virtual grouping (shields/staves/accessories=13, consumables/manuals/gifts/crates=14).
inline constexpr bool IsNonWeaponStackableKind(uint8_t kind) noexcept {
    return kind == 13u || kind == 14u;
}

/// Returns true if an item qualifies for virtual Convoy stacking (excludes all weapons & natively Convoy-stacked items).
inline bool IsEligibleConvoyVirtualStack(const ItemMeta& meta,
                                         uint64_t item_raw,
                                         bool is_natively_convoy_stacked) noexcept {
    if (UnitItemId(item_raw) == 0 || is_natively_convoy_stacked) {
        return false;
    }
    if (IsWeaponKind(meta.kind) || !IsNonWeaponStackableKind(meta.kind)) {
        return false;
    }
    return true;
}

/// Matches ShopMenuItem_Sell::Sell (0x1737840) prorated single-item sell value.
inline uint32_t ComputeProratedUnitSellPrice(uint32_t base_price,
                                             uint8_t max_uses,
                                             uint8_t used) noexcept {
    if (base_price == 0) {
        return 1u;
    }
    uint64_t price = base_price;
    if (max_uses > 0) {
        const int32_t rem = std::max<int32_t>(0, static_cast<int32_t>(max_uses) - static_cast<int32_t>(used));
        if (rem < static_cast<int32_t>(max_uses)) {
            price = (static_cast<uint64_t>(rem) * base_price) / static_cast<uint64_t>(max_uses);
        }
    }
    return static_cast<uint32_t>(std::max<uint64_t>(1u, price));
}

/// Computes post-sell gold clamped to game cap [0, kMaxPlayerGold] (9,999,999) without overflow.
inline uint32_t ComputeMultiSellGold(uint32_t current_gold,
                                     uint32_t unit_sell_price,
                                     int32_t qty) noexcept {
    const uint32_t clamped_cur = std::min(current_gold, kMaxPlayerGold);
    if (qty <= 0 || unit_sell_price == 0) {
        return clamped_cur;
    }
    const uint64_t gain = static_cast<uint64_t>(unit_sell_price) * static_cast<uint64_t>(qty);
    const uint64_t total = static_cast<uint64_t>(clamped_cur) + gain;
    return total >= kMaxPlayerGold ? kMaxPlayerGold : static_cast<uint32_t>(total);
}

/// Collects up to max_needed non-stackable Convoy slot indices matching key_fn, prioritizing primary_slot.
template <typename KeyFn>
inline int32_t SelectMatchingNonStackConvoySlots(const Slot12View* slots,
                                                 int32_t non_stack_slots,
                                                 int32_t primary_slot,
                                                 uint64_t target_key,
                                                 int32_t max_needed,
                                                 KeyFn&& key_fn,
                                                 std::vector<int32_t>& out_slots) {
    out_slots.clear();
    if (!slots || non_stack_slots <= 0 || max_needed <= 0) {
        return 0;
    }
    auto matches = [&](int32_t idx) -> bool {
        if (idx < 0 || idx >= non_stack_slots) return false;
        const Slot12View& s = slots[idx];
        if (s.count != 1 || s.item_raw == 0) return false;
        return key_fn(s.item_raw) == target_key;
    };

    if (matches(primary_slot)) {
        out_slots.push_back(primary_slot);
    }
    for (int32_t i = 0; i < non_stack_slots && static_cast<int32_t>(out_slots.size()) < max_needed; ++i) {
        if (i == primary_slot) continue;
        if (matches(i)) {
            out_slots.push_back(i);
        }
    }
    return static_cast<int32_t>(out_slots.size());
}

}  // namespace manual_stacking::logic
