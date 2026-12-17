// SPDX-License-Identifier: GPL-3.0-or-later
// Loads the built Trinity module without linking import libraries and checks
// the exported release version, NXP ABI range and embedded marker.
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "trinity/version.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: version_interface_test <trinity module>\n");
        return 2;
    }
#ifdef _WIN32
    HMODULE module = LoadLibraryA(argv[1]);
    if (!module) {
        std::fprintf(stderr, "LoadLibrary failed for %s\n", argv[1]);
        return 1;
    }
    auto version_string = reinterpret_cast<const char* (*)(void)>(GetProcAddress(module, "trinity_version_string"));
    auto abi_version = reinterpret_cast<uint32_t (*)(void)>(GetProcAddress(module, "trinity_abi_version"));
    auto version_info = reinterpret_cast<const TrinityVersionInfo* (*)(void)>(GetProcAddress(module, "trinity_version_info"));
    auto marker = reinterpret_cast<const char* (*)(void)>(GetProcAddress(module, "trinity_version_marker"));
#else
    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        std::fprintf(stderr, "dlopen failed for %s: %s\n", argv[1], dlerror());
        return 1;
    }
    auto version_string = reinterpret_cast<const char* (*)(void)>(dlsym(module, "trinity_version_string"));
    auto abi_version = reinterpret_cast<uint32_t (*)(void)>(dlsym(module, "trinity_abi_version"));
    auto version_info = reinterpret_cast<const TrinityVersionInfo* (*)(void)>(dlsym(module, "trinity_version_info"));
    auto marker = reinterpret_cast<const char* (*)(void)>(dlsym(module, "trinity_version_marker"));
#endif
    int failures = 0;
    if (!version_string || !abi_version || !version_info || !marker) {
        std::fprintf(stderr, "FAIL version exports are missing\n");
        failures = 1;
    } else {
        const char* version = version_string();
        const uint32_t abi = abi_version();
        const TrinityVersionInfo* info = version_info();
        const char* marker_text = marker();
        if (!version || std::strcmp(version, TRINITY_TEST_VERSION) != 0) {
            std::fprintf(stderr, "FAIL version string is %s, expected %s\n", version ? version : "(null)", TRINITY_TEST_VERSION);
            failures = 1;
        }
        if (abi != 1) {
            std::fprintf(stderr, "FAIL ABI version is %u, expected 1\n", abi);
            failures = 1;
        }
        if (!info || info->size < sizeof(TrinityVersionInfo) - sizeof(void*) || info->abi_min != 1 ||
            info->abi_max != 1 || !info->version || std::strcmp(info->version, TRINITY_TEST_VERSION) != 0) {
            std::fprintf(stderr, "FAIL version info table is incomplete or inconsistent\n");
            failures = 1;
        }
        const std::string expected_marker = std::string("TRINITY_CORE:version=") + TRINITY_TEST_VERSION + ";abi=1;";
        if (!marker_text || expected_marker != marker_text) {
            std::fprintf(stderr, "FAIL marker is %s, expected %s\n", marker_text ? marker_text : "(null)", expected_marker.c_str());
            failures = 1;
        }
    }
#ifdef _WIN32
    FreeLibrary(module);
#else
    dlclose(module);
#endif
    if (failures == 0) std::printf("PASS version_interface: release=%s abi=1\n", TRINITY_TEST_VERSION);
    return failures ? 1 : 0;
}
