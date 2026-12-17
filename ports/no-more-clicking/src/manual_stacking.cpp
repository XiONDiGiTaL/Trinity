// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Please, No More Clicking! — Non-Weapon Convoy & Sell Stacking + Batch Use (Option B v2.0.0)
 * Target: Fire Emblem: Fortune's Weave (Update 131072, nsobid DB93B0125F4850601D61C3EDDE012F8EB2ECFE77)
 * Runtime: EmblemWeave Native Mod API v2+ (NxModApi)
 *
 * Option B design:
 *  - Preserves vanilla 1-per-slot Convoy save entries (zero .sites / zero save risk).
 *  - STRICT WEAPON RULE: Weapons (ItemData::Kind <= 12) are NEVER stacked anywhere.
 *  - Virtually groups identical unlocked non-weapon items (consumables, manuals, food,
 *    gifts, materials, reward crates, accessories) in the Convoy and Shop Sell menu.
 *  - Individual character inventories (6 slots) remain 100% vanilla and unstacked.
 *  - Intercepts Shop Sell on grouped non-weapon Convoy rows to open native ChangeNumDialog
 *    for multi-quantity selling with exact prorated durability gold math and slot conservation.
 *  - Preserves batch weapon-manual use and random-reward container opening (scan cap 65,535).
 */

#include "manual_logic.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif
#include <nxrt/mod_api.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using namespace manual_stacking::logic;

// ---- Target binary offsets relative to api->main_base (Update 131072) ----

// Singletons & globals
constexpr uint64_t kAddrItemFilePtr = 0x22099f8;
constexpr uint64_t kAddrUserDataPtrPtr = 0x220ab10;
constexpr uint64_t kAddrTransporterHolderPtr = 0x2231830;
constexpr uint64_t kAddrMasteryExpVec = 0x2219a58;
constexpr uint64_t kAddrAllocatorCtxPtrPtr = 0x2169fa8;
constexpr uint64_t kAddrSkillBanTablePtr = 0x216b370;
constexpr uint64_t kAddrDefaultLayout = 0x2298a08;
constexpr uint64_t kAddrAchievementMgr = 0x2236328;

constexpr uint64_t kAddrProcDescTable = 0x2231a20;
constexpr uint64_t kAddrProcDescSize = 0x1c0;
constexpr uint64_t kAddrProcDescApplySlot = 0x2231a70;
constexpr uint64_t kAddrProcDescLearnSlot = 0x2231ab0;
constexpr uint64_t kAddrProcDescConsumeSlot = 0x2231af0;
constexpr uint64_t kAddrProcDescCrateRewardSlot = 0x2231b70;
constexpr uint64_t kAddrProcDescGuard = 0x2231be0;

// Guest functions (<= 4 register args, no x8 indirect struct return)
constexpr uint64_t kFnGuestAlloc = 0x652310;
constexpr uint64_t kFnUnitItemCanUse = 0x6eac70;
constexpr uint64_t kFnGetCrateRewardItemData = 0x6eac00;
constexpr uint64_t kFnUnitRemoveItem = 0x6df990;
constexpr uint64_t kFnHashStr = 0x7ac700;
constexpr uint64_t kFnFormat = 0x7abde0;
constexpr uint64_t kFnSetMasteryExp = 0x800ca0;
constexpr uint64_t kFnAddMasteryExp = 0x800d60;
constexpr uint64_t kFnUnitHasSkill = 0x8534f0;
constexpr uint64_t kFnEmptyDtor = 0x8776e0;
constexpr uint64_t kFnChangeNumMenuItemCanSelect = 0x874e00;
constexpr uint64_t kFnTransporterRebuildMap = 0x8a3300;
constexpr uint64_t kFnGainItemCheckFlags = 0x8b6ad0;
constexpr uint64_t kFnGainVecPushItem = 0x8b75a0;
constexpr uint64_t kFnItemSeqGainBind = 0x8b7e20;
constexpr uint64_t kFnProcGainItemSeqCreateBind = 0x8b7f80;
constexpr uint64_t kFnProcEntry0Effect = 0x8b9e20;
constexpr uint64_t kFnApplyOrig = 0x8ba260;
constexpr uint64_t kFnMasteryLearnOrig = 0x8ba950;
constexpr uint64_t kFnConsumeOrig = 0x8ba9a0;
constexpr uint64_t kFnProcEntry4FinishUnit = 0x8baaa0;
constexpr uint64_t kFnProcEntry5CrateReward = 0x8baab0;
constexpr uint64_t kFnRecordAchievement = 0x9c0740;
constexpr uint64_t kFnRecordMasteryRank = 0x9c0f40;
constexpr uint64_t kFnFindTextPane = 0x1594f20;
constexpr uint64_t kFnSetPaneState = 0x1595a70;
constexpr uint64_t kFnSetPaneText = 0x159f350;
constexpr uint64_t kFnTransporterAddItemListOrig = 0x1601680;
constexpr uint64_t kFnTransporterConvoyLambdaOrig = 0x16023d0;
constexpr uint64_t kFnEquipTransporterOnBuildOrig = 0x1603280;
constexpr uint64_t kFnEquipTransporterUseOrig = 0x1603a00;
constexpr uint64_t kFnEquipUnitItemUseOrig = 0x15fff70;
constexpr uint64_t kFnShopSellOnBuildOrig = 0x1737b80;
constexpr uint64_t kFnShopSellAccount = 0x1738470;
constexpr uint64_t kFnShopSellRefresh = 0x18a72d0;
constexpr uint64_t kAddrShopSoldFlagPtr = 0x2170078;
constexpr uint64_t kFnShopSellIsEnable = 0x1739340;
constexpr uint64_t kFnShopSellAddItemListOrig = 0x173a790;
constexpr uint64_t kFnShopSellConvoyLambdaOrig = 0x173b460;
constexpr uint64_t kFnShopSellACallOrig = 0x18a71b0;
constexpr uint64_t kFnDialogMenuItemCtor = 0x167a630;
constexpr uint64_t kFnItemUseDialogYesInvoke = 0x169e420;
constexpr uint64_t kFnProcUseItemLaunchOrig = 0x169e6c0;
constexpr uint64_t kFnNoDeleteDtor = 0x169ea00;
constexpr uint64_t kFnNoDestroy = 0x169ea80;
constexpr uint64_t kFnNoDestroyDealloc = 0x169ea90;
constexpr uint64_t kFnItemUseDialogNoInvoke = 0x169eaa0;
constexpr uint64_t kFnMenuAddItem = 0x1714cc0;
constexpr uint64_t kFnChangeNumDialogCreateBindBase = 0x17461a0;
constexpr uint64_t kFnChangeNumDecideInvoke = 0x1746590;
constexpr uint64_t kFnShowTelopGrowMastery = 0x17af110;
constexpr uint64_t kFnGuestFree = 0x1a42840;

// .rodata strings
constexpr uint64_t kStrEmpty = 0x1ad8517;
constexpr uint64_t kStrConfirmMsg = 0x1ad3de7;      // "MID_Menu_ItemUse_Confirm"
constexpr uint64_t kStrSellConfirmMsg = 0x1ac49af;  // "MID_Shop_Sell_Confirm"
constexpr uint64_t kStrYes = 0x1b30429;             // "MID_Sys_Yes"
constexpr uint64_t kStrNo = 0x1ac4692;          // "MID_Sys_No"
constexpr uint64_t kStrFmtD = 0x1b0e622;        // "%d"
constexpr uint64_t kStrTNum = 0x1b0bf06;        // "T_Num"
constexpr uint64_t kStrTMaxNum = 0x1af2f29;     // "T_MaxNum"
constexpr uint64_t kStrEnduranceOn = 0x1b302f4; // "EnduranceOn"
constexpr uint64_t kStrMilestone5 = 0x1ace08a;
constexpr uint64_t kStrMilestone7 = 0x1ac66b0;
constexpr uint64_t kStrMilestone9 = 0x1af8de1;
constexpr uint64_t kStrMilestone12 = 0x1ac66d1;

// Vtables (data segment)
constexpr uint64_t kVtTransporterPoolMenu = 0x2097418;
constexpr size_t kSlotTransporterAddItemList = 128;

constexpr uint64_t kVtTransporterConvoyLambda = 0x2097d00;
constexpr size_t kSlotConvoyLambdaInvoke = 6;

constexpr uint64_t kVtEquipTransporter = 0x2097d80;
constexpr size_t kSlotEquipTransporterOnBuild = 55;

constexpr uint64_t kVtEquipTransporterUse = 0x2098060;
constexpr size_t kSlotEquipTransporterUse = 6;

constexpr uint64_t kVtEquipUnitItemUse = 0x2096538;
constexpr size_t kSlotEquipUnitItemUse = 6;

constexpr uint64_t kVtProcUseItemLaunch = 0x20b8e78;
constexpr size_t kSlotProcUseItemLaunch = 6;

constexpr uint64_t kVtShopMenuItemSellPrimary = 0x20e4910;
constexpr size_t kSlotShopSellOnBuild = 55;
constexpr uint64_t kVtShopMenuItemSellSecondary = 0x20e4bb8;
constexpr size_t kSlotShopSellACall = 2;
constexpr uint64_t kVtProcItemSellMenu = 0x20e4c38;
constexpr size_t kSlotShopSellAddItemList = 128;
constexpr uint64_t kVtSellConvoyLambda = 0x20e5380;
constexpr size_t kSlotShopSellConvoyLambda = 6;

constexpr uint64_t kVtEquipTransporterOnComplete = 0x20980d0;
constexpr uint64_t kVtEquipUnitItemOnComplete = 0x20965a8;
constexpr uint64_t kVtChangeNumMenuItem = 0x20ea600;
constexpr size_t kSlotChangeNumMenuItemCanSelect = 58;
constexpr uint64_t kVtChangeNumDecide = 0x20eae28;
constexpr uint64_t kVtItemUseDialogYes = 0x20b8e08;
constexpr uint64_t kVtItemUseDialogNo = 0x20b8f88;

// Guest object field offsets (Update 131072)
constexpr size_t kUnitMasteryOffset = 512;
constexpr size_t kUnitMasteryExpOffset = 514;
constexpr size_t kUnitMasteryLevelOffset = 540;
constexpr size_t kUnitPersonDataOffset = 392;
constexpr size_t kUnitItemsOffset = 828;
constexpr size_t kUnitSkillListOffset = 1744;

constexpr size_t kProcOwnerUnitOffset = 152;
constexpr size_t kProcGrowUnitOffset = 160;
constexpr size_t kProcGrowExpArrayOffset = 180;
constexpr size_t kProcSlotIndexOffset = 256;
constexpr size_t kProcTargetUnitOffset = 264;

constexpr size_t kItemMetaKindOffset = 0x48;
constexpr size_t kItemMetaUseOffset = 0x49;
constexpr size_t kItemMetaTargetOffset = 0x4a;
constexpr size_t kItemMetaPriceOffset = 0x50;
constexpr size_t kItemMetaUsesOffset = 0x57;
constexpr size_t kItemMetaPowerOffset = 0x58;
constexpr size_t kItemMetaFlagsOffset = 0x150;
constexpr size_t kItemMetaSubItemPtrOffset = 0x160;   // +352: bundle child ItemData*
constexpr size_t kItemMetaSubCountOffset = 0x168;     // +360: bundle child repeat count (u8)
constexpr size_t kItemMetaLotteryPtrOffset = 0x178;   // +376: LotteryTable*
constexpr size_t kItemMetaCategoryOffset = 0x190;

// Guest scratch block offsets (576 bytes allocated lazily via guest heap)
constexpr size_t kScratchSize = 576;
constexpr size_t kScratchModYesVt = 0x00;       // 64 B (8 slots)
constexpr size_t kScratchTempFunc1 = 0x40;      // 48 B
constexpr size_t kScratchTempFunc2 = 0x70;      // 48 B
constexpr size_t kScratchYesClosure = 0xA0;     // 96 B
constexpr size_t kScratchVString = 0x100;       // 8 B
constexpr size_t kScratchAchPair = 0x108;       // 16 B
constexpr size_t kScratchPersonPtr = 0x118;     // 8 B
constexpr size_t kScratchByteArg = 0x120;       // 1 B (padded to 8)
constexpr size_t kScratchU32Arg = 0x128;        // 4 B
constexpr size_t kScratchRewardVec = 0x130;     // 24 B (std::vector<UnitItem>)
constexpr size_t kScratchGainParam = 0x150;     // 32 B (GainItemParam)
constexpr size_t kScratchRewardItem = 0x170;    // 8 B (UnitItem)
constexpr size_t kScratchFlagCheckItem = 0x178; // 8 B (UnitItem)

