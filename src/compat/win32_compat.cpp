// SPDX-License-Identifier: GPL-3.0-or-later
// POSIX implementation of the small Win32 compatibility surface in
// include/trinity/win32_compat/. It is linked privately into a ported mod on
// Linux; it is not used by Windows builds and it never emulates PE loading.
#include "trinity/win32_compat/windows.h"
#include "trinity/win32_compat/bcrypt.h"
#include "trinity/win32_compat/xinput.h"
#include "trinity/portable_mod.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <dirent.h>
#include <fnmatch.h>
#include <fstream>
#include <limits.h>
#include <sstream>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"

namespace {
const NxModApi* g_api = nullptr;
const NxpInputApi* g_input = nullptr;
thread_local DWORD g_last_error = 0;

std::string normalize_path(const char* path) {
    std::string out = path ? path : "";
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return c == '\\' ? '/' : c; });
    return out;
}

FILETIME to_filetime(time_t seconds, long nsec = 0) {
    const std::uint64_t ticks = (static_cast<std::uint64_t>(seconds) + 11644473600ull) * 10000000ull +
                                static_cast<std::uint64_t>(nsec / 100);
    return FILETIME{static_cast<DWORD>(ticks & 0xffffffffull), static_cast<DWORD>(ticks >> 32)};
}

uint32_t sdl_scancode_for_vk(int vk) {
    if (vk >= 'A' && vk <= 'Z') return 4u + static_cast<uint32_t>(vk - 'A');
    if (vk >= '1' && vk <= '9') return 30u + static_cast<uint32_t>(vk - '1');
    if (vk == '0') return 39u;
    if (vk >= VK_F1 && vk <= VK_F12) return 58u + static_cast<uint32_t>(vk - VK_F1);
    if (vk > VK_F12 && vk <= VK_F24) return 104u + static_cast<uint32_t>(vk - 0x7c);   // VK_F13 = 0x7c -> 104
    switch (vk) {
        case VK_BACK: return 42;
        case VK_TAB: return 43;
        case VK_RETURN: return 40;
        case VK_ESCAPE: return 41;
        case VK_SPACE: return 44;
        case VK_HOME: return 74;
        case VK_END: return 77;
        case VK_PRIOR: return 75;
        case VK_NEXT: return 78;
        case VK_INSERT: return 73;
        case VK_DELETE: return 76;
        case VK_LEFT: return 80;
        case VK_RIGHT: return 79;
        case VK_UP: return 82;
        case VK_DOWN: return 81;
        case VK_SHIFT: case VK_LSHIFT: return 225;
        case VK_RSHIFT: return 229;
        case VK_CONTROL: case VK_LCONTROL: return 224;
        case VK_RCONTROL: return 228;
        case VK_MENU: case VK_LMENU: return 226;
        case VK_RMENU: return 230;
        case VK_NUMPAD0: return 98;
        case VK_NUMPAD1: return 89;
        case VK_NUMPAD2: return 90;
        case VK_NUMPAD3: return 91;
        case VK_NUMPAD4: return 92;
        case VK_NUMPAD5: return 93;
        case VK_NUMPAD6: return 94;
        case VK_NUMPAD7: return 95;
        case VK_NUMPAD8: return 96;
        case VK_NUMPAD9: return 97;
        case VK_CAPITAL: return 57;
        case VK_NUMLOCK: return 83;
        case VK_SCROLL: return 71;
        case VK_PAUSE: return 72;
        default: return 0;
    }
}

bool key_is_down(int vk) {
    if (!g_input || !g_input->key_down) return false;
    if (vk == VK_SHIFT) {
        return g_input->key_down(225) || g_input->key_down(229);
    }
    if (vk == VK_CONTROL) {
        return g_input->key_down(224) || g_input->key_down(228);
    }
    if (vk == VK_MENU) {
        return g_input->key_down(226) || g_input->key_down(230);
    }
    const uint32_t code = sdl_scancode_for_vk(vk);
    return code && g_input->key_down(code);
}

