/* SPDX-License-Identifier: GPL-3.0-or-later
 * Internal registry diagnostics. This is not a public ABI.
 */
#ifndef TRINITY_REGISTRY_INTERNAL_H
#define TRINITY_REGISTRY_INTERNAL_H

#include <cstdint>
#include <string>
#include <vector>

struct NxpHostApi;

namespace trinity_registry {

struct EntryView {
    std::string provider;
    std::string name;
    uint32_t version = 0;
};

struct RejectionView {
    std::string provider;
    std::string name;
    int code = 0;
    uint32_t generation = 0;
};

struct Snapshot {
    uint32_t generation = 0;
    std::vector<EntryView> entries;
    std::vector<RejectionView> rejections;
};

/* Binds the host log used by the registry. Safe to call more than once; the
 * latest host table wins. Called from Trinity's NXP early/init paths. */
void bind_host(const NxpHostApi* host);

/* Copies a bounded view for the panel. Safe from the panel thread; does not
 * hold the registry lock while returning. */
Snapshot snapshot();

}  // namespace trinity_registry

#endif /* TRINITY_REGISTRY_INTERNAL_H */
