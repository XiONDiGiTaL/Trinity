# Trinity plugin interface registry

`trinity.registry` is an optional, process-wide service that lets independently
built code mods publish and discover versioned, provider-owned tables. It is
implemented once in the loaded `Trinity.dll` / `libTrinity.so`; a plugin client
only discovers that module. There is no registry storage in the provider or
consumer module.

The motivating case is a character or asset mod publishing a table that an
appearance editor can discover and validate without knowing the provider's DLL
name or directory layout. The registry is general: any two plugins can use it.

The service is optional. A missing Trinity module, missing provider or
incompatible version must leave the caller running.

## 1. Access paths

NXP plugins use the host table:

```c
const TrinityRegistryApi* api =
    (const TrinityRegistryApi*)host->get_interface(host, "trinity.registry", 1);
```

Legacy NxModApi plugins resolve the exported function from the already-loaded
Trinity module:

```c
const TrinityRegistryApi* api =
    (const TrinityRegistryApi*)trinity_get_interface("trinity.registry", 1);
```

`trinity_get_interface` returns the table for `"trinity.registry"` when the
requested version is `0` or `1`, and `NULL` for every other name or newer
version. The function is exported as `trinity_get_interface`, not a C++
mangled symbol.

The public C declarations are in
[`include/trinity/registry.h`](../include/trinity/registry.h). The small
discovery helper used by the compatibility adapter and examples is declared in
[`include/trinity/registry_client.h`](../include/trinity/registry_client.h) and
implemented in [`src/registry_client.cpp`](../src/registry_client.cpp).

## 2. Module discovery

The client only looks for an already-loaded module. It never loads Trinity a
second time.

### Windows

- `GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
  "Trinity.dll", &module)` locates the loaded module without incrementing its
  reference count.
- `GetProcAddress(module, "trinity_get_interface")` resolves the export.
- If the module or export is absent, discovery returns `NULL`.

### Linux

- `dlopen("libTrinity.so", RTLD_NOW | RTLD_NOLOAD)` looks for an already-loaded
  object by soname.
- If that misses because the host loaded the object by path, `dl_iterate_phdr`
  finds the loaded `libTrinity.so` and `dlopen(path, ... | RTLD_NOLOAD)`
  obtains a handle without loading a new copy.
- `dlsym(handle, "trinity_get_interface")` resolves the export.
- There is no `dlopen` without `RTLD_NOLOAD` and no fallback that loads from
  disk. If Trinity is absent, discovery returns `NULL`.

`trinity_client_registry(version)` validates the returned table's `size`,
`version` and required function pointers before returning it. A plugin must
still check the table at the point of use.

## 3. Public ABI

The table starts with `size` and `version`, is append-only and uses only
fixed-width C types:

```c
typedef struct TrinityRegistryApi {
    uint32_t size;
    uint32_t version;
    int (*provide)(const char* provider, const char* name,
                   uint32_t version, const void* table);
    const void* (*lookup)(const char* name, uint32_t min_version);
    int (*withdraw)(const char* provider, const char* name);
    uint32_t (*list)(TrinityRegistryEntry* out, uint32_t cap,
                     uint32_t entry_size);
    uint32_t (*generation)(void);
    const char* (*result_text)(int code);
    int (*check_name)(const char* provider, const char* name);
    /* Appended cleanup operation. Check size before using it. */
    int (*withdraw_provider)(const char* provider);
} TrinityRegistryApi;
```

`TRINITY_REGISTRY_API_V1_SIZE` covers the whole shown layout, including the
appended `withdraw_provider`. A caller written against an older table must
check `api->size` before reading a member added after its version.

The enumeration entry is:

```c
typedef struct TrinityRegistryEntry {
    uint32_t size;              /* bytes written by the registry */
    uint32_t version;           /* entry layout, currently 1 */
    const char* provider;
    const char* name;
    uint32_t interface_version;
    const void* table;
} TrinityRegistryEntry;
```

`TRINITY_REGISTRY_ENTRY_V1_SIZE` is the v1 size. The provider and name strings
are registry-owned and remain valid for the process lifetime. The table remains
provider-owned.

A breaking change uses a new interface name or a new major version. Version 1
is append-only.

