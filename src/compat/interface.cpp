// SPDX-License-Identifier: GPL-3.0-or-later
// trinity.core.compat v1: the analysis engine behind a C table, so a plugin
// reaches the same answer the launcher gets without linking C++ or parsing a
// second format. The report is the JSON `trinity-compat analyze --json` prints.
#include "trinity/compat_interface.h"

#include <cstddef>
#include <cstring>
#include <new>
#include <string>

#include "trinity/compat.h"

namespace trinity::compat {
namespace {

const char* compat_analyze(const TrinityCompatRequest* request, const char* folder) {
    if (!folder || !*folder) return nullptr;
    AnalyzeOptions options;
    // Version 1 requests do not carry a host platform: default to the module's own host, so a runtime on Linux selects the
    // Linux artifact in a multi-platform package and a Windows runtime selects the DLL.
    options.host_platform = host_platform();
    options.host_arch = host_arch();
    // Members are appended: read one only when the caller's size covers it.
    if (request && request->size >= TRINITY_COMPAT_REQUEST_V1_SIZE) {
        if (request->host_build) options.host_build = request->host_build;
        if (request->host_id) options.host_id = request->host_id;
        if (request->host_game) options.host_game = request->host_game;
        switch (request->source) {
            case TRINITY_COMPAT_SOURCE_ARCHIVE: options.source = Source::Archive; break;
            case TRINITY_COMPAT_SOURCE_GAMEBANANA: options.source = Source::GameBanana; break;
            default: options.source = Source::Folder; break;
        }
    }
    const Package package = analyze(folder, options);
    const std::string json = to_json(package);
    char* out = new (std::nothrow) char[json.size() + 1];
    if (!out) return nullptr;
    std::memcpy(out, json.c_str(), json.size() + 1);
    return out;
}

void compat_free(const char* report) { delete[] report; }

const char* compat_status(const char* report) {
    if (!report) return nullptr;
    const char* at = std::strstr(report, "\"status\": \"");
    if (!at) return nullptr;
    at += std::strlen("\"status\": \"");
    const char* end = std::strchr(at, '"');
    if (!end) return nullptr;
    const std::string token(at, static_cast<size_t>(end - at));
    if (token == "direct") return "direct";
    if (token == "preparation") return "preparation";
    if (token == "build-integration") return "build-integration";
    if (token == "runtime-integration") return "runtime-integration";
    if (token == "native-port-required") return "native-port-required";
    if (token == "unsupported") return "unsupported";
    return nullptr;
}

int32_t compat_installable(const char* report) {
    if (!report) return -1;
    if (std::strstr(report, "\"installable\": true")) return 1;
    if (std::strstr(report, "\"installable\": false")) return 0;
    return -1;
}

const TrinityCompatApi kApi = {
    sizeof(TrinityCompatApi),
    TRINITY_COMPAT_VERSION,
    &compat_analyze,
    &compat_free,
    &compat_status,
    &compat_installable,
};

}  // namespace

const TrinityCompatApi* interface_v1() { return &kApi; }

}  // namespace trinity::compat
