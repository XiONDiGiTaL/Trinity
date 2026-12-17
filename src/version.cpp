// SPDX-License-Identifier: GPL-3.0-or-later
// Exported version and ABI metadata for Trinity Core. This is appended to the
// stable module ABI: existing exports and table layouts do not change.

#include "trinity/version.h"

#ifndef TRINITY_VERSION_STRING
#define TRINITY_VERSION_STRING "0.0.0"
#endif
#ifndef TRINITY_VERSION_MAJOR
#define TRINITY_VERSION_MAJOR 0
#endif
#ifndef TRINITY_VERSION_MINOR
#define TRINITY_VERSION_MINOR 0
#endif
#ifndef TRINITY_VERSION_PATCH
#define TRINITY_VERSION_PATCH 0
#endif
#ifndef TRINITY_ABI_MIN
#define TRINITY_ABI_MIN 1
#endif
#ifndef TRINITY_ABI_MAX
#define TRINITY_ABI_MAX 1
#endif

#define TRINITY_STRINGIFY_INNER(x) #x
#define TRINITY_STRINGIFY(x) TRINITY_STRINGIFY_INNER(x)

extern "C" {

static const char kVersion[] = TRINITY_VERSION_STRING;
static const char kMarker[] = "TRINITY_CORE:version=" TRINITY_VERSION_STRING
                              ";abi=" TRINITY_STRINGIFY(TRINITY_ABI_MIN) ";";
static const TrinityVersionInfo kInfo = {
    static_cast<uint32_t>(sizeof(TrinityVersionInfo)),
    static_cast<uint32_t>(TRINITY_ABI_MIN),
    static_cast<uint32_t>(TRINITY_ABI_MAX),
    static_cast<uint32_t>(TRINITY_VERSION_MAJOR),
    static_cast<uint32_t>(TRINITY_VERSION_MINOR),
    static_cast<uint32_t>(TRINITY_VERSION_PATCH),
    kVersion,
};

const char* trinity_version_string(void) { return kVersion; }
uint32_t trinity_abi_version(void) { return static_cast<uint32_t>(TRINITY_ABI_MAX); }
const TrinityVersionInfo* trinity_version_info(void) { return &kInfo; }
const char* trinity_version_marker(void) { return kMarker; }

}  // extern "C"
