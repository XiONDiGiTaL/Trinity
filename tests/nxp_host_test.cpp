// SPDX-License-Identifier: GPL-3.0-or-later
//
// A host harness for CI and for checking the adapter without a game. It
// implements NxpHostApi directly, loads a plugin DLL, and exercises discovery,
// init, settings, the panel, the frame callback and shutdown.
//
// Usage: nxp_host_test <plugin.dll> [trinity|demo]
// The optional mode only selects which persisted keys the harness inspects.

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "nxp/nxp.h"
#include "trinity/compat_interface.h"
#include "trinity/registry.h"

namespace {

#ifdef _WIN32
using ModuleHandle = HMODULE;
ModuleHandle load_module(const char* path) { return LoadLibraryA(path); }
void close_module(ModuleHandle module) { FreeLibrary(module); }
void* module_symbol(ModuleHandle module, const char* name) { return reinterpret_cast<void*>(GetProcAddress(module, name)); }
std::string load_error_text() { return std::to_string(static_cast<unsigned long>(GetLastError())); }
#else
using ModuleHandle = void*;
ModuleHandle load_module(const char* path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void close_module(ModuleHandle module) { if (module) dlclose(module); }
void* module_symbol(ModuleHandle module, const char* name) { return dlsym(module, name); }
std::string load_error_text() { const char* error = dlerror(); return error ? error : "unknown dlopen error"; }
#endif

struct MockState {
    std::map<std::string, std::string> settings;
    bool settings_flushed = false;
    int writes = 0;
    int panel_adds = 0;
    bool panel_visible = false;
    NxpPanelFn panel = nullptr;
    void* panel_user = nullptr;
    NxpFrameFn frame = nullptr;
    void* frame_user = nullptr;
    std::vector<std::string> logs;
    std::vector<std::string> text;
    bool toggle_checkbox = false;
    bool toggle_slider = false;
    bool press_reset = false;
    bool press_notice = false;
    // optional nxp.input / nxp.capture stubs (mode nxpinputtest)
    bool input_stub = false, capture_stub = false, notice_stub = false;
    int hold_calls = 0, release_calls = 0, capture_requests = 0;
    std::string hold_id, capture_path;
    uint32_t capture_id = 7;
    std::vector<std::pair<int, std::string>> notices;
} g;

// The mock host callbacks may be called from a plugin worker thread, so its
// log and notice collections need the same thread safety a real host provides.
std::mutex g_mu;

void host_log(const NxpHostApi*, int level, const char* message) {
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "[%d] ", level);
    std::lock_guard<std::mutex> lock(g_mu);
    g.logs.push_back(prefix + std::string(message ? message : ""));
}

int settings_get_int(const char* key, int fallback) {
    const auto it = g.settings.find(key ? key : "");
    if (it == g.settings.end()) return fallback;
    return std::atoi(it->second.c_str());
}

int settings_set_int(const char* key, int value) {
    if (!key) return 0;
    g.settings[key] = std::to_string(value);
    ++g.writes;
    return 1;
}

int settings_get_string(const char* key, char* out, uint32_t cap, const char* fallback) {
    const auto it = g.settings.find(key ? key : "");
    const std::string value = it == g.settings.end() ? (fallback ? fallback : "") : it->second;
    if (out && cap) {
        const size_t n = value.size() < cap - 1 ? value.size() : cap - 1;
        std::memcpy(out, value.data(), n);
        out[n] = '\0';
    }
    return static_cast<int>(value.size());
}

int settings_set_string(const char* key, const char* value) {
    if (!key || !value) return 0;
    g.settings[key] = value;
    ++g.writes;
    return 1;
}

int settings_flush() {
    g.settings_flushed = true;
    return 1;
}

int64_t file_read(const char*, void*, uint64_t) { return -1; }
int file_write(const char*, const void*, uint64_t) { return 0; }

int ui_panel_add(const char* title, NxpPanelFn fn, void* user) {
    if (!title || !*title || !fn) return 0;
    ++g.panel_adds;
    g.panel = fn;
    g.panel_user = user;
    return 1;
}

int ui_panel_visible() { return g.panel_visible ? 1 : 0; }

void ui_text(const char* text) { g.text.push_back(text ? text : ""); }
void ui_text_disabled(const char* text) { g.text.push_back(text ? text : ""); }
void ui_text_colored(uint32_t, const char* text) { g.text.push_back(text ? text : ""); }

int ui_checkbox(const char*, int* value) {
    if (!value) return 0;
    if (g.toggle_checkbox) {
        *value = *value ? 0 : 1;
        g.toggle_checkbox = false;
        return 1;
    }
    return 0;
}

int ui_slider_float(const char*, float*, float, float, const char*) { return 0; }

int ui_slider_int(const char*, int* value, int min, int, const char*) {
    if (!value) return 0;
    if (g.toggle_slider) {
        *value = min + 10;
        g.toggle_slider = false;
        return 1;
    }
    return 0;
}

int ui_button(const char* label) {
    if (g.press_notice && label && std::strncmp(label, "Test notice", 11) == 0) {
        g.press_notice = false;
        return 1;
    }
    if (g.press_reset && label && std::strncmp(label, "Reset", 5) == 0) {
        g.press_reset = false;
        return 1;
    }
    return 0;
}

void ui_same_line() {}
void ui_separator(const char*) {}
void ui_begin_disabled(int) {}
void ui_end_disabled() {}
int ui_tree_node(const char*, int) { return 0; }
void ui_tree_pop() {}
void ui_tooltip(const char*) {}

NxpUiApi g_ui{};
NxpSettingsApi g_settings{};
NxpFileApi g_files{};
NxpFrameApi g_frame{};

int input_hold(const char* id);
void input_release(const char* id);
uint32_t capture_request(const char* path);
int capture_status(uint32_t id);

NxpInputApi g_input = {sizeof(NxpInputApi), 1, &input_hold, &input_release, nullptr, nullptr, nullptr};
NxpCaptureApi g_capture = {sizeof(NxpCaptureApi), 1, &capture_request, &capture_status};
void notice_post(int level, const char* text) {
    std::lock_guard<std::mutex> lock(g_mu);
    g.notices.emplace_back(level, text ? text : "");
}

std::vector<std::pair<int, std::string>> snapshot_notices() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.notices;
}

