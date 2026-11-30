// SPDX-License-Identifier: GPL-3.0-or-later
//
// Example consumer for trinity.registry. This is an NXP plugin: it asks its
// compatibility host for "trinity.registry" and never resolves the provider
// module directly. It retries during init because it may load before the
// provider's nxmod_init has run.

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "nxp/nxp.h"
#include "trinity/registry.h"

namespace {

constexpr const char* kProviderInterface = "example.provider.roster";
constexpr uint32_t kMinimumVersion = 1;

struct ExampleCharacter {
    uint32_t id;
    const char* name;
};

// This is the consumer's independent copy of the public table shape. It must
// validate size and version before trusting any field.
struct ExampleRoster {
    uint32_t size;
    uint32_t version;
    uint32_t count;
    const ExampleCharacter* items;
};

enum ConsumerStatus {
    kNoRegistry = 0,
    kNoProvider = 1,
    kIncompatible = 2,
    kReady = 3,
};

const NxpHostApi* g_host = nullptr;
const NxpUiApi* g_ui = nullptr;
const TrinityRegistryApi* g_registry = nullptr;
ConsumerStatus g_status = kNoRegistry;
uint32_t g_count = 0;
char g_first[64] = "unavailable";
char g_names[4][64] = {};
uint32_t g_names_count = 0;

void log_line(int level, const char* text) {
    if (g_host && g_host->log) g_host->log(g_host, level, text);
}

void clear_read() {
    g_count = 0;
    g_names_count = 0;
    std::snprintf(g_first, sizeof(g_first), "unavailable");
    for (char (&name)[64] : g_names) name[0] = '\0';
}

ConsumerStatus probe() {
    clear_read();
    g_registry = nullptr;
    g_status = kNoRegistry;
    if (!g_host) return g_status;

    g_registry = static_cast<const TrinityRegistryApi*>(
        nxp_get_interface(g_host, TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));
    if (!g_registry || g_registry->size < TRINITY_REGISTRY_API_V1_SIZE ||
        g_registry->version < TRINITY_REGISTRY_VERSION) {
        g_registry = nullptr;
        log_line(NXP_LOG_WARN, "registry consumer: Trinity registry is not available");
        return g_status;
    }

    const void* raw = g_registry->lookup(kProviderInterface, kMinimumVersion);
    if (!raw) {
        g_status = kNoProvider;
        log_line(NXP_LOG_INFO, "registry consumer: provider is not registered yet");
        return g_status;
    }

    const auto* roster = static_cast<const ExampleRoster*>(raw);
    if (roster->size < sizeof(ExampleRoster) || roster->version < kMinimumVersion ||
        (roster->count != 0 && roster->items == nullptr) || roster->count > 64) {
        g_status = kIncompatible;
        char line[256];
        std::snprintf(line, sizeof(line),
                      "registry consumer: rejected table size=%u version=%u count=%u",
                      static_cast<unsigned>(roster->size), static_cast<unsigned>(roster->version),
                      static_cast<unsigned>(roster->count));
        log_line(NXP_LOG_WARN, line);
        return g_status;
    }

    g_status = kReady;
    g_count = roster->count;
    const uint32_t shown = g_count < 4 ? g_count : 4;
    for (uint32_t i = 0; i < shown; ++i) {
        if (roster->items[i].name) {
            std::snprintf(g_names[i], sizeof(g_names[i]), "%s", roster->items[i].name);
        }
    }
    g_names_count = shown;
    if (g_count > 0 && roster->items[0].name) {
        std::snprintf(g_first, sizeof(g_first), "%s", roster->items[0].name);
    }

    char line[256];
    std::snprintf(line, sizeof(line), "registry consumer: %u character(s), first=%s",
                  static_cast<unsigned>(g_count), g_first);
    log_line(NXP_LOG_INFO, line);
    return g_status;
}

void draw_panel(const NxpUiCanvas* ui, void*) {
    if (!ui) return;
    ui->text("Registry consumer");
    const char* status = "no registry";
    if (g_status == kNoProvider) status = "provider missing";
    else if (g_status == kIncompatible) status = "incompatible table";
    else if (g_status == kReady) status = "ready";
    ui->text_disabled(status);

    char line[320];
    std::snprintf(line, sizeof(line), "generation: %u   characters: %u",
                  static_cast<unsigned>(g_registry ? g_registry->generation() : 0),
                  static_cast<unsigned>(g_count));
    ui->text(line);
    for (uint32_t i = 0; i < g_names_count; ++i) ui->text(g_names[i]);
    if (g_status == kNoProvider) {
        ui->text_disabled("The provider registers from nxmod_early/init; consumers can retry at init or later.");
    }
}

int plugin_early(const NxpHostApi* host) {
    if (!host || host->abi_version != NXP_ABI_VERSION || host->size < NXP_HOST_API_V1_SIZE) {
        return NXP_ERR_HOST_ABI;
    }
    g_host = host;
    probe();
    return NXP_OK;
}

int plugin_init(const NxpHostApi* host) {
    if (!host || host->abi_version != NXP_ABI_VERSION || host->size < NXP_HOST_API_V1_SIZE) {
        return NXP_ERR_HOST_ABI;
    }
    g_host = host;
    g_ui = static_cast<const NxpUiApi*>(nxp_get_interface(host, NXP_INTERFACE_UI, 1));
    if (g_ui && (g_ui->version < 1 || g_ui->size < NXP_UI_API_V1_SIZE || !g_ui->panel_add)) g_ui = nullptr;
    probe();
    if (g_ui) {
        if (!g_ui->panel_add("Registry consumer", &draw_panel, nullptr)) {
            log_line(NXP_LOG_WARN, "registry consumer: host refused the panel");
        }
    }
    return NXP_OK;
}

void plugin_shutdown() {
    log_line(NXP_LOG_INFO, "registry consumer: shutdown");
}

const NxpPluginDesc kDesc = {
    NXP_ABI_VERSION,
    sizeof(NxpPluginDesc),
    "org.xion.trinity.example.registry-consumer",
    "Registry consumer example",
    "0.1.0",
    "Discovers and validates a provider-owned table through trinity.registry.",
    &plugin_init,
    &plugin_shutdown,
    &plugin_early,
};

}  // namespace

NXP_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version) {
    (void)host_abi_version;
    return &kDesc;
}

// Test hooks used by the cross-module harness. They are not part of the
// registry ABI and do not give the consumer any private provider access.
#if defined(_WIN32)
#define CONSUMER_HOOK extern "C" __declspec(dllexport)
#else
#define CONSUMER_HOOK extern "C" __attribute__((visibility("default")))
#endif

CONSUMER_HOOK int registry_consumer_status(void) { return static_cast<int>(g_status); }
CONSUMER_HOOK int registry_consumer_probe(void) { return static_cast<int>(probe()); }
CONSUMER_HOOK uint32_t registry_consumer_count(void) { return g_count; }
CONSUMER_HOOK const char* registry_consumer_first(void) { return g_first; }
CONSUMER_HOOK int registry_consumer_has_registry(void) { return g_registry != nullptr; }
