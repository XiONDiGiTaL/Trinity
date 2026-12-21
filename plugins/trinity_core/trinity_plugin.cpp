// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trinity Core: the reference NXP plugin. It proves the common lifecycle and
// the shared registry without touching game memory or gameplay state.
//
// The same source can be loaded through:
//   - nxp_get_plugin, by a native NXP host; or
//   - nxmod_init, through hosts/compat/nxmod_adapter.cpp, by the three existing
//     NxModApi runtimes.

#include <atomic>
#include <cstdio>
#include <cstring>

#include "nxp/nxp.h"
#include "registry_internal.h"
#include "trinity/compat_interface.h"
#include "trinity/registry.h"

namespace {

const NxpHostApi* g_host = nullptr;
const NxpUiApi* g_ui = nullptr;
const NxpSettingsApi* g_settings = nullptr;
const NxpFrameApi* g_frame = nullptr;
const NxpFileApi* g_files = nullptr;
const NxpNoticeApi* g_notice = nullptr;
const NxpGraphicsApi* g_graphics = nullptr;

int g_enabled = 1;
int g_prefix_guard = 1;
std::atomic<uint64_t> g_frames{0};
char g_last_check[192] = "Prefix check not run yet.";
char g_host_prefix[64] = "trinity.";
char g_host_label[64] = "Shared host";

constexpr const char* kPluginId = "org.xion.trinity.core";
constexpr const char* kPluginName = "Trinity Core";
#ifndef TRINITY_VERSION_STRING
#define TRINITY_VERSION_STRING "0.4.0"
#endif
constexpr const char* kPluginVersion = TRINITY_VERSION_STRING;

struct House {
    const char* id;
    const char* name;
    const char* prefix;
    const char* api;
};

constexpr House kHouses[] = {
    {"emblemweave", "EmblemWeave", "emblemweave.", "nxmod-api-4"},
    {"fefw-recomp", "fefw-recomp", "fefw-recomp.", "nxmod-api-3"},
    {"obelisk-chamber", "ObeliskChamber", "obeliskchamber.", "nxmod-api-5"},
};

constexpr const char* kNeutral[] = {"trinity.", "nxp."};

bool starts_with(const char* value, const char* prefix) {
    if (!value || !prefix) return false;
    const size_t n = std::strlen(prefix);
    return std::strncmp(value, prefix, n) == 0;
}

bool valid_segment(const char* begin, const char* end) {
    if (begin == end) return false;
    for (const char* p = begin; p != end; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

// Returns the owning canonical prefix, "trinity." for portable names, or
// nullptr for a malformed or unregistered name. This mirrors
// shared/prefix-core.mjs and is deliberately dependency-free.
const char* prefix_owner(const char* name) {
    if (!name || !*name) return nullptr;
    const char* p = name;
    while (*p) {
        if (*p >= 'A' && *p <= 'Z') return nullptr;
        ++p;
    }
    const size_t len = std::strlen(name);
    if (name[len - 1] == '.') return nullptr;

    // Validate the shape before matching an owner, so a doubled dot inside a
    // known namespace is rejected rather than silently accepted.
    const char* segment = name;
    const char* dot = std::strchr(name, '.');
    if (!dot) return nullptr;
    if (!valid_segment(segment, dot)) return nullptr;
    while (dot) {
        segment = dot + 1;
        dot = std::strchr(segment, '.');
        if (!valid_segment(segment, dot ? dot : name + len)) return nullptr;
    }

    for (const char* neutral : kNeutral) {
        if (starts_with(name, neutral) && name[std::strlen(neutral)]) return neutral;
    }
    for (const House& house : kHouses) {
        if (starts_with(name, house.prefix) && name[std::strlen(house.prefix)]) return house.prefix;
    }
    return nullptr;
}

void log_line(int level, const char* text) {
    if (g_host && g_host->log) g_host->log(g_host, level, text);
}

void logf_line(int level, const char* fmt, const char* a = nullptr, const char* b = nullptr) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), fmt, a ? a : "", b ? b : "");
    log_line(level, buf);
}

