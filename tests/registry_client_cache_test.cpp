// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exercises the Linux discovery client directly. The test executable defines
// dlopen, so it can count how often registry_client.cpp tries to find the
// already-loaded module. A failed lookup must be retried; a successful one must
// be cached and must not call dlopen again.

#include "trinity/registry_client.h"

#include <dlfcn.h>

#include <cstdio>

namespace {

int g_failed = 0;
int g_dlopen_calls = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failed;
    }
}

using DlopenFn = void* (*)(const char*, int);

DlopenFn real_dlopen() {
    static DlopenFn fn = reinterpret_cast<DlopenFn>(dlsym(RTLD_NEXT, "dlopen"));
    return fn;
}

}  // namespace

extern "C" void* dlopen(const char* filename, int flags) {
    ++g_dlopen_calls;
    const DlopenFn real = real_dlopen();
    return real ? real(filename, flags) : nullptr;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: registry_client_cache_test <libTrinity.so>\n");
        return 2;
    }

    check(trinity_client_registry(TRINITY_REGISTRY_VERSION) == nullptr,
          "an absent Trinity module has no registry");
    const int failed_attempts = g_dlopen_calls;
    check(failed_attempts > 0, "the first failed discovery looks for the module");
    check(trinity_client_registry(TRINITY_REGISTRY_VERSION) == nullptr,
          "an absent Trinity module still has no registry");
    check(g_dlopen_calls > failed_attempts, "a failed discovery is retried");

    void* trinity = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(trinity != nullptr, "Trinity loads");
    if (!trinity) return 1;

    g_dlopen_calls = 0;
    const TrinityRegistryApi* first = trinity_client_registry(TRINITY_REGISTRY_VERSION);
    check(first != nullptr, "the loaded Trinity module exposes the registry");
    const int successful_attempts = g_dlopen_calls;
    check(successful_attempts > 0, "the first successful discovery looks for the module");
    if (!first) return 1;

    const TrinityRegistryApi* second = trinity_client_registry(TRINITY_REGISTRY_VERSION);
    check(second == first, "repeated discovery returns the same registry");
    check(g_dlopen_calls == successful_attempts,
          "a successful discovery is cached without another dlopen");
    check(trinity_client_available() == 1, "the cached discovery reports Trinity available");
    check(g_dlopen_calls == successful_attempts,
          "trinity_client_available uses the cached discovery");

    if (g_failed) {
        std::printf("%d cache test(s) failed\n", g_failed);
        return 1;
    }
    std::printf("PASS: Trinity discovery retries until loaded and then caches\n");
    return 0;
}
