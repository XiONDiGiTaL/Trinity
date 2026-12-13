// SPDX-License-Identifier: GPL-3.0-or-later
//
// trinity.registry version 1. The registry lives in exactly one place: this
// translation unit, linked into the loaded Trinity runtime module. Plugins get
// the table through their host adapter or by resolving trinity_get_interface;
// they never copy this storage.

#include "trinity/registry.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "nxp/nxp.h"
#include "registry_internal.h"

namespace {

constexpr uint32_t kMaxEntries = 4096;
constexpr size_t kMaxRejections = 32;
constexpr size_t kMaxSegment = 63;

// The module's own identity. It is the one provider allowed inside the
// reserved `trinity` namespace, where the core publishes its services beside
// trinity.registry. Every other provider stays out.
constexpr const char* kCoreProvider = "trinity.core";
constexpr const char* kCoreNamespace = "trinity";

const char* const kReservedFirstSegments[] = {
    "trinity", "nxp", "emblemweave", "ew", "fefw-recomp", "fefw",
    "obeliskchamber", "obelisk-chamber", "oc", "core", "hub", "ui",
    "settings", "files", "frame", "diagnostics", "compat", "prefixes",
};

struct Entry {
    // Point at process-lifetime strings in State::stable_strings. Keeping the
    // strings in a deque means list pointers survive withdrawal and rehashing;
    // map keys and entry names are never exposed directly.
    const std::string* provider = nullptr;
    const std::string* name = nullptr;
    uint32_t version = 0;
    const void* table = nullptr;
};

struct Rejection {
    std::string provider;
    std::string name;
    int code = 0;
    uint32_t generation = 0;
};

struct State {
    std::mutex mu;
    std::deque<std::string> stable_strings;
    std::map<std::string, Entry, std::less<>> entries;
    std::deque<Rejection> rejections;
    uint32_t generation = 0;
};

State& state() {
    static State s;
    return s;
}

std::atomic<const NxpHostApi*> g_host{nullptr};

bool starts_with(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

bool valid_segment(std::string_view segment) {
    if (segment.empty() || segment.size() > kMaxSegment) return false;
    const unsigned char first = static_cast<unsigned char>(segment.front());
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) return false;
    for (const unsigned char c : segment) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

bool canonical_name(std::string_view value) {
    if (value.empty() || value.size() > TRINITY_REGISTRY_MAX_NAME) return false;
    size_t at = 0;
    while (at <= value.size()) {
        const size_t dot = value.find('.', at);
        const std::string_view segment =
            value.substr(at, dot == std::string_view::npos ? std::string_view::npos : dot - at);
        if (!valid_segment(segment)) return false;
        if (dot == std::string_view::npos) break;
        at = dot + 1;
        if (at == value.size()) return false;
    }
    return value.find('.') != std::string_view::npos;
}

bool reserved_first_segment(std::string_view value) {
    const size_t dot = value.find('.');
    const std::string_view first = value.substr(0, dot);
    for (const char* reserved : kReservedFirstSegments) {
        if (first == reserved) return true;
    }
    return false;
}

int provider_error(const char* provider) {
    if (!provider) return TRINITY_REGISTRY_ERR_ARGUMENT;
    const std::string_view value(provider);
    if (value.empty() || value.size() > TRINITY_REGISTRY_MAX_PROVIDER) return TRINITY_REGISTRY_ERR_NAME;
    const size_t dot = value.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == value.size()) return TRINITY_REGISTRY_ERR_NAME;
    if (value.find('.', dot + 1) != std::string_view::npos) return TRINITY_REGISTRY_ERR_NAME;
    if (!valid_segment(value.substr(0, dot)) || !valid_segment(value.substr(dot + 1))) {
        return TRINITY_REGISTRY_ERR_NAME;
    }
    if (reserved_first_segment(value) && value != std::string_view(kCoreProvider)) {
        return TRINITY_REGISTRY_ERR_NAMESPACE;
    }
    return TRINITY_REGISTRY_OK;
}

int provider_name_error(const char* provider, const char* name) {
    const int provider_rc = provider_error(provider);
    if (provider_rc != TRINITY_REGISTRY_OK) return provider_rc;
    if (!name) return TRINITY_REGISTRY_ERR_ARGUMENT;

    const std::string_view provider_value(provider);
    const std::string_view name_value(name);
    if (name_value.size() > TRINITY_REGISTRY_MAX_NAME || !canonical_name(name_value)) {
        return TRINITY_REGISTRY_ERR_NAME;
    }
    if (name_value.size() == provider_value.size()) return TRINITY_REGISTRY_ERR_NAME;
    // The core owns the whole `trinity` namespace, so its names start with
    // `trinity.` rather than with its provider string. Every other provider
    // must start its names with the exact provider string.
    const bool core = provider_value == kCoreProvider;
    const std::string_view prefix = core ? std::string_view(kCoreNamespace) : provider_value;
    if (!starts_with(name_value, prefix) || name_value[prefix.size()] != '.') {
        return TRINITY_REGISTRY_ERR_NAMESPACE;
    }
    const std::string_view local = name_value.substr(prefix.size() + 1);
    if (local.empty()) return TRINITY_REGISTRY_ERR_NAME;
    return TRINITY_REGISTRY_OK;
}

void log_line(int level, const char* text) {
    const NxpHostApi* host = g_host.load(std::memory_order_acquire);
    if (!host || !host->log || !text) return;
    try {
        host->log(host, level, text);
    } catch (...) {
        // A host log callback is outside the registry. Never let it escape a
        // C ABI call or poison registry state.
    }
}

void log_format(int level, const char* format, ...) {
    char buffer[768];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    buffer[sizeof(buffer) - 1] = '\0';
    log_line(level, buffer);
}

const char* result_text_impl(int code) {
    switch (code) {
        case TRINITY_REGISTRY_OK: return "success";
        case TRINITY_REGISTRY_ERR_ARGUMENT: return "invalid argument or null interface table";
        case TRINITY_REGISTRY_ERR_NAME: return "invalid canonical provider or interface name";
        case TRINITY_REGISTRY_ERR_VERSION: return "invalid or incompatible interface version";
        case TRINITY_REGISTRY_ERR_NAMESPACE:
            return "namespace is reserved, protected, or outside the provider's namespace";
        case TRINITY_REGISTRY_ERR_CONFLICT: return "interface name is already registered";
        case TRINITY_REGISTRY_ERR_NOT_FOUND: return "interface is not registered";
        case TRINITY_REGISTRY_ERR_NOT_OWNER: return "only the registering provider may withdraw this interface";
        case TRINITY_REGISTRY_ERR_NO_MEMORY: return "registry storage is exhausted";
        default: return "unknown registry result";
    }
}

bool record_rejection_locked(State& s, const std::string& provider, const std::string& name, int code) {
    if (!s.rejections.empty() && s.rejections.back().provider == provider &&
        s.rejections.back().name == name && s.rejections.back().code == code) {
        return false;
    }
    try {
        if (s.rejections.size() >= kMaxRejections) s.rejections.pop_front();
        s.rejections.push_back(Rejection{provider, name, code, s.generation});
        return true;
    } catch (...) {
        return false;
    }
}

int reject_attempt(const char* provider, const char* name, int code) {
    try {
        std::string p(provider ? provider : "");
        std::string n(name ? name : "");
        bool fresh = false;
        {
            State& s = state();
            std::lock_guard<std::mutex> lock(s.mu);
            fresh = record_rejection_locked(s, p, n, code);
        }
        if (fresh) {
            log_format(NXP_LOG_WARN, "registry rejected %s / %s: %s", p.c_str(), n.c_str(),
                       result_text_impl(code));
        }
    } catch (...) {
        // The rejection itself is best-effort; preserve the original code.
    }
    return code;
}

extern "C" {

int registry_provide(const char* provider, const char* name, uint32_t version, const void* table) {
    if (!provider || !name || !table) return reject_attempt(provider, name, TRINITY_REGISTRY_ERR_ARGUMENT);
    if (version == 0) return reject_attempt(provider, name, TRINITY_REGISTRY_ERR_VERSION);
    const int name_rc = provider_name_error(provider, name);
    if (name_rc != TRINITY_REGISTRY_OK) return reject_attempt(provider, name, name_rc);

    bool conflict = false;
    bool capacity = false;
    bool log_rejection = false;
    try {
        const std::string provider_copy(provider);
        const std::string name_copy(name);
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        const auto it = s.entries.find(name_copy);
        if (it != s.entries.end()) {
            if (*it->second.provider == provider_copy && it->second.version == version &&
                it->second.table == table) {
                return TRINITY_REGISTRY_OK;  // identical idempotent registration
            }
            conflict = true;
            log_rejection =
                record_rejection_locked(s, provider_copy, name_copy, TRINITY_REGISTRY_ERR_CONFLICT);
        } else if (s.entries.size() >= kMaxEntries) {
            capacity = true;
            log_rejection =
                record_rejection_locked(s, provider_copy, name_copy, TRINITY_REGISTRY_ERR_NO_MEMORY);
        } else {
            // Push the stable copies before publishing the map entry. Deque
            // insertion does not invalidate references to earlier strings.
            s.stable_strings.push_back(provider_copy);
            const std::string* stable_provider = &s.stable_strings.back();
            s.stable_strings.push_back(name_copy);
            const std::string* stable_name = &s.stable_strings.back();
            s.entries.emplace(name_copy, Entry{stable_provider, stable_name, version, table});
            if (s.generation != UINT32_MAX) ++s.generation;
        }
    } catch (...) {
        return TRINITY_REGISTRY_ERR_NO_MEMORY;
    }

    if (conflict || capacity) {
        if (log_rejection) {
            log_format(NXP_LOG_WARN, "registry rejected %s / %s: %s", provider, name,
                       result_text_impl(conflict ? TRINITY_REGISTRY_ERR_CONFLICT
                                                 : TRINITY_REGISTRY_ERR_NO_MEMORY));
        }
        return conflict ? TRINITY_REGISTRY_ERR_CONFLICT : TRINITY_REGISTRY_ERR_NO_MEMORY;
    }
    log_format(NXP_LOG_INFO, "registry published %s v%u (%s)", name, static_cast<unsigned>(version),
               provider);
    return TRINITY_REGISTRY_OK;
}

const void* registry_lookup(const char* name, uint32_t min_version) {
    if (!name || !canonical_name(name)) return nullptr;
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        const auto it = s.entries.find(std::string_view(name));
        if (it == s.entries.end()) return nullptr;
        if (min_version != 0 && it->second.version < min_version) return nullptr;
        return it->second.table;
    } catch (...) {
        return nullptr;
    }
}

int registry_withdraw(const char* provider, const char* name) {
    if (!provider || !name) return TRINITY_REGISTRY_ERR_ARGUMENT;
    const int name_rc = provider_error(provider);
    if (name_rc != TRINITY_REGISTRY_OK) return name_rc;
    if (!canonical_name(name)) return TRINITY_REGISTRY_ERR_NAME;
    // The core's services live as long as the module, and the registry cannot
    // tell one caller from another, so no caller may withdraw them.
    if (std::string_view(provider) == kCoreProvider) return TRINITY_REGISTRY_ERR_NAMESPACE;

    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        const auto it = s.entries.find(std::string_view(name));
        if (it == s.entries.end()) return TRINITY_REGISTRY_ERR_NOT_FOUND;
        if (*it->second.provider == kCoreProvider) return TRINITY_REGISTRY_ERR_NAMESPACE;
        if (*it->second.provider != provider) return TRINITY_REGISTRY_ERR_NOT_OWNER;
        s.entries.erase(it);
        if (s.generation != UINT32_MAX) ++s.generation;
    } catch (...) {
        return TRINITY_REGISTRY_ERR_NO_MEMORY;
    }

