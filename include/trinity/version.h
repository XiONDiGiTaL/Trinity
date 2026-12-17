/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * trinity.version: a small, stable C interface for the release version and
 * supported NXP ABI of a loaded Trinity module. Hosts can resolve these
 * symbols with GetProcAddress or dlsym after checking the module exports
 * trinity_get_interface. The release version and ABI are separate values.
 */
#ifndef TRINITY_VERSION_H
#define TRINITY_VERSION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TRINITY_VERSION_INTERFACE "trinity.version"

typedef struct TrinityVersionInfo {
    uint32_t size;          /* sizeof(TrinityVersionInfo), for future extension */
    uint32_t abi_min;       /* minimum NXP ABI supported by this module */
    uint32_t abi_max;       /* maximum NXP ABI supported by this module */
    uint32_t version_major;
    uint32_t version_minor;
    uint32_t version_patch;
    const char* version;    /* NUL-terminated human-readable release version */
} TrinityVersionInfo;

#if defined(TRINITY_REGISTRY_BUILD) && defined(_WIN32)
#  define TRINITY_VERSION_API __declspec(dllexport)
#elif defined(TRINITY_REGISTRY_BUILD) && defined(__GNUC__)
#  define TRINITY_VERSION_API __attribute__((visibility("default")))
#else
#  define TRINITY_VERSION_API
#endif

/* Release version, for example "0.3.0". Never the ABI number. */
TRINITY_VERSION_API const char* trinity_version_string(void);
/* Highest NXP ABI version this module implements, currently 1. */
TRINITY_VERSION_API uint32_t trinity_abi_version(void);
/* Static structure with release, ABI range and parsed version numbers. */
TRINITY_VERSION_API const TrinityVersionInfo* trinity_version_info(void);
/* Stable ASCII marker embedded in the binary: TRINITY_CORE:version=X;abi=N; */
TRINITY_VERSION_API const char* trinity_version_marker(void);

#ifdef __cplusplus
}
#endif

#endif /* TRINITY_VERSION_H */
