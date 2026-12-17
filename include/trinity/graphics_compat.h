// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity Graphics Compat: static classification of Windows/Linux graphics modules for a native Linux host.
//
// This is an inspection aid, not a loader. It never executes a module and never claims that a PE DLL can be loaded as
// an ELF shared object. Every classification carries the reason and the concrete next step a host can show.
#pragma once

#include "trinity/compat.h"

#include <cstdint>
#include <string>
#include <vector>

namespace trinity::compat {

/// The seven compatibility classes a graphics module can fall into. The wording matches the host report.
enum class GraphicsClass {
    NativeLinuxCompatible,   ///< ELF module for the host architecture with a recognized graphics interface
    SourcePortable,          ///< PE module whose graphics path can be rebuilt from source against Linux loaders
    AdapterCompatible,       ///< A verified native adapter exists for this interface (reserved for known mappings)
    CompatibilityRuntime,    ///< Needs a compatibility runtime (for example DXVK/VKD3D under Wine/Proton)
    PartiallyReproducible,   ///< Proprietary/vendor module whose useful subset has a native alternative
    Unsupported,             ///< No native path and no useful adapter
    Unknown,                 ///< Not enough information; further investigation required
};

const char* to_string(GraphicsClass value);

/// Static graphics compatibility report for one PE or ELF module.
struct GraphicsReport {
    BinaryReport binary;

    GraphicsClass classification = GraphicsClass::Unknown;
    std::string classification_reason;

    std::vector<std::string> graphics_apis;            ///< direct3d9/10/11/12, dxgi, vulkan, opengl, opengl_es
    std::vector<std::string> windows_apis;             ///< Win32/COM/CRT DLLs the module imports
    std::vector<std::string> runtime_dependencies;     ///< graphics/vendor runtime DLLs found in imports/dependencies
    std::vector<std::string> integration_interfaces;   ///< known hook/layer/device/presentation interfaces
    std::vector<std::string> portable_components;      ///< parts that can be rebuilt or replaced natively
    std::vector<std::string> unsupported_dependencies; ///< dependencies with no native Linux path
    std::vector<std::string> actions;                  ///< concrete next steps for the host/user
    std::vector<std::string> notes;                    ///< limits of the static inspection

    bool source_recompile_possible = false; ///< source may be rebuildable; availability/license is not proven
    bool native_alternative = false;        ///< a native EmblemWeave/Trinity feature covers part of the function
    std::string native_alternative_name;    ///< what that native feature is
    bool requires_windows = false;          ///< PE module: needs the Windows loader/runtime
    bool requires_vendor_runtime = false;   ///< depends on a proprietary vendor runtime
    bool requires_injection = false;        ///< ReShade/overlay/hook style activation
    bool has_graphics_exports = false;      ///< exports a recognized graphics entry point
    bool is_graphics_module = false;        ///< at least one graphics API, runtime or interface was recognized
};

/// Classify an already-inspected binary. `bytes` is optional; when supplied, well-known long marker strings are also searched
/// (bounded by the caller's read limit) to catch modules whose imports are resolved dynamically; short tokens are
/// taken only from imports, exports and dependencies.
GraphicsReport analyze_graphics(const BinaryReport& report, const std::vector<uint8_t>& bytes = {});

/// Read and classify a file. Inspection is bounded to the same 64 MiB prefix as `inspect_file`.
GraphicsReport inspect_graphics_file(const std::string& path, const std::string& report_name = {});

/// Stable JSON report for hosts and the CLI. New fields are appended; see docs/GRAPHICS_COMPAT.md.
std::string to_json(const GraphicsReport& report);

}  // namespace trinity::compat
