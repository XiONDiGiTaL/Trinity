/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Discovery helper for the loaded Trinity runtime module. It never loads a
 * module: if Trinity.dll / libTrinity.so is not already in the process, the
 * result is NULL. This is intentionally separate from the registry service so
 * that linking the client into a plugin can never create a second registry.
 */
#ifndef TRINITY_REGISTRY_CLIENT_H
#define TRINITY_REGISTRY_CLIENT_H

#include "trinity/registry.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the validated registry API exposed by the already-loaded Trinity
 * module, or NULL. version is 0 (any compatible version) or 1. */
const TrinityRegistryApi* trinity_client_registry(uint32_t version);

/* 1 when the already-loaded module exposes a compatible registry. */
int trinity_client_available(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TRINITY_REGISTRY_CLIENT_H */
