// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the POSIX Win32 shim used by Trinity's Linux source ports. No game and no PE execution are involved.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"
#include "trinity/portable_mod.h"
#include "trinity/win32_compat/bcrypt.h"
#include "trinity/win32_compat/windows.h"
#include "trinity/win32_compat/xinput.h"

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

bool g_keys[512] = {};
uint32_t g_pad_buttons = 0;
int16_t g_pad_axes[6] = {};
bool g_pad_connected = false;

int fake_hold(const char*) { return 1; }
void fake_release(const char*) {}
void fake_mouse_delta(float* dx, float* dy) { if (dx) *dx = 0; if (dy) *dy = 0; }
int fake_pad(uint32_t* buttons, int16_t axes[6]) {
    if (!g_pad_connected) return 0;
    if (buttons) *buttons = g_pad_buttons;
    if (axes) std::memcpy(axes, g_pad_axes, sizeof(g_pad_axes));
    return 1;
}
int fake_key_down(uint32_t scancode) { return scancode < 512 && g_keys[scancode] ? 1 : 0; }

const void* fake_get_interface(const NxModApi* api, const char* name, uint32_t version) {
    if (!name || version > 1) return nullptr;
    if (std::strcmp(name, "nxp.nxmod") == 0) return api;
    if (std::strcmp(name, "nxp.input") == 0) {
        static NxpInputApi table{};
        table.size = sizeof(table);
        table.version = 1;
        table.hold = &fake_hold;
        table.release = &fake_release;
        table.mouse_delta = &fake_mouse_delta;
        table.pad = &fake_pad;
        table.key_down = &fake_key_down;
        return &table;
    }
    return nullptr;
}

static_assert(sizeof(XINPUT_GAMEPAD) == 12, "XInput gamepad layout matches the Windows ABI");
using XInputGetStateFn = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);

std::string hex(const unsigned char* bytes, size_t n) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 15]);
    }
    return out;
}

}  // namespace

