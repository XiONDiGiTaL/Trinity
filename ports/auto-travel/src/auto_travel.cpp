/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif
#include <nxrt/mod_api.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#include "auto_travel_logic.h"

namespace {

/* Verified for Fire Emblem: Fortune's Weave Update 131072
 * (@nsobid DB93B0125F4850601D61C3EDDE012F8EB2ECFE77) */
constexpr uint64_t kFnProcGmapPhaseSeqCreate = 0x14f4b30;
constexpr uint64_t kFnFreeCursorTick         = 0x14f76c0;
constexpr uint64_t kFnArrivalEventTick       = 0x14f8240;
constexpr uint64_t kFnDangerHandler          = 0x14f8700;
constexpr uint64_t kFnOpenSpotMenu           = 0x14f88c0;
constexpr uint64_t kFnSpotStoryEventTick     = 0x14f8be0;
constexpr uint64_t kFnPostMoveTurnEndCheck   = 0x14f8ec0;
constexpr uint64_t kFnTalkEventHandler       = 0x14f91c0;
constexpr uint64_t kFnSelectRouteTick        = 0x157e5e0;
constexpr uint64_t kFnMoveTick               = 0x157a2e0;
constexpr uint64_t kFnCreateYesNoDialog      = 0x0878e20;
constexpr uint64_t kFnBasicDialogOpen        = 0x167bac0;
constexpr uint64_t kFnVectorAssignSpotPtr    = 0x088ff90;
constexpr uint64_t kFnCursorUpdate           = 0x1341620;
constexpr uint64_t kFnSpotGetKind            = 0x134d8a0;
constexpr uint64_t kFnSpotCanPassGate        = 0x134fe70;
constexpr uint64_t kFnSpotNeedsConfirm       = 0x13523e0;
constexpr uint64_t kFnGetActiveTroop         = 0x136d280;
constexpr uint64_t kFnSetActiveTroopId       = 0x136db30;
constexpr uint64_t kFnPlayMoveDecideSfx      = 0x15630d0;
constexpr uint64_t kFnCheckSpotStoryEvent    = 0x0af6ac0;
constexpr uint64_t kFnCheckSpotTalkEvent     = 0x0af7080;
constexpr uint64_t kFnHashString             = 0x07ac700;
constexpr uint64_t kFnLookupConst            = 0x065cd00;
constexpr uint64_t kFnGetConfigKeyById       = 0x0827ac0;

/* Read-only vtable & string sanity targets */
constexpr uint64_t kVtProcGmapPhaseSeq       = 0x2083a48;
constexpr uint64_t kVtProcGmapSelectMove     = 0x2089ac8;
constexpr uint64_t kVtProcGmapMove           = 0x2089840;
constexpr uint64_t kStrGmapGateDisabled      = 0x1aeebde; /* "Gmap_関機能無効" */
constexpr uint64_t kStrGmapBaseMove          = 0x1af69dc; /* "Gmap_基本移動力" */
constexpr uint64_t kStrMultiCorpsCount       = 0x1b176da; /* "部隊編成_部隊数" */

/* BSS singletons */
constexpr uint64_t kBssTroopMgr              = 0x2209728;
constexpr uint64_t kBssSpotMgr               = 0x2209740;
constexpr uint64_t kBssGmapConstHolder       = 0x220ab10;
constexpr uint64_t kBssTurnModeObj           = 0x222e310;
constexpr uint64_t kBssProcGmapSeq           = 0x22316c8;
constexpr uint64_t kBssCursorMgr             = 0x2231708;
constexpr uint64_t kBssProcGmapPhaseSeq      = 0x2290900;
constexpr uint64_t kBssSelectMoveUiPtr       = 0x22983a8;
constexpr uint64_t kBssPadMgr                = 0x22a6118;

/* Lazy ProcDesc tables & guards in BSS */
constexpr uint64_t kDescPhaseSeqBase         = 0x228eef8;
constexpr uint64_t kDescPhaseSeqGuard        = 0x22908f8;
constexpr uint64_t kSlotFreeCursorTick       = kDescPhaseSeqBase + 1488;
constexpr uint64_t kSlotArrivalEventTick     = kDescPhaseSeqBase + 2512;
constexpr uint64_t kSlotDangerHandler        = kDescPhaseSeqBase + 2576;
constexpr uint64_t kSlotOpenSpotMenu         = kDescPhaseSeqBase + 2704;
constexpr uint64_t kSlotSpotStoryEventTick   = kDescPhaseSeqBase + 2960;
constexpr uint64_t kSlotPostMoveTurnEnd      = kDescPhaseSeqBase + 3088;
constexpr uint64_t kSlotTalkEventHandler     = kDescPhaseSeqBase + 3344;

constexpr uint64_t kDescSelectMoveBase       = 0x2297678;
constexpr uint64_t kDescSelectMoveGuard      = 0x22977b8;
constexpr uint64_t kSlotSelectRouteTick      = kDescSelectMoveBase + 144;

constexpr uint64_t kDescMoveBase             = 0x2296a50;
constexpr uint64_t kDescMoveGuard            = 0x2296f50;
constexpr uint64_t kSlotMoveTick             = kDescMoveBase + 208;

/* Pad button masks at *(g_PadMgr) + 952 (trigger bits on newly-pressed frame) */
constexpr uint32_t kPadBitA                  = 0x0001u;
constexpr uint32_t kPadBitB                  = 0x0002u;

/* ProcGmapPhaseSeq label indices written to *(phase_seq + 152) */
constexpr uint32_t kPhaseLabelMove           = 0x4u; /* 0x2 = FreeCursor, 0x3 = SelectMove */
constexpr uint32_t kPhaseLabelPostMoveTurn   = 0x7u;
constexpr uint32_t kPhaseLabelTurnEnd        = 0x8u;

/* BasicDialog fields for raw UTF-8 confirmation prompt */
constexpr uint64_t kBasicDialogRawUtf8Offset = 1080;
constexpr uint32_t kDialogCloseAction        = 4u;

const NxModApi* g_api = nullptr;

/* Thunk guest addresses returned by make_function */
uint64_t g_thunkFreeCursorTick = 0;
uint64_t g_thunkArrivalEventTick = 0;
uint64_t g_thunkDangerHandler = 0;
uint64_t g_thunkOpenSpotMenu = 0;
uint64_t g_thunkSpotStoryEventTick = 0;
uint64_t g_thunkPostMoveTurnEnd = 0;
uint64_t g_thunkTalkEventHandler = 0;
uint64_t g_thunkSelectRouteTick = 0;
uint64_t g_thunkMoveTick = 0;

uint64_t g_thunkFnNoop = 0;
uint64_t g_thunkFnReturnZero = 0;
uint64_t g_thunkFnCloneToBuf = 0;
uint64_t g_thunkFnInvokeYes = 0;
uint64_t g_thunkFnInvokeNo = 0;

/* Lazy patch state (main thread only) */
bool g_patchedPhaseSeq = false;
bool g_patchedSelectMove = false;
bool g_patchedMove = false;

enum class DialogMode : uint8_t {
    None = 0,
    SelectMove,
    FreeCursor
};

enum class DialogResult : uint8_t {
    None = 0,
    Yes,
    No
};

/* Matches libc++ 48-byte std::function<uint32_t()> SBO layout verified in main binary */
struct GuestStdFunction {
    uint64_t vtable_ptr;   /* +0 */
    uint64_t payload;      /* +8 */
    uint64_t pad16;        /* +16 */
    uint64_t pad24;        /* +24 */
    uint64_t self_ptr;     /* +32 (__f_ == &buf) */
    uint64_t pad40;        /* +40 */
};
static_assert(sizeof(GuestStdFunction) == 48, "Expected 48-byte libc++ std::function");

struct NativeConfirmDialogState {
    bool open = false;
    DialogMode mode = DialogMode::None;
    DialogResult result = DialogResult::None;
    uint64_t dlg_proc = 0;
    uint64_t parent_proc = 0;
    uint64_t troop = 0;
    uint64_t start_spot = 0;
    uint64_t dest_spot = 0;
    bool swallow_one_frame = false;
};

/* Main-thread only state */
auto_travel::AutoTravelController g_controller;
uint64_t g_vtYesFn[9]{};
uint64_t g_vtNoFn[9]{};
GuestStdFunction g_dialogYesFn{};
GuestStdFunction g_dialogNoFn{};
GuestStdFunction g_dialogCancelFn{};
char g_dialogMsgBuf[512]{};
uint64_t g_dialogMsgPtr = 0;
NativeConfirmDialogState g_confirmDialog{};

uint64_t g_cachedHoverTroop = 0;
uint64_t g_cachedHoverCur = 0;
uint64_t g_cachedHoverDest = 0;
bool g_cachedHoverReachable = false;
std::vector<uint64_t> g_cachedHoverRoute;
size_t g_cachedHoverSteps = 0;
bool g_cachedHoverCanDispatchSlice1 = false;
bool g_cachedHoverOccupiedByPlayer = false;

void LogMsg(int level, const char* fmt, ...) {
    if (!g_api || !g_api->log) {
        return;
    }
    char buf[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    g_api->log(g_api, level, buf);
}

inline bool IsPlausibleGuestPtr(uint64_t addr) {
    return addr >= 0x10000ULL && addr < 0x0000800000000000ULL;
}

inline bool SafeMapped(uint64_t addr, uint64_t size) {
    return g_api && g_api->is_mapped && IsPlausibleGuestPtr(addr) && g_api->is_mapped(addr, size) != 0;
}

inline uint8_t ReadU8(uint64_t addr, uint8_t def = 0) {
    return SafeMapped(addr, 1) ? *reinterpret_cast<const uint8_t*>(addr) : def;
}

inline uint16_t ReadU16(uint64_t addr, uint16_t def = 0) {
    return SafeMapped(addr, 2) ? *reinterpret_cast<const uint16_t*>(addr) : def;
}

inline int16_t ReadS16(uint64_t addr, int16_t def = 0) {
    return SafeMapped(addr, 2) ? *reinterpret_cast<const int16_t*>(addr) : def;
}

inline uint32_t ReadU32(uint64_t addr, uint32_t def = 0) {
    return SafeMapped(addr, 4) ? *reinterpret_cast<const uint32_t*>(addr) : def;
}

inline int32_t ReadS32(uint64_t addr, int32_t def = 0) {
    return SafeMapped(addr, 4) ? *reinterpret_cast<const int32_t*>(addr) : def;
}

inline uint64_t ReadU64(uint64_t addr, uint64_t def = 0) {
    return SafeMapped(addr, 8) ? *reinterpret_cast<const uint64_t*>(addr) : def;
}

inline bool WriteU8(uint64_t addr, uint8_t val) {
    if (!SafeMapped(addr, 1)) {
        return false;
    }
    *reinterpret_cast<uint8_t*>(addr) = val;
    return true;
}

inline bool WriteU16(uint64_t addr, uint16_t val) {
    if (!SafeMapped(addr, 2)) {
        return false;
    }
    *reinterpret_cast<uint16_t*>(addr) = val;
    return true;
}

inline bool WriteU32(uint64_t addr, uint32_t val) {
    if (!SafeMapped(addr, 4)) {
        return false;
    }
    *reinterpret_cast<uint32_t*>(addr) = val;
    return true;
}

inline bool WriteU64(uint64_t addr, uint64_t val) {
    if (!SafeMapped(addr, 8)) {
        return false;
    }
    *reinterpret_cast<uint64_t*>(addr) = val;
    return true;
}

uint64_t CallGuest(Ctx* c, uint64_t rva, const uint64_t* args, int nargs) {
    if (!g_api || !g_api->call_guest || !c) {
        return 0;
    }
    return g_api->call_guest(c, g_api->main_base + rva, args, nargs);
}

auto_travel::AutoTravelConfig GetTravelConfig() {
    auto_travel::AutoTravelConfig cfg;
    cfg.enabled = true;
    cfg.auto_end_turn = true;
    cfg.stop_before_enemy = true;
    cfg.stop_before_miasma = true;
    cfg.stop_at_closed_gate = true;
    cfg.stop_at_events = true;
    cfg.confirm_distant_in_select_move = true;
    cfg.max_turns = 50;
    return cfg;
}

uint32_t ReadPadTriggers() {
    const uint64_t pad = ReadU64(g_api->main_base + kBssPadMgr);
    if (!IsPlausibleGuestPtr(pad)) {
        return 0;
    }
    return ReadU32(pad + 952);
}

struct ConfirmTrigger {
    bool triggered = false;
    bool from_ui_button = false;
    bool pointer_mode = false;
};

inline bool IsTouchActive(uint64_t pad) {
    if (ReadU8(pad + 807) == 0) {
        return false;
    }
    if ((ReadU8(pad + 804) & 1u) != 0) {
        return true;
    }
    return ReadU8(pad + 940) == 1u &&
           ReadU8(pad + 805) == 1u &&
           (ReadU8(pad + 806) & 1u) != 0;
}

inline bool IsMouseActive(uint64_t pad) {
    if (ReadU8(pad + 903) != 1u) {
        return false;
    }
    if ((ReadU8(pad + 900) & 1u) != 0) {
        return true;
    }
    return ReadU8(pad + 940) == 1u &&
           ReadU8(pad + 901) == 1u &&
           (ReadU8(pad + 902) & 1u) != 0;
}

ConfirmTrigger CheckConfirmTrigger(bool check_select_move_ui) {
    const uint64_t pad = ReadU64(g_api->main_base + kBssPadMgr);
    if (!SafeMapped(pad, 960)) {
        return {};
    }
    const bool touch_active = IsTouchActive(pad);
    const bool mouse_active = IsMouseActive(pad);

    if (check_select_move_ui) {
        const uint64_t ui_ptr = ReadU64(g_api->main_base + kBssSelectMoveUiPtr);
        if (SafeMapped(ui_ptr, 520)) {
            if (touch_active && (ReadU8(ui_ptr + 452) & 1u) != 0) {
                return {true, true, true};
            }
            if (mouse_active && (ReadU8(ui_ptr + 512) & 1u) != 0) {
                return {true, true, true};
            }
        }
    }

    if (touch_active && (ReadU8(pad + 0x2fc) & 1u) != 0) {
        return {true, false, true};
    }
    if (mouse_active && (ReadU8(pad + 0x35c) & 1u) != 0) {
        return {true, false, true};
    }
    if ((ReadU32(pad + 952) & kPadBitA) != 0) {
        return {true, false, false};
    }
    return {};
}

bool IsCancelTriggered() {
    return (ReadPadTriggers() & kPadBitB) != 0;
}

void ReadCurrentAndDeadlineDateTime(
    auto_travel::GameDateTime& cur_dt,
    auto_travel::GameDateTime& deadline_dt) {
    cur_dt = auto_travel::GameDateTime{};
    deadline_dt = auto_travel::GameDateTime{};
    const uint64_t obj = ReadU64(g_api->main_base + kBssTurnModeObj);
    if (!SafeMapped(obj, 32)) {
        return;
    }
    cur_dt.year = ReadS16(obj + 8);
    cur_dt.month = ReadS16(obj + 10);
    cur_dt.day = ReadS16(obj + 12);
    cur_dt.hour = ReadS16(obj + 14);
    cur_dt.minute = ReadS16(obj + 16);
    cur_dt.second = ReadS16(obj + 18);

    deadline_dt.year = ReadS16(obj + 20);
    deadline_dt.month = ReadS16(obj + 22);
    deadline_dt.day = ReadS16(obj + 24);
    deadline_dt.hour = ReadS16(obj + 26);
    deadline_dt.minute = ReadS16(obj + 28);
    deadline_dt.second = ReadS16(obj + 30);
}

void InvalidateHoverCache() {
    g_cachedHoverTroop = 0;
    g_cachedHoverCur = 0;
    g_cachedHoverDest = 0;
    g_cachedHoverReachable = false;
    g_cachedHoverRoute.clear();
    g_cachedHoverSteps = 0;
    g_cachedHoverCanDispatchSlice1 = false;
    g_cachedHoverOccupiedByPlayer = false;
}

size_t GetTroopRouteLength(uint64_t troop) {
    if (!IsPlausibleGuestPtr(troop)) {
        return 0;
    }
    const uint64_t rb = ReadU64(troop + 24);
    const uint64_t re = ReadU64(troop + 32);
    if (!IsPlausibleGuestPtr(rb) || re < rb || (re - rb) % 8ULL != 0) {
        return 0;
    }
    const size_t n = static_cast<size_t>((re - rb) / 8ULL);
    return n <= 256 ? n : 0;
}

uint64_t GetTroopRouteBack(uint64_t troop) {
    if (!IsPlausibleGuestPtr(troop)) {
        return 0;
    }
    const uint64_t rb = ReadU64(troop + 24);
    const uint64_t re = ReadU64(troop + 32);
    if (!IsPlausibleGuestPtr(rb) || re <= rb || (re - rb) % 8ULL != 0) {
        return 0;
    }
    const uint64_t spot = ReadU64(re - 8ULL);
    return IsPlausibleGuestPtr(spot) ? spot : 0;
}

/* Matches f_71014f8240 (c_121.cpp:127-135) and f_7101342d40 (c_111.cpp:7398-7406):
 * After ProcGmapMove finishes walking a slice, troop+0 still holds the turn-start spot
 * until f_71014f5cc0 commits the move; the post-move spot is troop->route[*(troop+540)-1]. */
uint64_t GetTroopPostMoveSpot(uint64_t troop) {
    if (!IsPlausibleGuestPtr(troop)) {
        return 0;
    }
    const int32_t step = ReadS32(troop + 540) - 1;
    if (step >= 0) {
        const uint64_t rb = ReadU64(troop + 24);
        const uint64_t re = ReadU64(troop + 32);
        if (IsPlausibleGuestPtr(rb) && re > rb && (re - rb) % 8ULL == 0) {
            const size_t n = static_cast<size_t>((re - rb) / 8ULL);
            if (static_cast<size_t>(step) < n) {
                const uint64_t spot = ReadU64(rb + static_cast<uint64_t>(step) * 8ULL);
                if (IsPlausibleGuestPtr(spot)) {
                    return spot;
                }
            }
        }
    }
    const uint64_t origin = ReadU64(troop + 0);
    return IsPlausibleGuestPtr(origin) ? origin : 0;
}

bool RouteVectorMatches(uint64_t troop, const std::vector<uint64_t>& route) {
    if (!IsPlausibleGuestPtr(troop) || route.empty()) {
        return false;
    }
    const uint64_t rb = ReadU64(troop + 24);
    const uint64_t re = ReadU64(troop + 32);
    if (!IsPlausibleGuestPtr(rb) || re < rb || (re - rb) != route.size() * 8ULL) {
        return false;
    }
    for (size_t i = 0; i < route.size(); ++i) {
        if (ReadU64(rb + i * 8ULL) != route[i]) {
            return false;
        }
    }
    return true;
}

void ThunkFnNoop(Ctx*, void*) {
}

void ThunkFnReturnZero(Ctx* c, void*) {
    if (c) {
        c->x[0] = 0;
    }
}

void ThunkFnCloneToBuf(Ctx* c, void*) {
    if (!c) {
        return;
    }
    const uint64_t src = c->x[0];
    const uint64_t dst = c->x[1];
    if (!SafeMapped(src, 16) || !SafeMapped(dst, 16)) {
        return;
    }
    WriteU64(dst + 0, ReadU64(src + 0));
    WriteU64(dst + 8, ReadU64(src + 8));
}

void ThunkFnInvokeYes(Ctx* c, void*) {
    g_confirmDialog.open = false;
    g_confirmDialog.result = DialogResult::Yes;
    g_confirmDialog.dlg_proc = 0;
    if (c) {
        c->x[0] = kDialogCloseAction;
    }
}

void ThunkFnInvokeNo(Ctx* c, void*) {
    g_confirmDialog.open = false;
    g_confirmDialog.result = DialogResult::No;
    g_confirmDialog.dlg_proc = 0;
    if (c) {
        c->x[0] = kDialogCloseAction;
    }
}

void InitDialogFunctionTables() {
    g_vtYesFn[0] = g_thunkFnNoop;
    g_vtYesFn[1] = g_thunkFnNoop;
    g_vtYesFn[2] = g_thunkFnReturnZero;
    g_vtYesFn[3] = g_thunkFnCloneToBuf;
    g_vtYesFn[4] = g_thunkFnNoop;
    g_vtYesFn[5] = g_thunkFnNoop;
    g_vtYesFn[6] = g_thunkFnInvokeYes;
    g_vtYesFn[7] = g_thunkFnReturnZero;
    g_vtYesFn[8] = g_thunkFnReturnZero;

    g_vtNoFn[0] = g_thunkFnNoop;
    g_vtNoFn[1] = g_thunkFnNoop;
    g_vtNoFn[2] = g_thunkFnReturnZero;
    g_vtNoFn[3] = g_thunkFnCloneToBuf;
    g_vtNoFn[4] = g_thunkFnNoop;
    g_vtNoFn[5] = g_thunkFnNoop;
    g_vtNoFn[6] = g_thunkFnInvokeNo;
    g_vtNoFn[7] = g_thunkFnReturnZero;
    g_vtNoFn[8] = g_thunkFnReturnZero;
}

uint64_t LookupConstEntry(Ctx* c, uint64_t key_guest_str_va) {
    const uint64_t holder = ReadU64(g_api->main_base + kBssGmapConstHolder);
    if (!IsPlausibleGuestPtr(holder)) {
        return 0;
    }
    const uint64_t table = ReadU64(holder + 48);
    if (!IsPlausibleGuestPtr(table)) {
        return 0;
    }
    uint64_t hash_args[1] = { key_guest_str_va };
    uint64_t hash_val = CallGuest(c, kFnHashString, hash_args, 1);
    uint64_t lookup_args[2] = { table, reinterpret_cast<uint64_t>(&hash_val) };
    return CallGuest(c, kFnLookupConst, lookup_args, 2);
}

int32_t ReadConstS32(Ctx* c, uint64_t str_rva, int32_t def_val) {
    const uint64_t entry = LookupConstEntry(c, g_api->main_base + str_rva);
    if (!IsPlausibleGuestPtr(entry)) {
        return def_val;
    }
    return ReadS32(entry + 32, def_val);
}

int GetMoveLimit(Ctx* c) {
    const int32_t v = ReadConstS32(c, kStrGmapBaseMove, 3);
    return auto_travel::ClampMoveLimit(v > 0 ? v : 3);
}

bool IsMultiCorpsMode(Ctx* c) {
    return ReadConstS32(c, kStrMultiCorpsCount, 0) > 0;
}

bool IsTurnBasedMovement() {
    const uint64_t obj = ReadU64(g_api->main_base + kBssTurnModeObj);
    if (!IsPlausibleGuestPtr(obj)) {
        return true;
    }
    const int16_t a = ReadS16(obj + 20);
    const int16_t b = ReadS16(obj + 22);
    const int16_t d = ReadS16(obj + 24);
    return (static_cast<int64_t>(a) * static_cast<int64_t>(b) * static_cast<int64_t>(d)) != 0;
}

struct TroopMgrView {
    uint64_t impl = 0;
    uint64_t vec_begin = 0;
    uint64_t vec_end = 0;
    int32_t active_id = -1;
};

bool ReadTroopMgrView(TroopMgrView& out) {
    const uint64_t mgr = ReadU64(g_api->main_base + kBssTroopMgr);
    if (!IsPlausibleGuestPtr(mgr)) {
        return false;
    }
    const uint64_t impl = ReadU64(mgr + 8);
    if (!IsPlausibleGuestPtr(impl)) {
        return false;
    }
    const uint64_t vb = ReadU64(impl + 8);
    const uint64_t ve = ReadU64(impl + 16);
    if (ve < vb || (ve - vb) % 8 != 0 || ((ve - vb) / 8) > 512) {
        return false;
    }
    out.impl = impl;
    out.vec_begin = vb;
    out.vec_end = ve;
    out.active_id = ReadS32(impl + 56, -1);
    return true;
}

bool IsPlayerTroop(uint64_t troop) {
    return IsPlausibleGuestPtr(troop) &&
           ReadU64(troop + 96) == 0 &&
           ReadU64(troop + 552) == 0;
}

bool IsTroopAlreadyMoved(uint64_t troop) {
    return (ReadU16(troop + 544) & 0x10u) != 0;
}

uint64_t GetActiveOrTargetTroop(Ctx* c, int32_t preferred_id) {
    TroopMgrView view;
    if (!ReadTroopMgrView(view)) {
        return 0;
    }
    const size_t count = static_cast<size_t>((view.vec_end - view.vec_begin) / 8);
    if (preferred_id >= 0) {
        for (size_t i = 0; i < count; ++i) {
            const uint64_t t = ReadU64(view.vec_begin + i * 8);
            if (IsPlayerTroop(t) && ReadS32(t + 84) == preferred_id) {
                return t;
            }
        }
    }
    const uint64_t t = CallGuest(c, kFnGetActiveTroop, nullptr, 0);
    if (IsPlayerTroop(t) && IsPlausibleGuestPtr(ReadU64(t + 0))) {
        return t;
    }
    if (view.active_id < 0 && IsMultiCorpsMode(c)) {
        for (size_t i = 0; i < count; ++i) {
            const uint64_t corps = ReadU64(view.vec_begin + i * 8);
            if (IsPlayerTroop(corps) && ReadS32(corps + 84) >= 0 &&
                IsPlausibleGuestPtr(ReadU64(corps + 0)) && !IsTroopAlreadyMoved(corps)) {
                return corps;
            }
        }
    }
    return IsPlayerTroop(t) ? t : 0;
}

bool IsSpotOccupiedByOtherPlayerTroop(uint64_t spot, uint64_t exclude_troop) {
    if (!IsPlausibleGuestPtr(spot)) {
        return false;
    }
    TroopMgrView view;
    if (!ReadTroopMgrView(view)) {
        return false;
    }
    const size_t count = static_cast<size_t>((view.vec_end - view.vec_begin) / 8);
    for (size_t i = 0; i < count; ++i) {
        const uint64_t t = ReadU64(view.vec_begin + i * 8);
        if (!IsPlausibleGuestPtr(t) || t == exclude_troop || !IsPlayerTroop(t)) {
            continue;
        }
        if (ReadU64(t + 0) == spot) {
            return true;
        }
    }
    return false;
}

int CountOtherUnmovedPlayerTroops(Ctx* c, uint64_t exclude_troop) {
    TroopMgrView view;
    if (!ReadTroopMgrView(view)) {
        return 0;
    }
    const bool multi_corps = IsMultiCorpsMode(c);
    const size_t count = static_cast<size_t>((view.vec_end - view.vec_begin) / 8);
    int other = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t t = ReadU64(view.vec_begin + i * 8);
        if (!IsPlausibleGuestPtr(t) || t == exclude_troop) {
            continue;
        }
        if (!IsPlayerTroop(t)) {
            continue;
        }
        const int32_t id = ReadS32(t + 84);
        /* Match f_710136d7e0 Part 1 (id < 0) vs Part 3 (id >= 0) active-troop filter. */
        if (multi_corps ? (id < 0) : (id >= 0)) {
            continue;
        }
        if (!IsTroopAlreadyMoved(t)) {
            ++other;
        }
    }
    return other;
}

std::unordered_set<uint64_t> CollectEnemyOccupiedSpots() {
    std::unordered_set<uint64_t> enemies;
    TroopMgrView view;
    if (!ReadTroopMgrView(view)) {
        return enemies;
    }
    const size_t count = static_cast<size_t>((view.vec_end - view.vec_begin) / 8);
    for (size_t i = 0; i < count; ++i) {
        const uint64_t t = ReadU64(view.vec_begin + i * 8);
        if (!IsPlausibleGuestPtr(t)) {
            continue;
        }
        /* Match f_7101366ba0 lines 168-176: enemy occupies *(t+0) if *(t+96)!=0 && *(*(t+96)+32)==1 */
        const uint64_t f96 = ReadU64(t + 96);
        if (IsPlausibleGuestPtr(f96) && ReadU8(f96 + 32) == 1) {
            const uint64_t sp = ReadU64(t + 0);
            if (IsPlausibleGuestPtr(sp)) {
                enemies.insert(sp);
            }
        }
    }
    return enemies;
}

uint64_t GetCursorObj() {
    const uint64_t cursor_mgr = ReadU64(g_api->main_base + kBssCursorMgr);
    if (!IsPlausibleGuestPtr(cursor_mgr)) {
        return 0;
    }
    const uint64_t cursor = ReadU64(cursor_mgr + 16);
    return IsPlausibleGuestPtr(cursor) ? cursor : 0;
}

uint64_t GetHoveredSpot() {
    const uint64_t cursor = GetCursorObj();
    if (!IsPlausibleGuestPtr(cursor)) {
        return 0;
    }
    const uint64_t spot = ReadU64(cursor + 96);
    return IsPlausibleGuestPtr(spot) ? spot : 0;
}

void RefreshCursorHoverFromPointer(Ctx* c, bool clear_flag170) {
    const uint64_t cursor = GetCursorObj();
    if (!IsPlausibleGuestPtr(cursor)) {
        return;
    }
    if (clear_flag170) {
        WriteU8(cursor + 170, 0u);
    }
    uint64_t args[1] = { cursor };
    CallGuest(c, kFnCursorUpdate, args, 1);
}

uint16_t ComputeNativePathFlags(
    Ctx* c,
    uint64_t troop,
    uint64_t cur_spot,
    uint64_t& required_first_step) {
    required_first_step = 0;
    const uint64_t holder = ReadU64(g_api->main_base + kBssGmapConstHolder);
    const bool chapter_mode_3 = IsPlausibleGuestPtr(holder) && (ReadU32(holder + 60) == 3u);
    const bool gate_disabled = chapter_mode_3 || (ReadConstS32(c, kStrGmapGateDisabled, 0) != 0);
    if (gate_disabled) {
        return 0x01u;
    }
    if (IsPlausibleGuestPtr(cur_spot)) {
        uint64_t kind_args[1] = { cur_spot };
        const uint8_t kind = static_cast<uint8_t>(CallGuest(c, kFnSpotGetKind, kind_args, 1) & 0xffu);
        if (kind == 4 && (ReadU8(cur_spot + 178) & 0x2u) == 0) {
            required_first_step = IsPlausibleGuestPtr(troop) ? ReadU64(troop + 8) : 0;
            return 0x51u;
        }
    }
    return 0x11u;
}

bool IsPlayerTroopTargetedByEnemy(uint64_t player_spot) {
    if (!IsPlausibleGuestPtr(player_spot)) {
        return false;
    }
    TroopMgrView view;
    if (!ReadTroopMgrView(view)) {
        return false;
    }
    const size_t count = static_cast<size_t>((view.vec_end - view.vec_begin) / 8);
    for (size_t i = 0; i < count; ++i) {
        const uint64_t e = ReadU64(view.vec_begin + i * 8);
        if (!IsPlausibleGuestPtr(e)) {
            continue;
        }
        const uint64_t f96 = ReadU64(e + 96);
        if (!IsPlausibleGuestPtr(f96) || ReadU8(f96 + 32) != 1u) {
            continue;
        }
        /* Match f_71014fba90 (c_121.cpp:4100-4109) + f_710136d000 (c_112.cpp:5406-5442). */
        if ((ReadU16(e + 544) & 3u) == 2u || (ReadU8(e + 546) & 0xefu) != 0u) {
            continue;
        }
        const uint64_t rb = ReadU64(e + 24);
        const uint64_t re = ReadU64(e + 32);
        if (!IsPlausibleGuestPtr(rb) || re <= rb || (re - rb) % 8ULL != 0 || ((re - rb) / 8ULL) > 256) {
            continue;
        }
        if (ReadU64(rb) == player_spot) {
            return true;
        }
    }
    return false;
}

bool IsOnActiveWorldMap() {
    const uint64_t gmap_seq = ReadU64(g_api->main_base + kBssProcGmapSeq);
    const uint64_t phase_seq = ReadU64(g_api->main_base + kBssProcGmapPhaseSeq);
    if (!IsPlausibleGuestPtr(gmap_seq) || !IsPlausibleGuestPtr(phase_seq)) {
        return false;
    }
    if (ReadU32(gmap_seq + 152) != 0) {
        return false;
    }
    return true;
}

std::unordered_map<uint64_t, auto_travel::SpotNode> BuildSpotGraph(Ctx* c, uint64_t start_spot) {
    std::unordered_map<uint64_t, auto_travel::SpotNode> graph;
    if (!IsPlausibleGuestPtr(start_spot)) {
        return graph;
    }

    const std::unordered_set<uint64_t> enemy_spots = CollectEnemyOccupiedSpots();
    std::deque<uint64_t> queue;
    std::unordered_set<uint64_t> seen;
    queue.push_back(start_spot);
    seen.insert(start_spot);

    while (!queue.empty() && graph.size() < auto_travel::kMaxSpotGraphNodes) {
        const uint64_t spot = queue.front();
        queue.pop_front();
        if (!SafeMapped(spot, 288)) {
            continue;
        }

        auto_travel::SpotNode node;
        node.id = spot;
        node.state = ReadU8(spot + 176);
        node.flags112 = ReadU8(spot + 112);
        node.flags113 = ReadU8(spot + 113);
        node.flags114 = ReadU8(spot + 114);
        node.has_enemy = (enemy_spots.find(spot) != enemy_spots.end());

        /* Spot + 280 holds normal facilities (Farm, Animal, Recruit, etc.), not miasma. */
        const uint64_t attachment = ReadU64(spot + 280);
        node.has_attachment = (attachment != 0);
        node.has_hazard = false;

        uint64_t kind_args[1] = { spot };
        node.kind = static_cast<uint8_t>(CallGuest(c, kFnSpotGetKind, kind_args, 1) & 0xffu);
        if (node.kind == 4) {
            const uint8_t gate_flags = ReadU8(spot + 178);
            if ((gate_flags & 0x2u) != 0) {
                node.gate_passable = true;
            } else {
                node.gate_passable = (CallGuest(c, kFnSpotCanPassGate, kind_args, 1) & 1u) != 0;
            }
        } else {
            node.gate_passable = true;
        }

        uint64_t conf_args[2] = { spot, 1 };
        node.needs_confirm = (spot != start_spot) &&
                             ((CallGuest(c, kFnSpotNeedsConfirm, conf_args, 2) & 1u) != 0);

        const uint64_t links_begin = ReadU64(spot + 48);
        const uint64_t links_end = ReadU64(spot + 56);
        if (IsPlausibleGuestPtr(links_begin) && links_end >= links_begin &&
            (links_end - links_begin) % 8 == 0 && ((links_end - links_begin) / 8) <= 64) {
            const size_t nlinks = static_cast<size_t>((links_end - links_begin) / 8);
            for (size_t i = 0; i < nlinks; ++i) {
                const uint64_t link = ReadU64(links_begin + i * 8);
                if (!IsPlausibleGuestPtr(link)) {
                    continue;
                }
                const uint64_t nb = ReadU64(link + 8);
                if (!IsPlausibleGuestPtr(nb) || nb == spot) {
                    continue;
                }
                node.neighbors.push_back(nb);
                if (seen.find(nb) == seen.end() && seen.size() < auto_travel::kMaxSpotGraphNodes) {
                    seen.insert(nb);
                    queue.push_back(nb);
                }
            }
        }
        graph.emplace(spot, std::move(node));
    }
    return graph;
}

void RequestProcTickStop(uint64_t proc) {
    const uint64_t entry = ReadU64(proc + 16);
    if (IsPlausibleGuestPtr(entry)) {
        const uint8_t op = ReadU8(entry);
        if (op <= 16 && (((1u << op) & 0x1ce00u) != 0)) {
            WriteU16(proc + 136, static_cast<uint16_t>(ReadU16(proc + 136) | 0x80u));
        }
    }
}

void ClearSpotRouteVector(Ctx* c, uint64_t troop) {
    if (!IsPlausibleGuestPtr(troop)) {
        return;
    }
    uint64_t assign_args[4] = { troop + 24, 0ULL, 0ULL, 0ULL };
    CallGuest(c, kFnVectorAssignSpotPtr, assign_args, 4);
}

bool AssignSpotRouteVector(Ctx* c, uint64_t troop, const std::vector<uint64_t>& steps) {
    if (steps.empty() || !IsPlausibleGuestPtr(troop)) {
        return false;
    }
    uint64_t assign_args[4] = {
        troop + 24,
        reinterpret_cast<uint64_t>(steps.data()),
        reinterpret_cast<uint64_t>(steps.data() + steps.size()),
        static_cast<uint64_t>(steps.size())
    };
    CallGuest(c, kFnVectorAssignSpotPtr, assign_args, 4);

    const uint64_t rb = ReadU64(troop + 24);
    const uint64_t re = ReadU64(troop + 32);
    return IsPlausibleGuestPtr(rb) && re >= rb &&
           static_cast<size_t>((re - rb) / 8) == steps.size();
}

bool DispatchSliceToTroop(
    Ctx* c,
    uint64_t this_proc,
    uint64_t phase_seq,
    uint64_t troop,
    const std::vector<uint64_t>& steps) {
    if (steps.empty() || !IsPlausibleGuestPtr(troop) || !IsPlausibleGuestPtr(phase_seq)) {
        return false;
    }

    /* Ensure TroopMgr active_troop_id selects this exact troop inside ProcGmapMove::CreateBind. */
    TroopMgrView view;
    if (ReadTroopMgrView(view)) {
        const int32_t tid = ReadS32(troop + 84, -1);
        if (view.active_id != tid) {
            uint64_t tid_arg[1] = { static_cast<uint64_t>(static_cast<uint32_t>(tid)) };
            CallGuest(c, kFnSetActiveTroopId, tid_arg, 1);
        }
    }

    /* Assign planned route into [troop + 24] using game's native std::vector<Spot*>::assign. */
    if (!AssignSpotRouteVector(c, troop, steps)) {
        return false;
    }

    CallGuest(c, kFnPlayMoveDecideSfx, nullptr, 0);
    WriteU32(phase_seq + 152, kPhaseLabelMove);
    RequestProcTickStop(this_proc);
    return true;
}

void UpdateHoverPreviewIfChanged(
    Ctx* c,
    uint64_t troop,
    uint64_t cur_spot,
    uint64_t hovered_spot,
    const auto_travel::AutoTravelConfig& cfg) {
    if (troop == g_cachedHoverTroop && cur_spot == g_cachedHoverCur && hovered_spot == g_cachedHoverDest) {
        return;
    }
    g_cachedHoverTroop = troop;
    g_cachedHoverCur = cur_spot;
    g_cachedHoverDest = hovered_spot;
    g_cachedHoverReachable = false;
    g_cachedHoverRoute.clear();
    g_cachedHoverSteps = 0;
    g_cachedHoverCanDispatchSlice1 = false;
    g_cachedHoverOccupiedByPlayer = false;

    if (!IsPlausibleGuestPtr(cur_spot) || !IsPlausibleGuestPtr(hovered_spot) || cur_spot == hovered_spot) {
        return;
    }

    g_cachedHoverOccupiedByPlayer = IsSpotOccupiedByOtherPlayerTroop(hovered_spot, troop);

    uint64_t required_first_step = 0;
    const uint16_t path_flags = ComputeNativePathFlags(c, troop, cur_spot, required_first_step);
    auto graph = BuildSpotGraph(c, cur_spot);
    auto route = auto_travel::FindShortestRoute(
        graph, cur_spot, hovered_spot, cfg, path_flags, required_first_step);
    if (route.empty()) {
        return;
    }

    const int move_limit = GetMoveLimit(c);
    const bool turn_based = IsTurnBasedMovement();
    auto preview_slice = auto_travel::PlanTurnSlice(route, graph, move_limit, turn_based, cfg, path_flags);
    g_cachedHoverReachable = true;
    g_cachedHoverSteps = route.size();
    g_cachedHoverCanDispatchSlice1 = !preview_slice.steps.empty();
    g_cachedHoverRoute = std::move(route);
}

bool OpenNativeTravelDialog(
    Ctx* c,
    uint64_t parent_proc,
    uint64_t troop,
    uint64_t start_spot,
    uint64_t dest_spot,
    DialogMode mode) {
    if (g_confirmDialog.open || !IsPlausibleGuestPtr(parent_proc) ||
        !g_cachedHoverReachable || g_cachedHoverRoute.empty()) {
        return false;
    }

    auto_travel::GameDateTime cur_dt{};
    auto_travel::GameDateTime deadline_dt{};
    ReadCurrentAndDeadlineDateTime(cur_dt, deadline_dt);

    const auto_travel::JourneyEstimate est = auto_travel::EstimateJourney(
        g_cachedHoverRoute.size(), GetMoveLimit(c), &cur_dt, &deadline_dt);
    const std::string msg = auto_travel::FormatTravelConfirmMessage(est, nullptr);
    std::snprintf(g_dialogMsgBuf, sizeof(g_dialogMsgBuf), "%s", msg.c_str());
    g_dialogMsgPtr = reinterpret_cast<uint64_t>(g_dialogMsgBuf);

    g_dialogYesFn = {};
    g_dialogYesFn.vtable_ptr = reinterpret_cast<uint64_t>(g_vtYesFn);
    g_dialogYesFn.payload = dest_spot;
    g_dialogYesFn.self_ptr = reinterpret_cast<uint64_t>(&g_dialogYesFn);

    g_dialogNoFn = {};
    g_dialogNoFn.vtable_ptr = reinterpret_cast<uint64_t>(g_vtNoFn);
    g_dialogNoFn.payload = dest_spot;
    g_dialogNoFn.self_ptr = reinterpret_cast<uint64_t>(&g_dialogNoFn);

    g_dialogCancelFn = {};
    g_dialogCancelFn.vtable_ptr = reinterpret_cast<uint64_t>(g_vtNoFn);
    g_dialogCancelFn.payload = dest_spot;
    g_dialogCancelFn.self_ptr = reinterpret_cast<uint64_t>(&g_dialogCancelFn);

    uint64_t args[5] = {
        parent_proc,
        reinterpret_cast<uint64_t>(&g_dialogMsgPtr),
        reinterpret_cast<uint64_t>(&g_dialogYesFn),
        reinterpret_cast<uint64_t>(&g_dialogNoFn),
        reinterpret_cast<uint64_t>(&g_dialogCancelFn)
    };
    const uint64_t dlg = CallGuest(c, kFnCreateYesNoDialog, args, 5);
    if (!SafeMapped(dlg, kBasicDialogRawUtf8Offset + 1)) {
        LogMsg(1, "Auto-Travel: failed to create native Yes/No dialog.");
        return false;
    }

    WriteU8(dlg + kBasicDialogRawUtf8Offset, 1u);
    g_confirmDialog = {};
    g_confirmDialog.open = true;
    g_confirmDialog.mode = mode;
    g_confirmDialog.result = DialogResult::None;
    g_confirmDialog.dlg_proc = dlg;
    g_confirmDialog.parent_proc = parent_proc;
    g_confirmDialog.troop = troop;
    g_confirmDialog.start_spot = start_spot;
    g_confirmDialog.dest_spot = dest_spot;
    return true;
}

bool TryBeginAutoTravel(
    Ctx* c,
    uint64_t this_proc,
    uint64_t phase_seq,
    uint64_t dest_spot,
    const auto_travel::AutoTravelConfig& cfg) {
    if (!cfg.enabled || !IsPlausibleGuestPtr(dest_spot)) {
        return false;
    }
    const uint64_t troop = GetActiveOrTargetTroop(c, -1);
    if (!IsPlausibleGuestPtr(troop)) {
        g_controller.Cancel(auto_travel::StopReason::NotHeroTroop);
        return false;
    }
    if (IsTroopAlreadyMoved(troop)) {
        return false;
    }

    const uint64_t cur_spot = ReadU64(troop + 0);
    if (!IsPlausibleGuestPtr(cur_spot) || cur_spot == dest_spot) {
        return false;
    }

    uint64_t required_first_step = 0;
    const uint16_t path_flags = ComputeNativePathFlags(c, troop, cur_spot, required_first_step);
    auto graph = BuildSpotGraph(c, cur_spot);
    auto route = auto_travel::FindShortestRoute(
        graph, cur_spot, dest_spot, cfg, path_flags, required_first_step);
    if (route.empty()) {
        g_controller.Cancel(auto_travel::StopReason::DestinationUnreachable);
        LogMsg(2, "Auto-Travel: destination 0x%llx is unreachable from 0x%llx.",
               static_cast<unsigned long long>(dest_spot),
               static_cast<unsigned long long>(cur_spot));
        return false;
    }

    const int move_limit = GetMoveLimit(c);
    const bool turn_based = IsTurnBasedMovement();
    auto slice = auto_travel::PlanTurnSlice(route, graph, move_limit, turn_based, cfg, path_flags);
    if (slice.steps.empty()) {
        g_controller.Cancel(slice.stop_after_slice != auto_travel::StopReason::None
            ? slice.stop_after_slice
            : auto_travel::StopReason::RouteBlockedMidJourney);
        LogMsg(2, "Auto-Travel stopped immediately before departure: %s.",
               auto_travel::StopReasonToString(g_controller.last_stop_reason()));
        return false;
    }

    const int32_t tid = ReadS32(troop + 84, -1);
    g_controller.Start(dest_spot, tid, cur_spot, route.size(), slice.estimated_total_turns);
    auto dec = g_controller.OnFreeCursorReady(cur_spot, false, 0, cfg);
    if (dec.action != auto_travel::FreeCursorAction::DispatchNextSlice) {
        return false;
    }

    if (!DispatchSliceToTroop(c, this_proc, phase_seq, troop, slice.steps)) {
        g_controller.Cancel(auto_travel::StopReason::StateInvalid);
        return false;
    }

    g_controller.OnMoveDispatched(
        cur_spot,
        slice.steps.back(),
        route.size(),
        slice.estimated_total_turns,
        slice.stop_after_slice);
    InvalidateHoverCache();
    LogMsg(2, "Auto-Travel started: dest=0x%llx (%zu steps, ~%d turns), dispatching %zu steps.",
           static_cast<unsigned long long>(dest_spot),
           route.size(),
           slice.estimated_total_turns,
           slice.steps.size());
    return true;
}

bool IsPanelVisible() {
    return g_api && g_api->version >= 4 && g_api->panel_visible && g_api->panel_visible() != 0;
}

bool HandleCancelCheck(bool panel_open) {
    if (!g_controller.IsActive()) {
        return false;
    }
    if (!panel_open && IsCancelTriggered()) {
        g_controller.Cancel(auto_travel::StopReason::UserCancelled);
        LogMsg(2, "Auto-Travel cancelled by user (B button).");
        return true;
    }
    return false;
}

void CallOriginalProcFn(Ctx* c, uint64_t rva) {
    uint64_t args[1] = { c->x[0] };
    c->x[0] = CallGuest(c, rva, args, 1);
}

void Hook_FreeCursorTick(Ctx* c, void*) {
    const uint64_t phase_seq = c->x[0];
    const auto cfg = GetTravelConfig();
    const bool panel_open = IsPanelVisible();

    if (g_confirmDialog.open) {
        return;
    }
    if (g_confirmDialog.result != DialogResult::None && g_confirmDialog.mode == DialogMode::FreeCursor) {
        const DialogResult res = g_confirmDialog.result;
        const uint64_t dest = g_confirmDialog.dest_spot;
        const uint64_t expected_start = g_confirmDialog.start_spot;
        g_confirmDialog = {};

        const uint64_t dlg_troop = GetActiveOrTargetTroop(c, -1);
        const uint64_t dlg_cur = IsPlausibleGuestPtr(dlg_troop) ? ReadU64(dlg_troop + 0) : 0;
        if (res == DialogResult::Yes && IsPlausibleGuestPtr(dlg_cur) && dlg_cur == expected_start) {
            if (TryBeginAutoTravel(c, phase_seq, phase_seq, dest, cfg)) {
                return;
            }
        }
        /* Consume the closing frame so B/A used inside the dialog does not re-trigger FreeCursor actions. */
        return;
    }

    const uint64_t troop = GetActiveOrTargetTroop(c, g_controller.IsActive() ? g_controller.troop_id() : -1);
    const uint64_t cur_spot = IsPlausibleGuestPtr(troop) ? ReadU64(troop + 0) : 0;

    if (g_controller.IsActive()) {
        HandleCancelCheck(panel_open);
    }

    if (g_controller.IsActive()) {
        if (!IsPlausibleGuestPtr(troop) || !IsPlausibleGuestPtr(cur_spot)) {
            g_controller.Cancel(auto_travel::StopReason::StateInvalid);
        } else {
            const bool moved = IsTroopAlreadyMoved(troop);
            const int other_unmoved = CountOtherUnmovedPlayerTroops(c, troop);
            auto decision = g_controller.OnFreeCursorReady(cur_spot, moved, other_unmoved, cfg);
            switch (decision.action) {
                case auto_travel::FreeCursorAction::Stop:
                    LogMsg(2, "Auto-Travel finished/stopped: %s.",
                           auto_travel::StopReasonToString(decision.stop_reason));
                    break;
                case auto_travel::FreeCursorAction::RequestTurnEnd:
                    WriteU32(phase_seq + 152, kPhaseLabelTurnEnd);
                    RequestProcTickStop(phase_seq);
                    return;
                case auto_travel::FreeCursorAction::DispatchNextSlice: {
                    uint64_t required_first_step = 0;
                    const uint16_t path_flags = ComputeNativePathFlags(c, troop, cur_spot, required_first_step);
                    auto graph = BuildSpotGraph(c, cur_spot);
                    auto route = auto_travel::FindShortestRoute(
                        graph, cur_spot, g_controller.dest_spot(), cfg, path_flags, required_first_step);
                    if (route.empty()) {
                        g_controller.Cancel(auto_travel::StopReason::RouteBlockedMidJourney);
                        LogMsg(2, "Auto-Travel stopped: destination 0x%llx no longer reachable from 0x%llx.",
                               static_cast<unsigned long long>(g_controller.dest_spot()),
                               static_cast<unsigned long long>(cur_spot));
                        break;
                    }
                    const int move_limit = GetMoveLimit(c);
                    const bool turn_based = IsTurnBasedMovement();
                    auto slice = auto_travel::PlanTurnSlice(
                        route, graph, move_limit, turn_based, cfg, path_flags);
                    if (slice.steps.empty()) {
                        g_controller.Cancel(slice.stop_after_slice != auto_travel::StopReason::None
                            ? slice.stop_after_slice
                            : auto_travel::StopReason::RouteBlockedMidJourney);
                        LogMsg(2, "Auto-Travel stopped at obstacle: %s.",
                               auto_travel::StopReasonToString(g_controller.last_stop_reason()));
                        break;
                    }
                    if (!DispatchSliceToTroop(c, phase_seq, phase_seq, troop, slice.steps)) {
                        g_controller.Cancel(auto_travel::StopReason::StateInvalid);
                        break;
                    }
                    g_controller.OnMoveDispatched(
                        cur_spot,
                        slice.steps.back(),
                        route.size(),
                        slice.estimated_total_turns,
                        slice.stop_after_slice);
                    LogMsg(2, "Auto-Travel turn %d: resuming from 0x%llx (%zu steps remaining), dispatching %zu steps.",
                           g_controller.turns_elapsed(),
                           static_cast<unsigned long long>(cur_spot),
                           route.size(),
                           slice.steps.size());
                    return;
                }
                case auto_travel::FreeCursorAction::None:
                    break;
            }
        }
    } else if (cfg.enabled && !panel_open &&
               IsPlausibleGuestPtr(troop) && IsPlausibleGuestPtr(cur_spot) &&
               !IsTroopAlreadyMoved(troop) && IsTurnBasedMovement()) {
        const ConfirmTrigger confirm = CheckConfirmTrigger(false);
        if (confirm.triggered) {
            if (confirm.pointer_mode) {
                RefreshCursorHoverFromPointer(c, true);
            }
            const uint64_t hovered = GetHoveredSpot();
            if (IsPlausibleGuestPtr(hovered) && hovered != cur_spot) {
                InvalidateHoverCache();
                UpdateHoverPreviewIfChanged(c, troop, cur_spot, hovered, cfg);
                const int move_limit = GetMoveLimit(c);
                const bool is_multi_turn =
                    !g_cachedHoverOccupiedByPlayer &&
                    g_cachedHoverReachable &&
                    g_cachedHoverCanDispatchSlice1 &&
                    g_cachedHoverSteps > static_cast<size_t>(move_limit);
                if (is_multi_turn) {
                    if (OpenNativeTravelDialog(c, phase_seq, troop, cur_spot, hovered, DialogMode::FreeCursor)) {
                        return;
                    }
                }
            }
        }
    }

    CallOriginalProcFn(c, kFnFreeCursorTick);
}

void Hook_SelectRouteTick(Ctx* c, void*) {
    const uint64_t select_proc = c->x[0];
    const uint64_t phase_seq = ReadU64(g_api->main_base + kBssProcGmapPhaseSeq);
    const auto cfg = GetTravelConfig();
    const bool panel_open = IsPanelVisible();

    if (g_confirmDialog.open) {
        return;
    }
    if (g_confirmDialog.result != DialogResult::None && g_confirmDialog.mode == DialogMode::SelectMove) {
        const DialogResult res = g_confirmDialog.result;
        const uint64_t dest = g_confirmDialog.dest_spot;
        const uint64_t expected_start = g_confirmDialog.start_spot;
        g_confirmDialog = {};

        const uint64_t dlg_troop = GetActiveOrTargetTroop(c, -1);
        const uint64_t dlg_cur = IsPlausibleGuestPtr(dlg_troop) ? ReadU64(dlg_troop + 0) : 0;
        if (res == DialogResult::Yes && IsPlausibleGuestPtr(phase_seq) &&
            IsPlausibleGuestPtr(dlg_cur) && dlg_cur == expected_start) {
            if (TryBeginAutoTravel(c, select_proc, phase_seq, dest, cfg)) {
                return;
            }
        }
        /* Consume the closing frame so B/A in dialog never exits ProcGmapSelectMove unintentionally. */
        return;
    }

    if (g_controller.IsActive()) {
        HandleCancelCheck(panel_open);
        CallOriginalProcFn(c, kFnSelectRouteTick);
        return;
    }

    const uint64_t troop = GetActiveOrTargetTroop(c, -1);
    const uint64_t cur_spot = IsPlausibleGuestPtr(troop) ? ReadU64(troop + 0) : 0;
    const int move_limit = GetMoveLimit(c);
    const bool turn_based = IsTurnBasedMovement();
    const bool map_ready =
        cfg.enabled &&
        turn_based &&
        IsPlausibleGuestPtr(phase_seq) &&
        ReadU32(phase_seq + 152) == 0 &&
        IsPlausibleGuestPtr(troop) &&
        IsPlausibleGuestPtr(cur_spot);

    const ConfirmTrigger confirm = !panel_open ? CheckConfirmTrigger(true) : ConfirmTrigger{};
    if (confirm.triggered && map_ready) {
        if (confirm.pointer_mode) {
            RefreshCursorHoverFromPointer(c, false);
        }
        uint64_t target_spot = GetHoveredSpot();
        if (confirm.from_ui_button && !IsPlausibleGuestPtr(target_spot) &&
            GetTroopRouteLength(troop) > static_cast<size_t>(move_limit)) {
            target_spot = GetTroopRouteBack(troop);
        }

        UpdateHoverPreviewIfChanged(c, troop, cur_spot, target_spot, cfg);
        const bool is_multi_turn =
            IsPlausibleGuestPtr(target_spot) &&
            target_spot != cur_spot &&
            !g_cachedHoverOccupiedByPlayer &&
            g_cachedHoverReachable &&
            g_cachedHoverCanDispatchSlice1 &&
            g_cachedHoverSteps > static_cast<size_t>(move_limit);

        if (is_multi_turn) {
            if (!RouteVectorMatches(troop, g_cachedHoverRoute)) {
                AssignSpotRouteVector(c, troop, g_cachedHoverRoute);
            }
            if (OpenNativeTravelDialog(c, select_proc, troop, cur_spot, target_spot, DialogMode::SelectMove)) {
                return;
            }
        } else if (GetTroopRouteLength(troop) > static_cast<size_t>(move_limit)) {
            /* Clear any distant preview route so vanilla never executes a multi-turn route in 1 turn. */
            ClearSpotRouteVector(c, troop);
        }
    }

    CallOriginalProcFn(c, kFnSelectRouteTick);

    if (cfg.enabled &&
        turn_based &&
        (ReadU16(select_proc + 136) & 0x80u) == 0 &&
        IsPlausibleGuestPtr(phase_seq) &&
        ReadU32(phase_seq + 152) == 0) {
        const uint64_t fresh_troop = GetActiveOrTargetTroop(c, -1);
        const uint64_t fresh_cur = IsPlausibleGuestPtr(fresh_troop) ? ReadU64(fresh_troop + 0) : 0;
        const uint64_t fresh_hovered = GetHoveredSpot();
        UpdateHoverPreviewIfChanged(c, fresh_troop, fresh_cur, fresh_hovered, cfg);

        const int fresh_limit = GetMoveLimit(c);
        const bool fresh_multi =
            IsPlausibleGuestPtr(fresh_troop) &&
            IsPlausibleGuestPtr(fresh_cur) &&
            IsPlausibleGuestPtr(fresh_hovered) &&
            fresh_hovered != fresh_cur &&
            !g_cachedHoverOccupiedByPlayer &&
            g_cachedHoverReachable &&
            g_cachedHoverCanDispatchSlice1 &&
            g_cachedHoverSteps > static_cast<size_t>(fresh_limit);

        if (fresh_multi) {
            if (!RouteVectorMatches(fresh_troop, g_cachedHoverRoute)) {
                AssignSpotRouteVector(c, fresh_troop, g_cachedHoverRoute);
            }
        } else if (IsPlausibleGuestPtr(fresh_hovered) &&
                   fresh_hovered != fresh_cur &&
                   GetTroopRouteLength(fresh_troop) > static_cast<size_t>(fresh_limit)) {
            ClearSpotRouteVector(c, fresh_troop);
        }
    }
}

void Hook_MoveTick(Ctx* c, void*) {
    if (g_controller.IsActive()) {
        HandleCancelCheck(IsPanelVisible());
    }
    CallOriginalProcFn(c, kFnMoveTick);
}

void Hook_ArrivalEventTick(Ctx* c, void*) {
    const auto cfg = GetTravelConfig();
    if (g_controller.IsActive() && cfg.stop_at_events) {
        if (CallGuest(c, kFnCheckSpotStoryEvent, nullptr, 0) != 0) {
            g_confirmDialog = {};
            g_controller.Cancel(auto_travel::StopReason::EventOrTalk);
            LogMsg(2, "Auto-Travel stopped: spot story event triggered.");
        }
    }
    CallOriginalProcFn(c, kFnArrivalEventTick);
}

void Hook_DangerHandler(Ctx* c, void*) {
    const auto cfg = GetTravelConfig();
    if (g_controller.IsActive() && cfg.stop_before_enemy) {
        const uint64_t troop = GetActiveOrTargetTroop(c, g_controller.troop_id());
        const uint64_t cur_spot = GetTroopPostMoveSpot(troop);
        if (IsPlausibleGuestPtr(cur_spot) && IsPlayerTroopTargetedByEnemy(cur_spot)) {
            g_confirmDialog = {};
            g_controller.Cancel(auto_travel::StopReason::CombatOrDanger);
            LogMsg(2, "Auto-Travel stopped: enemy troop targeting current spot 0x%llx.",
                   static_cast<unsigned long long>(cur_spot));
        }
    }
    CallOriginalProcFn(c, kFnDangerHandler);
}

void Hook_OpenSpotMenu(Ctx* c, void*) {
    const uint64_t phase_seq = c->x[0];
    if (g_controller.IsActive()) {
        const uint64_t troop = GetActiveOrTargetTroop(c, g_controller.troop_id());
        const uint64_t cur_spot = GetTroopPostMoveSpot(troop);
        if (!IsPlausibleGuestPtr(cur_spot)) {
            g_controller.Cancel(auto_travel::StopReason::StateInvalid);
        } else if (cur_spot == g_controller.dest_spot()) {
            g_controller.Cancel(auto_travel::StopReason::Arrived);
            LogMsg(2, "Auto-Travel arrived at destination 0x%llx.",
                   static_cast<unsigned long long>(cur_spot));
        } else if (g_controller.stop_after_slice() != auto_travel::StopReason::None) {
            const auto reason = g_controller.stop_after_slice();
            g_controller.Cancel(reason);
            LogMsg(2, "Auto-Travel stopped before obstacle: %s.",
                   auto_travel::StopReasonToString(reason));
        } else if (IsTurnBasedMovement()) {
            const int other_unmoved = CountOtherUnmovedPlayerTroops(c, troop);
            if (other_unmoved > 0) {
                g_controller.Cancel(auto_travel::StopReason::OtherCorpsNeedOrders);
                LogMsg(2, "Auto-Travel stopped: %d other player corps still need orders.", other_unmoved);
            } else {
                /* Skip intermediate GmapSpotMenu and advance straight to Label 7 (PostMoveTurnEndCheck). */
                WriteU32(phase_seq + 208, 1u);
                WriteU32(phase_seq + 152, kPhaseLabelPostMoveTurn);
                LogMsg(2, "Auto-Travel intermediate spot 0x%llx -> advancing to turn end.",
                       static_cast<unsigned long long>(cur_spot));
                return;
            }
        }
    }
    CallOriginalProcFn(c, kFnOpenSpotMenu);
}

void Hook_SpotStoryEventTick(Ctx* c, void*) {
    const auto cfg = GetTravelConfig();
    if (g_controller.IsActive() && cfg.stop_at_events) {
        if (CallGuest(c, kFnCheckSpotStoryEvent, nullptr, 0) != 0) {
            g_confirmDialog = {};
            g_controller.Cancel(auto_travel::StopReason::EventOrTalk);
            LogMsg(2, "Auto-Travel stopped: spot story event triggered.");
        }
    }
    CallOriginalProcFn(c, kFnSpotStoryEventTick);
}

void Hook_TalkEventHandler(Ctx* c, void*) {
    const auto cfg = GetTravelConfig();
    if (g_controller.IsActive() && cfg.stop_at_events) {
        const uint64_t troop = GetActiveOrTargetTroop(c, g_controller.troop_id());
        const uint64_t cur_spot = GetTroopPostMoveSpot(troop);
        if (IsPlausibleGuestPtr(cur_spot)) {
            uint64_t spot_arg[1] = { cur_spot };
            if (CallGuest(c, kFnCheckSpotTalkEvent, spot_arg, 1) != 0) {
                g_confirmDialog = {};
                g_controller.Cancel(auto_travel::StopReason::EventOrTalk);
                LogMsg(2, "Auto-Travel stopped: spot talk event triggered at 0x%llx.",
                       static_cast<unsigned long long>(cur_spot));
            }
        }
    }
    CallOriginalProcFn(c, kFnTalkEventHandler);
}

struct ScopedSuppressTurnEndConfirm {
    uint64_t val_addr = 0;
    uint32_t saved_val = 0;
    bool active = false;

