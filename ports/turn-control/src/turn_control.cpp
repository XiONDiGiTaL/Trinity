// SPDX-License-Identifier: GPL-3.0-or-later
// Turn Control (menu edition) for Fire Emblem: Fortune's Weave on the PC recompilations (nxrt code-mod API): EmblemWeave,
// Obelisk Chamber, fefw-recomp.
//
// Freeze the turns before the current objective's deadline, move turns back or forward, undo, and make the once-a-week
// facilities usable again. The menu is the runtime's: EmblemWeave's Mods window (its mod API 4: F8, or the F1 menu's Mods
// tab), Obelisk Chamber's list screen (+ > System > Turn Control), or else entries in the game's System menu (mod API 2).
// The keyboard keys and the controller combo work everywhere.
// Written from scratch; it does not contain code from other mods.
//
// How the game keeps time (game update 1.1.0, found by reading the running game):
//   *(main + 0x222e310) = game::GameSchedule's implementation object (its vtable is main + 0x1fdf3a0)
//     +0x08 current date, +0x14 the objective's deadline; each 6 x u16 {year, month, day, hour, minute, second}
//     +0x2c f32 fraction of a second, +0x30 s32 clock rate: the per-frame ticker (main+0x870f40) adds rate x frame time to the
//     fraction and moves the seconds on; with rate 0 it does nothing. Freeze sets the rate to 0 (writing the date back every
//     frame instead made animations stutter), and still puts the date back after explicit jumps (resting, battles).
//   One turn is 6 in-game hours, so turns left = ceil((deadline - now) / 6 h). Moving turns changes only the current date
//   (the deadline and the story's own dates are left alone).
//
// Weekly facilities: see the Facility table below.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>

#include <nxrt/mod_api.h>