## 4. Provider names and namespace policy

The canonical provider identity is exactly two lowercase dotted segments:

```text
<owner>.<project>
```

Examples:

```text
mikel.charloader
mikel.appearance-editor
example.provider
```

An interface name is the provider followed by at least one local segment:

```text
mikel.charloader.roster
mikel.charloader.characters
mikel.appearance-editor.metadata
```

Rules, also enforced by `check_name` and `provide`:

- Segments use `[a-z0-9-]`, start with a letter or digit, are at most 63 bytes,
  and contain no uppercase characters.
- No empty segment, doubled dot, leading dot or trailing dot.
- Provider length is at most 127 bytes; interface name length is at most 255.
- A provider has exactly two segments. The interface adds at least one segment.
- The interface must begin with the exact provider string followed by `.`.
- One exception: the core provider `trinity.core` owns the reserved `trinity`
  namespace. Its interface names begin with `trinity.` instead, so the core can
  publish `trinity.compat` beside `trinity.registry`. No other provider may use
  that namespace, and the core may not publish outside it.
- The core's registrations cannot be withdrawn. `withdraw` and
  `withdraw_provider` refuse the core provider with
  `TRINITY_REGISTRY_ERR_NAMESPACE`, and an entry owned by the core is refused
  the same way. The registry cannot tell one caller from another, so the only
  safe rule is that nobody removes them; they live as long as the module.
- `trinity`, `nxp`, every host canonical prefix and host alias, and the
  reserved first segments from `docs/PREFIXES.md` cannot be claimed as the
  first provider segment. The current list includes `trinity`, `nxp`,
  `emblemweave`, `ew`, `fefw-recomp`, `fefw`, `obeliskchamber`,
  `obelisk-chamber`, `oc`, `core`, `hub`, `ui`, `settings`, `files`, `frame`,
  `diagnostics`, `compat` and `prefixes`.

### How a third-party namespace is claimed

There is no separate `claim` call. The first successful `provide` under a
provider identity establishes that provider in the process. Later registrations
under the same provider are allowed if their names do not conflict.

This is a cooperative naming rule, not authentication:

- A native DLL can pass any provider string. The registry cannot prove which
  source file or author owns a string.
- Two DLLs that use the same provider string are indistinguishable. They share
  the namespace and must cooperate.
- The first registration of a *name* wins. A second provider or DLL cannot
  replace it silently; it receives `TRINITY_REGISTRY_ERR_CONFLICT`.
- The claim is process-local. It is not a global account, a signed package
  claim, or a durable online registry.
- Do not advertise this as a security sandbox. Native plugins already run with
  the host's full rights.

This runtime policy is deliberate and differs from the launcher's static prefix
catalog: the catalog classifies unknown owners as `unknown`, while the runtime
allows a valid, non-reserved two-segment provider namespace. See
[`PREFIXES.md`](PREFIXES.md) section 4a.

## 5. Semantics

### provide

```c
int rc = api->provide(provider, name, version, table);
```

- `provider`, `name` and `table` must be non-null.
- `version` must be at least 1.
- The provider/name pair must pass `check_name`.
- The first registration of a name wins.
- Repeating the identical provider, name, version and table pointer is
  idempotent and returns `TRINITY_REGISTRY_OK`; it does not change the
  generation.
- A different version or table pointer for an existing name returns
  `TRINITY_REGISTRY_ERR_CONFLICT` and leaves the original entry intact.
- The table is not copied, interpreted or freed. The provider must keep it
  valid and immutable.

### lookup

```c
const void* table = api->lookup(name, minimum_version);
```

- `name` must be canonical. Lookup does not enforce provider ownership because
  the caller is not the provider.
- `minimum_version == 0` asks for any version.
- An entry satisfies the request when its `interface_version >= minimum_version`.
  Newer tables are expected to be backward compatible; a caller written for
  v1 may accept v2.
- Returns the exact pointer supplied to `provide`, or `NULL`.
- Never returns temporary storage.

### withdraw

```c
int rc = api->withdraw(provider, name);
```

