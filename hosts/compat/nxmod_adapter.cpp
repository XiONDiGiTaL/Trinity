// SPDX-License-Identifier: GPL-3.0-or-later
// NXP compatibility host for the existing nxrt code-mod ABI.
//
// This file is linked into an NXP plugin DLL. It exports nxmod_init, which the
// existing EmblemWeave / fefw-recomp / ObeliskChamber loaders already call, and
// builds the NXP host table from the NxModApi they pass in. A future native host
// adapter can implement the same NXP table directly and call nxp_get_plugin.
//
// The adapter is deliberately conservative: it exposes only capabilities that
// the runtime actually provides, and it never pretends that a missing interface
// exists. A plugin can therefore run unchanged on a v4 host without UI and on a
// v4 host with panels.

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"
#include "trinity/registry_client.h"

// The adapter must compile against the real NxModApi 7 header. An older API 6
// header in an external checkout must fail the build instead of silently
// compiling out the appended notice callback.
#if !defined(NXMOD_API_VERSION) || (NXMOD_API_VERSION < 7)
#error "Trinity requires the NxModApi 7 header (NXMOD_API_VERSION >= 7, including the appended notice callback)"
#endif
static_assert(offsetof(NxModApi, version) == 0, "NxModApi keeps version first");
static_assert(offsetof(NxModApi, size) == sizeof(uint32_t), "NxModApi keeps size second");
static_assert(offsetof(NxModApi, notice) == offsetof(NxModApi, get_interface) +
                  sizeof(void (*)(const NxModApi*, int, const char*)),
              "NxModApi 7 appends notice after get_interface without moving older members");

namespace {

constexpr const char* kSettingsFile = ".nxp-settings.ini";

const NxModApi* g_api = nullptr;
const NxpPluginDesc* g_desc = nullptr;
NxpHostApi g_host{};   // must outlive nxmod_init: the plugin may keep this pointer
std::string g_plugin_dir;
std::string g_host_id;
std::string g_host_name;
std::string g_host_version;

bool g_ui_available = false;
bool g_input_available = false;
bool g_capture_available = false;
bool g_render_available = false;
bool g_graphics_available = false;
bool g_settings_available = false;
bool g_files_available = false;
bool g_frame_available = false;
bool g_notice_available = false;
const NxpNoticeApi* g_native_notice = nullptr;
bool g_initialized = false;
bool g_host_ready = false;
bool g_shutting_down = false;
bool g_atexit_registered = false;

std::mutex g_state_mu;
std::mutex g_settings_mu;
std::map<std::string, std::string> g_settings;

std::string join(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    return dir + ((last == '/' || last == '\\') ? "" : "/") + name;
}

std::string module_path() {
#ifdef _WIN32
    wchar_t buf[32768];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), out.data(), bytes, nullptr, nullptr) != bytes) return {};
    return out;
#else
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(buf) - 1) return {};
    buf[n] = '\0';
    return std::string(buf, static_cast<size_t>(n));
#endif
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void detect_host() {
    const std::string path = lower(module_path());
    const size_t slash = path.find_last_of("\\/");
    const std::string exe = slash == std::string::npos ? path : path.substr(slash + 1);
    if (path.find("emblemweave") != std::string::npos) {
        g_host_id = "emblemweave";
        g_host_name = "EmblemWeave";
    } else if (path.find("obeliskchamber") != std::string::npos || exe.rfind("obelisk", 0) == 0) {
        g_host_id = "obelisk-chamber";
        g_host_name = "ObeliskChamber";
    } else if (path.find("fefw-recomp") != std::string::npos || exe == "fefw" || exe == "fefw.exe") {
        g_host_id = "fefw-recomp";
        g_host_name = "fefw-recomp";
    } else {
        // A host path is not an ABI. Plugins must use capabilities, not this
        // fallback, for behaviour. It exists so diagnostics still identify the
        // process when the adapter is used from a development harness.
        g_host_id = "nxmod-compatible";
        g_host_name = "NXMod-compatible host";
    }
    g_host_version = "nxmod-api-" + std::to_string(g_api ? g_api->version : 0);
}

