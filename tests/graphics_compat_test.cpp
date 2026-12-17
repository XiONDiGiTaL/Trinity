// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the static graphics compatibility analyzer. All fixtures are synthetic table images, never executed.
#include "trinity/graphics_compat.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace compat = trinity::compat;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

bool has(const std::vector<std::string>& values, const std::string& needle) {
    for (const auto& v : values) {
        if (v.find(needle) != std::string::npos) return true;
    }
    return false;
}

void put16(std::string& b, size_t at, uint16_t v) {
    b[at] = static_cast<char>(v & 0xff);
    b[at + 1] = static_cast<char>((v >> 8) & 0xff);
}
void put32(std::string& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
}
void put64(std::string& b, size_t at, uint64_t v) {
    for (int i = 0; i < 8; ++i) b[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
}

/// Synthetic PE32/PE32+ DLL with one export and optionally one import. Table fixture only.
std::string make_pe(bool plus, const std::string& export_name, const std::string& dll, const std::string& func,
                    bool clr = false) {
    std::string img(0x600, '\0');
    img[0] = 'M';
    img[1] = 'Z';
    put32(img, 0x3c, 0x80);
    std::memcpy(&img[0x80], "PE\0\0", 4);
    put16(img, 0x84, plus ? 0x8664 : 0x14c);
    put16(img, 0x86, 1);
    put16(img, 0x94, plus ? 0xf0 : 0xe0);
    put16(img, 0x96, 0x2002);
    const size_t opt = 0x98;
    put16(img, opt, plus ? 0x20b : 0x10b);
    put32(img, opt + 16, 0x1000);
    if (plus) put64(img, opt + 24, 0x180000000ull);
    else put32(img, opt + 28, 0x10000000u);
    put32(img, opt + 32, 0x1000);
    put32(img, opt + 36, 0x200);
    put32(img, opt + 56, 0x2000);
    put32(img, opt + 60, 0x200);
    put16(img, opt + 68, 3);
    const size_t dirs = opt + (plus ? 112 : 96);
    put32(img, opt + (plus ? 108 : 92), 16);
    const size_t sec = opt + (plus ? 0xf0 : 0xe0);
    std::memcpy(&img[sec], ".rdata", 6);
    put32(img, sec + 8, 0x400);
    put32(img, sec + 12, 0x1000);
    put32(img, sec + 16, 0x400);
    put32(img, sec + 20, 0x200);
    put32(img, sec + 36, 0x40000040);
    auto rva_off = [](uint32_t rva) { return static_cast<size_t>(0x200 + (rva - 0x1000)); };
    if (!export_name.empty()) {
        put32(img, dirs, 0x1100);
        put32(img, dirs + 4, 0x80);
        const size_t exp = rva_off(0x1100);
        put32(img, exp + 12, 0x11c0);
        put32(img, exp + 16, 1);
        put32(img, exp + 20, 1);
        put32(img, exp + 24, 1);
        put32(img, exp + 28, 0x11d0);
        put32(img, exp + 32, 0x11e0);
        put32(img, exp + 36, 0x11e8);
        put32(img, rva_off(0x11d0), 0x1000);
        put32(img, rva_off(0x11e0), 0x11f0);
        put16(img, rva_off(0x11e8), 0);
        std::memcpy(&img[rva_off(0x11c0)], "Mod.dll", 8);
        std::memcpy(&img[rva_off(0x11f0)], export_name.data(), export_name.size());
    }
    if (!dll.empty()) {
        put32(img, dirs + 8, 0x1180);
        put32(img, dirs + 12, 0x40);
        const size_t desc = rva_off(0x1180);
        put32(img, desc, 0x1240);
        put32(img, desc + 12, 0x1220);
        put32(img, desc + 16, 0x1250);
        std::memcpy(&img[rva_off(0x1220)], dll.data(), dll.size());
        put64(img, rva_off(0x1240), 0x1260);
        put64(img, rva_off(0x1250), 0x1260);
        put16(img, rva_off(0x1260), 0);
        std::memcpy(&img[rva_off(0x1262)], func.data(), func.size());
    }
    if (clr) {
        put32(img, dirs + 14 * 8, 0x1300);
        put32(img, dirs + 14 * 8 + 4, 0x40);
    }
    return img;
}

compat::GraphicsReport analyze_pe(const std::string& bytes) {
    const std::vector<uint8_t> data(bytes.begin(), bytes.end());
    return compat::analyze_graphics(compat::inspect_binary(data, "fixture.dll"), data);
}

}  // namespace

