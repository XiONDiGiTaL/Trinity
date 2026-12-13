/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * trinity.registry, version 1: a process-wide, provider-owned interface
 * registry exposed by the loaded Trinity runtime module.
 *
 * NXP plugins reach it through the host table:
 *
 *     const TrinityRegistryApi* api =
 *         (const TrinityRegistryApi*)host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1);
 *
 * Legacy NxModApi plugins resolve the exported function from the loaded
 * Trinity module and call it:
 *
 *     const TrinityRegistryApi* api =
 *         (const TrinityRegistryApi*)trinity_get_interface(TRINITY_REGISTRY_INTERFACE, 1);
 *
 * Every table starts with size and version. Members are appended, never
 * reordered or removed. Check `size` before reading a member added after the
 * version you were written for. The registry never owns or interprets a
 * provider table; the provider owns it and must keep it valid and immutable.
 *
 * The registry is optional. A plugin that cannot find Trinity, or cannot find
 * a compatible interface, must continue without it.
 */
#ifndef TRINITY_REGISTRY_H
#define TRINITY_REGISTRY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TRINITY_REGISTRY_INTERFACE "trinity.registry"
#define TRINITY_REGISTRY_VERSION 1u

/* The module's own provider identity. It is the only provider allowed to
 * publish inside the reserved `trinity` namespace, and its interface names
 * start with `trinity.` rather than with the provider string. Every other
 * provider is refused there with TRINITY_REGISTRY_ERR_NAMESPACE. Its
 * registrations cannot be withdrawn: withdraw and withdraw_provider refuse the
 * core provider, because the registry cannot tell one caller from another. */
#define TRINITY_REGISTRY_CORE_PROVIDER "trinity.core"

/* The exported discovery symbol in Trinity.dll / libTrinity.so. */
#define TRINITY_REGISTRY_ENTRY "trinity_get_interface"

/* Result codes. All failures are negative and stable across versions. */
#define TRINITY_REGISTRY_OK 0
#define TRINITY_REGISTRY_ERR_ARGUMENT (-1)  /* null pointer, null table or a non-positive version */
#define TRINITY_REGISTRY_ERR_NAME (-2)      /* malformed canonical name or provider */
#define TRINITY_REGISTRY_ERR_VERSION (-3)   /* incompatible or invalid interface version */
#define TRINITY_REGISTRY_ERR_NAMESPACE (-4) /* reserved namespace, protected prefix, or a name outside the provider */
#define TRINITY_REGISTRY_ERR_CONFLICT (-5)  /* this name is already registered with different content */
#define TRINITY_REGISTRY_ERR_NOT_FOUND (-6) /* no such interface */
#define TRINITY_REGISTRY_ERR_NOT_OWNER (-7) /* a different provider registered this name */
#define TRINITY_REGISTRY_ERR_NO_MEMORY (-8) /* the registry could not allocate its own storage */

/* Limits are validation limits, not security boundaries. A provider identity
 * is exactly two canonical segments: <owner>.<project>. An interface name is
 * the provider followed by at least one local segment. */
#define TRINITY_REGISTRY_MAX_PROVIDER 127u
#define TRINITY_REGISTRY_MAX_NAME 255u

typedef struct TrinityRegistryEntry {
    uint32_t size;              /* bytes written by this registry (v1: sizeof the struct) */
    uint32_t version;           /* entry layout version, currently 1 */
    const char* provider;       /* registry-owned UTF-8, stable for process lifetime */
    const char* name;           /* fully qualified, registry-owned UTF-8, stable for process lifetime */
    uint32_t interface_version; /* provider's table version, >= 1 */
    const void* table;          /* provider-owned and provider-lifetime */
} TrinityRegistryEntry;

#define TRINITY_REGISTRY_ENTRY_V1_SIZE \
    (offsetof(TrinityRegistryEntry, table) + sizeof(((TrinityRegistryEntry*)0)->table))

typedef struct TrinityRegistryApi TrinityRegistryApi;

