// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 for asset identity. Small and self-contained: Trinity must not grow a crypto dependency for a hash.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace trinity::modweave::detail {

std::string sha256_hex(const uint8_t* data, size_t size);

}  // namespace trinity::modweave::detail