int main() {
    // Invalid input is Unknown, never a guessed compatibility class.
    {
        const std::vector<uint8_t> junk = {'n', 'o', 'p', 'e'};
        const auto r = compat::analyze_graphics(compat::inspect_binary(junk, "junk.bin"), junk);
        check(r.classification == compat::GraphicsClass::Unknown, "invalid input is Unknown");
        check(r.actions.size() >= 1, "invalid input has an action");
        check(compat::to_json(r).find("\"classification\": \"unknown\"") != std::string::npos,
              "invalid JSON classification");
    }

    // Direct3D 11 DLL: needs a compatibility runtime, not native loading.
    {
        const auto r = analyze_pe(make_pe(true, "D3D11CreateDevice", "d3d11.dll", "D3D11CreateDevice"));
        check(r.classification == compat::GraphicsClass::CompatibilityRuntime, "D3D11 is compatibility-runtime");
        check(has(r.graphics_apis, "direct3d11"), "D3D11 API detected");
        check(r.requires_windows, "PE requires Windows");
        check(!r.source_recompile_possible, "D3D11 is not source-portable without rewrite");
        check(has(r.unsupported_dependencies, "Direct3D"), "D3D11 unsupported dependency named");
        check(has(r.portable_components, "DXVK/VKD3D"), "DXVK/VKD3D path named");
    }

    // Vulkan PE with only base Win32 imports: source-portable, never loadable as ELF.
    {
        const auto r = analyze_pe(make_pe(true, "vkGetInstanceProcAddr", "vulkan-1.dll", "vkCreateInstance"));
        check(r.classification == compat::GraphicsClass::SourcePortable, "Vulkan PE is source-portable");
        check(r.source_recompile_possible, "Vulkan PE can be rebuilt from source");
        check(has(r.graphics_apis, "vulkan"), "Vulkan API detected");
        check(has(r.integration_interfaces, "Vulkan layer"), "Vulkan layer interface detected");
        check(r.requires_windows, "PE still requires Windows loader");
        check(r.classification_reason.find("not loadable") != std::string::npos,
              "source-portable reason says PE is not loadable");
    }

    // ReShade add-on: requires the ReShade host; native post-processing is a partial alternative.
    {
        const auto r = analyze_pe(make_pe(true, "ReShadeRegisterAddon", "kernel32.dll", "LoadLibraryA"));
        check(r.classification == compat::GraphicsClass::CompatibilityRuntime, "ReShade is compatibility-runtime");
        check(r.requires_injection, "ReShade requires injection/host");
        check(r.native_alternative, "ReShade has a native alternative");
        check(r.native_alternative_name.find("post-processing") != std::string::npos,
              "ReShade native alternative names post-processing");
        check(has(r.integration_interfaces, "ReShade"), "ReShade interface detected");
        check(has(r.portable_components, "ReShade add-on ABI is not implemented"),
              "ReShade ABI limit is stated");
    }

    // DLSS/NGX: proprietary vendor runtime, partially reproducible with native upscalers.
    {
        const auto r = analyze_pe(make_pe(true, "NVNGX_Init", "nvngx.dll", "NVNGX_Init"));
        check(r.classification == compat::GraphicsClass::PartiallyReproducible, "DLSS is partially-reproducible");
        check(r.requires_vendor_runtime, "DLSS requires vendor runtime");
        check(r.native_alternative, "DLSS has native alternative");
        check(r.native_alternative_name.find("FSR 1") != std::string::npos, "DLSS alternative names FSR 1");
        check(has(r.unsupported_dependencies, "NVIDIA NGX"), "NGX unsupported dependency named");
    }

    // FSR/FidelityFX and XeSS follow the same honest partial-reproduction path.
    {
        const auto r = analyze_pe(make_pe(true, "ffxFsr2ContextCreate", "amd_fidelityfx_dx12.dll", "ffxFsr2ContextCreate"));
        check(r.classification == compat::GraphicsClass::PartiallyReproducible, "FSR is partially-reproducible");
        check(r.native_alternative_name.find("FSR 1") != std::string::npos, "FSR alternative names FSR 1");
    }
    {
        const auto r = analyze_pe(make_pe(true, "xessD3D12Init", "libxess.dll", "xessD3D12Init"));
        check(r.classification == compat::GraphicsClass::PartiallyReproducible, "XeSS is partially-reproducible");
        check(r.native_alternative_name.find("TAAU") != std::string::npos, "XeSS alternative names TAAU");
    }

    // 32-bit and CLR modules are unsupported, with a reason.
    {
        const auto r = analyze_pe(make_pe(false, "D3D11CreateDevice", "d3d11.dll", "D3D11CreateDevice"));
        check(r.classification == compat::GraphicsClass::Unsupported, "32-bit PE is unsupported");
        check(r.classification_reason.find("32-bit") != std::string::npos, "32-bit reason stated");
    }
    {
        const auto r = analyze_pe(make_pe(true, "D3D11CreateDevice", "d3d11.dll", "D3D11CreateDevice", true));
        check(r.classification == compat::GraphicsClass::Unsupported, "CLR PE is unsupported");
        check(r.classification_reason.find("CLR") != std::string::npos, "CLR reason stated");
    }

    // A PE with no graphics dependency is unsupported rather than mislabelled.
    // IsProcessorFeaturePresent contains "Present" and must not be reported as swap-chain presentation.
    {
        const auto r = analyze_pe(make_pe(true, "SomeExport", "kernel32.dll", "IsProcessorFeaturePresent"));
        check(r.classification == compat::GraphicsClass::Unsupported, "plain Win32 PE is unsupported");
        check(!has(r.integration_interfaces, "Swap-chain"), "IsProcessorFeaturePresent is not swap-chain presentation");
    }
    {
        const auto r = analyze_pe(make_pe(true, "SomeExport", "kernel32.dll", "LoadLibraryA"));
        check(r.classification == compat::GraphicsClass::Unsupported, "non-graphics PE is unsupported");
        check(!r.is_graphics_module, "non-graphics PE is not a graphics module");
    }

    // ELF classification: host-architecture graphics ELF is native; wrong arch and non-graphics ELF are unsupported.
    {
        compat::BinaryReport b;
        b.file = "libvk_layer.so";
        b.format = compat::BinaryFormat::ELF64;
        b.arch = compat::BinaryArch::X64;
        b.is_shared_object = true;
        b.exports = {"vkGetInstanceProcAddr", "vkNegotiateLoaderLayerInterfaceVersion"};
        b.dependencies = {"libvulkan.so.1"};
        b.portability = compat::Portability::NativeLinux;
        const auto r = compat::analyze_graphics(b);
        check(r.classification == compat::GraphicsClass::NativeLinuxCompatible, "graphics ELF is native");
        check(has(r.graphics_apis, "vulkan"), "ELF Vulkan API detected");
        check(r.has_graphics_exports, "ELF graphics exports detected");
    }
    {
        compat::BinaryReport b;
        b.file = "libother.so";
        b.format = compat::BinaryFormat::ELF64;
        b.arch = compat::BinaryArch::X64;
        b.is_shared_object = true;
        b.portability = compat::Portability::NativeLinux;
        const auto r = compat::analyze_graphics(b);
        check(r.classification == compat::GraphicsClass::Unsupported, "non-graphics ELF is unsupported");
    }
    {
        compat::BinaryReport b;
        b.file = "libarm.so";
        b.format = compat::BinaryFormat::ELF64;
        b.arch = compat::BinaryArch::Arm64;
        b.is_shared_object = true;
        b.exports = {"vkGetInstanceProcAddr"};
        b.portability = compat::Portability::NativeLinux;
        const auto r = compat::analyze_graphics(b);
        if (compat::host_arch() != "arm64") {
            check(r.classification == compat::GraphicsClass::Unsupported, "wrong-arch ELF is unsupported");
            check(r.classification_reason.find("architecture") != std::string::npos, "wrong-arch reason stated");
        }
    }

    // JSON is stable and carries the actionable fields.
    {
        const auto r = analyze_pe(make_pe(true, "D3D11CreateDevice", "d3d11.dll", "D3D11CreateDevice"));
        const std::string json = compat::to_json(r);
        check(json.find("\"classification\": \"compatibility-runtime\"") != std::string::npos, "JSON classification");
        check(json.find("\"classification_reason\":") != std::string::npos, "JSON reason");
        check(json.find("\"graphics_apis\": [\"direct3d11\"]") != std::string::npos, "JSON graphics APIs");
        check(json.find("\"actions\": [") != std::string::npos, "JSON actions");
        check(json.find("\"notes\": [") != std::string::npos, "JSON notes");
        check(json.find("\"requires_windows\": true") != std::string::npos, "JSON requires_windows");
    }

    // All seven class names are stable.
    check(std::string(compat::to_string(compat::GraphicsClass::NativeLinuxCompatible)) == "native-linux-compatible",
          "class name native");
    check(std::string(compat::to_string(compat::GraphicsClass::SourcePortable)) == "source-portable",
          "class name source-portable");
    check(std::string(compat::to_string(compat::GraphicsClass::AdapterCompatible)) == "adapter-compatible",
          "class name adapter-compatible");
    check(std::string(compat::to_string(compat::GraphicsClass::CompatibilityRuntime)) == "compatibility-runtime",
          "class name compatibility-runtime");
    check(std::string(compat::to_string(compat::GraphicsClass::PartiallyReproducible)) == "partially-reproducible",
          "class name partially-reproducible");
    check(std::string(compat::to_string(compat::GraphicsClass::Unsupported)) == "unsupported", "class name unsupported");
    check(std::string(compat::to_string(compat::GraphicsClass::Unknown)) == "unknown", "class name unknown");

    if (failures) {
        std::fprintf(stderr, "%d graphics compat check(s) failed\n", failures);
        return 1;
    }
    std::printf("graphics compat: all checks passed\n");
    return 0;
}