// NxModApi tables only grow at the end. Check the runtime's declared size
// before reading any member added after the API version that table came from,
// so a real API 3-6 table with a smaller sizeof is never read out of bounds.
bool has_log_field() {
    return g_api && g_api->size >= offsetof(NxModApi, log) + sizeof(g_api->log);
}

bool has_frame_field() {
    return g_api && g_api->size >= offsetof(NxModApi, on_frame) + sizeof(g_api->on_frame);
}

bool has_file_fields() {
    return g_api && g_api->size >= offsetof(NxModApi, read_file) + sizeof(g_api->read_file) &&
           g_api->size >= offsetof(NxModApi, write_file) + sizeof(g_api->write_file);
}

bool has_panel_fields() {
    return g_api && g_api->version >= 4 &&
           g_api->size >= offsetof(NxModApi, add_panel) + sizeof(g_api->add_panel) &&
           g_api->size >= offsetof(NxModApi, panel_visible) + sizeof(g_api->panel_visible);
}

bool has_get_interface_field() {
    return g_api && g_api->version >= 6 &&
           g_api->size >= offsetof(NxModApi, get_interface) + sizeof(g_api->get_interface);
}

bool has_notice_field() {
    return g_api && g_api->version >= 7 &&
           g_api->size >= offsetof(NxModApi, notice) + sizeof(g_api->notice);
}

void host_log(const NxpHostApi*, int level, const char* message) {
    if (!has_log_field() || !g_api->log) return;
    if (level < NXP_LOG_ERROR) level = NXP_LOG_ERROR;
    if (level > NXP_LOG_DEBUG) level = NXP_LOG_DEBUG;
    g_api->log(g_api, level, message ? message : "");
}

bool valid_key(const char* key) {
    if (!key || !*key) return false;
    for (const unsigned char c : std::string(key)) {
        if (!(std::isalnum(c) || c == '_' || c == '.' || c == '-')) return false;
    }
    return true;
}

std::string* find_setting(const char* key) {
    if (!key) return nullptr;
    const auto it = g_settings.find(key);
    return it == g_settings.end() ? nullptr : &it->second;
}

void load_settings() {
    if (!has_file_fields() || !g_api->read_file) return;
    const std::string path = join(g_plugin_dir, kSettingsFile);
    const int64_t size = g_api->read_file(path.c_str(), nullptr, 0);
    if (size <= 0) return;
    std::vector<char> data(static_cast<size_t>(size));
    if (g_api->read_file(path.c_str(), data.data(), data.size()) != size) return;
    std::string text(data.begin(), data.end());
    size_t at = 0;
    while (at <= text.size()) {
        const size_t end = text.find('\n', at);
        std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() + 1 : end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key.empty() || key[0] == '#' || key[0] == ';') continue;
        if (!valid_key(key.c_str())) continue;
        g_settings.emplace(std::move(key), std::move(value));
    }
}

int flush_locked() {
    if (!has_file_fields() || !g_api->write_file) return 0;
    std::string text;
    for (const auto& [key, value] : g_settings) {
        text += key;
        text += '=';
        text += value;
        text += '\n';
    }
    const std::string path = join(g_plugin_dir, kSettingsFile);
    return g_api->write_file(path.c_str(), text.data(), text.size()) ? 1 : 0;
}

// Parse one complete decimal integer without calling glibc's C23-redirected
// strtol, so the Linux module keeps its GLIBC_2.34 baseline on newer builders.
bool parse_int(const std::string& text, int& out) {
    size_t i = 0;
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n' || text[i] == '\v' || text[i] == '\f')) ++i;
    bool negative = false;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
        negative = text[i] == '-';
        ++i;
    }
    if (i == text.size()) return false;
    long long value = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
        if (value > static_cast<long long>(INT_MAX) + 1) return false;
    }
    if (negative) value = -value;
    if (value < INT_MIN || value > INT_MAX) return false;
    out = static_cast<int>(value);
    return true;
}

