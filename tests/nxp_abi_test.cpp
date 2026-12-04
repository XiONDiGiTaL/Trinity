// SPDX-License-Identifier: GPL-3.0-or-later
// Compile-time and constant checks for the interfaces and members appended to
// NXP v1. These are the ABI promises plugins rely on; a change that breaks one
// of them must be a new interface version, not a silent layout change.
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "nxp/nxp.h"

static_assert(NXP_INPUT_API_V1_CORE_SIZE == offsetof(NxpInputApi, release) + sizeof(void (*)(const char*)),
              "nxp.input core size covers hold and release");
static_assert(NXP_INPUT_API_V1_SIZE == sizeof(NxpInputApi), "nxp.input v1 size covers every member");
static_assert(NXP_CAPTURE_API_V1_SIZE == sizeof(NxpCaptureApi), "nxp.capture v1 size covers every member");
static_assert(NXP_HOST_INFO_API_V1_LANGUAGE_SIZE == sizeof(NxpHostInfoApi),
              "the appended game_language is the last host-info member");
static_assert(NXP_HOST_INFO_API_V1_LANGUAGE_SIZE > NXP_HOST_INFO_API_V1_SIZE,
              "game_language is append-only: the original size stays valid for older readers");
static_assert(offsetof(NxpHostInfoApi, capabilities) + sizeof(uint32_t) == NXP_HOST_INFO_API_V1_SIZE,
              "the original host-info table still ends at capabilities");

// Appended capability bits must not collide with the bits a plugin already knows.
static_assert((NXP_CAP_INPUT & (NXP_CAP_HOST_INFO | NXP_CAP_LOG | NXP_CAP_UI_PANEL | NXP_CAP_UI_WIDGETS | NXP_CAP_SETTINGS |
                                NXP_CAP_FILES | NXP_CAP_FRAME | NXP_CAP_REGISTRY | NXP_CAP_NXMOD)) == 0,
              "NXP_CAP_INPUT is a new bit");
static_assert((NXP_CAP_CAPTURE & (NXP_CAP_INPUT | NXP_CAP_GAME_LANGUAGE)) == 0, "NXP_CAP_CAPTURE is a new bit");
static_assert((NXP_CAP_GAME_LANGUAGE & NXP_CAP_CAPTURE) == 0, "NXP_CAP_GAME_LANGUAGE is a new bit");

namespace {

int g_failures = 0;

void expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++g_failures;
}

}  // namespace

int main() {
    expect(std::strcmp(NXP_INTERFACE_INPUT, "nxp.input") == 0, "the input interface keeps its documented name");
    expect(std::strcmp(NXP_INTERFACE_CAPTURE, "nxp.capture") == 0, "the capture interface keeps its documented name");
    expect(NXP_CAPTURE_UNKNOWN == 0 && NXP_CAPTURE_PENDING == 1 && NXP_CAPTURE_WRITTEN == 2 && NXP_CAPTURE_FAILED == 3,
           "the capture status values are the documented ones");

    NxpInputApi input{};
    input.size = sizeof(input);
    input.version = 1;
    expect(input.hold == nullptr && input.release == nullptr, "a zeroed input table has no functions");
    NxpCaptureApi capture{};
    capture.size = sizeof(capture);
    capture.version = 1;
    expect(capture.request_png == nullptr && capture.status == nullptr, "a zeroed capture table has no functions");
    NxpHostInfoApi info{};
    info.size = sizeof(info);
    info.version = 1;
    expect(info.game_language == nullptr, "an unknown game language reads as NULL");
    info.size = NXP_HOST_INFO_API_V1_SIZE;
    expect(info.size < NXP_HOST_INFO_API_V1_LANGUAGE_SIZE, "an older host publishes the shorter size");

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: NXP v1 append-only layout (input, capture, game_language)\n");
    return 0;
}