enum class BatchKind : uint8_t {
    Manual = 0,
    Container = 1,
    GenericNonWeapon = 2,
    ShopSell = 3,
};

struct ContainerOpenEntry {
    int32_t slot_idx = -1;
    uint64_t item_raw = 0;
    uint16_t reward_id = 0;
    ContainerRewardCost cost{};
};

struct ContainerOpenPlan {
    std::vector<ContainerOpenEntry> entries;
    bool use_direct_gain_seq = true;
};

#pragma pack(push, 1)
struct PackedSlot12 {
    uint16_t slot_index;
    uint16_t count;
    uint64_t item_raw;
};
#pragma pack(pop)
static_assert(sizeof(PackedSlot12) == 12, "PackedSlot12 must be 12 bytes");

struct PendingDialogContext {
    BatchKind kind = BatchKind::Manual;
    uint64_t token = 0;
    uint64_t dlg_ptr = 0;
    uint64_t parent_proc = 0;
    uint64_t owner_item = 0;
    uint64_t owner_unit = 0;
    uint64_t target_unit = 0;
    uint64_t on_complete_vt = 0;
    int32_t slot_idx = -1;
    uint64_t canonical_key = 0;
    uint32_t sell_unit_price = 0;
    BatchKind sell_group_kind = BatchKind::GenericNonWeapon;
    bool valid = false;
};

struct ActiveBatchState {
    bool active = false;
    BatchKind kind = BatchKind::Manual;
    uint64_t bound_proc = 0;
    uint64_t owner_unit = 0;
    uint64_t target_unit = 0;
    int32_t primary_slot = -1;
    uint64_t canonical_key = 0;
    int32_t requested_count = 0;
    int32_t actual_consume_count = 0;
    int32_t mtype = -1;
    int32_t eff_power = 0;
    uint8_t old_rank = 0;
    uint8_t new_rank = 0;
    bool consumed = false;
    bool use_direct_gain_seq = true;
    std::vector<ContainerOpenEntry> container_opens;
};

struct ModState {
    const NxModApi* api = nullptr;
    uint64_t main_base = 0;

    // Virtual stacking state inside TransporterPoolMenu::AddItemList
    bool in_add_item_list = false;
    std::unordered_set<uint64_t> seen_group_keys;

    // Virtual stacking state inside ProcItemSellMenu::AddItemList (Convoy tab only)
    bool in_sell_add_item_list = false;
    std::unordered_set<uint64_t> sell_seen_keys;

    // Lazy guest scratch + ProcDesc patch state (main thread only)
    uint64_t scratch_addr = 0;
    bool proc_desc_patched = false;

    // Registered thunks
    uint64_t thunk_add_item_list = 0;
    uint64_t thunk_convoy_lambda = 0;
    uint64_t thunk_transporter_on_build = 0;
    uint64_t thunk_transporter_use = 0;
    uint64_t thunk_unit_item_use = 0;
    uint64_t thunk_sell_add_item_list = 0;
    uint64_t thunk_sell_convoy_lambda = 0;
    uint64_t thunk_sell_on_build = 0;
    uint64_t thunk_sell_acall = 0;
    uint64_t thunk_proc_launch = 0;
    uint64_t thunk_apply = 0;
    uint64_t thunk_mastery_learn = 0;
    uint64_t thunk_consume = 0;
    uint64_t thunk_crate_reward = 0;
    uint64_t thunk_mod_yes_clone_heap = 0;
    uint64_t thunk_mod_yes_clone_inline = 0;
    uint64_t thunk_mod_yes_invoke = 0;

    // Dialog tracking ring + active batch execution state
    uint64_t next_token = 1;
    PendingDialogContext pending[16]{};
    ActiveBatchState active_batch{};
};

ModState g_mod{};

// ---- Memory & guest call helpers ----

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
    if (!Mapped(addr, sizeof(T))) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
    return true;
}

template <typename T>
bool WriteGuest(uint64_t addr, const T& val) {
    if (!Mapped(addr, sizeof(T))) return false;
    std::memcpy(reinterpret_cast<void*>(addr), &val, sizeof(T));
    return true;
}

bool WriteZero(uint64_t addr, size_t size) {
    if (!Mapped(addr, size)) return false;
    std::memset(reinterpret_cast<void*>(addr), 0, size);
    return true;
}

uint64_t CallGuest1(Ctx* c, uint64_t guest_va, uint64_t a0) {
    const uint64_t args[1] = {a0};
    return g_mod.api->call_guest(c, guest_va, args, 1);
}

uint64_t CallGuest2(Ctx* c, uint64_t guest_va, uint64_t a0, uint64_t a1) {
    const uint64_t args[2] = {a0, a1};
    return g_mod.api->call_guest(c, guest_va, args, 2);
}

uint64_t CallGuest3(Ctx* c, uint64_t guest_va, uint64_t a0, uint64_t a1, uint64_t a2) {
    const uint64_t args[3] = {a0, a1, a2};
    return g_mod.api->call_guest(c, guest_va, args, 3);
}

uint64_t CallGuest4(Ctx* c, uint64_t guest_va, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    const uint64_t args[4] = {a0, a1, a2, a3};
    return g_mod.api->call_guest(c, guest_va, args, 4);
}

uint64_t GuestAlloc(Ctx* c, uint64_t size) {
    uint64_t ctx_ptr = 0;
    if (!ReadGuest(g_mod.main_base + kAddrAllocatorCtxPtrPtr, ctx_ptr) || !ctx_ptr) return 0;
    uint64_t alloc_ctx = 0;
    if (!ReadGuest(ctx_ptr, alloc_ctx) || !alloc_ctx) return 0;
    return CallGuest4(c, g_mod.main_base + kFnGuestAlloc, alloc_ctx, size, 16, 0);
}

void GuestFree(Ctx* c, uint64_t ptr) {
    if (!ptr) return;
    uint64_t ctx_ptr = 0;
    if (!ReadGuest(g_mod.main_base + kAddrAllocatorCtxPtrPtr, ctx_ptr) || !ctx_ptr) return;
    uint64_t alloc_ctx = 0;
    if (!ReadGuest(ctx_ptr, alloc_ctx) || !alloc_ctx) return;
    uint64_t flag = 0;
    if (!ReadGuest(alloc_ctx + 200, flag)) return;
    const uint64_t pool = alloc_ctx + (flag == 0 ? 0x38ULL : 0x80ULL);
    CallGuest2(c, g_mod.main_base + kFnGuestFree, pool, ptr);
}

// ---- Startup binary / RTTI validation ----

bool VerifyBytes(uint64_t rel_addr, const uint8_t* expected, size_t len) {
    const uint64_t addr = g_mod.main_base + rel_addr;
    if (!Mapped(addr, len)) return false;
    return std::memcmp(reinterpret_cast<const void*>(addr), expected, len) == 0;
}

bool VerifyVtableAndRtti(uint64_t rel_vt, size_t slot, uint64_t rel_expected_fn, const char* expected_rtti) {
    const uint64_t vt = g_mod.main_base + rel_vt;
    uint64_t actual_fn = 0;
    if (!ReadGuest(vt + slot * sizeof(uint64_t), actual_fn)) return false;
    if (actual_fn != g_mod.main_base + rel_expected_fn) return false;

    uint64_t typeinfo_ptr = 0;
    if (!ReadGuest(vt - sizeof(uint64_t), typeinfo_ptr) || !typeinfo_ptr) return false;
    uint64_t rtti_name_ptr = 0;
    if (!ReadGuest(typeinfo_ptr + sizeof(uint64_t), rtti_name_ptr) || !rtti_name_ptr) return false;

    const size_t name_len = std::strlen(expected_rtti);
    if (!Mapped(rtti_name_ptr, name_len + 1)) return false;
    return std::memcmp(reinterpret_cast<const void*>(rtti_name_ptr), expected_rtti, name_len + 1) == 0;
}

bool ValidateBuild() {
    static constexpr uint8_t kSigGetMastery[16] = {
        0x08, 0x28, 0x41, 0x39, 0x08, 0x31, 0x00, 0x51,
        0x1f, 0x35, 0x00, 0x71, 0x00, 0x31, 0x81, 0x1a};
    static constexpr uint8_t kSigApply[16] = {
        0x7f, 0x23, 0x03, 0xd5, 0xff, 0x03, 0x05, 0xd1,
        0xfd, 0x7b, 0x0e, 0xa9, 0xfc, 0x6f, 0x0f, 0xa9};
    static constexpr uint8_t kSigAddItemList[16] = {
        0x7f, 0x23, 0x03, 0xd5, 0xff, 0xc3, 0x02, 0xd1,
        0xfd, 0x7b, 0x05, 0xa9, 0xfc, 0x6f, 0x06, 0xa9};
    static constexpr uint8_t kSigGetCrateReward[16] = {
        0x7f, 0x23, 0x03, 0xd5, 0xfd, 0x7b, 0xbf, 0xa9,
        0xfd, 0x03, 0x00, 0x91, 0x09, 0xd4, 0x00, 0x90};
    static constexpr uint8_t kSigCrateReward[16] = {
        0x08, 0x88, 0x40, 0xf9, 0x08, 0x0a, 0x00, 0xb4,
        0x7f, 0x23, 0x03, 0xd5, 0xff, 0xc3, 0x01, 0xd1};

    if (!VerifyBytes(0x6ef000, kSigGetMastery, sizeof(kSigGetMastery)) ||
        !VerifyBytes(kFnApplyOrig, kSigApply, sizeof(kSigApply)) ||
        !VerifyBytes(kFnTransporterAddItemListOrig, kSigAddItemList, sizeof(kSigAddItemList)) ||
        !VerifyBytes(kFnGetCrateRewardItemData, kSigGetCrateReward, sizeof(kSigGetCrateReward)) ||
        !VerifyBytes(kFnProcEntry5CrateReward, kSigCrateReward, sizeof(kSigCrateReward))) {
        Log(1, "Unsupported game binary or build signature mismatch; declining cleanly.");
        return false;
    }

    const bool vtables_ok =
        VerifyVtableAndRtti(kVtTransporterPoolMenu, kSlotTransporterAddItemList, kFnTransporterAddItemListOrig,
                            "N4game4menu12_GLOBAL__N_119TransporterPoolMenuE") &&
        VerifyVtableAndRtti(kVtTransporterConvoyLambda, kSlotConvoyLambdaInvoke, kFnTransporterConvoyLambdaOrig,
                            "NSt3__110__function6__funcIZN4game4menu12_GLOBAL__N_119TransporterPoolMenu11AddItemListEvEUliE_FviEEE") &&
        VerifyVtableAndRtti(kVtEquipTransporter, kSlotEquipTransporterOnBuild, kFnEquipTransporterOnBuildOrig,
                            "N4game4menu12_GLOBAL__N_125EquipMenuItem_TransporterE") &&
        VerifyVtableAndRtti(kVtEquipTransporterUse, kSlotEquipTransporterUse, kFnEquipTransporterUseOrig,
                            "NSt3__110__function6__funcIZN4game4menu12_GLOBAL__N_125EquipMenuItem_Transporter5ACallEvEUlT_E0_FiPNS3_11SubMenuItemEEEE") &&
        VerifyVtableAndRtti(kVtEquipUnitItemUse, kSlotEquipUnitItemUse, kFnEquipUnitItemUseOrig,
                            "NSt3__110__function6__funcIZN4game4menu12_GLOBAL__N_122EquipMenuItem_UnitItem5ACallEvEUlT_E0_FiPNS3_11SubMenuItemEEEE") &&
        VerifyVtableAndRtti(kVtProcUseItemLaunch, kSlotProcUseItemLaunch, kFnProcUseItemLaunchOrig,
                            "NSt3__110__function6__funcIZZN4game4menu13ItemUseDialog10CreateBindEPNS2_8ProcInstEPKNS2_4UnitES9_iRKNS_8functionIFvvEEEENK3$_0clIPNS3_14DialogMenuItemEEEDaT_EUlS6_E_FvS6_EEE") &&
        VerifyVtableAndRtti(kVtChangeNumMenuItem, kSlotChangeNumMenuItemCanSelect, kFnChangeNumMenuItemCanSelect,
                            "N4game4menu17ChangeNumMenuItemE") &&
        VerifyVtableAndRtti(kVtChangeNumDecide, 6, kFnChangeNumDecideInvoke,
                            "NSt3__110__function6__funcIZN4game4menu15ChangeNumDialog15CreateBindYesNoEPNS2_8ProcInstEiiiRKNS2_7vstringES9_S9_RKNS_8functionIFvPNS3_14DialogMenuItemEiEEERKNSA_IFiSC_EEESK_SK_E3$_0SH_EE") &&
        VerifyVtableAndRtti(kVtItemUseDialogYes, 6, kFnItemUseDialogYesInvoke,
                            "NSt3__110__function6__funcIZN4game4menu13ItemUseDialog10CreateBindEPNS2_8ProcInstEPKNS2_4UnitES9_iRKNS_8functionIFvvEEEE3$_0FiPNS3_14DialogMenuItemEEEE") &&
        VerifyVtableAndRtti(kVtItemUseDialogNo, 6, kFnItemUseDialogNoInvoke,
                            "NSt3__110__function6__funcIZN4game4menu13ItemUseDialog10CreateBindEPNS2_8ProcInstEPKNS2_4UnitES9_iRKNS_8functionIFvvEEEE3$_1FiPNS3_14DialogMenuItemEEEE") &&
        VerifyVtableAndRtti(kVtProcItemSellMenu, kSlotShopSellAddItemList, kFnShopSellAddItemListOrig,
                            "N4game8facility12_GLOBAL__N_116ProcItemSellMenuE") &&
        VerifyVtableAndRtti(kVtSellConvoyLambda, kSlotShopSellConvoyLambda, kFnShopSellConvoyLambdaOrig,
                            "NSt3__110__function6__funcIZN4game8facility12_GLOBAL__N_116ProcItemSellMenu11AddItemListEvEUliE_FviEEE") &&
        VerifyVtableAndRtti(kVtShopMenuItemSellPrimary, kSlotShopSellOnBuild, kFnShopSellOnBuildOrig,
                            "N4game8facility17ShopMenuItem_SellE") &&
        VerifyVtableAndRtti(kVtShopMenuItemSellSecondary, kSlotShopSellACall, kFnShopSellACallOrig,
                            "N4game8facility17ShopMenuItem_SellE");

    if (!vtables_ok) {
        Log(1, "Vtable or RTTI validation failed (unexpected build or hook conflict); declining cleanly.");
        return false;
    }

    static constexpr uint64_t kCalledFns[] = {
        kFnGuestAlloc,
        kFnUnitItemCanUse,
        kFnGetCrateRewardItemData,
        kFnUnitRemoveItem,
        kFnGainItemCheckFlags,
        kFnGainVecPushItem,
        kFnItemSeqGainBind,
        kFnProcGainItemSeqCreateBind,
        kFnGuestFree,
        kFnHashStr,
        kFnFormat,
        kFnSetMasteryExp,
        kFnAddMasteryExp,
        kFnUnitHasSkill,
        kFnEmptyDtor,
        kFnChangeNumMenuItemCanSelect,
        kFnTransporterRebuildMap,
        kFnProcEntry0Effect,
        kFnApplyOrig,
        kFnMasteryLearnOrig,
        kFnConsumeOrig,
        kFnProcEntry4FinishUnit,
        kFnProcEntry5CrateReward,
        kFnRecordAchievement,
        kFnRecordMasteryRank,
        kFnFindTextPane,
        kFnSetPaneState,
        kFnSetPaneText,
        kFnTransporterAddItemListOrig,
        kFnTransporterConvoyLambdaOrig,
        kFnEquipTransporterOnBuildOrig,
        kFnEquipTransporterUseOrig,
        kFnEquipUnitItemUseOrig,
        kFnShopSellOnBuildOrig,
        kFnShopSellAccount,
        kFnShopSellRefresh,
        kFnShopSellIsEnable,
        kFnShopSellAddItemListOrig,
        kFnShopSellConvoyLambdaOrig,
        kFnShopSellACallOrig,
        kFnDialogMenuItemCtor,
        kFnItemUseDialogYesInvoke,
        kFnProcUseItemLaunchOrig,
        kFnNoDeleteDtor,
        kFnNoDestroy,
        kFnNoDestroyDealloc,
        kFnMenuAddItem,
        kFnChangeNumDialogCreateBindBase,
        kFnShowTelopGrowMastery,
    };
    for (uint64_t rel : kCalledFns) {
        if (!g_mod.api->is_function(g_mod.main_base + rel)) {
            Log(1, "Expected lifted guest function missing; declining cleanly.");
            return false;
        }
    }
    return true;
}