struct XInputPad {
    WORD buttons;
    BYTE left_trigger;
    BYTE right_trigger;
    std::int16_t thumb_lx;
    std::int16_t thumb_ly;
    std::int16_t thumb_rx;
    std::int16_t thumb_ry;
};
struct XInputState {
    DWORD packet;
    XInputPad pad;
};
static_assert(sizeof(XInputPad) == 12, "XInput gamepad layout");

std::uint32_t WINAPI shim_XInputGetState(std::uint32_t index, void* out_state) {
    if (index != 0 || !out_state) return ERROR_DEVICE_NOT_CONNECTED;
    if (!g_input || !g_input->pad) return ERROR_DEVICE_NOT_CONNECTED;
    std::uint32_t sdl_buttons = 0;
    std::int16_t axes[6] = {};
    if (!g_input->pad(&sdl_buttons, axes)) return ERROR_DEVICE_NOT_CONNECTED;
    XInputState state{};
    state.packet = static_cast<DWORD>(GetTickCount64() & 0xffffffffu);
    auto bit = [&](int b) { return (sdl_buttons & (1u << b)) != 0; };
    WORD buttons = 0;
    if (bit(0)) buttons |= 0x1000;   // SOUTH -> A
    if (bit(1)) buttons |= 0x2000;   // EAST -> B
    if (bit(2)) buttons |= 0x4000;   // WEST -> X
    if (bit(3)) buttons |= 0x8000;   // NORTH -> Y
    if (bit(4)) buttons |= 0x0020;   // BACK
    if (bit(5)) buttons |= 0x0400;   // GUIDE
    if (bit(6)) buttons |= 0x0010;   // START
    if (bit(7)) buttons |= 0x0040;   // LEFT_STICK
    if (bit(8)) buttons |= 0x0080;   // RIGHT_STICK
    if (bit(9)) buttons |= 0x0100;   // LEFT_SHOULDER
    if (bit(10)) buttons |= 0x0200;  // RIGHT_SHOULDER
    if (bit(11)) buttons |= 0x0001;  // DPAD_UP
    if (bit(12)) buttons |= 0x0002;  // DPAD_DOWN
    if (bit(13)) buttons |= 0x0004;  // DPAD_LEFT
    if (bit(14)) buttons |= 0x0008;  // DPAD_RIGHT
    auto trigger = [](std::int16_t v) -> BYTE {
        const int clamped = std::clamp<int>(v, 0, 32767);
        return static_cast<BYTE>((clamped * 255 + 16383) / 32767);
    };
    state.pad.buttons = buttons;
    state.pad.left_trigger = trigger(axes[4]);
    state.pad.right_trigger = trigger(axes[5]);
    state.pad.thumb_lx = axes[0];
    state.pad.thumb_ly = axes[1];
    state.pad.thumb_rx = axes[2];
    state.pad.thumb_ry = axes[3];
    std::memcpy(out_state, &state, sizeof(state));
    return 0;
}

struct FindState {
    std::string dir;
    std::vector<std::string> names;
    size_t next = 0;
};

void fill_find_data(const std::string& dir, const std::string& name, WIN32_FIND_DATAA* out) {
    std::memset(out, 0, sizeof(*out));
    const std::string full = (dir.empty() || dir == "/" ? dir : dir + "/") + name;
    struct stat st{};
    if (stat(full.c_str(), &st) == 0) {
        out->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
        out->ftCreationTime = to_filetime(st.st_mtime);
        out->ftLastAccessTime = to_filetime(st.st_atime);
        out->ftLastWriteTime = to_filetime(st.st_mtime);
        out->nFileSizeHigh = static_cast<DWORD>(static_cast<std::uint64_t>(st.st_size) >> 32);
        out->nFileSizeLow = static_cast<DWORD>(static_cast<std::uint64_t>(st.st_size) & 0xffffffffull);
    } else {
        out->dwFileAttributes = FILE_ATTRIBUTE_ARCHIVE;
    }
    std::snprintf(out->cFileName, sizeof(out->cFileName), "%s", name.c_str());
}

