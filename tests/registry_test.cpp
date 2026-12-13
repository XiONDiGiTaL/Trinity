// SPDX-License-Identifier: GPL-3.0-or-later
// Direct tests for the registry state machine. The separate cross-module
// harness in registry_module_test.cpp proves the exported discovery path.

#include "trinity/registry.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failed = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failed;
    }
}

const TrinityRegistryApi* api() {
    static const auto* value =
        static_cast<const TrinityRegistryApi*>(trinity_get_interface(TRINITY_REGISTRY_INTERFACE, 1));
    return value;
}

// ---- Published trinity.registry v1 layout ----
// A third party writes against these, so they are pinned here: a header that reorders, inserts into or widens them
// while still answering to "trinity.registry" version 1 is not compatible with this runtime. Growing v1 is only legal
// by appending, which is why the assertions below name the order rather than the total size alone.
static_assert(TRINITY_REGISTRY_VERSION == 1u, "published registry interface version");
static_assert(offsetof(TrinityRegistryEntry, provider) < offsetof(TrinityRegistryEntry, name),
              "TrinityRegistryEntry: provider comes before name");
static_assert(TRINITY_REGISTRY_ENTRY_V1_SIZE == offsetof(TrinityRegistryEntry, table) + sizeof(const void*),
              "TRINITY_REGISTRY_ENTRY_V1_SIZE ends at table");
static_assert(offsetof(TrinityRegistryApi, provide) < offsetof(TrinityRegistryApi, lookup) &&
                  offsetof(TrinityRegistryApi, lookup) < offsetof(TrinityRegistryApi, withdraw) &&
                  offsetof(TrinityRegistryApi, withdraw) < offsetof(TrinityRegistryApi, list) &&
                  offsetof(TrinityRegistryApi, list) < offsetof(TrinityRegistryApi, generation) &&
                  offsetof(TrinityRegistryApi, generation) < offsetof(TrinityRegistryApi, result_text) &&
                  offsetof(TrinityRegistryApi, result_text) < offsetof(TrinityRegistryApi, check_name) &&
                  offsetof(TrinityRegistryApi, check_name) < offsetof(TrinityRegistryApi, withdraw_provider),
              "TrinityRegistryApi: the published member order");
static_assert(TRINITY_REGISTRY_API_V1_SIZE ==
                  offsetof(TrinityRegistryApi, withdraw_provider) + sizeof(TrinityRegistryWithdrawProviderFn),
              "TRINITY_REGISTRY_API_V1_SIZE ends at withdraw_provider");

int table_one[4] = {1, 2, 3, 4};
int table_two[4] = {5, 6, 7, 8};
int table_three[2] = {9, 10};