void choose_host() {
    const char* id = g_host && g_host->host_id ? g_host->host_id : "";
    for (const House& house : kHouses) {
        if (std::strcmp(id, house.id) == 0 ||
            (std::strcmp(id, "obeliskchamber") == 0 && std::strcmp(house.id, "obelisk-chamber") == 0)) {
            std::snprintf(g_host_prefix, sizeof(g_host_prefix), "%s", house.prefix);
            std::snprintf(g_host_label, sizeof(g_host_label), "%s", house.name);
            return;
        }
    }
    std::snprintf(g_host_prefix, sizeof(g_host_prefix), "%s", "trinity.");
    std::snprintf(g_host_label, sizeof(g_host_label), "%s",
                  g_host && g_host->host_name ? g_host->host_name : "Shared host");
}

void load_settings() {
    if (!g_settings) return;
    g_enabled = g_settings->get_int("trinity.enabled", 1) != 0 ? 1 : 0;
    g_prefix_guard = g_settings->get_int("trinity.prefix_guard", 1) != 0 ? 1 : 0;
}

void save_settings() {
    if (!g_settings) return;
    g_settings->set_int("trinity.enabled", g_enabled);
    g_settings->set_int("trinity.prefix_guard", g_prefix_guard);
    g_settings->flush();
}

void check_prefixes() {
    constexpr const char* samples[] = {
        "trinity.core.panel",
        "nxp.ui",
        "emblemweave.ui.panel",
        "fefw-recomp.ui.panel",
        "obeliskchamber.ui.panel",
        "other.ui.panel",
    };
    int accepted = 0;
    int rejected = 0;
    for (const char* sample : samples) {
        const char* owner = prefix_owner(sample);
        if (owner) {
            ++accepted;
            logf_line(NXP_LOG_INFO, "prefix accepted: %s -> %s", sample, owner);
        } else {
            ++rejected;
            logf_line(NXP_LOG_WARN, "prefix rejected: %s", sample);
        }
    }
    std::snprintf(g_last_check, sizeof(g_last_check), "%d prefix names accepted, %d rejected.", accepted, rejected);
    log_line(NXP_LOG_INFO, g_last_check);
}

void on_frame(void*) {
    const uint64_t frames = g_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (frames % 600 == 0) {
        char line[96];
        std::snprintf(line, sizeof(line), "Trinity Core frame heartbeat: %llu",
                      static_cast<unsigned long long>(frames));
        log_line(NXP_LOG_DEBUG, line);
    }
}

void draw_registry_panel(const NxpUiCanvas* ui) {
    const trinity_registry::Snapshot snapshot = trinity_registry::snapshot();
    const TrinityRegistryApi* api = static_cast<const TrinityRegistryApi*>(
        trinity_get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));

    char line[512];
    std::snprintf(line, sizeof(line), "Generation %u   Interfaces %zu   Rejected %zu",
                  static_cast<unsigned>(snapshot.generation), snapshot.entries.size(),
                  snapshot.rejections.size());
    ui->text(line);

    if (snapshot.entries.empty()) {
        ui->text_disabled("No third-party interfaces are registered.");
    } else {
        constexpr size_t kShown = 10;
        const size_t count = snapshot.entries.size() < kShown ? snapshot.entries.size() : kShown;
        for (size_t i = 0; i < count; ++i) {
            const trinity_registry::EntryView& entry = snapshot.entries[i];
            std::snprintf(line, sizeof(line), "%s / %s  v%u  active", entry.provider.c_str(),
                          entry.name.c_str(), static_cast<unsigned>(entry.version));
            ui->text(line);
        }
        if (snapshot.entries.size() > count) {
            std::snprintf(line, sizeof(line), "... %zu more", snapshot.entries.size() - count);
            ui->text_disabled(line);
        }
    }

    ui->separator("Recent rejected registrations");
    if (snapshot.rejections.empty()) {
        ui->text_disabled("No rejected registration attempts in this process.");
    } else {
        constexpr size_t kShown = 6;
        const size_t first = snapshot.rejections.size() > kShown ? snapshot.rejections.size() - kShown : 0;
        for (size_t i = first; i < snapshot.rejections.size(); ++i) {
            const trinity_registry::RejectionView& rejection = snapshot.rejections[i];
            const char* reason = api ? api->result_text(rejection.code) : "registry unavailable";
            std::snprintf(line, sizeof(line), "%s / %s  -  %s  (gen %u)",
                          rejection.provider.c_str(), rejection.name.c_str(), reason,
                          static_cast<unsigned>(rejection.generation));
            ui->text_disabled(line);
        }
    }
}