int settings_get_int(const char* key, int fallback) {
    if (!valid_key(key)) return fallback;
    std::lock_guard<std::mutex> lock(g_settings_mu);
    const std::string* v = find_setting(key);
    if (!v || v->empty()) return fallback;
    int out = 0;
    return parse_int(*v, out) ? out : fallback;
}

int settings_set_int(const char* key, int value) {
    if (!valid_key(key)) return 0;
    std::lock_guard<std::mutex> lock(g_settings_mu);
    g_settings[key] = std::to_string(value);
    return flush_locked();
}

int settings_get_string(const char* key, char* out, uint32_t cap, const char* fallback) {
    if (!valid_key(key)) return -1;
    std::lock_guard<std::mutex> lock(g_settings_mu);
    const std::string* v = find_setting(key);
    const std::string value = v ? *v : (fallback ? fallback : "");
    if (out && cap) {
        const size_t n = std::min<size_t>(value.size(), cap - 1);
        std::memcpy(out, value.data(), n);
        out[n] = '\0';
    }
    return value.size() > static_cast<size_t>(INT_MAX) ? INT_MAX : static_cast<int>(value.size());
}

int settings_set_string(const char* key, const char* value) {
    if (!valid_key(key) || !value) return 0;
    const std::string v(value);
    if (v.find('\n') != std::string::npos || v.find('\r') != std::string::npos) return 0;
    std::lock_guard<std::mutex> lock(g_settings_mu);
    g_settings[key] = v;
    return flush_locked();
}

int settings_flush() {
    std::lock_guard<std::mutex> lock(g_settings_mu);
    return flush_locked();
}

std::string resolve_plugin_path(const char* path) {
    if (!path || !*path) return {};
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p[0] == '/' || (p.size() > 1 && p[1] == ':')) return {};
    size_t at = 0;
    while (at <= p.size()) {
        const size_t slash = p.find('/', at);
        const std::string part = p.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
        if (part.empty() || part == "." || part == "..") return {};
        if (slash == std::string::npos) break;
        at = slash + 1;
    }
    return join(g_plugin_dir, p);
}

int64_t file_read(const char* path, void* buf, uint64_t cap) {
    if (!has_file_fields() || !g_api->read_file) return -1;
    const std::string full = resolve_plugin_path(path);
    if (full.empty()) return -1;
    return g_api->read_file(full.c_str(), buf, cap);
}

int file_write(const char* path, const void* data, uint64_t size) {
    if (!has_file_fields() || !g_api->write_file) return 0;
    const std::string full = resolve_plugin_path(path);
    if (full.empty()) return 0;
    return g_api->write_file(full.c_str(), data, size) ? 1 : 0;
}

struct PanelBinding {
    NxpPanelFn fn;
    void* user;
};

void panel_trampoline(const NxModUi* host_ui, void* user) {
    auto* binding = static_cast<PanelBinding*>(user);
    if (!binding || !binding->fn) return;
    if (!host_ui) return;
    // Keep the canvas at version 1. Headings, selectable rows and progress bars
    // are plugin-side compositions over these v1 calls; a version bump for them
    // would gate behavior every host already has and break strict v1 plugins
    // that check `version == 1`. Reserve a new version for real host primitives.
    NxpUiCanvas canvas{};
    std::memcpy(&canvas, host_ui, sizeof(canvas));
    canvas.size = sizeof(NxpUiCanvas);
    canvas.version = 1;
    binding->fn(&canvas, binding->user);
}

int panel_add(const char* title, NxpPanelFn fn, void* user) {
    if (!has_panel_fields() || !g_api->add_panel || !title || !*title || !fn) return 0;
    auto* binding = new PanelBinding{fn, user};
    if (!g_api->add_panel(title, &panel_trampoline, binding)) {
        delete binding;
        return 0;
    }
    return 1;
}

int panel_visible() {
    return has_panel_fields() && g_api->panel_visible ? g_api->panel_visible() : 0;
}

struct FrameBinding {
    NxpFrameFn fn;
    void* user;
};