/// The published layout, checked at run time as well as at compile time: a consumer built against a fork's "v1" reads
/// the same string and version, so a drift here is what a layout bug looks like from this side.
void test_abi_layout() {
    check(TRINITY_REGISTRY_VERSION == 1u, "registry interface version is 1");
    check(std::strcmp(TRINITY_REGISTRY_INTERFACE, "trinity.registry") == 0,
          "registry interface name is trinity.registry");

    // TrinityRegistryEntry: size, version, provider, name, interface_version, table.
    check(offsetof(TrinityRegistryEntry, size) == 0, "entry: size first");
    check(offsetof(TrinityRegistryEntry, version) == sizeof(uint32_t), "entry: version second");
    check(offsetof(TrinityRegistryEntry, provider) >= 2 * sizeof(uint32_t), "entry: provider third");
    check(offsetof(TrinityRegistryEntry, name) ==
              offsetof(TrinityRegistryEntry, provider) + sizeof(const char*),
          "entry: name directly after provider, never before it");
    check(offsetof(TrinityRegistryEntry, interface_version) ==
              offsetof(TrinityRegistryEntry, name) + sizeof(const char*),
          "entry: interface_version after name");
    check(offsetof(TrinityRegistryEntry, table) >=
              offsetof(TrinityRegistryEntry, interface_version) + sizeof(uint32_t),
          "entry: table last");
    check(TRINITY_REGISTRY_ENTRY_V1_SIZE == offsetof(TrinityRegistryEntry, table) + sizeof(const void*),
          "entry: TRINITY_REGISTRY_ENTRY_V1_SIZE ends at table");

    // TrinityRegistryApi: size, version, provide, lookup, withdraw, list, generation, result_text, check_name,
    // withdraw_provider. Each of the eight follows the one before it one pointer apart: nothing inserted or reordered.
    check(offsetof(TrinityRegistryApi, size) == 0, "api: size first");
    check(offsetof(TrinityRegistryApi, version) == sizeof(uint32_t), "api: version second");
    const std::size_t order[] = {
        offsetof(TrinityRegistryApi, provide),        offsetof(TrinityRegistryApi, lookup),
        offsetof(TrinityRegistryApi, withdraw),       offsetof(TrinityRegistryApi, list),
        offsetof(TrinityRegistryApi, generation),     offsetof(TrinityRegistryApi, result_text),
        offsetof(TrinityRegistryApi, check_name),     offsetof(TrinityRegistryApi, withdraw_provider),
    };
    check(order[0] >= 2 * sizeof(uint32_t), "api: provide follows size and version");
    bool one_apart = true;
    for (std::size_t i = 1; i < sizeof(order) / sizeof(order[0]); ++i) {
        one_apart = one_apart && order[i] == order[i - 1] + sizeof(TrinityRegistryProvideFn);
    }
    check(one_apart, "api: the eight function pointers are the published order, one pointer apart");
    check(TRINITY_REGISTRY_API_V1_SIZE ==
              offsetof(TrinityRegistryApi, withdraw_provider) + sizeof(TrinityRegistryWithdrawProviderFn),
          "api: TRINITY_REGISTRY_API_V1_SIZE ends at withdraw_provider");

    // What this build actually serves.
    const TrinityRegistryApi* registry = api();
    check(registry != nullptr, "a table is served for trinity.registry v1");
    if (!registry) return;
    check(registry->size >= TRINITY_REGISTRY_API_V1_SIZE,
          "the served table is at least the published v1 size");
}

void test_api_and_validation() {
    const TrinityRegistryApi* registry = api();
    check(registry != nullptr, "registry table is available");
    if (!registry) return;
    check(registry->size >= TRINITY_REGISTRY_API_V1_SIZE, "registry table size");
    check(registry->version == 1, "registry table version");
    check(registry->provide && registry->lookup && registry->withdraw && registry->list &&
              registry->generation && registry->result_text && registry->check_name &&
              registry->withdraw_provider,
          "all v1 function pointers are present");
    check(trinity_get_interface("trinity.registry", 0) == registry, "version 0 accepts v1");
    check(trinity_get_interface("trinity.registry", 2) == nullptr, "newer major is rejected");
    check(trinity_get_interface("trinity.other", 1) == nullptr, "unknown interface is null");
    check(trinity_get_interface(nullptr, 1) == nullptr, "null name is null");

    check(registry->check_name("mikel.charloader", "mikel.charloader.roster") == TRINITY_REGISTRY_OK,
          "valid provider/name");
    check(registry->check_name("Mikel.charloader", "mikel.charloader.roster") == TRINITY_REGISTRY_ERR_NAME,
          "uppercase provider");
    check(registry->check_name("mikel", "mikel.charloader.roster") == TRINITY_REGISTRY_ERR_NAME,
          "provider needs two segments");
    check(registry->check_name("mikel.charloader", "mikel.charloader") == TRINITY_REGISTRY_ERR_NAME,
          "interface needs a local segment");
    check(registry->check_name("mikel.charloader", "other.project.roster") ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "interface outside provider");
    check(registry->check_name(TRINITY_REGISTRY_CORE_PROVIDER, "trinity.compat") == TRINITY_REGISTRY_OK,
          "the core publishes in the trinity namespace");
    check(registry->check_name(TRINITY_REGISTRY_CORE_PROVIDER, "nxp.registry.api") ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "the core is bound to the trinity namespace");
    check(registry->check_name("example.provider", "trinity.compat") == TRINITY_REGISTRY_ERR_NAMESPACE,
          "trinity namespace is protected from plugins");
    check(registry->check_name("nxp.registry", "nxp.registry.api") == TRINITY_REGISTRY_ERR_NAMESPACE,
          "nxp namespace is protected");
    check(registry->check_name("core.thing", "core.thing.api") == TRINITY_REGISTRY_ERR_NAMESPACE,
          "reserved first segment");
    check(registry->check_name("emblemweave.extra", "emblemweave.extra.api") ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "host namespace is protected");
    check(registry->check_name("mikel.charloader", "mikel.charloader..x") == TRINITY_REGISTRY_ERR_NAME,
          "doubled dot");
    check(registry->check_name("mikel.charloader", "mikel.charloader.x.") == TRINITY_REGISTRY_ERR_NAME,
          "trailing dot");
    check(registry->check_name("mikel.charloader", "mikel.charloader.Upper") == TRINITY_REGISTRY_ERR_NAME,
          "uppercase interface");
}

