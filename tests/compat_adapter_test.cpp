// SPDX-License-Identifier: GPL-3.0-or-later
// Exercises the NXMod compatibility adapter with simulated API 3, 4 and 5
// host tables. This checks the mapping, not a game runtime.

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"
#include "trinity/registry.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

extern "C" int nxmod_init(const NxModApi* api, const char* mod_dir);

extern "C" void probe_reset();
extern "C" const NxpHostApi* probe_host();
extern "C" const NxpSettingsApi* probe_settings();
extern "C" const NxpFileApi* probe_files();
extern "C" const NxpFrameApi* probe_frame();
extern "C" const NxpUiApi* probe_ui();
extern "C" int probe_init_count();
extern "C" int probe_panel_calls();
extern "C" int probe_frame_calls();
extern "C" void probe_frame_tick(void*);

namespace {

std::map<std::string, std::string> g_files;
NxModPanelFn g_panel_fn = nullptr;
void* g_panel_user = nullptr;
NxModFrameFn g_frame_fn = nullptr;
void* g_frame_user = nullptr;

void fake_log(const NxModApi*, int, const char*) {}

int64_t fake_read(const char* path, void* buf, uint64_t cap) {
    const auto it = g_files.find(path ? path : "");
    if (it == g_files.end()) return -1;
    if (buf && cap) {
        const size_t n = it->second.size() < cap ? it->second.size() : static_cast<size_t>(cap);
        std::memcpy(buf, it->second.data(), n);
    }
    return static_cast<int64_t>(it->second.size());
}

int fake_write(const char* path, const void* data, uint64_t size) {
    if (!path) return 0;
    g_files[path] = std::string(static_cast<const char*>(data), static_cast<size_t>(size));
    return 1;
}

int g_native_registry = 0;
int g_native_input = 0;
int g_native_render = 0;
int g_native_graphics = 0;
int g_notice_calls = 0;
int g_notice_level = -1;
std::string g_notice_text;

void fake_notice(const NxModApi*, int level, const char* text) {
    ++g_notice_calls;
    g_notice_level = level;
    g_notice_text = text ? text : "";
}

NxpNoticeApi g_native_notice{};
void fake_native_notice_post(int level, const char* text) {
    ++g_notice_calls;
    g_notice_level = level;
    g_notice_text = std::string("native:") + (text ? text : "");
}

const void* fake_get_interface(const NxModApi*, const char* name, uint32_t version) {
    if (name && std::strcmp(name, TRINITY_REGISTRY_INTERFACE) == 0 && version <= 1) {
        return &g_native_registry;
    }
    // A native host that implements nxp.input / nxp.render / nxp.graphics (the
    // EmblemWeave runtime does).
    if (name && std::strcmp(name, NXP_INTERFACE_INPUT) == 0 && version <= 1) return &g_native_input;
    if (name && std::strcmp(name, NXP_INTERFACE_RENDER) == 0 && version <= 1) return &g_native_render;
    if (name && std::strcmp(name, NXP_INTERFACE_GRAPHICS) == 0 && version <= 1) return &g_native_graphics;
    // A v6 host with a native nxp.notice but no NxModApi v7 notice: the
    // adapter forwards to the native table. A v7 host gets the adapter table
    // so attribution goes through its per-mod notice function instead.
    if (name && std::strcmp(name, NXP_INTERFACE_NOTICE) == 0 && version <= 1) return &g_native_notice;
    return nullptr;
}

void fake_on_frame(NxModFrameFn fn, void* user) {
    g_frame_fn = fn;
    g_frame_user = user;
}

int fake_add_panel(const char* title, NxModPanelFn fn, void* user) {
    if (!title || !*title || !fn) return 0;
    g_panel_fn = fn;
    g_panel_user = user;
    return 1;
}

int fake_panel_visible() { return 1; }

bool check(bool condition, const char* message) {
    if (!condition) std::printf("FAIL: %s\n", message);
    return condition;
}

bool run_version(uint32_t version) {
    g_files.clear();
    g_panel_fn = nullptr;
    g_panel_user = nullptr;
    g_frame_fn = nullptr;
    g_frame_user = nullptr;
    probe_reset();
    g_notice_calls = 0;
    g_notice_level = -1;
    g_notice_text.clear();
    g_native_notice = {sizeof(NxpNoticeApi), 1, &fake_native_notice_post};

    NxModApi api{};
    api.version = version;
    api.size = sizeof(NxModApi);
    api.game_id = "fefw";
    api.log = &fake_log;
    api.on_frame = &fake_on_frame;
    api.read_file = &fake_read;
    api.write_file = &fake_write;
    if (version >= 4) {
        api.add_panel = &fake_add_panel;
        api.panel_visible = &fake_panel_visible;
    }
    if (version >= 6) api.get_interface = &fake_get_interface;
#if defined(NXMOD_API_VERSION) && (NXMOD_API_VERSION >= 7)
    if (version >= 7) api.notice = &fake_notice;
#endif

    constexpr const char* kModDir = "C:/trinity-test/probe";
    if (!check(nxmod_init(&api, kModDir) == 0, "nxmod_init should succeed")) return false;
    if (!check(probe_init_count() == 1, "plugin init should run once")) return false;

    const NxpHostApi* host = probe_host();
    if (!check(host && host->abi_version == NXP_ABI_VERSION, "NXP ABI version")) return false;
    const auto* host_info = static_cast<const NxpHostInfoApi*>(
        host->get_interface(host, NXP_INTERFACE_HOST, 1));
    if (!check(host_info && host_info->size >= NXP_HOST_INFO_API_V1_SIZE &&
                   host_info->version == 1 && host_info->abi_version == NXP_ABI_VERSION &&
+                   host_info->api_version == version,
+               "nxp.host should describe the same host")) return false;
    if (!check(host_info->host_id == std::string(host->host_id) &&
                   host_info->host_version == std::string(host->host_version),
               "nxp.host identity should match the root table")) return false;
    if (!check((host->capabilities & NXP_CAP_NXMOD) != 0 &&
                   (host_info->capabilities & NXP_CAP_NXMOD) != 0,
               "nxp.nxmod capability should be declared")) return false;
    const auto* nxmod = static_cast<const NxModApi*>(
        host->get_interface(host, NXP_INTERFACE_NXMOD, 1));
    if (!check(nxmod == &api, "nxp.nxmod should be the host's exact table, not a wrapper")) return false;
    if (!check(nxmod->version == version && nxmod->size == sizeof(NxModApi),
               "nxp.nxmod should keep the host's version and size")) return false;
    if (version >= 6) {
        if (!check(host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1) == &g_native_registry,
                   "a native v6 registry is forwarded")) return false;
        if (!check(nxmod->get_interface(nxmod, TRINITY_REGISTRY_INTERFACE, 1) == &g_native_registry,
                   "nxp.nxmod lookup should forward to the native v6 lookup")) return false;
    } else if (!check(host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1) == nullptr,
                      "the optional registry is absent without Trinity, not faked")) {
        return false;
    }
    if (version >= 6) {
        if (!check(host->get_interface(host, NXP_INTERFACE_INPUT, 1) == &g_native_input,
                   "a native v6 nxp.input is forwarded, not invented")) return false;
        if (!check((host->capabilities & NXP_CAP_INPUT) != 0, "the input capability follows the native host")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_CAPTURE, 1) == nullptr,
                   "nxp.capture stays absent when the native host has none")) return false;
        if (!check((host->capabilities & NXP_CAP_CAPTURE) == 0, "no capture capability without a native capture")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_RENDER, 1) == &g_native_render,
                   "native nxp.render is forwarded, not invented")) return false;
        if (!check((host->capabilities & NXP_CAP_RENDER) != 0, "the render capability follows the native host")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_GRAPHICS, 1) == &g_native_graphics,
                   "native nxp.graphics is forwarded, not invented")) return false;
        if (!check((host->capabilities & NXP_CAP_GRAPHICS) != 0, "the graphics capability follows the native host")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_GRAPHICS, 2) == nullptr,
                   "a newer nxp.graphics version is refused")) return false;
    } else if (!check(host->get_interface(host, NXP_INTERFACE_INPUT, 1) == nullptr &&
                          host->get_interface(host, NXP_INTERFACE_RENDER, 1) == nullptr &&
                          host->get_interface(host, NXP_INTERFACE_GRAPHICS, 1) == nullptr &&
                          (host->capabilities & (NXP_CAP_RENDER | NXP_CAP_GRAPHICS)) == 0,
                      "nxp.input, nxp.render and nxp.graphics are absent below v6, not faked")) {
        return false;
    }
    if (version >= 7) {
#if defined(NXMOD_API_VERSION) && (NXMOD_API_VERSION >= 7)
        const auto* notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice != nullptr && notice != &g_native_notice && notice->size >= NXP_NOTICE_API_V1_SIZE &&
                       notice->version == 1 && notice->post != nullptr,
                   "a v7 host gets the adapter nxp.notice table for attribution")) return false;
        if (!check((host->capabilities & NXP_CAP_NOTICE) != 0, "the notice capability follows the v7 table")) return false;
        notice->post(NXP_LOG_ERROR, "adapter error");
        if (!check(g_notice_calls == 1 && g_notice_level == NXP_LOG_ERROR && g_notice_text == "adapter error",
                   "nxp.notice forwards to NxModApi v7 notice with the level and text")) return false;
        notice->post(NXP_NOTICE_SUCCESS, nullptr);   // null text is ignored, not a crash
        if (!check(g_notice_calls == 1, "a null notice text is ignored")) return false;
