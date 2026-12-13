// SPDX-License-Identifier: GPL-3.0-or-later
// trinity.compat v1 through the real registry: publication, lookup, the
// report a plugin gets, version refusal, conflicts and withdrawal.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "trinity/compat_interface.h"
#include "trinity/registry.h"

namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++failures;
    }
}

fs::path scratch() {
    fs::path dir = fs::temp_directory_path() / "trinity-compat-interface-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_file(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

const TrinityRegistryApi* registry() {
    return static_cast<const TrinityRegistryApi*>(
        trinity_get_interface(TRINITY_REGISTRY_INTERFACE, TRINITY_REGISTRY_VERSION));
}

TrinityCompatRequest request(const char* host_build) {
    TrinityCompatRequest r{};
    r.size = sizeof(TrinityCompatRequest);
    r.version = TRINITY_COMPAT_VERSION;
    r.host_build = host_build;
    r.host_id = "emblemweave";
    r.host_game = "fefw";
    r.source = TRINITY_COMPAT_SOURCE_FOLDER;
    return r;
}

}  // namespace

int main() {
    const TrinityRegistryApi* reg = registry();
    check(reg != nullptr, "the registry answers");
    if (!reg) return 1;

    // ---- publication ----
    const TrinityCompatApi* api = trinity::compat::interface_v1();
    check(api != nullptr, "the provider has a table");
    check(api->size >= TRINITY_COMPAT_API_V1_SIZE, "the table is at least v1");
    check(api->version == TRINITY_COMPAT_VERSION, "the table is version 1");
    check(reg->provide(TRINITY_COMPAT_PROVIDER, TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION, api) ==
              TRINITY_REGISTRY_OK,
          "the provider publishes trinity.compat");

    // ---- lookup ----
    const auto* found = static_cast<const TrinityCompatApi*>(
        reg->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION));
    check(found == api, "a consumer finds the same table");
    check(reg->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION + 1) == nullptr,
          "a newer version is refused");
    check(reg->lookup("trinity.compat.missing", 1) == nullptr, "an unknown name is refused");

    // ---- the report a plugin gets ----
    const fs::path romfs = scratch() / "RomfsMod";
    write_file(romfs / "romfs" / "GameData" / "Item.bin", "abcd");
    TrinityCompatRequest plain = request(nullptr);
    const char* report = found->analyze(&plain, romfs.string().c_str());
    check(report != nullptr, "a RomFS package is analysed");
    if (report) {
        check(std::strstr(report, "\"api_version\": 1") != nullptr, "the report carries the API version");
        check(std::strstr(report, "\"installable\": true") != nullptr, "the report says it is installable");
        const char* status = found->status_of(report);
        check(status && std::strcmp(status, "direct") == 0, "the class is direct");
        check(found->installable(report) == 1, "installable() agrees");
        found->free_report(report);
    }

    // A patch for another build is refused, with both builds named.
    const fs::path patch = scratch() / "OtherBuild";
    std::string ips = "PATCH";
    ips += std::string("\x00\x00\x10\x00", 4);  // offset 0x1000
    ips += std::string("\x00\x01", 2);          // one byte
    ips += 'Z';
    ips += "EEOF";
    write_file(patch / "exefs" / "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips", ips);
    TrinityCompatRequest wrong = request("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    const char* refused = found->analyze(&wrong, patch.string().c_str());
    check(refused != nullptr, "a patch package is analysed");
    if (refused) {
        const char* status = found->status_of(refused);
        check(status && std::strcmp(status, "unsupported") == 0, "a patch for another build is unsupported");
        check(found->installable(refused) == 0, "a patch for another build is not installable");
        check(std::strstr(refused, "AAAAAAAA") != nullptr, "the refusal names the host build");
        found->free_report(refused);
    }

    // ---- refusals and lifetime ----
    check(found->analyze(&plain, nullptr) == nullptr, "no folder, no report");
    check(found->analyze(&plain, "") == nullptr, "an empty folder name gives no report");
    check(found->status_of(nullptr) == nullptr, "no report, no class");
    check(found->status_of("{\"hello\": 1}") == nullptr, "a foreign document has no class");
    check(found->installable("{\"hello\": 1}") == -1, "a foreign document has no answer");
    found->free_report(nullptr);  // must not crash

    // A request from a caller that predates the fields still works.
    TrinityCompatRequest old{};
    old.size = offsetof(TrinityCompatRequest, host_build);
    old.version = 1;
    const char* legacy = found->analyze(&old, romfs.string().c_str());
    check(legacy != nullptr, "a short request is still analysed");
    if (legacy) found->free_report(legacy);

    // ---- conflicts and withdrawal ----
    const TrinityCompatApi other = *api;
    check(reg->provide(TRINITY_COMPAT_PROVIDER, TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION, &other) ==
              TRINITY_REGISTRY_ERR_CONFLICT,
          "a different table for the same name is refused");
    check(reg->withdraw("someone.else", TRINITY_COMPAT_INTERFACE) == TRINITY_REGISTRY_ERR_NAMESPACE,
          "a plugin cannot withdraw the core's interface");
    check(reg->withdraw(TRINITY_COMPAT_PROVIDER, TRINITY_COMPAT_INTERFACE) ==
              TRINITY_REGISTRY_ERR_NAMESPACE,
          "no caller may withdraw the core's interface");
    check(reg->lookup(TRINITY_COMPAT_INTERFACE, TRINITY_COMPAT_VERSION) == found,
          "the refused withdrawal leaves the service in place");

    if (failures == 0) {
        std::printf("compat interface: all checks passed\n");
        return 0;
    }
    std::printf("compat interface: %d check(s) failed\n", failures);
    return 1;
}
