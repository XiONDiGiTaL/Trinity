// SPDX-License-Identifier: GPL-3.0-or-later
// Inventory 9,999 — Expands the shared Convoy (Transporter) storage capacity
// from 999 to 9,999 non-stackable slots while keeping character 6-slot bags vanilla.

#include "inventory_9999_logic.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif
#include <nxrt/mod_api.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using namespace inventory_9999::logic;

// Fire Emblem: Fortune's Weave (Update 131072) verified RWAs relative to main_base.
constexpr uint64_t kAddrTransporterGlobal = 0x2231830ULL;
constexpr uint64_t kAddrTransporterBlockHash = 0x2231868ULL;
constexpr uint64_t kAddrHeapGlobal = 0x2169fa8ULL;

constexpr uint64_t kFnGameAlloc = 0x652310ULL;
constexpr uint64_t kFnGameFree = 0x1a42840ULL;
constexpr uint64_t kFnTransporterRebuildMap = 0x8a3300ULL;

constexpr uint64_t kVtTransporterWrapper = 0x1fe51d0ULL;
constexpr size_t kSlotTransporterReset = 5;
constexpr uint64_t kFnTransporterResetOrig = 0x8a95c0ULL;

constexpr uint64_t kVtGameStream = 0x1fccaa8ULL;
constexpr uint64_t kVtGameDirectStream = 0x1fccae8ULL;
constexpr size_t kSlotStreamBeginBlock = 2;
constexpr uint64_t kFnGameStreamBeginBlockOrig = 0x65ec20ULL;
constexpr uint64_t kFnGameDirectStreamBeginBlockOrig = 0x661370ULL;

struct ModState {
    const NxModApi* api = nullptr;
    uint64_t main_base = 0;

    uint64_t thunk_reset = 0;
    uint64_t thunk_stream_begin_block = 0;
    uint64_t thunk_direct_stream_begin_block = 0;

    bool global_expanded_once = false;
    uint64_t last_logged_impl = 0;
    int32_t expansions_count = 0;
};

ModState g_mod;

void Log(int level, const char* msg) {
    if (g_mod.api && g_mod.api->log) {
        g_mod.api->log(g_mod.api, level, msg);
    }
}

bool Mapped(uint64_t addr, uint64_t size) {
    return g_mod.api && g_mod.api->is_mapped && addr != 0 && g_mod.api->is_mapped(addr, size) != 0;
}

template <typename T>
bool ReadGuest(uint64_t addr, T& out) {
    if (!Mapped(addr, sizeof(T))) {
        return false;
    }
    std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
    return true;
}

template <typename T>
bool WriteGuest(uint64_t addr, const T& val) {
    if (!Mapped(addr, sizeof(T))) {
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(addr), &val, sizeof(T));
    return true;
}

uint64_t CallGuest1(Ctx* c, uint64_t target, uint64_t a0) {
    const uint64_t args[1] = {a0};
    return g_mod.api->call_guest(c, target, args, 1);
}

uint64_t CallGuest2(Ctx* c, uint64_t target, uint64_t a0, uint64_t a1) {
    const uint64_t args[2] = {a0, a1};
    return g_mod.api->call_guest(c, target, args, 2);
}

uint64_t CallGuest4(Ctx* c, uint64_t target, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    const uint64_t args[4] = {a0, a1, a2, a3};
    return g_mod.api->call_guest(c, target, args, 4);
}

bool ReadTransporterHeader(uint64_t impl, TransporterHeaderView& out) {
    if (!impl || !Mapped(impl, 96)) {
        return false;
    }
    return ReadGuest(impl + 8, out.begin) &&
           ReadGuest(impl + 16, out.end) &&
           ReadGuest(impl + 24, out.cap) &&
           ReadGuest(impl + 72, out.nonstack_capacity) &&
           ReadGuest(impl + 76, out.stackable_count) &&
           ReadGuest(impl + 80, out.total_slots) &&
           ReadGuest(impl + 84, out.used_nonstack) &&
           ReadGuest(impl + 88, out.used_stackable);
}

