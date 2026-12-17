// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity portable code-mod SDK: export macro and host binding for Linux builds.
//
// A mod keeps its normal `extern "C" __declspec(dllexport) int nxmod_init(...)`
// entry on Windows. On Linux compile with `-fdeclspec -fvisibility=hidden`
// (or include this header and use TRINITY_MOD_EXPORT) so the entry is visible
// in the ELF dynamic symbol table. Call TRINITY_PORTABLE_BIND(api) at the top
// of nxmod_init to connect the Win32 compatibility shim to the host's
// optional nxp.input readers.
#pragma once

#ifdef _WIN32
#define TRINITY_MOD_EXPORT extern "C" __declspec(dllexport)
#else
#define TRINITY_MOD_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif
void trinity_portable_bind(const void* api);
#ifdef __cplusplus
}
#endif

#define TRINITY_PORTABLE_BIND(api) trinity_portable_bind(static_cast<const void*>(api))

// Version of the shim API, for diagnostics and tests.
#define TRINITY_WIN32_COMPAT_VERSION 1