/* Registers a provider-owned, immutable table.
 *
 * The provider and name must satisfy the canonical namespace policy. First
 * registration wins. Re-registering the identical provider, name, version and
 * table pointer is idempotent and does not change the generation. Any other
 * registration of an existing name is rejected.
 */
typedef int (*TrinityRegistryProvideFn)(const char* provider, const char* name, uint32_t version,
                                        const void* table);

/* Finds a fully qualified interface. version is the minimum compatible
 * version; 0 asks for any version. Returns the provider's stable table pointer,
 * or NULL. Never returns temporary storage. */
typedef const void* (*TrinityRegistryLookupFn)(const char* name, uint32_t min_version);

/* Removes the named interface only when provider matches the registrant.
 * Withdrawal removes discoverability but does not free strings or invalidate
 * table pointers already returned to consumers. */
typedef int (*TrinityRegistryWithdrawFn)(const char* provider, const char* name);

/* Enumerates active interfaces in canonical name order. `entry_size` is the
 * caller's stride. If out is NULL, cap is 0, or entry_size is smaller than
 * TRINITY_REGISTRY_ENTRY_V1_SIZE, no entries are written. Returns the total
 * number of active entries, which may exceed cap. The returned strings and
 * table pointers remain valid for the process lifetime (the table remains
 * owned by its provider). */
typedef uint32_t (*TrinityRegistryListFn)(TrinityRegistryEntry* out, uint32_t cap, uint32_t entry_size);

/* Monotonically increasing content generation. Changes on a successful first
 * registration, withdrawal or provider-wide withdrawal; never on an identical
 * idempotent re-registration or a rejected attempt. */
typedef uint32_t (*TrinityRegistryGenerationFn)(void);

/* Stable human-readable text for a registry result code. */
typedef const char* (*TrinityRegistryResultTextFn)(int code);

/* Validates provider/name grammar, the provider relation and reserved
 * namespaces without modifying the registry. Returns TRINITY_REGISTRY_OK or a
 * negative code. */
typedef int (*TrinityRegistryCheckNameFn)(const char* provider, const char* name);

/* Appended cleanup operation: removes every registration owned by provider.
 * Returns OK even when nothing was registered. Should be called from an
 * orderly shutdown path before the provider's table storage is released. */
typedef int (*TrinityRegistryWithdrawProviderFn)(const char* provider);

struct TrinityRegistryApi {
    uint32_t size;
    uint32_t version;
    TrinityRegistryProvideFn provide;
    TrinityRegistryLookupFn lookup;
    TrinityRegistryWithdrawFn withdraw;
    TrinityRegistryListFn list;
    TrinityRegistryGenerationFn generation;
    TrinityRegistryResultTextFn result_text;
    TrinityRegistryCheckNameFn check_name;
    /* Appended after the interface proposed in issue #1. Check size before use. */
    TrinityRegistryWithdrawProviderFn withdraw_provider;
};

#define TRINITY_REGISTRY_API_V1_SIZE \
    (offsetof(TrinityRegistryApi, withdraw_provider) + sizeof(((TrinityRegistryApi*)0)->withdraw_provider))

typedef const void* (*TrinityGetInterfaceFn)(const char* name, uint32_t version);

#if defined(TRINITY_REGISTRY_BUILD) && defined(_WIN32)
#  define TRINITY_REGISTRY_API __declspec(dllexport)
#elif defined(TRINITY_REGISTRY_BUILD) && defined(__GNUC__)
#  define TRINITY_REGISTRY_API __attribute__((visibility("default")))
#else
#  define TRINITY_REGISTRY_API
#endif

/* Exported by the Trinity runtime module. Returns a table when name is
 * TRINITY_REGISTRY_INTERFACE and version is 0 or 1; otherwise NULL. Resolve it
 * with GetProcAddress on Windows or dlsym on Linux. Do not link against
 * Trinity.dll directly; a plugin must tolerate Trinity being absent. */
TRINITY_REGISTRY_API const void* trinity_get_interface(const char* name, uint32_t version);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TRINITY_REGISTRY_H */