    ScopedSuppressTurnEndConfirm(Ctx* c, bool enable_suppress) {
        if (!enable_suppress) {
            return;
        }
        const uint64_t holder = ReadU64(g_api->main_base + kBssGmapConstHolder);
        if (!IsPlausibleGuestPtr(holder)) {
            return;
        }
        const uint64_t table = ReadU64(holder + 48);
        if (!IsPlausibleGuestPtr(table)) {
            return;
        }
        uint64_t key_arg[1] = { 0x1bu }; /* 環境_GMAPターン終了確認 */
        const uint64_t key_ptr = CallGuest(c, kFnGetConfigKeyById, key_arg, 1);
        if (!IsPlausibleGuestPtr(key_ptr)) {
            return;
        }
        uint64_t lookup_args[2] = { table, key_ptr };
        const uint64_t entry = CallGuest(c, kFnLookupConst, lookup_args, 2);
        if (!IsPlausibleGuestPtr(entry)) {
            return;
        }
        const uint64_t candidate = entry + 32;
        if (SafeMapped(candidate, 4)) {
            const uint32_t cur = ReadU32(candidate, 0);
            if (cur == 1) {
                val_addr = candidate;
                saved_val = cur;
                WriteU32(val_addr, 0);
                active = true;
            }
        }
    }

