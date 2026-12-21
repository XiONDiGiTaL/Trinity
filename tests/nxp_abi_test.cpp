// SPDX-License-Identifier: GPL-3.0-or-later
// Compile-time and constant checks for the interfaces and members appended to
// NXP v1. These are the ABI promises plugins rely on; a change that breaks one
// of them must be a new interface version, not a silent layout change.
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "nxp/nxp.h"

// Compiled as C (tests/nxp_c_header.c): proves the header and the language
// helper work without a C++ compiler, as a C plugin would see them.
extern "C" int nxp_c_header_selfcheck(void);

static_assert(NXP_INPUT_API_V1_CORE_SIZE == offsetof(NxpInputApi, release) + sizeof(void (*)(const char*)),
              "nxp.input core size covers hold and release");
static_assert(NXP_INPUT_API_V1_SIZE == sizeof(NxpInputApi), "nxp.input v1 size covers every member");
static_assert(NXP_CAPTURE_API_V1_SIZE == sizeof(NxpCaptureApi), "nxp.capture v1 size covers every member");
static_assert(NXP_RENDER_API_V1_SIZE == sizeof(NxpRenderApi), "nxp.render v1 size covers every member");
static_assert(NXP_NOTICE_API_V1_SIZE == sizeof(NxpNoticeApi), "nxp.notice v1 size covers every member");
static_assert(offsetof(NxpNoticeApi, post) == 8, "nxp.notice post follows size and version");
static_assert(NXP_LOG_ERROR == 0 && NXP_LOG_WARN == 1 && NXP_LOG_INFO == 2 && NXP_LOG_DEBUG == 3,
              "logging severities keep their documented values");
static_assert(NXP_NOTICE_SUCCESS == 4 && NXP_NOTICE_SUCCESS != NXP_LOG_DEBUG,
              "the optional success notice style does not collide with logging levels");
static_assert(NXP_RENDER_FRAME_INFO_V1_SIZE == sizeof(NxpRenderFrameInfo), "the frame info is exactly the reported size");
static_assert(NXP_RENDER_GRADE_V1_SIZE == offsetof(NxpRenderGrade, gamma),
              "the original grade ends after highlights");
static_assert(NXP_RENDER_GRADE_V1_FULL_SIZE == sizeof(NxpRenderGrade),
              "the appended output controls end the full grade");
static_assert(NXP_RENDER_GRADE_V1_SIZE < NXP_RENDER_GRADE_V1_FULL_SIZE,
              "the output controls are append-only: the original size stays valid");
static_assert(offsetof(NxpRenderApi, frame_info) == 16, "nxp.render frame_info follows capabilities");
static_assert(offsetof(NxpRenderApi, set_grade) == 24, "nxp.render set_grade follows frame_info");
static_assert(offsetof(NxpRenderGrade, exposure) == 8, "the grade parameters follow size and version");
static_assert(NXP_HOST_INFO_API_V1_LANGUAGE_SIZE == sizeof(NxpHostInfoApi),
              "the appended game_language is the last host-info member");
static_assert(NXP_HOST_INFO_API_V1_LANGUAGE_SIZE > NXP_HOST_INFO_API_V1_SIZE,
              "game_language is append-only: the original size stays valid for older readers");
static_assert(offsetof(NxpHostInfoApi, capabilities) + sizeof(uint32_t) == NXP_HOST_INFO_API_V1_SIZE,
              "the original host-info table still ends at capabilities");
static_assert(NXP_GRAPHICS_API_V1_SIZE == sizeof(NxpGraphicsApi), "nxp.graphics v1 size covers every member");
static_assert(NXP_GRAPHICS_INFO_V1_SIZE == sizeof(NxpGraphicsInfo), "nxp.graphics info size is exact");
static_assert(NXP_GRAPHICS_STATS_V1_SIZE == sizeof(NxpGraphicsStats), "nxp.graphics stats size is exact");
static_assert(offsetof(NxpGraphicsInfo, renderer) == 44, "nxp.graphics numeric fields lead the fixed strings");
static_assert(offsetof(NxpGraphicsApi, stats) == 24, "nxp.graphics stats is the last entry");

// Appended capability bits must not collide with the bits a plugin already knows.
static_assert((NXP_CAP_INPUT & (NXP_CAP_HOST_INFO | NXP_CAP_LOG | NXP_CAP_UI_PANEL | NXP_CAP_UI_WIDGETS | NXP_CAP_SETTINGS |
                                NXP_CAP_FILES | NXP_CAP_FRAME | NXP_CAP_REGISTRY | NXP_CAP_NXMOD)) == 0,
              "NXP_CAP_INPUT is a new bit");
static_assert((NXP_CAP_CAPTURE & (NXP_CAP_INPUT | NXP_CAP_GAME_LANGUAGE)) == 0, "NXP_CAP_CAPTURE is a new bit");
static_assert((NXP_CAP_GAME_LANGUAGE & NXP_CAP_CAPTURE) == 0, "NXP_CAP_GAME_LANGUAGE is a new bit");
static_assert((NXP_CAP_RENDER & (NXP_CAP_INPUT | NXP_CAP_CAPTURE | NXP_CAP_GAME_LANGUAGE)) == 0,
              "NXP_CAP_RENDER is a new bit");
static_assert((NXP_CAP_NOTICE & (NXP_CAP_INPUT | NXP_CAP_CAPTURE | NXP_CAP_GAME_LANGUAGE | NXP_CAP_RENDER)) == 0,
              "NXP_CAP_NOTICE is a new bit");