void draw_graphics_panel(const NxpUiCanvas* ui) {
    if (!g_graphics || !g_graphics->capabilities) {
        ui->text_disabled("This host has no nxp.graphics interface.");
        return;
    }
    const uint32_t caps = g_graphics->capabilities();
    char line[320];
    std::snprintf(line, sizeof(line), "Graphics capabilities 0x%08x", static_cast<unsigned>(caps));
    ui->text(line);

    NxpGraphicsInfo info{};
    info.size = sizeof(info);
    info.version = 1;
    if (g_graphics->info && g_graphics->info(&info)) {
        std::snprintf(line, sizeof(line), "%s  %s  %ux%u  output %u  effect %s",
                      info.renderer[0] ? info.renderer : "?", info.upscaler[0] ? info.upscaler : "?",
                      static_cast<unsigned>(info.width), static_cast<unsigned>(info.height),
                      static_cast<unsigned>(info.output), info.postfx_effect[0] ? info.postfx_effect : "?");
        ui->text(line);
        std::snprintf(line, sizeof(line), "Frame generation: %s   Flags 0x%08x",
                      info.frame_generation[0] ? info.frame_generation : "?", static_cast<unsigned>(info.flags));
        ui->text_disabled(line);
    } else {
        ui->text_disabled("Graphics state is not available yet.");
    }

    NxpGraphicsStats stats{};
    stats.size = sizeof(stats);
    stats.version = 1;
    if (g_graphics->stats && g_graphics->stats(&stats) && stats.valid) {
        std::snprintf(line, sizeof(line), "%.1f fps   avg %.2f ms   worst %.2f ms   1%% low %.1f fps",
                      stats.fps, stats.avg_ms, stats.max_ms, stats.low1_fps);
        ui->text(line);
        std::snprintf(line, sizeof(line), "Presented frames: %llu",
                      static_cast<unsigned long long>(stats.frames));
        ui->text_disabled(line);
    } else {
        ui->text_disabled("No frame timing samples yet.");
    }
}

void draw_panel(const NxpUiCanvas* ui, void*) {
    if (!ui) return;

    ui->text("TRINITY");
    ui->text_disabled("Portable shared services for code mods");
    if (g_host) {
        char host[320];
        std::snprintf(host, sizeof(host), "%s  /  %s  /  %s",
                      g_host->host_name ? g_host->host_name : "?",
                      g_host->host_id ? g_host->host_id : "?",
                      g_host->host_version ? g_host->host_version : "?");
        ui->text_disabled(host);
    }
    char current[160];
    std::snprintf(current, sizeof(current), "Host: %s   %s", g_host_label, g_host_prefix);
    ui->text(current);

    ui->separator("Host integrations");
    for (const House& house : kHouses) {
        char line[256];
        std::snprintf(line, sizeof(line), "%s  %s  %s%s", house.name, house.prefix, house.api,
                      std::strcmp(g_host_prefix, house.prefix) == 0 ? "  [current]" : "");
        if (std::strcmp(g_host_prefix, house.prefix) == 0) ui->text(line);
        else ui->text_disabled(line);
    }
    ui->text_disabled("trinity.  portable shared services");
    ui->text_disabled("nxp.      versioned compatibility ABI");

    ui->separator("Plugin interface registry");
    draw_registry_panel(ui);

    ui->separator("Graphics capabilities");
    draw_graphics_panel(ui);

    ui->separator("Settings");
    int enabled = g_enabled;
    if (ui->checkbox("Enabled##trinity", &enabled)) {
        g_enabled = enabled ? 1 : 0;
        save_settings();
        log_line(NXP_LOG_INFO, g_enabled ? "Trinity enabled" : "Trinity disabled");
    }
    ui->tooltip("Enables Trinity's shared services. The registry ABI remains available while the module is loaded.");

    int guard = g_prefix_guard;
    if (ui->checkbox("Enforce host prefixes##trinity", &guard)) {
        g_prefix_guard = guard ? 1 : 0;
        save_settings();
        log_line(NXP_LOG_INFO, g_prefix_guard ? "prefix guard on" : "prefix guard off");
    }
    ui->tooltip("Reject interface names that do not belong to a registered host or neutral namespace.");

    if (ui->button("Check prefixes##trinity")) check_prefixes();
    ui->same_line();
    if (ui->button("Test notice##trinity")) {
        if (g_notice && g_notice->post) {
            g_notice->post(NXP_LOG_INFO, "Trinity Core: host-rendered notices are available.");
            log_line(NXP_LOG_INFO, "test notice posted to host");
        } else {
            log_line(NXP_LOG_WARN,
                     "test notice unavailable: this host has no nxp.notice; falling back to log: "
                     "Trinity Core test notice");
        }
    }
    ui->same_line();
    if (ui->button("Reset##trinity")) {
        g_enabled = 1;
        g_prefix_guard = 1;
        std::snprintf(g_last_check, sizeof(g_last_check), "Prefix check not run yet.");
        save_settings();
        log_line(NXP_LOG_INFO, "Trinity settings reset");
    }

    ui->separator(nullptr);
    char status[320];
    std::snprintf(status, sizeof(status), "%s  |  frames seen: %llu  |  prefix guard: %s",
                  g_last_check, static_cast<unsigned long long>(g_frames.load(std::memory_order_relaxed)),
                  g_prefix_guard ? "on" : "off");
    ui->text(status);
    ui->text_disabled(g_enabled ? "Shared services: enabled" : "Shared services: paused (registry ABI remains loaded)");
    if (!g_ui) ui->text_disabled("This host has no panel interface.");
    if (!g_settings) ui->text_disabled("This host has no settings interface; changes are not persisted.");
    if (!g_frame) ui->text_disabled("This host has no frame interface; no per-frame work is running.");
    if (!g_files) ui->text_disabled("This host has no plugin-scoped file interface.");
    if (g_notice) ui->text("nxp.notice: host-rendered player notices available");
    else ui->text_disabled("This host has no nxp.notice interface; notices fall back to the log.");
}