void frame_trampoline(::Ctx*, void* user) {
    auto* binding = static_cast<FrameBinding*>(user);
    if (binding && binding->fn) binding->fn(binding->user);
}

int frame_on_frame(NxpFrameFn fn, void* user) {
    if (!has_frame_field() || !g_api->on_frame || !fn) return 0;
    auto* binding = new FrameBinding{fn, user};
    g_api->on_frame(&frame_trampoline, binding);
    return 1;
}

// NxModApi v7 notice: forward to the per-mod table and keep its original api
// pointer so the host attributes the notice to this mod. A v6 host that
// exposes a valid native nxp.notice table is forwarded to its validated table.
// Hosts with neither do not advertise the capability and get_interface answers
// NULL; the plugin then uses its ordinary logging fallback.
bool native_notice_available() {
    return has_notice_field() && g_api->notice != nullptr;
}

const void* native_get_interface(const char* name, uint32_t version) {
    if (has_get_interface_field() && g_api->get_interface) return g_api->get_interface(g_api, name, version);
    return nullptr;
}

const NxpNoticeApi* validate_native_notice(const void* raw) {
    if (!raw) return nullptr;
    const auto* table = static_cast<const NxpNoticeApi*>(raw);
    // Check the declared size first: a table shorter than v1 must not have its
    // version or post member read.
    if (table->size < NXP_NOTICE_API_V1_SIZE) return nullptr;
    if (table->version < 1 || !table->post) return nullptr;
    return table;
}

void notice_post(int level, const char* text) {
    if (!text || !*text) return;
    if (level < NXP_LOG_ERROR || level > NXP_NOTICE_SUCCESS) level = NXP_LOG_INFO;
    // Holding the state lock across the host callback makes a concurrent
    // shutdown wait for an in-flight post, then clear the pointers. Every post
    // after shutdown starts is a safe no-op through this table or a stale copy.
    std::lock_guard<std::mutex> lock(g_state_mu);
    if (!g_host_ready || g_shutting_down || !g_api) return;
    if (native_notice_available()) {
        g_api->notice(g_api, level, text);
        return;
    }
    if (g_native_notice && g_native_notice->post) {
        g_native_notice->post(level, text);
    }
}

NxpUiApi g_ui{};
NxpSettingsApi g_settings_api{};
NxpFileApi g_files_api{};
NxpFrameApi g_frame_api{};
NxpHostInfoApi g_host_info{};
NxpNoticeApi g_notice_api{};

// Single clearing path for descriptor rejection, declined/failed init and
// shutdown. Callers hold g_state_mu when other threads could observe state.
void clear_host_state() {
    g_api = nullptr;
    g_desc = nullptr;
    g_native_notice = nullptr;
    g_plugin_dir.clear();
    g_host_id.clear();
    g_host_name.clear();
    g_host_version.clear();
    g_ui_available = false;
    g_input_available = false;
    g_capture_available = false;
    g_render_available = false;
    g_graphics_available = false;
    g_settings_available = false;
    g_files_available = false;
    g_frame_available = false;
    g_notice_available = false;
    g_host_ready = false;
    g_shutting_down = false;
    g_host = {};
    g_ui = {};
    g_settings_api = {};
    g_files_api = {};
    g_frame_api = {};
    g_host_info = {};
    {
        std::lock_guard<std::mutex> lock(g_settings_mu);
        g_settings.clear();
    }
}

