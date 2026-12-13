/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * trinity.core.compat, version 1: the compatibility analysis as a runtime
 * service, published through the existing trinity.registry.
 *
 * A plugin asks for the same answer the launcher gets:
 *
 *     const TrinityRegistryApi* registry = (const TrinityRegistryApi*)
 *         host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1);
 *     const TrinityCompatApi* compat = (const TrinityCompatApi*)
 *         registry->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION);
 *
 * The report is the JSON that `trinity-compat analyze --json` prints, so a
 * plugin, a launcher and a tool all read one description of a package. The
 * provider is `trinity.core`, the module's own identity, which is the only
 * provider allowed to publish in the reserved `trinity` namespace.
 *
 * Every table starts with size and version. Members are appended, never
 * reordered or removed. Check `size` before reading a member added after the
 * version you were written for.
 *
 * The service is optional. A plugin that cannot find Trinity, or cannot find a
 * compatible version, must continue without it.
 */
#ifndef TRINITY_COMPAT_INTERFACE_H
#define TRINITY_COMPAT_INTERFACE_H

#include <stddef.h>
#include <stdint.h>

#include "trinity/registry.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TRINITY_COMPAT_PROVIDER TRINITY_REGISTRY_CORE_PROVIDER
#define TRINITY_COMPAT_INTERFACE "trinity.compat"
#define TRINITY_COMPAT_VERSION 1u

/* Where the package came from. It changes the wording of the report, never the
 * rules. */
#define TRINITY_COMPAT_SOURCE_FOLDER 0u
#define TRINITY_COMPAT_SOURCE_ARCHIVE 1u
#define TRINITY_COMPAT_SOURCE_GAMEBANANA 2u

/* What the caller knows about itself. Every string may be NULL. Members are
 * appended; a provider reads a member only when `size` covers it. */
typedef struct TrinityCompatRequest {
    uint32_t size;       /* bytes written by the caller (v1: sizeof the struct) */
    uint32_t version;    /* request layout version, currently 1 */
    const char* host_build; /* the executable build the host has, e.g. DB93B0... */
    const char* host_id;    /* the host id a plugin manifest must list, e.g. emblemweave */
    const char* host_game;  /* the game id the host targets, e.g. fefw */
    uint32_t source;        /* TRINITY_COMPAT_SOURCE_* */
} TrinityCompatRequest;

#define TRINITY_COMPAT_REQUEST_V1_SIZE \
    (offsetof(TrinityCompatRequest, source) + sizeof(((TrinityCompatRequest*)0)->source))

typedef struct TrinityCompatApi TrinityCompatApi;

/* Analyses a folder the caller has already extracted. Returns a NUL-terminated
 * JSON report owned by the provider, or NULL when the folder cannot be read.
 * The caller must pass it to free_report. The call reads files and never runs
 * anything from the package; it may take a few milliseconds, so do not call it
 * from a panel callback. */
typedef const char* (*TrinityCompatAnalyzeFn)(const TrinityCompatRequest* request, const char* folder);

/* Releases a report returned by analyze. Passing NULL is allowed. */
typedef void (*TrinityCompatFreeFn)(const char* report);

/* The class of a report: "direct", "preparation", "build-integration",
 * "runtime-integration", "native-port-required" or "unsupported". Returns a
 * static string, or NULL when the report is not a compatibility report. */
typedef const char* (*TrinityCompatStatusFn)(const char* report);

/* 1 when the report says the package can be installed, 0 when it cannot, -1
 * when the report is not a compatibility report. */
typedef int32_t (*TrinityCompatInstallableFn)(const char* report);

struct TrinityCompatApi {
    uint32_t size;
    uint32_t version;
    TrinityCompatAnalyzeFn analyze;
    TrinityCompatFreeFn free_report;
    TrinityCompatStatusFn status_of;
    TrinityCompatInstallableFn installable;
};

#define TRINITY_COMPAT_API_V1_SIZE \
    (offsetof(TrinityCompatApi, installable) + sizeof(((TrinityCompatApi*)0)->installable))

#ifdef __cplusplus
} /* extern "C" */

namespace trinity::compat {

/* The provider-owned table. Immutable and valid for the process lifetime, which
 * is what the registry requires of a published interface. */
const TrinityCompatApi* interface_v1();

}  // namespace trinity::compat
#endif

#endif /* TRINITY_COMPAT_INTERFACE_H */
