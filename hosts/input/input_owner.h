// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side ownership of player input for the optional nxp.input interface.
//
// A host keeps routing input; this class only answers "may the game see input
// right now, and on whose behalf". The host's input path asks captured() before
// it delivers an event to the game, which is the same gate the existing hosts
// already use for their own menu (EmblemWeave and ObeliskChamber both go
// through an overlay that consumes events while it is visible, and fefw-recomp's
// play layer checks overlay_visible before publishing engine input). No SDL
// event filter is involved, so the rule is identical on Windows and Linux.
//
// The compatibility adapter (hosts/compat) deliberately does not expose
// nxp.input: NxModApi has no input routing to gate, and pretending a hold
// worked would leave the game reading input the plugin believes it owns.
#pragma once

#include <mutex>
#include <string>

#include "nxp/nxp.h"

namespace trinity::input {

enum class HoldResult {
    granted = 0,     // the caller owns input now (or already did)
    held_by_other,   // another plugin owns it
    invalid_id,      // null, empty, too long, or not [A-Za-z0-9._-]
};

const char* hold_result_text(HoldResult result);

// One instance per process. Thread-safe: hold, release and captured may be
// called from the loader, the game main thread and the panel thread.
class InputOwner {
public:
    // Reverse-DNS plugin ids are short; the limit keeps the ABI's validation and
    // the diagnostic string bounded.
    static constexpr size_t kMaxIdLength = 96;

    // True when plugin_id is a usable id: 1..kMaxIdLength bytes of
    // [A-Za-z0-9._-].
    static bool valid_id(const char* plugin_id);

    // Grants input to plugin_id unless another plugin owns it. A repeated hold
    // by the current owner is granted and does not need a matching release.
    HoldResult hold(const char* plugin_id);

    // Releases input when plugin_id is the owner. Does nothing otherwise, so a
    // plugin can never release another plugin's hold.
    void release(const char* plugin_id);

    // Host shutdown, device reset or recovery: drops any hold. The host must
    // call this even when the owning plugin never released.
    void release_all();

    bool holds(const char* plugin_id) const;
    bool captured() const;

    // The id of the plugin that owns input, or an empty string.
    std::string owner() const;

    // The last refusal or invalid id, for the host log. Empty when the last
    // call was accepted.
    std::string last_error() const;

private:
    mutable std::mutex mu_;
    std::string owner_;
    std::string last_error_;
};

// The optional input capabilities the host can serve. Leave a member null when
// the host cannot answer it; the published nxp.input table then omits that
// pointer instead of returning a fabricated value.
struct HostInput {
    void (*mouse_delta)(void* ctx, float* dx, float* dy) = nullptr;
    int (*pad)(void* ctx, uint32_t* buttons, int16_t axes[6]) = nullptr;
    int (*key_down)(void* ctx, uint32_t sdl_scancode) = nullptr;
    void* ctx = nullptr;
};

// Binds an owner to the process-wide nxp.input table. The ABI functions carry no
// context pointer, so a host installs exactly one binding for its process
// lifetime and clears it on shutdown. Constructing a second binding while one is
// installed is refused (installed() stays false) rather than silently replacing
// the first.
class InputBinding {
public:
    InputBinding(InputOwner& owner, HostInput host = {});
    ~InputBinding();

    InputBinding(const InputBinding&) = delete;
    InputBinding& operator=(const InputBinding&) = delete;

    bool installed() const { return installed_; }
    // The table to hand to nxp_host_has / get_interface. Valid until the binding
    // is destroyed.
    const NxpInputApi& api() const { return api_; }

private:
    bool installed_ = false;
    NxpInputApi api_{};
};

}  // namespace trinity::input
