// SPDX-License-Identifier: GPL-3.0-or-later
//
// Example provider for trinity.registry. This is a legacy NxModApi code mod:
// it exports nxmod_early and nxmod_init directly and resolves the exported
// trinity_get_interface from the already-loaded Trinity module. It does not
// link against Trinity.dll and does not know any other mod's filename.
//
// Build this module separately from a consumer. The registry table is static
// and process-lifetime; withdrawal only removes discoverability.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "nxrt/mod_api.h"
#include "trinity/registry.h"
#include "trinity/registry_client.h"

namespace {

constexpr const char* kProvider = "example.provider";
constexpr const char* kInterface = "example.provider.roster";
constexpr uint32_t kInterfaceVersion = 1;

struct ExampleCharacter {
    uint32_t id;
    const char* name;
};

// The provider owns this table. Keep it immutable for the process lifetime;
// withdrawal does not free it because consumers may still hold the pointer.
struct ExampleRoster {
    uint32_t size;
    uint32_t version;
    uint32_t count;
    const ExampleCharacter* items;
};

const ExampleCharacter kCharacters[] = {
    {1, "Alear"},
    {2, "Vander"},
    {3, "Clanne"},
};

const ExampleRoster kRoster = {
    sizeof(ExampleRoster),
    1,
    3,
    kCharacters,
};

const TrinityRegistryApi* g_registry = nullptr;
const NxModApi* g_mod = nullptr;
int g_registered = 0;
int g_last_code = 0;
int g_atexit_installed = 0;

void log_line(int level, const char* text) {
    if (g_mod && g_mod->log) g_mod->log(g_mod, level, text);
}

void withdraw_at_exit() {
    if (!g_registered || !g_registry) return;
    g_registry->withdraw_provider(kProvider);
    g_registered = 0;
}

int try_register(const char* where) {
    g_registry = trinity_client_registry(TRINITY_REGISTRY_VERSION);
    if (!g_registry) {
        g_last_code = TRINITY_REGISTRY_ERR_NOT_FOUND;
        char line[256];
        std::snprintf(line, sizeof(line), "%s: Trinity registry is not loaded; will retry at nxmod_init",
                      where);
        log_line(2, line);
        return 0;
    }

    const int rc = g_registry->provide(kProvider, kInterface, kInterfaceVersion, &kRoster);
    g_last_code = rc;
    if (rc == TRINITY_REGISTRY_OK) {
        g_registered = 1;
        if (!g_atexit_installed) {
            std::atexit(&withdraw_at_exit);
            g_atexit_installed = 1;
        }
        char line[256];
        std::snprintf(line, sizeof(line), "%s: published %s v%u with %u character(s)", where, kInterface,
                      static_cast<unsigned>(kInterfaceVersion), static_cast<unsigned>(kRoster.count));
        log_line(2, line);
        return 1;
    }

    char line[256];
    std::snprintf(line, sizeof(line), "%s: registry rejected %s: %s (%d)", where, kInterface,
                  g_registry->result_text(rc), rc);
    log_line(1, line);
    return 0;
}

}  // namespace

#define PROVIDER_EXPORT extern "C" __declspec(dllexport)
#if !defined(_WIN32)
#undef PROVIDER_EXPORT
#define PROVIDER_EXPORT extern "C" __attribute__((visibility("default")))
#endif

PROVIDER_EXPORT int nxmod_early(const NxModApi* api, const char* mod_dir) {
    g_mod = api;
    (void)mod_dir;
    try_register("nxmod_early");
    // Registry absence is not a reason to refuse the whole mod. nxmod_init
    // retries after the load order has advanced.
    return 0;
}

PROVIDER_EXPORT int nxmod_init(const NxModApi* api, const char* mod_dir) {
    g_mod = api;
    (void)mod_dir;
    if (!g_registered) try_register("nxmod_init");
    return 0;
}

// Test and shutdown helpers. A real mod would call withdraw_provider from its
// own orderly-shutdown path; legacy nxmod has no shutdown callback, so the
// example uses atexit. These exports let the cross-module harness exercise the
// same paths without pretending that the host called shutdown.
PROVIDER_EXPORT int registry_provider_registered(void) { return g_registered; }
PROVIDER_EXPORT int registry_provider_last_code(void) { return g_last_code; }
PROVIDER_EXPORT const void* registry_provider_table(void) { return &kRoster; }
PROVIDER_EXPORT const char* registry_provider_name(void) { return kInterface; }

PROVIDER_EXPORT int registry_provider_withdraw(void) {
    if (!g_registry || !g_registered) return TRINITY_REGISTRY_ERR_NOT_FOUND;
    const int rc = g_registry->withdraw_provider(kProvider);
    if (rc == TRINITY_REGISTRY_OK) g_registered = 0;
    return rc;
}

PROVIDER_EXPORT void registry_provider_reset(void) {
    if (g_registered) registry_provider_withdraw();
    g_registry = nullptr;
    g_registered = 0;
    g_last_code = 0;
    g_atexit_installed = 0;
}