    ~ScopedSuppressTurnEndConfirm() {
        if (active && val_addr != 0) {
            WriteU32(val_addr, saved_val);
        }
    }
};

void Hook_PostMoveTurnEndCheck(Ctx* c, void*) {
    const auto cfg = GetTravelConfig();
    bool suppress_confirm = false;

    if (g_controller.IsActive()) {
        const uint64_t troop = GetActiveOrTargetTroop(c, g_controller.troop_id());
        const uint64_t cur_spot = GetTroopPostMoveSpot(troop);
        if (!IsPlausibleGuestPtr(cur_spot)) {
            g_controller.Cancel(auto_travel::StopReason::StateInvalid);
        } else if (cur_spot == g_controller.dest_spot()) {
            g_controller.Cancel(auto_travel::StopReason::Arrived);
            LogMsg(2, "Auto-Travel arrived at destination 0x%llx.",
                   static_cast<unsigned long long>(cur_spot));
        } else if (g_controller.stop_after_slice() != auto_travel::StopReason::None) {
            const auto reason = g_controller.stop_after_slice();
            g_controller.Cancel(reason);
            LogMsg(2, "Auto-Travel stopped before obstacle: %s.",
                   auto_travel::StopReasonToString(reason));
        } else if (cfg.auto_end_turn) {
            const int other_unmoved = CountOtherUnmovedPlayerTroops(c, troop);
            if (other_unmoved == 0) {
                suppress_confirm = true;
                g_controller.MarkAwaitingNextTurn();
                LogMsg(2, "Auto-Travel suppressing turn-end prompt; advancing to TurnEnd.");
            }
        }
    }

    ScopedSuppressTurnEndConfirm guard(c, suppress_confirm);
    CallOriginalProcFn(c, kFnPostMoveTurnEndCheck);
}

bool TryInstallProcDescPatch(
    uint64_t guard_rva,
    uint64_t slot_rva,
    uint64_t expected_fn_rva,
    uint64_t thunk_addr,
    const char* name) {
    const uint64_t base = g_api->main_base;
    if (!SafeMapped(base + guard_rva, 1) || !SafeMapped(base + slot_rva, 8)) {
        return false;
    }
    if ((ReadU8(base + guard_rva) & 1u) == 0) {
        return false;
    }
    const uint64_t current = ReadU64(base + slot_rva);
    const uint64_t expected = base + expected_fn_rva;
    if (current == thunk_addr) {
        return true;
    }
    if (current != expected) {
        LogMsg(1, "Auto-Travel skipped %s patch: unexpected slot value 0x%llx != 0x%llx.",
               name,
               static_cast<unsigned long long>(current),
               static_cast<unsigned long long>(expected));
        return false;
    }
    WriteU64(base + slot_rva, thunk_addr);
    return true;
}

void TryLazyPatchTables() {
    if (!g_patchedPhaseSeq) {
        const uint8_t g = ReadU8(g_api->main_base + kDescPhaseSeqGuard);
        if ((g & 1u) != 0) {
            const bool a = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotFreeCursorTick, kFnFreeCursorTick, g_thunkFreeCursorTick, "FreeCursorTick");
            const bool f = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotArrivalEventTick, kFnArrivalEventTick, g_thunkArrivalEventTick, "ArrivalEventTick");
            const bool b = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotDangerHandler, kFnDangerHandler, g_thunkDangerHandler, "DangerHandler");
            const bool m = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotOpenSpotMenu, kFnOpenSpotMenu, g_thunkOpenSpotMenu, "OpenSpotMenu");
            const bool s = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotSpotStoryEventTick, kFnSpotStoryEventTick, g_thunkSpotStoryEventTick, "SpotStoryEventTick");
            const bool d = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotPostMoveTurnEnd, kFnPostMoveTurnEndCheck, g_thunkPostMoveTurnEnd, "PostMoveTurnEndCheck");
            const bool e = TryInstallProcDescPatch(kDescPhaseSeqGuard, kSlotTalkEventHandler, kFnTalkEventHandler, g_thunkTalkEventHandler, "TalkEventHandler");
            g_patchedPhaseSeq = (a && f && b && m && s && d && e);
            if (g_patchedPhaseSeq) {
                LogMsg(2, "Auto-Travel hooked ProcGmapPhaseSeq descriptor table.");
            }
        }
    }
    if (!g_patchedSelectMove) {
        const uint8_t g = ReadU8(g_api->main_base + kDescSelectMoveGuard);
        if ((g & 1u) != 0) {
            g_patchedSelectMove = TryInstallProcDescPatch(
                kDescSelectMoveGuard, kSlotSelectRouteTick, kFnSelectRouteTick, g_thunkSelectRouteTick, "SelectRouteTick");
            if (g_patchedSelectMove) {
                LogMsg(2, "Auto-Travel hooked ProcGmapSelectMove descriptor table.");
            }
        }
    }
    if (!g_patchedMove) {
        const uint8_t g = ReadU8(g_api->main_base + kDescMoveGuard);
        if ((g & 1u) != 0) {
            g_patchedMove = TryInstallProcDescPatch(
                kDescMoveGuard, kSlotMoveTick, kFnMoveTick, g_thunkMoveTick, "MoveTick");
            if (g_patchedMove) {
                LogMsg(2, "Auto-Travel hooked ProcGmapMove descriptor table.");
            }
        }
    }
}