    log_format(NXP_LOG_INFO, "registry withdrew %s (%s)", name, provider);
    return TRINITY_REGISTRY_OK;
}

uint32_t registry_list(TrinityRegistryEntry* out, uint32_t cap, uint32_t entry_size) {
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        const uint32_t total = static_cast<uint32_t>(std::min<size_t>(s.entries.size(), UINT32_MAX));
        if (!out || cap == 0 || entry_size < TRINITY_REGISTRY_ENTRY_V1_SIZE) return total;

        uint32_t written = 0;
        for (const auto& item : s.entries) {
            const Entry& entry = item.second;
            if (written >= cap) break;
            TrinityRegistryEntry value{};
            value.size = static_cast<uint32_t>(TRINITY_REGISTRY_ENTRY_V1_SIZE);
            value.version = 1;
            value.provider = entry.provider->c_str();
            value.name = entry.name->c_str();
            value.interface_version = entry.version;
            value.table = entry.table;
            std::memcpy(reinterpret_cast<unsigned char*>(out) + static_cast<size_t>(written) * entry_size,
                        &value, sizeof(value));
            ++written;
        }
        return total;
    } catch (...) {
        return 0;
    }
}

uint32_t registry_generation(void) {
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        return s.generation;
    } catch (...) {
        return 0;
    }
}

