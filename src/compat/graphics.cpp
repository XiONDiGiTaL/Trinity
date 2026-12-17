// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity Graphics Compat: static classification of graphics modules. See include/trinity/graphics_compat.h.
//
// The analyzer reads metadata and a bounded byte prefix. It never loads, executes or modifies the module. A PE DLL is
// never described as loadable on Linux: the report names the source-port, adapter, compatibility-runtime or native
// alternative path instead.
#include "trinity/graphics_compat.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace trinity::compat {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool starts_with(const std::string& s, const char* prefix) {
    const size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

bool contains(const std::string& s, const char* needle) {
    return s.find(needle) != std::string::npos;
}

void add_unique(std::vector<std::string>& out, const std::string& value) {
    if (value.empty()) return;
    if (std::find(out.begin(), out.end(), value) == out.end()) out.push_back(value);
}

std::string join(const std::vector<std::string>& values, const char* sep = ", ") {
    std::string out;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out += sep;
        out += values[i];
    }
    return out;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

bool contains_ci(const std::vector<uint8_t>& bytes, const char* needle) {
    const size_t n = std::char_traits<char>::length(needle);
    if (n == 0 || bytes.size() < n) return false;
    auto eq = [](unsigned char a, unsigned char b) {
        return std::tolower(a) == std::tolower(b);
    };
    for (size_t i = 0; i + n <= bytes.size(); ++i) {
        bool match = true;
        for (size_t k = 0; k < n; ++k) {
            if (!eq(bytes[i + k], static_cast<unsigned char>(needle[k]))) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool is_windows_api(const std::string& name) {
    static const char* kExact[] = {
        "kernel32.dll", "kernelbase.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "ntdll.dll",
        "ole32.dll", "oleaut32.dll", "shell32.dll", "shlwapi.dll", "comctl32.dll", "comdlg32.dll",
        "ws2_32.dll", "winmm.dll", "version.dll", "ucrtbase.dll", "msvcrt.dll", "bcrypt.dll",
        "crypt32.dll", "dwmapi.dll", "win32u.dll", "rpcrt4.dll", "sechost.dll", "setupapi.dll",
        "d3d9.dll", "d3d10.dll", "d3d10_1.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll",
        "d3dcompiler_43.dll", "d3dcompiler_46.dll", "d3dcompiler_47.dll", "dxcompiler.dll",
        "d3d9on12.dll", "d3d11on12.dll", "dwrite.dll", "d2d1.dll", "d3d10warp.dll",
    };
    for (const char* api : kExact) {
        if (name == api) return true;
    }
    return starts_with(name, "api-ms-win-") || starts_with(name, "vcruntime") || starts_with(name, "msvcp") ||
           starts_with(name, "concrt") || starts_with(name, "ext-ms-win-");
}

bool is_vendor_runtime(const std::string& name) {
    static const char* kPrefixes[] = {
        "nvngx", "sl.interposer", "sl.common", "sl.dlss", "sl.reflex", "sl.pcl", "nvapi", "nvcuda",
        "cudart", "amd_fidelityfx", "ffx", "amdxc", "amfrt", "libxess", "xess", "directml", "dml",
        "lossless", "optiscaler", "openvr_api", "steam_api", "reshade", "vkbasalt", "vkshade", "mako",
    };
    for (const char* prefix : kPrefixes) {
        if (starts_with(name, prefix)) return true;
    }
    return false;
}

bool is_graphics_runtime(const std::string& name) {
    static const char* kExact[] = {
        "d3d9.dll", "d3d10.dll", "d3d10_1.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll",
        "d3dcompiler_43.dll", "d3dcompiler_46.dll", "d3dcompiler_47.dll", "dxcompiler.dll",
        "opengl32.dll", "vulkan-1.dll", "libvulkan.so.1", "libvulkan.so", "libgl.so.1", "libegl.so.1",
        "libglesv2.so.2", "libglx.so.0", "libegl.so", "libglesv2.so", "libvulkan.so.1",
    };
    for (const char* api : kExact) {
        if (name == api) return true;
    }
    return is_vendor_runtime(name);
}

bool is_graphics_export(const std::string& raw) {
    const std::string name = lower(raw);
    static const char* kPrefixes[] = {
        "vk", "d3d", "dxgi", "creategxifactory", "direct3dcreate", "wgl", "egl", "gl", "nvngx", "sl",
        "ffx", "xess", "reshade", "present", "resizebuffers", "swapchain", "mako",
    };
    for (const char* prefix : kPrefixes) {
        if (starts_with(name, prefix)) return true;
    }
    return false;
}

}  // namespace

const char* to_string(GraphicsClass value) {
    switch (value) {
        case GraphicsClass::NativeLinuxCompatible: return "native-linux-compatible";
        case GraphicsClass::SourcePortable: return "source-portable";
        case GraphicsClass::AdapterCompatible: return "adapter-compatible";
        case GraphicsClass::CompatibilityRuntime: return "compatibility-runtime";
        case GraphicsClass::PartiallyReproducible: return "partially-reproducible";
        case GraphicsClass::Unsupported: return "unsupported";
        case GraphicsClass::Unknown: return "unknown";
    }
    return "unknown";
}

GraphicsReport analyze_graphics(const BinaryReport& report, const std::vector<uint8_t>& bytes) {
    GraphicsReport out;
    out.binary = report;

    // ---- collect names from imports, exports and dependencies -----------------------------------------------------
    std::vector<std::string> deps;
    for (const std::string& d : report.dependencies) add_unique(deps, lower(d));
    for (const std::string& imp : report.imports) {
        const size_t bang = imp.find('!');
        add_unique(deps, lower(bang == std::string::npos ? imp : imp.substr(0, bang)));
    }
    std::vector<std::string> exports;
    for (const std::string& e : report.exports) add_unique(exports, lower(e));
    std::vector<std::string> imports;
    for (const std::string& i : report.imports) add_unique(imports, lower(i));

    std::string all;
    for (const std::string& d : deps) all += d + " ";
    for (const std::string& e : exports) all += e + " ";
    for (const std::string& i : imports) all += i + " ";

    // Marker strings catch modules that resolve graphics entry points dynamically. Short tokens are
    // only trusted from imports/exports/dependencies; raw byte scans need a distinctive (5+ char)
    // marker so ordinary binaries do not match by accident.
    struct Marker {
        const char* text;
        const char* label;
    };
    auto marker_hit = [&](const char* text) {
        if (contains(all, text)) return true;
        return !bytes.empty() && std::strlen(text) >= 5 && contains_ci(bytes, text);
    };
    static const Marker kMarkers[] = {
        {"reshade", "ReShade"}, {"vkbasalt", "vkBasalt"}, {"vkshade", "vkShade"}, {"mako", "MAKO"},
        {"nvngx", "NVIDIA NGX"}, {"sl.interposer", "NVIDIA Streamline"}, {"streamline", "NVIDIA Streamline"},
        {"dlss", "NVIDIA DLSS"}, {"fidelityfx", "AMD FidelityFX"}, {"amd_fidelityfx", "AMD FidelityFX"},
        {"ffx", "AMD FidelityFX"}, {"xess", "Intel XeSS"}, {"libxess", "Intel XeSS"},
        {"lossless scaling", "Lossless Scaling"}, {"optiscaler", "OptiScaler"}, {"directml", "DirectML"},
        {"d3d11", "Direct3D 11"}, {"d3d12", "Direct3D 12"}, {"dxgi", "DXGI"}, {"vulkan", "Vulkan"},
        {"opengl", "OpenGL"}, {"wgl", "WGL"}, {"egl", "EGL"},
    };
    std::vector<std::string> markers;
    for (const Marker& m : kMarkers) {
        if (marker_hit(m.text)) add_unique(markers, m.label);
    }
    const bool marker_reshade = marker_hit("reshade");
    const bool marker_vkbasalt = marker_hit("vkbasalt");
    const bool marker_vkshade = marker_hit("vkshade");
    const bool marker_mako = marker_hit("mako");
    const bool marker_dlss = contains(all, "nvngx") || contains(all, "dlss") || contains(all, "sl.interposer") ||
                             contains(all, "streamline") || marker_hit("nvngx") || marker_hit("sl.interposer");
    const bool marker_ffx = contains(all, "fidelityfx") || contains(all, "ffx") || marker_hit("fidelityfx");
    const bool marker_xess = contains(all, "xess") || marker_hit("xess");
    const bool marker_lossless = contains(all, "lossless") || marker_hit("lossless scaling");
    const bool marker_optiscaler = contains(all, "optiscaler") || marker_hit("optiscaler");

    // ---- Windows API dependencies ---------------------------------------------------------------------------------
    for (const std::string& d : deps) {
        if (is_windows_api(d)) add_unique(out.windows_apis, d);
    }
    bool windows_gui_or_com = false;
    for (const std::string& w : out.windows_apis) {
        if (w == "user32.dll" || w == "gdi32.dll" || w == "ole32.dll" || w == "oleaut32.dll" ||
            w == "shell32.dll" || w == "shlwapi.dll" || w == "comctl32.dll" || w == "dwmapi.dll" ||
            w == "advapi32.dll") {
            windows_gui_or_com = true;
        }
    }

    // ---- graphics APIs --------------------------------------------------------------------------------------------
    const bool d3d9 = marker_hit("d3d9");
    const bool d3d10 = marker_hit("d3d10");
    const bool d3d11 = marker_hit("d3d11");
    const bool d3d12 = marker_hit("d3d12");
    const bool dxgi = marker_hit("dxgi");
    const bool vulkan = contains(all, "vulkan-1") || contains(all, "libvulkan") || contains(all, "vkcreateinstance") ||
                        contains(all, "vkgetinstanceprocaddr") || contains(all, "vknegotiate") || marker_hit("vulkan");
    const bool opengl = contains(all, "opengl32") || contains(all, "wglgetprocaddress") ||
                        contains(all, "libgl.so") || contains(all, "glx") || marker_hit("opengl");
    const bool opengl_es = contains(all, "libglesv2") || contains(all, "libegl") || contains(all, "eglgetprocaddress") ||
                            marker_hit("libglesv2");
    if (d3d9) add_unique(out.graphics_apis, "direct3d9");
    if (d3d10) add_unique(out.graphics_apis, "direct3d10");
    if (d3d11) add_unique(out.graphics_apis, "direct3d11");
    if (d3d12) add_unique(out.graphics_apis, "direct3d12");
    if (dxgi) add_unique(out.graphics_apis, "dxgi");
    if (vulkan) add_unique(out.graphics_apis, "vulkan");
    if (opengl) add_unique(out.graphics_apis, "opengl");
    if (opengl_es) add_unique(out.graphics_apis, "opengl_es");
    const bool direct3d = d3d9 || d3d10 || d3d11 || d3d12 || dxgi;

    // ---- runtime dependencies -------------------------------------------------------------------------------------
    for (const std::string& d : deps) {
        if (is_graphics_runtime(d)) add_unique(out.runtime_dependencies, d);
    }
    for (const std::string& m : markers) {
        if (m == "ReShade" || m == "vkBasalt" || m == "vkShade" || m == "MAKO" || m == "NVIDIA NGX" ||
            m == "NVIDIA Streamline" || m == "NVIDIA DLSS" || m == "AMD FidelityFX" || m == "Intel XeSS" ||
            m == "Lossless Scaling" || m == "OptiScaler" || m == "DirectML") {
            add_unique(out.runtime_dependencies, m);
        }
    }
    const bool vendor_runtime = marker_dlss || marker_ffx || marker_xess || marker_lossless || marker_optiscaler ||
                                contains(all, "nvngx") || contains(all, "nvapi") || contains(all, "amdxc") ||
                                contains(all, "directml") || contains(all, "xess") || contains(all, "ffx");

    // ---- integration interfaces -----------------------------------------------------------------------------------
    if (marker_reshade || contains(all, "reshaderegisteraddon") || contains(all, "reshadeunregisteraddon")) {
        add_unique(out.integration_interfaces, "ReShade runtime / add-on API");
    }
    if (contains(all, "vknegotiateloaderlayerinterfaceversion") || contains(all, "vkgetinstanceprocaddr")) {
        add_unique(out.integration_interfaces, "Vulkan layer interface (vkNegotiateLoaderLayerInterfaceVersion / vkGetInstanceProcAddr)");
    }
    if (contains(all, "d3d11createdevice") || contains(all, "d3d12createdevice") || contains(all, "direct3dcreate9") ||
        contains(all, "createdxgifactory")) {
        add_unique(out.integration_interfaces, "Direct3D device / DXGI factory creation");
    }
    if (contains(all, "dxgipresent") || contains(all, "dxgipresent1") || (direct3d && contains(all, "swapchain"))) {
        add_unique(out.integration_interfaces, "DXGI swap-chain presentation");
    }
    if (contains(all, "vkcreateinstance") || contains(all, "vkcreatedevice") || contains(all, "vkqueuepresentkhr")) {
        add_unique(out.integration_interfaces, "Vulkan instance / device / presentation");
    }
    if (contains(all, "wglgetprocaddress") || contains(all, "eglgetprocaddress")) {
        add_unique(out.integration_interfaces, "OpenGL context / proc loading");
    }
    if (marker_dlss) add_unique(out.integration_interfaces, "NVIDIA NGX / Streamline");
    if (marker_ffx) add_unique(out.integration_interfaces, "AMD FidelityFX SDK");
    if (marker_xess) add_unique(out.integration_interfaces, "Intel XeSS SDK");
    if (marker_mako) add_unique(out.integration_interfaces, "MAKO renderer / scaler");
    if (marker_vkbasalt || marker_vkshade) add_unique(out.integration_interfaces, "vkBasalt / vkShade layer");
    if (marker_lossless) add_unique(out.integration_interfaces, "Lossless Scaling frame generation");
    if (marker_optiscaler) add_unique(out.integration_interfaces, "OptiScaler upscaler/frame-generation adapter");

    for (const std::string& e : exports) {
        if (is_graphics_export(e)) {
            out.has_graphics_exports = true;
            break;
        }
    }
    out.is_graphics_module = !out.graphics_apis.empty() || !out.runtime_dependencies.empty() ||
                             !out.integration_interfaces.empty() || out.has_graphics_exports ||
                             marker_reshade || marker_vkbasalt || marker_vkshade || marker_mako;

    // ---- portable components and unsupported dependencies ---------------------------------------------------------
    if (vulkan || opengl || opengl_es) {
        add_unique(out.portable_components,
                   "Vulkan/OpenGL rendering path can be rebuilt against the Linux loader when source is available");
    }
    if (marker_reshade) {
        add_unique(out.portable_components,
                   "Effect/shader assets and add-on logic can be ported to EmblemWeave's native post-processing host; the ReShade add-on ABI is not implemented");
    }
    if (marker_ffx) {
        add_unique(out.portable_components,
                   "FidelityFX shaders and spatial upscaling can be rebuilt from the public SDK; EmblemWeave already ships native FSR 1 spatial upscaling");
    }
    if (marker_dlss) {
        add_unique(out.portable_components,
                   "DLSS/Streamline calls can be replaced by TAAU, FSR 1, NIS or MAKO spatial upscaling; the vendor DLL itself is not portable");
    }
    if (marker_xess) {
        add_unique(out.portable_components,
                   "XeSS calls can be replaced by TAAU, FSR 1 or NIS; the vendor DLL itself is not portable");
    }
    if (marker_mako) {
        add_unique(out.portable_components,
                   "MAKO spatial scaling is already available natively; frame generation remains conditional on motion vectors");
    }
    if (marker_vkbasalt || marker_vkshade) {
        add_unique(out.portable_components,
                   "Shader presets can be hosted by EmblemWeave's Vulkan layer manager; the Windows layer DLL is not loadable");
    }
    if (marker_lossless || marker_optiscaler) {
        add_unique(out.portable_components,
                   "Frame-generation/upscaling behavior can be replaced by native spatial upscaling or a motion-vector frame-generation path when the game exposes motion vectors");
    }
    if (direct3d) {
        add_unique(out.portable_components,
                   "Direct3D shaders can be translated by DXVK/VKD3D inside a compatibility runtime; this is not a native Linux implementation");
        add_unique(out.unsupported_dependencies,
                   "Direct3D/DXGI runtime (requires DXVK/VKD3D or a native rewrite)");
    }
    if (marker_dlss) {
        add_unique(out.unsupported_dependencies,
                   "NVIDIA NGX/Streamline (proprietary; requires the vendor runtime and driver support)");
    }
    if (marker_ffx) {
        add_unique(out.unsupported_dependencies,
                   "AMD FidelityFX runtime DLL (proprietary binary; the public SDK shaders can be rebuilt instead)");
    }
    if (marker_xess) {
        add_unique(out.unsupported_dependencies,
                   "Intel XeSS runtime (proprietary; requires the vendor runtime and driver support)");
    }
    if (marker_lossless || marker_optiscaler) {
        add_unique(out.unsupported_dependencies,
                   "Proprietary frame-generation/upscaling runtime (not redistributable and not loadable natively)");
    }
    if (windows_gui_or_com) {
        add_unique(out.unsupported_dependencies,
                   "Win32 GUI/COM/registry APIs (no native Linux ABI)");
    }
    if (report.has_clr) add_unique(out.unsupported_dependencies, ".NET/CLR runtime");
    if (report.format == BinaryFormat::PE32 || report.format == BinaryFormat::PE32Plus) {
        if (report.arch != BinaryArch::X64 && report.arch != BinaryArch::Arm64) {
            add_unique(out.unsupported_dependencies, "32-bit PE module (host runtime is 64-bit)");
        }
    }

    // ---- native alternatives --------------------------------------------------------------------------------------
    if (marker_reshade) {
        out.native_alternative = true;
        out.native_alternative_name =
            "EmblemWeave native post-processing (temperature, tint, vibrance, sharpening) and Vulkan layer manager; ReShade FX shader subset is not a full ReShade replacement";
    } else if (marker_dlss) {
        out.native_alternative = true;
        out.native_alternative_name = "TAAU / FSR 1 / NIS / MAKO spatial upscaling";
    } else if (marker_ffx) {
        out.native_alternative = true;
        out.native_alternative_name = "Native FSR 1 spatial upscaling and FidelityFX SDK source port";
    } else if (marker_xess) {
        out.native_alternative = true;
        out.native_alternative_name = "TAAU / FSR 1 / NIS spatial upscaling";
    } else if (marker_mako) {
        out.native_alternative = true;
        out.native_alternative_name = "MAKO spatial scaler (native)";
    } else if (marker_vkbasalt || marker_vkshade) {
        out.native_alternative = true;
        out.native_alternative_name = "EmblemWeave Vulkan layer manager and native post-processing";
    } else if (marker_lossless || marker_optiscaler) {
        out.native_alternative = true;
        out.native_alternative_name = "Native spatial upscaling; frame generation only when motion vectors are available";
    }

    // ---- classification -------------------------------------------------------------------------------------------
    const bool pe = report.format == BinaryFormat::PE32 || report.format == BinaryFormat::PE32Plus;
    const bool elf = report.format == BinaryFormat::ELF32 || report.format == BinaryFormat::ELF64;
    out.requires_windows = pe;
    out.requires_vendor_runtime = vendor_runtime;
    out.requires_injection = marker_reshade || marker_lossless || marker_optiscaler ||
                             contains(all, "reshaderegisteraddon") || contains(all, "reshadeunregisteraddon");
    out.source_recompile_possible =
        (vulkan || opengl || opengl_es) && !direct3d && !windows_gui_or_com && !report.has_clr;
    if ((marker_reshade || marker_vkbasalt || marker_vkshade || marker_mako || marker_ffx) && !direct3d &&
        !windows_gui_or_com) {
        out.source_recompile_possible = true;
    }

    if (report.format == BinaryFormat::Unknown || report.portability == Portability::InsufficientlyUnderstood) {
        out.classification = GraphicsClass::Unknown;
        out.classification_reason =
            report.portability_reason.empty()
                ? "the file is not a readable PE or ELF module; further investigation is required"
                : report.portability_reason + "; further investigation is required";
    } else if (elf) {
        if (report.arch != BinaryArch::Unknown && to_string(report.arch) != host_arch()) {
            out.classification = GraphicsClass::Unsupported;
            out.classification_reason = "ELF architecture " + std::string(to_string(report.arch)) +
                                        " does not match the host architecture " + host_arch() +
                                        "; rebuild from source for this host";
        } else if (out.is_graphics_module) {
            out.classification = GraphicsClass::NativeLinuxCompatible;
            out.classification_reason =
                "ELF shared object for the host architecture with a recognized graphics interface (" +
                join(out.graphics_apis.empty() ? out.integration_interfaces : out.graphics_apis) +
                "); it can be loaded by the native Linux runtime when its ABI matches";
        } else {
            out.classification = GraphicsClass::Unsupported;
            out.classification_reason =
                "ELF module has no recognized graphics API, runtime dependency or interface; it is not a graphics component";
        }
    } else if (pe) {
        if (report.has_clr) {
            out.classification = GraphicsClass::Unsupported;
            out.classification_reason =
                ".NET/CLR module; it is not a native graphics DLL and cannot be loaded by the native Linux runtime";
        } else if (report.arch != BinaryArch::X64 && report.arch != BinaryArch::Arm64) {
            out.classification = GraphicsClass::Unsupported;
            out.classification_reason =
                "32-bit PE module; the native 64-bit host cannot load it. A source rebuild is required.";
        } else if (marker_reshade) {
            out.classification = GraphicsClass::CompatibilityRuntime;
            out.classification_reason =
                "ReShade runtime/add-on module; it requires the ReShade host and Windows loader. Native post-processing covers colour/sharpening only; ReShade FX shader support is a separate compatibility subset.";
        } else if (marker_dlss || marker_ffx || marker_xess || marker_lossless || marker_optiscaler) {
            out.classification = GraphicsClass::PartiallyReproducible;
            out.classification_reason =
                "Proprietary vendor graphics module (" + join(out.integration_interfaces) +
                "); the DLL itself is not portable, but native alternatives cover part of its function: " +
                out.native_alternative_name;
        } else if (direct3d) {
            out.classification = GraphicsClass::CompatibilityRuntime;
            out.classification_reason =
                "Direct3D/DXGI module; the native Linux runtime cannot load it. DXVK/VKD3D inside a compatibility runtime can translate it, or the module needs a native rewrite.";
        } else if (vulkan || opengl || opengl_es) {
            if (windows_gui_or_com) {
                out.classification = GraphicsClass::CompatibilityRuntime;
                out.classification_reason =
                    "Vulkan/OpenGL module also depends on Win32 GUI/COM APIs; it needs a compatibility runtime or a source port to Linux.";
            } else {
                out.classification = GraphicsClass::SourcePortable;
                out.classification_reason =
                    "PE module uses Vulkan/OpenGL with only CRT/Win32 base imports; rebuild from source against the Linux loader. The PE binary itself is not loadable as an ELF shared object.";
            }
        } else if (marker_vkbasalt || marker_vkshade || marker_mako) {
            out.classification = GraphicsClass::PartiallyReproducible;
            out.classification_reason =
                "Known graphics project marker (" + join(out.integration_interfaces) +
                "); a native alternative exists, but the Windows binary itself is not loadable.";
        } else {
            out.classification = GraphicsClass::Unsupported;
            out.classification_reason =
                "PE module has no recognized graphics API dependency or interface; no native path is known.";
        }
    } else {
        out.classification = GraphicsClass::Unknown;
        out.classification_reason = "unrecognized binary format; further investigation is required";
    }

    // ---- actions and notes ----------------------------------------------------------------------------------------
    add_unique(out.actions, "Inspect the module's source and license before reusing any code or assets.");
    if (out.classification == GraphicsClass::NativeLinuxCompatible) {
        add_unique(out.actions, "Load the ELF module through the host's normal native plugin path and verify its ABI.");
    }
    if (out.classification == GraphicsClass::SourcePortable) {
        add_unique(out.actions, "Rebuild from source against the Linux Vulkan/OpenGL loader; do not try to load the PE file.");
    }
    if (out.classification == GraphicsClass::CompatibilityRuntime) {
        add_unique(out.actions,
                   "Use a compatibility runtime (Wine/Proton with DXVK/VKD3D) only if the user accepts it; native Linux launch never loads PE DLLs.");
    }
    if (out.classification == GraphicsClass::PartiallyReproducible) {
        add_unique(out.actions,
                   "Use the native alternative in Graphics (" + out.native_alternative_name +
                       "); do not redistribute the proprietary DLL or model files.");
    }
    if (out.classification == GraphicsClass::Unsupported) {
        add_unique(out.actions, "No native adapter is known; keep the feature disabled and report the module for investigation.");
    }
    if (out.classification == GraphicsClass::Unknown) {
        add_unique(out.actions, "Provide a valid PE/ELF module or more metadata; do not guess compatibility.");
    }
    if (marker_reshade) {
        add_unique(out.actions,
                   "Use EmblemWeave's native post-processing controls for colour and sharpening; check Vulkan layer conflicts before enabling a separate post-processing layer.");
    }
    if (marker_dlss || marker_ffx || marker_xess) {
        add_unique(out.actions,
                   "Select a native spatial upscaler (FSR 1/NIS/MAKO) or TAAU in Graphics; vendor frame generation is not claimed.");
    }
    if (marker_vkbasalt || marker_vkshade || marker_mako) {
        add_unique(out.actions,
                   "Check Graphics > Vulkan layers for conflicts and enable at most one post-processing layer per game.");
    }
    if (direct3d) {
        add_unique(out.actions,
                   "For a native Linux path, rewrite the effect/upscaler against Vulkan or use the runtime's built-in post-processing.");
    }

    add_unique(out.notes, "Static inspection only; the module was not executed.");
    if (pe) add_unique(out.notes, "PE modules are never loaded by EmblemWeave's native Linux runtime.");
    add_unique(out.notes, "Source availability and license are not proven by binary inspection.");
    add_unique(out.notes,
               "Frame generation is not claimed unless genuine interpolated frames are produced and verified with valid motion information.");
    if (!markers.empty()) add_unique(out.notes, "Marker strings found: " + join(markers) + ".");
    if (report.portability_reason.size() && report.portability != Portability::InsufficientlyUnderstood) {
        add_unique(out.notes, "Binary portability note: " + report.portability_reason);
    }

    return out;
}

GraphicsReport inspect_graphics_file(const std::string& path, const std::string& report_name) {
    GraphicsReport out;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        out.binary.file = report_name.empty() ? path : report_name;
        out.binary.portability = Portability::InsufficientlyUnderstood;
        out.binary.portability_reason = "file cannot be opened for inspection";
        out.classification = GraphicsClass::Unknown;
        out.classification_reason = "file cannot be opened for inspection; further investigation is required";
        out.actions.push_back("Check that the path exists and is readable.");
        out.notes.push_back("Static inspection only; the module was not executed.");
        return out;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff end = in.tellg();
    if (end <= 0) {
        out.binary.file = report_name.empty() ? path : report_name;
        out.binary.portability = Portability::InsufficientlyUnderstood;
        out.binary.portability_reason = "file is empty";
        out.classification = GraphicsClass::Unknown;
        out.classification_reason = "file is empty; further investigation is required";
        out.actions.push_back("Provide a non-empty PE or ELF module.");
        out.notes.push_back("Static inspection only; the module was not executed.");
        return out;
    }
    const size_t want = static_cast<size_t>(
        std::min<std::streamoff>(end, static_cast<std::streamoff>(64ull << 20)));
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(want);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(want));
    bytes.resize(static_cast<size_t>(in.gcount()));
    const std::string name = report_name.empty() ? path : report_name;
    out = analyze_graphics(inspect_binary(bytes, name), bytes);
    if (end > static_cast<std::streamoff>(64ull << 20)) {
        add_unique(out.notes, "Inspection was bounded to the first 64 MiB of the file.");
    }
    return out;
}

std::string to_json(const GraphicsReport& r) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"api_version\": " << kApiVersion << ",\n";
    out << "  \"file\": \"" << json_escape(r.binary.file) << "\",\n";
    out << "  \"format\": \"" << to_string(r.binary.format) << "\",\n";
    out << "  \"arch\": \"" << to_string(r.binary.arch) << "\",\n";
    out << "  \"is_dll\": " << (r.binary.is_dll ? "true" : "false") << ",\n";
    out << "  \"is_shared_object\": " << (r.binary.is_shared_object ? "true" : "false") << ",\n";
    out << "  \"has_clr\": " << (r.binary.has_clr ? "true" : "false") << ",\n";
    out << "  \"classification\": \"" << to_string(r.classification) << "\",\n";
    out << "  \"classification_reason\": \"" << json_escape(r.classification_reason) << "\",\n";
    out << "  \"source_recompile_possible\": " << (r.source_recompile_possible ? "true" : "false") << ",\n";
    out << "  \"native_alternative\": " << (r.native_alternative ? "true" : "false") << ",\n";
    out << "  \"native_alternative_name\": \"" << json_escape(r.native_alternative_name) << "\",\n";
    out << "  \"requires_windows\": " << (r.requires_windows ? "true" : "false") << ",\n";
    out << "  \"requires_vendor_runtime\": " << (r.requires_vendor_runtime ? "true" : "false") << ",\n";
    out << "  \"requires_injection\": " << (r.requires_injection ? "true" : "false") << ",\n";
    out << "  \"has_graphics_exports\": " << (r.has_graphics_exports ? "true" : "false") << ",\n";
    out << "  \"is_graphics_module\": " << (r.is_graphics_module ? "true" : "false") << ",\n";
    auto arr = [&out](const char* key, const std::vector<std::string>& values, bool last) {
        out << "  \"" << key << "\": [";
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) out << ", ";
            out << "\"" << json_escape(values[i]) << "\"";
        }
        out << "]" << (last ? "\n" : ",\n");
    };
    arr("graphics_apis", r.graphics_apis, false);
    arr("windows_apis", r.windows_apis, false);
    arr("runtime_dependencies", r.runtime_dependencies, false);
    arr("integration_interfaces", r.integration_interfaces, false);
    arr("portable_components", r.portable_components, false);
    arr("unsupported_dependencies", r.unsupported_dependencies, false);
    arr("actions", r.actions, false);
    arr("notes", r.notes, false);
    arr("exports", r.binary.exports, false);
    arr("imports", r.binary.imports, false);
    arr("dependencies", r.binary.dependencies, true);
    out << "}\n";
    return out.str();
}

}  // namespace trinity::compat
