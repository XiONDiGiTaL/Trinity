// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the compatibility engine: the format parsers, the classification of real package shapes, and the refusals.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "trinity/compat.h"

namespace compat = trinity::compat;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++failures;
    }
}

void check_eq(const std::string& got, const std::string& want, const std::string& what) {
    if (got != want) {
        std::printf("FAIL %s: got \"%s\", want \"%s\"\n", what.c_str(), got.c_str(), want.c_str());
        ++failures;
    }
}

fs::path scratch() {
    fs::path dir = fs::temp_directory_path() / "trinity-compat-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_file(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::vector<uint8_t> bytes_of(const std::string& text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

/// Bytes from explicit values. A string literal cannot carry them: `\x04AB` is one escape, not a byte and two letters.
std::string bytes(std::initializer_list<int> values) {
    std::string out;
    for (int value : values) out.push_back(static_cast<char>(value));
    return out;
}

/// A one-record IPS patch: header, offset 0x10, four bytes, EOF.
std::string ips_patch() {
    return bytes({'P', 'A', 'T', 'C', 'H', 0x00, 0x00, 0x10, 0x00, 0x04, 'A', 'B', 'C', 'D', 'E', 'O', 'F'});
}

/// A DLL-shaped file that carries a mod entry point name, as the export table would.
std::string fake_module(const std::string& entry) {
    std::string data = "MZ";
    data.append(200, '\0');
    data += entry;
    data.append(64, '\0');
    return data;
}

// ---- format parsers ---------------------------------------------------------------------------------------------------

void test_ips() {
    // PATCH, one record at 0x10 of 4 bytes, EOF. The length is explicit: a std::string built from a literal stops at
    // the first NUL byte.
    const compat::IpsPatch parsed = compat::parse_ips(bytes_of(ips_patch()));
    check(parsed.valid, "an IPS patch with one record is valid");
    check(parsed.records == 1, "the IPS patch has one record");
    check(parsed.bytes == 4, "the IPS patch writes four bytes");
    check(!parsed.wide, "a PATCH header is not IPS32");

    const std::string short_record = bytes({'P', 'A', 'T', 'C', 'H', 0x00, 0x00, 0x10, 0x00, 0x04, 'A', 'B'});
    const compat::IpsPatch truncated = compat::parse_ips(bytes_of(short_record));
    check(!truncated.valid, "a truncated IPS record is refused");
    check(!truncated.error.empty(), "a truncated IPS record names the problem");

    const compat::IpsPatch garbage = compat::parse_ips(bytes_of("hello"));
    check(!garbage.valid, "a file that is not an IPS patch is refused");

    // IPS32: four-byte offsets.
    const std::string wide = bytes({'I', 'P', 'S', '3', '2', 0x00, 0x00, 0x00, 0x20, 0x00, 0x02, 'X', 'Y'});
    const compat::IpsPatch parsed_wide = compat::parse_ips(bytes_of(wide));
    check(parsed_wide.valid, "an IPS32 patch is valid");
    check(parsed_wide.wide, "an IPS32 patch is marked wide");
    check(parsed_wide.bytes == 2, "the IPS32 patch writes two bytes");
}

void test_pchtxt() {
    const std::string text =
        "@nsobid-DB93B0125F4850601D61C3EDDE012F8EB2ECFE77\n"
        "@flag offset_shift 0x100\n"
        "// a comment\n"
        "0123456789ABCDEF 00 01 02 03\n"
        "0123456789ABCDEF 04 05\n";
    const compat::PchtxtPatch parsed = compat::parse_pchtxt(text);
    check(parsed.valid, "a PCHTXT patch is valid");
    check_eq(parsed.build, "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77", "the PCHTXT build id is read");
    check(parsed.records == 2, "the PCHTXT patch has two records");
    check(parsed.bytes == 6, "the PCHTXT patch writes six bytes");

    const compat::PchtxtPatch no_header = compat::parse_pchtxt("0123456789ABCDEF 00\n");
    check(!no_header.valid, "a PCHTXT file with no header is refused");

    const compat::PchtxtPatch no_records = compat::parse_pchtxt("@nsobid-DB93B0125F4850601D61C3EDDE012F8EB2ECFE77\n");
    check(!no_records.valid, "a PCHTXT file with no records is refused");
}

void test_helpers() {
    check(compat::has_mod_entry(bytes_of(fake_module("nxp_get_plugin"))), "nxp_get_plugin is a mod entry point");
    check(compat::has_mod_entry(bytes_of(fake_module("nxmod_init"))), "nxmod_init is a mod entry point");
    check(!compat::has_mod_entry(bytes_of(fake_module("DllMain"))), "DllMain alone is not a mod entry point");
    check_eq(compat::build_from_name("exefs/DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips"),
             "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77", "a build id is read from a patch name");
    check(compat::build_from_name("exefs/main.ips").empty(), "a name without a build id gives none");
}

// ---- package shapes ----------------------------------------------------------------------------------------------------

void test_romfs_only() {
    const fs::path root = scratch() / "RomfsMod";
    write_file(root / "romfs" / "GameData" / "Variable.bin", "12345678");
    write_file(root / "README.txt", "a mod");
    const compat::Package package = compat::analyze(root.string());
    check(package.installable, "a RomFS package is installable");
    check(package.status == compat::Status::Direct, "a RomFS package installs as it is");
    check(package.platform == compat::Platform::Switch, "a RomFS package is Switch content");
    check(package.files == 2, "both files are counted");
}

void test_mixed_package() {
    const fs::path root = scratch() / "Mixed";
    write_file(root / "romfs" / "GameData" / "Item.bin", "abcd");
    write_file(root / "exefs" / "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips", ips_patch());
    write_file(root / "exefs" / "CodeMod.dll", fake_module("nxmod_init"));
    const compat::Package package = compat::analyze(root.string());
    check(package.installable, "a mixed package is installable");
    check(package.status == compat::Status::RuntimeIntegration, "a mixed package takes the most demanding part");
    check(package.components.size() >= 3, "a mixed package reports every part");
    check_eq(package.target_build, "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77", "the patch build is the package build");
    bool saw_patch = false, saw_code = false, saw_romfs = false;
    for (const auto& c : package.components) {
        if (c.kind == compat::ComponentKind::ExeFsPatch) saw_patch = c.needs_build;
        if (c.kind == compat::ComponentKind::ExeFsCode) saw_code = c.needs_runtime;
        if (c.kind == compat::ComponentKind::RomFs) saw_romfs = true;
    }
    check(saw_patch, "the patch needs the build");
    check(saw_code, "the code mod needs the runtime");
    check(saw_romfs, "the RomFS part is reported");
}

void test_build_mismatch() {
    const fs::path root = scratch() / "OtherBuild";
    write_file(root / "exefs" / "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips", ips_patch());
    compat::AnalyzeOptions options;
    options.host_build = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    const compat::Package package = compat::analyze(root.string(), options);
    check(!package.installable, "a patch for another build is not installable");
    check(package.status == compat::Status::Unsupported, "a patch for another build is unsupported");
    bool named = false;
    for (const auto& line : package.unsupported) {
        if (line.find("AAAAAAAA") != std::string::npos) named = true;
    }
    check(named, "the refusal names the host build");
}

void test_atmosphere_layout() {
    const fs::path root = scratch() / "Atmosphere";
    write_file(root / "atmosphere" / "contents" / "0100ABC000000000" / "romfs" / "GameData" / "Item.bin", "abcd");
    const compat::Package package = compat::analyze(root.string());
    check(package.installable, "an Atmosphere layout is installable");
    check(package.status == compat::Status::Preparation, "an Atmosphere layout needs preparation");
    bool normalise = false;
    for (const auto& line : package.conversions) {
        if (line.find("normalise") != std::string::npos) normalise = true;
    }
    check(normalise, "the conversion to romfs/ is named");
}

void test_emulator_only() {
    const fs::path root = scratch() / "EmulatorOnly";
    write_file(root / "exefs" / "Plugin.nro", "NRO0");
    write_file(root / "install.bat", "@echo off\n");
    const compat::Package package = compat::analyze(root.string());
    check(!package.installable, "an emulator-only package is not installable");
    check(package.status == compat::Status::NativePortRequired, "an NRO plugin needs a native port");
    check(package.platform == compat::Platform::Emulator, "the package is emulator content");
    check(package.unsupported.size() >= 2, "both refusals are reported");
    bool saw_plugin = false, saw_script = false;
    for (const auto& c : package.components) {
        if (c.kind == compat::ComponentKind::EmulatorPlugin) saw_plugin = true;
        if (c.kind == compat::ComponentKind::EmulatorScript) saw_script = true;
    }
    check(saw_plugin && saw_script, "an NRO plugin and a script stay separate components");
}

void test_plugin_manifest() {
    const fs::path good = scratch() / "PluginGood";
    write_file(good / "plugin.json",
               "{\"schema\":1,\"id\":\"org.example.mod\",\"version\":\"1.2.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"capabilities\":[\"nxp.ui\"],\"entry\":{\"windows\":\"Mod.dll\"}}");
    write_file(good / "exefs" / "Mod.dll", fake_module("nxp_get_plugin"));
    compat::AnalyzeOptions options;
    options.host_id = "emblemweave";
    const compat::Package package = compat::analyze(good.string(), options);
    check(package.installable, "a plugin package with its module is installable");
    check(package.status == compat::Status::RuntimeIntegration, "a plugin package needs the runtime");
    check_eq(package.version, "1.2.0", "the manifest version is read");
    check(package.capabilities.size() == 1, "the manifest capabilities are read");

    const fs::path wrong_abi = scratch() / "PluginAbi";
    write_file(wrong_abi / "plugin.json",
               "{\"id\":\"org.example.mod\",\"version\":\"1.0.0\",\"abi\":{\"min\":7,\"max\":7},"
               "\"hosts\":[\"emblemweave\"],\"entry\":{\"windows\":\"Mod.dll\"}}");
    write_file(wrong_abi / "exefs" / "Mod.dll", fake_module("nxp_get_plugin"));
    const compat::Package abi = compat::analyze(wrong_abi.string(), options);
    bool abi_named = false;
    for (const auto& line : abi.unsupported) {
        if (line.find("NXP ABI") != std::string::npos) abi_named = true;
    }
    check(abi_named, "a plugin for another ABI is refused with the range");
    bool plugin_unsupported = false;
    for (const auto& c : abi.components) {
        if (c.kind == compat::ComponentKind::NativePlugin && c.status == compat::Status::Unsupported) plugin_unsupported = true;
    }
    check(plugin_unsupported, "the plugin part of a mismatched package is unsupported");

    const fs::path missing = scratch() / "PluginMissing";
    write_file(missing / "plugin.json",
               "{\"id\":\"org.example.mod\",\"version\":\"1.0.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"entry\":{\"windows\":\"Mod.dll\"}}");
    const compat::Package absent = compat::analyze(missing.string(), options);
    check(!absent.installable, "a manifest with no module is not installable");
}

void test_unsafe_link() {
    const fs::path root = scratch() / "Link";
    write_file(root / "romfs" / "GameData" / "Item.bin", "abcd");
    std::error_code ec;
    fs::create_symlink("/etc/passwd", root / "romfs" / "escape", ec);
    if (ec) {
        std::printf("SKIP symbolic links are not available here\n");
        return;
    }
    const compat::Package package = compat::analyze(root.string());
    bool skipped = false;
    for (const auto& line : package.notes) {
        if (line.find("skipped a link") != std::string::npos) skipped = true;
    }
    check(skipped, "a link out of the package is skipped and reported");
    check(package.installable, "the rest of the package is still usable");
}

void test_empty_and_missing() {
    const fs::path empty = scratch() / "Empty";
    fs::create_directories(empty);
    const compat::Package package = compat::analyze(empty.string());
    check(!package.installable, "an empty folder is not installable");
    check(package.status == compat::Status::Unsupported, "an empty folder is unsupported");

    const compat::Package missing = compat::analyze((scratch() / "Nope").string());
    check(!missing.installable, "a missing folder is not installable");
    check(!missing.unsupported.empty(), "a missing folder says why");
}

void test_json() {
    const fs::path root = scratch() / "Json";
    write_file(root / "romfs" / "GameData" / "Item.bin", "abcd");
    const compat::Package package = compat::analyze(root.string());
    const std::string json = compat::to_json(package);
    check(json.find("\"status\": \"direct\"") != std::string::npos, "the JSON carries the status");
    check(json.find("\"installable\": true") != std::string::npos, "the JSON carries installability");
    check(json.find("\"components\"") != std::string::npos, "the JSON carries the components");
    check(json.find("\"api_version\": 1") != std::string::npos, "the JSON carries the API version");
}

// ---- synthetic binaries and host artifact selection ---------------------------------------------------------------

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

/// A synthetic PE32/PE32+ DLL with one export and optionally one import. It is a table fixture, not a runnable image.
std::string make_pe(bool plus, const std::string& export_name, const std::string& dll, const std::string& func,
                    bool clr = false) {
    std::string img(0x600, '\0');
    img[0] = 'M';
    img[1] = 'Z';
    put32(img, 0x3c, 0x80);
    std::memcpy(&img[0x80], "PE\0\0", 4);
    put16(img, 0x84, plus ? 0x8664 : 0x14c);   // machine
    put16(img, 0x86, 1);                        // sections
    put16(img, 0x94, plus ? 0xf0 : 0xe0);       // optional header size
    put16(img, 0x96, 0x2002);                   // executable image | DLL
    const size_t opt = 0x98;
    put16(img, opt, plus ? 0x20b : 0x10b);
    put32(img, opt + 16, 0x1000);               // entry RVA
    if (plus) put64(img, opt + 24, 0x180000000ull);
    else put32(img, opt + 28, 0x10000000u);
    put32(img, opt + 32, 0x1000);
    put32(img, opt + 36, 0x200);
    put32(img, opt + 56, 0x2000);               // SizeOfImage
    put32(img, opt + 60, 0x200);                // SizeOfHeaders
    put16(img, opt + 68, 3);                    // console subsystem
    const size_t dirs = opt + (plus ? 112 : 96);
    put32(img, opt + (plus ? 108 : 92), 16);    // NumberOfRvaAndSizes
    const size_t sec = opt + (plus ? 0xf0 : 0xe0);
    std::memcpy(&img[sec], ".rdata", 6);
    put32(img, sec + 8, 0x400);
    put32(img, sec + 12, 0x1000);               // VirtualAddress
    put32(img, sec + 16, 0x400);
    put32(img, sec + 20, 0x200);                // PointerToRawData
    put32(img, sec + 36, 0x40000040);
    auto rva_off = [](uint32_t rva) { return static_cast<size_t>(0x200 + (rva - 0x1000)); };
    if (!export_name.empty()) {
        put32(img, dirs, 0x1100);
        put32(img, dirs + 4, 0x80);
        const size_t exp = rva_off(0x1100);
        put32(img, exp + 12, 0x11c0);           // Name RVA
        put32(img, exp + 16, 1);                // Base
        put32(img, exp + 20, 1);                // NumberOfFunctions
        put32(img, exp + 24, 1);                // NumberOfNames
        put32(img, exp + 28, 0x11d0);           // AddressOfFunctions
        put32(img, exp + 32, 0x11e0);           // AddressOfNames
        put32(img, exp + 36, 0x11e8);           // AddressOfNameOrdinals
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
        put32(img, desc, 0x1240);               // OriginalFirstThunk
        put32(img, desc + 12, 0x1220);          // Name
        put32(img, desc + 16, 0x1250);          // FirstThunk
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

/// A synthetic ELF64 x64 shared object with `.dynsym` exports and a `.comment` compiler string.
std::string make_elf64() {
    std::string img(0x420, '\0');
    img[0] = 0x7f;
    img[1] = 'E';
    img[2] = 'L';
    img[3] = 'F';
    img[4] = 2;   // ELFCLASS64
    img[5] = 1;   // little endian
    img[6] = 1;
    put16(img, 16, 3);    // ET_DYN
    put16(img, 18, 62);   // EM_X86_64
    put32(img, 20, 1);
    put64(img, 40, 0x100);   // e_shoff
    put16(img, 52, 64);
    put16(img, 58, 64);      // e_shentsize
    put16(img, 60, 5);       // e_shnum
    put16(img, 62, 1);       // e_shstrndx = .shstrtab
    const std::string shstr("\0.shstrtab\0.dynstr\0.dynsym\0.comment\0", 36);
    const std::string dynstr("\0nxmod_init\0nxp_get_plugin\0", 27);
    std::memcpy(&img[0x300], shstr.data(), shstr.size());
    std::memcpy(&img[0x340], dynstr.data(), dynstr.size());
    // Two defined global functions: nxmod_init at .dynstr+1, nxp_get_plugin at .dynstr+12.
    put32(img, 0x380 + 24, 1);
    img[0x380 + 24 + 4] = 0x12;   // STB_GLOBAL | STT_FUNC
    put16(img, 0x380 + 24 + 6, 1);
    put32(img, 0x380 + 48, 12);
    img[0x380 + 48 + 4] = 0x12;
    put16(img, 0x380 + 48 + 6, 1);
    static const char kComment[] = "GCC: (GNU) 14.2.0";
    const std::string comment(kComment, sizeof(kComment));
    std::memcpy(&img[0x3d0], comment.data(), comment.size());
    auto sh = [&](int i) { return static_cast<size_t>(0x100 + i * 64); };
    auto set_sh = [&](int i, uint32_t name, uint32_t type, uint64_t off, uint64_t sz, uint32_t link,
                      uint64_t entsize) {
        const size_t h = sh(i);
        put32(img, h, name);
        put32(img, h + 4, type);
        put64(img, h + 24, off);
        put64(img, h + 32, sz);
        put32(img, h + 40, link);
        put64(img, h + 48, 1);
        put64(img, h + 56, entsize);
    };
    set_sh(1, 1, 3, 0x300, shstr.size(), 0, 0);       // .shstrtab
    set_sh(2, 11, 3, 0x340, dynstr.size(), 0, 0);     // .dynstr
    set_sh(3, 19, 11, 0x380, 72, 2, 24);              // .dynsym
    set_sh(4, 27, 1, 0x3d0, comment.size(), 0, 0);    // .comment
    return img;
}

const compat::Component* component_with(const compat::Package& p, const std::string& file) {
    for (const auto& c : p.components) {
        for (const auto& f : c.files) if (f == file) return &c;
    }
    return nullptr;
}

void test_binary_fixtures() {
    const std::vector<uint8_t> pe32 = bytes_of(make_pe(false, "nxmod_init", "KERNEL32.dll", "GetTickCount64"));
    const compat::BinaryReport r32 = compat::inspect_binary(pe32, "exefs/Mod32.dll");
    check(r32.format == compat::BinaryFormat::PE32, "PE32 magic is recognized");
    check(r32.arch == compat::BinaryArch::X86, "PE32 i386 machine is recognized");
    check(r32.is_dll, "PE32 DLL characteristic is read");
    check_eq(r32.subsystem, "windows-console", "PE32 subsystem is read");
    check(r32.exports.size() == 1 && r32.exports[0] == "nxmod_init", "PE32 exports are enumerated");
    check(r32.dependencies.size() == 1 && r32.dependencies[0] == "KERNEL32.dll", "PE32 imports enumerate DLLs");
    check(r32.imports.size() == 1 && r32.imports[0] == "KERNEL32.dll!GetTickCount64", "PE32 imports enumerate functions");
    check(r32.portability == compat::Portability::FundamentallyIncompatible, "a 32-bit PE DLL is not executable on the 64-bit runtime");
    check(!r32.unsupported.empty(), "the PE32 refusal names the blocker");

    const std::vector<uint8_t> pe64 = bytes_of(make_pe(true, "nxmod_init", "KERNEL32.dll", "GetTickCount64"));
    const compat::BinaryReport r64 = compat::inspect_binary(pe64, "exefs/Mod64.dll");
    check(r64.format == compat::BinaryFormat::PE32Plus, "PE32+ magic is recognized");
    check(r64.arch == compat::BinaryArch::X64, "PE32+ x64 machine is recognized");
    check(r64.exports.size() == 1 && r64.exports[0] == "nxmod_init", "PE32+ exports are enumerated");
    check(r64.imports.size() == 1 && r64.imports[0] == "KERNEL32.dll!GetTickCount64", "PE32+ imports are enumerated");
    check(r64.portability == compat::Portability::ShimCompatible, "a kernel32-only x64 mod is shim-compatible by source rebuild");
    check(r64.missing_shim_imports.empty(), "a covered kernel32 import has no missing shim API");

    const compat::BinaryReport missing = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "KERNEL32.dll", "CreateFileW")), "exefs/FileMod.dll");
    check(missing.portability == compat::Portability::SourceRecompile,
          "a kernel32 import without a shim function needs a source port");
    check(missing.missing_shim_imports.size() == 1 && missing.missing_shim_imports[0] == "KERNEL32.dll!CreateFileW",
          "the missing Win32 API is named");
    check(missing.portability_reason.find("CreateFileW") != std::string::npos, "the portability reason names the missing API");
    check(!missing.unsupported.empty(), "the missing shim API is listed as a blocker");

    const compat::BinaryReport static_xinput = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "XINPUT1_4.dll", "XInputGetState")), "exefs/Pad.dll");
    check(static_xinput.portability == compat::Portability::ShimCompatible,
          "a static XInputGetState import is covered by the shim header and export");
    check(static_xinput.missing_shim_imports.empty(), "static XInputGetState has no missing shim API");

    const compat::BinaryReport crt_ok = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "UCRTBASE.dll", "memcpy")), "exefs/Crt.dll");
    check(crt_ok.portability == compat::Portability::ShimCompatible, "a standard CRT function is supplied on rebuild");

    const compat::BinaryReport crt_windows = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "UCRTBASE.dll", "_wfopen")), "exefs/WideFile.dll");
    check(crt_windows.portability == compat::Portability::SourceRecompile,
          "a Windows-only CRT API needs a source port");
    check(crt_windows.missing_shim_imports.size() == 1 && crt_windows.missing_shim_imports[0] == "UCRTBASE.dll!_wfopen",
          "the Windows-only CRT API is named");

    const compat::BinaryReport gui = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "USER32.dll", "MessageBoxA")), "exefs/Gui.dll");
    check(gui.portability == compat::Portability::BlockedWindowsSpecific, "a USER32 MessageBoxA import is blocked");
    check(gui.portability_reason.find("32.dll") != std::string::npos, "the blocked DLL is named");

    const compat::BinaryReport keys = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "USER32.dll", "GetAsyncKeyState")), "exefs/Keys.dll");
    check(keys.portability == compat::Portability::ShimCompatible, "the limited USER32 input subset is shim-compatible");

    const compat::BinaryReport missing_user32 = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "USER32.dll", "GetKeyState")), "exefs/KeysLegacy.dll");
    check(missing_user32.portability == compat::Portability::SourceRecompile,
          "an unimplemented USER32 input API needs a source port");
    check(missing_user32.missing_shim_imports.size() == 1 &&
              missing_user32.missing_shim_imports[0] == "USER32.dll!GetKeyState",
          "the missing USER32 input API is listed");

    const compat::BinaryReport clr = compat::inspect_binary(
        bytes_of(make_pe(true, "nxmod_init", "KERNEL32.dll", "GetTickCount64", true)), "exefs/Managed.dll");
    check(clr.has_clr, "the CLR directory is detected");
    check(clr.portability == compat::Portability::BlockedWindowsSpecific, "managed .NET assemblies are blocked");
    check(clr.portability_reason.find(".NET") != std::string::npos, "the .NET blocker is named");

    const compat::BinaryReport no_entry = compat::inspect_binary(
        bytes_of(make_pe(true, "", "KERNEL32.dll", "GetTickCount64")), "exefs/NoEntry.dll");
    check(no_entry.portability == compat::Portability::BlockedWindowsSpecific, "a DLL with no mod entry is blocked");

    const compat::BinaryReport truncated = compat::inspect_binary(bytes_of("MZ"), "exefs/Short.dll");
    check(truncated.portability == compat::Portability::InsufficientlyUnderstood, "a short PE file is insufficiently understood");
    std::vector<uint8_t> short_elf = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    const compat::BinaryReport short_elf_report = compat::inspect_binary(short_elf, "lib/Short.so");
    check(short_elf_report.portability == compat::Portability::InsufficientlyUnderstood, "a short ELF header is insufficiently understood");
    check(short_elf_report.format == compat::BinaryFormat::Unknown, "a short ELF header is not given a format");
    std::vector<uint8_t> elf60(60, 0);
    elf60[0] = 0x7f; elf60[1] = 'E'; elf60[2] = 'L'; elf60[3] = 'F'; elf60[4] = 2; elf60[5] = 1;
    const compat::BinaryReport elf60_report = compat::inspect_binary(elf60, "lib/Truncated.so");
    check(elf60_report.portability == compat::Portability::InsufficientlyUnderstood, "a truncated ELF64 header is insufficiently understood");

    const std::vector<uint8_t> elf = bytes_of(make_elf64());
    const compat::BinaryReport er = compat::inspect_binary(elf, "exefs/Mod.so");
    check(er.format == compat::BinaryFormat::ELF64, "ELF64 magic is recognized");
    check(er.arch == compat::BinaryArch::X64, "ELF64 x64 machine is recognized");
    check(er.is_shared_object, "ELF ET_DYN is a shared object");
    check(er.portability == compat::Portability::NativeLinux, "an ELF64 shared object is native-linux");
    check(er.exports.size() == 2 && er.exports[0] == "nxmod_init", "ELF dynamic symbol exports are enumerated");
    check_eq(er.compiler, "GCC", "the ELF .comment compiler hint is read");
    bool dynsym_section = false, comment_section = false, garbage = false;
    for (const auto& sec : er.sections) {
        if (sec == ".dynsym") dynsym_section = true;
        if (sec == ".comment") comment_section = true;
        if (sec.find("?") != std::string::npos) garbage = true;
    }
    check(dynsym_section && comment_section, "ELF section names come from .shstrtab");
    check(!garbage, "ELF section names are not read from raw section bytes");

    const fs::path file = scratch() / "probe.dll";
    write_file(file, make_pe(true, "nxmod_init", "KERNEL32.dll", "GetTickCount64"));
    const compat::BinaryReport from_file = compat::inspect_file(file.string());
    check(from_file.format == compat::BinaryFormat::PE32Plus, "inspect_file reads a PE32+ file without executing it");
    check(from_file.portability == compat::Portability::ShimCompatible, "inspect_file classifies the file");
}