// ---- Game data & inventory readers ----

bool ReadItemMeta(uint16_t item_id, ItemMeta& out) {
    if (item_id == 0) return false;
    uint64_t item_file = 0;
    if (!ReadGuest(g_mod.main_base + kAddrItemFilePtr, item_file) || !item_file) return false;
    uint64_t table = 0;
    if (!ReadGuest(item_file + 64, table) || !table) return false;
    uint64_t data_ptr = 0;
    if (!ReadGuest(table + static_cast<uint64_t>(item_id) * 8, data_ptr) || !data_ptr) return false;

    if (!Mapped(data_ptr, 0x1c8)) return false;
    out.id = item_id;
    ReadGuest(data_ptr + kItemMetaKindOffset, out.kind);
    ReadGuest(data_ptr + kItemMetaUseOffset, out.use);
    ReadGuest(data_ptr + kItemMetaTargetOffset, out.target);
    ReadGuest(data_ptr + kItemMetaPriceOffset, out.base_price);
    ReadGuest(data_ptr + kItemMetaUsesOffset, out.uses);
    ReadGuest(data_ptr + kItemMetaPowerOffset, out.power);
    ReadGuest(data_ptr + kItemMetaFlagsOffset, out.flags);
    ReadGuest(data_ptr + kItemMetaCategoryOffset, out.category);
    uint64_t lottery_ptr = 0;
    ReadGuest(data_ptr + kItemMetaLotteryPtrOffset, lottery_ptr);
    out.has_lottery_table = (lottery_ptr != 0);
    return true;
}

struct TransporterInfo {
    uint64_t ptr = 0;
    uint64_t begin = 0;
    int32_t slot_count = 0;
    int32_t non_stackable_slots = 0;
};

bool GetTransporterInfo(TransporterInfo& out) {
    uint64_t holder = 0;
    if (!ReadGuest(g_mod.main_base + kAddrTransporterHolderPtr, holder) || !holder) return false;
    uint64_t tp = 0;
    if (!ReadGuest(holder + 8, tp) || !tp) return false;
    uint64_t begin = 0;
    uint64_t end = 0;
    if (!ReadGuest(tp + 8, begin) || !ReadGuest(tp + 16, end)) return false;
    if (!begin || end < begin) return false;

    const uint64_t bytes = end - begin;
    if (bytes % sizeof(PackedSlot12) != 0) return false;
    const uint64_t vec_slots = bytes / sizeof(PackedSlot12);

    int32_t total_slots = 0;
    ReadGuest(tp + 80, total_slots);
    int32_t non_stack_slots = 0;
    ReadGuest(tp + 72, non_stack_slots);
    int32_t usable_slots = static_cast<int32_t>(
        std::min<uint64_t>(vec_slots, static_cast<uint64_t>(kMaxConvoySlotsScan)));
    if (total_slots > 0 && static_cast<uint64_t>(total_slots) <= vec_slots &&
        total_slots <= kMaxConvoySlotsScan) {
        usable_slots = total_slots;
    }
    if (usable_slots <= 0 || !Mapped(begin, static_cast<uint64_t>(usable_slots) * sizeof(PackedSlot12))) {
        return false;
    }

    out.ptr = tp;
    out.begin = begin;
    out.slot_count = usable_slots;
    out.non_stackable_slots = std::clamp(non_stack_slots, 0, usable_slots);
    return true;
}

bool ReadTransporterSlot(const TransporterInfo& tp, int32_t idx, PackedSlot12& out) {
    if (idx < 0 || idx >= tp.slot_count) return false;
    return ReadGuest(tp.begin + static_cast<uint64_t>(idx) * sizeof(PackedSlot12), out);
}

int32_t CountIdenticalInTransporter(const TransporterInfo& tp, uint64_t canonical_key) {
    int32_t total = 0;
    for (int32_t i = 0; i < tp.slot_count; ++i) {
        PackedSlot12 s{};
        if (!ReadTransporterSlot(tp, i, s)) break;
        if (s.count == 0 || s.item_raw == 0 || UnitItemUsedCount(s.item_raw) != 0) continue;
        if (CanonicalItemKey(s.item_raw) == canonical_key) {
            total += static_cast<int32_t>(s.count);
        }
    }
    return total;
}

int32_t CountIdenticalInUnit(uint64_t unit_ptr, uint64_t canonical_key) {
    if (!Mapped(unit_ptr + kUnitItemsOffset, kUnitInventoryCap * sizeof(uint64_t))) return 0;
    int32_t total = 0;
    for (int32_t i = 0; i < kUnitInventoryCap; ++i) {
        uint64_t raw = 0;
        ReadGuest(unit_ptr + kUnitItemsOffset + static_cast<uint64_t>(i) * sizeof(uint64_t), raw);
        if (raw == 0 || UnitItemUsedCount(raw) != 0) continue;
        if (CanonicalItemKey(raw) == canonical_key) {
            ++total;
        }
    }
    return total;
}

int32_t CountFreeNonStackableConvoySlots(const TransporterInfo& tp) {
    int32_t free_slots = 0;
    for (int32_t i = 0; i < tp.non_stackable_slots; ++i) {
        PackedSlot12 s{};
        if (!ReadTransporterSlot(tp, i, s)) break;
        if (s.count == 0 || s.item_raw == 0) {
            ++free_slots;
        }
    }
    return free_slots;
}

int32_t CountIdenticalContainersInTransporter(const TransporterInfo& tp, uint64_t group_key) {
    int32_t total = 0;
    for (int32_t i = 0; i < tp.slot_count; ++i) {
        PackedSlot12 s{};
        if (!ReadTransporterSlot(tp, i, s)) break;
        if (s.count != 1 || !IsValidContainerInstance(s.item_raw)) continue;
        if (ContainerGroupKey(s.item_raw) == group_key) {
            ++total;
        }
    }
    return total;
}

int32_t CountExactNonStackConvoySlots(const TransporterInfo& tp, uint64_t exact_raw) {
    int32_t total = 0;
    for (int32_t i = 0; i < tp.non_stackable_slots; ++i) {
        PackedSlot12 s{};
        if (!ReadTransporterSlot(tp, i, s)) break;
        if (s.count == 1 && s.item_raw == exact_raw) {
            ++total;
        }
    }
    return total;
}

int32_t CountConvoyGroupTotal(const TransporterInfo& tp, BatchKind group_kind, uint64_t key) {
    switch (group_kind) {
    case BatchKind::Manual:
        return CountIdenticalInTransporter(tp, key);
    case BatchKind::Container:
        return CountIdenticalContainersInTransporter(tp, key);
    case BatchKind::GenericNonWeapon:
        return CountExactNonStackConvoySlots(tp, key);
    default:
        return 0;
    }
}

int32_t CountUnitOccupiedSlots(uint64_t unit_ptr) {
    if (!unit_ptr || !Mapped(unit_ptr + kUnitItemsOffset, kUnitInventoryCap * sizeof(uint64_t))) {
        return 0;
    }
    int32_t occupied = 0;
    for (int32_t i = 0; i < kUnitInventoryCap; ++i) {
        uint64_t raw = 0;
        ReadGuest(unit_ptr + kUnitItemsOffset + static_cast<uint64_t>(i) * sizeof(uint64_t), raw);
        if (raw != 0) ++occupied;
    }
    return occupied;
}

bool LookupUnitItemAddress(uint64_t owner_unit, int32_t slot_idx, uint64_t& out_addr, uint64_t& out_raw) {
    if (slot_idx < 0) return false;
    if (owner_unit != 0) {
        if (slot_idx >= kUnitInventoryCap) return false;
        const uint64_t addr = owner_unit + kUnitItemsOffset + static_cast<uint64_t>(slot_idx) * sizeof(uint64_t);
        uint64_t raw = 0;
        if (!ReadGuest(addr, raw) || raw == 0) return false;
        out_addr = addr;
        out_raw = raw;
        return true;
    }

    TransporterInfo tp{};
    if (!GetTransporterInfo(tp) || slot_idx >= tp.slot_count) return false;
    const uint64_t slot_addr = tp.begin + static_cast<uint64_t>(slot_idx) * sizeof(PackedSlot12);
    PackedSlot12 s{};
    if (!ReadGuest(slot_addr, s) || s.count == 0 || s.item_raw == 0) return false;
    out_addr = slot_addr + 4;
    out_raw = s.item_raw;
    return true;
}

