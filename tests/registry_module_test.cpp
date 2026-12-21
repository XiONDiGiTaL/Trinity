// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cross-module integration test. It loads Trinity, the legacy provider and the
// NXP consumer as separate modules, then exercises the exported
// trinity_get_interface path. This is deliberately not a same-executable
// registry test: the provider and consumer are separate DLLs/shared objects.

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "nxrt/mod_api.h"
#include "trinity/registry.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
using Module = HMODULE;
#else
#include <dlfcn.h>
using Module = void*;
#endif

namespace {

int g_failed = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failed;
    }
}

Module load_module(const char* path) {
#if defined(_WIN32)
    HMODULE module = LoadLibraryA(path);
    if (!module) std::printf("LoadLibraryA(%s) failed: %lu\n", path, static_cast<unsigned long>(GetLastError()));
    return module;
#else
    void* module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!module) std::printf("dlopen(%s) failed: %s\n", path, dlerror());
    return module;
#endif
}

void* symbol(Module module, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(module, name));
#else
    return dlsym(module, name);
#endif
}

void test_log(const NxModApi*, int level, const char* text) {
    if (level <= 2) std::printf("[registry-module] %s\n", text ? text : "");
}

using ProviderIntFn = int (*)();
using ProviderVoidFn = void (*)();
using ProviderTableFn = const void* (*)();
using ProviderNameFn = const char* (*)();
using ConsumerIntFn = int (*)();
using ConsumerCountFn = uint32_t (*)();
using ConsumerTextFn = const char* (*)();

struct Character {
    uint32_t id;
    const char* name;
};

