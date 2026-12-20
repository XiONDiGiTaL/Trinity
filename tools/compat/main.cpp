// SPDX-License-Identifier: GPL-3.0-or-later
// trinity-compat: the host-facing front end for package analysis. A launcher runs this instead of linking C++, so the
// rules stay in Trinity and the host only shows the answer.
//
//   trinity-compat analyze PATH [--json] [--host-build ID] [--host-game ID] [--host-id ID]
//                              [--host-platform linux|windows|macos] [--host-arch x64|arm64|x86]
//                              [--source folder|archive|gamebanana]
//   trinity-compat inspect FILE [--json]
//   trinity-compat graphics FILE [--json]
//
// Exit codes: 0 the package can be installed (or the binary was understood), 2 it cannot, 1 usage or I/O error.
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

#include "trinity/compat.h"
#include "trinity/graphics_compat.h"

namespace compat = trinity::compat;

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: trinity-compat analyze PATH [--json] [--host-build ID] [--host-game ID] [--host-id ID]\n"
                 "         [--host-platform linux|windows|macos] [--host-arch x64|arm64|x86]\n"
                 "         [--source folder|archive|gamebanana]\n"
                 "       trinity-compat inspect FILE [--json]\n"
                 "       trinity-compat graphics FILE [--json]\n");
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

compat::Status inspect_status(compat::Portability portability) {
    switch (portability) {
        case compat::Portability::NativeLinux: return compat::Status::Direct;
        case compat::Portability::ShimCompatible:
        case compat::Portability::SourceRecompile:
        case compat::Portability::PeExecutionCandidate: return compat::Status::NativePortRequired;
        case compat::Portability::BlockedWindowsSpecific:
        case compat::Portability::FundamentallyIncompatible:
        case compat::Portability::InsufficientlyUnderstood:
        case compat::Portability::Unknown: return compat::Status::Unsupported;
    }
    return compat::Status::Unsupported;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        usage();
        return 1;
    }
    if (std::strcmp(argv[1], "inspect") == 0) {
        bool json = false;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--json") == 0) json = true;
            else { usage(); return 1; }
        }
        const compat::BinaryReport report = compat::inspect_file(argv[2]);
        if (json) {
            compat::Package package;
            package.name = argv[2];
            package.platform = compat::Platform::Native;
            package.status = inspect_status(report.portability);
            package.installable = compat::installable(package.status);
            package.summary = std::string("binary inspection: ") + compat::to_string(report.portability);
            package.binaries.push_back(report);
            std::cout << compat::to_json(package);
        } else {
            std::printf("%s\n", report.file.c_str());
            std::printf("  format: %s, arch: %s, portability: %s\n", compat::to_string(report.format),
                        compat::to_string(report.arch), compat::to_string(report.portability));
            std::printf("  reason: %s\n", report.portability_reason.c_str());
            if (!report.compiler.empty()) std::printf("  compiler: %s\n", report.compiler.c_str());
            for (const auto& d : report.dependencies) std::printf("  dependency: %s\n", d.c_str());
            for (const auto& e : report.exports) std::printf("  export: %s\n", e.c_str());
            for (const auto& i : report.imports) std::printf("  import: %s\n", i.c_str());
            for (const auto& u : report.unsupported) std::printf("  ! %s\n", u.c_str());
        }
        return report.portability == compat::Portability::InsufficientlyUnderstood ? 2 : 0;
    }
    if (std::strcmp(argv[1], "graphics") == 0) {
        bool json = false;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--json") == 0) json = true;
            else { usage(); return 1; }
        }
        const compat::GraphicsReport report = compat::inspect_graphics_file(argv[2]);
        if (json) {
            std::cout << compat::to_json(report);
        } else {
            std::printf("%s\n", report.binary.file.c_str());
            std::printf("  format: %s, arch: %s\n", compat::to_string(report.binary.format),
                        compat::to_string(report.binary.arch));
            std::printf("  class: %s\n", compat::to_string(report.classification));
            std::printf("  reason: %s\n", report.classification_reason.c_str());
            if (!report.graphics_apis.empty()) {
                std::printf("  graphics APIs:");
                for (const auto& a : report.graphics_apis) std::printf(" %s", a.c_str());
                std::printf("\n");
            }
            if (!report.runtime_dependencies.empty()) {
                std::printf("  runtime dependencies:");
                for (const auto& d : report.runtime_dependencies) std::printf(" %s", d.c_str());
                std::printf("\n");
            }
            if (!report.integration_interfaces.empty()) {
                std::printf("  interfaces:");
                for (const auto& i : report.integration_interfaces) std::printf(" %s;", i.c_str());
                std::printf("\n");
            }
            if (report.native_alternative) {
                std::printf("  native alternative: %s\n", report.native_alternative_name.c_str());
            }
            for (const auto& p : report.portable_components) std::printf("  + %s\n", p.c_str());
            for (const auto& u : report.unsupported_dependencies) std::printf("  ! %s\n", u.c_str());
            for (const auto& a : report.actions) std::printf("  > %s\n", a.c_str());
            for (const auto& n : report.notes) std::printf("  . %s\n", n.c_str());
        }
        return report.classification == compat::GraphicsClass::Unknown ? 2 : 0;
    }
    if (std::strcmp(argv[1], "analyze") != 0) {
        usage();
        return 1;
    }

    const std::string path = argv[2];
    compat::AnalyzeOptions options;
    bool host_platform_set = false;
    bool host_arch_set = false;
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
        } else if (arg == "--host-platform") {
            if (!value(options.host_platform)) {
                usage();
                return 1;
            }
            host_platform_set = true;
        } else if (arg == "--host-arch") {
            if (!value(options.host_arch)) {
                usage();
                return 1;
            }
            host_arch_set = true;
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

    // With no explicit flags, select artifacts for the host this tool was built for. A launcher can still ask about
    // another platform with --host-platform/--host-arch.
    if (!host_platform_set) options.host_platform = compat::host_platform();
    if (!host_arch_set) options.host_arch = compat::host_arch();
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
        for (const auto& b : package.binaries) {
            std::printf("  binary %s: %s %s (%s) -> %s\n", b.file.c_str(), compat::to_string(b.format),
                        compat::to_string(b.arch), compat::to_string(b.portability),
                        b.portability_reason.c_str());
        }
    }
    return package.installable ? 0 : 2;
}
