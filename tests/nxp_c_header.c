/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * nxp.h is a C ABI: a plugin may be written in C and compiled by a C compiler
 * with no C++ front end at all. This translation unit is compiled as C so a
 * C++-only construct (a default argument, an overload, `namespace`,
 * `constexpr`, a reference member) fails the build here instead of reaching a
 * plugin author's compiler.
 *
 * It also pins the parts a C caller cannot check from the C++ test: the table
 * sizes and the language helper's behaviour.
 */
#include <stddef.h>
#include <string.h>

#include "nxp/nxp.h"

/* Called from tests/nxp_abi_test.cpp. Nonzero when the C view of the header
 * agrees with the documented ABI, zero when it does not. */
int nxp_c_header_selfcheck(void) {
    NxpInputApi input;
    NxpCaptureApi capture;
    NxpNoticeApi notice;
    NxpHostInfoApi host_info;

    memset(&input, 0, sizeof input);
    input.size = (uint32_t)sizeof input;
    input.version = 1u;
    if (input.hold != NULL || input.release != NULL || input.mouse_delta != NULL || input.key_down != NULL) return 0;
    if (input.size != NXP_INPUT_API_V1_SIZE) return 0;
    if (NXP_INPUT_API_V1_CORE_SIZE >= NXP_INPUT_API_V1_SIZE) return 0;

    memset(&capture, 0, sizeof capture);
    capture.size = (uint32_t)sizeof capture;
    capture.version = 1u;
    if (capture.request_png != NULL || capture.status != NULL) return 0;
    if (capture.size != NXP_CAPTURE_API_V1_SIZE) return 0;

    memset(&notice, 0, sizeof notice);
    notice.size = (uint32_t)sizeof notice;
    notice.version = 1u;
    if (notice.post != NULL) return 0;
    if (notice.size != NXP_NOTICE_API_V1_SIZE) return 0;
    if (offsetof(NxpNoticeApi, post) != 8) return 0;
    if (NXP_NOTICE_SUCCESS != 4 || NXP_LOG_ERROR != 0 || NXP_LOG_WARN != 1 || NXP_LOG_INFO != 2 || NXP_LOG_DEBUG != 3) return 0;

    memset(&host_info, 0, sizeof host_info);
    host_info.size = (uint32_t)sizeof host_info;
    host_info.version = 1u;
    if (host_info.game_language != NULL) return 0;
    if (host_info.size != NXP_HOST_INFO_API_V1_LANGUAGE_SIZE) return 0;
    if (NXP_HOST_INFO_API_V1_SIZE >= NXP_HOST_INFO_API_V1_LANGUAGE_SIZE) return 0;

    /* case-insensitive, exact match only */
    if (!nxp_language_known(NXP_LANGUAGE_EN_US)) return 0;
    if (!nxp_language_known("ja-jp")) return 0;
    if (!nxp_language_known("ZH-Hant")) return 0;
    if (nxp_language_known("en")) return 0;
    if (nxp_language_known("en-UX")) return 0;
    if (nxp_language_known(NULL)) return 0;
    if (nxp_language_known("")) return 0;

    if (strcmp(NXP_INTERFACE_INPUT, "nxp.input") != 0) return 0;
    if (strcmp(NXP_INTERFACE_CAPTURE, "nxp.capture") != 0) return 0;
    if (strcmp(NXP_INTERFACE_NOTICE, "nxp.notice") != 0) return 0;
    if (strcmp(NXP_PLUGIN_ENTRY, "nxp_get_plugin") != 0) return 0;
    return 1;
}
