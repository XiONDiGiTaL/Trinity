// Quick Save: Shift+F5 saves to its own file (000/Quick), Shift+F9 loads it. Only where the game itself lets you save.
//
// Copyright (C) 2026 Mikel. GPL-3.0-or-later (see LICENSE). Made with the help of an AI assistant.
// Runs on EmblemWeave, fefw-recomp and Obelisk Chamber (mod API 2 or later). Game update 1.1.0 only (build DB93B0125F485060).
// No hook sites, nothing patched in the game's code or files.
//
// The game has one save slot for play (000/Auto): Save, Suspend and the autosave all write it. Quick save runs the game's own
// autosave (main+0x880a00) with the save-type name table entry for Auto (main+0x1fe3210) pointed at "Quick" for the duration of
// the call, so it writes 000/Quick (plus 000/Global, the 64-byte header every save rewrites). Auto and Chapter_* are not touched.
// Quick load does what Continue's "Yes" does (main+0x16dd880): set the current-save record to 000/Quick (main+0x87e7e0), break
// the scene chain (main+0x65a7a0) and let the root sequence load the record's path (label 0x20).
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stddef.h>
#include <stdlib.h>

#include <nxrt/mod_api.h>

namespace {

const NxModApi* g_api = nullptr;
uint64_t g_main = 0;

constexpr uint64_t kTypeNameAuto = 0x1fe3210;    // const char* table[8] at +0x1fe3200; entry 2 = "Auto"
constexpr uint64_t kAutoStr = 0x1ad9d92;
constexpr uint64_t kRootProc = 0x2209640;        // ProcMainSeq*: +0x98 the label its sequence runs next
constexpr uint64_t kGameData = 0x220ab10;        // *: +0x30 variables
constexpr uint64_t kSceneFlags = 0x2209648;      // *: +0x148 u64, value 2 = Save greyed out in hubs / dungeons
constexpr uint64_t kHeap = 0x2169fa8;
constexpr uint64_t fnAlloc = 0x652310;           // (heap, size, align, 0)
constexpr uint64_t fnAutoSave = 0x880a00;        // (parent proc)
constexpr uint64_t fnSetCurrent = 0x87e7e0;      // (type, index, path or NULL)
constexpr uint64_t fnBreak = 0x65a7a0;           // (proc)
constexpr uint64_t fnVarKeyById = 0x826370;      // (id) -> key* (the save code's own id space: main+0x87bf30)
constexpr uint64_t fnVarFind = 0x65cd00;         // (vars, key*) -> entry
constexpr uint32_t kVarNoSave = 0x15;            // 禁止_保存
constexpr uint32_t kLabelLoad = 0x20;

// procs that mean a save or load is already running: ProcGameSaveData, ProcSaveRestore, ProcSaveReload, ProcSaveStart, ProcSaveSkip
const uint64_t kBusyVt[] = {0x1fe3120, 0x1fe3628, 0x1fe3498, 0x1fe32e8, 0x1fe3560};

void logf(int level, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_api->log(g_api, level, buf);
}
inline bool readable(uint64_t a, uint64_t n) { return a && g_api->is_mapped(a, n); }
template <class T> inline T rd(uint64_t a) { T v; memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }
template <class T> inline void wr(uint64_t a, T v) { memcpy(reinterpret_cast<void*>(a), &v, sizeof v); }
uint64_t call(Ctx* c, uint64_t off, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0) {
    const uint64_t args[4] = {a0, a1, a2, a3};
    return g_api->call_guest(c, g_main + off, args, 4);
}

uint64_t g_str = 0;                // guest buffer: "Quick" at +0, "000/Quick" at +16
char g_quick_file[1024];           // the quick save on the host
volatile int g_req = 0;            // 1 save, 2 load (panel buttons and hotkeys; done in on_frame)
volatile int g_can = 0;
volatile int g_can_load = 0;       // loading is allowed anywhere (title, battles, dialogue) except while a save or load runs
char g_why[96] = "";
char g_last[96] = "none yet";
char g_status[160] = "";
uint64_t g_status_ms = 0;
SRWLOCK g_text_lock = SRWLOCK_INIT;   // g_why, g_last, g_status, g_status_ms: written on the game thread, read by the panel
volatile bool g_logprocs = false;
bool g_key5 = false, g_key9 = false;

// ---- settings (settings.ini in the mod's folder, mod API 3 and later) ----
int g_vk_save = VK_F5, g_vk_load = VK_F9;   // with Shift
int g_hotkeys = 1, g_pad = 1;
char g_ini[1024] = "";
bool g_has_panel = false;

// ---- controller (XInput: Xbox pads; PlayStation / Switch pads through Steam Input or DS4Windows) ----
// Hold both triggers (LT + RT) and click the left stick (L3) to quick save, the right stick (R3) to quick load.
struct XPad { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
struct XState { uint32_t packet; XPad pad; };
typedef uint32_t(WINAPI* XInputGetStateFn)(uint32_t, XState*);
XInputGetStateFn g_xinput = nullptr;
constexpr uint16_t kPadL3 = 0x0040, kPadR3 = 0x0080;
constexpr uint8_t kTrigger = 100;
void load_xinput() {
    const char* dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    for (const char* d : dlls)
        if (HMODULE m = LoadLibraryA(d)) {
            g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(m, "XInputGetState"));
            if (g_xinput) return;
        }
}
uint16_t pad_combo() {
    if (!g_xinput) return 0;
    uint16_t b = 0;
    for (uint32_t i = 0; i < 4; i++) {
        XState st = {};
        if (g_xinput(i, &st) == 0 && st.pad.lt >= kTrigger && st.pad.rt >= kTrigger) b |= st.pad.buttons;
    }
    return b & (kPadL3 | kPadR3);
}

int parse_key(const char* v) {
    if (!_stricmp(v, "none")) return 0;
    if ((v[0] == 'F' || v[0] == 'f') && v[1]) { int n = atoi(v + 1); if (n >= 1 && n <= 24) return VK_F1 + n - 1; }
    if (!v[1] && ((v[0] >= 'A' && v[0] <= 'Z') || (v[0] >= '0' && v[0] <= '9'))) return v[0];
    if (!v[1] && v[0] >= 'a' && v[0] <= 'z') return v[0] - 32;
    return -1;
}
const char* key_name(int vk, char* buf) {
    if (!vk) return "none";
    if (vk >= VK_F1 && vk <= VK_F24) snprintf(buf, 8, "F%d", vk - VK_F1 + 1);
    else snprintf(buf, 8, "%c", vk);
    return buf;
}

// the player phase on a map (Suspend in battle) and the battle preparations (Save before a battle)
const char* const kAllowLeaf[] = {"ProcMapSeqHuman", "MapSortieMenu"};
// towns: free roam (ProcMainSeq > ProcHubSeq > ProcHubSeqPlay, logged in Mikel's game); the game's own grey-out flag still applies
const char* const kAllowHub[] = {"ProcHubSeqPlay"};
char g_allow_extra[16][64];        // settings.ini: allow = <proc name> (towns / dungeons: Save there is greyed out by the game's flag)
int g_allow_n = 0;

void set_status(const char* fmt, ...) {
    char tmp[sizeof g_status];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    AcquireSRWLockExclusive(&g_text_lock);
    memcpy(g_status, tmp, sizeof tmp);
    g_status_ms = GetTickCount64();
    ReleaseSRWLockExclusive(&g_text_lock);
    logf(2, "[Quick] %s", tmp);
}
void set_why(const char* fmt, ...) {
    char tmp[sizeof g_why];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    AcquireSRWLockExclusive(&g_text_lock);
    memcpy(g_why, tmp, sizeof tmp);
    ReleaseSRWLockExclusive(&g_text_lock);
}

const char* proc_name(uint64_t p) {
    uint64_t n = rd<uint64_t>(p + 0x18);
    return readable(n, 1) ? reinterpret_cast<const char*>(n) : "?";
}

uint64_t leaf_proc(bool* busy) {
    uint64_t p = rd<uint64_t>(g_main + kRootProc);
    *busy = false;
    if (!readable(p, 0x100)) return 0;
    for (int i = 0; i < 64; ++i) {
        uint64_t vt = rd<uint64_t>(p);
        for (uint64_t b : kBusyVt)
            if (vt == g_main + b) *busy = true;
        uint64_t child = rd<uint64_t>(p + 0x28);
        if (!readable(child, 0x100)) break;
        p = child;
    }
    return p;
}

int read_var(Ctx* c, uint32_t id) {
    uint64_t gd = rd<uint64_t>(g_main + kGameData);
    if (!readable(gd, 0x38)) return 0;
    uint64_t vars = rd<uint64_t>(gd + 0x30);
    if (!readable(vars, 8)) return 0;
    uint64_t key = call(c, fnVarKeyById, id);
    uint64_t e = key ? call(c, fnVarFind, vars, key) : 0;
    return readable(e, 0x24) ? rd<int32_t>(e + 0x20) : 0;
}

bool allowed_leaf(const char* name, bool* hub) {
    *hub = false;
    for (const char* n : kAllowLeaf)
        if (strcmp(n, name) == 0) return true;
    for (const char* n : kAllowHub)
        if (strcmp(n, name) == 0) { *hub = true; return true; }
    for (int i = 0; i < g_allow_n; ++i)
        if (strcmp(g_allow_extra[i], name) == 0) { *hub = true; return true; }
    return false;
}

bool can_save(Ctx* c, uint64_t* leaf_out) {
    bool busy = false;
    uint64_t leaf = leaf_proc(&busy);
    *leaf_out = leaf;
    if (!leaf) { set_why("no game running"); return false; }
    if (busy) { set_why("the game is saving or loading"); return false; }
    bool hub = false;
    const char* name = proc_name(leaf);
    if (!allowed_leaf(name, &hub)) { set_why("not a place you can save (%s)", name); return false; }
    if (hub) {
        uint64_t sf = rd<uint64_t>(g_main + kSceneFlags);
        if (readable(sf, 0x150) && (rd<uint64_t>(sf + 0x148) & 2)) { set_why("saving is off here"); return false; }
    }
    // the save code drops a save when this variable is exactly 1 (main+0x87bf30: cmp w8, #1)
    if (read_var(c, kVarNoSave) == 1) { set_why("saving is off here (story)"); return false; }
    set_why("%s", "");
    return true;
}

// when the save folder was not found, loading is allowed and the game reports a missing file itself
bool quick_exists() { return !g_quick_file[0] || GetFileAttributesA(g_quick_file) != INVALID_FILE_ATTRIBUTES; }

void quick_save(Ctx* c, uint64_t leaf) {
    const uint64_t old = rd<uint64_t>(g_main + kTypeNameAuto);
    wr<uint64_t>(g_main + kTypeNameAuto, g_str);                // "Auto" -> "Quick" for this one call
    call(c, fnAutoSave, leaf);
    wr<uint64_t>(g_main + kTypeNameAuto, old);
    bool busy = false;
    leaf_proc(&busy);
    if (!busy) { set_status("the game did not start the save"); return; }
    SYSTEMTIME t;
    GetLocalTime(&t);
    AcquireSRWLockExclusive(&g_text_lock);
    snprintf(g_last, sizeof g_last, "%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    ReleaseSRWLockExclusive(&g_text_lock);
    set_status("quick saved");
}

void quick_load(Ctx* c, uint64_t leaf) {
    if (!quick_exists()) { set_status("no quick save yet"); return; }
    if (!readable(rd<uint64_t>(g_main + kRootProc), 0x9c)) { set_status("can't quick load now: the game has no scene to end"); return; }
    call(c, fnSetCurrent, 2, 0xFFFFFFFFull, g_str + 16);      // the current save -> 000/Quick
    call(c, fnBreak, leaf);                                    // end the scene, as Continue does
    // read again after the break, as before: the break may have changed what the root pointer holds
    const uint64_t root = rd<uint64_t>(g_main + kRootProc);
    if (!readable(root, 0x9c)) { set_status("quick load: the game's root scene went away during the break"); return; }
    wr<uint32_t>(root + 0x98, kLabelLoad);                    // after the break (it writes its own label)
    set_status("loading the quick save");
}

void log_procs() {
    uint64_t p = rd<uint64_t>(g_main + kRootProc);
    char line[900] = "";
    for (int i = 0; i < 64 && readable(p, 0x100); ++i) {
        size_t n = strlen(line);
        snprintf(line + n, sizeof line - n, "%s%s", i ? " > " : "", proc_name(p));
        p = rd<uint64_t>(p + 0x28);
    }
    uint64_t sf = rd<uint64_t>(g_main + kSceneFlags);
    logf(2, "[Quick] proc chain: %s  (scene flags %llx)", line, readable(sf, 0x150) ? (unsigned long long)rd<uint64_t>(sf + 0x148) : 0ull);
    set_status("scene written to the log");
}

bool game_focused() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void on_frame(Ctx* c, void*) {
    if (!g_str) {
        uint64_t heap = rd<uint64_t>(g_main + kHeap);
        if (!readable(heap, 8)) return;
        g_str = call(c, fnAlloc, rd<uint64_t>(heap), 32, 16, 0);
        if (!readable(g_str, 32)) { g_str = 0; return; }
        memcpy(reinterpret_cast<void*>(g_str), "Quick\0", 6);
        memcpy(reinterpret_cast<void*>(g_str + 16), "000/Quick\0", 10);
    }
    const bool menu_open = g_has_panel && g_api->panel_visible();
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool k5 = g_vk_save && (GetAsyncKeyState(g_vk_save) & 0x8000) != 0, k9 = g_vk_load && (GetAsyncKeyState(g_vk_load) & 0x8000) != 0;
    const bool ok = g_hotkeys && shift && game_focused() && !menu_open;
    if (k5 && !g_key5 && ok) g_req = 1;
    if (k9 && !g_key9 && ok) g_req = 2;
    g_key5 = k5;
    g_key9 = k9;
    if (g_pad) {
        static uint16_t last = 0;
        const uint16_t b = pad_combo(), pressed = b & ~last;
        last = b;
        const bool pad_ok = !menu_open && game_focused();   // XInput reads the pad while another window is active too
        if (pad_ok && (pressed & kPadL3)) g_req = 1;
        if (pad_ok && (pressed & kPadR3)) g_req = 2;
    }

    if (g_logprocs) { g_logprocs = false; log_procs(); }
    static uint64_t last_check = 0;
    const uint64_t now = GetTickCount64();
    const int req = g_req;
    if (!req && now - last_check < 250) return;
    last_check = now;
    uint64_t leaf = 0;
    g_can = can_save(c, &leaf) ? 1 : 0;
    bool busy = false;
    const uint64_t any_leaf = leaf_proc(&busy);
    g_can_load = (any_leaf && !busy) ? 1 : 0;
    if (!req) return;
    g_req = 0;
    if (req == 1) {
        if (!g_can) { set_status("can't quick save now: %s", g_why); return; }
        quick_save(c, leaf);
    } else {
        if (!g_can_load) { set_status("can't quick load now: %s", busy ? "the game is saving or loading" : "the game has not started yet"); return; }
        quick_load(c, any_leaf);
    }
}

void panel(const NxModUi* ui, void*) {
    char buf[256], why[sizeof g_why], last[sizeof g_last], status[sizeof g_status];
    AcquireSRWLockShared(&g_text_lock);
    memcpy(why, g_why, sizeof why);
    memcpy(last, g_last, sizeof last);
    memcpy(status, g_status, sizeof status);
    const uint64_t status_ms = g_status_ms;
    ReleaseSRWLockShared(&g_text_lock);
    if (g_can) ui->text_colored(0x7CE08AFF, "You can save here.");
    else { snprintf(buf, sizeof buf, "Can't save here: %s", why); ui->text_disabled(buf); }
    ui->begin_disabled(!g_can);
    if (ui->button("Quick save")) g_req = 1;
    ui->tooltip("Same as Shift+F5. Saves to its own file (Quick); your normal save (Auto) and the chapter saves are not changed.");
    ui->end_disabled();
    ui->same_line();
    ui->begin_disabled(!quick_exists() || !g_can_load);
    if (ui->button("Quick load")) g_req = 2;
    ui->tooltip("Same as Shift+F9, works anywhere: the title screen, a battle, a conversation. Anything since the quick save is lost.");
    ui->end_disabled();
    snprintf(buf, sizeof buf, "Last quick save this session: %s%s", last, quick_exists() ? "" : " (no quick save file yet)");
    ui->text_disabled(buf);
    if (status[0] && GetTickCount64() - status_ms < 8000) ui->text(status);
    ui->separator(nullptr);
    {
        char k1[8], k2[8];
        snprintf(buf, sizeof buf, "Keys: Shift+%s quick save, Shift+%s quick load%s. Controller: hold LT + RT, L3 quick save, R3 quick load%s.",
                 key_name(g_vk_save, k1), key_name(g_vk_load, k2), g_hotkeys ? "" : " (off)", !g_pad ? " (off)" : g_xinput ? "" : " (XInput not available)");
        ui->text_disabled(buf);
    }
#ifndef QS_PUBLIC   // debug tool: only in the personal build (release.py compiles with /DQS_PUBLIC)
    if (ui->button("Log where I am (for setup)")) g_logprocs = true;
    ui->tooltip("Writes the game's current scene to fefw.log, so towns and dungeons can be added to where quick save works.");
#endif
}

void save_settings() {
    if (!g_ini[0]) return;
    char a[8], b[8], buf[1024];
    int n = snprintf(buf, sizeof buf,
        "; Quick Save settings (edit while the game is closed)\n"
        "; quick save / quick load keys, pressed with Shift: F1..F24, A..Z, 0..9 or none\n"
        "key_save = %s\nkey_load = %s\n"
        "; 0 = keyboard keys off\nhotkeys = %d\n"
        "; 0 = controller off (hold LT + RT: L3 quick save, R3 quick load)\ncontroller = %d\n"
        "; more places where quick save is allowed (the scene name in the log line \"not a place you can save (...)\"), one per line\n",
        key_name(g_vk_save, a), key_name(g_vk_load, b), g_hotkeys, g_pad);
    for (int i = 0; i < g_allow_n && n < (int)sizeof buf - 64; ++i) n += snprintf(buf + n, sizeof buf - n, "allow = %s\n", g_allow_extra[i]);
    g_api->write_file(g_ini, buf, (uint64_t)n);
}

void load_settings() {
    char buf[4096] = {};
    int64_t n = g_api->read_file(g_ini, buf, sizeof buf - 1);
    if (n < 0) { save_settings(); return; }
    if (n > (int64_t)sizeof buf - 1) n = sizeof buf - 1;
    buf[n] = 0;
    for (char* line = strtok(buf, "\r\n"); line; line = strtok(nullptr, "\r\n")) {
        char k[32], v[64];
        if (line[0] == ';' || sscanf(line, " %31[a-z_] = %63s", k, v) != 2) continue;
        if (!strcmp(k, "allow") && g_allow_n < 16) snprintf(g_allow_extra[g_allow_n++], sizeof g_allow_extra[0], "%s", v);
        else if (!strcmp(k, "key_save") && parse_key(v) >= 0) g_vk_save = parse_key(v);
        else if (!strcmp(k, "key_load") && parse_key(v) >= 0) g_vk_load = parse_key(v);
        else if (!strcmp(k, "hotkeys")) g_hotkeys = atoi(v) != 0;
        else if (!strcmp(k, "controller")) g_pad = atoi(v) != 0;
    }
}

// The runtimes keep saves in <save>/account/<user>/000/: EmblemWeave in data/save (mods in data/play/mods/<mod>), fefw-recomp and
// Obelisk Chamber in save/ next to the exe (mods in mods/<mod>). Look one to three folders up from the mod for that layout.
bool find_save_in(const char* root) {
    char pat[1200];
    snprintf(pat, sizeof pat, "%s\\save\\account\\*", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    // several accounts: the one played last, i.e. whose 000/Global (rewritten by every save) changed last; an account without a
    // 000 folder only when none has one
    bool found = false, found_000 = false;
    ULONGLONG newest = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        char dir[1200], global[1300];
        snprintf(dir, sizeof dir, "%s\\save\\account\\%s\\000", root, fd.cFileName);
        snprintf(global, sizeof global, "%s\\Global", dir);
        WIN32_FILE_ATTRIBUTE_DATA ad = {};
        const bool has_000 = GetFileAttributesExA(dir, GetFileExInfoStandard, &ad) != 0;
        if (has_000) GetFileAttributesExA(global, GetFileExInfoStandard, &ad);   // no Global: the folder's own time stays
        const ULONGLONG t = (static_cast<ULONGLONG>(ad.ftLastWriteTime.dwHighDateTime) << 32) | ad.ftLastWriteTime.dwLowDateTime;
        if (found && (!has_000 || (found_000 && t <= newest))) continue;
        snprintf(g_quick_file, sizeof g_quick_file, "%s\\Quick", dir);
        found = true;
        found_000 = has_000;
        newest = t;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}
void find_save_folder(const char* mod_dir) {
    const char* ups[] = {"\\..\\..", "\\..\\..\\..", "\\.."};
    for (const char* up : ups) {
        char root[1100];
        snprintf(root, sizeof root, "%s%s", mod_dir, up);
        if (find_save_in(root)) return;
    }
}

bool on_obelisk() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    return n && name && !_wcsicmp(name + 1, L"ObeliskChamber.exe");
}

}  // namespace

// Runtimes: EmblemWeave, fefw-recomp and Obelisk Chamber, with a mod API of version 2 or later (call_guest, is_function and
// make_writable). The Mods window panel: EmblemWeave's mod API 4, Obelisk Chamber's 5, and fefw-recomp once it has panels (its 4).
extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char* mod_dir) {
    g_api = api;
    if (!api || !api->log) return -3;
    if (api->version < 2 || api->size < offsetof(NxModApi, make_writable) + sizeof(void*) || !api->call_guest || !api->is_function ||
        !api->is_mapped || !api->on_frame || !api->make_writable) {
        api->log(api, 1, "[Quick] this runtime's mod API is too old (needs version 2): not started");
        return -3;
    }
    g_main = api->main_base;
    const uint64_t t = g_main + kTypeNameAuto;
    if (!readable(t, 8) || rd<uint64_t>(t) != g_main + kAutoStr || !readable(g_main + kAutoStr, 5) ||
        strcmp(reinterpret_cast<const char*>(g_main + kAutoStr), "Auto") != 0) {
        logf(0, "[Quick] this game build is not one Quick Save knows (needs update 1.1.0): not started");
        return -2;
    }
    const uint64_t fns[] = {fnAlloc, fnAutoSave, fnSetCurrent, fnBreak, fnVarKeyById, fnVarFind};
    for (uint64_t f : fns)
        if (!api->is_function(g_main + f)) { logf(0, "[Quick] main+0x%llx is not a function in this build: not started", (unsigned long long)f); return -2; }
    if (!api->make_writable(t, 8)) { logf(0, "[Quick] could not make the save name table writable: not started"); return -2; }
    find_save_folder(mod_dir);
    if (api->version >= 3 && api->size >= offsetof(NxModApi, write_file) + sizeof(void*) && api->read_file && api->write_file) {
        snprintf(g_ini, sizeof g_ini, "%s/settings.ini", mod_dir);
        load_settings();
    }
    load_xinput();
    api->on_frame(on_frame, nullptr);
    // panels: EmblemWeave's mod API 4, Obelisk Chamber's 5 (its 4 has open_list in that member; same calls from 5 on, 0.3.1 and later)
    g_has_panel = api->version >= (on_obelisk() ? 5u : 4u) && api->size >= offsetof(NxModApi, panel_visible) + sizeof(void*) && api->add_panel;
    if (g_has_panel) api->add_panel("Quick save", panel, nullptr);
    char k1[8], k2[8];
    logf(2, "[Quick] ready (mod API %u%s): Shift+%s quick save, Shift+%s quick load, controller LT+RT+L3 / R3%s; quick save file: %s", api->version,
         g_has_panel ? ", Mods window" : "", key_name(g_vk_save, k1), key_name(g_vk_load, k2), g_xinput ? "" : " (no XInput)",
         g_quick_file[0] ? g_quick_file : "save folder not found");
    return 0;
}