bool ExpandTransporterTo9999(Ctx* c, uint64_t impl) {
    TransporterHeaderView hdr{};
    if (!ReadTransporterHeader(impl, hdr)) {
        return false;
    }
    if (IsAlreadyExpandedHeader(hdr)) {
        return true;
    }
    if (!ValidateExpandableHeader(hdr)) {
        return false;
    }

    const uint64_t old_bytes = static_cast<uint64_t>(hdr.total_slots) * sizeof(PackedSlot12);
    if (!Mapped(hdr.begin, old_bytes)) {
        return false;
    }

    uint64_t heap_holder = 0;
    uint64_t heap = 0;
    if (!ReadGuest(g_mod.main_base + kAddrHeapGlobal, heap_holder) || !heap_holder ||
        !ReadGuest(heap_holder, heap) || !heap || !Mapped(heap, 208)) {
        return false;
    }

    std::vector<PackedSlot12> expanded;
    const PackedSlot12* old_slots = reinterpret_cast<const PackedSlot12*>(hdr.begin);
    if (!BuildExpandedSlotArray(
            old_slots, hdr.nonstack_capacity, hdr.stackable_count, kExpandedNonStackCap, expanded)) {
        return false;
    }

    const int32_t new_total = kExpandedNonStackCap + hdr.stackable_count;
    const uint64_t new_bytes = static_cast<uint64_t>(new_total) * sizeof(PackedSlot12);
    const uint64_t new_begin = CallGuest4(c, g_mod.main_base + kFnGameAlloc, heap, new_bytes, 16ULL, 0ULL);
    if (!new_begin || !Mapped(new_begin, new_bytes)) {
        Log(0, "Inventory9999: Failed to allocate expanded Convoy slot buffer; keeping vanilla 999 slots.");
        return false;
    }

    std::memcpy(reinterpret_cast<void*>(new_begin), expanded.data(), static_cast<size_t>(new_bytes));

    const uint64_t new_end = new_begin + new_bytes;
    WriteGuest(impl + 8, new_begin);
    WriteGuest(impl + 16, new_end);
    WriteGuest(impl + 24, new_end);
    WriteGuest(impl + 72, kExpandedNonStackCap);
    WriteGuest(impl + 76, hdr.stackable_count);
    WriteGuest(impl + 80, new_total);

    uint64_t free_mode = 0;
    ReadGuest(heap + 200, free_mode);
    const uint64_t free_ctx = heap + (free_mode == 0 ? 0x38ULL : 0x80ULL);
    CallGuest2(c, g_mod.main_base + kFnGameFree, free_ctx, hdr.begin);

    CallGuest1(c, g_mod.main_base + kFnTransporterRebuildMap, impl);

    ++g_mod.expansions_count;
    if (g_mod.expansions_count == 1 ||
        (hdr.used_nonstack > 0 && g_mod.last_logged_impl != impl)) {
        g_mod.last_logged_impl = impl;
        char buf[192]{};
        std::snprintf(buf, sizeof(buf),
                      "Inventory9999: Expanded Transporter Convoy capacity %d -> %d "
                      "(stackables=%d, total_slots=%d, preserved=%d).",
                      hdr.nonstack_capacity, kExpandedNonStackCap,
                      hdr.stackable_count, new_total, hdr.used_nonstack);
        Log(2, buf);
    }
    return true;
}

bool TryExpandGlobalTransporter(Ctx* c) {
    uint64_t holder = 0;
    uint64_t impl = 0;
    if (!ReadGuest(g_mod.main_base + kAddrTransporterGlobal, holder) || !holder ||
        !ReadGuest(holder + 8, impl) || !impl) {
        return false;
    }
    return ExpandTransporterTo9999(c, impl);
}

void Hook_TransporterReset(Ctx* c, void*) {
    const uint64_t self = c->x[0];
    CallGuest1(c, g_mod.main_base + kFnTransporterResetOrig, self);
    uint64_t impl = 0;
    if (self != 0 && ReadGuest(self + 16, impl) && impl != 0) {
        ExpandTransporterTo9999(c, impl);
    }
}

void Hook_StreamBeginBlockCommon(Ctx* c, uint64_t orig_rel) {
    const uint64_t stream = c->x[0];
    const uint64_t hash_ptr = c->x[1];
    const uint64_t candidate_impl = c->x[19];

    if (hash_ptr == g_mod.main_base + kAddrTransporterBlockHash) {
        if (candidate_impl != 0) {
            ExpandTransporterTo9999(c, candidate_impl);
        }
        uint64_t holder = 0;
        uint64_t global_impl = 0;
        if (ReadGuest(g_mod.main_base + kAddrTransporterGlobal, holder) && holder != 0 &&
            ReadGuest(holder + 8, global_impl) && global_impl != 0 && global_impl != candidate_impl) {
            ExpandTransporterTo9999(c, global_impl);
        }
    }

    c->x[0] = CallGuest2(c, g_mod.main_base + orig_rel, stream, hash_ptr);
}

void Hook_StreamBeginBlock(Ctx* c, void*) {
    Hook_StreamBeginBlockCommon(c, kFnGameStreamBeginBlockOrig);
}