void test_artifact_selection() {
    const std::string pe = make_pe(true, "nxmod_init", "KERNEL32.dll", "GetTickCount64");
    const std::string elf = make_elf64();

    const fs::path dual = scratch() / "Dual";
    write_file(dual / "exefs" / "Dual.dll", pe);
    write_file(dual / "exefs" / "Dual.so", elf);
    compat::AnalyzeOptions linux_x64;
    linux_x64.host_platform = "linux";
    linux_x64.host_arch = "x64";
    const compat::Package dual_lin = compat::analyze(dual.string(), linux_x64);
    check(dual_lin.installable, "a dual-platform package is installable on Linux");
    check(dual_lin.status == compat::Status::RuntimeIntegration, "the Linux package needs the runtime");
    check_eq(dual_lin.selected_artifact, "exefs/Dual.so", "Linux selects the ELF shared object");
    const compat::Component* so = component_with(dual_lin, "exefs/Dual.so");
    const compat::Component* dll = component_with(dual_lin, "exefs/Dual.dll");
    check(so && so->selected && so->platform == "linux" && so->binary_format == "elf64" && so->portability == "native-linux",
          "the selected Linux component carries format, platform and portability");
    check(dll && !dll->selected && dll->platform == "windows", "the Windows artifact is kept but not selected on Linux");
    check(dual_lin.binaries.size() == 2, "both binaries are reported in the package");

    compat::AnalyzeOptions win_x64 = linux_x64;
    win_x64.host_platform = "windows";
    const compat::Package dual_win = compat::analyze(dual.string(), win_x64);
    check(dual_win.installable, "the dual-platform package is installable on Windows");
    check_eq(dual_win.selected_artifact, "exefs/Dual.dll", "Windows selects the DLL");

    const fs::path dll_only = scratch() / "WindowsOnly";
    write_file(dll_only / "exefs" / "Only.dll", pe);
    const compat::Package only_lin = compat::analyze(dll_only.string(), linux_x64);
    check(!only_lin.installable, "a DLL-only package is not installable on Linux");
    check(only_lin.status == compat::Status::NativePortRequired, "a shim-compatible DLL needs a native Linux port");
    check(only_lin.selected_artifact.empty(), "no artifact is selected for a DLL-only package on Linux");
    bool named = false;
    for (const auto& line : only_lin.unsupported) {
        if (line.find("Windows DLLs cannot be loaded") != std::string::npos) named = true;
    }
    check(named, "the Linux refusal explains why the DLL cannot load");

    const fs::path gui_only = scratch() / "GuiOnly";
    write_file(gui_only / "exefs" / "Gui.dll", make_pe(true, "nxmod_init", "USER32.dll", "MessageBoxA"));
    const compat::Package gui_lin = compat::analyze(gui_only.string(), linux_x64);
    check(!gui_lin.installable && gui_lin.status == compat::Status::Unsupported, "a GUI-blocked DLL is unsupported on Linux");

    const fs::path elf_only = scratch() / "ElfOnly";
    write_file(elf_only / "exefs" / "Elf.so", elf);
    compat::AnalyzeOptions linux_arm;
    linux_arm.host_platform = "linux";
    linux_arm.host_arch = "arm64";
    const compat::Package arm = compat::analyze(elf_only.string(), linux_arm);
    check(!arm.installable, "an x64 .so is not installable on Linux ARM64");
    check(arm.status == compat::Status::NativePortRequired, "an architecture mismatch needs a port for that architecture");
    bool arch_named = false;
    for (const auto& line : arm.unsupported) {
        if (line.find("linux/arm64") != std::string::npos) arch_named = true;
    }
    check(arch_named, "the architecture mismatch names the host architecture");

    const compat::Package elf_lin = compat::analyze(elf_only.string(), linux_x64);
    check(elf_lin.installable && elf_lin.selected_artifact == "exefs/Elf.so", "an ELF64 .so is selected on Linux x64");
}