namespace {

const NxModApi* g_api = nullptr;
uint64_t g_main = 0;
bool g_has_panel = false;
bool g_vars_ok = false;   // the game's variable lookup is usable (weekly tools)
char g_ini[1024];

constexpr uint64_t kSchedule = 0x222e310;      // pointer to game::GameSchedule's implementation
constexpr uint64_t kScheduleVtable = 0x1fdf3a0;
constexpr int kHoursPerTurn = 6;

// Game variables (GameData/Variable.bin): key = main+0x7ac700(name) (FNV-1 64 of the UTF-8 name),
// entry = main+0x65cd00(*(*(main+0x220ab10)+0x30), &key), value = s32 at entry+0x20.
constexpr uint64_t kVarMgr = 0x220ab10;
constexpr uint64_t fnVarFind = 0x65cd00;
// Weekly facilities: each keeps the date it was last used (yyyymmdd, e.g. 14490429) in 拠点_<facility>_日時;
// the facility is available again once a new week has begun since that date. 0 = never used (plays the tutorial),
// so a reset writes a date one year back instead.
// Found by diffing every game variable before/after a temple service (only 拠点_奉仕_日時 and 実績_奉仕回数 changed).
struct Facility { const char* var; const char* label; };
const Facility kFacilities[] = {
    {"拠点_奉仕_日時", "Service"},  {"拠点_訓練_日時", "Training"}, {"拠点_食事_日時", "Meal"},
    {"拠点_風呂_日時", "Bath"},     {"拠点_劇場_日時", "Theater"},  {"拠点_占い_日時", "Fortune"},
    {"拠点_止木_日時", "Perch"},    {"拠点_軍針_日時", "Compass"},
};
constexpr int kNumFacilities = sizeof(kFacilities) / sizeof(kFacilities[0]);


void logf(int level, const char* fmt, ...) {
    char buf[400];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    g_api->log(g_api, level, buf);
}
bool mapped(uint64_t a, uint64_t n) { return a && g_api->is_mapped(a, n); }
template <class T> T peek(uint64_t a) { T v; memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }
template <class T> void poke(uint64_t a, const T& v) { memcpy(reinterpret_cast<void*>(a), &v, sizeof v); }

// ---- calendar ------------------------------------------------------------------------------------------------------------------
struct GameDate { uint16_t year, month, day, hour, minute, second; };
static_assert(sizeof(GameDate) == 12, "the game stores 6 x u16");

bool valid(const GameDate& d) {
    return d.year > 1000 && d.year < 3000 && d.month >= 1 && d.month <= 12 && d.day >= 1 && d.day <= 31 && d.hour < 24 &&
           d.minute < 60 && d.second < 60;
}
bool same(const GameDate& a, const GameDate& b) { return !memcmp(&a, &b, sizeof a); }

// days since 1970-01-01 for a Gregorian date, and back (days-from-civil, public-domain algorithm)
int64_t day_number(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void from_day_number(int64_t z, int* y, int* m, int* d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}
int64_t to_seconds(const GameDate& t) { return ((day_number(t.year, t.month, t.day) * 24 + t.hour) * 60 + t.minute) * 60 + t.second; }
GameDate from_seconds(int64_t s) {
    int64_t days = s / 86400, rest = s % 86400;
    if (rest < 0) { rest += 86400; days--; }
    int y, m, d; from_day_number(days, &y, &m, &d);
    return GameDate{(uint16_t)y, (uint16_t)m, (uint16_t)d, (uint16_t)(rest / 3600), (uint16_t)(rest / 60 % 60), (uint16_t)(rest % 60)};
}

// ---- the game's schedule ---------------------------------------------------------------------------------------------------------
uint64_t schedule() {
    if (!mapped(g_main + kSchedule, 8)) return 0;
    uint64_t p = peek<uint64_t>(g_main + kSchedule);
    if (!mapped(p, 0x20) || peek<uint64_t>(p) != g_main + kScheduleVtable) return 0;
    return p;
}
bool read_clock(GameDate* now, GameDate* deadline) {
    uint64_t p = schedule();
    if (!p) return false;
    *now = peek<GameDate>(p + 0x08);
    *deadline = peek<GameDate>(p + 0x14);
    return valid(*now);
}
int turns_left(const GameDate& now, const GameDate& deadline) {
    if (!valid(deadline)) return -1;
    int64_t s = to_seconds(deadline) - to_seconds(now);
    const int64_t turn = kHoursPerTurn * 3600;
    return s <= 0 ? 0 : (int)((s + turn - 1) / turn);
}

// The schedule's class info from the game's RTTI (game::(anonymous)::Impl at its 1.1.0 address): proves the build is one this mod
// knows. Other builds move these addresses and the mod declines instead of writing to the wrong place.
constexpr uint64_t kScheduleTypeinfo = 0x1fdf408;
bool known_build() {
    uint64_t vt = g_main + kScheduleVtable;
    if (!mapped(vt - 8, 8) || peek<uint64_t>(vt - 8) != g_main + kScheduleTypeinfo) return false;
    uint64_t ti = g_main + kScheduleTypeinfo;
    if (!mapped(ti + 8, 8)) return false;
    uint64_t name = peek<uint64_t>(ti + 8);
    if (!mapped(name, 27)) return false;
    return !strcmp(reinterpret_cast<const char*>(name), "N4game12_GLOBAL__N_14ImplE");
}

// ---- state -----------------------------------------------------------------------------------------------------------------------
// Requests from the panel or hotkeys; the game thread carries them out in on_frame.
volatile LONG g_req_turns = 0;    // != 0: get this many turns back (negative: move forward); swapped out atomically
int g_edit_turns = 0;             // the editor's value (panel)
volatile bool g_req_undo = false;
volatile bool g_req_safe = false;  // the request comes from a key/combo: never use up the last turn
volatile int g_freeze = 0;        // the switch
volatile bool g_dirty = false;

int g_keep_freeze = 0;            // settings: start with freeze on
volatile int g_unlimited_facilities = 0;   // settings: keep every facility available
volatile int g_fac_state[kNumFacilities];  // -1 not found / 0 available / 1 used this week (since Sunday; for the panel)
volatile LONG g_fac_reset_req = 0;         // bit per facility: reset now (panel -> frame thread, atomic)

int g_vk_freeze = VK_F6, g_vk_back = VK_F7, g_vk_fwd = VK_F5;   // hotkeys (runtimes without the Mods window, or both)
int g_hotkeys = 1;

bool g_frozen_valid = false;
GameDate g_hold = {}, g_hold_deadline = {};
GameDate g_undo_to = {}, g_undo_from = {}, g_undo_deadline = {};
bool g_undo_valid = false;

// what the panel shows (written by the game thread)
volatile int g_seen_ok = 0, g_seen_turns = -1;
GameDate g_seen_now = {}, g_seen_deadline = {};
char g_status[160] = "";
SRWLOCK g_seen_lock = SRWLOCK_INIT;   // g_seen_* and g_status (the panel reads them on the present thread)

void set_status(const char* fmt, ...) {
    char tmp[sizeof g_status];
    va_list ap; va_start(ap, fmt); vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    AcquireSRWLockExclusive(&g_seen_lock);
    memcpy(g_status, tmp, sizeof tmp);
    ReleaseSRWLockExclusive(&g_seen_lock);
    g_api->log(g_api, 2, tmp);
}

void write_now(const GameDate& t) { if (uint64_t p = schedule()) poke(p + 0x08, t); }

void get_turns_back(int turns) {
    if (!turns) return;
    GameDate now, dl;
    if (!read_clock(&now, &dl)) { set_status("[Turns] no game clock yet (load a save first)"); return; }
    GameDate t = from_seconds(to_seconds(now) - (int64_t)turns * kHoursPerTurn * 3600);
    if (!valid(t)) return;
    if (g_req_safe && turns < 0 && turns_left(now, dl) >= 0 && turns_left(t, dl) < 1) {
        set_status("[Turns] not moving forward: that would use up the last turn before the deadline");
        return;
    }
    g_undo_from = t; g_undo_to = now; g_undo_deadline = dl; g_undo_valid = true;
    write_now(t);
    if (g_freeze) { g_hold = t; g_hold_deadline = dl; g_frozen_valid = true; }
    set_status("[Turns] %+d turn%s: %d/%d %02d:00 -> %d/%d %02d:00, %d turns left", turns, turns == 1 || turns == -1 ? "" : "s",
               now.month, now.day, now.hour, t.month, t.day, t.hour, turns_left(t, dl));
}

void undo() {
    GameDate now, dl;
    if (!g_undo_valid || !read_clock(&now, &dl)) return;
    if (!same(dl, g_undo_deadline)) {
        // another objective (a save was loaded, or the story moved on): the stored dates belong to it
        g_undo_valid = false;
        set_status("[Turns] nothing to undo: the objective has changed since the last change");
        return;
    }
    if (!same(now, g_undo_from)) {
        // time has moved on since, or a save of the same objective was loaded: undo only the amount we changed
        int64_t back = to_seconds(g_undo_to) - to_seconds(g_undo_from);
        g_undo_to = from_seconds(to_seconds(now) + back);
    }
    write_now(g_undo_to);
    if (g_freeze) { g_hold = g_undo_to; g_hold_deadline = dl; }
    g_undo_valid = false;
    set_status("[Turns] undone: %d turns left", turns_left(g_undo_to, dl));
}

uint32_t g_saved_rate = 0;        // the clock rate freeze took away (0 = none)

void stop_clock(uint64_t p) {
    uint32_t rate = peek<uint32_t>(p + 0x30);
    if (rate) { g_saved_rate = rate; poke<uint32_t>(p + 0x30, 0); }
}
void restart_clock() {
    uint64_t p = schedule();
    if (p && g_saved_rate && peek<uint32_t>(p + 0x30) == 0) poke<uint32_t>(p + 0x30, g_saved_rate);
    g_saved_rate = 0;
}

void freeze_step() {
    GameDate now, dl;
    if (!read_clock(&now, &dl)) { g_frozen_valid = false; return; }
    stop_clock(schedule());
    if (!g_frozen_valid || !same(dl, g_hold_deadline)) {
        // just switched on, or a new objective: hold this moment
        g_hold = now; g_hold_deadline = dl; g_frozen_valid = true;
        return;
    }
    if (same(now, g_hold)) return;
    int64_t passed = to_seconds(now) - to_seconds(g_hold);
    if (passed > 0 && passed <= 14 * 86400) write_now(g_hold);   // time jumped on (rest, battle): put it back
    else g_hold = now;                                            // a save was loaded, or the date was set back: hold that
}

bool key_pressed(int vk, bool* was) {
    // not with Shift: Shift+F5 / Shift+F9 are Quick Save's
    bool down = vk && (GetAsyncKeyState(vk) & 0x8000) && !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
    bool edge = down && !*was;
    *was = down;
    return edge;
}
bool game_has_focus() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

// ---- controller (XInput, read by the mod itself: works on any runtime) -----------------------------------------------------------
// Hold both triggers (LT + RT, the Switch's ZL + ZR, as in the emulator cheats) and press the D-pad:
// Down = freeze, Up = unfreeze, Left = one turn back, Right = one turn forward.
struct XPad { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
struct XState { uint32_t packet; XPad pad; };
typedef uint32_t(WINAPI* XInputGetStateFn)(uint32_t, XState*);
XInputGetStateFn g_xinput = nullptr;
int g_pad = 1;                        // settings: controller combo on/off
constexpr uint16_t kPadUp = 0x0001, kPadDown = 0x0002, kPadLeft = 0x0004, kPadRight = 0x0008;
constexpr uint8_t kTrigger = 100;   // of 255: a trigger counts as held

void load_xinput() {
    const char* dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    for (const char* d : dlls)
        if (HMODULE m = LoadLibraryA(d)) {
            g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(m, "XInputGetState"));
            if (g_xinput) return;
        }
}
// D-pad buttons of every connected pad that has both triggers held
uint16_t pad_combo() {
    if (!g_xinput) return 0;
    uint16_t b = 0;
    for (uint32_t i = 0; i < 4; i++) {
        XState st = {};
        if (g_xinput(i, &st) == 0 && st.pad.lt >= kTrigger && st.pad.rt >= kTrigger) b |= st.pad.buttons;
    }
    return b & (kPadUp | kPadDown | kPadLeft | kPadRight);
}
void poll_pad() {
    static uint16_t last = 0;
    uint16_t b = pad_combo(), pressed = b & ~last;
    last = b;
    if (pressed & kPadDown && !g_freeze) { g_freeze = 1; g_dirty = true; set_status("[Turns] freeze ON (controller)"); }
    if (pressed & kPadUp && g_freeze) { g_freeze = 0; g_dirty = true; set_status("[Turns] freeze OFF (controller)"); }
    if (pressed & kPadLeft) { g_req_safe = true; InterlockedExchange(&g_req_turns, 1); }
    if (pressed & kPadRight) { g_req_safe = true; InterlockedExchange(&g_req_turns, -1); }
}

void save_settings();

uint64_t g_var_key = 0;
uint64_t var_entry(Ctx* c, const char* name) {
    if (!mapped(g_main + kVarMgr, 8)) return 0;
    uint64_t vm = peek<uint64_t>(g_main + kVarMgr);
    if (!mapped(vm + 0x30, 8)) return 0;
    uint64_t vars = peek<uint64_t>(vm + 0x30);
    if (!mapped(vars, 8)) return 0;
    // the key is FNV-1 (64-bit) of the UTF-8 name, as main+0x7ac700 computes it; done here so no host pointer is handed to it
    uint64_t key = 0xcbf29ce484222325ull;
    for (const unsigned char* q = (const unsigned char*)name; *q; q++) key = (key * 0x100000001b3ull) ^ *q;
    g_var_key = key;
    uint64_t a2[2] = {vars, reinterpret_cast<uint64_t>(&g_var_key)};
    uint64_t e = g_api->call_guest(c, g_main + fnVarFind, a2, 2);
    return mapped(e, 0x24) ? e : 0;
}
uint64_t g_var_last = 0;
// The game's calendar is the Gregorian one (year 1449: 3/13 is a Tuesday there and in the game, Febrai has 28 days) and a week
// starts on Sunday, when the weekly facilities are free again. Used = its date (yyyymmdd) is this week's Sunday or later; a date
// after today counts as used too (the date was moved back with Turn Control).
bool used_this_week(int32_t v, const GameDate& today) {
    if (v <= 0) return false;
    const int y = v / 10000, m = v / 100 % 100, d = v % 100;
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    const int64_t t = day_number(today.year, today.month, today.day);
    const int64_t sunday = t - ((t + 4) % 7 + 7) % 7;   // 1970-01-01 was a Thursday (4 with Sunday = 0); t < 0 for 1449
    return day_number(y, m, d) >= sunday;
}
void keep_variables(Ctx* c) {
    uint32_t req = (uint32_t)g_fac_reset_req;
    uint64_t now = GetTickCount64();
    if (!req && !g_unlimited_facilities && now - g_var_last < 1000) return;
    if (!req && now - g_var_last < 250) return;
    g_var_last = now;
    if (req) req = (uint32_t)InterlockedExchange(&g_fac_reset_req, 0);
    // "used" date one year back: an earlier week, so the facility is free again; not 0, because 0 means
    // "never used" and the game would play the facility's first-time tutorial again
    GameDate today, dl;
    if (!read_clock(&today, &dl)) return;
    int32_t free_date = (today.year - 1) * 10000 + today.month * 100 + today.day;   // no 29 Febrai in the game's calendar
    for (int i = 0; i < kNumFacilities; i++) {
        uint64_t e = var_entry(c, kFacilities[i].var);
        if (!e) { g_fac_state[i] = -1; continue; }
        int32_t v = peek<int32_t>(e + 0x20);
        // only dates newer than the reset date: one reset earlier (an older free_date) is not written again every day
        if (v > free_date && (g_unlimited_facilities || (req & (1u << i)))) {
            poke<int32_t>(e + 0x20, free_date);
            logf(2, "[Turns] %s available again (was used %d)", kFacilities[i].label, v);
            v = free_date;
        }
        g_fac_state[i] = used_this_week(v, today) ? 1 : 0;
    }
}


// ---- the game's own menu (runtimes without the Mods window) --------------------------------------------------------------------
void key_name(int vk, char* out, size_t n);
// Obelisk Chamber (0.2.2 and later) has a mod API version 4 of its own: after the fields every runtime shares (up to free_mem) it
// has open_list, a list screen in the game's style opened from a menu item's confirm handler. EmblemWeave's version 4 has the Mods
// window in that place, so open_list is used only when the game runs as ObeliskChamber.exe. The layout below is Obelisk's
// (runtime/include/nxrt/mod_api.h there). Other runtimes with mod API 2 (EmblemWeave without the Mods window, fefw-recomp) get
// a sub menu of their own under System instead.
struct ObList {
    uint32_t size;
    int pages;
    const char* titles[3];
    int count;
    void* user;
    int (*page)(int row, void* user);
    void (*label)(int row, char* out, uint64_t n, void* user);
    void (*value)(int row, char* out, uint64_t n, void* user);
    void (*help)(int row, char* out, uint64_t n, void* user);
    uint32_t (*pick)(Ctx* c, int row, void* user);
    void (*back)(void* user);
    int (*side)(Ctx* c, int row, int dir, void* user);
};
typedef int (*ObOpenListFn)(Ctx* c, uint64_t item, const ObList* list);
ObOpenListFn g_open_list = nullptr;

// The game's System menu (update 1.1.0). The System entry of the + menu opens a sub menu in its confirm handler (vtable slot 25):
// that handler is wrapped, and after it has filled the sub menu a Turn Control entry is added before Return to Title. That entry
// opens Obelisk Chamber's list screen, or elsewhere a sub menu of its own with our entries, made the way the System entry makes its.
constexpr uint64_t kVtSystem = 0x2127818;      // SystemMenuItem_System
constexpr uint64_t kSystemConfirm = 0x188b930; // its confirm handler
constexpr uint64_t kVtMouseGuide = 0x2128ee8;  // a plain System menu item: our entries copy its vtable
constexpr uint64_t kVtExitTitle = 0x2129828;   // Return to Title
constexpr uint64_t kAllocate = 0x652310, kHeap = 0x2169fa8, kAddItem = 0x1714cc0;
constexpr uint64_t kOpenSubMenu = 0x171fa20;   // (menu root, &{parent entry, 1, 0}) -> a new sub menu, as the System entry opens its own
constexpr uint64_t kSetText = 0x1594ed0;       // (layout part, pane name, UTF-8): sets a text box to a plain string
constexpr uint64_t kPaneText = 0x1af52b4;      // "T_Txt", an entry's label pane
constexpr int kSlots = 71, kSlotText = 2, kSlotConfirm = 25, kSlotDecideSound = 41, kSlotRedraw = 55;
constexpr uint32_t kOpenedSubMenu = 10, kOpenedScreen = 9, kRefused = 1, kRedraw = 13;

enum { kItemList, kItemFreeze, kItemBack, kItemForward, kItemUndo, kItemReset, kItemKeep, kItemKinds };
uint64_t g_vt[kItemKinds][2 + kSlots];   // each entry kind's vtable: offset-to-top, type info, slots
uint64_t g_items[kItemKinds];            // the entries of the System menu as it is open now
char g_text[kItemKinds][96];
uint64_t g_prev_confirm = 0;             // what the System entry's slot held before (the game's handler, or the runtime's wrapper)
int g_menu_mode = 0;                     // 0 none, 1 the Obelisk list screen, 2 plain entries
int g_menu_wait = 0;
bool g_menu_done = false;

uint64_t guest(Ctx* c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0) {
    const uint64_t args[3] = {a0, a1, a2};
    return g_api->call_guest(c, fn, args, 3);
}
// Done on the game thread straight from the menu, so the labels drawn afterwards show the result.
void menu_turns(int turns, bool safe) { g_req_safe = safe; get_turns_back(turns); g_req_safe = false; }
void menu_reset(Ctx* c, uint32_t mask) { InterlockedOr(&g_fac_reset_req, (LONG)mask); g_var_last = 0; keep_variables(c); }
void menu_freeze() { g_freeze = !g_freeze; g_dirty = true; set_status("[Turns] freeze %s (menu)", g_freeze ? "ON" : "OFF"); }
int facilities_used() { int n = 0; for (int i = 0; i < kNumFacilities; i++) n += g_fac_state[i] == 1; return n; }

// -- Obelisk Chamber: the list screen, three tabs
const int kAmounts[] = {1, 4, 12};
int g_amount = 0;                        // index into kAmounts: "Get turns back"
enum { kRFreeze, kRTurn, kRBack, kREditor, kRUndo, kRResetAll, kRFac0, kRKeep = kRFac0 + kNumFacilities, kRStartFrozen, kRKeys,
       kRPad, kRCount };
int row_page(int row, void*) { return row < kRResetAll ? 0 : row < kRStartFrozen ? 1 : 2; }
void when(const GameDate& t, const GameDate& dl, char* out, uint64_t n) {
    int left = turns_left(t, dl);
    if (left >= 0) snprintf(out, (size_t)n, "%d/%d %02d:00, %d turn%s left", t.month, t.day, t.hour, left, left == 1 ? "" : "s");
    else snprintf(out, (size_t)n, "%d/%d %02d:00", t.month, t.day, t.hour);
}
void row_label(int row, char* out, uint64_t n, void*) {
    const char* t = "";
    switch (row) {
    case kRFreeze: t = "Freeze turns"; break;
    case kRTurn: t = "Turn back / forward"; break;
    case kRBack: t = "Get turns back"; break;
    case kREditor: t = "Turns editor (risky)"; break;
    case kRUndo: t = "Undo last change"; break;
    case kRResetAll: t = "Reset all facilities"; break;
    case kRKeep: t = "Keep facilities available"; break;
    case kRStartFrozen: t = "Freeze from game start"; break;
    case kRKeys: t = "Keyboard"; break;
    case kRPad: t = "Controller"; break;
    default: if (row >= kRFac0 && row < kRKeep) t = kFacilities[row - kRFac0].label;
    }
    snprintf(out, (size_t)n, "%s", t);
}
void row_value(int row, char* out, uint64_t n, void*) {
    GameDate now, dl;
    bool clock = read_clock(&now, &dl);
    out[0] = 0;
    switch (row) {
    case kRFreeze: snprintf(out, (size_t)n, "%s", g_freeze ? "On" : "Off"); break;
    case kRTurn: if (clock) when(now, dl, out, n); else snprintf(out, (size_t)n, "load a save"); break;
    case kRBack: snprintf(out, (size_t)n, kAmounts[g_amount] == 1 ? "+1 turn" : kAmounts[g_amount] == 4 ? "+4 (1 day)" : "+12 (3 days)"); break;
    case kREditor:
        if (!g_edit_turns || !clock) snprintf(out, (size_t)n, "%+d turns", g_edit_turns);
        else {
            char w[64];
            when(from_seconds(to_seconds(now) - (int64_t)g_edit_turns * kHoursPerTurn * 3600), dl, w, sizeof w);
            snprintf(out, (size_t)n, "%+d: %s", g_edit_turns, w);
        }
        break;
    case kRUndo: snprintf(out, (size_t)n, "%s", g_undo_valid ? "Available" : "-"); break;
    case kRResetAll: if (g_vars_ok && g_fac_state[0] >= 0) snprintf(out, (size_t)n, "%d used", facilities_used()); break;
    case kRKeep: snprintf(out, (size_t)n, "%s", g_unlimited_facilities ? "On" : "Off"); break;
    case kRStartFrozen: snprintf(out, (size_t)n, "%s", g_keep_freeze ? "On" : "Off"); break;
    case kRKeys: {
        char a[8], b[8], c[8];
        key_name(g_vk_freeze, a, sizeof a); key_name(g_vk_back, b, sizeof b); key_name(g_vk_fwd, c, sizeof c);
        if (g_hotkeys) snprintf(out, (size_t)n, "%s freeze, %s back, %s forward", a, b, c); else snprintf(out, (size_t)n, "Off");
        break;
    }
    case kRPad: snprintf(out, (size_t)n, "%s", !g_pad ? "Off" : g_xinput ? "LT+RT + D-pad" : "not available"); break;
    default:
        if (row >= kRFac0 && row < kRKeep) {
            int st = g_fac_state[row - kRFac0];
            snprintf(out, (size_t)n, "%s", st < 0 ? "-" : st ? "Used" : "Available");
        }
    }
}
void row_help(int row, char* out, uint64_t n, void*) {
    const char* t = "";
    switch (row) {
    case kRFreeze: t = "Stops the turns from passing. A new objective is held from the moment it starts."; break;
    case kRTurn: t = "Left: one turn back. Right: one turn forward (never the last turn). 1 turn = 6 in-game hours."; break;
    case kRBack: t = "Left / right: how many. A: move the date back by that many turns. The deadline stays."; break;
    case kREditor: t = "Left / right: turns (+ back, - forward). A: apply. Forward can skip events or fail the deadline: save first."; break;
    case kRUndo: t = "Puts back the last change of the date."; break;
    case kRResetAll: t = "Every once-a-week facility can be used again now."; break;
    case kRKeep: t = "Resets every facility right after you use it, so all of them stay usable every turn."; break;
    case kRStartFrozen: t = "Turns start frozen every time the game starts."; break;
    case kRKeys: case kRPad: t = "Change these in settings.ini in the mod's folder (while the game is closed)."; break;
    default: if (row >= kRFac0 && row < kRKeep) t = "A: make this facility usable again now.";
    }
    snprintf(out, (size_t)n, "%s", t);
}
// Every row of the open list draws its value again (one change can move several): the row's own redraw slot, for each row of
// the menu holding `item`. The list calls pick / side with the row's item still in c->x[0].
void redraw_rows(Ctx* c) {
    uint64_t item = c->x[0];
    if (!mapped(item, 0x90)) return;
    uint64_t vt = peek<uint64_t>(item), menu = peek<uint64_t>(item + 8);
    if (!mapped(vt + kSlotRedraw * 8, 8) || !mapped(menu + 0xe8, 16)) return;
    uint64_t b = peek<uint64_t>(menu + 0xe8), e = peek<uint64_t>(menu + 0xf0);
    if (e <= b || (e - b) % 8 || e - b > 0x800 || !mapped(b, e - b)) return;
    bool mine = false;
    for (uint64_t a = b; a < e; a += 8) mine = mine || peek<uint64_t>(a) == item;
    uint64_t redraw = peek<uint64_t>(vt + kSlotRedraw * 8);
    if (!mine || !g_api->is_function(redraw)) return;
    for (uint64_t a = b; a < e; a += 8) {
        uint64_t row = peek<uint64_t>(a);
        if (row != item && mapped(row, 8) && peek<uint64_t>(row) == vt) guest(c, redraw, row);
    }
}
uint32_t row_pick(Ctx* c, int row, void*) {
    switch (row) {
    case kRFreeze: menu_freeze(); break;
    case kRBack: menu_turns(kAmounts[g_amount], false); break;
    case kREditor: if (!g_edit_turns) return 0; menu_turns(g_edit_turns, false); break;
    case kRUndo: if (!g_undo_valid) return 0; undo(); break;
    case kRResetAll: if (!g_vars_ok) return 0; menu_reset(c, (1u << kNumFacilities) - 1); break;
    case kRKeep: g_unlimited_facilities = !g_unlimited_facilities; g_dirty = true; break;
    case kRStartFrozen: g_keep_freeze = !g_keep_freeze; g_dirty = true; break;
    default:
        if (row >= kRFac0 && row < kRKeep && g_vars_ok) { menu_reset(c, 1u << (row - kRFac0)); break; }
        return 0;
    }
    redraw_rows(c);
    return kRedraw;
}
int row_side(Ctx* c, int row, int dir, void* user) {
    switch (row) {
    case kRTurn: menu_turns(dir < 0 ? 1 : -1, dir > 0); break;
    case kRBack: g_amount = (g_amount + (dir < 0 ? 2 : 1)) % 3; return 1;
    case kREditor: g_edit_turns = g_edit_turns + dir < -99 ? -99 : g_edit_turns + dir > 99 ? 99 : g_edit_turns + dir; return 1;
    case kRFreeze: case kRKeep: case kRStartFrozen: row_pick(c, row, user); return 1;
    default: return 0;
    }
    redraw_rows(c);
    return 1;
}

// -- the System menu entries
const char* label(int kind) {
    char* t = g_text[kind];
    const size_t n = sizeof g_text[0];
    GameDate now, dl;
    bool clock = read_clock(&now, &dl);
    int left = clock ? turns_left(now, dl) : -1;
    switch (kind) {
    case kItemList: snprintf(t, n, "Turn Control"); break;
    case kItemFreeze: snprintf(t, n, "Freeze Turns: %s", g_freeze ? "On" : "Off"); break;
    case kItemBack:
        if (clock) snprintf(t, n, "One Turn Back (%d/%d %02d:00)", now.month, now.day, now.hour); else snprintf(t, n, "One Turn Back");
        break;
    case kItemForward: if (left >= 0) snprintf(t, n, "One Turn Forward (%d left)", left); else snprintf(t, n, "One Turn Forward"); break;
    case kItemUndo: snprintf(t, n, g_undo_valid ? "Undo Last Turn Change" : "Undo Last Turn Change (nothing to undo)"); break;
    case kItemReset:
        if (g_fac_state[0] >= 0) snprintf(t, n, "Reset Weekly Facilities (%d used)", facilities_used()); else snprintf(t, n, "Reset Weekly Facilities");
        break;
    case kItemKeep: snprintf(t, n, "Keep Facilities Available: %s", g_unlimited_facilities ? "On" : "Off"); break;
    }
    return t;
}
void item_text(Ctx* c, void* user) { c->x[0] = reinterpret_cast<uint64_t>(label((int)(intptr_t)user)); }
// The game reads a label once, when the menu is built: after a change the entries' text boxes are written again. The box is in the
// entry's layout part, a weak pointer at +0x30 (object) / +0x38 (control block: owners - 1 at +8, so below 0 = gone).
void relabel(Ctx* c) {
    for (int kind = kItemFreeze; kind < kItemKinds; kind++) {
        uint64_t item = g_items[kind];
        if (!mapped(item, 0x90) || peek<uint64_t>(item) != reinterpret_cast<uint64_t>(&g_vt[kind][2])) continue;
        uint64_t part = peek<uint64_t>(item + 0x30), ctl = peek<uint64_t>(item + 0x38);
        if (!mapped(part, 8) || !mapped(ctl + 8, 8) || peek<int64_t>(ctl + 8) < 0) continue;
        guest(c, g_main + kSetText, part, g_main + kPaneText, reinterpret_cast<uint64_t>(label(kind)));
    }
}
uint32_t open_sub_menu(Ctx* c, uint64_t item);
void item_confirm(Ctx* c, void* user) {
    const int kind = (int)(intptr_t)user;
    const uint64_t item = c->x[0];
    if (!mapped(item, 0x90) || peek<uint8_t>(item + 0x52) != 1) { c->x[0] = kRefused; return; }
    if (kind == kItemList) {
        static const ObList list = {sizeof(ObList), 3, {"Turns", "Weekly", "Options"}, kRCount, nullptr,
                                    row_page, row_label, row_value, row_help, row_pick, nullptr, row_side};
        if (g_menu_mode == 1) c->x[0] = g_open_list(c, item, &list) ? kOpenedScreen : kRefused;
        else c->x[0] = open_sub_menu(c, item);
        return;
    }
    switch (kind) {
    case kItemFreeze: menu_freeze(); break;
    case kItemBack: menu_turns(1, false); break;
    case kItemForward: menu_turns(-1, true); break;
    case kItemUndo: if (!g_undo_valid) { c->x[0] = kRefused; return; } undo(); break;
    case kItemReset: if (!g_vars_ok) { c->x[0] = kRefused; return; } menu_reset(c, (1u << kNumFacilities) - 1); break;
    case kItemKeep: g_unlimited_facilities = !g_unlimited_facilities; g_dirty = true; break;
    }
    relabel(c);
    guest(c, g_vt[kind][2 + kSlotDecideSound], item);   // the menu's confirm sound
    c->x[0] = 0;                                         // the menu stays open
}

// Moves the last pointer of the vector at vec (begin, end) to just before the element `before`.
void move_last_before(uint64_t vec, uint64_t item, uint64_t before) {
    if (!mapped(vec, 16)) return;
    uint64_t b = peek<uint64_t>(vec), e = peek<uint64_t>(vec + 8);
    if (e <= b || (e - b) % 8 || e - b > 0x800 || !mapped(b, e - b) || peek<uint64_t>(e - 8) != item) return;
    uint64_t* p = reinterpret_cast<uint64_t*>(b);
    size_t n = (size_t)((e - b) / 8), at = n;
    for (size_t i = 0; i + 1 < n; i++) if (p[i] == before) { at = i; break; }
    if (at == n) return;
    memmove(p + at + 1, p + at, (n - 1 - at) * 8);
    p[at] = item;
}
// A new entry of `kind` at the end of `menu` (BasicMenu::AddItem also sets the entry's menu at +8).
uint64_t make_item(Ctx* c, uint64_t menu, int kind) {
    uint64_t heap_var = peek<uint64_t>(g_main + kHeap), heap = mapped(heap_var, 8) ? peek<uint64_t>(heap_var) : 0;
    if (!heap) return 0;
    uint64_t item = guest(c, g_main + kAllocate, heap, 0x90, 16);
    if (!mapped(item, 0x90)) return 0;
    memset(reinterpret_cast<void*>(item), 0, 0x90);
    poke<uint64_t>(item, reinterpret_cast<uint64_t>(&g_vt[kind][2]));
    poke<uint8_t>(item + 0x50, 1);   // shown
    poke<uint8_t>(item + 0x51, 1);
    poke<uint8_t>(item + 0x52, 1);   // selectable
    guest(c, g_main + kAddItem, menu, item);
    g_items[kind] = item;
    return item;
}
// The menu a new sub menu goes under: the entry's menu, or that menu's root (+0x98) when it has one.
uint64_t menu_root(uint64_t item) {
    uint64_t menu = mapped(item + 8, 8) ? peek<uint64_t>(item + 8) : 0;
    if (!mapped(menu + 0x98, 8)) return 0;
    uint64_t root = peek<uint64_t>(menu + 0x98);
    return root ? root : menu;
}
// From the Turn Control entry: our own sub menu, as the System entry makes its own. The game's answer for "opened a sub menu".
uint32_t open_sub_menu(Ctx* c, uint64_t item) {
    uint64_t root = menu_root(item);
    if (!root) return kRefused;
    struct { uint64_t parent; uint32_t one; uint32_t zero[4]; } args = {item, 1, {0, 0, 0, 0}};   // as the game fills it: +0 entry, +8 1, +0xc.. 0
    uint64_t sub = guest(c, g_main + kOpenSubMenu, root, reinterpret_cast<uint64_t>(&args));
    if (!mapped(sub + 0xe8, 16)) return kRefused;
    if (g_vars_ok) { g_var_last = 0; keep_variables(c); }   // fresh facility states for the labels
    for (int kind = kItemFreeze; kind < kItemKinds; kind++) {
        if (!g_vars_ok && (kind == kItemReset || kind == kItemKeep)) continue;
        if (!make_item(c, sub, kind)) break;
    }
    return kOpenedSubMenu;
}
void add_items(Ctx* c, uint64_t system_item) {
    // the sub menu the System entry just opened is the newest child (+0x28) of the menu's root
    uint64_t root = menu_root(system_item);
    uint64_t sub = mapped(root + 0x28, 8) ? peek<uint64_t>(root + 0x28) : 0;
    if (!mapped(sub + 0xe8, 16)) return;
    uint64_t b = peek<uint64_t>(sub + 0xe8), e = peek<uint64_t>(sub + 0xf0), exit_item = 0;
    if (e <= b || e - b > 0x800 || !mapped(b, e - b)) return;
    for (uint64_t a = b; a < e; a += 8) {
        uint64_t it = peek<uint64_t>(a);
        if (mapped(it, 8) && peek<uint64_t>(it) == g_main + kVtExitTitle) exit_item = it;
    }
    if (!exit_item) { logf(1, "[Turns] the System menu is not as expected: no Turn Control entry"); return; }
    uint64_t item = make_item(c, sub, kItemList);
    if (!item) return;
    move_last_before(sub + 0xe8, item, exit_item);
    move_last_before(sub + 0x100, item, exit_item);
}
void system_confirm(Ctx* c, void*) {
    const uint64_t item = c->x[0];
    const uint64_t ret = guest(c, g_prev_confirm, item);
    if ((uint32_t)ret == kOpenedSubMenu) add_items(c, item);
    c->x[0] = ret;
}

bool on_obelisk() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    return n && name && !_wcsicmp(name + 1, L"ObeliskChamber.exe");
}
int menu_mode(const NxModApi* api) {
    if (api->version < 2 || api->size < offsetof(NxModApi, make_writable) + sizeof(void*) || !api->make_function || !api->make_writable)
        return 0;
    // From Obelisk's version 5 the member after free_mem is a union of open_list and add_panel: its runtime tells the two calls apart
    // by the first argument (the calling game thread's Ctx = open_list), so calling it as open_list stays right there.
    if (on_obelisk() && api->version >= 4 && api->size >= offsetof(NxModApi, free_mem) + 2 * sizeof(void*)) return 1;
    return 2;
}
// Each frame until done: once the game's vtables are in memory, and the runtime has had time to put its own wrapper on the System
// entry (Obelisk adds Recomp Options there the same way), our wrapper goes on top and calls whatever was there before.
void menu_frame() {
    const uint64_t slot = g_main + kVtSystem + kSlotConfirm * 8;
    if (g_menu_done || !mapped(slot, 8) || !peek<uint64_t>(slot)) return;
    if (peek<uint64_t>(slot) == g_main + kSystemConfirm && ++g_menu_wait < 120) return;
    g_menu_done = true;
    const uint64_t prev = peek<uint64_t>(slot);
    if (!g_api->is_function(prev) || !mapped(g_main + kVtMouseGuide - 16, sizeof g_vt[0])) {
        logf(1, "[Turns] the System menu is not the one Turn Control knows: no menu entries (keys and controller still work)");
        return;
    }
    uint64_t wrap = g_api->make_function(system_confirm, nullptr);
    if (!wrap || !g_api->make_writable(slot, 8)) { logf(1, "[Turns] could not add the menu entries"); return; }
    for (int kind = 0; kind < kItemKinds; kind++) {
        memcpy(g_vt[kind], reinterpret_cast<const void*>(g_main + kVtMouseGuide - 16), sizeof g_vt[kind]);
        uint64_t text = g_api->make_function(item_text, (void*)(intptr_t)kind), confirm = g_api->make_function(item_confirm, (void*)(intptr_t)kind);
        if (!text || !confirm) { logf(1, "[Turns] could not add the menu entries"); return; }
        g_vt[kind][2 + kSlotText] = text;
        g_vt[kind][2 + kSlotConfirm] = confirm;
    }
    g_prev_confirm = prev;
    poke<uint64_t>(slot, wrap);
    logf(2, "[Turns] menu: + > System > Turn Control (%s)", g_menu_mode == 1 ? "list screen" : "sub menu");
}

void on_frame(Ctx* c, void*) {
    if (g_menu_mode && !g_menu_done) menu_frame();
    static bool w1, w2, w3;
    if (g_hotkeys && game_has_focus() && !(g_has_panel && g_api->panel_visible())) {
        if (key_pressed(g_vk_freeze, &w1)) { g_freeze = !g_freeze; g_dirty = true; set_status("[Turns] freeze %s", g_freeze ? "ON" : "OFF"); }
        if (key_pressed(g_vk_back, &w2)) { g_req_safe = true; InterlockedExchange(&g_req_turns, 1); }
        if (key_pressed(g_vk_fwd, &w3)) { g_req_safe = true; InterlockedExchange(&g_req_turns, -1); }
    }
    if (g_pad && game_has_focus() && !(g_has_panel && g_api->panel_visible())) poll_pad();
    if (LONG n = InterlockedExchange(&g_req_turns, 0)) get_turns_back((int)n);
    g_req_safe = false;
    if (g_req_undo) { g_req_undo = false; undo(); }
    if (g_freeze) freeze_step();
    else { g_frozen_valid = false; if (g_saved_rate) restart_clock(); }
    if (g_vars_ok) keep_variables(c);
    if (g_dirty) { g_dirty = false; save_settings(); }
    GameDate now, dl;
    const int ok = read_clock(&now, &dl);
    AcquireSRWLockExclusive(&g_seen_lock);
    g_seen_ok = ok;
    if (ok) { g_seen_now = now; g_seen_deadline = dl; g_seen_turns = turns_left(now, dl); }
    ReleaseSRWLockExclusive(&g_seen_lock);
}

// ---- settings --------------------------------------------------------------------------------------------------------------------
int parse_key(const char* s) {
    while (*s == ' ') s++;
    if (!*s || !_stricmp(s, "none")) return 0;
    if ((s[0] == 'F' || s[0] == 'f') && atoi(s + 1) >= 1 && atoi(s + 1) <= 24) return VK_F1 + atoi(s + 1) - 1;
    if (!s[1] && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= '0' && s[0] <= '9'))) return s[0];
    if (!s[1] && s[0] >= 'a' && s[0] <= 'z') return s[0] - 32;
    return -1;
}
void key_name(int vk, char* out, size_t n) {
    if (!vk) snprintf(out, n, "none");
    else if (vk >= VK_F1 && vk <= VK_F24) snprintf(out, n, "F%d", vk - VK_F1 + 1);
    else snprintf(out, n, "%c", (char)vk);
}
void load_settings() {
    if (!g_ini[0]) return;
    char buf[1024] = {};
    int64_t n = g_api->read_file(g_ini, buf, sizeof buf - 1);
    if (n <= 0) return;
    buf[n < (int64_t)sizeof buf ? n : sizeof buf - 1] = 0;
    for (char* line = strtok(buf, "\r\n"); line; line = strtok(nullptr, "\r\n")) {
        int v; char k[32];
        if (sscanf(line, "freeze_at_start = %d", &v) == 1) g_keep_freeze = v ? 1 : 0;
        if (sscanf(line, "hotkeys = %d", &v) == 1) g_hotkeys = v ? 1 : 0;
        if (sscanf(line, "controller = %d", &v) == 1) g_pad = v ? 1 : 0;
        if (sscanf(line, "keep_facilities = %d", &v) == 1) g_unlimited_facilities = v ? 1 : 0;
        if (sscanf(line, "key_freeze = %31s", k) == 1 && parse_key(k) >= 0) g_vk_freeze = parse_key(k);
        if (sscanf(line, "key_turn_back = %31s", k) == 1 && parse_key(k) >= 0) g_vk_back = parse_key(k);
        if (sscanf(line, "key_turn_forward = %31s", k) == 1 && parse_key(k) >= 0) g_vk_fwd = parse_key(k);
    }
}
void save_settings() {
    if (!g_ini[0]) return;   // runtimes before mod API 3 have no file functions: settings stay in memory
    char a[8], b[8], c[8], buf[600];
    key_name(g_vk_freeze, a, sizeof a); key_name(g_vk_back, b, sizeof b); key_name(g_vk_fwd, c, sizeof c);
    int n = snprintf(buf, sizeof buf,
                     "# Turn Control settings\n"
                     "# freeze_at_start: 1 = turns start frozen every time the game starts (else freeze starts off)\n"
                     "freeze_at_start = %d\n"
                     "# 1 = every once-a-week facility is reset right after use\n"
                     "keep_facilities = %d\n"
                     "# keyboard keys while the game window is active: F1..F24, A..Z, 0..9 or none\n"
                     "hotkeys = %d\nkey_freeze = %s\nkey_turn_back = %s\nkey_turn_forward = %s\n"
                     "# controller (Xbox/XInput): hold LT+RT and press D-pad Down = freeze, Up = unfreeze, Left = one turn back, Right = one turn forward\n"
                     "controller = %d\n",
                     g_keep_freeze,
                     (int)g_unlimited_facilities,
                     g_hotkeys, a, b, c, g_pad);
    g_api->write_file(g_ini, buf, (uint64_t)n);
}

