// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace carry_weight {

inline constexpr std::size_t SkillTableSize = 2998699;

struct Reference {
    std::size_t field;
    std::uint64_t stock;
    std::uint64_t replacement;
};

// Serialized references are relative to the table's 32-byte header.
// All four destinations already exist in the unmodified table.
inline constexpr std::array References{
    Reference{0xd5910, 0x278a68, 0x278a38}, // Build's display argument: +10
    Reference{0xd59d8, 0x278200, 0x278a30}, // Build's effect value: 10
    Reference{0xd5c98, 0x278a38, 0x278a00}, // Build+'s display argument: +20
    Reference{0xd5d60, 0x278a30, 0x2790c0}, // Build+'s effect value: 20
};

inline std::uint64_t ReadRef(std::span<const std::uint8_t> bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8 * i);
    }
    return value;
}

// Validate every source field before writing any destination.
inline bool UpgradeBuild(std::span<std::uint8_t> bytes) {
    if (bytes.size() != SkillTableSize) return false;
    for (const auto& ref : References) {
        if (ReadRef(bytes, ref.field) != ref.stock) return false;
    }
    for (const auto& ref : References) {
        for (unsigned i = 0; i < 8; ++i) {
            bytes[ref.field + i] = static_cast<std::uint8_t>(ref.replacement >> (8 * i));
        }
    }
    return true;
}

} // namespace carry_weight