int32_t ReadMasteryCapExp() {
    uint64_t vec_begin = 0;
    uint64_t vec_end = 0;
    if (!ReadGuest(g_mod.main_base + kAddrMasteryExpVec, vec_begin) ||
        !ReadGuest(g_mod.main_base + kAddrMasteryExpVec + 8, vec_end)) {
        return 0;
    }
    if (!vec_begin || vec_end <= vec_begin) return 0;
    const uint64_t count = (vec_end - vec_begin) / sizeof(int32_t);
    if (count == 0) return 0;
    const uint64_t cap_index = std::min<uint64_t>(count, 12) - 1;
    int32_t cap_exp = 0;
    if (!ReadGuest(vec_begin + cap_index * sizeof(int32_t), cap_exp)) return 0;
    return cap_exp;
}

bool UnitHasBanSkillForMastery(Ctx* c, uint64_t target_unit, int32_t mtype) {
    if (mtype != 9 && mtype != 11) return false;  // Matches 0x800d84: (mtype | 2) == 11 (Riding=9, Flying=11)
    uint64_t ban_tbl = 0;
    if (!ReadGuest(g_mod.main_base + kAddrSkillBanTablePtr, ban_tbl) || !ban_tbl) return false;
    uint32_t skill_val = 0;
    if (!ReadGuest(ban_tbl + 436, skill_val)) return false;
    skill_val &= 0xfffu;
    if (!WriteGuest(g_mod.scratch_addr + kScratchU32Arg, skill_val)) return false;
    return (CallGuest2(c, g_mod.main_base + kFnUnitHasSkill,
                       target_unit + kUnitSkillListOffset,
                       g_mod.scratch_addr + kScratchU32Arg) & 1u) != 0;
}

// ---- Lazy scratch arena & lazy ProcDesc patch ----

bool EnsureGuestScratch(Ctx* c) {
    if (g_mod.scratch_addr != 0) return true;
    const uint64_t addr = GuestAlloc(c, kScratchSize);
    if (!addr || !WriteZero(addr, kScratchSize)) {
        Log(0, "Failed to allocate guest scratch arena.");
        return false;
    }

    const uint64_t vt_base = addr + kScratchModYesVt;
    const uint64_t slots[8] = {
        g_mod.main_base + kFnEmptyDtor,
        g_mod.main_base + kFnNoDeleteDtor,
        g_mod.thunk_mod_yes_clone_heap,
        g_mod.thunk_mod_yes_clone_inline,
        g_mod.main_base + kFnNoDestroy,
        g_mod.main_base + kFnNoDestroyDealloc,
        g_mod.thunk_mod_yes_invoke,
        0,
    };
    for (size_t i = 0; i < 8; ++i) {
        WriteGuest(vt_base + i * sizeof(uint64_t), slots[i]);
    }

    g_mod.scratch_addr = addr;
    return true;
}

// ---- Random-reward container planning ----

ContainerRewardCost ComputeRewardCostForItemData(Ctx* c, uint64_t owner_unit, uint64_t item_data_ptr, int depth) {
    if (!item_data_ptr || depth > 8 || !Mapped(item_data_ptr, 0x194)) {
        return {};
    }
    uint16_t item_id = 0;
    uint8_t kind = 0;
    uint8_t use = 0;
    ReadGuest(item_data_ptr + 0x10, item_id);
    ReadGuest(item_data_ptr + kItemMetaKindOffset, kind);
    ReadGuest(item_data_ptr + kItemMetaUseOffset, use);
    if (item_id == 0) {
        return {};
    }
    if (use == 23) {
        uint64_t sub_ptr = 0;
        uint8_t sub_count = 0;
        ReadGuest(item_data_ptr + kItemMetaSubItemPtrOffset, sub_ptr);
        ReadGuest(item_data_ptr + kItemMetaSubCountOffset, sub_count);
        if (sub_ptr != 0 && sub_count > 0) {
            const ContainerRewardCost sub = ComputeRewardCostForItemData(c, owner_unit, sub_ptr, depth + 1);
            const int64_t c_scaled = std::min<int64_t>(
                100000, static_cast<int64_t>(sub.convoy_nonstack_slots) * static_cast<int64_t>(sub_count));
            const int64_t u_scaled = std::min<int64_t>(
                100000, static_cast<int64_t>(sub.unit_destined_slots) * static_cast<int64_t>(sub_count));
            return {static_cast<int32_t>(c_scaled), static_cast<int32_t>(u_scaled)};
        }
        return {};
    }
    if (use == 21 || use == 24 || IsItemStackableInConvoy(kind, use)) {
        return {};
    }
    if (owner_unit != 0) {
        if (!EnsureGuestScratch(c)) {
            return {0, 1};
        }
        const uint64_t check_addr = g_mod.scratch_addr + kScratchFlagCheckItem;
        WriteGuest(check_addr, uint64_t{0x0000000100000000ULL | static_cast<uint64_t>(item_id)});
        const uint32_t flags = static_cast<uint32_t>(
            CallGuest3(c, g_mod.main_base + kFnGainItemCheckFlags, check_addr, owner_unit, 0));
        if ((flags & 0x82u) != 0) {
            return {0, 1};
        }
        if ((flags & 0x60u) == 0) {
            return {1, 0};
        }
        return {};
    }
    return {1, 0};
}

bool BuildContainerOpenPlan(Ctx* c,
                            uint64_t owner_unit,
                            int32_t primary_slot,
                            uint64_t group_key,
                            int32_t max_requested,
                            ContainerOpenPlan& out) {
    out = {};
    if (max_requested < 1 || primary_slot < 0) return false;

    uint64_t primary_addr = 0;
    uint64_t primary_raw = 0;
    ItemMeta primary_meta{};
    if (!LookupUnitItemAddress(owner_unit, primary_slot, primary_addr, primary_raw) ||
        !IsValidContainerInstance(primary_raw) ||
        ContainerGroupKey(primary_raw) != group_key ||
        !ReadItemMeta(UnitItemId(primary_raw), primary_meta) ||
        !IsRandomRewardContainer(primary_meta)) {
        return false;
    }

    TransporterInfo tp{};
    const bool have_tp = GetTransporterInfo(tp);
    if (owner_unit == 0) {
        PackedSlot12 primary_s{};
        if (!have_tp || !ReadTransporterSlot(tp, primary_slot, primary_s) || primary_s.count != 1) {
            return false;
        }
    }

    const uint64_t primary_rdata = CallGuest1(c, g_mod.main_base + kFnGetCrateRewardItemData, primary_addr);
    if (!primary_rdata || !Mapped(primary_rdata, 0x194)) return false;
    uint16_t primary_rid = 0;
    ReadGuest(primary_rdata + 0x10, primary_rid);
    if (primary_rid == 0) return false;

    const int32_t capped_req = std::min(max_requested, kMaxUiStack);
    std::vector<ContainerOpenEntry> candidates;
    std::vector<ContainerRewardCost> costs;
    candidates.reserve(static_cast<size_t>(capped_req));
    costs.reserve(static_cast<size_t>(capped_req));

    const ContainerRewardCost primary_cost = ComputeRewardCostForItemData(c, owner_unit, primary_rdata, 0);
    candidates.push_back({primary_slot, primary_raw, primary_rid, primary_cost});
    costs.push_back(primary_cost);

    const int32_t extra_needed = capped_req - 1;
    if (extra_needed > 0) {
        std::vector<int32_t> extra_slots;
        if (owner_unit != 0) {
            uint64_t slots[kUnitInventoryCap] = {};
            for (int32_t i = 0; i < kUnitInventoryCap; ++i) {
                ReadGuest(owner_unit + kUnitItemsOffset + static_cast<uint64_t>(i) * sizeof(uint64_t), slots[i]);
            }
            int32_t extra_arr[kUnitInventoryCap] = {};
            int32_t dummy_adj = primary_slot;
            const int32_t picked = SelectExtraContainerUnitSlotsDescending(
                slots, primary_slot, group_key, extra_needed, extra_arr, dummy_adj);
            extra_slots.assign(extra_arr, extra_arr + picked);
        } else if (have_tp) {
            std::vector<Slot12View> views(static_cast<size_t>(tp.slot_count));
            for (int32_t i = 0; i < tp.slot_count; ++i) {
                PackedSlot12 s{};
                ReadTransporterSlot(tp, i, s);
                views[static_cast<size_t>(i)] = {s.slot_index, s.count, s.item_raw};
            }
            SelectExtraContainerConvoySlots(
                views.data(), tp.slot_count, primary_slot, group_key, extra_needed, extra_slots);
        }

        for (int32_t slot_idx : extra_slots) {
            uint64_t addr = 0;
            uint64_t raw = 0;
            if (!LookupUnitItemAddress(owner_unit, slot_idx, addr, raw)) continue;
            if (!IsValidContainerInstance(raw) || ContainerGroupKey(raw) != group_key) continue;
            const uint64_t rdata = CallGuest1(c, g_mod.main_base + kFnGetCrateRewardItemData, addr);
            if (!rdata || !Mapped(rdata, 0x194)) continue;
            uint16_t rid = 0;
            ReadGuest(rdata + 0x10, rid);
            if (rid == 0) continue;
            const ContainerRewardCost cost = ComputeRewardCostForItemData(c, owner_unit, rdata, 0);
            candidates.push_back({slot_idx, raw, rid, cost});
            costs.push_back(cost);
        }
    }

    const int32_t free_nonstack_convoy = have_tp ? CountFreeNonStackableConvoySlots(tp) : 0;
    const int32_t unit_occ = (owner_unit != 0) ? CountUnitOccupiedSlots(owner_unit) : 0;
    const int32_t unit_free_before = (owner_unit != 0) ? std::max<int32_t>(0, kUnitInventoryCap - unit_occ) : 0;
    const int32_t safe_count = ComputeContainerCapacitySafePrefix(
        costs.data(),
        static_cast<int32_t>(costs.size()),
        owner_unit == 0,
        free_nonstack_convoy,
        unit_free_before,
        kMaxUiStack);
    if (safe_count < 1) {
        return false;
    }

    candidates.resize(static_cast<size_t>(safe_count));
    int64_t total_unit_destined = 0;
    for (const auto& e : candidates) {
        total_unit_destined += e.cost.unit_destined_slots;
    }
    out.entries = std::move(candidates);
    out.use_direct_gain_seq =
        (owner_unit == 0) ||
        (static_cast<int64_t>(unit_occ) - static_cast<int64_t>(safe_count) + total_unit_destined <= kUnitInventoryCap);
    return true;
}

void EnsureProcDescPatched() {
    if (g_mod.proc_desc_patched) return;

    const uint64_t table_base = g_mod.main_base + kAddrProcDescTable;
    const uint64_t guard_addr = g_mod.main_base + kAddrProcDescGuard;
    uint8_t guard = 0;
    if (!ReadGuest(guard_addr, guard)) return;

    if ((guard & 1u) != 0) {
        uint64_t cur_apply = 0, cur_learn = 0, cur_consume = 0, cur_crate = 0;
        if (!ReadGuest(g_mod.main_base + kAddrProcDescApplySlot, cur_apply) ||
            !ReadGuest(g_mod.main_base + kAddrProcDescLearnSlot, cur_learn) ||
            !ReadGuest(g_mod.main_base + kAddrProcDescConsumeSlot, cur_consume) ||
            !ReadGuest(g_mod.main_base + kAddrProcDescCrateRewardSlot, cur_crate)) {
            return;
        }

        if (cur_apply != g_mod.main_base + kFnApplyOrig ||
            cur_learn != g_mod.main_base + kFnMasteryLearnOrig ||
            cur_consume != g_mod.main_base + kFnConsumeOrig ||
            cur_crate != g_mod.main_base + kFnProcEntry5CrateReward) {
            Log(1, "ProcUseItemSeq descriptor slots already modified; leaving vanilla behavior intact.");
            g_mod.proc_desc_patched = true;
            return;
        }

        if (!g_mod.api->make_writable(table_base, kAddrProcDescSize)) {
            Log(0, "Failed to make ProcUseItemSeq descriptor writable.");
            return;
        }

        WriteGuest(g_mod.main_base + kAddrProcDescApplySlot, g_mod.thunk_apply);
        WriteGuest(g_mod.main_base + kAddrProcDescLearnSlot, g_mod.thunk_mastery_learn);
        WriteGuest(g_mod.main_base + kAddrProcDescConsumeSlot, g_mod.thunk_consume);
        WriteGuest(g_mod.main_base + kAddrProcDescCrateRewardSlot, g_mod.thunk_crate_reward);
        g_mod.proc_desc_patched = true;
        return;
    }

    // Table not yet initialized (very first ProcUseItemSeq of the session):
    // Initialize it atomically before ProcUseItemSeq::CreateBind runs synchronous ProcInst::Bind.
    if (!Mapped(table_base, kAddrProcDescSize) || !Mapped(guard_addr, sizeof(uint64_t))) return;
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(table_base);
    for (size_t i = 0; i < kAddrProcDescSize; ++i) {
        if (raw[i] != 0) {
            Log(1, "Uninitialized ProcUseItemSeq descriptor contains unexpected bytes; leaving vanilla behavior intact.");
            g_mod.proc_desc_patched = true;
            return;
        }
    }

    if (!g_mod.api->make_writable(table_base, kAddrProcDescSize + sizeof(uint64_t))) {
        Log(0, "Failed to make uninitialized ProcUseItemSeq descriptor writable.");
        return;
    }

    WriteZero(table_base, kAddrProcDescSize);
    const uint64_t entries[6] = {
        g_mod.main_base + kFnProcEntry0Effect,
        g_mod.thunk_apply,
        g_mod.thunk_mastery_learn,
        g_mod.thunk_consume,
        g_mod.main_base + kFnProcEntry4FinishUnit,
        g_mod.thunk_crate_reward,
    };
    for (size_t i = 0; i < 6; ++i) {
        const uint64_t entry_addr = table_base + i * 64;
        WriteGuest(entry_addr, uint8_t{13});
        WriteGuest(entry_addr + 16, entries[i]);
    }
    std::atomic_thread_fence(std::memory_order_release);
    WriteGuest(guard_addr, uint64_t{1});
    g_mod.proc_desc_patched = true;
}