static_assert((NXP_RENDER_CAP_GRADE & (NXP_RENDER_CAP_PICTURE | NXP_RENDER_CAP_DEPTH | NXP_RENDER_CAP_DEPTH_OF_FIELD)) == 0,
              "each render capability is its own bit");
static_assert((NXP_CAP_GRAPHICS & (NXP_CAP_INPUT | NXP_CAP_CAPTURE | NXP_CAP_GAME_LANGUAGE | NXP_CAP_RENDER | NXP_CAP_NOTICE)) == 0,
              "NXP_CAP_GRAPHICS is a new bit");
static_assert((NXP_GRAPHICS_CAP_POSTFX & (NXP_GRAPHICS_CAP_SHARPEN | NXP_GRAPHICS_CAP_FRAMEGEN | NXP_GRAPHICS_CAP_HDR)) == 0,
              "each graphics capability is its own bit");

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
    expect(std::strcmp(NXP_INTERFACE_RENDER, "nxp.render") == 0, "the render interface keeps its documented name");
    expect(std::strcmp(NXP_INTERFACE_NOTICE, "nxp.notice") == 0, "the notice interface keeps its documented name");
    expect(std::strcmp(NXP_INTERFACE_GRAPHICS, "nxp.graphics") == 0, "the graphics interface keeps its documented name");
    NxpGraphicsApi graphics{};
    graphics.size = static_cast<uint32_t>(NXP_GRAPHICS_API_V1_SIZE);
    graphics.version = 1;
    expect(graphics.capabilities == nullptr && graphics.info == nullptr && graphics.stats == nullptr,
           "a zeroed graphics table has no functions");
    expect(sizeof(NxpGraphicsInfo) <= 160 && sizeof(NxpGraphicsStats) <= 64,
           "the graphics structs stay small enough to copy per call");
    NxpNoticeApi notice{};
    notice.size = sizeof(notice);
    notice.version = 1;
    expect(notice.post == nullptr && NXP_NOTICE_SUCCESS == 4 && NXP_NOTICE_API_V1_SIZE == sizeof(NxpNoticeApi),
           "a zeroed notice table has no functions and its size is exact");
    NxpRenderApi render{};
    render.size = static_cast<uint32_t>(NXP_RENDER_API_V1_SIZE);
    render.version = 1;
    expect(render.capabilities == nullptr && render.set_grade == nullptr && render.clear_grade == nullptr,
           "a zeroed render table has no functions");
    expect(sizeof(NxpRenderGrade) <= 64 && sizeof(NxpRenderFrameInfo) <= 32,
           "the render structs stay small enough to copy per call");

    NxpHostInfoApi info{};
    info.size = sizeof(info);
    info.version = 1;
    expect(info.game_language == nullptr, "an unknown game language reads as NULL");
    info.size = NXP_HOST_INFO_API_V1_SIZE;
    expect(info.size < NXP_HOST_INFO_API_V1_LANGUAGE_SIZE, "an older host publishes the shorter size");

    // The canonical set is closed: every Nintendo language has a tag, case does
    // not matter, and anything else falls back to the plugin's own default.
    expect(nxp_language_known(NXP_LANGUAGE_JA_JP) && nxp_language_known(NXP_LANGUAGE_EN_US) &&
               nxp_language_known(NXP_LANGUAGE_FR_FR) && nxp_language_known(NXP_LANGUAGE_DE_DE) &&
               nxp_language_known(NXP_LANGUAGE_IT_IT) && nxp_language_known(NXP_LANGUAGE_ES_ES) &&
               nxp_language_known(NXP_LANGUAGE_ZH_CN) && nxp_language_known(NXP_LANGUAGE_KO_KR) &&
               nxp_language_known(NXP_LANGUAGE_NL_NL) && nxp_language_known(NXP_LANGUAGE_PT_PT) &&
               nxp_language_known(NXP_LANGUAGE_RU_RU) && nxp_language_known(NXP_LANGUAGE_ZH_TW) &&
               nxp_language_known(NXP_LANGUAGE_EN_GB) && nxp_language_known(NXP_LANGUAGE_FR_CA) &&
               nxp_language_known(NXP_LANGUAGE_ES_419) && nxp_language_known(NXP_LANGUAGE_ZH_HANS) &&
               nxp_language_known(NXP_LANGUAGE_ZH_HANT) && nxp_language_known(NXP_LANGUAGE_PT_BR),
           "every canonical language tag is accepted");
    expect(nxp_language_known("en-us") && nxp_language_known("ZH-hant"), "tags compare case-insensitively");
    expect(!nxp_language_known(nullptr), "a NULL language is unknown");
    expect(!nxp_language_known(""), "an empty language is unknown");
    expect(!nxp_language_known("en"), "a bare language is not a game language");
    expect(!nxp_language_known("en-UX"), "an unlisted tag is unknown, not a prefix match");
    expect(!nxp_language_known("en-US "), "a trailing space is not trimmed");
    expect(std::strcmp(NXP_LANGUAGE_ES_419, "es-419") == 0, "the Latin American Spanish tag keeps its region subtag");

    expect(nxp_c_header_selfcheck() != 0, "the header compiles and behaves as C, not only as C++");

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: NXP v1 append-only layout (input, capture, render, game_language)\n");
    return 0;
}