size_t notice_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.notices.size();
}

size_t log_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.logs.size();
}
NxpNoticeApi g_notice = {sizeof(NxpNoticeApi), 1, &notice_post};
uint32_t graphics_caps() { return NXP_GRAPHICS_CAP_POSTFX | NXP_GRAPHICS_CAP_HDR | NXP_GRAPHICS_CAP_FRAME_STATS; }
int graphics_info(NxpGraphicsInfo* out) {
    if (!out || out->version != 1 || out->size < NXP_GRAPHICS_INFO_V1_SIZE) return 0;
    NxpGraphicsInfo info{};
    info.size = sizeof(info);
    info.version = 1;
    info.capabilities = graphics_caps();
    info.output = NXP_GRAPHICS_OUTPUT_SDR8;
    info.width = 1920;
    info.height = 1080;
    info.flags = NXP_GRAPHICS_FLAG_POSTFX_ACTIVE;
    std::snprintf(info.renderer, sizeof(info.renderer), "%s", "vulkan");
    std::snprintf(info.upscaler, sizeof(info.upscaler), "%s", "fsr1");
    std::snprintf(info.frame_generation, sizeof(info.frame_generation), "%s", "off");
    std::snprintf(info.postfx_effect, sizeof(info.postfx_effect), "%s", "picture");
    *out = info;
    return 1;
}
int graphics_stats(NxpGraphicsStats* out) {
    if (!out || out->version != 1 || out->size < NXP_GRAPHICS_STATS_V1_SIZE) return 0;
    NxpGraphicsStats stats{};
    stats.size = sizeof(stats);
    stats.version = 1;
    stats.valid = 1;
    stats.frames = 1200;
    stats.avg_ms = 16.667;
    stats.max_ms = 18.0;
    stats.fps = 60.0;
    stats.low1_fps = 55.0;
    *out = stats;
    return 1;
}
NxpGraphicsApi g_graphics = {sizeof(NxpGraphicsApi), 1, &graphics_caps, &graphics_info, &graphics_stats};

