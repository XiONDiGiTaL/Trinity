// SPDX-License-Identifier: GPL-3.0-or-later
//
// Resolves trinity_get_interface from the already-loaded Trinity runtime
// module. This file is linked into the compatibility adapter and the
// examples. It does not contain registry storage and never loads a module.

#include "trinity/registry_client.h"

#include <atomic>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <link.h>
#endif

namespace {

using GetInterfaceFn = TrinityGetInterfaceFn;

#if defined(_WIN32)

GetInterfaceFn resolve_export() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, "Trinity.dll", &module) ||
        !module) {
        module = GetModuleHandleA("Trinity.dll");
    }
    if (!module) return nullptr;
    return reinterpret_cast<GetInterfaceFn>(GetProcAddress(module, TRINITY_REGISTRY_ENTRY));
}

#else

struct FoundLibrary {
    char path[4096];
    bool found = false;
};

int find_library(struct dl_phdr_info* info, size_t, void* data) {
    auto* found = static_cast<FoundLibrary*>(data);
    if (!info || !info->dlpi_name || !*info->dlpi_name) return 0;
    const char* base = std::strrchr(info->dlpi_name, '/');
    base = base ? base + 1 : info->dlpi_name;
    if (std::strcmp(base, "libTrinity.so") != 0) return 0;
    const size_t length = std::strlen(info->dlpi_name);
    if (length >= sizeof(found->path)) return 0;
    std::memcpy(found->path, info->dlpi_name, length + 1);
    found->found = true;
    return 1;
}

GetInterfaceFn resolve_export() {
    // RTLD_NOLOAD is essential: an absent Trinity must stay absent. The first
    // lookup covers modules loaded by soname; the phdr walk covers modules
    // loaded from a path and therefore not found by a plain soname lookup.
    void* module = dlopen("libTrinity.so", RTLD_NOW | RTLD_NOLOAD);
    if (module) {
        const auto fn = reinterpret_cast<GetInterfaceFn>(dlsym(module, TRINITY_REGISTRY_ENTRY));
        if (fn) return fn;
    }
    FoundLibrary found;
    dl_iterate_phdr(&find_library, &found);
    if (!found.found) return nullptr;
    module = dlopen(found.path, RTLD_NOW | RTLD_NOLOAD);
    return module ? reinterpret_cast<GetInterfaceFn>(dlsym(module, TRINITY_REGISTRY_ENTRY))
                  : nullptr;
}

#endif

GetInterfaceFn cached_export() {
#if defined(_WIN32)
    return resolve_export();
#else
    // A host can ask for the registry many times in one frame. dlopen is only
    // needed until the first successful discovery; a miss is not cached, so a
    // module loaded later is found by the next call.
    static std::atomic<GetInterfaceFn> cached{nullptr};
    if (const GetInterfaceFn found = cached.load(std::memory_order_acquire)) return found;
    const GetInterfaceFn resolved = resolve_export();
    if (resolved) cached.store(resolved, std::memory_order_release);
    return resolved;
#endif
}

bool valid_api(const TrinityRegistryApi* api) {
    return api && api->size >= TRINITY_REGISTRY_API_V1_SIZE && api->version >= 1 &&
           api->provide && api->lookup && api->withdraw && api->list && api->generation &&
           api->result_text && api->check_name && api->withdraw_provider;
}

}  // namespace

extern "C" const TrinityRegistryApi* trinity_client_registry(uint32_t version) {
    if (version > TRINITY_REGISTRY_VERSION) return nullptr;
    try {
        const GetInterfaceFn get = cached_export();
        if (!get) return nullptr;
        const auto* api = static_cast<const TrinityRegistryApi*>(
            get(TRINITY_REGISTRY_INTERFACE, version));
        return valid_api(api) ? api : nullptr;
    } catch (...) {
        return nullptr;
    }
}

extern "C" int trinity_client_available(void) {
    return trinity_client_registry(TRINITY_REGISTRY_VERSION) != nullptr;
}
