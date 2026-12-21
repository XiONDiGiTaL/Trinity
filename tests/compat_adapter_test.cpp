// SPDX-License-Identifier: GPL-3.0-or-later
// Exercises the NXMod compatibility adapter with simulated API 3, 4, 5, 6 and 7
// host tables whose sizes are truncated to what each API version actually had.
// This checks the mapping and size-safe forwarding, not a game runtime.

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"
#include "trinity/registry.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(NXMOD_API_VERSION) || (NXMOD_API_VERSION < 7)
#error "compat_adapter_test requires the NxModApi 7 header"
#endif
static_assert(offsetof(NxModApi, version) == 0, "NxModApi version is first");
static_assert(offsetof(NxModApi, size) == sizeof(uint32_t), "NxModApi size is second");
static_assert(offsetof(NxModApi, notice) == offsetof(NxModApi, get_interface) +
                  sizeof(void (*)(const NxModApi*, int, const char*)),
              "notice must be appended after get_interface");

extern "C" int nxmod_init(const NxModApi* api, const char* mod_dir);
extern "C" void nxmod_shutdown(void);

extern "C" void probe_reset();
extern "C" const NxpHostApi* probe_host();
extern "C" const NxpSettingsApi* probe_settings();
extern "C" const NxpFileApi* probe_files();
extern "C" const NxpFrameApi* probe_frame();
extern "C" const NxpUiApi* probe_ui();
extern "C" int probe_init_count();
extern "C" int probe_shutdown_count();
extern "C" int probe_panel_calls();
extern "C" int probe_frame_calls();
extern "C" void probe_frame_tick(void*);
extern "C" void probe_set_decline(int decline);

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
bool g_native_notice_present = true;
const NxpNoticeApi* g_native_notice_ptr = nullptr;

std::mutex g_notice_mu;
int g_notice_calls = 0;
int g_notice_level = -1;
std::string g_notice_text;
const NxModApi* g_notice_api_ptr = nullptr;
std::vector<std::pair<int, std::string>> g_notice_events;

void record_notice(const NxModApi* api, int level, const char* text, bool native_prefix) {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    ++g_notice_calls;
    g_notice_level = level;
    g_notice_text = std::string(native_prefix ? "native:" : "") + (text ? text : "");
    g_notice_api_ptr = api;
    g_notice_events.emplace_back(level, text ? text : "");
}

void fake_notice(const NxModApi* api, int level, const char* text) {
    record_notice(api, level, text, false);
}