void test_provide_lookup_and_conflicts() {
    const TrinityRegistryApi* registry = api();
    if (!registry) return;
    const uint32_t before = registry->generation();

    check(registry->provide(nullptr, "x.y.z", 1, &table_one) == TRINITY_REGISTRY_ERR_ARGUMENT,
          "null provider");
    check(registry->provide("mikel.charloader", nullptr, 1, &table_one) == TRINITY_REGISTRY_ERR_ARGUMENT,
          "null name");
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 1, nullptr) ==
              TRINITY_REGISTRY_ERR_ARGUMENT,
          "null table");
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 0, &table_one) ==
              TRINITY_REGISTRY_ERR_VERSION,
          "version zero");
    check(registry->provide(TRINITY_REGISTRY_CORE_PROVIDER, "nxp.registry.api", 1, &table_one) ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "reserved registration");
    check(registry->provide("mikel.charloader", "other.project.roster", 1, &table_one) ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "outside namespace registration");
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 1, &table_one) ==
              TRINITY_REGISTRY_OK,
          "first registration wins");
    check(registry->generation() == before + 1, "generation increments on first registration");

    const uint32_t registered = registry->generation();
    check(registry->lookup("mikel.charloader.roster", 0) == &table_one, "lookup any version");
    check(registry->lookup("mikel.charloader.roster", 1) == &table_one, "lookup minimum version");
    check(registry->lookup("mikel.charloader.roster", 2) == nullptr, "incompatible minimum version");
    check(registry->lookup("mikel.charloader.missing", 1) == nullptr, "missing interface");
    check(registry->lookup(nullptr, 1) == nullptr, "null lookup");
    check(registry->lookup("Not.Canonical.Name", 1) == nullptr, "invalid lookup");

    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 1, &table_one) ==
              TRINITY_REGISTRY_OK,
          "identical re-register is idempotent");
    check(registry->generation() == registered, "idempotent registration does not bump generation");
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 2, &table_two) ==
              TRINITY_REGISTRY_ERR_CONFLICT,
          "different version conflicts");
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 1, &table_two) ==
              TRINITY_REGISTRY_ERR_CONFLICT,
          "different table conflicts");
    check(registry->lookup("mikel.charloader.roster", 1) == &table_one,
          "conflict does not replace the table");
    check(registry->generation() == registered, "conflict does not bump generation");

    check(registry->provide("other.project", "other.project.data", 3, &table_three) ==
              TRINITY_REGISTRY_OK,
          "second provider registration");
    check(registry->lookup("other.project.data", 2) == &table_three, "newer table satisfies older caller");
    check(registry->lookup("other.project.data", 4) == nullptr, "too-new caller is rejected");

    // The core is the one provider allowed inside the reserved namespace.
    check(registry->provide(TRINITY_REGISTRY_CORE_PROVIDER, "trinity.compat", 1, &table_one) ==
              TRINITY_REGISTRY_OK,
          "the core registers in its own namespace");
    check(registry->lookup("trinity.compat", 1) == &table_one, "a plugin finds the core interface");
    check(registry->withdraw(TRINITY_REGISTRY_CORE_PROVIDER, "trinity.compat") ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "the core's interface cannot be withdrawn");
    check(registry->lookup("trinity.compat", 1) == &table_one,
          "the refused withdrawal leaves the core interface");
}