// The core's own services are available as soon as the module is loaded, the
// way trinity.registry is: a launcher that loads the module to ask a question
// has no host table and never calls plugin_init. Registration is idempotent, so
// the init path below can repeat it.
struct PublishCoreInterfaces {
    PublishCoreInterfaces() {
        const auto* registry = static_cast<const TrinityRegistryApi*>(
            trinity_get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));
        if (!registry) return;
        registry->provide(TRINITY_COMPAT_PROVIDER, TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION,
                          trinity::compat::interface_v1());
    }
};

const PublishCoreInterfaces kPublishCoreInterfaces;

int plugin_early(const NxpHostApi* host) {
    if (!host || host->abi_version != NXP_ABI_VERSION || host->size < NXP_HOST_API_V1_SIZE) {
        return NXP_ERR_HOST_ABI;
    }
    g_host = host;
    // The registry exists as soon as the module is loaded. Binding here makes
    // early provider registrations visible in the panel and host log; it does
    // not require the game's first frame.
    trinity_registry::bind_host(host);
    return NXP_OK;
}

const NxpNoticeApi* valid_notice_table(const void* raw) {
    if (!raw) return nullptr;
    const auto* table = static_cast<const NxpNoticeApi*>(raw);
    // Size first: never read version or post from a table shorter than v1.
    if (table->size < NXP_NOTICE_API_V1_SIZE) return nullptr;
    if (table->version < 1 || !table->post) return nullptr;
    return table;
}