void test_plugin_multiplatform_manifest() {
    const fs::path root = scratch() / "PluginMulti";
    write_file(root / "plugin.json",
               "{\"schema\":1,\"id\":\"org.example.multi\",\"version\":\"1.0.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"capabilities\":[\"nxp.ui\"],"
               "\"entry\":{\"windows\":\"Mod.dll\",\"linux\":\"lib/Mod.so\"}}");
    write_file(root / "exefs" / "Mod.dll", make_pe(true, "nxp_get_plugin", "KERNEL32.dll", "GetTickCount64"));
    write_file(root / "lib" / "Mod.so", make_elf64());
    compat::AnalyzeOptions options;
    options.host_id = "emblemweave";
    options.host_platform = "linux";
    options.host_arch = "x64";
    const compat::Package package = compat::analyze(root.string(), options);
    check(package.installable, "a multi-platform plugin manifest is installable");
    check(package.status == compat::Status::RuntimeIntegration, "the plugin needs the runtime");
    check_eq(package.selected_artifact, "lib/Mod.so", "the manifest's Linux entry under lib/ is selected");
    bool plugin_selected = false;
    for (const auto& c : package.components) {
        if (c.kind == compat::ComponentKind::NativePlugin && c.selected && c.platform == "linux") plugin_selected = true;
    }
    check(plugin_selected, "the plugin component records the selected Linux manifest entry");

    const fs::path win_only = scratch() / "PluginWinOnly";
    write_file(win_only / "plugin.json",
               "{\"schema\":1,\"id\":\"org.example.win\",\"version\":\"1.0.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"entry\":{\"windows\":\"Mod.dll\"}}");
    write_file(win_only / "exefs" / "Mod.dll", make_pe(true, "nxp_get_plugin", "KERNEL32.dll", "GetTickCount64"));
    const compat::Package refused = compat::analyze(win_only.string(), options);
    check(!refused.installable, "a Windows-only plugin is refused on Linux");
    bool no_linux_entry = false;
    for (const auto& line : refused.unsupported) {
        if (line.find("provides no linux artifact") != std::string::npos) no_linux_entry = true;
    }
    check(no_linux_entry, "the manifest refusal says no Linux artifact is present");

    const fs::path arm_root = scratch() / "PluginArm";
    write_file(arm_root / "plugin.json",
               "{\"schema\":1,\"id\":\"org.example.multi\",\"version\":\"1.0.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"entry\":{\"windows\":\"Mod.dll\",\"linux\":\"lib/Mod.so\"}}");
    write_file(arm_root / "exefs" / "Mod.dll", make_pe(true, "nxp_get_plugin", "KERNEL32.dll", "GetTickCount64"));
    write_file(arm_root / "lib" / "Mod.so", make_elf64());
    compat::AnalyzeOptions arm_options = options;
    arm_options.host_arch = "arm64";
    const compat::Package arm_refused = compat::analyze(arm_root.string(), arm_options);
    check(!arm_refused.installable, "an x64 plugin manifest is not installable on Linux arm64");
    check(arm_refused.selected_artifact.empty(), "a mismatched host architecture selects no manifest entry");
    bool arch_named = false;
    for (const auto& line : arm_refused.unsupported) {
        if (line.find("does not match host linux/arm64") != std::string::npos) arch_named = true;
    }
    check(arch_named, "the manifest refusal explains the architecture mismatch");

    const fs::path qualified = scratch() / "PluginQualified";
    write_file(qualified / "plugin.json",
               "{\"schema\":1,\"id\":\"org.example.qual\",\"version\":\"1.0.0\",\"abi\":{\"min\":1,\"max\":1},"
               "\"hosts\":[\"emblemweave\"],\"entry\":{\"linux-x64\":\"lib/Mod.so\"}}");
    write_file(qualified / "lib" / "Mod.so", make_elf64());
    const compat::Package qual_x64 = compat::analyze(qualified.string(), options);
    check(qual_x64.installable && qual_x64.selected_artifact == "lib/Mod.so",
          "a qualified linux-x64 manifest entry is selected on Linux x64");
    compat::AnalyzeOptions arm_opts = options;
    arm_opts.host_arch = "arm64";
    const compat::Package qual_arm = compat::analyze(qualified.string(), arm_opts);
    check(!qual_arm.installable, "a linux-x64-only manifest entry is refused on Linux arm64");
}

}  // namespace

int main() {
    test_ips();
    test_pchtxt();
    test_helpers();
    test_romfs_only();
    test_mixed_package();
    test_build_mismatch();
    test_atmosphere_layout();
    test_emulator_only();
    test_plugin_manifest();
    test_unsafe_link();
    test_empty_and_missing();
    test_json();
    test_binary_fixtures();
    test_artifact_selection();
    test_plugin_multiplatform_manifest();
    if (failures == 0) {
        std::printf("compat: all checks passed\n");
        return 0;
    }
    std::printf("compat: %d check(s) failed\n", failures);
    return 1;
}
