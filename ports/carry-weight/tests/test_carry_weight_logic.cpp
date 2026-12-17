// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/carry_weight_logic.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace carry_weight;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int main(int argc, char** argv) {
    std::vector<std::uint8_t> stock(SkillTableSize, 0xba);
    for (const auto& ref : References) {
        for (unsigned i = 0; i < 8; ++i) {
            stock[ref.field + i] = static_cast<std::uint8_t>(ref.stock >> (8 * i));
        }
    }
    auto edited = stock;
    Check(UpgradeBuild(edited), "Stock fields must be accepted");
    for (const auto& ref : References) {
        Check(ReadRef(edited, ref.field) == ref.replacement, "Replacement reference is wrong");
    }
    for (std::size_t i = 0; i < stock.size(); ++i) {
        if (stock[i] == edited[i]) continue;
        Check(std::ranges::any_of(References, [i](const auto& ref) {
            return i >= ref.field && i < ref.field + 8;
        }), "An unrelated byte changed");
    }
    auto repeated = edited;
    Check(!UpgradeBuild(repeated) && repeated == edited, "Repeated edits should have no effect");
    Check(!UpgradeBuild(std::span(edited).first(edited.size() - 1)), "Truncated input should be rejected");
    for (const auto& ref : References) {
        auto conflicting = stock;
        conflicting[ref.field] ^= 1;
        auto prior = conflicting;
        Check(!UpgradeBuild(conflicting) && conflicting == prior, "Conflict must reject the entire edit");
    }
    std::cout << "PASS: four references, unrelated bytes, repeated edit, short buffer, and all field conflicts\n";
    if (argc == 2) {
        std::ifstream input(argv[1], std::ios::binary);
        Check(static_cast<bool>(input), "Could not open stock Skill.bin");
        const std::vector<std::uint8_t> original{std::istreambuf_iterator<char>(input), {}};
        auto table = original;
        Check(UpgradeBuild(table), "Real stock table was rejected");
        for (std::size_t i = 0; i < References.size(); i += 2) {
            const auto text = ReadRef(table, References[i].field) + 32;
            const auto label = ReadRef(table, static_cast<std::size_t>(text)) + 32;
            const int expected = i == 0 ? 10 : 20;
            Check(table[label] == '+' && table[label + 1] == '0' + expected / 10 &&
                  table[label + 2] == '0' && table[label + 3] == 0, "In-game display argument is wrong");
            const auto value = ReadRef(table, References[i + 1].field) + 32;
            Check(ReadRef(table, static_cast<std::size_t>(value)) == static_cast<unsigned>(expected),
                  "In-game numeric effect is wrong");
        }
        std::cout << "PASS: stock Update 131072 numeric effects and display arguments\n";
    }
}