void test_withdrawal_and_stability() {
    const TrinityRegistryApi* registry = api();
    if (!registry) return;

    check(registry->withdraw(nullptr, "mikel.charloader.roster") == TRINITY_REGISTRY_ERR_ARGUMENT,
          "null withdrawal provider");
    check(registry->withdraw("mikel.charloader", nullptr) == TRINITY_REGISTRY_ERR_ARGUMENT,
          "null withdrawal name");
    check(registry->withdraw("other.project", "mikel.charloader.roster") ==
              TRINITY_REGISTRY_ERR_NOT_OWNER,
          "unauthorized withdrawal");
    check(registry->lookup("mikel.charloader.roster", 1) == &table_one,
          "unauthorized withdrawal leaves the entry");

    // Capture a list string pointer. It must stay readable after withdrawal.
    TrinityRegistryEntry entries[2]{};
    const uint32_t total = registry->list(entries, 2, sizeof(entries[0]));
    check(total >= 2, "list sees registrations");
    bool found = false;
    const char* stable_name = nullptr;
    const char* stable_provider = nullptr;
    for (uint32_t i = 0; i < total && i < 2; ++i) {
        if (entries[i].name && std::strcmp(entries[i].name, "mikel.charloader.roster") == 0) {
            found = true;
            stable_name = entries[i].name;
            stable_provider = entries[i].provider;
        }
    }
    check(found, "list reports the registered interface");

    const uint32_t before = registry->generation();
    check(registry->withdraw("mikel.charloader", "mikel.charloader.roster") == TRINITY_REGISTRY_OK,
          "owner withdrawal");
    check(registry->generation() == before + 1, "withdrawal bumps generation");
    check(registry->lookup("mikel.charloader.roster", 1) == nullptr, "withdrawn interface is gone");
    check(registry->withdraw("mikel.charloader", "mikel.charloader.roster") ==
              TRINITY_REGISTRY_ERR_NOT_FOUND,
          "second withdrawal is not found");
    check(stable_name && std::strcmp(stable_name, "mikel.charloader.roster") == 0,
          "list name pointer remains stable after withdrawal");
    check(stable_provider && std::strcmp(stable_provider, "mikel.charloader") == 0,
          "list provider pointer remains stable after withdrawal");
    check(registry->lookup("other.project.data", 1) == &table_three,
          "other registration survives");

    // Re-register the same name with a newer table.
    check(registry->provide("mikel.charloader", "mikel.charloader.roster", 2, &table_two) ==
              TRINITY_REGISTRY_OK,
          "re-register after withdrawal");
    check(registry->lookup("mikel.charloader.roster", 2) == &table_two, "new table is visible");
    check(registry->lookup("mikel.charloader.roster", 3) == nullptr, "new table version is checked");

    check(registry->withdraw_provider("mikel.charloader") == TRINITY_REGISTRY_OK,
          "provider-wide withdrawal");
    check(registry->lookup("mikel.charloader.roster", 1) == nullptr,
          "provider-wide withdrawal removes entries");
    const uint32_t after_provider = registry->generation();
    check(registry->withdraw_provider("mikel.charloader") == TRINITY_REGISTRY_OK,
          "provider-wide withdrawal is idempotent");
    check(registry->generation() == after_provider, "empty provider-wide withdrawal does not bump");
    check(registry->withdraw_provider("nxp.registry") == TRINITY_REGISTRY_ERR_NAMESPACE,
          "protected provider-wide withdrawal");
    check(registry->withdraw_provider(TRINITY_REGISTRY_CORE_PROVIDER) == TRINITY_REGISTRY_ERR_NAMESPACE,
          "the core's registrations cannot be withdrawn");
}