void OnFrame(Ctx*, void*) {
    if (!g_patchedPhaseSeq || !g_patchedSelectMove || !g_patchedMove) {
        TryLazyPatchTables();
    }

    if (!IsOnActiveWorldMap()) {
        if (g_confirmDialog.open || g_confirmDialog.result != DialogResult::None) {
            g_confirmDialog = {};
        }
        if (g_cachedHoverTroop != 0 || g_cachedHoverCur != 0 || g_cachedHoverDest != 0) {
            InvalidateHoverCache();
        }
        if (g_controller.IsActive()) {
            g_controller.Cancel(auto_travel::StopReason::LeftWorldMap);
            LogMsg(2, "Auto-Travel stopped: left world map.");
        }
        return;
    }

    if (!g_controller.IsActive()) {
        return;
    }

    HandleCancelCheck(IsPanelVisible());
}

bool ValidateRuntime() {
    if (!g_api || g_api->version < 2) {
        return false;
    }
    if (!g_api->game_id || std::strcmp(g_api->game_id, "fefw") != 0) {
        LogMsg(0, "Auto-Travel declined: unexpected game_id.");
        return false;
    }
    if (!g_api->call_guest || !g_api->is_mapped || !g_api->on_frame ||
        !g_api->is_function || !g_api->make_function) {
        LogMsg(0, "Auto-Travel declined: required NxModApi callbacks missing.");
        return false;
    }

    const uint64_t base = g_api->main_base;
    const uint64_t req_funcs[] = {
        kFnProcGmapPhaseSeqCreate,
        kFnFreeCursorTick,
        kFnArrivalEventTick,
        kFnDangerHandler,
        kFnOpenSpotMenu,
        kFnSpotStoryEventTick,
        kFnPostMoveTurnEndCheck,
        kFnTalkEventHandler,
        kFnSelectRouteTick,
        kFnMoveTick,
        kFnCreateYesNoDialog,
        kFnBasicDialogOpen,
        kFnVectorAssignSpotPtr,
        kFnCursorUpdate,
        kFnSpotGetKind,
        kFnSpotCanPassGate,
        kFnSpotNeedsConfirm,
        kFnGetActiveTroop,
        kFnSetActiveTroopId,
        kFnPlayMoveDecideSfx,
        kFnCheckSpotStoryEvent,
        kFnCheckSpotTalkEvent,
        kFnHashString,
        kFnLookupConst,
        kFnGetConfigKeyById
    };
    for (uint64_t rva : req_funcs) {
        if (!g_api->is_function(base + rva)) {
            LogMsg(0, "Auto-Travel declined: RVA 0x%llx is not a lifted function (unsupported game update).",
                   static_cast<unsigned long long>(rva));
            return false;
        }
    }

    const uint64_t req_vtables[] = {
        kVtProcGmapPhaseSeq,
        kVtProcGmapSelectMove,
        kVtProcGmapMove
    };
    for (uint64_t rva : req_vtables) {
        if (!g_api->is_mapped(base + rva, 64)) {
            LogMsg(0, "Auto-Travel declined: vtable 0x%llx unmapped.",
                   static_cast<unsigned long long>(rva));
            return false;
        }
    }

    if (!g_api->is_mapped(base + kStrGmapGateDisabled, 16) ||
        !g_api->is_mapped(base + kStrGmapBaseMove, 16) ||
        !g_api->is_mapped(base + kStrMultiCorpsCount, 16) ||
        !g_api->is_mapped(base + kBssSpotMgr, 8) ||
        !g_api->is_mapped(base + kBssSelectMoveUiPtr, 8) ||
        !g_api->is_mapped(base + kDescPhaseSeqGuard, 16) ||
        !g_api->is_mapped(base + kDescSelectMoveGuard, 16) ||
        !g_api->is_mapped(base + kDescMoveGuard, 16)) {
        LogMsg(0, "Auto-Travel declined: expected BSS/RO ranges unmapped.");
        return false;
    }

    return true;
}

}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    g_api = api;
    if (!ValidateRuntime()) {
        return 1;
    }

    g_thunkFreeCursorTick = g_api->make_function(Hook_FreeCursorTick, nullptr);
    g_thunkArrivalEventTick = g_api->make_function(Hook_ArrivalEventTick, nullptr);
    g_thunkDangerHandler = g_api->make_function(Hook_DangerHandler, nullptr);
    g_thunkOpenSpotMenu = g_api->make_function(Hook_OpenSpotMenu, nullptr);
    g_thunkSpotStoryEventTick = g_api->make_function(Hook_SpotStoryEventTick, nullptr);
    g_thunkPostMoveTurnEnd = g_api->make_function(Hook_PostMoveTurnEndCheck, nullptr);
    g_thunkTalkEventHandler = g_api->make_function(Hook_TalkEventHandler, nullptr);
    g_thunkSelectRouteTick = g_api->make_function(Hook_SelectRouteTick, nullptr);
    g_thunkMoveTick = g_api->make_function(Hook_MoveTick, nullptr);

    g_thunkFnNoop = g_api->make_function(ThunkFnNoop, nullptr);
    g_thunkFnReturnZero = g_api->make_function(ThunkFnReturnZero, nullptr);
    g_thunkFnCloneToBuf = g_api->make_function(ThunkFnCloneToBuf, nullptr);
    g_thunkFnInvokeYes = g_api->make_function(ThunkFnInvokeYes, nullptr);
    g_thunkFnInvokeNo = g_api->make_function(ThunkFnInvokeNo, nullptr);

    if (!g_thunkFreeCursorTick || !g_thunkArrivalEventTick || !g_thunkDangerHandler ||
        !g_thunkOpenSpotMenu || !g_thunkSpotStoryEventTick || !g_thunkPostMoveTurnEnd ||
        !g_thunkTalkEventHandler || !g_thunkSelectRouteTick || !g_thunkMoveTick ||
        !g_thunkFnNoop || !g_thunkFnReturnZero || !g_thunkFnCloneToBuf ||
        !g_thunkFnInvokeYes || !g_thunkFnInvokeNo) {
        LogMsg(0, "Auto-Travel declined: make_function exhausted runtime slots.");
        return 1;
    }

    InitDialogFunctionTables();
    TryLazyPatchTables();
    g_api->on_frame(OnFrame, nullptr);

    LogMsg(2, "Just Take Me There! (Auto-Travel) v2.1.0 initialized (native world-map integration; Cancel: B).");
    return 0;
}