const void* host_get_interface(const NxpHostApi*, const char* name, uint32_t version) {
    if (!g_host_ready) return nullptr;
    if (!name) return nullptr;
    if (std::strcmp(name, TRINITY_REGISTRY_INTERFACE) == 0) {
        if (version > TRINITY_REGISTRY_VERSION) return nullptr;
        // Prefer a native NxModApi v6 provider when the host has one; otherwise
        // resolve the already-loaded Trinity module. Never create a registry
        // in the plugin itself.
        if (has_get_interface_field() && g_api->get_interface) {
            if (const void* native = g_api->get_interface(g_api, name, version)) return native;
        }
        return trinity_client_registry(version);
    }
    // A native v6 host may implement nxp.input / nxp.capture / nxp.render /
    // nxp.graphics itself (the EmblemWeave runtime does). Forward to it: the
    // adapter has no input gate and no renderer, so it must not answer for
    // those names on its own.
    if (std::strcmp(name, NXP_INTERFACE_INPUT) == 0 || std::strcmp(name, NXP_INTERFACE_CAPTURE) == 0 ||
        std::strcmp(name, NXP_INTERFACE_RENDER) == 0 || std::strcmp(name, NXP_INTERFACE_GRAPHICS) == 0) {
        if (has_get_interface_field() && g_api->get_interface) return g_api->get_interface(g_api, name, version);
        return nullptr;
    }
    if (std::strcmp(name, NXP_INTERFACE_NOTICE) == 0) {
        if (version > 1) return nullptr;
        if (native_notice_available()) return &g_notice_api;
        // A host with a validated native nxp.notice table but no NxModApi v7
        // notice: forward to the validated table. Invalid tables answer NULL.
        return g_native_notice;
    }
    if (version > 1) return nullptr;
    if (std::strcmp(name, NXP_INTERFACE_HOST) == 0) return &g_host_info;
    if (std::strcmp(name, NXP_INTERFACE_NXMOD) == 0) return g_api;
    if (std::strcmp(name, NXP_INTERFACE_UI) == 0) return g_ui_available ? &g_ui : nullptr;
    if (std::strcmp(name, NXP_INTERFACE_SETTINGS) == 0) return g_settings_available ? &g_settings_api : nullptr;
    if (std::strcmp(name, NXP_INTERFACE_FILES) == 0) return g_files_available ? &g_files_api : nullptr;
    if (std::strcmp(name, NXP_INTERFACE_FRAME) == 0) return g_frame_available ? &g_frame_api : nullptr;
    return nullptr;
}

void build_host(NxpHostApi* host) {
    detect_host();

    g_ui_available = has_panel_fields() && g_api->add_panel && g_api->panel_visible;
    g_settings_available = g_api->version >= 3 && has_file_fields() && g_api->read_file && g_api->write_file;
    g_files_available = g_api->version >= 3 && has_file_fields() && g_api->read_file && g_api->write_file;
    g_frame_available = has_frame_field() && g_api->on_frame != nullptr;

    g_ui = {sizeof(NxpUiApi), 1, &panel_add, &panel_visible};
    g_settings_api = {sizeof(NxpSettingsApi), 1, &settings_get_int, &settings_set_int,
                      &settings_get_string, &settings_set_string, &settings_flush};
    g_files_api = {sizeof(NxpFileApi), 1, &file_read, &file_write};
    g_frame_api = {sizeof(NxpFrameApi), 1, &frame_on_frame};
    *host = {};
    host->abi_version = NXP_ABI_VERSION;
    host->size = sizeof(NxpHostApi);
    host->host_id = g_host_id.c_str();
    host->host_name = g_host_name.c_str();
    host->host_version = g_host_version.c_str();
    host->plugin_dir = g_plugin_dir.c_str();
    host->capabilities = NXP_CAP_HOST_INFO | NXP_CAP_LOG;
    host->capabilities |= NXP_CAP_NXMOD;
    if (trinity_client_available()) host->capabilities |= NXP_CAP_REGISTRY;
    // Ask the native host whether it really has these; the bits are advisory and
    // get_interface stays authoritative. Validate any native nxp.notice table
    // before advertising it or returning it to a plugin.
    g_input_available = native_get_interface(NXP_INTERFACE_INPUT, 1) != nullptr;
    g_capture_available = native_get_interface(NXP_INTERFACE_CAPTURE, 1) != nullptr;
    g_render_available = native_get_interface(NXP_INTERFACE_RENDER, 1) != nullptr;
    g_graphics_available = native_get_interface(NXP_INTERFACE_GRAPHICS, 1) != nullptr;
    g_native_notice = validate_native_notice(native_get_interface(NXP_INTERFACE_NOTICE, 1));
    g_notice_available = native_notice_available() || g_native_notice != nullptr;
    g_notice_api = {sizeof(NxpNoticeApi), 1, &notice_post};
    if (g_notice_available) host->capabilities |= NXP_CAP_NOTICE;
    if (g_input_available) host->capabilities |= NXP_CAP_INPUT;
    if (g_capture_available) host->capabilities |= NXP_CAP_CAPTURE;
    if (g_render_available) host->capabilities |= NXP_CAP_RENDER;
    if (g_graphics_available) host->capabilities |= NXP_CAP_GRAPHICS;
    if (g_ui_available) host->capabilities |= NXP_CAP_UI_PANEL | NXP_CAP_UI_WIDGETS;
    if (g_settings_available) host->capabilities |= NXP_CAP_SETTINGS;
    if (g_files_available) host->capabilities |= NXP_CAP_FILES;
    if (g_frame_available) host->capabilities |= NXP_CAP_FRAME;
    host->log = &host_log;
    host->get_interface = &host_get_interface;

    // game_language stays NULL: NxModApi reports no game language, so the adapter
    // says it does not know instead of guessing from the OS locale.
    g_host_info = {sizeof(NxpHostInfoApi), 1, g_api->version, NXP_ABI_VERSION,
                   host->host_id, host->host_name, host->host_version,
                   host->capabilities, nullptr};

    if (g_settings_available) load_settings();
}