struct Roster {
    uint32_t size;
    uint32_t version;
    uint32_t count;
    const Character* items;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::printf("usage: registry_module_test <Trinity> <provider> <consumer>\n");
        return 2;
    }

    const char* trinity_path = argv[1];
    const char* provider_path = argv[2];
    const char* consumer_path = argv[3];
    constexpr const char* kProviderInterface = "example.provider.roster";
    constexpr const char* kModDir = "mods/RegistryExample";

    // The host table lives for the process lifetime: the compatibility
    // adapter's atexit shutdown calls plugin shutdown after main has returned,
    // so a stack-local table would dangle. Real hosts own their table for the
    // whole process; this harness must do the same.
    static NxModApi api{};
    api.version = 6;
    api.size = sizeof(NxModApi);
    api.game_id = "registry-test";
    api.log = &test_log;

    // Load order in the real host is sorted by mod folder. Prove that the
    // provider and consumer both survive loading before Trinity and can retry
    // when the registry appears later.
    Module provider = load_module(provider_path);
    Module consumer = load_module(consumer_path);
    check(provider != nullptr, "provider module loads before Trinity");
    check(consumer != nullptr, "consumer module loads before Trinity");
    if (!provider || !consumer) return 1;

    auto provider_early = reinterpret_cast<NxModEarlyFn>(symbol(provider, "nxmod_early"));
    auto provider_init = reinterpret_cast<NxModInitFn>(symbol(provider, "nxmod_init"));
    auto provider_registered = reinterpret_cast<ProviderIntFn>(symbol(provider, "registry_provider_registered"));
    auto provider_last_code = reinterpret_cast<ProviderIntFn>(symbol(provider, "registry_provider_last_code"));
    auto provider_table = reinterpret_cast<ProviderTableFn>(symbol(provider, "registry_provider_table"));
    auto provider_name = reinterpret_cast<ProviderNameFn>(symbol(provider, "registry_provider_name"));
    auto provider_withdraw = reinterpret_cast<ProviderIntFn>(symbol(provider, "registry_provider_withdraw"));
    auto provider_reset = reinterpret_cast<ProviderVoidFn>(symbol(provider, "registry_provider_reset"));

    auto consumer_early = reinterpret_cast<NxModEarlyFn>(symbol(consumer, "nxmod_early"));
    auto consumer_init = reinterpret_cast<NxModInitFn>(symbol(consumer, "nxmod_init"));
    auto consumer_status = reinterpret_cast<ConsumerIntFn>(symbol(consumer, "registry_consumer_status"));
    auto consumer_probe = reinterpret_cast<ConsumerIntFn>(symbol(consumer, "registry_consumer_probe"));
    auto consumer_count = reinterpret_cast<ConsumerCountFn>(symbol(consumer, "registry_consumer_count"));
    auto consumer_first = reinterpret_cast<ConsumerTextFn>(symbol(consumer, "registry_consumer_first"));
    auto consumer_has_registry = reinterpret_cast<ConsumerIntFn>(symbol(consumer, "registry_consumer_has_registry"));

    check(provider_early && provider_init && provider_registered && provider_last_code && provider_table &&
              provider_name && provider_withdraw && provider_reset,
          "provider example exports");
    check(consumer_early && consumer_init && consumer_status && consumer_probe && consumer_count &&
              consumer_first && consumer_has_registry,
          "consumer example exports");
    if (g_failed) return 1;

    check(provider_early(&api, kModDir) == 0, "provider nxmod_early without Trinity does not decline");
    check(provider_registered() == 0, "provider does not register without Trinity");
    check(provider_last_code() == TRINITY_REGISTRY_ERR_NOT_FOUND, "provider records the missing module");
    check(consumer_early(&api, kModDir) == 0, "consumer nxmod_early without Trinity does not decline");
    check(consumer_status() == 0, "consumer reports no registry before Trinity");
    check(consumer_has_registry() == 0, "consumer did not invent a registry");

    Module trinity = load_module(trinity_path);
    check(trinity != nullptr, "Trinity module loads");
    if (!trinity) return 1;
    auto get_interface = reinterpret_cast<TrinityGetInterfaceFn>(symbol(trinity, "trinity_get_interface"));
    check(get_interface != nullptr, "Trinity exports trinity_get_interface");
    if (!get_interface) return 1;

    const auto* registry = static_cast<const TrinityRegistryApi*>(
        get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));
    check(registry != nullptr, "exported function returns the registry table");
    if (!registry) return 1;
    check(registry->size >= TRINITY_REGISTRY_API_V1_SIZE, "registry table size");
    check(registry->version == TRINITY_REGISTRY_VERSION, "registry table version");

    // A second LoadLibrary/dlopen of the same path must not create a second
    // module or a second registry.
    Module trinity_again = load_module(trinity_path);
    check(trinity_again != nullptr && trinity_again == trinity, "Trinity is not loaded twice");
    check(symbol(trinity_again, "trinity_get_interface") ==
              reinterpret_cast<void*>(get_interface),
          "the second load resolves the same export");
    const auto* registry_again = static_cast<const TrinityRegistryApi*>(
        get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));
    check(registry_again == registry, "the shared registry is the same instance");

    const uint32_t generation_before = registry->generation();
    check(provider_init(&api, kModDir) == 0, "provider nxmod_init after Trinity");
    check(provider_registered() == 1, "provider registers at init when early missed Trinity");
    check(registry->lookup(kProviderInterface, 1) == provider_table(),
          "Trinity returns the provider-owned table pointer");
    check(registry->generation() > generation_before, "registration advances the generation");

    const auto* roster = static_cast<const Roster*>(registry->lookup(kProviderInterface, 1));
    check(roster != nullptr && roster->size >= sizeof(Roster) && roster->version >= 1,
          "provider table size and version");
    check(roster != nullptr && roster->count == 3 && roster->items != nullptr,
          "provider table contents");
    check(std::strcmp(provider_name(), kProviderInterface) == 0, "provider canonical name");

    check(consumer_init(&api, kModDir) == 0, "consumer nxmod_init after provider");
    check(consumer_status() == 3, "NXP consumer reads the provider through host->get_interface");
    check(consumer_count() == 3, "consumer sees the provider count");
    check(consumer_first() && std::strcmp(consumer_first(), "Alear") == 0, "consumer reads provider data");

    // Early registration on a fresh registration path, now that Trinity is
    // loaded. This is the path the reporter's nxmod_early use case needs.
    provider_reset();
    check(provider_registered() == 0, "provider reset");
    check(consumer_probe() == 1, "consumer observes provider withdrawal");
    check(registry->generation() > generation_before, "withdrawal changed the generation");
    check(provider_early(&api, kModDir) == 0, "provider nxmod_early with Trinity");
    check(provider_registered() == 1, "provider registers from nxmod_early");
    check(consumer_probe() == 3, "consumer observes early registration");

    // Invalid registrations are rejected without replacing the live entry.
    int dummy = 0;
    const uint32_t generation_before_bad = registry->generation();
    check(registry->provide(TRINITY_REGISTRY_CORE_PROVIDER, "nxp.registry.forbidden", 1, &dummy) ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "reserved namespace rejected");
    check(registry->provide("example.provider", kProviderInterface, 2, &dummy) ==
              TRINITY_REGISTRY_ERR_CONFLICT,
          "conflicting registration rejected");
    check(registry->lookup(kProviderInterface, 1) == provider_table(),
          "rejected registration leaves the provider table");
    check(registry->generation() == generation_before_bad, "rejections do not advance the generation");
    check(registry->result_text(TRINITY_REGISTRY_ERR_NAMESPACE) != nullptr,
          "rejection has human-readable text");

    check(registry->lookup(kProviderInterface, 2) == nullptr, "incompatible minimum version returns null");
    check(provider_withdraw() == TRINITY_REGISTRY_OK, "provider withdrawal");
    check(registry->lookup(kProviderInterface, 1) == nullptr, "withdrawal removes discoverability");
    check(consumer_probe() == 1, "consumer tolerates provider withdrawal");

    if (g_failed) {
        std::printf("%d module test(s) failed\n", g_failed);
        return 1;
    }
    std::printf("PASS: cross-module registry discovery and lookup\n");
    return 0;
}
