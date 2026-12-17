// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal BCrypt SHA-256 shim for portable code mods (Trinity POSIX layer).
#pragma once
#include <cstdint>

using NTSTATUS = std::int32_t;
using BCRYPT_ALG_HANDLE = void*;
typedef unsigned char UCHAR;
typedef UCHAR* PUCHAR;
typedef std::uint32_t ULONG;

#define BCRYPT_SHA256_ALG_HANDLE (reinterpret_cast<BCRYPT_ALG_HANDLE>(static_cast<std::intptr_t>(1)))
#define BCRYPT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0

#ifdef __cplusplus
extern "C" {
#endif
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE algorithm, PUCHAR secret, ULONG secret_size,
                    PUCHAR input, ULONG input_size, PUCHAR output, ULONG output_size);
#ifdef __cplusplus
}
#endif