void shutdown_once() {
    const NxpPluginDesc* desc = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_state_mu);
        if (!g_initialized) return;
        g_initialized = false;
        g_shutting_down = true;
        desc = g_desc;
    }
    if (desc && desc->shutdown) desc->shutdown();
    // Drop every retained host pointer after the plugin ran its shutdown. A
    // host that still holds an old callback cannot make the adapter call into a
    // torn-down runtime; later notice calls have no interface to reach.
    std::lock_guard<std::mutex> lock(g_state_mu);
    clear_host_state();
}

// The layout of NxpUiCanvas v1 is intentionally a copy of NxModUi v4. These
// checks make a host-ABI change fail at compile time instead of at the first
// widget call.
static_assert(sizeof(NxpUiCanvas) == sizeof(NxModUi), "NxpUiCanvas v1 must match NxModUi v4");
static_assert(offsetof(NxpUiCanvas, text) == offsetof(NxModUi, text), "text offset");
static_assert(offsetof(NxpUiCanvas, text_disabled) == offsetof(NxModUi, text_disabled), "text_disabled offset");
static_assert(offsetof(NxpUiCanvas, text_colored) == offsetof(NxModUi, text_colored), "text_colored offset");
static_assert(offsetof(NxpUiCanvas, checkbox) == offsetof(NxModUi, checkbox), "checkbox offset");
static_assert(offsetof(NxpUiCanvas, slider_float) == offsetof(NxModUi, slider_float), "slider_float offset");
static_assert(offsetof(NxpUiCanvas, slider_int) == offsetof(NxModUi, slider_int), "slider_int offset");
static_assert(offsetof(NxpUiCanvas, button) == offsetof(NxModUi, button), "button offset");
static_assert(offsetof(NxpUiCanvas, same_line) == offsetof(NxModUi, same_line), "same_line offset");
static_assert(offsetof(NxpUiCanvas, separator) == offsetof(NxModUi, separator), "separator offset");
static_assert(offsetof(NxpUiCanvas, begin_disabled) == offsetof(NxModUi, begin_disabled), "begin_disabled offset");
static_assert(offsetof(NxpUiCanvas, end_disabled) == offsetof(NxModUi, end_disabled), "end_disabled offset");
static_assert(offsetof(NxpUiCanvas, tree_node) == offsetof(NxModUi, tree_node), "tree_node offset");
static_assert(offsetof(NxpUiCanvas, tree_pop) == offsetof(NxModUi, tree_pop), "tree_pop offset");
static_assert(offsetof(NxpUiCanvas, tooltip) == offsetof(NxModUi, tooltip), "tooltip offset");

}  // namespace

extern "C" const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);

