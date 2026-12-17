// SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <nxrt/mod_api.h>

#include "carry_weight_logic.h"

#include <cstring>
#include <limits>

namespace {

constexpr char SkillPath[] = "GameData/Skill.bin";
constexpr char SkillSha256[] = "5c71282ebe99239fb965eabf93eb92c8ae3a8dc37ed0600ccb4ea6bb5b6579ee";
constexpr std::size_t GuardSize = 16;
struct CodeGuard {
    std::uint64_t offset;
    const char* sha256;
};
constexpr CodeGuard BuildGuards[]{
    {0x6c89a0, "e341dd872492c9825e172c9d94518ad5471fabf30870d69450bdafcf6fb130d6"},
    {0x6c94a0, "6adddc9b63694871a0000b729db31c30f5402a92d706c2522aa7179e3eb19df3"},
    {0x6e0970, "bdac5dd1256c1d6982efc7baed68c2713b4071821f52cf4eb9f2af9acb52646b"},
    {0x6e0ae4, "1b98b6095aa5ede126b1e7c736312eb86f28e028117b27e030221a3df51f0a62"},
};

const NxModApi* runtime = nullptr;
bool applied = false;

bool MatchesHash(const void* data, ULONG size, const char* expected) {
    UCHAR hash[32]{};
    constexpr char hex[] = "0123456789abcdef";
    auto buffer = const_cast<PUCHAR>(static_cast<const UCHAR*>(data));
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, buffer, size, hash, sizeof(hash)) < 0) {
        return false;
    }
    for (std::size_t i = 0; i < sizeof(hash); ++i) {
        if (hex[hash[i] >> 4] != expected[2 * i] || hex[hash[i] & 15] != expected[2 * i + 1]) {
            return false;
        }
    }
    return true;
}

bool ValidateInterface(const NxModApi* api) {
    return api && api->version >= 3 &&
        api->size >= offsetof(NxModApi, free_mem) + sizeof(api->free_mem) &&
        api->game_id && std::strcmp(api->game_id, "fefw") == 0 &&
        api->log && api->is_mapped && api->is_function && api->edit_file && api->alloc && api->free_mem;
}

bool ValidateRuntime(const NxModApi& api) {
    if (!api.main_base || api.main_base > (std::numeric_limits<std::uint64_t>::max)() - 0x6e1000 ||
        !api.is_function(api.main_base + 0x6c89a0) || !api.is_function(api.main_base + 0x6e0970)) {
        return false;
    }
    for (const auto& guard : BuildGuards) {
        const auto address = api.main_base + guard.offset;
        if (!api.is_mapped(address, GuardSize) ||
            !MatchesHash(reinterpret_cast<const void*>(address), GuardSize, guard.sha256)) {
            return false;
        }
    }
    return true;
}

void UpgradeSkillTable(const NxModFile* file, void*) {
    using namespace carry_weight;
    // The loader registers editors before it maps main. RomFS supplies the table
    // after main is mapped, so the executable guards run before replacement here.
    if (!ValidateRuntime(*runtime)) {
        runtime->log(runtime, 1, "Carry Weight skipped: Update 131072 runtime guards did not match.");
        return;
    }
    if (!file || !file->path || std::strcmp(file->path, SkillPath) != 0 || !file->replace ||
        !file->data || file->size != SkillTableSize ||
        !MatchesHash(file->data, static_cast<ULONG>(file->size), SkillSha256)) {
        runtime->log(runtime, 1, "Carry Weight skipped: Skill.bin differs from the verified stock table.");
        return;
    }

    auto* copy = static_cast<std::uint8_t*>(runtime->alloc(SkillTableSize));
    if (!copy) {
        runtime->log(runtime, 1, "Carry Weight skipped: could not allocate the startup table copy.");
        return;
    }
    std::memcpy(copy, file->data, SkillTableSize);
    if (UpgradeBuild({copy, SkillTableSize})) {
        file->replace(file, copy, SkillTableSize);
        applied = true;
        runtime->log(runtime, 2, "Carry Weight applied: Build +10, Build+ +20 (values and display arguments).");
    }
    runtime->free_mem(copy);
}

} // namespace

extern "C" __declspec(dllexport) int nxmod_early(const NxModApi* api, const char*) {
    if (!ValidateInterface(api)) return 1;
    runtime = api;
    if (!api->edit_file(SkillPath, UpgradeSkillTable, nullptr)) {
        api->log(api, 1, "Carry Weight skipped: could not register Skill.bin startup edit.");
        return 1;
    }
    return 0;
}

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    if (!api || api != runtime) return 1;
    if (!applied) {
        api->log(api, 1, "Carry Weight inactive: the startup table was not replaced.");
        return 1;
    }
    return 0;
}