const char* registry_result_text(int code) {
    return result_text_impl(code);
}

int registry_check_name(const char* provider, const char* name) {
    return provider_name_error(provider, name);
}

int registry_withdraw_provider(const char* provider) {
    if (!provider) return TRINITY_REGISTRY_ERR_ARGUMENT;
    const int provider_rc = provider_error(provider);
    if (provider_rc != TRINITY_REGISTRY_OK) return provider_rc;
    if (std::string_view(provider) == kCoreProvider) return TRINITY_REGISTRY_ERR_NAMESPACE;

    size_t removed = 0;
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        for (auto it = s.entries.begin(); it != s.entries.end();) {
            if (*it->second.provider != provider) {
                ++it;
                continue;
            }
            it = s.entries.erase(it);
            ++removed;
        }
        if (removed && s.generation != UINT32_MAX) ++s.generation;
    } catch (...) {
        return TRINITY_REGISTRY_ERR_NO_MEMORY;
    }
    if (removed) log_format(NXP_LOG_INFO, "registry withdrew %zu interface(s) from %s", removed, provider);
    return TRINITY_REGISTRY_OK;
}

}  // extern "C"

const TrinityRegistryApi kApi = {
    sizeof(TrinityRegistryApi),
    TRINITY_REGISTRY_VERSION,
    &registry_provide,
    &registry_lookup,
    &registry_withdraw,
    &registry_list,
    &registry_generation,
    &registry_result_text,
    &registry_check_name,
    &registry_withdraw_provider,
};

}  // namespace

