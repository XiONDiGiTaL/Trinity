// SPDX-License-Identifier: GPL-3.0-or-later
// Pure layout-validation and slot-array expansion helpers for Inventory 9,999.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace inventory_9999::logic {

inline constexpr int32_t kVanillaNonStackCap = 999;
inline constexpr int32_t kExpandedNonStackCap = 9999;
inline constexpr int32_t kMaxStackableTypes = 4096;

#pragma pack(push, 1)
struct PackedSlot12 {
    uint16_t slot_index = 0;
    uint16_t count = 0;
    uint64_t item_raw = 0;
};
#pragma pack(pop)

static_assert(sizeof(PackedSlot12) == 12, "PackedSlot12 must match game Transporter::Slot12 (12 bytes)");

struct TransporterHeaderView {
    uint64_t begin = 0;
    uint64_t end = 0;
    uint64_t cap = 0;
    int32_t nonstack_capacity = 0;
    int32_t stackable_count = 0;
    int32_t total_slots = 0;
    int32_t used_nonstack = 0;
    int32_t used_stackable = 0;
};

/// Returns true if the Transporter::Impl header represents an already-expanded 9,999-slot Convoy.
inline bool IsAlreadyExpandedHeader(const TransporterHeaderView& h) noexcept {
    if (h.nonstack_capacity != kExpandedNonStackCap) {
        return false;
    }
    if (h.stackable_count < 0 || h.stackable_count > kMaxStackableTypes) {
        return false;
    }
    if (h.total_slots != kExpandedNonStackCap + h.stackable_count) {
        return false;
    }
    if (h.begin == 0 || h.end <= h.begin || h.cap < h.end) {
        return false;
    }
    const uint64_t expected_bytes = static_cast<uint64_t>(h.total_slots) * sizeof(PackedSlot12);
    return (h.end - h.begin) == expected_bytes;
}

/// Validates that a Transporter::Impl header is in vanilla 999-slot state safe to expand to 9,999.
inline bool ValidateExpandableHeader(const TransporterHeaderView& h) noexcept {
    if (h.nonstack_capacity != kVanillaNonStackCap) {
        return false;
    }
    if (h.stackable_count < 0 || h.stackable_count > kMaxStackableTypes) {
        return false;
    }
    if (h.total_slots != kVanillaNonStackCap + h.stackable_count) {
        return false;
    }
    if (h.used_nonstack < 0 || h.used_nonstack > h.nonstack_capacity) {
        return false;
    }
    if (h.used_stackable < 0 || h.used_stackable > h.stackable_count) {
        return false;
    }
    if (h.begin == 0 || h.end <= h.begin || h.cap < h.end) {
        return false;
    }
    const uint64_t expected_bytes = static_cast<uint64_t>(h.total_slots) * sizeof(PackedSlot12);
    return (h.end - h.begin) == expected_bytes;
}

/// Builds an expanded (kExpandedNonStackCap + stackable_count) slot array preserving all existing
/// non-stackable slots [0..998], initializing new empty slots [999..9998] with sequential indices,
/// and relocating stackable slots [999..999+S-1] to [9999..9999+S-1] with updated slot_index.
inline bool BuildExpandedSlotArray(const PackedSlot12* old_slots,
                                   int32_t old_nonstack_cap,
                                   int32_t stackable_count,
                                   int32_t new_nonstack_cap,
                                   std::vector<PackedSlot12>& out_slots) noexcept {
    if (!old_slots ||
        old_nonstack_cap != kVanillaNonStackCap ||
        new_nonstack_cap != kExpandedNonStackCap ||
        stackable_count < 0 ||
        stackable_count > kMaxStackableTypes) {
        out_slots.clear();
        return false;
    }

    const int32_t new_total = new_nonstack_cap + stackable_count;
    if (new_total <= 0 || new_total > 65535) {
        out_slots.clear();
        return false;
    }

    out_slots.resize(static_cast<size_t>(new_total));

    // 1. Preserve existing non-stackable items [0 .. old_nonstack_cap - 1] verbatim.
    for (int32_t i = 0; i < old_nonstack_cap; ++i) {
        PackedSlot12 s = old_slots[i];
        s.slot_index = static_cast<uint16_t>(i);
        out_slots[static_cast<size_t>(i)] = s;
    }

    // 2. Initialize newly added non-stackable slots [999 .. 9998] empty with sequential slot_index.
    for (int32_t i = old_nonstack_cap; i < new_nonstack_cap; ++i) {
        PackedSlot12 s{};
        s.slot_index = static_cast<uint16_t>(i);
        s.count = 0;
        s.item_raw = 0;
        out_slots[static_cast<size_t>(i)] = s;
    }

    // 3. Relocate pre-allocated stackable slots [999 .. 999+S-1] to [9999 .. 9999+S-1].
    for (int32_t k = 0; k < stackable_count; ++k) {
        PackedSlot12 s = old_slots[old_nonstack_cap + k];
        s.slot_index = static_cast<uint16_t>(new_nonstack_cap + k);
        out_slots[static_cast<size_t>(new_nonstack_cap + k)] = s;
    }

    return true;
}

}  // namespace inventory_9999::logic