- Only the provider string that registered the name can withdraw it.
- Another provider receives `TRINITY_REGISTRY_ERR_NOT_OWNER`.
- An unknown name returns `TRINITY_REGISTRY_ERR_NOT_FOUND`.
- A successful removal increments the generation.
- It removes discoverability only. It does not free the provider table or the
  registry's strings, so pointers that consumers already received remain
  readable.

### withdraw_provider

`withdraw_provider(provider)` removes every active entry owned by that exact
provider string. It is idempotent: calling it with no entries returns
`TRINITY_REGISTRY_OK` and does not change the generation. It is intended for an
orderly provider shutdown, before the provider releases table storage. The
provider-wide operation also does not invalidate pointers already returned.

### list

```c
uint32_t total = api->list(out, cap, entry_size);
```

- Entries are in canonical name order.
- The return value is the total number of active entries, even when `cap` is
  smaller. It is not the number written.
- If `out == NULL`, `cap == 0`, or `entry_size <
  TRINITY_REGISTRY_ENTRY_V1_SIZE`, no entries are written and the total is
  still returned. This is the sizing call.
- If `entry_size` is larger than the v1 entry, only the v1 bytes of each slot
  are written; the caller's tail bytes are untouched.
- `entry->size` is the v1 entry size, `entry->version` is 1, and all strings and
  table pointers remain process-lifetime values as described above.
- A smaller buffer is safe: only `cap` entries are written.

### generation

The generation starts at 0. It increments on a successful first registration,
a successful withdrawal, or a non-empty provider-wide withdrawal. It does not
increment for an identical idempotent registration or a rejected attempt. It is
a content-change signal, not a concurrency lock or a persistent version.

The public field is `uint32_t`; it saturates at `UINT32_MAX` rather than wrapping
backwards. Reaching that value is not realistic during one process lifetime.

### result_text

`result_text(code)` returns a stable literal for every result code, including
`TRINITY_REGISTRY_OK`, and `"unknown registry result"` for an unrecognized
value. The pointer is valid for the process lifetime.

### check_name

`check_name(provider, name)` is a pure validation call. It returns `OK` or a
negative code and does not register, claim or mutate anything. Use it before
calling `provide` if the plugin wants to report a local error.

## 6. Result codes

| Code | Value | Meaning |
| --- | --- | --- |
| `TRINITY_REGISTRY_OK` | 0 | Success |
| `TRINITY_REGISTRY_ERR_ARGUMENT` | -1 | Null pointer, null table, or non-positive version |
| `TRINITY_REGISTRY_ERR_NAME` | -2 | Malformed provider/name or missing local segment |
| `TRINITY_REGISTRY_ERR_VERSION` | -3 | Invalid or incompatible version |
| `TRINITY_REGISTRY_ERR_NAMESPACE` | -4 | Reserved/protected namespace or a name outside the provider |
| `TRINITY_REGISTRY_ERR_CONFLICT` | -5 | Name already registered with different content |
| `TRINITY_REGISTRY_ERR_NOT_FOUND` | -6 | No such interface |
| `TRINITY_REGISTRY_ERR_NOT_OWNER` | -7 | A different provider registered this name |
| `TRINITY_REGISTRY_ERR_NO_MEMORY` | -8 | Registry-owned storage could not be allocated or is full |

`lookup` returns `NULL` rather than a result code. Do not treat `NULL` as a
fatal error; retry after a provider's `nxmod_init` or later.

## 7. Pointer ownership and lifetime

- The provider owns the table. It must be immutable after `provide` and remain
  valid for as long as any consumer can use it.
- The registry stores only the pointer. It never copies or frees the table.
- Registry lookup never returns a temporary.
- Registry-owned provider/name strings are kept in process-lifetime storage,
  including after withdrawal. A `TrinityRegistryEntry` string pointer returned
  by `list` stays readable after that entry is withdrawn.
- Withdrawal removes discoverability but does not invalidate the provider table
  pointer already returned to a consumer.
- The current runtimes do not unload code-mod modules. Process-lifetime
  storage relies on that. If hot-unloading is added, the table and strings can
  dangle; a lease/reference-count mechanism or a no-unload policy is required.
  This version does not implement leases.