void test_enumeration() {
    const TrinityRegistryApi* registry = api();
    if (!registry) return;
    check(registry->provide("list.check", "list.check.one", 1, &table_one) == TRINITY_REGISTRY_OK,
          "enumeration setup one");
    check(registry->provide("list.check", "list.check.two", 1, &table_two) == TRINITY_REGISTRY_OK,
          "enumeration setup two");

    const uint32_t total_null = registry->list(nullptr, 0, 0);
    check(total_null >= 2, "list null returns total");
    const uint32_t total_zero_cap = registry->list(reinterpret_cast<TrinityRegistryEntry*>(&table_three), 0,
                                                  sizeof(TrinityRegistryEntry));
    check(total_zero_cap == total_null, "zero capacity returns total");

    TrinityRegistryEntry one[1]{};
    const uint32_t total_one = registry->list(one, 1, sizeof(one[0]));
    check(total_one == total_null, "list reports total, not written count");
    check(one[0].size == TRINITY_REGISTRY_ENTRY_V1_SIZE && one[0].version == 1,
          "list entry size and version");
    check(one[0].provider && one[0].name && one[0].table, "list entry contents");

    struct Padded {
        TrinityRegistryEntry entry;
        uint32_t tail;
    } padded{};
    padded.tail = 0xA5A5A5A5u;
    const uint32_t total_small = registry->list(&padded.entry, 1, 8);
    check(total_small == total_null, "small stride returns total");
    check(padded.tail == 0xA5A5A5A5u, "small stride writes nothing");
    check(padded.entry.name == nullptr, "small stride leaves entry untouched");

    padded.tail = 0x5A5A5A5Au;
    const uint32_t total_large = registry->list(&padded.entry, 1, sizeof(Padded));
    check(total_large == total_null, "large stride returns total");
    check(padded.tail == 0x5A5A5A5Au, "large stride leaves the caller's tail untouched");
    check(padded.entry.name != nullptr, "large stride fills the entry");

    check(registry->withdraw_provider("list.check") == TRINITY_REGISTRY_OK, "enumeration cleanup");
}

void test_concurrency() {
    const TrinityRegistryApi* registry = api();
    if (!registry) return;
    constexpr int kThreads = 8;
    constexpr int kEntries = 24;
    std::atomic<int> errors{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([registry, t, &errors] {
            for (int i = 0; i < kEntries; ++i) {
                const std::string name = "con.current.t" + std::to_string(t) + "x" + std::to_string(i);
                if (registry->provide("con.current", name.c_str(), 1, &table_one) != TRINITY_REGISTRY_OK) {
                    ++errors;
                    continue;
                }
                if (registry->lookup(name.c_str(), 1) != &table_one) ++errors;
                if (registry->lookup(name.c_str(), 2) != nullptr) ++errors;
                if (registry->provide("con.current", name.c_str(), 1, &table_one) != TRINITY_REGISTRY_OK) {
                    ++errors;
                }
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    check(errors.load() == 0, "concurrent registration and lookup");

    // Withdraw while other threads repeatedly look up. A lookup either sees
    // the table before removal or NULL afterwards; it must never crash or
    // return a different table.
    std::atomic<bool> stop{false};
    std::atomic<int> lookup_errors{0};
    std::thread reader([registry, &stop, &lookup_errors] {
        while (!stop.load(std::memory_order_relaxed)) {
            const void* value = registry->lookup("con.current.t0x0", 1);
            if (value != nullptr && value != &table_one) ++lookup_errors;
        }
    });
    check(registry->withdraw("con.current", "con.current.t0x0") == TRINITY_REGISTRY_OK,
          "withdraw during lookup");
    stop.store(true, std::memory_order_relaxed);
    reader.join();
    check(lookup_errors.load() == 0, "lookup during withdrawal");

    check(registry->withdraw_provider("con.current") == TRINITY_REGISTRY_OK, "concurrency cleanup");
    check(registry->lookup("con.current.t1x1", 1) == nullptr, "concurrency cleanup removes entries");
}

}  // namespace

int main() {
    test_abi_layout();
    test_api_and_validation();
    test_provide_lookup_and_conflicts();
    test_withdrawal_and_stability();
    test_enumeration();
    test_concurrency();

    check(std::strcmp(api()->result_text(TRINITY_REGISTRY_ERR_CONFLICT), "interface name is already registered") == 0,
          "result_text conflict");
    check(api()->result_text(12345) != nullptr, "result_text unknown");

    if (g_failed) {
        std::printf("%d registry test(s) failed\n", g_failed);
        return 1;
    }
    std::printf("PASS: registry state machine\n");
    return 0;
}
