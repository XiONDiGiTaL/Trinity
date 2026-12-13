// SPDX-License-Identifier: GPL-3.0-or-later
// trinity-compat: the host-facing front end for package analysis. A launcher runs this instead of linking C++, so the
// rules stay in Trinity and the host only shows the answer.
//
//   trinity-compat analyze PATH [--json] [--host-build ID] [--host-game ID] [--host-id ID]
//                              [--source folder|archive|gamebanana]
//
// Exit codes: 0 the package can be installed, 2 it cannot, 1 usage or I/O error.
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

#include "trinity/compat.h"

namespace compat = trinity::compat;

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: trinity-compat analyze PATH [--json] [--host-build ID] [--host-game ID] [--host-id ID]\n"
                 "         [--source folder|archive|gamebanana]\n");
}

const char* status_word(compat::Status status) {
    switch (status) {
        case compat::Status::Direct: return "installs as it is";
        case compat::Status::Preparation: return "needs preparation";
        case compat::Status::BuildIntegration: return "needs the build";
        case compat::Status::RuntimeIntegration: return "needs the runtime";
        case compat::Status::NativePortRequired: return "needs a native port";
        case compat::Status::Unsupported: return "cannot be used";
    }
    return "cannot be used";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3 || std::strcmp(argv[1], "analyze") != 0) {
        usage();
        return 1;
    }

    const std::string path = argv[2];
    compat::AnalyzeOptions options;
    bool json = false;
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (arg == "--json") {
            json = true;
        } else if (arg == "--host-build") {
            if (!value(options.host_build)) {
                usage();
                return 1;
            }
        } else if (arg == "--host-game") {
            if (!value(options.host_game)) {
                usage();
                return 1;
            }
        } else if (arg == "--host-id") {
            if (!value(options.host_id)) {
                usage();
                return 1;
            }
        } else if (arg == "--source") {
            std::string source;
            if (!value(source)) {
                usage();
                return 1;
            }
            if (source == "gamebanana") {
                options.source = compat::Source::GameBanana;
            } else if (source == "archive") {
                options.source = compat::Source::Archive;
            } else if (source == "folder") {
                options.source = compat::Source::Folder;
            } else {
                usage();
                return 1;
            }
        } else {
            usage();
            return 1;
        }
    }

    compat::Package package = compat::analyze(path, options);
    package.source = options.source;

    if (json) {
        std::cout << compat::to_json(package);
    } else {
        std::printf("%s\n", package.name.c_str());
        std::printf("  %s: %s\n", status_word(package.status), package.summary.c_str());
        for (const auto& c : package.components) {
            std::printf("  - %s (%s): %s\n", compat::to_string(c.kind), compat::to_string(c.status), c.reason.c_str());
        }
        for (const auto& line : package.unsupported) std::printf("  ! %s\n", line.c_str());
        for (const auto& line : package.notes) std::printf("  . %s\n", line.c_str());
    }
    return package.installable ? 0 : 2;
}