namespace trinity_registry {

void bind_host(const NxpHostApi* host) {
    const NxpHostApi* previous = g_host.exchange(host, std::memory_order_acq_rel);
    if (previous == host || !host) return;
    uint32_t count = 0;
    uint32_t generation = 0;
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        count = static_cast<uint32_t>(std::min<size_t>(s.entries.size(), UINT32_MAX));
        generation = s.generation;
    } catch (...) {
        return;
    }
    log_format(NXP_LOG_INFO, "registry online: generation %u, %u registered interface(s)",
               static_cast<unsigned>(generation), static_cast<unsigned>(count));
}

Snapshot snapshot() {
    Snapshot out;
    try {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mu);
        out.generation = s.generation;
        out.entries.reserve(s.entries.size());
        for (const auto& item : s.entries) {
            const Entry& entry = item.second;
            out.entries.push_back(EntryView{*entry.provider, *entry.name, entry.version});
        }
        out.rejections.reserve(s.rejections.size());
        for (const Rejection& rejection : s.rejections) {
            out.rejections.push_back(
                RejectionView{rejection.provider, rejection.name, rejection.code, rejection.generation});
        }
    } catch (...) {
        // The panel can show a partial view. Never throw through the UI path.
    }
    return out;
}

}  // namespace trinity_registry

extern "C" const void* trinity_get_interface(const char* name, uint32_t version) {
    if (!name || std::strcmp(name, TRINITY_REGISTRY_INTERFACE) != 0) return nullptr;
    if (version != 0 && version > TRINITY_REGISTRY_VERSION) return nullptr;
    return &kApi;
}