const void* host_get_interface(const NxpHostApi*, const char* name, uint32_t version) {
    if (!name || version > 1) return nullptr;
    if (std::strcmp(name, NXP_INTERFACE_UI) == 0) return &g_ui;
    if (std::strcmp(name, NXP_INTERFACE_SETTINGS) == 0) return &g_settings;
    if (std::strcmp(name, NXP_INTERFACE_FILES) == 0) return &g_files;
    if (std::strcmp(name, NXP_INTERFACE_FRAME) == 0) return &g_frame;
    if (g.input_stub && std::strcmp(name, NXP_INTERFACE_INPUT) == 0) return &g_input;
    if (g.capture_stub && std::strcmp(name, NXP_INTERFACE_CAPTURE) == 0) return &g_capture;
    if (g.notice_stub && std::strcmp(name, NXP_INTERFACE_NOTICE) == 0) return &g_notice;
    if (std::strcmp(name, NXP_INTERFACE_GRAPHICS) == 0) return &g_graphics;
    return nullptr;
}

int frame_on(NxpFrameFn fn, void* user) {
    g.frame = fn;
    g.frame_user = user;
    return 1;
}

int input_hold(const char* id) {
    ++g.hold_calls;
    g.hold_id = id ? id : "";
    return 1;
}

void input_release(const char*) { ++g.release_calls; }

uint32_t capture_request(const char* path) {
    ++g.capture_requests;
    g.capture_path = path ? path : "";
    return g.capture_id;
}

int capture_status(uint32_t id) { return id == g.capture_id ? NXP_CAPTURE_WRITTEN : NXP_CAPTURE_UNKNOWN; }


bool contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string find_key_with_suffix(const char* suffix) {
    for (const auto& [key, value] : g.settings) {
        (void)value;
        if (key.size() >= std::strlen(suffix) && key.compare(key.size() - std::strlen(suffix), std::strlen(suffix), suffix) == 0) {
            return key;
        }
    }
    return {};
}

bool any_log_contains(const char* needle) {
    std::lock_guard<std::mutex> lock(g_mu);
    for (const auto& line : g.logs) {
        if (contains(line, needle)) return true;
    }
    return false;
}

bool any_text_contains(const char* needle) {
    for (const auto& line : g.text) {
        if (contains(line, needle)) return true;
    }
    return false;
}