// ---- Dialog context ring buffer ----

uint64_t StorePendingContext(PendingDialogContext ctx) {
    const uint64_t token = g_mod.next_token++;
    ctx.token = token;
    ctx.valid = true;
    g_mod.pending[token % 16] = ctx;
    return token;
}

bool TakePendingContext(uint64_t token, PendingDialogContext& out) {
    if (token == 0) return false;
    PendingDialogContext& slot = g_mod.pending[token % 16];
    if (!slot.valid || slot.token != token) return false;
    out = slot;
    slot.valid = false;
    return true;
}

// ---- Hook implementations ----

bool ClassifyConvoyGroupKey(const PackedSlot12& s,
                            BatchKind& out_kind,
                            uint64_t& out_key,
                            ItemMeta* out_meta = nullptr) {
    if (s.count == 0 || s.item_raw == 0) {
        return false;
    }
    ItemMeta meta{};
    if (!ReadItemMeta(UnitItemId(s.item_raw), meta)) {
        return false;
    }
    if (out_meta) {
        *out_meta = meta;
    }
    // Weapons (kind <= 12) must NEVER be grouped or stacked anywhere.
    if (IsWeaponKind(meta.kind)) {
        return false;
    }
    if (UnitItemUsedCount(s.item_raw) == 0 && IsProficiencyManual(meta)) {
        out_kind = BatchKind::Manual;
        out_key = CanonicalItemKey(s.item_raw);
        return true;
    }
    if (s.count == 1 && UnitItemUsedCount(s.item_raw) == 0 &&
        IsRandomRewardContainer(meta) && IsValidContainerInstance(s.item_raw)) {
        out_kind = BatchKind::Container;
        out_key = ContainerGroupKey(s.item_raw);
        return true;
    }
    const bool natively_stacked = IsItemStackableInConvoy(meta.kind, meta.use);
    if (s.count == 1 && IsEligibleConvoyVirtualStack(meta, s.item_raw, natively_stacked)) {
        out_kind = BatchKind::GenericNonWeapon;
        out_key = s.item_raw;
        return true;
    }
    return false;
}

uint64_t ResolveItemRowLayout(uint64_t item) {
    uint64_t ctrl = 0;
    uint64_t layout = 0;
    ReadGuest(item + 56, ctrl);
    bool ctrl_alive = false;
    if (ctrl != 0) {
        int64_t shared_owners = -1;
        if (ReadGuest(ctrl + 8, shared_owners) && shared_owners >= 0) {
            ctrl_alive = true;
            ReadGuest(item + 48, layout);
        }
    }
    if (!ctrl_alive || layout == 0) {
        layout = g_mod.main_base + kAddrDefaultLayout;
    }
    return Mapped(layout, sizeof(uint64_t)) ? layout : 0;
}

void ApplyGroupedStackUiBadge(Ctx* c, uint64_t item, const ItemMeta& meta, int32_t raw_total) {
    if (raw_total <= 1) {
        return;  // Preserve vanilla display for single copies (including partial uses).
    }
    const uint64_t layout = ResolveItemRowLayout(item);
    if (!layout) return;

    const int32_t total = std::clamp(raw_total, 1, kMaxUiStack);
    if (meta.uses == 0) {
        CallGuest2(c, g_mod.main_base + kFnSetPaneState, layout, g_mod.main_base + kStrEnduranceOn);
    }

    auto set_pane_int = [&](uint64_t pane_name_rel, int32_t value) {
        const uint64_t str_ptr = CallGuest2(c, g_mod.main_base + kFnFormat,
                                            g_mod.main_base + kStrFmtD,
                                            static_cast<uint64_t>(value));
        if (!str_ptr) return;
        const uint64_t pane = CallGuest2(c, g_mod.main_base + kFnFindTextPane,
                                         layout, g_mod.main_base + pane_name_rel);
        if (pane) {
            CallGuest3(c, g_mod.main_base + kFnSetPaneText, pane, str_ptr, 0);
        }
    };

    set_pane_int(kStrTNum, total);
    set_pane_int(kStrTMaxNum, kMaxUiStack);
}

void Hook_AddItemList(Ctx* c, void*) {
    const uint64_t menu = c->x[0];
    g_mod.in_add_item_list = true;
    g_mod.seen_group_keys.clear();
    c->x[0] = CallGuest1(c, g_mod.main_base + kFnTransporterAddItemListOrig, menu);
    g_mod.seen_group_keys.clear();
    g_mod.in_add_item_list = false;
}

void Hook_ConvoyLambda(Ctx* c, void*) {
    const uint64_t closure = c->x[0];
    const uint64_t slot_idx_ptr = c->x[1];

    if (g_mod.in_add_item_list && slot_idx_ptr != 0) {
        int32_t slot_idx = -1;
        TransporterInfo tp{};
        PackedSlot12 s{};
        BatchKind kind = BatchKind::Manual;
        uint64_t key = 0;
        if (ReadGuest(slot_idx_ptr, slot_idx) &&
            GetTransporterInfo(tp) &&
            ReadTransporterSlot(tp, slot_idx, s) &&
            ClassifyConvoyGroupKey(s, kind, key)) {
            if (!g_mod.seen_group_keys.insert(key).second) {
                return;  // Duplicate non-weapon row already added in this AddItemList pass
            }
        }
    }

    CallGuest2(c, g_mod.main_base + kFnTransporterConvoyLambdaOrig, closure, slot_idx_ptr);
}

void Hook_TransporterOnBuild(Ctx* c, void*) {
    const uint64_t item = c->x[0];
    CallGuest1(c, g_mod.main_base + kFnEquipTransporterOnBuildOrig, item);

    uint64_t owner_unit = 0;
    if (!ReadGuest(item + 88, owner_unit) || owner_unit != 0) {
        return;  // Only group Convoy rows ([item + 88] == nullptr)
    }

    int32_t slot_idx = -1;
    if (!ReadGuest(item + 40, slot_idx)) return;

    TransporterInfo tp{};
    PackedSlot12 s{};
    BatchKind kind = BatchKind::Manual;
    uint64_t key = 0;
    ItemMeta meta{};
    if (!GetTransporterInfo(tp) || !ReadTransporterSlot(tp, slot_idx, s)) return;
    if (!ClassifyConvoyGroupKey(s, kind, key, &meta)) return;

    const int32_t raw_total = CountConvoyGroupTotal(tp, kind, key);
    ApplyGroupedStackUiBadge(c, item, meta, raw_total);
}

void Hook_ShopSellAddItemList(Ctx* c, void*) {
    const uint64_t menu = c->x[0];
    uint64_t unit_ptr = 0;
    ReadGuest(menu + 1064, unit_ptr);
    g_mod.in_sell_add_item_list = (unit_ptr == 0);
    g_mod.sell_seen_keys.clear();
    c->x[0] = CallGuest1(c, g_mod.main_base + kFnShopSellAddItemListOrig, menu);
    g_mod.sell_seen_keys.clear();
    g_mod.in_sell_add_item_list = false;
}

void Hook_ShopSellConvoyLambda(Ctx* c, void*) {
    const uint64_t closure = c->x[0];
    const uint64_t slot_idx_ptr = c->x[1];

    if (g_mod.in_sell_add_item_list && slot_idx_ptr != 0) {
        int32_t slot_idx = -1;
        TransporterInfo tp{};
        PackedSlot12 s{};
        BatchKind kind = BatchKind::Manual;
        uint64_t key = 0;
        if (ReadGuest(slot_idx_ptr, slot_idx) &&
            GetTransporterInfo(tp) &&
            ReadTransporterSlot(tp, slot_idx, s) &&
            ClassifyConvoyGroupKey(s, kind, key)) {
            if (!g_mod.sell_seen_keys.insert(key).second) {
                return;  // Duplicate non-weapon Convoy item in Shop Sell tab
            }
        }
    }

    CallGuest2(c, g_mod.main_base + kFnShopSellConvoyLambdaOrig, closure, slot_idx_ptr);
}

void Hook_ShopSellOnBuild(Ctx* c, void*) {
    const uint64_t item = c->x[0];
    CallGuest1(c, g_mod.main_base + kFnShopSellOnBuildOrig, item);

    uint64_t owner_unit = 0;
    if (!ReadGuest(item + 104, owner_unit) || owner_unit != 0) {
        return;  // Individual unit inventory tabs remain 100% vanilla
    }

    int32_t slot_idx = -1;
    if (!ReadGuest(item + 40, slot_idx)) return;

    TransporterInfo tp{};
    PackedSlot12 s{};
    BatchKind kind = BatchKind::Manual;
    uint64_t key = 0;
    ItemMeta meta{};
    if (!GetTransporterInfo(tp) || !ReadTransporterSlot(tp, slot_idx, s)) return;
    if (!ClassifyConvoyGroupKey(s, kind, key, &meta)) return;

    const int32_t raw_total = CountConvoyGroupTotal(tp, kind, key);
    ApplyGroupedStackUiBadge(c, item, meta, raw_total);
}

void WriteInlineFunc(uint64_t addr, uint64_t vt, uint64_t capture0);
uint64_t StorePendingContext(PendingDialogContext ctx);

bool OpenBatchChangeNumDialog(Ctx* c,
                              uint64_t proc,
                              int32_t max_val,
                              uint64_t prompt_guest_addr,
                              PendingDialogContext ctx) {
    if (!proc || max_val <= 1 || !EnsureGuestScratch(c)) return false;

    g_mod.active_batch = {};
    WriteGuest(g_mod.scratch_addr + kScratchVString, prompt_guest_addr);
    const uint64_t dlg = CallGuest2(c, g_mod.main_base + kFnChangeNumDialogCreateBindBase,
                                    proc, g_mod.scratch_addr + kScratchVString);
    if (!dlg) return false;
    WriteGuest(dlg + 1492, int32_t{1});

    const uint64_t no_vt = g_mod.main_base + kVtItemUseDialogNo;
    WriteInlineFunc(g_mod.scratch_addr + kScratchTempFunc1, g_mod.main_base + kVtChangeNumDecide, dlg);
    WriteInlineFunc(g_mod.scratch_addr + kScratchTempFunc2, no_vt, 0);

    const uint64_t num_item = GuestAlloc(c, 0x130);
    if (!num_item) return false;

    CallGuest4(c, g_mod.main_base + kFnDialogMenuItemCtor,
               num_item, g_mod.main_base + kStrEmpty,
               g_mod.scratch_addr + kScratchTempFunc1,
               g_mod.scratch_addr + kScratchTempFunc2);

    WriteGuest(num_item, g_mod.main_base + kVtChangeNumMenuItem);
    WriteGuest(num_item + 192, int32_t{1});
    WriteGuest(num_item + 196, max_val);
    WriteZero(num_item + 200, 32);
    WriteGuest(num_item + 272, uint64_t{0});
    WriteGuest(num_item + 288, int32_t{1});
    WriteGuest(num_item + 82, static_cast<uint8_t>(max_val != 1 ? 1 : 0));
    const uint64_t can_sel_num = CallGuest1(c, g_mod.main_base + kFnChangeNumMenuItemCanSelect, num_item);
    WriteGuest(num_item + 80, static_cast<uint8_t>(can_sel_num & 1u));
    CallGuest2(c, g_mod.main_base + kFnMenuAddItem, dlg, num_item);

    ctx.dlg_ptr = dlg;
    const uint64_t token = StorePendingContext(ctx);

    WriteInlineFunc(g_mod.scratch_addr + kScratchTempFunc1, g_mod.scratch_addr + kScratchModYesVt, token);
    const uint64_t yes_item = GuestAlloc(c, 0xc0);
    if (yes_item) {
        CallGuest4(c, g_mod.main_base + kFnDialogMenuItemCtor,
                   yes_item, g_mod.main_base + kStrYes,
                   g_mod.scratch_addr + kScratchTempFunc1,
                   g_mod.scratch_addr + kScratchTempFunc2);
        CallGuest2(c, g_mod.main_base + kFnMenuAddItem, dlg, yes_item);
    }

    const uint64_t no_item = GuestAlloc(c, 0xc0);
    if (no_item) {
        CallGuest4(c, g_mod.main_base + kFnDialogMenuItemCtor,
                   no_item, g_mod.main_base + kStrNo,
                   g_mod.scratch_addr + kScratchTempFunc2,
                   g_mod.scratch_addr + kScratchTempFunc2);
        CallGuest2(c, g_mod.main_base + kFnMenuAddItem, dlg, no_item);
    }
    return true;
}

