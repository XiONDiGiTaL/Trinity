// SPDX-License-Identifier: GPL-3.0-or-later
#include "input_owner.h"

#include <cstring>
#include <utility>

namespace trinity::input {
namespace {

// The installed binding, if any. Guarded because a plugin may call hold from the
// panel thread while the host is shutting down on another thread.
std::mutex g_binding_mu;
InputOwner* g_bound_owner = nullptr;
HostInput g_bound_host{};

InputOwner* bound_owner() {
    std::lock_guard<std::mutex> lock(g_binding_mu);
    return g_bound_owner;
}

HostInput bound_host() {
    std::lock_guard<std::mutex> lock(g_binding_mu);
    return g_bound_host;
}

int input_hold(const char* plugin_id) {
    InputOwner* owner = bound_owner();
    return owner && owner->hold(plugin_id) == HoldResult::granted ? 1 : 0;
}

void input_release(const char* plugin_id) {
    if (InputOwner* owner = bound_owner()) owner->release(plugin_id);
}

void input_mouse_delta(float* dx, float* dy) {
    const HostInput host = bound_host();
    if (!host.mouse_delta) return;
    if (!dx || !dy) return;
    host.mouse_delta(host.ctx, dx, dy);
}

int input_pad(uint32_t* buttons, int16_t axes[6]) {
    const HostInput host = bound_host();
    if (!host.pad || !buttons || !axes) return 0;
    return host.pad(host.ctx, buttons, axes);
}

int input_key_down(uint32_t sdl_scancode) {
    const HostInput host = bound_host();
    if (!host.key_down) return 0;
    return host.key_down(host.ctx, sdl_scancode);
}

}  // namespace

const char* hold_result_text(HoldResult result) {
    switch (result) {
        case HoldResult::granted: return "granted";
        case HoldResult::held_by_other: return "another plugin holds input";
        case HoldResult::invalid_id: return "invalid plugin id";
    }
    return "unknown";
}

bool InputOwner::valid_id(const char* plugin_id) {
    if (!plugin_id || !*plugin_id) return false;
    size_t length = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(plugin_id); *p; ++p) {
        if (++length > kMaxIdLength) return false;
        const bool ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
                        *p == '.' || *p == '_' || *p == '-';
        if (!ok) return false;
    }
    return true;
}

HoldResult InputOwner::hold(const char* plugin_id) {
    if (!valid_id(plugin_id)) {
        std::lock_guard<std::mutex> lock(mu_);
        last_error_ = "nxp.input: hold refused: invalid plugin id";
        return HoldResult::invalid_id;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (owner_.empty()) {
        owner_ = plugin_id;
        last_error_.clear();
        return HoldResult::granted;
    }
    if (owner_ == plugin_id) {
        // Idempotent: a plugin that holds twice still needs one release, so a
        // dropped release cannot capture input for the rest of the process.
        last_error_.clear();
        return HoldResult::granted;
    }
    last_error_ = std::string("nxp.input: hold refused: ") + plugin_id + " asked while " + owner_ + " holds input";
    return HoldResult::held_by_other;
}

void InputOwner::release(const char* plugin_id) {
    if (!valid_id(plugin_id)) return;
    std::lock_guard<std::mutex> lock(mu_);
    // A release by a non-owner does nothing to ownership, but it is an accepted
    // call, so it clears a stale refusal from an earlier hold.
    if (owner_ == plugin_id) owner_.clear();
    last_error_.clear();
}

void InputOwner::release_all() {
    std::lock_guard<std::mutex> lock(mu_);
    owner_.clear();
    last_error_.clear();
}

bool InputOwner::holds(const char* plugin_id) const {
    if (!valid_id(plugin_id)) return false;
    std::lock_guard<std::mutex> lock(mu_);
    return owner_ == plugin_id;
}

bool InputOwner::captured() const {
    std::lock_guard<std::mutex> lock(mu_);
    return !owner_.empty();
}

std::string InputOwner::owner() const {
    std::lock_guard<std::mutex> lock(mu_);
    return owner_;
}

std::string InputOwner::last_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_error_;
}

InputBinding::InputBinding(InputOwner& owner, HostInput host) {
    std::lock_guard<std::mutex> lock(g_binding_mu);
    if (g_bound_owner) return;
    g_bound_owner = &owner;
    g_bound_host = host;
    api_ = {};
    api_.size = sizeof(NxpInputApi);
    api_.version = 1;
    api_.hold = &input_hold;
    api_.release = &input_release;
    api_.mouse_delta = host.mouse_delta ? &input_mouse_delta : nullptr;
    api_.pad = host.pad ? &input_pad : nullptr;
    api_.key_down = host.key_down ? &input_key_down : nullptr;
    installed_ = true;
}

InputBinding::~InputBinding() {
    std::lock_guard<std::mutex> lock(g_binding_mu);
    if (!installed_ || g_bound_owner == nullptr) return;
    g_bound_owner->release_all();
    g_bound_owner = nullptr;
    g_bound_host = {};
}

}  // namespace trinity::input