NxpNoticeApi g_native_notice{};
void fake_native_notice_post(int level, const char* text) {
    record_notice(nullptr, level, text, true);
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
    // adapter validates and forwards to the native table. A v7 host gets the
    // adapter table so attribution goes through its per-mod notice function.
    if (g_native_notice_present && name && std::strcmp(name, NXP_INTERFACE_NOTICE) == 0 && version <= 1) {
        return g_native_notice_ptr ? g_native_notice_ptr : &g_native_notice;
    }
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

// The declared NxModApi size at each version. Real hosts built from an older
// header have a smaller struct; the adapter must not read fields past it.
size_t api_size_for(uint32_t version) {
    if (version <= 3) return offsetof(NxModApi, free_mem) + sizeof(((NxModApi*)nullptr)->free_mem);
    if (version <= 5) return offsetof(NxModApi, panel_visible) + sizeof(((NxModApi*)nullptr)->panel_visible);
    if (version == 6) return offsetof(NxModApi, get_interface) + sizeof(((NxModApi*)nullptr)->get_interface);
    return sizeof(NxModApi);
}

void make_api(NxModApi& api, uint32_t version, size_t size_override = 0) {
    api = {};
    api.version = version;
    api.size = static_cast<uint32_t>(size_override ? size_override : api_size_for(version));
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
    if (version >= 7) api.notice = &fake_notice;
}

// An NxModApi table with exactly the declared number of bytes, so ASan catches
// any read past api.size instead of seeing a full-sized C++ object with a
// lowered size field. Fields beyond the declared size are not written.
struct ExactApi {
    void* storage = nullptr;
    NxModApi* api = nullptr;
    size_t bytes = 0;

    explicit ExactApi(uint32_t version, size_t size_override = 0) {
        static_assert(alignof(NxModApi) <= alignof(std::max_align_t), "NxModApi alignment");
        bytes = size_override ? size_override : api_size_for(version);
        storage = ::operator new(bytes);
        std::memset(storage, 0, bytes);
        api = static_cast<NxModApi*>(storage);
        auto put = [&](size_t offset, const void* src, size_t size) {
            if (offset <= bytes && size <= bytes - offset) {
                std::memcpy(static_cast<unsigned char*>(storage) + offset, src, size);
            }
        };
        const uint32_t v = version;
        put(offsetof(NxModApi, version), &v, sizeof(v));
        const uint32_t declared = static_cast<uint32_t>(bytes);
        put(offsetof(NxModApi, size), &declared, sizeof(declared));
        const char* game = "fefw";
        put(offsetof(NxModApi, game_id), &game, sizeof(game));
        auto log_fn = &fake_log;
        put(offsetof(NxModApi, log), &log_fn, sizeof(log_fn));
        auto frame_fn = &fake_on_frame;
        put(offsetof(NxModApi, on_frame), &frame_fn, sizeof(frame_fn));
        auto read_fn = &fake_read;
        put(offsetof(NxModApi, read_file), &read_fn, sizeof(read_fn));
        auto write_fn = &fake_write;
        put(offsetof(NxModApi, write_file), &write_fn, sizeof(write_fn));
        if (version >= 4) {
            auto panel_fn = &fake_add_panel;
            put(offsetof(NxModApi, add_panel), &panel_fn, sizeof(panel_fn));
            auto visible_fn = &fake_panel_visible;
            put(offsetof(NxModApi, panel_visible), &visible_fn, sizeof(visible_fn));
        }
        if (version >= 6) {
            auto lookup_fn = &fake_get_interface;
            put(offsetof(NxModApi, get_interface), &lookup_fn, sizeof(lookup_fn));
        }
        if (version >= 7) {
            auto notice_fn = &fake_notice;
            put(offsetof(NxModApi, notice), &notice_fn, sizeof(notice_fn));
        }
    }
    ~ExactApi() { ::operator delete(storage); }
    ExactApi(const ExactApi&) = delete;
    ExactApi& operator=(const ExactApi&) = delete;
};

// A native notice table allocated to exactly its declared short size; the
// validator may read size, but must not read version or post.
struct ExactShortNoticeTable {
    void* storage = nullptr;
    NxpNoticeApi* table = nullptr;
    size_t bytes = 0;

    explicit ExactShortNoticeTable(uint32_t declared_size) {
        bytes = declared_size < sizeof(uint32_t) ? sizeof(uint32_t) : declared_size;
        storage = ::operator new(bytes);
        std::memset(storage, 0, bytes);
        table = static_cast<NxpNoticeApi*>(storage);
        std::memcpy(storage, &declared_size, sizeof(declared_size));
    }
    ~ExactShortNoticeTable() { ::operator delete(storage); }
    ExactShortNoticeTable(const ExactShortNoticeTable&) = delete;
    ExactShortNoticeTable& operator=(const ExactShortNoticeTable&) = delete;
};

void reset_state() {
    g_files.clear();
    g_panel_fn = nullptr;
    g_panel_user = nullptr;
    g_frame_fn = nullptr;
    g_frame_user = nullptr;
    g_native_notice_present = true;
    g_native_notice_ptr = nullptr;
    g_native_notice = {sizeof(NxpNoticeApi), 1, &fake_native_notice_post};
    {
        std::lock_guard<std::mutex> lock(g_notice_mu);
        g_notice_calls = 0;
        g_notice_level = -1;
        g_notice_text.clear();
        g_notice_api_ptr = nullptr;
        g_notice_events.clear();
    }
    probe_reset();
    probe_set_decline(0);
}

int notice_calls() {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    return g_notice_calls;
}

int last_notice_level() {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    return g_notice_level;
}

std::string last_notice_text() {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    return g_notice_text;
}

std::vector<std::pair<int, std::string>> notice_events() {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    return g_notice_events;
}

const NxModApi* last_notice_api() {
    std::lock_guard<std::mutex> lock(g_notice_mu);
    return g_notice_api_ptr;
}

bool run_version(uint32_t version) {
    reset_state();

    ExactApi exact_api(version);
    NxModApi& api = *exact_api.api;
    const NxpNoticeApi* notice_before_shutdown = nullptr;

    constexpr const char* kModDir = "C:/trinity-test/probe";
    if (!check(nxmod_init(&api, kModDir) == 0, "nxmod_init should succeed")) return false;
    if (!check(probe_init_count() == 1, "plugin init should run once")) return false;

    const NxpHostApi* host = probe_host();
    if (!check(host && host->abi_version == NXP_ABI_VERSION, "NXP ABI version")) return false;
    const auto* host_info = static_cast<const NxpHostInfoApi*>(
        host->get_interface(host, NXP_INTERFACE_HOST, 1));
    if (!check(host_info && host_info->size >= NXP_HOST_INFO_API_V1_SIZE &&
                   host_info->version == 1 && host_info->abi_version == NXP_ABI_VERSION &&
                   host_info->api_version == version,
               "nxp.host should describe the same host")) return false;
    if (!check(host_info->host_id == std::string(host->host_id) &&
                   host_info->host_version == std::string(host->host_version),
               "nxp.host identity should match the root table")) return false;
    if (!check((host->capabilities & NXP_CAP_NXMOD) != 0 &&
                   (host_info->capabilities & NXP_CAP_NXMOD) != 0,
               "nxp.nxmod capability should be declared")) return false;
    const auto* nxmod = static_cast<const NxModApi*>(
        host->get_interface(host, NXP_INTERFACE_NXMOD, 1));
    if (!check(nxmod == &api, "nxp.nxmod should be the host's exact table, not a wrapper")) return false;
    if (!check(nxmod->version == version && nxmod->size == api.size,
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
        const auto* notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        notice_before_shutdown = notice;
        if (!check(notice != nullptr && notice != &g_native_notice && notice->size >= NXP_NOTICE_API_V1_SIZE &&
                       notice->version == 1 && notice->post != nullptr,
                   "a v7 host gets the adapter nxp.notice table for attribution")) return false;
        if (!check((host->capabilities & NXP_CAP_NOTICE) != 0, "the notice capability follows the v7 table")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 2) == nullptr,
                   "a newer nxp.notice version is refused")) return false;

        notice->post(NXP_LOG_ERROR, "adapter error");
        if (!check(notice_calls() == 1 && last_notice_level() == NXP_LOG_ERROR &&
                       last_notice_text() == "adapter error" && last_notice_api() == &api,
                   "nxp.notice forwards to NxModApi v7 notice with the level, text and per-mod api pointer")) {
            return false;
        }
        notice->post(NXP_NOTICE_SUCCESS, "adapter success");
        notice->post(NXP_LOG_DEBUG, "adapter debug");
        notice->post(99, "adapter unknown");
        notice->post(NXP_LOG_INFO, nullptr);   // null text is ignored, not a crash
        notice->post(NXP_LOG_INFO, "");        // empty text is ignored
        const auto events = notice_events();
        if (!check(events.size() == 4 && events[1].first == NXP_NOTICE_SUCCESS &&
                       events[2].first == NXP_LOG_DEBUG && events[3].first == NXP_LOG_INFO &&
                       events[3].second == "adapter unknown",
                   "known levels pass through and unknown levels degrade to info")) {
            return false;
        }

        // The host copies before post returns; mutating the caller's buffer
        // immediately afterwards must not change what the host received.
        char reusable[64];
        std::snprintf(reusable, sizeof(reusable), "%s", "caller buffer text");
        notice->post(NXP_LOG_INFO, reusable);
        std::memset(reusable, 'x', sizeof(reusable) - 1);
        if (!check(last_notice_text() == "caller buffer text",
                   "a caller can reuse its text buffer immediately after post")) {
            return false;
        }

        // UTF-8 bytes are forwarded intact; the host owns sanitisation and
        // length limits. A 2-, 3- and 4-byte sequence exercises the boundary.
        const char utf8[] = "UTF-8: \xC3\xA9 \xE2\x9C\x93 \xF0\x9F\x8C\x9F";
        notice->post(NXP_LOG_INFO, utf8);
        if (!check(last_notice_text() == std::string(utf8),
                   "UTF-8 text is forwarded unchanged to the host")) {
            return false;
        }

        // Duplicate and priority ordering are preserved for the host queue to
        // coalesce; the adapter adds no second queue and does not swallow calls.
        const size_t before = notice_calls();
        notice->post(NXP_LOG_WARN, "duplicate");
        notice->post(NXP_LOG_WARN, "duplicate");
        notice->post(NXP_LOG_ERROR, "urgent");
        const auto after = notice_events();
        if (!check(notice_calls() == static_cast<int>(before) + 3 && after.size() >= 3 &&
                       after[after.size() - 3].first == NXP_LOG_WARN &&
                       after[after.size() - 2].first == NXP_LOG_WARN &&
                       after[after.size() - 1].first == NXP_LOG_ERROR,
                   "duplicate and priority calls reach the host queue in order")) {
            return false;
        }

        // A spam loop is forwarded without buffering or reordering in the
        // adapter; the host queue is responsible for coalescing, capping and
        // expiry. This checks the adapter adds no hidden queue of its own.
        const size_t flood_before = static_cast<size_t>(notice_calls());
        for (int i = 0; i < 64; ++i) notice->post(i % 5, "flood notice");
        if (!check(static_cast<size_t>(notice_calls()) == flood_before + 64,
                   "the adapter forwards every flooded call to the host queue without dropping or buffering")) {
            return false;
        }
    } else if (version == 6) {
        const auto* notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice == &g_native_notice,
                   "a v6 host with native nxp.notice is forwarded, not replaced")) return false;
        if (!check((host->capabilities & NXP_CAP_NOTICE) != 0, "native notice advertises the capability")) return false;
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 2) == nullptr,
                   "a newer nxp.notice version is refused")) return false;
        notice->post(NXP_LOG_WARN, "native warning");
        if (!check(notice_calls() == 1 && last_notice_level() == NXP_LOG_WARN &&
                       last_notice_text() == "native:native warning",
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

    // The optional play-mode-stop export shuts the plugin down exactly once and
    // drops the adapter's interface pointers.
    nxmod_shutdown();
    if (!check(probe_shutdown_count() == 1, "nxmod_shutdown should run plugin shutdown once")) return false;
    nxmod_shutdown();
    if (!check(probe_shutdown_count() == 1, "a repeated nxmod_shutdown is a safe no-op")) return false;
    if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr,
               "the adapter does not hand out a notice table after shutdown")) return false;
    if (!check(host->get_interface(host, NXP_INTERFACE_NXMOD, 1) == nullptr &&
                   host->get_interface(host, NXP_INTERFACE_UI, 1) == nullptr,
               "shutdown clears all retained adapter interface lookups")) return false;
    if (version >= 7) {
        const int calls = notice_calls();
        notice_before_shutdown->post(NXP_LOG_ERROR, "stale table call");
        if (!check(notice_calls() == calls, "a stale notice table call after shutdown is a no-op")) return false;
    }

    return true;
}