void Hook_ShopSellACall(Ctx* c, void*) {
    const uint64_t self = c->x[0];
    const uint64_t arg1 = c->x[1];
    if (self < 96 || !EnsureGuestScratch(c)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    const uint64_t item = self - 96;
    uint64_t owner_menu = 0;
    uint64_t owner_unit = 0;
    int32_t slot_idx = -1;
    if (!ReadGuest(item + 8, owner_menu) || !owner_menu ||
        !ReadGuest(item + 104, owner_unit) || owner_unit != 0 ||
        !ReadGuest(item + 40, slot_idx) || slot_idx < 0) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    if ((CallGuest1(c, g_mod.main_base + kFnShopSellIsEnable, item) & 1u) == 0) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    TransporterInfo tp{};
    PackedSlot12 s{};
    BatchKind group_kind = BatchKind::Manual;
    uint64_t group_key = 0;
    ItemMeta meta{};
    if (!GetTransporterInfo(tp) || !ReadTransporterSlot(tp, slot_idx, s) ||
        !ClassifyConvoyGroupKey(s, group_kind, group_key, &meta)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    const uint32_t unit_price = ComputeProratedUnitSellPrice(meta.base_price, meta.uses, UnitItemUsedCount(s.item_raw));
    const int32_t available = CountConvoyGroupTotal(tp, group_kind, group_key);
    const int32_t max_sell = std::clamp(available, 0, kMaxUiStack);
    if (unit_price == 0 || max_sell <= 1) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    PendingDialogContext ctx{};
    ctx.kind = BatchKind::ShopSell;
    ctx.parent_proc = owner_menu;
    ctx.owner_item = item;
    ctx.slot_idx = slot_idx;
    ctx.canonical_key = group_key;
    ctx.sell_unit_price = unit_price;
    ctx.sell_group_kind = group_kind;

    if (!OpenBatchChangeNumDialog(c, owner_menu, max_sell, g_mod.main_base + kStrSellConfirmMsg, ctx)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + kFnShopSellACallOrig, self, arg1);
        return;
    }

    c->x[0] = 12;
}

void WriteInlineFunc(uint64_t addr, uint64_t vt, uint64_t capture0) {
    WriteZero(addr, 48);
    WriteGuest(addr + 0, vt);
    WriteGuest(addr + 8, capture0);
    WriteGuest(addr + 32, addr);
}

void HandleItemUse(Ctx* c, bool from_transporter, uint64_t rel_orig_fn) {
    const uint64_t closure = c->x[0];
    const uint64_t btn_ptr_ptr = c->x[1];

    if (!EnsureGuestScratch(c)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    uint64_t owner_item = 0;
    uint64_t btn = 0;
    if (!ReadGuest(closure + 8, owner_item) || !owner_item ||
        !ReadGuest(btn_ptr_ptr, btn) || !btn) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    // Replicate CanUse check via btn->vt[58] (+464) before forwarding or opening dialog.
    uint64_t btn_vt = 0;
    uint64_t can_sel_fn = 0;
    if (!ReadGuest(btn, btn_vt) || !ReadGuest(btn_vt + 464, can_sel_fn)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }
    if ((CallGuest1(c, can_sel_fn, btn) & 1u) == 0) {
        c->x[0] = 1;
        return;
    }

    uint64_t proc = 0;
    if (!ReadGuest(btn + 8, proc) || !proc) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }
    uint64_t outer_proc = 0;
    if (ReadGuest(proc + 152, outer_proc) && outer_proc != 0) {
        proc = outer_proc;
    }

    uint64_t owner_unit = 0;
    uint64_t target_unit = 0;
    int32_t slot_idx = -1;
    ReadGuest(owner_item + 88, owner_unit);
    if (from_transporter) {
        ReadGuest(owner_item + 104, target_unit);
    } else {
        target_unit = owner_unit;
    }
    ReadGuest(owner_item + 40, slot_idx);

    uint64_t item_addr = 0;
    uint64_t item_raw = 0;
    ItemMeta meta{};
    if (!LookupUnitItemAddress(owner_unit, slot_idx, item_addr, item_raw) ||
        UnitItemUsedCount(item_raw) != 0 ||
        !ReadItemMeta(UnitItemId(item_raw), meta)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    BatchKind batch_kind = BatchKind::Manual;
    uint64_t group_key = 0;
    int32_t max_usable = 1;

    if (IsProficiencyManual(meta)) {
        if (!target_unit) {
            c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
            return;
        }
        const int32_t mtype = TargetToMasteryType(meta.target);
        if (mtype < 0 || mtype >= kNumMasteryTypes) {
            c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
            return;
        }
        if ((CallGuest2(c, g_mod.main_base + kFnUnitItemCanUse, item_addr, target_unit) & 1u) == 0 ||
            UnitHasBanSkillForMastery(c, target_unit, mtype)) {
            c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
            return;
        }

        group_key = CanonicalItemKey(item_raw);
        int32_t available = 0;
        if (owner_unit == 0) {
            TransporterInfo tp{};
            if (GetTransporterInfo(tp)) {
                available = CountIdenticalInTransporter(tp, group_key);
            }
        } else {
            available = CountIdenticalInUnit(owner_unit, group_key);
        }

        uint16_t cur_exp_u16 = 0;
        ReadGuest(target_unit + kUnitMasteryExpOffset + static_cast<uint64_t>(mtype) * sizeof(uint16_t), cur_exp_u16);
        const int32_t cap_exp = ReadMasteryCapExp();
        const int32_t eff_power = EffectiveManualPower(meta.power, item_raw);
        max_usable = ComputeMaxUsable(static_cast<int32_t>(cur_exp_u16), cap_exp, eff_power, available);
    } else if (IsRandomRewardContainer(meta)) {
        if (!IsValidContainerInstance(item_raw) ||
            (CallGuest2(c, g_mod.main_base + kFnUnitItemCanUse, item_addr, target_unit) & 1u) == 0) {
            c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
            return;
        }
        batch_kind = BatchKind::Container;
        group_key = ContainerGroupKey(item_raw);
        ContainerOpenPlan plan{};
        if (BuildContainerOpenPlan(c, owner_unit, slot_idx, group_key, kMaxUiStack, plan)) {
            max_usable = static_cast<int32_t>(plan.entries.size());
        }
    } else {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    if (max_usable <= 1) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    // Build native ChangeNumDialog with min=1, max=max_usable, initial=1.
    PendingDialogContext ctx{};
    ctx.kind = batch_kind;
    ctx.parent_proc = proc;
    ctx.owner_item = owner_item;
    ctx.owner_unit = owner_unit;
    ctx.target_unit = target_unit;
    ctx.on_complete_vt = g_mod.main_base + (from_transporter ? kVtEquipTransporterOnComplete
                                                             : kVtEquipUnitItemOnComplete);
    ctx.slot_idx = slot_idx;
    ctx.canonical_key = group_key;
    if (!OpenBatchChangeNumDialog(c, proc, max_usable, g_mod.main_base + kStrConfirmMsg, ctx)) {
        c->x[0] = CallGuest2(c, g_mod.main_base + rel_orig_fn, closure, btn_ptr_ptr);
        return;
    }

    c->x[0] = 12;  // Dialog close/transition return code matching 0x1603a98 / 0x1600008
}

void Hook_TransporterUse(Ctx* c, void*) {
    HandleItemUse(c, true, kFnEquipTransporterUseOrig);
}

void Hook_UnitItemUse(Ctx* c, void*) {
    HandleItemUse(c, false, kFnEquipUnitItemUseOrig);
}

void Hook_ModYesCloneHeap(Ctx* c, void*) {
    const uint64_t src = c->x[0];
    const uint64_t dst = GuestAlloc(c, 16);
    if (dst) {
        uint64_t w0 = 0, w1 = 0;
        ReadGuest(src + 0, w0);
        ReadGuest(src + 8, w1);
        WriteGuest(dst + 0, w0);
        WriteGuest(dst + 8, w1);
    }
    c->x[0] = dst;
}

void Hook_ModYesCloneInline(Ctx* c, void*) {
    const uint64_t src = c->x[0];
    const uint64_t dst = c->x[1];
    if (dst) {
        uint64_t w0 = 0, w1 = 0;
        ReadGuest(src + 0, w0);
        ReadGuest(src + 8, w1);
        WriteGuest(dst + 0, w0);
        WriteGuest(dst + 8, w1);
    }
}

void Hook_ModYesInvoke(Ctx* c, void*) {
    const uint64_t self = c->x[0];
    uint64_t token = 0;
    ReadGuest(self + 8, token);

    PendingDialogContext ctx{};
    if (!TakePendingContext(token, ctx) || !Mapped(ctx.dlg_ptr, 1504)) {
        c->x[0] = 5;
        return;
    }

    int32_t chosen = 1;
    ReadGuest(ctx.dlg_ptr + 1492, chosen);

    if (ctx.kind == BatchKind::ShopSell) {
        const uint64_t item = ctx.owner_item;
        TransporterInfo tp{};
        PackedSlot12 s{};
        ItemMeta meta{};
        if (chosen >= 1 && item != 0 && GetTransporterInfo(tp) &&
            ReadTransporterSlot(tp, ctx.slot_idx, s) &&
            s.count == 1 && s.item_raw != 0 &&
            ReadItemMeta(UnitItemId(s.item_raw), meta) &&
            !IsWeaponKind(meta.kind)) {
            const uint32_t unit_price = ComputeProratedUnitSellPrice(
                meta.base_price, meta.uses, UnitItemUsedCount(s.item_raw));
            const int32_t req = std::clamp(chosen, 1, kMaxUiStack);
            if (unit_price > 0) {
                std::vector<Slot12View> views(static_cast<size_t>(tp.non_stackable_slots));
                for (int32_t i = 0; i < tp.non_stackable_slots; ++i) {
                    PackedSlot12 slot{};
                    ReadTransporterSlot(tp, i, slot);
                    views[static_cast<size_t>(i)] = {slot.slot_index, slot.count, slot.item_raw};
                }
                std::vector<int32_t> picked;
                auto match_key = [&](uint64_t raw) -> uint64_t {
                    switch (ctx.sell_group_kind) {
                    case BatchKind::Manual:
                        return UnitItemUsedCount(raw) == 0 ? CanonicalItemKey(raw) : 0ULL;
                    case BatchKind::Container:
                        return (UnitItemUsedCount(raw) == 0 && IsValidContainerInstance(raw))
                                   ? ContainerGroupKey(raw)
                                   : 0ULL;
                    case BatchKind::GenericNonWeapon:
                        return raw;
                    default:
                        return 0ULL;
                    }
                };
                SelectMatchingNonStackConvoySlots(
                    views.data(), tp.non_stackable_slots, ctx.slot_idx,
                    ctx.canonical_key, req, match_key, picked);
                int32_t removed = 0;
                for (int32_t idx : picked) {
                    const uint64_t slot_addr = tp.begin + static_cast<uint64_t>(idx) * sizeof(PackedSlot12);
                    PackedSlot12 cur{};
                    if (ReadGuest(slot_addr, cur) && cur.count == 1 && match_key(cur.item_raw) == ctx.canonical_key) {
                        WriteGuest(slot_addr + 2, uint16_t{0});
                        WriteGuest(slot_addr + 4, uint64_t{0});
                        ++removed;
                    }
                }
                if (removed > 0) {
                    uint64_t sold_flag_ptr = 0;
                    if (ReadGuest(g_mod.main_base + kAddrShopSoldFlagPtr, sold_flag_ptr) && sold_flag_ptr != 0) {
                        WriteGuest(sold_flag_ptr, uint8_t{1});
                    }
                    uint64_t user_data = 0;
                    if (ReadGuest(g_mod.main_base + kAddrUserDataPtrPtr, user_data) && user_data) {
                        uint32_t cur_gold = 0;
                        ReadGuest(user_data + 72, cur_gold);
                        const uint32_t next_gold = ComputeMultiSellGold(cur_gold, unit_price, removed);
                        WriteGuest(user_data + 72, next_gold);
                    }
                    CallGuest1(c, g_mod.main_base + kFnTransporterRebuildMap, tp.ptr);
                    CallGuest1(c, g_mod.main_base + kFnShopSellRefresh, item + 96);
                }
            }
        }
        c->x[0] = 2;
        return;
    }

    g_mod.active_batch = {};
    uint64_t item_addr = 0;
    uint64_t item_raw = 0;
    ItemMeta meta{};
    if (chosen >= 2 &&
        LookupUnitItemAddress(ctx.owner_unit, ctx.slot_idx, item_addr, item_raw) &&
        UnitItemUsedCount(item_raw) == 0 &&
        ReadItemMeta(UnitItemId(item_raw), meta)) {
        if (ctx.kind == BatchKind::Manual &&
            ctx.target_unit != 0 &&
            CanonicalItemKey(item_raw) == ctx.canonical_key &&
            IsProficiencyManual(meta)) {
            const int32_t mtype = TargetToMasteryType(meta.target);
            if (mtype >= 0 && mtype < kNumMasteryTypes) {
                int32_t available = 0;
                if (ctx.owner_unit == 0) {
                    TransporterInfo tp{};
                    if (GetTransporterInfo(tp)) {
                        available = CountIdenticalInTransporter(tp, ctx.canonical_key);
                    }
                } else {
                    available = CountIdenticalInUnit(ctx.owner_unit, ctx.canonical_key);
                }
                uint16_t cur_exp_u16 = 0;
                ReadGuest(ctx.target_unit + kUnitMasteryExpOffset + static_cast<uint64_t>(mtype) * sizeof(uint16_t),
                          cur_exp_u16);
                const int32_t eff_power = EffectiveManualPower(meta.power, item_raw);
                const int32_t live_max = ComputeMaxUsable(static_cast<int32_t>(cur_exp_u16),
                                                          ReadMasteryCapExp(), eff_power, available);
                const int32_t req = std::clamp(chosen, 1, std::max<int32_t>(1, live_max));
                if (req >= 2 && live_max >= 2) {
                    ActiveBatchState b{};
                    b.active = true;
                    b.kind = BatchKind::Manual;
                    b.owner_unit = ctx.owner_unit;
                    b.target_unit = ctx.target_unit;
                    b.primary_slot = ctx.slot_idx;
                    b.canonical_key = ctx.canonical_key;
                    b.requested_count = req;
                    b.actual_consume_count = req;
                    b.mtype = mtype;
                    b.eff_power = eff_power;
                    g_mod.active_batch = std::move(b);
                }
            }
        } else if (ctx.kind == BatchKind::Container &&
                   IsRandomRewardContainer(meta) &&
                   IsValidContainerInstance(item_raw) &&
                   ContainerGroupKey(item_raw) == ctx.canonical_key &&
                   (CallGuest2(c, g_mod.main_base + kFnUnitItemCanUse, item_addr, ctx.target_unit) & 1u) != 0) {
            const int32_t req = std::clamp(chosen, 1, kMaxUiStack);
            ContainerOpenPlan plan{};
            if (req >= 2 &&
                BuildContainerOpenPlan(c, ctx.owner_unit, ctx.slot_idx, ctx.canonical_key, req, plan) &&
                plan.entries.size() >= 2) {
                ActiveBatchState b{};
                b.active = true;
                b.kind = BatchKind::Container;
                b.owner_unit = ctx.owner_unit;
                b.target_unit = ctx.target_unit;
                b.primary_slot = ctx.slot_idx;
                b.canonical_key = ctx.canonical_key;
                b.requested_count = req;
                b.actual_consume_count = static_cast<int32_t>(plan.entries.size());
                b.consumed = false;
                b.use_direct_gain_seq = plan.use_direct_gain_seq;
                b.container_opens = std::move(plan.entries);
                g_mod.active_batch = std::move(b);
            }
        }
    }

    const uint64_t yes_cls = g_mod.scratch_addr + kScratchYesClosure;
    WriteZero(yes_cls, 96);
    WriteGuest(yes_cls + 0, g_mod.main_base + kVtItemUseDialogYes);
    WriteGuest(yes_cls + 16, ctx.parent_proc);
    WriteGuest(yes_cls + 24, ctx.owner_unit);
    WriteGuest(yes_cls + 32, static_cast<uint32_t>(ctx.slot_idx));
    WriteGuest(yes_cls + 40, ctx.target_unit);
    WriteInlineFunc(yes_cls + 48, ctx.on_complete_vt, ctx.owner_item);

    c->x[0] = CallGuest2(c, g_mod.main_base + kFnItemUseDialogYesInvoke, yes_cls, 0);
}

void Hook_ProcUseItemLaunch(Ctx* c, void*) {
    const uint64_t closure = c->x[0];
    const uint64_t proc_arg = c->x[1];
    EnsureProcDescPatched();
    CallGuest2(c, g_mod.main_base + kFnProcUseItemLaunchOrig, closure, proc_arg);
}

void Hook_Apply(Ctx* c, void*) {
    const uint64_t proc = c->x[0];
    ActiveBatchState& b = g_mod.active_batch;
    if (!b.active) {
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }

    uint64_t proc_owner = 0;
    int32_t proc_slot = -1;
    uint64_t proc_target = 0;
    ReadGuest(proc + kProcOwnerUnitOffset, proc_owner);
    ReadGuest(proc + kProcSlotIndexOffset, proc_slot);
    ReadGuest(proc + kProcTargetUnitOffset, proc_target);

    uint64_t item_addr = 0;
    uint64_t item_raw = 0;
    ItemMeta meta{};
    if (b.kind == BatchKind::Container) {
        ContainerOpenPlan plan{};
        if (proc_owner != b.owner_unit || proc_target != b.target_unit || proc_slot != b.primary_slot ||
            !LookupUnitItemAddress(proc_owner, proc_slot, item_addr, item_raw) ||
            !IsValidContainerInstance(item_raw) ||
            ContainerGroupKey(item_raw) != b.canonical_key ||
            !ReadItemMeta(UnitItemId(item_raw), meta) || !IsRandomRewardContainer(meta) ||
            (CallGuest2(c, g_mod.main_base + kFnUnitItemCanUse, item_addr, proc_target) & 1u) == 0 ||
            !BuildContainerOpenPlan(c, proc_owner, proc_slot, b.canonical_key, b.requested_count, plan) ||
            plan.entries.size() < 2) {
            b = {};
            CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
            return;
        }
        b.bound_proc = proc;
        b.consumed = false;
        b.actual_consume_count = static_cast<int32_t>(plan.entries.size());
        b.use_direct_gain_seq = plan.use_direct_gain_seq;
        b.container_opens = std::move(plan.entries);
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }

    if (proc_owner != b.owner_unit || proc_target != b.target_unit || proc_slot != b.primary_slot ||
        !LookupUnitItemAddress(proc_owner, proc_slot, item_addr, item_raw) ||
        CanonicalItemKey(item_raw) != b.canonical_key ||
        !ReadItemMeta(UnitItemId(item_raw), meta) || !IsProficiencyManual(meta) ||
        (CallGuest2(c, g_mod.main_base + kFnUnitItemCanUse, item_addr, proc_target) & 1u) == 0 ||
        UnitHasBanSkillForMastery(c, proc_target, b.mtype)) {
        b = {};
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }

    int32_t live_available = 0;
    if (proc_owner == 0) {
        TransporterInfo tp{};
        if (GetTransporterInfo(tp)) live_available = CountIdenticalInTransporter(tp, b.canonical_key);
    } else {
        live_available = CountIdenticalInUnit(proc_owner, b.canonical_key);
    }
    if (live_available <= 1) {
        b.active = false;
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }

    const int32_t clamped_req = std::min(b.requested_count, live_available);
    const uint8_t mtype_u8 = static_cast<uint8_t>(b.mtype);
    const int64_t total_xp_i64 = static_cast<int64_t>(clamped_req) * static_cast<int64_t>(b.eff_power);
    const int32_t total_xp = static_cast<int32_t>(std::min<int64_t>(total_xp_i64, 1000000));

    uint16_t prev_exp = 0;
    uint8_t old_rank = 0;
    ReadGuest(proc_target + kUnitMasteryExpOffset + static_cast<uint64_t>(b.mtype) * sizeof(uint16_t), prev_exp);
    ReadGuest(proc_target + kUnitMasteryLevelOffset + static_cast<uint64_t>(b.mtype), old_rank);
    WriteGuest(g_mod.scratch_addr + kScratchByteArg, mtype_u8);

    const int32_t actual_gain = static_cast<int32_t>(CallGuest4(
        c, g_mod.main_base + kFnAddMasteryExp,
        proc_target + kUnitMasteryOffset, proc_target,
        g_mod.scratch_addr + kScratchByteArg, static_cast<uint64_t>(total_xp)));

    uint8_t new_rank = old_rank;
    ReadGuest(proc_target + kUnitMasteryLevelOffset + static_cast<uint64_t>(b.mtype), new_rank);

    CallGuest3(c, g_mod.main_base + kFnSetMasteryExp,
               proc_target + kUnitMasteryOffset, g_mod.scratch_addr + kScratchByteArg, prev_exp);

    if (actual_gain <= 0) {
        b.active = false;
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }

    b.actual_consume_count = ComputeConsumeCountForActualGain(clamped_req, actual_gain, b.eff_power);
    if (b.actual_consume_count < 1) {
        b.active = false;
        CallGuest1(c, g_mod.main_base + kFnApplyOrig, proc);
        return;
    }
    b.bound_proc = proc;
    b.requested_count = clamped_req;
    b.old_rank = old_rank;
    b.new_rank = new_rank;

    WriteGuest(proc + kProcGrowUnitOffset, proc_target);
    WriteGuest(proc + kProcGrowExpArrayOffset + static_cast<uint64_t>(b.mtype) * sizeof(int32_t), actual_gain);
    CallGuest4(c, g_mod.main_base + kFnShowTelopGrowMastery,
               proc, proc_target, static_cast<uint64_t>(b.mtype), static_cast<uint64_t>(actual_gain));
}

void FireIntermediateMilestone(Ctx* c, uint64_t unit_ptr, int32_t mtype, uint8_t rank) {
    uint64_t rel_str = 0;
    switch (rank) {
        case 5: rel_str = kStrMilestone5; break;
        case 7: rel_str = kStrMilestone7; break;
        case 9: rel_str = kStrMilestone9; break;
        case 12: rel_str = kStrMilestone12; break;
        default: return;
    }
    const uint64_t str_va = g_mod.main_base + rel_str;
    const uint64_t hash = CallGuest1(c, g_mod.main_base + kFnHashStr, str_va);

    WriteGuest(g_mod.scratch_addr + kScratchAchPair + 0, hash);
    WriteGuest(g_mod.scratch_addr + kScratchAchPair + 8, str_va);
    CallGuest3(c, g_mod.main_base + kFnRecordAchievement,
               g_mod.main_base + kAddrAchievementMgr,
               g_mod.scratch_addr + kScratchAchPair, 1);

    uint64_t person_data = 0;
    if (ReadGuest(unit_ptr + kUnitPersonDataOffset, person_data)) {
        WriteGuest(g_mod.scratch_addr + kScratchPersonPtr, person_data);
        CallGuest3(c, g_mod.main_base + kFnRecordMasteryRank,
                   g_mod.scratch_addr + kScratchPersonPtr,
                   static_cast<uint64_t>(mtype), static_cast<uint64_t>(rank));
    }
}

void Hook_MasteryLearn(Ctx* c, void*) {
    const uint64_t proc = c->x[0];
    const ActiveBatchState& b = g_mod.active_batch;
    if (b.active && b.kind == BatchKind::Manual && b.bound_proc == proc && b.target_unit != 0) {
        uint8_t crossed[4] = {};
        const int32_t count = CrossedIntermediateMilestones(b.old_rank, b.new_rank, crossed);
        for (int32_t i = 0; i < count; ++i) {
            FireIntermediateMilestone(c, b.target_unit, b.mtype, crossed[i]);
        }
    }
    CallGuest1(c, g_mod.main_base + kFnMasteryLearnOrig, proc);
}

void Hook_Consume(Ctx* c, void*) {
    const uint64_t proc = c->x[0];
    if (!g_mod.active_batch.active) {
        CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
        return;
    }

    if (g_mod.active_batch.kind == BatchKind::Container) {
        ActiveBatchState& b = g_mod.active_batch;
        if (b.bound_proc != proc ||
            b.actual_consume_count < 2 ||
            static_cast<int32_t>(b.container_opens.size()) != b.actual_consume_count) {
            g_mod.active_batch = {};
            CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
            return;
        }

        TransporterInfo tp{};
        const bool need_tp = (b.owner_unit == 0);
        if (need_tp && !GetTransporterInfo(tp)) {
            g_mod.active_batch = {};
            CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
            return;
        }

        for (const auto& entry : b.container_opens) {
            uint64_t addr = 0;
            uint64_t live_raw = 0;
            if (!LookupUnitItemAddress(b.owner_unit, entry.slot_idx, addr, live_raw) ||
                live_raw != entry.item_raw) {
                g_mod.active_batch = {};
                CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
                return;
            }
            if (need_tp) {
                PackedSlot12 s{};
                if (!ReadTransporterSlot(tp, entry.slot_idx, s) || s.count != 1) {
                    g_mod.active_batch = {};
                    CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
                    return;
                }
            }
        }

        if (b.owner_unit != 0) {
            std::vector<int32_t> extra_slots;
            extra_slots.reserve(b.container_opens.size() - 1);
            int32_t below_primary = 0;
            for (size_t i = 1; i < b.container_opens.size(); ++i) {
                const int32_t idx = b.container_opens[i].slot_idx;
                extra_slots.push_back(idx);
                if (idx < b.primary_slot) {
                    ++below_primary;
                }
            }
            std::sort(extra_slots.begin(), extra_slots.end(), [](int32_t x, int32_t y) { return x > y; });
            for (int32_t idx : extra_slots) {
                CallGuest2(c, g_mod.main_base + kFnUnitRemoveItem, b.owner_unit, static_cast<uint64_t>(idx));
            }
            WriteGuest(proc + kProcSlotIndexOffset, b.primary_slot - below_primary);
        } else {
            for (size_t i = 1; i < b.container_opens.size(); ++i) {
                const uint64_t slot_addr =
                    tp.begin + static_cast<uint64_t>(b.container_opens[i].slot_idx) * sizeof(PackedSlot12);
                WriteGuest(slot_addr + 2, uint16_t{0});
                WriteGuest(slot_addr + 4, uint64_t{0});
            }
            CallGuest1(c, g_mod.main_base + kFnTransporterRebuildMap, tp.ptr);
        }

        b.consumed = true;
        CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
        return;
    }

    const ActiveBatchState b = std::move(g_mod.active_batch);
    g_mod.active_batch = {};  // Always clear before orig_Consume (and its on_complete callback)

    if (!b.active || b.kind != BatchKind::Manual || b.bound_proc != proc || b.actual_consume_count < 1) {
        CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
        return;
    }

    const int32_t extra_needed = b.actual_consume_count - 1;
    if (extra_needed > 0) {
        if (b.owner_unit != 0) {
            uint64_t slots[kUnitInventoryCap] = {};
            for (int32_t i = 0; i < kUnitInventoryCap; ++i) {
                ReadGuest(b.owner_unit + kUnitItemsOffset + static_cast<uint64_t>(i) * sizeof(uint64_t), slots[i]);
            }
            int32_t extra_indices[kUnitInventoryCap] = {};
            int32_t adj_primary = b.primary_slot;
            const int32_t picked = SelectExtraUnitSlotsDescending(
                slots, b.primary_slot, b.canonical_key, extra_needed, extra_indices, adj_primary);
            for (int32_t i = 0; i < picked; ++i) {
                CallGuest2(c, g_mod.main_base + kFnUnitRemoveItem,
                           b.owner_unit, static_cast<uint64_t>(extra_indices[i]));
            }
            WriteGuest(proc + kProcSlotIndexOffset, adj_primary);
        } else {
            TransporterInfo tp{};
            if (GetTransporterInfo(tp)) {
                std::vector<Slot12View> views(static_cast<size_t>(tp.slot_count));
                for (int32_t i = 0; i < tp.slot_count; ++i) {
                    PackedSlot12 s{};
                    ReadTransporterSlot(tp, i, s);
                    views[static_cast<size_t>(i)] = {s.slot_index, s.count, s.item_raw};
                }
                std::vector<int32_t> extra_indices;
                const int32_t picked = SelectExtraConvoySlots(
                    views.data(), tp.slot_count, b.primary_slot, b.canonical_key, extra_needed, extra_indices);
                for (int32_t idx : extra_indices) {
                    const uint64_t slot_addr = tp.begin + static_cast<uint64_t>(idx) * sizeof(PackedSlot12);
                    WriteGuest(slot_addr + 2, uint16_t{0});
                    WriteGuest(slot_addr + 4, uint64_t{0});
                }
                if (picked > 0) {
                    CallGuest1(c, g_mod.main_base + kFnTransporterRebuildMap, tp.ptr);
                }
            }
        }
    }

    CallGuest1(c, g_mod.main_base + kFnConsumeOrig, proc);
}

void Hook_CrateReward(Ctx* c, void*) {
    const uint64_t proc = c->x[0];
    if (!g_mod.active_batch.active || g_mod.active_batch.kind != BatchKind::Container) {
        CallGuest1(c, g_mod.main_base + kFnProcEntry5CrateReward, proc);
        return;
    }

    const ActiveBatchState b = std::move(g_mod.active_batch);
    g_mod.active_batch = {};

    if (b.bound_proc != proc || !b.consumed || b.container_opens.size() < 2 || !EnsureGuestScratch(c)) {
        CallGuest1(c, g_mod.main_base + kFnProcEntry5CrateReward, proc);
        return;
    }

    uint64_t proc_owner = 0;
    ReadGuest(proc + kProcOwnerUnitOffset, proc_owner);

    const uint64_t vec_addr = g_mod.scratch_addr + kScratchRewardVec;
    const uint64_t param_addr = g_mod.scratch_addr + kScratchGainParam;
    const uint64_t item_addr = g_mod.scratch_addr + kScratchRewardItem;

    WriteZero(vec_addr, 24);
    for (const auto& entry : b.container_opens) {
        WriteGuest(item_addr, uint64_t{0x0000000100000000ULL | static_cast<uint64_t>(entry.reward_id)});
        CallGuest2(c, g_mod.main_base + kFnGainVecPushItem, vec_addr, item_addr);
    }

    WriteZero(param_addr, 32);
    WriteGuest(param_addr, proc_owner);

    if (b.use_direct_gain_seq) {
        CallGuest4(c, g_mod.main_base + kFnProcGainItemSeqCreateBind, proc, vec_addr, param_addr, 0);
    } else {
        CallGuest3(c, g_mod.main_base + kFnItemSeqGainBind, proc, vec_addr, param_addr);
    }

    uint64_t vec_begin = 0;
    if (ReadGuest(vec_addr, vec_begin) && vec_begin != 0) {
        GuestFree(c, vec_begin);
    }
    WriteZero(vec_addr, 24);
}

bool RegisterThunksAndHookVtables() {
    struct ThunkSpec {
        NxModFunctionFn fn;
        uint64_t* out;
    };
    const ThunkSpec specs[] = {
        {Hook_AddItemList, &g_mod.thunk_add_item_list},
        {Hook_ConvoyLambda, &g_mod.thunk_convoy_lambda},
        {Hook_TransporterOnBuild, &g_mod.thunk_transporter_on_build},
        {Hook_TransporterUse, &g_mod.thunk_transporter_use},
        {Hook_UnitItemUse, &g_mod.thunk_unit_item_use},
        {Hook_ProcUseItemLaunch, &g_mod.thunk_proc_launch},
        {Hook_Apply, &g_mod.thunk_apply},
        {Hook_MasteryLearn, &g_mod.thunk_mastery_learn},
        {Hook_Consume, &g_mod.thunk_consume},
        {Hook_CrateReward, &g_mod.thunk_crate_reward},
        {Hook_ModYesCloneHeap, &g_mod.thunk_mod_yes_clone_heap},
        {Hook_ModYesCloneInline, &g_mod.thunk_mod_yes_clone_inline},
        {Hook_ModYesInvoke, &g_mod.thunk_mod_yes_invoke},
        {Hook_ShopSellAddItemList, &g_mod.thunk_sell_add_item_list},
        {Hook_ShopSellConvoyLambda, &g_mod.thunk_sell_convoy_lambda},
        {Hook_ShopSellOnBuild, &g_mod.thunk_sell_on_build},
        {Hook_ShopSellACall, &g_mod.thunk_sell_acall},
    };
    for (const auto& s : specs) {
        *s.out = g_mod.api->make_function(s.fn, nullptr);
        if (*s.out == 0) {
            Log(0, "make_function failed while registering thunks; declining cleanly.");
            return false;
        }
    }

    struct VtablePatch {
        uint64_t rel_vt;
        size_t slot;
        uint64_t rel_expected;
        uint64_t thunk;
    };
    const VtablePatch patches[] = {
        {kVtTransporterPoolMenu, kSlotTransporterAddItemList, kFnTransporterAddItemListOrig, g_mod.thunk_add_item_list},
        {kVtTransporterConvoyLambda, kSlotConvoyLambdaInvoke, kFnTransporterConvoyLambdaOrig, g_mod.thunk_convoy_lambda},
        {kVtEquipTransporter, kSlotEquipTransporterOnBuild, kFnEquipTransporterOnBuildOrig, g_mod.thunk_transporter_on_build},
        {kVtEquipTransporterUse, kSlotEquipTransporterUse, kFnEquipTransporterUseOrig, g_mod.thunk_transporter_use},
        {kVtEquipUnitItemUse, kSlotEquipUnitItemUse, kFnEquipUnitItemUseOrig, g_mod.thunk_unit_item_use},
        {kVtProcUseItemLaunch, kSlotProcUseItemLaunch, kFnProcUseItemLaunchOrig, g_mod.thunk_proc_launch},
        {kVtProcItemSellMenu, kSlotShopSellAddItemList, kFnShopSellAddItemListOrig, g_mod.thunk_sell_add_item_list},
        {kVtSellConvoyLambda, kSlotShopSellConvoyLambda, kFnShopSellConvoyLambdaOrig, g_mod.thunk_sell_convoy_lambda},
        {kVtShopMenuItemSellPrimary, kSlotShopSellOnBuild, kFnShopSellOnBuildOrig, g_mod.thunk_sell_on_build},
        {kVtShopMenuItemSellSecondary, kSlotShopSellACall, kFnShopSellACallOrig, g_mod.thunk_sell_acall},
    };

    for (const auto& p : patches) {
        const uint64_t slot_addr = g_mod.main_base + p.rel_vt + p.slot * sizeof(uint64_t);
        if (!g_mod.api->make_writable(slot_addr, sizeof(uint64_t))) {
            Log(0, "make_writable failed on UI vtable; declining cleanly.");
            return false;
        }
    }

    for (const auto& p : patches) {
        const uint64_t slot_addr = g_mod.main_base + p.rel_vt + p.slot * sizeof(uint64_t);
        uint64_t current = 0;
        if (!ReadGuest(slot_addr, current) || current != g_mod.main_base + p.rel_expected) {
            Log(1, "Vtable slot changed unexpectedly before patching; declining cleanly.");
            return false;
        }
        WriteGuest(slot_addr, p.thunk);
    }

    return true;
}

}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    if (!api ||
        api->version < 2 ||
        api->size < offsetof(NxModApi, make_writable) + sizeof(api->make_writable) ||
        !api->game_id ||
        std::strcmp(api->game_id, "fefw") != 0 ||
        api->main_base == 0 ||
        !api->call_guest ||
        !api->is_mapped ||
        !api->is_function ||
        !api->make_function ||
        !api->make_writable) {
        if (api && api->log) {
            api->log(api, 1, "Please, No More Clicking! requires EmblemWeave Native Mod API v2+ for fefw.");
        }
        return 1;
    }

    g_mod = ModState{};
    g_mod.api = api;
    g_mod.main_base = api->main_base;

    if (!ValidateBuild()) {
        g_mod = ModState{};
        return 1;
    }

    if (!RegisterThunksAndHookVtables()) {
        g_mod = ModState{};
        return 1;
    }

    Log(2, "Please, No More Clicking! v2.0.0 initialized (non-weapon Convoy & Shop Sell virtual stacking + batch manual/reward use; weapons & unit bags strictly unstacked).");
    return 0;
}