int plugin_init(const NxpHostApi* host) {
    if (!host || host->abi_version != NXP_ABI_VERSION || host->size < NXP_HOST_API_V1_SIZE) return NXP_ERR_HOST_ABI;
    g_host = host;
    trinity_registry::bind_host(host);

    g_ui = static_cast<const NxpUiApi*>(nxp_get_interface(host, NXP_INTERFACE_UI, 1));
    if (g_ui && (g_ui->version < 1 || g_ui->size < NXP_UI_API_V1_SIZE || !g_ui->panel_add)) g_ui = nullptr;
    g_settings = static_cast<const NxpSettingsApi*>(nxp_get_interface(host, NXP_INTERFACE_SETTINGS, 1));
    if (g_settings && (g_settings->version < 1 || g_settings->size < NXP_SETTINGS_API_V1_SIZE)) g_settings = nullptr;
    g_files = static_cast<const NxpFileApi*>(nxp_get_interface(host, NXP_INTERFACE_FILES, 1));
    if (g_files && (g_files->version < 1 || g_files->size < NXP_FILE_API_V1_SIZE)) g_files = nullptr;
    g_frame = static_cast<const NxpFrameApi*>(nxp_get_interface(host, NXP_INTERFACE_FRAME, 1));
    if (g_frame && (g_frame->version < 1 || g_frame->size < NXP_FRAME_API_V1_SIZE)) g_frame = nullptr;
    g_notice = valid_notice_table(nxp_get_interface(host, NXP_INTERFACE_NOTICE, 1));
    g_graphics = static_cast<const NxpGraphicsApi*>(nxp_get_interface(host, NXP_INTERFACE_GRAPHICS, 1));
    if (g_graphics && (g_graphics->version < 1 || g_graphics->size < NXP_GRAPHICS_API_V1_SIZE || !g_graphics->capabilities ||
                       !g_graphics->info || !g_graphics->stats)) {
        g_graphics = nullptr;
    }

    choose_host();
    load_settings();
    save_settings();

    char line[512];
    std::snprintf(line, sizeof(line), "%s %s on %s (%s), host prefix %s, capabilities 0x%08x",
                  kPluginName, kPluginVersion, host->host_id ? host->host_id : "?",
                  host->host_version ? host->host_version : "?", g_host_prefix, host->capabilities);
    log_line(NXP_LOG_INFO, line);
    if (host->plugin_dir) logf_line(NXP_LOG_DEBUG, "plugin directory: %s", host->plugin_dir);
    log_line(g_notice ? NXP_LOG_INFO : NXP_LOG_WARN,
             g_notice ? "nxp.notice available: host-rendered player notices enabled"
                      : "nxp.notice unavailable: notices fall back to the log");

    check_prefixes();

    // The compatibility analysis is a runtime service: a plugin asks the
    // registry for trinity.core.compat and gets the same report the launcher
    // shows, without linking the engine or reading a second format.
    if (const auto* registry = static_cast<const TrinityRegistryApi*>(
            trinity_get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION))) {
        const int rc = registry->provide(TRINITY_COMPAT_PROVIDER, TRINITY_COMPAT_INTERFACE,
                                         TRINITY_COMPAT_VERSION, trinity::compat::interface_v1());
        if (rc == TRINITY_REGISTRY_OK) {
            char published[160];
            std::snprintf(published, sizeof(published), "published %s v%u", TRINITY_COMPAT_INTERFACE,
                          TRINITY_COMPAT_VERSION);
            log_line(NXP_LOG_INFO, published);
        } else {
            logf_line(NXP_LOG_WARN, "%s was not published: %s", TRINITY_COMPAT_INTERFACE,
                      registry->result_text ? registry->result_text(rc) : "unknown error");
        }
    }

    if (g_ui) {
        if (!g_ui->panel_add("Trinity", &draw_panel, nullptr)) {
            log_line(NXP_LOG_ERROR, "the host refused the Trinity panel");
            return NXP_ERR_INIT;
        }
        log_line(NXP_LOG_INFO, "panel registered");
    } else {
        log_line(NXP_LOG_WARN, "host has no nxp.ui interface; Trinity runs headless");
    }

    if (g_frame) {
        if (!g_frame->on_frame(&on_frame, nullptr)) {
            log_line(NXP_LOG_WARN, "the host refused the frame callback");
            g_frame = nullptr;
        }
    }

    return NXP_OK;
}

void plugin_shutdown() {
    save_settings();
    log_line(NXP_LOG_INFO, "shutdown");
    // Do not retain host interface pointers after orderly shutdown.
    g_notice = nullptr;
    g_ui = nullptr;
    g_settings = nullptr;
    g_frame = nullptr;
    g_files = nullptr;
    g_graphics = nullptr;
    g_host = nullptr;
}

const NxpPluginDesc kDesc = {
    NXP_ABI_VERSION,
    sizeof(NxpPluginDesc),
    kPluginId,
    kPluginName,
    kPluginVersion,
    "The reference plugin for the Trinity cross-host framework: host discovery, a native panel, settings, a frame hook and the project prefix registry.",
    &plugin_init,
    &plugin_shutdown,
    &plugin_early,
};

}  // namespace

NXP_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version) {
    (void)host_abi_version;
    return &kDesc;
}

// nxmod_init is supplied by hosts/compat/nxmod_adapter.cpp.