// Extra notice edge cases that need a fresh adapter initialization.
bool run_notice_edges(uint32_t version) {
    auto init_with = [&](NxModApi& api) -> bool {
        nxmod_shutdown();
        probe_reset();
        constexpr const char* kModDir = "C:/trinity-test/probe";
        return nxmod_init(&api, kModDir) == 0;
    };

    if (version == 6) {
        // A v6 host without any native notice interface must not advertise it.
        reset_state();
        g_native_notice_present = false;
        NxModApi api{};
        make_api(api, 6);
        if (!check(init_with(api), "v6 init without native notice")) return false;
        const NxpHostApi* host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "v6 without native nxp.notice withholds capability and interface")) return false;

        // Invalid native tables: too small (allocated to exactly that size),
        // wrong version, null callback.
        reset_state();
        ExactShortNoticeTable short_notice(static_cast<uint32_t>(NXP_NOTICE_API_V1_SIZE - 4));
        g_native_notice_ptr = short_notice.table;
        make_api(api, 6);
        if (!check(init_with(api), "v6 init with undersized native table")) return false;
        host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "an undersized native nxp.notice table is rejected")) return false;

        reset_state();
        g_native_notice = {sizeof(NxpNoticeApi), 0, &fake_native_notice_post};
        make_api(api, 6);
        if (!check(init_with(api), "v6 init with wrong-version native table")) return false;
        host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "a native nxp.notice table with version 0 is rejected")) return false;

        reset_state();
        g_native_notice = {sizeof(NxpNoticeApi), 1, nullptr};
        make_api(api, 6);
        if (!check(init_with(api), "v6 init with null native callback")) return false;
        host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "a native nxp.notice table with a null post callback is rejected")) return false;

        // A v6 host whose declared table size stops before get_interface must
        // not have that appended member read or called. The allocation ends at
        // api_size_for(5), so ASan catches an out-of-bounds read.
        reset_state();
        ExactApi short_api(6, api_size_for(5));
        if (!check(init_with(*short_api.api), "v6 init with API 5-sized table")) return false;
        host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0 &&
                       host->get_interface(host, NXP_INTERFACE_INPUT, 1) == nullptr,
                   "a table whose size stops before get_interface is not read past its size")) return false;
    }

    if (version == 7) {
        // A v7 table whose declared size stops before notice is allocated only
        // to the API 6 size, so ASan catches an out-of-bounds notice read.
        reset_state();
        g_native_notice_present = false;
        NxModApi api{};
        ExactApi truncated_api(7, api_size_for(6));
        if (!check(init_with(*truncated_api.api), "v7 init with API 6-sized table")) return false;
        const NxpHostApi* host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "a notice callback outside the declared table size is not used")) return false;
        if (!check(notice_calls() == 0, "no notice callback was called for the truncated v7 table")) return false;

        // A full-sized v7 table with a null callback and no native service is
        // Case C: no capability and no interface.
        reset_state();
        g_native_notice_present = false;
        api = {};
        make_api(api, 7);
        api.notice = nullptr;
        if (!check(init_with(api), "v7 init with null callback and no native notice")) return false;
        host = probe_host();
        if (!check(host->get_interface(host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                       (host->capabilities & NXP_CAP_NOTICE) == 0,
                   "a null v7 notice callback with no native table withholds capability and interface")) return false;

        // v7 with a valid native table and a null callback still falls back to
        // the validated native interface.
        reset_state();
        api = {};
        make_api(api, 7);
        api.notice = nullptr;
        if (!check(init_with(api), "v7 init with native fallback only")) return false;
        host = probe_host();
        const auto* native = static_cast<const NxpNoticeApi*>(
            host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(native == &g_native_notice && (host->capabilities & NXP_CAP_NOTICE) != 0,
                   "v7 without a callback forwards a validated native nxp.notice table")) return false;

        // v7 callback takes precedence over an invalid native table.
        reset_state();
        g_native_notice = {sizeof(NxpNoticeApi), 0, nullptr};
        make_api(api, 7);
        if (!check(init_with(api), "v7 init with callback and invalid native table")) return false;
        host = probe_host();
        const auto* notice = static_cast<const NxpNoticeApi*>(
            host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice != nullptr && notice != &g_native_notice &&
                       (host->capabilities & NXP_CAP_NOTICE) != 0,
                   "v7 callback wins over an invalid native table")) return false;
        notice->post(NXP_LOG_INFO, "v7 wins");
        if (!check(last_notice_api() == &api && last_notice_text() == "v7 wins",
                   "v7 callback receives the original per-mod api pointer")) return false;

        // Concurrent callers: multiple worker threads post through the adapter
        // table; every call must reach the per-mod callback with its original
        // api pointer, and the caller buffers may be reused at once.
        reset_state();
        g_native_notice_present = false;
        make_api(api, 7);
        if (!check(init_with(api), "v7 init for concurrent notices")) return false;
        host = probe_host();
        notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice != nullptr, "v7 notice table for concurrent test")) return false;
        constexpr int kThreads = 4;
        constexpr int kPerThread = 25;
        std::atomic<int> failures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kPerThread; ++i) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "thread %d notice %d", t, i);
                    notice->post(t % 5, buf);
                    std::memset(buf, 'z', sizeof(buf) - 1);
                    if (last_notice_api() != &api) failures.fetch_add(1);
                }
            });
        }
        for (auto& thread : threads) thread.join();
        if (!check(failures.load() == 0, "concurrent calls keep the original per-mod api pointer")) return false;
        if (!check(notice_calls() == kThreads * kPerThread,
                   "concurrent calls reach the host callback without loss")) return false;

        // Shutdown while a worker is still posting must wait for the in-flight
        // callback and make every later post a safe no-op.
        reset_state();
        g_native_notice_present = false;
        make_api(api, 7);
        if (!check(init_with(api), "v7 init for shutdown race")) return false;
        host = probe_host();
        notice = static_cast<const NxpNoticeApi*>(host->get_interface(host, NXP_INTERFACE_NOTICE, 1));
        if (!check(notice != nullptr, "v7 notice table for shutdown race")) return false;
        std::atomic<bool> stop_posting{false};
        std::thread poster([&] {
            while (!stop_posting.load()) notice->post(NXP_LOG_INFO, "teardown race");
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        nxmod_shutdown();
        stop_posting.store(true);
        poster.join();
        if (!check(probe_shutdown_count() == 1, "concurrent shutdown runs plugin shutdown once")) return false;
        const int settled_calls = notice_calls();
        notice->post(NXP_LOG_ERROR, "after shutdown");
        if (!check(notice_calls() == settled_calls, "notice posts after shutdown are no-ops")) return false;
    }

    // A plugin that declines initialization must fail nxmod_init, clear all
    // retained host/interface pointers and not register shutdown. The host
    // table starts with a valid notice interface so stale state would be visible.
    nxmod_shutdown();
    reset_state();
    probe_set_decline(1);
    NxModApi api{};
    make_api(api, version);
    if (!check(nxmod_init(&api, "C:/trinity-test/probe") == 1, "declined initialization fails nxmod_init")) return false;
    if (!check(probe_init_count() == 1 && probe_shutdown_count() == 0, "declined init is not marked initialized")) return false;
    if (!check(notice_calls() == 0, "declined plugin does not submit notices")) return false;
    const NxpHostApi* declined_host = probe_host();
    if (!check(declined_host && declined_host->get_interface &&
                   declined_host->get_interface(declined_host, NXP_INTERFACE_NOTICE, 1) == nullptr &&
                   declined_host->get_interface(declined_host, NXP_INTERFACE_NXMOD, 1) == nullptr &&
                   declined_host->get_interface(declined_host, NXP_INTERFACE_UI, 1) == nullptr,
               "declined init clears retained notice, host and UI state")) return false;
    nxmod_shutdown();
    if (!check(probe_shutdown_count() == 0, "shutdown is not called for a declined plugin")) return false;
    probe_set_decline(0);

    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: compat_adapter_test <3|4|5|6|7>\n");
        return 2;
    }
    const uint32_t version = static_cast<uint32_t>(std::atoi(argv[1]));
    if (version < 3 || version > 7) return 2;
    if (!run_version(version)) return 1;
    if (version >= 6 && !run_notice_edges(version)) return 1;
    std::printf("PASS: NXMod API %u adapter mapping\n", version);
    return 0;
}
