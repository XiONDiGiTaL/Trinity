// SPDX-License-Identifier: GPL-3.0-or-later
//
// Windows-only runtime probe for EmblemWeave. It is not loaded by a normal
// install and is not part of the registry ABI. Build it with
// TRINITY_BUILD_RUNTIME_PROBE=ON, copy it into a test mod folder, then let the
// real runtime load it alongside the provider and consumer examples.
//
// It waits 120 frames so the host's delayed nxmod_init calls have completed,
// then exercises the error and withdrawal paths that the native module harness
// cannot exercise through the real host. It deliberately withdraws the
// example provider; do not use it in a normal game profile.

#if !defined(_WIN32)
#error "The runtime probe targets the Windows EmblemWeave runtime"
#endif

#include <windows.h>

#include <cstdint>
#include <cstdio>

#include "nxrt/mod_api.h"
#include "trinity/registry.h"

namespace {

constexpr const char* kProvider = "example.provider";
constexpr const char* kInterface = "example.provider.roster";

const NxModApi* g_mod = nullptr;
int g_frames = 0;
int g_done = 0;

template <typename T>
T export_of(const char* module, const char* name) {
    HMODULE handle = GetModuleHandleA(module);
    return handle ? reinterpret_cast<T>(GetProcAddress(handle, name)) : nullptr;
}

void log_line(const char* text) {
    if (g_mod && g_mod->log) g_mod->log(g_mod, 2, text);
}

void frame(Ctx*, void*) {
    if (g_done || ++g_frames < 120) return;
    g_done = 1;

    const auto get = export_of<TrinityGetInterfaceFn>("Trinity.dll", "trinity_get_interface");
    const auto withdraw =
        export_of<int (*)()>("TrinityRegistryProvider.dll", "registry_provider_withdraw");
    const auto probe =
        export_of<int (*)()>("TrinityRegistryConsumer.dll", "registry_consumer_probe");
    const auto status =
        export_of<int (*)()>("TrinityRegistryConsumer.dll", "registry_consumer_status");
    const auto count =
        export_of<uint32_t (*)()>("TrinityRegistryConsumer.dll", "registry_consumer_count");
    bool ok = get && withdraw && probe && status && count;
    const TrinityRegistryApi* registry =
        get ? static_cast<const TrinityRegistryApi*>(get(TRINITY_REGISTRY_INTERFACE, 1)) : nullptr;
    if (!registry || registry->size < TRINITY_REGISTRY_API_V1_SIZE) ok = false;

    char line[512];
    if (!ok) {
        std::snprintf(
            line, sizeof(line),
            "RUNTIME REGISTRY FAIL: missing module or export (trinity=%d registry=%d provider=%d consumer=%d)",
            get != nullptr, registry != nullptr, withdraw != nullptr, probe != nullptr);
        log_line(line);
        return;
    }

    const uint32_t before_status = status ? static_cast<uint32_t>(status()) : 0;
    const uint32_t before_count = count ? count() : 0;
    const void* table = registry->lookup(kInterface, 1);
    const uint32_t generation_before = registry->generation();
    const bool missing_null = registry->lookup("example.provider.missing", 1) == nullptr;
    const bool incompatible_null = registry->lookup(kInterface, 2) == nullptr;
    const int conflict =
        table ? registry->provide(kProvider, kInterface, 2, table) : TRINITY_REGISTRY_ERR_ARGUMENT;
    const int withdraw_code = withdraw();
    const bool withdrawn_null = registry->lookup(kInterface, 1) == nullptr;
    const int after_status = probe();
    const uint32_t after_count = count();
    const uint32_t generation_after = registry->generation();

    const bool pass = table != nullptr && before_status == 3 && before_count == 3 &&
                      missing_null && incompatible_null &&
                      conflict == TRINITY_REGISTRY_ERR_CONFLICT &&
                      withdraw_code == TRINITY_REGISTRY_OK && withdrawn_null &&
                      after_status == 1 && after_count == 0 &&
                      generation_after > generation_before;
    std::snprintf(
        line, sizeof(line),
        "RUNTIME REGISTRY %s: table=%d consumer-before=%u/%u missing=%d incompatible=%d conflict=%d withdraw=%d lookup-after=%d consumer-after=%u/%u generation=%u->%u",
        pass ? "PASS" : "FAIL", table != nullptr, before_status, before_count, missing_null,
        incompatible_null, conflict, withdraw_code, withdrawn_null, after_status, after_count,
        generation_before, generation_after);
    log_line(line);
}

}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    g_mod = api;
    if (!api || api->version < 1 || !api->on_frame) return 1;
    api->on_frame(&frame, nullptr);
    log_line("runtime registry probe loaded; checking after 120 frames");
    return 0;
}