// ---- SHA-256 (FIPS 180-4), used by the BCryptHash shim ----
struct Sha256 {
    std::array<std::uint32_t, 8> h{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::array<std::uint8_t, 64> buffer{};
    size_t used = 0;
    std::uint64_t bits = 0;

    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void block(const std::uint8_t* p) {
        static const std::uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
                   (std::uint32_t(p[i * 4 + 2]) << 8) | p[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const std::uint8_t* data, size_t size) {
        bits += static_cast<std::uint64_t>(size) * 8;
        while (size) {
            const size_t take = std::min(size, buffer.size() - used);
            std::memcpy(buffer.data() + used, data, take);
            used += take; data += take; size -= take;
            if (used == buffer.size()) { block(buffer.data()); used = 0; }
        }
    }

    std::array<std::uint8_t, 32> finish() {
        buffer[used++] = 0x80;
        if (used > 56) {
            std::fill(buffer.begin() + used, buffer.end(), 0);
            block(buffer.data());
            used = 0;
        }
        std::fill(buffer.begin() + used, buffer.begin() + 56, 0);
        for (int i = 0; i < 8; ++i) buffer[56 + i] = static_cast<std::uint8_t>(bits >> (56 - i * 8));
        block(buffer.data());
        std::array<std::uint8_t, 32> out{};
        for (int i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<std::uint8_t>(h[i] >> 24);
            out[i * 4 + 1] = static_cast<std::uint8_t>(h[i] >> 16);
            out[i * 4 + 2] = static_cast<std::uint8_t>(h[i] >> 8);
            out[i * 4 + 3] = static_cast<std::uint8_t>(h[i]);
        }
        return out;
    }
};

}  // namespace

extern "C" void trinity_portable_bind(const void* api_ptr) {
    g_api = static_cast<const NxModApi*>(api_ptr);
    g_input = nullptr;
    if (!g_api) return;
    if (g_api->version >= 6 && g_api->size >= offsetof(NxModApi, get_interface) + sizeof(g_api->get_interface) &&
        g_api->get_interface) {
        const void* table = g_api->get_interface(g_api, "nxp.input", 1);
        if (table) {
            const auto* input = static_cast<const NxpInputApi*>(table);
            if (input->size >= offsetof(NxpInputApi, release) + sizeof(input->release)) g_input = input;
        }
    }
}

extern "C" {

ULONGLONG WINAPI GetTickCount64(void) {
    using namespace std::chrono;
    return static_cast<ULONGLONG>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void WINAPI GetLocalTime(SYSTEMTIME* out) {
    if (!out) return;
    const time_t now = time(nullptr);
    struct tm tm{};
    localtime_r(&now, &tm);
    std::memset(out, 0, sizeof(*out));
    out->wYear = static_cast<WORD>(tm.tm_year + 1900);
    out->wMonth = static_cast<WORD>(tm.tm_mon + 1);
    out->wDayOfWeek = static_cast<WORD>(tm.tm_wday);
    out->wDay = static_cast<WORD>(tm.tm_mday);
    out->wHour = static_cast<WORD>(tm.tm_hour);
    out->wMinute = static_cast<WORD>(tm.tm_min);
    out->wSecond = static_cast<WORD>(tm.tm_sec);
}

DWORD WINAPI GetCurrentProcessId(void) { return static_cast<DWORD>(getpid()); }
HWND WINAPI GetForegroundWindow(void) { return reinterpret_cast<HWND>(static_cast<std::intptr_t>(1)); }

DWORD WINAPI GetWindowThreadProcessId(HWND, DWORD* pid) {
    const DWORD id = static_cast<DWORD>(getpid());
    if (pid) *pid = id;
    return id;
}

static std::string current_executable() {
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(buf)) return {};
    buf[n] = '\0';
    return std::string(buf, static_cast<size_t>(n));
}

DWORD WINAPI GetModuleFileNameW(HMODULE, LPWSTR out, DWORD size) {
    if (!out || !size) return 0;
    const std::string path = current_executable();
    size_t n = 0;
    for (; n + 1 < size && n < path.size(); ++n) out[n] = static_cast<wchar_t>(static_cast<unsigned char>(path[n]));
    out[n] = L'\0';
    return static_cast<DWORD>(n);
}

DWORD WINAPI GetModuleFileNameA(HMODULE, LPSTR out, DWORD size) {
    if (!out || !size) return 0;
    const std::string path = current_executable();
    const size_t n = std::min<size_t>(path.size(), size - 1);
    std::memcpy(out, path.data(), n);
    out[n] = '\0';
    return static_cast<DWORD>(n);
}

DWORD WINAPI GetFileAttributesA(LPCSTR path) {
    if (!path || !*path) return INVALID_FILE_ATTRIBUTES;
    const std::string p = normalize_path(path);
    struct stat st{};
    if (stat(p.c_str(), &st) != 0) return INVALID_FILE_ATTRIBUTES;
    if (S_ISDIR(st.st_mode)) return FILE_ATTRIBUTE_DIRECTORY;
    return FILE_ATTRIBUTE_ARCHIVE;
}

BOOL WINAPI GetFileAttributesExA(LPCSTR path, int, WIN32_FILE_ATTRIBUTE_DATA* out) {
    if (!path || !out) { g_last_error = 2; return FALSE; }
    const std::string p = normalize_path(path);
    struct stat st{};
    if (stat(p.c_str(), &st) != 0) { g_last_error = 2; return FALSE; }
    std::memset(out, 0, sizeof(*out));
    out->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    out->ftCreationTime = to_filetime(st.st_mtime);
    out->ftLastAccessTime = to_filetime(st.st_atime);
    out->ftLastWriteTime = to_filetime(st.st_mtime);
    out->nFileSizeHigh = static_cast<DWORD>(static_cast<std::uint64_t>(st.st_size) >> 32);
    out->nFileSizeLow = static_cast<DWORD>(static_cast<std::uint64_t>(st.st_size) & 0xffffffffull);
    return TRUE;
}

HANDLE WINAPI FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA* out) {
    if (!pattern || !out) { g_last_error = 2; return INVALID_HANDLE_VALUE; }
    std::string p = normalize_path(pattern);
    std::string dir, mask;
    const size_t slash = p.find_last_of('/');
    if (slash == std::string::npos) {
        dir = ".";
        mask = p;
    } else {
        dir = slash == 0 ? "/" : p.substr(0, slash);
        mask = p.substr(slash + 1);
    }
    DIR* d = opendir(dir.c_str());
    if (!d) { g_last_error = 2; return INVALID_HANDLE_VALUE; }
    auto* state = new FindState();
    state->dir = dir;
    while (dirent* e = readdir(d)) {
        if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
        if (fnmatch(mask.c_str(), e->d_name, 0) == 0) state->names.push_back(e->d_name);
    }
    closedir(d);
    if (state->names.empty()) {
        delete state;
        g_last_error = 2;
        return INVALID_HANDLE_VALUE;
    }
    std::sort(state->names.begin(), state->names.end());
    fill_find_data(dir, state->names[0], out);
    state->next = 1;
    return state;
}

BOOL WINAPI FindNextFileA(HANDLE handle, WIN32_FIND_DATAA* out) {
    auto* state = static_cast<FindState*>(handle);
    if (!state || !out || state->next >= state->names.size()) { g_last_error = 18; return FALSE; }
    fill_find_data(state->dir, state->names[state->next], out);
    ++state->next;
    return TRUE;
}

BOOL WINAPI FindClose(HANDLE handle) {
    delete static_cast<FindState*>(handle);
    return TRUE;
}

HMODULE WINAPI LoadLibraryA(LPCSTR name) {
    if (!name) return nullptr;
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("xinput") != std::string::npos && g_input && g_input->pad) {
        return reinterpret_cast<HMODULE>(static_cast<std::intptr_t>(0x58494e50));
    }
    return nullptr;
}