NxpUiCanvas make_canvas() {
    NxpUiCanvas canvas{};
    canvas.size = sizeof(canvas);
    canvas.version = 1;
    canvas.text = &ui_text;
    canvas.text_disabled = &ui_text_disabled;
    canvas.text_colored = &ui_text_colored;
    canvas.checkbox = &ui_checkbox;
    canvas.slider_float = &ui_slider_float;
    canvas.slider_int = &ui_slider_int;
    canvas.button = &ui_button;
    canvas.same_line = &ui_same_line;
    canvas.separator = &ui_separator;
    canvas.begin_disabled = &ui_begin_disabled;
    canvas.end_disabled = &ui_end_disabled;
    canvas.tree_node = &ui_tree_node;
    canvas.tree_pop = &ui_tree_pop;
    canvas.tooltip = &ui_tooltip;
    return canvas;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: nxp_host_test <plugin> [trinity|demo]\n");
        return 2;
    }
    const std::string mode = argc == 3 ? argv[2] : "trinity";
    if (mode != "trinity" && mode != "demo" && mode != "nxpinputtest" && mode != "nxpinputnone" && mode != "notice" &&
        mode != "noticenone" && mode != "corenotice" && mode != "corenoticenone" && mode != "corenoticebadsize" &&
        mode != "corenoticebadversion" && mode != "corenoticenullpost") {
        std::fprintf(stderr, "unknown mode: %s\n", mode.c_str());
        return 2;
    }
    const bool core_notice_mode = mode == "corenotice" || mode == "corenoticenone" || mode == "corenoticebadsize" ||
                                  mode == "corenoticebadversion" || mode == "corenoticenullpost";

    ModuleHandle module = load_module(argv[1]);
    if (!module) {
        std::fprintf(stderr, "load failed: %s\n", load_error_text().c_str());
        return 1;
    }
    auto entry = reinterpret_cast<NxpGetPluginFn>(module_symbol(module, NXP_PLUGIN_ENTRY));
    if (!entry) {
        std::fprintf(stderr, "plugin does not export %s\n", NXP_PLUGIN_ENTRY);
        close_module(module);
        return 1;
    }

    const NxpPluginDesc* desc = entry(NXP_ABI_VERSION);
    if (!desc || desc->abi_version != NXP_ABI_VERSION || desc->size < NXP_PLUGIN_DESC_V1_SIZE || !desc->init ||
        !desc->shutdown) {
        std::fprintf(stderr, "plugin descriptor is not compatible\n");
        close_module(module);
        return 1;
    }

    g_ui = {sizeof(NxpUiApi), 1, &ui_panel_add, &ui_panel_visible};
    g_settings = {sizeof(NxpSettingsApi), 1, &settings_get_int, &settings_set_int,
                  &settings_get_string, &settings_set_string, &settings_flush};
    g_files = {sizeof(NxpFileApi), 1, &file_read, &file_write};
    g_frame = {sizeof(NxpFrameApi), 1, &frame_on};

    NxpHostApi host{};
    host.abi_version = NXP_ABI_VERSION;
    host.size = sizeof(host);
    host.host_id = "nxp-test-host";
    host.host_name = "NXP test host";
    host.host_version = "1.0";
    host.plugin_dir = ".";
    host.capabilities = NXP_CAP_HOST_INFO | NXP_CAP_LOG | NXP_CAP_UI_PANEL | NXP_CAP_UI_WIDGETS |
                        NXP_CAP_SETTINGS | NXP_CAP_FILES | NXP_CAP_FRAME | NXP_CAP_GRAPHICS;
    if (mode == "nxpinputtest") {
        g.input_stub = g.capture_stub = true;
        host.capabilities |= NXP_CAP_INPUT | NXP_CAP_CAPTURE;
    }
    if (mode == "notice") {
        g.notice_stub = true;
        host.capabilities |= NXP_CAP_NOTICE;
    }
    if (core_notice_mode && mode != "corenoticenone") {
        g.notice_stub = true;
        host.capabilities |= NXP_CAP_NOTICE;
        if (mode == "corenoticebadsize") g_notice.size = 8;
        else if (mode == "corenoticebadversion") g_notice.version = 0;
        else if (mode == "corenoticenullpost") g_notice.post = nullptr;
    }
    host.log = &host_log;
    host.get_interface = &host_get_interface;

    if (desc->init(&host) != NXP_OK) {
        std::fprintf(stderr, "init failed\n");
        close_module(module);
        return 1;
    }
    if (mode == "notice" || mode == "noticenone") {
        if (mode == "notice") {
            // The demo posts five synchronous notices at init, and its worker
            // finishes after about 200 ms with one more warning.
            for (int i = 0; i < 200 && notice_count() < 6; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        // In fallback mode this runs while the demo's worker is still sleeping.
        desc->shutdown();
        bool ok = true;
        if (mode == "notice") {
            const std::vector<std::pair<int, std::string>> expected = {
                {NXP_LOG_INFO, "Notice demo: informational notice"},
                {NXP_LOG_WARN, "Notice demo: warning notice"},
                {NXP_LOG_ERROR, "Notice demo: error notice"},
                {NXP_NOTICE_SUCCESS, "Notice demo: success notice"},
                {NXP_LOG_INFO, "Notice demo: buffer copied before reuse"},
                {NXP_LOG_WARN, "Notice demo: background task finished"},
            };
            const auto notices = snapshot_notices();
            ok = notices == expected;
            const size_t after_shutdown = notices.size();
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            ok = ok && snapshot_notices().size() == after_shutdown;
            std::printf("    notices %zu\n", notices.size());
        } else {
            const size_t logs_after_shutdown = log_count();
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            ok = snapshot_notices().empty() && any_log_contains("log fallback") &&
                 any_log_contains("[2] Notice demo: informational notice") &&
                 any_log_contains("[1] Notice demo: warning notice") &&
                 any_log_contains("[0] Notice demo: error notice") &&
                 any_log_contains("[2] Notice demo: success notice") &&
                 any_log_contains("[2] Notice demo: buffer copied before reuse") &&
                 log_count() == logs_after_shutdown;
            std::printf("    fallback logs %zu\n", log_count());
        }
        close_module(module);
        if (!ok) {
            std::fprintf(stderr, "notice demo did not use the expected host path (%s)\n", mode.c_str());
            return 1;
        }
        std::printf("PASS: nxp.notice %s\n", mode == "notice" ? "receives every severity, reuses buffers and shuts down the worker" :
                                                     "falls back to every severity in the log without late worker calls");
        return 0;
    }
    if (core_notice_mode) {
        if (!g.panel || g.panel_adds != 1) {
            std::fprintf(stderr, "Trinity Core did not register its panel in notice mode\n");
            close_module(module);
            return 1;
        }
        NxpUiCanvas canvas = make_canvas();
        g.text.clear();
        g.panel(&canvas, g.panel_user);
        const bool shows_available = any_text_contains("nxp.notice: host-rendered player notices available");
        const bool shows_unavailable = any_text_contains("This host has no nxp.notice interface; notices fall back to the log.");

        g.press_notice = true;
        g.text.clear();
        g.panel(&canvas, g.panel_user);
        desc->shutdown();
        bool ok = true;
        const auto notices = snapshot_notices();
        if (mode == "corenotice") {
            ok = notices.size() == 1 && notices[0].first == NXP_LOG_INFO &&
                 notices[0].second == "Trinity Core: host-rendered notices are available." &&
                 any_log_contains("nxp.notice available") && any_log_contains("test notice posted to host") &&
                 shows_available && !shows_unavailable;
            std::printf("    core notices %zu\n", notices.size());
        } else {
            ok = notices.empty() && any_log_contains("nxp.notice unavailable") &&
                 any_log_contains("test notice unavailable") && any_log_contains("falling back to log") &&
                 !any_log_contains("test notice posted to host") && shows_unavailable && !shows_available;
            std::printf("    core notices %zu (expected no submission)\n", notices.size());
        }
        close_module(module);
        if (!ok) {
            std::fprintf(stderr, "Trinity Core notice behavior failed (%s)\n", mode.c_str());
            return 1;
        }
        std::printf("PASS: Trinity Core notice handling (%s)\n", mode.c_str());
        return 0;
    }
    if (!g.panel || g.panel_adds != 1 || !g.frame) {
        std::fprintf(stderr, "discovery, panel or frame registration failed\n");
        close_module(module);
        return 1;
    }
    if (mode == "nxpinputtest") {
        // Drive the plugin's automatic cycle with a mock host: hold at frame 300, capture 60 frames later, release at 600.
        for (int i = 0; i < 700; ++i) g.frame(g.frame_user);
        desc->shutdown();
        const bool path_ok = g.capture_path.size() > 4 && g.capture_path.compare(g.capture_path.size() - 4, 4, ".png") == 0;
        const bool ok = g.hold_calls == 1 && g.release_calls == 1 && g.capture_requests == 1 && path_ok &&
                        g.hold_id == "org.xion.trinity.nxpinputtest";
        std::printf("    holds %d, releases %d, captures %d, path %s\n", g.hold_calls, g.release_calls, g.capture_requests,
                    g.capture_path.c_str());
        close_module(module);
        if (!ok) {
            std::fprintf(stderr, "the input/capture test plugin did not hold, capture and release exactly once\n");
            return 1;
        }
        std::printf("PASS: nxp.input hold, nxp.capture request and release\n");
        return 0;
    }
    if (mode == "nxpinputnone") {
        // The same plugin on a host with neither interface: it must still load,
        // keep its panel and frame hook, say what is missing once, and never call
        // a table it was not given.
        for (int i = 0; i < 700; ++i) g.frame(g.frame_user);
        desc->shutdown();
        const bool warned = any_log_contains("no nxp.input") && any_log_contains("no nxp.capture");
        const bool untouched = g.hold_calls == 0 && g.release_calls == 0 && g.capture_requests == 0;
        close_module(module);
        if (!warned || !untouched) {
            std::fprintf(stderr, "without the interfaces the plugin warned=%d and called nothing=%d", warned ? 1 : 0,
                         untouched ? 1 : 0);
            return 1;
        }
        std::printf("PASS: a host without nxp.input or nxp.capture still loads the plugin\n");
        return 0;
    }
    if (!any_log_contains("panel registered")) {
        std::fprintf(stderr, "the plugin did not report panel registration\n");
        close_module(module);
        return 1;
    }
    if (g.settings.empty()) {
        std::fprintf(stderr, "the plugin did not create any settings\n");
        close_module(module);
        return 1;
    }

    const std::string enabled_key = find_key_with_suffix(".enabled");
    if (enabled_key.empty() || g.settings[enabled_key] != "1") {
        std::fprintf(stderr, "the plugin did not persist an enabled default\n");
        close_module(module);
        return 1;
    }
    const std::string speed_key = find_key_with_suffix(".speed");

    NxpUiCanvas canvas = make_canvas();

    g.text.clear();
    g.panel(&canvas, g.panel_user);
    if (g.text.empty()) {
        std::fprintf(stderr, "the panel drew no text\n");
        close_module(module);
        return 1;
    }
    if (mode == "trinity") {
        if (!any_text_contains("Generation") ||
            !any_text_contains("No rejected registration attempts in this process.")) {
            std::fprintf(stderr, "the panel does not show registry generation/diagnostics\n");
            close_module(module);
            return 1;
        }
        if (!any_text_contains("Graphics capabilities") || !any_text_contains("1920x1080") ||
            !any_text_contains("60.0 fps")) {
            std::fprintf(stderr, "the panel does not show nxp.graphics state and frame timing\n");
            close_module(module);
            return 1;
        }

        // A plugin reaches the compatibility service the same way: resolve the
        // registry from the module, then look the service up by name and
        // version. The module publishes it during init.
        auto get_interface = reinterpret_cast<TrinityGetInterfaceFn>(module_symbol(module, TRINITY_REGISTRY_ENTRY));
        const auto* registry = get_interface
                                   ? static_cast<const TrinityRegistryApi*>(
                                         get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION))
                                   : nullptr;
        const auto* compat = registry
                                 ? static_cast<const TrinityCompatApi*>(
                                       registry->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION))
                                 : nullptr;
        if (!compat || compat->size < TRINITY_COMPAT_API_V1_SIZE) {
            std::fprintf(stderr, "the module did not publish %s v%u\n", TRINITY_COMPAT_INTERFACE,
                         TRINITY_COMPAT_VERSION);
            close_module(module);
            return 1;
        }
        TrinityCompatRequest request{};
        request.size = sizeof(request);
        request.version = TRINITY_COMPAT_VERSION;
        request.host_id = "nxp-test-host";
        const char* report = compat->analyze(&request, ".");
        const char* status = report ? compat->status_of(report) : nullptr;
        if (!report || !status) {
            std::fprintf(stderr, "%s returned no usable report\n", TRINITY_COMPAT_INTERFACE);
            if (report) compat->free_report(report);
            close_module(module);
            return 1;
        }
        std::printf("    %s v%u answers: %s\n", TRINITY_COMPAT_INTERFACE, compat->version, status);
        compat->free_report(report);

        // The core's services cannot be withdrawn by anyone else: the registry
        // cannot tell one caller from another, so it refuses every caller.
        if (registry->withdraw_provider(TRINITY_REGISTRY_CORE_PROVIDER) != TRINITY_REGISTRY_ERR_NAMESPACE ||
            registry->withdraw(TRINITY_REGISTRY_CORE_PROVIDER, TRINITY_COMPAT_INTERFACE) !=
                TRINITY_REGISTRY_ERR_NAMESPACE ||
            registry->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION) != compat) {
            std::fprintf(stderr, "the core's interface can be withdrawn\n");
            close_module(module);
            return 1;
        }
    }

    g.toggle_checkbox = true;
    g.panel(&canvas, g.panel_user);
    if (g.settings[enabled_key] != "0") {
        std::fprintf(stderr, "checkbox change was not persisted (got %s)\n", g.settings[enabled_key].c_str());
        close_module(module);
        return 1;
    }

    if (!speed_key.empty()) {
        g.toggle_slider = true;
        g.panel(&canvas, g.panel_user);
        if (g.settings[speed_key] != "60") {
            std::fprintf(stderr, "slider change was not persisted (got %s)\n", g.settings[speed_key].c_str());
            close_module(module);
            return 1;
        }
    }

    g.press_reset = true;
    g.panel(&canvas, g.panel_user);
    if (g.settings[enabled_key] != "1" || (!speed_key.empty() && g.settings[speed_key] != "100")) {
        std::fprintf(stderr, "reset did not restore defaults\n");
        close_module(module);
        return 1;
    }

    g.frame(g.frame_user);
    g.text.clear();
    g.panel(&canvas, g.panel_user);
    if (!any_log_contains("Trinity") && mode == "trinity") {
        std::fprintf(stderr, "the Trinity host log does not identify the plugin\n");
        close_module(module);
        return 1;
    }

    desc->shutdown();
    if (!g.settings_flushed) {
        std::fprintf(stderr, "shutdown did not flush settings\n");
        close_module(module);
        return 1;
    }

    std::printf("PASS: %s loaded, discovered host %s, added a panel, persisted settings, ran a frame, logged, and shut down\n",
                desc->name ? desc->name : "plugin", host.host_id);
    close_module(module);
    return 0;
}