- A provider that withdraws during shutdown must not free its table merely
  because `withdraw` returned. Other consumers may still hold it. Withdraw at
  the end of the process, or use a future lease API.

## 8. Threading

All registry API calls are thread-safe:

- A mutex protects the map, generation, bounded rejection list and stable-string
  storage.
- The registry never holds that mutex while calling a host log callback.
- Provider code is not called at all; the registry does not dereference the
  table.
- `lookup`, `list`, `generation`, `provide`, `withdraw` and
  `withdraw_provider` may run concurrently.
- A lookup concurrent with withdrawal either observes the entry or misses it;
  it never sees a partially updated entry.
- A provider must finish initializing its table before calling `provide`.
  Publication is the synchronization point for consumers.

The public table and entry strings are immutable after publication. A consumer
may read a returned table from any thread; the provider is responsible for the
thread-safety of the data it publishes.

## 9. Initialization order and early registration

The registry singleton is constructed lazily inside the Trinity module. It is
available as soon as the module is loaded; it does not wait for Trinity's panel
or `nxp_init`. `trinity_get_interface` works before `nxmod_init`.

The EmblemWeave loader source inspected for this implementation:

1. enumerates installed mod folders and sorts them case-insensitively by
   folder name;
2. loads each mod's DLLs in name order;
3. calls that DLL's optional `nxmod_early` immediately after loading it;
4. calls `nxmod_init` for every loaded mod later, at the first frame boundary,
   in load order.

The fefw-recomp and ObeliskChamber packages use the same `nxmod_early` /
`nxmod_init` entry points; their exact loaders were not available as source in
this workspace. Do not assume provider-before-consumer ordering on any host.

Consequences:

- If the Trinity folder sorts before the provider's folder, the provider's
  `nxmod_early` can find the module and publish before file-edit callbacks run.
- If the provider's folder sorts before `TrinityCore`, its `nxmod_early` sees
  no registry. The client returns `NULL`; it does not load a second copy.
  The provider can retry in `nxmod_init`, which runs after all modules are
  loaded. That is later than `edit_file` callbacks.
- Installation naming determines early availability. Do not claim that every
  provider can publish before `edit_file` on every existing install.
- Consumers must treat lookup as retryable. A consumer that loads before the
  provider should retry at `nxmod_init`, a later frame, or after a known
  provider signal.
- No consumer can observe a half-published entry: the table pointer is stored
  only after the provider has finished constructing it and calls `provide`.

For an NXP provider, the compatibility adapter can call the appended
`NxpPluginDesc.early` callback. That support is opt-in at build time with
`NXP_ENABLE_EARLY`, because the adapter must export an `nxmod_early` symbol that
could conflict with a plugin's existing export. A legacy provider can export
`nxmod_early` itself and call the registry directly, as the example does.

## 10. Diagnostics and panel

Trinity Core's panel displays:

- the current generation;
- each active provider / interface / version, marked `active`;
- the number of active interfaces;
- the most recent rejected registration attempts, with their result text and
  generation.

The registry keeps at most 32 rejection records. Identical consecutive
rejections are not logged again, so a repeating caller does not flood the host
log. Successful registrations and withdrawals are logged through the host's
`NxpHostApi.log` callback after the registry lock is released. Before Trinity's
panel binds the host log, entries and rejections are still stored and appear
when the panel opens.

The panel is display-only. It does not grant namespace authority and it is not
a security review surface.

## 11. Complete provider example

The repository's built example is
[`examples/registry_provider/registry_provider.cpp`](../examples/registry_provider/registry_provider.cpp).
It is a legacy NxModApi module, so it exports `nxmod_early` and `nxmod_init`
itself. This is the same shape in C:

```c
#include <stdint.h>
#include <stdlib.h>
#include "nxrt/mod_api.h"
#include "trinity/registry.h"
#include "trinity/registry_client.h"

typedef struct ExampleCharacter {
    uint32_t id;
    const char* name;
} ExampleCharacter;

typedef struct ExampleRoster {
    uint32_t size;
    uint32_t version;
    uint32_t count;
    const ExampleCharacter* items;
} ExampleRoster;

static const ExampleCharacter kCharacters[] = {
    {1, "Alear"}, {2, "Vander"}, {3, "Clanne"}
};

/* Provider-owned and immutable for the process lifetime. */
static const ExampleRoster kRoster = {
    sizeof(ExampleRoster), 1, 3, kCharacters
};

static const TrinityRegistryApi* g_registry;
static int g_registered;

static int g_atexit_installed;

static void withdraw_at_exit(void) {
    if (g_registry && g_registered) {
        g_registry->withdraw_provider("example.provider");
        g_registered = 0;
    }
}

static int publish_roster(void) {
    g_registry = trinity_client_registry(1);
    if (!g_registry) return 0;  /* Trinity is not loaded yet; retry later. */
    if (g_registry->provide("example.provider",
                            "example.provider.roster",
                            1, &kRoster) == TRINITY_REGISTRY_OK) {
        g_registered = 1;
        if (!g_atexit_installed) {
            atexit(&withdraw_at_exit);
            g_atexit_installed = 1;
        }
        return 1;
    }
    return 0;
}

/* Legacy entry point, called immediately after the DLL loads. */
int nxmod_early(const NxModApi* api, const char* mod_dir) {
    (void)api; (void)mod_dir;
    publish_roster();  /* absence is not fatal */
    return 0;
}

/* Called later, after all mods are loaded. Retry here. */
int nxmod_init(const NxModApi* api, const char* mod_dir) {
    (void)api; (void)mod_dir;
    if (!g_registered) publish_roster();
    return 0;
}

```

The example registers `withdraw_at_exit` once after the first successful
publication. Never free `kRoster` in that callback; consumers may still hold
it. The table must be static or otherwise process-lifetime. A plugin that has a
real shutdown callback should withdraw there instead of using `atexit`.

For a raw legacy discovery path without the helper, include the platform code
from `src/registry_client.cpp` in the plugin, or write the equivalent:

Windows:

```c
#include <windows.h>
HMODULE module = NULL;
if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       "Trinity.dll", &module)) {
    TrinityGetInterfaceFn fn = (TrinityGetInterfaceFn)
        (void*)GetProcAddress(module, "trinity_get_interface");
    if (fn) {
        const TrinityRegistryApi* api = (const TrinityRegistryApi*)
            fn("trinity.registry", 1);
    }
}
```

Linux:

```c
#include <dlfcn.h>
void* module = dlopen("libTrinity.so", RTLD_NOW | RTLD_NOLOAD);
if (module) {
    TrinityGetInterfaceFn fn = (TrinityGetInterfaceFn)
        dlsym(module, "trinity_get_interface");
    if (fn) {
        const TrinityRegistryApi* api = (const TrinityRegistryApi*)
            fn("trinity.registry", 1);
    }
}
```

The full Linux resolver also walks `dl_iterate_phdr` for a module loaded by
path; the source file is the authoritative complete version.

## 12. Complete consumer example

The repository's built example is
[`examples/registry_consumer/registry_consumer.cpp`](../examples/registry_consumer/registry_consumer.cpp).
It is an NXP plugin and asks only its host, never the provider module.