FARPROC WINAPI GetProcAddress(HMODULE module, LPCSTR name) {
    if (!module || !name) return nullptr;
    if (std::strcmp(name, "XInputGetState") == 0) return reinterpret_cast<FARPROC>(&shim_XInputGetState);
    return nullptr;
}

DWORD WINAPI XInputGetState(DWORD index, XINPUT_STATE* state) {
    return shim_XInputGetState(index, state);
}

BOOL WINAPI FreeLibrary(HMODULE) { return TRUE; }

short WINAPI GetAsyncKeyState(int vk) { return key_is_down(vk) ? static_cast<short>(0x8000u) : 0; }

void WINAPI AcquireSRWLockExclusive(SRWLOCK* lock) { if (lock) pthread_rwlock_wrlock(&lock->lock); }
void WINAPI AcquireSRWLockShared(SRWLOCK* lock) { if (lock) pthread_rwlock_rdlock(&lock->lock); }
void WINAPI ReleaseSRWLockExclusive(SRWLOCK* lock) { if (lock) pthread_rwlock_unlock(&lock->lock); }
void WINAPI ReleaseSRWLockShared(SRWLOCK* lock) { if (lock) pthread_rwlock_unlock(&lock->lock); }

LONG WINAPI InterlockedExchange(volatile LONG* target, LONG value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}
LONG WINAPI InterlockedOr(volatile LONG* target, LONG value) {
    return __atomic_fetch_or(target, value, __ATOMIC_SEQ_CST);
}