#if defined(_WIN32)
#define NXMOD_EXPORT extern "C" __declspec(dllexport)
#else
#define NXMOD_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#if defined(NXP_ENABLE_EARLY)
// Opt-in: a plugin that already exports nxmod_early must not link this to avoid
// a duplicate symbol. Define NXP_ENABLE_EARLY when building a plugin whose
// NxpPluginDesc carries the appended `early` callback.
NXMOD_EXPORT int nxmod_early(const NxModApi* api, const char* mod_dir) {
    if (!api || !mod_dir || !*mod_dir) return 1;
    if (api->size < sizeof(uint32_t) * 2) return 1;

    {
        std::lock_guard<std::mutex> lock(g_state_mu);
        clear_host_state();
        g_api = api;
        g_plugin_dir = mod_dir;
        g_host_ready = true;
    }
    detect_host();

    const NxpPluginDesc* desc = nxp_get_plugin(NXP_ABI_VERSION);
    if (!desc || desc->abi_version != NXP_ABI_VERSION || desc->size < NXP_PLUGIN_DESC_V1_SIZE || !desc->init) {
        host_log(nullptr, NXP_LOG_ERROR, "plugin does not export a compatible nxp_get_plugin descriptor");
        std::lock_guard<std::mutex> lock(g_state_mu);
        clear_host_state();
        return 1;
    }
    g_desc = desc;
    build_host(&g_host);

    // The original NXP descriptor ends at shutdown. Only newer descriptors
    // carry the appended early callback; never read past an older size.
    if (desc->size >= NXP_PLUGIN_DESC_V1_EARLY_SIZE && desc->early) {
        const int rc = desc->early(&g_host);
        if (rc != NXP_OK) {
            host_log(nullptr, NXP_LOG_WARN, "plugin declined during nxmod_early");
            std::lock_guard<std::mutex> lock(g_state_mu);
            clear_host_state();
            return 1;
        }
    }
    return 0;
}
#endif  // NXP_ENABLE_EARLY

NXMOD_EXPORT int nxmod_init(const NxModApi* api, const char* mod_dir) {
    if (!api || !mod_dir || !*mod_dir) return 1;
    if (api->size < sizeof(uint32_t) * 2) return 1;

    {
        std::lock_guard<std::mutex> lock(g_state_mu);
        clear_host_state();
        g_api = api;
        g_plugin_dir = mod_dir;
        g_initialized = false;
        g_host_ready = true;
    }
    detect_host();

    const NxpPluginDesc* desc = nxp_get_plugin(NXP_ABI_VERSION);
    if (!desc || desc->abi_version != NXP_ABI_VERSION || desc->size < NXP_PLUGIN_DESC_V1_SIZE || !desc->init) {
        host_log(nullptr, NXP_LOG_ERROR, "plugin does not export a compatible nxp_get_plugin descriptor");
        std::lock_guard<std::mutex> lock(g_state_mu);
        clear_host_state();
        return 1;
    }
    g_desc = desc;

    build_host(&g_host);

    if (api->version < 4) {
        host_log(nullptr, NXP_LOG_WARN, "host has no NXP UI capability (nxmod API below 4); plugin will run headless");
    }

    const int rc = desc->init(&g_host);
    if (rc != NXP_OK) {
        host_log(nullptr, NXP_LOG_ERROR, "plugin initialization failed");
        std::lock_guard<std::mutex> lock(g_state_mu);
        clear_host_state();
        return 1;
    }

    {
        std::lock_guard<std::mutex> lock(g_state_mu);
        g_initialized = true;
    }
    if (!g_atexit_registered) {
        g_atexit_registered = true;
        std::atexit(&shutdown_once);
    }
    return 0;
}

// EmblemWeave's optional play-mode-stop export. Hosts that know it call it
// once so a plugin can join workers and release host state before its hooks,
// callbacks and panels are removed. Older hosts ignore the extra export and
// rely on process exit. Repeated calls are safe no-ops.
NXMOD_EXPORT void nxmod_shutdown(void) {
    shutdown_once();
}