// ---- Mods window panel (mod API 4) ---------------------------------------------------------------------------------------------
void panel(const NxModUi* ui, void*) {
    char buf[200];
    int seen_ok, seen_turns;
    GameDate seen_now, seen_dl;
    char status[sizeof g_status];
    AcquireSRWLockShared(&g_seen_lock);
    seen_ok = g_seen_ok; seen_turns = g_seen_turns; seen_now = g_seen_now; seen_dl = g_seen_deadline;
    memcpy(status, g_status, sizeof status);
    ReleaseSRWLockShared(&g_seen_lock);
    if (!seen_ok) ui->text_disabled("No game clock yet: load a save.");
    else {
        GameDate n = seen_now, d = seen_dl;
        if (seen_turns >= 0)
            snprintf(buf, sizeof buf, "Turns left: %d   (now %d/%d %02d:00, deadline %d/%d %02d:00)", seen_turns, n.month, n.day, n.hour,
                     d.month, d.day, d.hour);
        else snprintf(buf, sizeof buf, "No deadline right now   (now %d/%d %02d:00)", n.month, n.day, n.hour);
        ui->text(buf);
    }
    int fr = g_freeze;
    if (ui->checkbox("Freeze turns", &fr)) { g_freeze = fr; g_dirty = true; }
    ui->tooltip("While on, time stands still: actions that would use up time leave the turns as they are. "
                "A new objective is held from the moment it starts.");
    ui->text("Get turns back:");
    ui->same_line(); if (ui->button("+1")) { InterlockedExchange(&g_req_turns, 1); }
    ui->same_line(); if (ui->button("+4 (1 day)")) { InterlockedExchange(&g_req_turns, 4); }
    ui->same_line(); if (ui->button("+12 (3 days)")) { InterlockedExchange(&g_req_turns, 12); }
    ui->tooltip("Moves the in-game date back by 6 hours per turn. The deadline stays where it is.");
    if (ui->tree_node("Turns editor (risky)", 0)) {
        ui->text_colored(0xff6666ff, "Moving time forward can skip events or run out the deadline (a failed objective).");
        ui->text_colored(0xff6666ff, "Save first. Undo puts back the last change.");
        int v = g_edit_turns;
        if (ui->slider_int("##turns", &v, -99, 99, "%+d turns")) g_edit_turns = v;
        ui->tooltip("Positive: get turns back (the date moves back). Negative: move forward. 1 turn = 6 in-game hours.");
        static const int kSteps[] = {-10, -1, 1, 10};
        static const char* kStepLabels[] = {"-10##ed", "-1##ed", "+1##ed", "+10##ed"};
        for (int i = 0; i < 4; i++) {
            if (i) ui->same_line();
            if (ui->button(kStepLabels[i])) {
                int n = g_edit_turns + kSteps[i];
                g_edit_turns = n < -99 ? -99 : n > 99 ? 99 : n;
            }
        }
        ui->same_line();
        if (ui->button("0##ed")) g_edit_turns = 0;
        if (seen_ok && g_edit_turns) {
            GameDate t = from_seconds(to_seconds(seen_now) - (int64_t)g_edit_turns * kHoursPerTurn * 3600);
            int left = turns_left(t, seen_dl);
            if (left >= 0) snprintf(buf, sizeof buf, "Result: %d/%d/%d %02d:00, %d turns left%s", t.year, t.month, t.day, t.hour, left,
                                    left == 0 ? "  (DEADLINE REACHED)" : "");
            else snprintf(buf, sizeof buf, "Result: %d/%d/%d %02d:00", t.year, t.month, t.day, t.hour);
            if (left == 0) ui->text_colored(0xff6666ff, buf); else ui->text(buf);
        }
        ui->begin_disabled(!seen_ok || !g_edit_turns);
        if (ui->button("Apply")) { InterlockedExchange(&g_req_turns, g_edit_turns); }
        ui->end_disabled();
        ui->tree_pop();
    }
    ui->begin_disabled(!g_undo_valid);
    if (ui->button("Undo last change")) g_req_undo = true;
    ui->end_disabled();
    ui->separator("Weekly");
    ui->begin_disabled(!g_vars_ok);
    if (ui->button("Reset all facilities")) InterlockedOr(&g_fac_reset_req, (LONG)((1u << kNumFacilities) - 1));
    ui->tooltip("Every facility that is once per week (service, training, meal, bath, theater, ...) can be used again now.");
    int shown = 0;
    for (int i = 0; i < kNumFacilities; i++) {
        int st = g_fac_state[i];
        if (st < 0) continue;
        if (shown % 4) ui->same_line();   // rows of four
        shown++;
        snprintf(buf, sizeof buf, st ? "%s##fac%d" : "%s (free)##fac%d", kFacilities[i].label, i);
        ui->begin_disabled(st == 0);
        if (ui->button(buf)) InterlockedOr(&g_fac_reset_req, (LONG)(1u << i));
        ui->end_disabled();
    }
    if (!shown) ui->text_disabled("(load a save to see the facilities)");
    int uf = g_unlimited_facilities;
    if (ui->checkbox("Keep facilities available", &uf)) { g_unlimited_facilities = uf; g_dirty = true; }
    ui->tooltip("Resets every facility right after you use it, so all of them stay usable every turn.");
    ui->end_disabled();

    int keep = g_keep_freeze;
    if (ui->checkbox("Freeze from game start", &keep)) { g_keep_freeze = keep; g_dirty = true; }
    char a[8], b[8], c[8];
    key_name(g_vk_freeze, a, sizeof a); key_name(g_vk_back, b, sizeof b); key_name(g_vk_fwd, c, sizeof c);
    snprintf(buf, sizeof buf, "Hotkeys: %s freeze, %s one turn back, %s one turn forward (settings.ini)", a, b, c);
    ui->text_disabled(g_hotkeys ? buf : "Hotkeys off (settings.ini)");
    if (g_pad) ui->text_disabled(g_xinput ? "Controller: hold LT+RT + D-pad Down freeze, Up unfreeze, Left one turn back, Right one turn forward"
                                          : "Controller: XInput not available");
    if (status[0]) ui->text_disabled(status + (strncmp(status, "[Turns] ", 8) ? 0 : 8));
}

}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char* mod_dir) {
    g_api = api;
    if (!api || api->version < 1 || !api->log || !api->is_mapped || !api->on_frame) return -3;
    g_main = api->main_base;
    if (!known_build()) {
        logf(0, "[Turns] this game build is not one Turn Control knows (needs update 1.1.0): not started");
        return -2;
    }
    if (api->version < 3 || api->size < offsetof(NxModApi, write_file) + sizeof(void*)) {
        logf(1, "[Turns] runtime mod API %u: no settings file; hotkeys F6 freeze, F7 one turn back", api->version);
    } else {
        snprintf(g_ini, sizeof g_ini, "%s/settings.ini", mod_dir);
        load_settings();
        int64_t exists = api->read_file(g_ini, nullptr, 0);
        if (exists < 0) save_settings();
    }
    g_freeze = g_keep_freeze;
    load_xinput();
    for (int i = 0; i < kNumFacilities; i++) g_fac_state[i] = -1;
    g_vars_ok = api->call_guest && api->is_function && api->is_function(g_main + fnVarFind);
    if (!g_vars_ok) logf(1, "[Turns] the game's variable functions are not available: weekly options off");
    api->on_frame(on_frame, nullptr);
    // EmblemWeave's Mods window (its mod API 4; Obelisk Chamber's version 4 is a different table, told apart by the exe)
    // Obelisk Chamber 0.3.1+ (its mod API 5) has the Mods window panel too: there the panel comes in addition to its list screen
    g_has_panel = api->version >= (on_obelisk() ? 5u : 4u) && api->size >= offsetof(NxModApi, panel_visible) + sizeof(void*);
    if (g_has_panel) api->add_panel("Turn Control", panel, nullptr);
    if (!g_has_panel || on_obelisk()) g_menu_mode = menu_mode(api);
    if (g_menu_mode == 1) {
        void* const* after_free_mem = reinterpret_cast<void* const*>(reinterpret_cast<const char*>(api) + offsetof(NxModApi, free_mem) + sizeof(void*));
        g_open_list = reinterpret_cast<ObOpenListFn>(*after_free_mem);
    }
    logf(2, "[Turns] ready (mod API %u, %s); freeze %s", api->version,
         g_has_panel && g_menu_mode == 1 ? "Obelisk Chamber menu + Mods window + hotkeys" : g_has_panel ? "Mods window F8 + hotkeys" : g_menu_mode == 1 ? "Obelisk Chamber menu + hotkeys" : g_menu_mode == 2 ? "System menu + hotkeys" : "hotkeys only",
         g_freeze ? "ON" : "off");
    return 0;
}
