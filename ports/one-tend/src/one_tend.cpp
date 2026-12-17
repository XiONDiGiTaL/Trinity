/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <nxrt/mod_api.h>

namespace {

constexpr uint64_t StableScript = 0x22abb98;
constexpr uint64_t TendCommand = StableScript + 0x480;
constexpr uint64_t TendFunctionSlot = TendCommand + 0x10;
constexpr uint64_t StableScriptGuard = 0x22ac658;
constexpr uint64_t VanillaTend = 0x1989a00;
constexpr uint64_t WriteBond = 0x93da00;
constexpr uint64_t StoreRideInPool = 0x9482f0;
constexpr uint64_t RideManager = 0x216afc8;
constexpr uint64_t StableArguments = 0xb8;
constexpr uint64_t SelectedUnit = 0x08;
constexpr uint64_t PoolIndex = 0x10;
constexpr uint64_t SelectedRide = 0x18;
constexpr uint64_t LastTendGain = 0x68;
constexpr uint64_t UnitPersonKey = 0x188;
constexpr uint64_t MountBondThresholds = 0x2219a38;
constexpr uint32_t BondPointsMask = 0x0fff;
constexpr uint64_t MaxBondLevel = 5;
constexpr unsigned MaxTreeDepth = 16; // A UnitRide holds at most five unit bonds.

template <typename T>
bool read_guest(const NxModApi& api, uint64_t address, T& value) {
    if (!api.is_mapped(address, sizeof(value))) {
        return false;
    }
    __builtin_memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return true;
}

bool get_bond_points(const NxModApi& api, uint64_t ride, uint64_t unit_key,
                     uint32_t& points) {
    uint64_t person;
    uint8_t unit_id;
    const uint64_t sentinel = ride + 0x18;
    uint64_t node;

    if (!read_guest(api, unit_key, person) || !person ||
        !read_guest(api, person + 0x30, unit_id) ||
        !read_guest(api, sentinel, node)) {
        return false;
    }

    for (unsigned depth = 0; node && node != sentinel; ++depth) {
        uint8_t node_id;
        if (depth == MaxTreeDepth || !read_guest(api, node + 0x1a, node_id)) {
            return false;
        }
        if (node_id == unit_id) {
            uint16_t packed_points;
            if (!read_guest(api, node + 0x1c, packed_points)) {
                return false;
            }
            points = packed_points & BondPointsMask;
            return true;
        }
        if (!read_guest(api, node + (node_id < unit_id ? 8 : 0), node)) {
            return false;
        }
    }

    points = 0;
    return true;
}

bool get_maximum(const NxModApi& api, uint32_t& maximum) {
    const uint64_t thresholds = api.main_base + MountBondThresholds;
    uint64_t begin;
    uint64_t end;
    if (!read_guest(api, thresholds, begin) ||
        !read_guest(api, thresholds + sizeof(begin), end) ||
        !begin || end <= begin || (end - begin) % sizeof(uint32_t) != 0) {
        return false;
    }

    const uint64_t count = (end - begin) / sizeof(uint32_t);
    const uint64_t top = count < MaxBondLevel ? count : MaxBondLevel;
    return read_guest(api, begin + (top - 1) * sizeof(maximum), maximum) &&
        maximum > 0 && maximum <= BondPointsMask;
}

struct TendMod {
    const NxModApi* api;
    uint64_t function;
    bool slot_resolved;
};

TendMod mod{};

void tend_to_maximum(Ctx* context, void* user) {
    const auto& api = *static_cast<const NxModApi*>(user);
    const uint64_t scene = context->x[0];
    const uint64_t args = scene + StableArguments;
    const uint64_t ride = args + SelectedRide;
    const uint64_t result = args + LastTendGain;

    uint64_t unit;
    uint64_t pool_owner;
    uint64_t pool;
    int32_t pool_index;
    uint32_t maximum;
    uint32_t before;
    const bool can_adjust =
        get_maximum(api, maximum) &&
        read_guest(api, args + SelectedUnit, unit) && unit &&
        read_guest(api, args + PoolIndex, pool_index) && pool_index >= 0 &&
        read_guest(api, api.main_base + RideManager, pool_owner) && pool_owner &&
        read_guest(api, pool_owner, pool_owner) && pool_owner &&
        read_guest(api, pool_owner + 8, pool) && pool &&
        api.is_mapped(result, sizeof(int32_t)) &&
        get_bond_points(api, ride, unit + UnitPersonKey, before);

    // Let the original command consume the food, update the bond and record the gain.
    context->x[0] = api.call_guest(context, api.main_base + VanillaTend, &scene, 1);
    int32_t vanilla_gain;
    uint32_t after;
    if (!can_adjust ||
        !read_guest(api, result, vanilla_gain) || vanilla_gain <= 0 ||
        !get_bond_points(api, ride, unit + UnitPersonKey, after)) {
        return;
    }

    const uint32_t target = before < maximum ? maximum : before;
    if (after != target) {
        const int32_t adjustment = static_cast<int32_t>(target) - static_cast<int32_t>(after);
        // The native writer reads the PersonData pointer from the first word of its key.
        const uint64_t bond_args[] = {ride, unit + UnitPersonKey, static_cast<uint32_t>(adjustment)};
        const auto written = static_cast<int32_t>(
            api.call_guest(context, api.main_base + WriteBond, bond_args, 3));
        if (written != adjustment) {
            return;
        }

        const uint64_t pool_args[] = {pool, static_cast<uint32_t>(pool_index), ride};
        api.call_guest(context, api.main_base + StoreRideInPool, pool_args, 3);
    }

    // The result screen reads the total gain from the Stable scene's arguments.
    const int32_t total_gain = static_cast<int32_t>(target - before);
    __builtin_memcpy(reinterpret_cast<void*>(result), &total_gain, sizeof(total_gain));
}

void install_tend_command(Ctx*, void* user) {
    auto& state = *static_cast<TendMod*>(user);
    if (state.slot_resolved) {
        return;
    }

    const auto& api = *state.api;
    const uint64_t slot = api.main_base + TendFunctionSlot;
    uint8_t guard;
    uint8_t opcode;
    uint64_t current;
    // The game's lazy initializer fills this command table when the Stable first opens.
    if (!read_guest(api, api.main_base + StableScriptGuard, guard) || !(guard & 1) ||
        !read_guest(api, api.main_base + TendCommand, opcode) || opcode != 0x0d ||
        !read_guest(api, slot, current) || !current) {
        return;
    }

    state.slot_resolved = true;
    if (current != api.main_base + VanillaTend || !api.make_writable(slot, sizeof(current))) {
        api.log(&api, 1, "One Tend found an unexpected Stable callback.");
        return;
    }

    __builtin_memcpy(reinterpret_cast<void*>(slot), &state.function, sizeof(state.function));
    api.log(&api, 2, "One Tend attached to the Stable command.");
}

} // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* api, const char*) {
    if (!api || api->version < 2 ||
        api->size < offsetof(NxModApi, make_writable) + sizeof(api->make_writable)) {
        return 1;
    }

    uint64_t signature;
    if (!read_guest(*api, api->main_base + VanillaTend, signature) ||
        signature != 0x17fffbef9102e000ULL ||
        !api->is_function(api->main_base + VanillaTend) ||
        !api->is_function(api->main_base + WriteBond) ||
        !api->is_function(api->main_base + StoreRideInPool)) {
        api->log(api, 1, "One Tend expects the Fortune's Weave 1.1.0 Stable routine.");
        return 1;
    }

    mod.api = api;
    mod.function = api->make_function(tend_to_maximum, const_cast<NxModApi*>(api));
    if (!mod.function) {
        return 1;
    }

    install_tend_command(nullptr, &mod);
    api->on_frame(install_tend_command, &mod);
    api->log(api, 2, "One Tend Max Mount Affinity loaded.");
    return 0;
}