#endif
    } else if (version == 6) {
        const auto* notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice == &g_native_notice,
                   "a v6 host with native nxp.notice is forwarded, not replaced")) return false;
        if (!check((host->capabilities & NXP_CAP_NOTICE) != 0, "native notice advertises the capability")) return false;
        notice->post(NXP_LOG_WARN, "native warning");
        if (!check(g_notice_calls == 1 && g_notice_level == NXP_LOG_WARN && g_notice_text == "native:native warning",
                   "native nxp.notice receives the call")) return false;
    } else if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                          (host->capabilities & NXP_CAP_NOTICE) == 0,
                      "nxp.notice is absent on hosts without notice support, not faked")) {
        return false;
    }
    if (!check(host->host_version == std::string("nxmod-api-") + std::to_string(version), "host version should name the NXMod API")) return false;
    if (!check(probe_settings() != nullptr, "settings interface should exist on API 3 and later")) return false;
    if (!check(probe_files() != nullptr, "files interface should exist on API 3 and later")) return false;
    if (!check(probe_frame() != nullptr, "frame interface should exist when on_frame is present")) return false;

    const bool expect_ui = version >= 4;
    if (!check((probe_ui() != nullptr) == expect_ui, "UI should exist only on API 4 and later")) return false;
    if (!check(((host->capabilities & NXP_CAP_UI_PANEL) != 0) == expect_ui, "UI capability should follow the table")) return false;
    if (!check((g_panel_fn != nullptr) == expect_ui, "panel registration should follow the table")) return false;

    if (expect_ui) {
        if (!check(g_panel_fn != nullptr && g_panel_user != nullptr, "panel callback should be registered")) return false;
        NxModUi canvas{};
        canvas.size = sizeof(NxModUi);
        g_panel_fn(&canvas, g_panel_user);
        if (!check(probe_panel_calls() == 1, "panel callback should run through the trampoline")) return false;
        if (!check(probe_ui()->panel_visible() == 1, "panel_visible should pass through")) return false;
    }

    const NxpSettingsApi* settings = probe_settings();
    if (!check(settings && settings->set_int("probe.count", 42) == 1, "settings write")) return false;
    if (!check(settings->get_int("probe.count", -1) == 42, "settings read")) return false;
    char text[8]{};
    if (!check(settings->get_string("probe.count", text, sizeof(text), "") == 2 && std::strcmp(text, "42") == 0, "settings string")) return false;
    if (!check(g_files[std::string(kModDir) + "/.nxp-settings.ini"].find("probe.count=42\n") != std::string::npos, "settings file should be written")) return false;

    const NxpFileApi* files = probe_files();
    if (!check(files && files->write_file("note.txt", "hello", 5) == 1, "file write")) return false;
    char note[6]{};
    if (!check(files->read_file("note.txt", note, sizeof(note)) == 5 && std::strcmp(note, "hello") == 0, "file read")) return false;
    if (!check(files->read_file("../escape.txt", note, sizeof(note)) == -1, "file traversal should be rejected")) return false;

    const NxpFrameApi* frame = probe_frame();
    if (!check(frame && frame->on_frame(&probe_frame_tick, nullptr) == 1, "frame registration")) return false;
    if (!check(g_frame_fn != nullptr && g_frame_user != nullptr, "frame callback should be stored")) return false;
    g_frame_fn(nullptr, g_frame_user);
    if (!check(probe_frame_calls() == 1, "frame callback should run through the trampoline")) return false;

    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: compat_adapter_test <3|4|5>\n");
        return 2;
    }
    const uint32_t version = static_cast<uint32_t>(std::atoi(argv[1]));
    if (version < 3 || version > 7) return 2;
    if (!run_version(version)) return 1;
    std::printf("PASS: NXMod API %u adapter mapping\n", version);
    return 0;
}