SIZE_T WINAPI VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION* out, SIZE_T length) {
    if (!address || !out || length < sizeof(*out)) return 0;
    std::memset(out, 0, sizeof(*out));
    const std::uintptr_t want = reinterpret_cast<std::uintptr_t>(address);
    std::ifstream maps("/proc/self/maps");
    if (!maps) return 0;
    std::string line;
    while (std::getline(maps, line)) {
        unsigned long long start = 0, end = 0;
        char perms[8] = {};
        if (std::sscanf(line.c_str(), "%llx-%llx %4s", &start, &end, perms) != 3) continue;
        if (want < start || want >= end) continue;
        out->BaseAddress = reinterpret_cast<void*>(static_cast<std::uintptr_t>(start));
        out->AllocationBase = out->BaseAddress;
        out->RegionSize = static_cast<SIZE_T>(end - start);
        out->State = MEM_COMMIT;
        DWORD protect = PAGE_READWRITE;
        if (perms[0] == 'r' && perms[1] == 'x') protect = PAGE_EXECUTE_READ;
        else if (perms[0] == 'r' && perms[1] == '-') protect = PAGE_READONLY;
        else if (perms[0] == 'r' && perms[1] == 'w' && perms[2] == 'x') protect = PAGE_EXECUTE_READWRITE;
        out->Protect = protect;
        out->AllocationProtect = protect;
        out->Type = 0x20000u;   // MEM_PRIVATE
        return sizeof(*out);
    }
    return 0;
}

void WINAPI Sleep(DWORD ms) { usleep(static_cast<useconds_t>(ms) * 1000u); }
DWORD WINAPI GetLastError(void) { return g_last_error; }
void WINAPI SetLastError(DWORD error) { g_last_error = error; }

int __cdecl _stricmp(const char* a, const char* b) { return strcasecmp(a ? a : "", b ? b : ""); }
int __cdecl _wcsicmp(const wchar_t* a, const wchar_t* b) {
    if (!a) a = L"";
    if (!b) b = L"";
    for (;; ++a, ++b) {
        const wint_t ca = static_cast<wint_t>(std::towlower(*a));
        const wint_t cb = static_cast<wint_t>(std::towlower(*b));
        if (ca != cb) return ca < cb ? -1 : 1;
        if (!ca) return 0;
    }
}

NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, PUCHAR input, ULONG input_size, PUCHAR output, ULONG output_size) {
    if (!output || output_size < 32) return static_cast<NTSTATUS>(0xc000000du);   // STATUS_INVALID_PARAMETER
    if (!input && input_size) return static_cast<NTSTATUS>(0xc000000du);
    Sha256 sha;
    if (input && input_size) sha.update(input, input_size);
    const auto digest = sha.finish();
    std::memcpy(output, digest.data(), digest.size());
    return STATUS_SUCCESS;
}

}  // extern "C"
