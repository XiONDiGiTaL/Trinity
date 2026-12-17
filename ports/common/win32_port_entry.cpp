// SPDX-License-Identifier: GPL-3.0-or-later
// Shared entry adapter for mods that use the Trinity Win32 compatibility shim.
// The upstream source is compiled with -Dnxmod_init=trinity_upstream_nxmod_init;
// this wrapper binds the shim to the host's NxModApi and calls it unchanged.
#include <nxrt/mod_api.h>

#include "trinity/portable_mod.h"

extern "C" int trinity_upstream_nxmod_init(const NxModApi* api, const char* mod_dir);
#ifdef TRINITY_PORT_EARLY
extern "C" int trinity_upstream_nxmod_early(const NxModApi* api, const char* mod_dir);
#endif

TRINITY_MOD_EXPORT int nxmod_init(const NxModApi* api, const char* mod_dir) {
    TRINITY_PORTABLE_BIND(api);
    return trinity_upstream_nxmod_init(api, mod_dir);
}

#ifdef TRINITY_PORT_EARLY
TRINITY_MOD_EXPORT int nxmod_early(const NxModApi* api, const char* mod_dir) {
    TRINITY_PORTABLE_BIND(api);
    return trinity_upstream_nxmod_early(api, mod_dir);
}
#endif