int main() {
    NxModApi api{};
    api.version = 6;
    api.size = sizeof(api);
    api.game_id = "fefw";
    api.get_interface = &fake_get_interface;
    trinity_portable_bind(&api);

    // Keyboard state through nxp.input -> GetAsyncKeyState, including the Shift group.
    std::memset(g_keys, 0, sizeof(g_keys));
    check(GetAsyncKeyState(VK_F5) == 0, "F5 starts released");
    g_keys[62] = true;   // SDL_SCANCODE_F5 = 58 + 4
    check((GetAsyncKeyState(VK_F5) & 0x8000) != 0, "F5 maps to SDL scancode 62");
    g_keys[225] = true;  // left shift
    check((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0, "VK_SHIFT reads the left shift scancode");
    check(GetAsyncKeyState(VK_F9) == 0, "an unpressed key reads zero");
    g_keys[104] = true;  // SDL_SCANCODE_F13
    check((GetAsyncKeyState(0x7c) & 0x8000) != 0, "VK_F13 maps to SDL scancode 104");
    std::memset(g_keys, 0, sizeof(g_keys));

    // XInput bridge from SDL gamepad bits/axes.
    g_pad_connected = false;
    HMODULE xi = LoadLibraryA("xinput1_4.dll");
    check(xi != nullptr, "XInput loads when nxp.input.pad is available");
    auto get_state = reinterpret_cast<XInputGetStateFn>(GetProcAddress(xi, "XInputGetState"));
    check(get_state != nullptr, "XInputGetState is exported by the shim");
    XINPUT_STATE state{};
    check(get_state && get_state(0, &state) == ERROR_DEVICE_NOT_CONNECTED, "no pad reads as disconnected like XInput");
    g_pad_connected = true;
    g_pad_buttons = (1u << 0) | (1u << 13) | (1u << 7);   // SOUTH, DPAD_LEFT, LEFT_STICK
    g_pad_axes[4] = 32767;
    g_pad_axes[5] = 32767;
    check(get_state && get_state(0, &state) == 0, "pad 0 is connected");
    check((state.Gamepad.wButtons & XINPUT_GAMEPAD_A) != 0, "SOUTH maps to XInput A");
    check((state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) != 0, "DPAD_LEFT maps to XInput D-pad left");
    check((state.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) != 0, "LEFT_STICK maps to XInput L3");
    check(state.Gamepad.bLeftTrigger == 255 && state.Gamepad.bRightTrigger == 255, "full triggers map to 255");
    XINPUT_STATE direct{};
    check(XInputGetState(0, &direct) == 0 && (direct.Gamepad.wButtons & XINPUT_GAMEPAD_A) != 0,
          "the exported static XInputGetState reads the host pad");
    g_pad_connected = false;
    check(get_state && get_state(0, &state) == ERROR_DEVICE_NOT_CONNECTED, "a disconnected pad returns XInput's error code");
    check(XInputGetState(0, &direct) == ERROR_DEVICE_NOT_CONNECTED, "static XInputGetState reports a disconnected pad");
    FreeLibrary(xi);

    // BCryptHash -> SHA-256 of "abc".
    unsigned char input[] = {'a', 'b', 'c'};
    unsigned char digest[32] = {};
    check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, input, 3, digest, sizeof digest) == STATUS_SUCCESS, "BCryptHash succeeds");
    check(hex(digest, sizeof digest) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 matches the FIPS vector");

    // File enumeration and attributes, including the backslash paths the upstream mods build.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("trinity-shim-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "save" / "account" / "u1" / "000", ec);
    std::ofstream(dir / "save" / "account" / "u1" / "000" / "Global") << "12345";
    const std::string pattern = (dir / "save" / "account").string() + "/*";
    std::string backslash = pattern;
    for (char& c : backslash) if (c == '/') c = '\\';
    WIN32_FIND_DATAA fd{};
    HANDLE find = FindFirstFileA(backslash.c_str(), &fd);
    check(find != INVALID_HANDLE_VALUE, "FindFirstFileA finds the account folder");
    bool found_u1 = false;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (std::strcmp(fd.cFileName, "u1") == 0 && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) found_u1 = true;
        } while (FindNextFileA(find, &fd));
        FindClose(find);
    }
    check(found_u1, "the account folder is a directory entry");
    const std::string global = (dir / "save" / "account" / "u1" / "000" / "Global").string();
    check(GetFileAttributesA(global.c_str()) != INVALID_FILE_ATTRIBUTES, "file attributes read an existing file");
    check(GetFileAttributesA((dir / "missing").c_str()) == INVALID_FILE_ATTRIBUTES, "file attributes report a missing path");
    WIN32_FILE_ATTRIBUTE_DATA data{};
    check(GetFileAttributesExA(global.c_str(), GetFileExInfoStandard, &data) != 0 && data.nFileSizeLow == 5, "file size is reported");
    check(GetTickCount64() > 0, "tick count advances");
    SYSTEMTIME now{};
    GetLocalTime(&now);
    check(now.wYear >= 2020, "local time has a real year");
    wchar_t module[MAX_PATH] = {};
    check(GetModuleFileNameW(nullptr, module, MAX_PATH) > 0, "module path is available");
    check(GetCurrentProcessId() == static_cast<DWORD>(getpid()), "process id matches getpid");
    DWORD pid = 0;
    check(GetWindowThreadProcessId(GetForegroundWindow(), &pid) == GetCurrentProcessId() && pid == GetCurrentProcessId(), "the foreground window belongs to this process");

    // Synchronisation and atomics.
    SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    ReleaseSRWLockExclusive(&lock);
    AcquireSRWLockShared(&lock);
    ReleaseSRWLockShared(&lock);
    volatile LONG value = 1;
    check(InterlockedExchange(&value, 7) == 1 && value == 7, "InterlockedExchange returns the old value");
    check(InterlockedOr(&value, 8) == 7 && value == 15, "InterlockedOr returns the old value");

    // VirtualQuery reads /proc/self/maps for a live stack address.
    int local = 0;
    MEMORY_BASIC_INFORMATION page{};
    check(VirtualQuery(&local, &page, sizeof(page)) == sizeof(page) && page.State == MEM_COMMIT && page.RegionSize > 0, "VirtualQuery reports a committed region");
    check(std::string("a") == "a", "sanity");
    check(_stricmp("Auto", "auto") == 0, "_stricmp ignores case");
    check(_wcsicmp(L"Save", L"save") == 0, "_wcsicmp ignores case");

    fs::remove_all(dir, ec);
    if (failures) {
        std::printf("win32_compat: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("win32_compat: all checks passed (synthetic NxModApi v6 + synthetic input table; no game runtime)\n");
    return 0;
}