void Hook_DirectStreamBeginBlock(Ctx* c, void*) {
    Hook_StreamBeginBlockCommon(c, kFnGameDirectStreamBeginBlockOrig);
}

void OnFrameCheck(Ctx* c, void*) {
    if (g_mod.global_expanded_once) {
        return;
    }
    if (TryExpandGlobalTransporter(c)) {
        g_mod.global_expanded_once = true;
    }
}

bool ValidateEnvironment(const NxModApi* api) {
    if (!api || api->version < 2) {
        return false;
    }
    const size_t min_size = offsetof(NxModApi, make_writable) + sizeof(api->make_writable);
    if (api->size < min_size) {
        return false;
    }
    if (!api->game_id || std::strcmp(api->game_id, "fefw") != 0 || api->main_base == 0) {
        return false;
    }

    g_mod.api = api;
    g_mod.main_base = api->main_base;

    if (!api->is_function ||
        api->is_function(g_mod.main_base + kFnGameAlloc) == 0 ||
        api->is_function(g_mod.main_base + kFnGameFree) == 0 ||
        api->is_function(g_mod.main_base + kFnTransporterRebuildMap) == 0 ||
        api->is_function(g_mod.main_base + kFnTransporterResetOrig) == 0 ||
        api->is_function(g_mod.main_base + kFnGameStreamBeginBlockOrig) == 0 ||
        api->is_function(g_mod.main_base + kFnGameDirectStreamBeginBlockOrig) == 0) {
        Log(1, "Inventory9999: Target game function fingerprint mismatch (unsupported build); mod disabled safely.");
        return false;
    }

    if (!Mapped(g_mod.main_base + kAddrTransporterGlobal, sizeof(uint64_t)) ||
        !Mapped(g_mod.main_base + kAddrTransporterBlockHash, sizeof(uint64_t)) ||
        !Mapped(g_mod.main_base + kAddrHeapGlobal, sizeof(uint64_t))) {
        Log(1, "Inventory9999: Target global pointer addresses unmapped; mod disabled safely.");
        return false;
    }

    return true;
}

bool RegisterThunksAndPatchVtables() {
    struct VtablePatch {
        uint64_t vt_rel;
        size_t slot;
        uint64_t expected_orig_rel;
        NxModFunctionFn hook_fn;
        uint64_t* out_thunk;
    };

    VtablePatch patches[] = {
        {kVtTransporterWrapper, kSlotTransporterReset, kFnTransporterResetOrig,
         Hook_TransporterReset, &g_mod.thunk_reset},
        {kVtGameStream, kSlotStreamBeginBlock, kFnGameStreamBeginBlockOrig,
         Hook_StreamBeginBlock, &g_mod.thunk_stream_begin_block},
        {kVtGameDirectStream, kSlotStreamBeginBlock, kFnGameDirectStreamBeginBlockOrig,
         Hook_DirectStreamBeginBlock, &g_mod.thunk_direct_stream_begin_block},
    };

    // Validate all expected vtable entries before making any writes.
    for (const auto& p : patches) {
        const uint64_t slot_addr = g_mod.main_base + p.vt_rel + p.slot * sizeof(uint64_t);
        uint64_t cur = 0;
        if (!ReadGuest(slot_addr, cur)) {
            Log(0, "Inventory9999: Unmapped vtable slot; aborting safely.");
            return false;
        }
        if (cur != g_mod.main_base + p.expected_orig_rel) {
            Log(1, "Inventory9999: Vtable slot mismatch (conflicting mod or unsupported build); aborting safely.");
            return false;
        }
    }

    for (auto& p : patches) {
        *p.out_thunk = g_mod.api->make_function(p.hook_fn, nullptr);
        if (*p.out_thunk == 0) {
            Log(0, "Inventory9999: make_function failed; aborting cleanly.");
            return false;
        }
    }

    for (const auto& p : patches) {
        const uint64_t slot_addr = g_mod.main_base + p.vt_rel + p.slot * sizeof(uint64_t);
        if (g_mod.api->make_writable(slot_addr, sizeof(uint64_t)) == 0 ||
            !WriteGuest(slot_addr, *p.out_thunk)) {
            Log(0, "Inventory9999: Failed to patch vtable slot.");
            return false;
        }
    }

    return true;
}

}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    if (!ValidateEnvironment(api)) {
        return 1;
    }
    if (!RegisterThunksAndPatchVtables()) {
        return 1;
    }

    api->on_frame(OnFrameCheck, nullptr);
    Log(2, "Inventory 9,999 v1.0.0 initialized (shared Convoy non-stackable capacity -> 9,999 slots; character 6-slot bags unchanged).");
    return 0;
}
