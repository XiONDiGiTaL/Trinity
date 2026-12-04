// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side tests for nxp.input ownership (hosts/input/input_owner.cpp). No
// plugin and no game: the owner is the whole rule a host applies before it stops
// routing input to the game.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "input_owner.h"

using namespace trinity::input;

namespace {

int g_failures = 0;

void expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++g_failures;
}

void mouse_delta(void*, float* dx, float* dy) {
    *dx = 1.5f;
    *dy = -2.0f;
}

int pad(void*, uint32_t* buttons, int16_t axes[6]) {
    *buttons = 0x0001u;
    axes[0] = 100;
    return 1;
}

int key_down(void*, uint32_t scancode) { return scancode == 4 ? 1 : 0; }

void test_ids() {
    expect(InputOwner::valid_id("org.xion.trinity.core"), "a reverse-DNS id is valid");
    expect(InputOwner::valid_id("a"), "a one-character id is valid");
    expect(!InputOwner::valid_id(nullptr), "a null id is invalid");
    expect(!InputOwner::valid_id(""), "an empty id is invalid");
    expect(!InputOwner::valid_id("has space"), "a space is invalid");
    expect(!InputOwner::valid_id("a/b"), "a separator is invalid");
    expect(!InputOwner::valid_id("a\nb"), "a newline is invalid");
    const std::string long_id(InputOwner::kMaxIdLength + 1, 'a');
    expect(!InputOwner::valid_id(long_id.c_str()), "an over-long id is invalid");
    const std::string at_limit(InputOwner::kMaxIdLength, 'a');
    expect(InputOwner::valid_id(at_limit.c_str()), "an id at the limit is valid");
}

void test_exclusive_ownership() {
    InputOwner owner;
    expect(!owner.captured(), "no plugin holds input at start");
    expect(owner.hold("mod.one") == HoldResult::granted, "the first plugin is granted input");
    expect(owner.captured(), "the host gate is closed after a grant");
    expect(owner.holds("mod.one"), "the owner is recorded");

    expect(owner.hold("mod.two") == HoldResult::held_by_other, "a second plugin is refused");
    expect(owner.owner() == "mod.one", "a refused hold does not take ownership");
    expect(owner.last_error().find("mod.two") != std::string::npos, "the refusal names the caller");
    expect(owner.last_error().find("mod.one") != std::string::npos, "the refusal names the owner");

    owner.release("mod.two");
    expect(owner.holds("mod.one"), "a non-owner cannot release another plugin's hold");
    expect(owner.last_error().empty(), "a non-owner release is not an error");

    expect(owner.hold("mod.one") == HoldResult::granted, "a repeated hold is idempotent");
    owner.release("mod.one");
    expect(!owner.captured(), "one release ends the hold even after a repeated hold");
    expect(owner.hold("mod.two") == HoldResult::granted, "the next plugin can hold after a release");
    owner.release_all();
    expect(!owner.captured(), "release_all clears the hold");
}

void test_invalid_ids() {
    InputOwner owner;
    expect(owner.hold(nullptr) == HoldResult::invalid_id, "a null id is refused");
    expect(owner.hold("") == HoldResult::invalid_id, "an empty id is refused");
    expect(!owner.captured(), "an invalid id does not take input");
    expect(!owner.last_error().empty(), "the refusal is reported");
    owner.release(nullptr);
    owner.release("");
    expect(!owner.captured(), "releasing an invalid id changes nothing");

    expect(owner.hold("mod.one") == HoldResult::granted, "a valid id still works after refusals");
    expect(owner.last_error().empty(), "a grant clears the last error");
}

void test_binding() {
    InputOwner owner;
    {
        InputBinding binding(owner);
        expect(binding.installed(), "the first binding installs");
        const NxpInputApi& api = binding.api();
        expect(api.size == sizeof(NxpInputApi) && api.version == 1, "the table is v1 with its full size");
        expect(api.hold && api.release, "hold and release are always present");
        expect(!api.mouse_delta && !api.pad && !api.key_down, "unavailable optional capabilities are null");
        expect(api.hold("mod.one") == 1, "the table grants input");
        expect(owner.captured(), "the table reaches the owner");
        expect(api.hold("mod.two") == 0, "the table refuses a second plugin");

        InputOwner other;
        InputBinding second(other);
        expect(!second.installed(), "a second binding for the process is refused");
    }
    expect(!owner.captured(), "destroying the binding releases input");
    expect(owner.hold("mod.one") == HoldResult::granted, "the owner itself still works after unbinding");
    owner.release_all();

    InputOwner owner2;
    InputBinding full(owner2, HostInput{&mouse_delta, &pad, &key_down, nullptr});
    expect(full.api().mouse_delta && full.api().pad && full.api().key_down, "available capabilities are published");
    float dx = 0, dy = 0;
    full.api().mouse_delta(&dx, &dy);
    expect(dx == 1.5f && dy == -2.0f, "mouse_delta forwards to the host");
    uint32_t buttons = 0;
    int16_t axes[6] = {};
    expect(full.api().pad(&buttons, axes) == 1 && buttons == 1 && axes[0] == 100, "pad forwards to the host");
    expect(full.api().key_down(4) == 1 && full.api().key_down(5) == 0, "key_down forwards to the host");
}

// The host gate may be read on the game thread while plugins hold and release
// from another thread. It must never report two owners and must always return to
// no owner once every plugin has released.
void test_threads() {
    InputOwner owner;
    InputBinding binding(owner);
    std::atomic<int> grants{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&owner, &grants, t] {
            const std::string id = "mod.thread" + std::to_string(t);
            for (int i = 0; i < 400; ++i) {
                if (owner.hold(id.c_str()) == HoldResult::granted) {
                    ++grants;
                    const std::string now = owner.owner();
                    if (now != id) std::fprintf(stderr, "FAIL: granted %s but owner is %s\n", id.c_str(), now.c_str());
                    owner.release(id.c_str());
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();
    expect(grants.load() > 0, "threads were granted input at least once");
    expect(!owner.captured(), "every thread released, so the host gate is open again");
}

}  // namespace

int main() {
    test_ids();
    test_exclusive_ownership();
    test_invalid_ids();
    test_binding();
    test_threads();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: nxp.input ownership (exclusive, idempotent, recoverable, thread-safe)\n");
    return 0;
}