```c
#include <stdint.h>
#include "nxp/nxp.h"
#include "trinity/registry.h"

typedef struct ExampleCharacter {
    uint32_t id;
    const char* name;
} ExampleCharacter;

typedef struct ExampleRoster {
    uint32_t size;
    uint32_t version;
    uint32_t count;
    const ExampleCharacter* items;
} ExampleRoster;

static const ExampleRoster* find_roster(const NxpHostApi* host) {
    if (!host || !host->get_interface) return NULL;
    const TrinityRegistryApi* api = (const TrinityRegistryApi*)
        host->get_interface(host, TRINITY_REGISTRY_INTERFACE, 1);
    if (!api || api->size < TRINITY_REGISTRY_API_V1_SIZE ||
        api->version < 1) return NULL;

    const void* raw = api->lookup("example.provider.roster", 1);
    if (!raw) return NULL;  /* missing provider or incompatible version */

    const ExampleRoster* roster = (const ExampleRoster*)raw;
    if (roster->size < sizeof(ExampleRoster) ||
        roster->version < 1 ||
        (roster->count != 0 && roster->items == NULL)) {
        return NULL;        /* reject a malformed table */
    }
    return roster;
}

static const NxpHostApi* g_host;

static int read_roster(const NxpHostApi* host) {
    if (!host) return NXP_ERR_ARGUMENT;
    const ExampleRoster* roster = find_roster(host);
    if (!roster) {
        /* Do not fail the plugin: the provider may register later. */
        return NXP_OK;
    }
    for (uint32_t i = 0; i < roster->count; ++i) {
        /* roster->items[i].name is provider-owned and immutable. */
        (void)roster->items[i].name;
    }
    return NXP_OK;
}

static int plugin_early(const NxpHostApi* host) {
    g_host = host;
    return read_roster(host);
}

static int plugin_init(const NxpHostApi* host) {
    g_host = host;
    return read_roster(host);
}

static void plugin_shutdown(void) {}

static const NxpPluginDesc kDesc = {
    NXP_ABI_VERSION, sizeof(NxpPluginDesc),
    "org.example.registry-consumer", "Registry consumer", "0.1.0",
    "Reads the example provider table through trinity.registry.",
    &plugin_init, &plugin_shutdown, &plugin_early
};

NXP_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version) {
    (void)host_abi_version;
    return &kDesc;
}
```

The full consumer source adds logging, a panel and a retry helper; the lookup
and validation above are the complete compatibility-relevant part.

The consumer must not cast away `const`, free the table, retain a temporary, or
assume the provider's table version is exactly 1. It checks `size`, `version`
and every pointer before reading.

## 13. Build and test

The registry is built into the runtime module:

```text
Trinity/build/Trinity.dll
Trinity/build-linux/libTrinity.so
```

The separate examples are:

```text
Trinity/build/TrinityRegistryProvider.dll
Trinity/build/TrinityRegistryConsumer.dll
Trinity/build-linux/libTrinityRegistryProvider.so
Trinity/build-linux/libTrinityRegistryConsumer.so
```

The native harness loads all three as separate modules:

```text
Trinity/build/registry_module_test.exe \
  Trinity/build/Trinity.dll \
  Trinity/build/TrinityRegistryProvider.dll \
  Trinity/build/TrinityRegistryConsumer.dll
```

It tests missing Trinity before load, retry at init, early registration once
Trinity is present, table lookup, size/version validation, rejection,
withdrawal and a second `LoadLibrary`/`dlopen` of the same Trinity path. The
direct state-machine test is `registry_state_machine`; the module test is
`registry_cross_module`.

The native harness is not a game-runtime test. On 30 November 2026 the
installed EmblemWeave runtime loaded the official 0.3.0 payload and these two
example DLLs as ordinary mods: the provider loaded before `TrinityCore` and
retried its early miss at `nxmod_init`, then published; the NXP consumer read
the three-entry table through `host->get_interface`. A second run loaded the
opt-in [`tests/runtime/registry_probe.cpp`](../tests/runtime/registry_probe.cpp)
as a third mod. It verified the missing-name and incompatible-version null
results, the `-5` conflict rejection, withdrawal, the consumer's return to
`provider missing`, and generation `1 -> 2` in the real host. Both runs were
headless, so the panel was not drawn and no gameplay was exercised. Build the
probe with `-DTRINITY_BUILD_RUNTIME_PROBE=ON`; see
[`tests/runtime/README.md`](../tests/runtime/README.md). See
[`COMPATIBILITY.md`](COMPATIBILITY.md) section 2d and
[`evidence/emblemweave-registry-runtime.log`](evidence/emblemweave-registry-runtime.log).

## 14. Limits and future work

- No authentication of a provider string; native code is trusted.
- No reference-counted leases or safe hot-unload.
- No durable/global namespace registry; names are process-local.
- No sub-namespace ownership. A provider is exactly two segments; a deeper
  project hierarchy belongs in interface names.
- No wildcard lookup or dependency resolution.
- No structured list of rejected attempts through the public ABI; the panel
  uses Trinity-internal diagnostics.
- The registry is not a sandbox, an anti-cheat mechanism or a package
  signature.

If a future version adds leases, the provider table lifetime can become
explicit. Until then, process-lifetime tables and the no-unload runtime rule
are the contract.
