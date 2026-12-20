// SPDX-License-Identifier: GPL-3.0-or-later
// Bounded PE32/PE32+ and ELF64 inspection for Trinity Compat.
//
// This reads headers, tables and names as data. It never maps, relocates or executes a binary, and every table
// walk is bounded by the caller's buffer and an explicit entry limit. A malformed file returns a report with a
// reason, never a crash.
#include "trinity/compat.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

#if defined(__linux__)
#include <sys/utsname.h>
#endif

namespace trinity::compat {
namespace {

constexpr size_t kMaxFileBytes = 64u << 20;   // inspect at most 64 MiB of one module
constexpr size_t kMaxTableEntries = 4096;
constexpr size_t kMaxNameLength = 512;

bool in_bounds(size_t at, size_t len, size_t size) {
    return at <= size && len <= size - at;
}

uint16_t u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t u64(const uint8_t* p) {
    return static_cast<uint64_t>(u32(p)) | (static_cast<uint64_t>(u32(p + 4)) << 32);
}

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3]; }

std::string lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string c_string(const uint8_t* data, size_t size, size_t at, size_t max_len = kMaxNameLength) {
    if (at >= size) return {};
    std::string out;
    const size_t limit = std::min(size, at + max_len);
    for (size_t i = at; i < limit; ++i) {
        const uint8_t c = data[i];
        if (c == 0) break;
        if (c < 0x20 || c > 0x7e) {
            out.push_back('?');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

void add_unique(std::vector<std::string>& out, const std::string& value) {
    if (value.empty() || out.size() >= kMaxTableEntries) return;
    if (std::find(out.begin(), out.end(), value) == out.end()) out.push_back(value);
}

std::string base_lower(const std::string& s) {
    const size_t slash = s.find_last_of("/\\");
    return lower_copy(slash == std::string::npos ? s : s.substr(slash + 1));
}

bool is_mod_entry(const std::string& name) {
    return name == "nxmod_init" || name == "nxmod_early" || name == "nxp_get_plugin";
}

std::string compiler_hint(const uint8_t* data, size_t size) {
    // Search a bounded prefix because compiler strings live in headers/sections near the start of normal modules.
    const size_t limit = std::min(size, static_cast<size_t>(16u << 20));
    const std::string hay(reinterpret_cast<const char*>(data), limit);
    if (hay.find("Rich") != std::string::npos) {
        if (hay.find("clang version") != std::string::npos) return "clang (MSVC-style PE)";
        return "MSVC / MSVC-compatible";
    }
    if (hay.find("clang version") != std::string::npos) return "clang";
    if (hay.find("GCC: (") != std::string::npos || hay.find("GNU C++") != std::string::npos) return "GCC / MinGW";
    if (hay.find("rustc") != std::string::npos) return "Rust";
    if (hay.find("Go build ID") != std::string::npos || hay.find("go:buildid") != std::string::npos) return "Go";
    if (hay.find("UPX!") != std::string::npos) return "UPX packer";
    if (hay.find("PyInstaller") != std::string::npos) return "PyInstaller";
    return {};
}

struct PeInfo {
    size_t pe_offset = 0;
    uint16_t machine = 0;
    uint16_t characteristics = 0;
    uint16_t magic = 0;
    uint16_t optional_size = 0;
    uint32_t num_dirs = 0;
    size_t dirs_at = 0;
    uint16_t subsystem = 0;
    uint32_t entry_rva = 0;
    uint64_t image_base = 0;
    uint32_t size_of_image = 0;
    size_t sections_at = 0;
    uint16_t section_count = 0;
    struct Section { std::string name; uint32_t rva; uint32_t vsize; uint32_t raw_ptr; uint32_t raw_size; };
    std::vector<Section> sections;
};

uint32_t rva_to_offset(const PeInfo& pe, uint32_t rva, size_t size) {
    for (const auto& s : pe.sections) {
        const uint32_t span = std::max(s.vsize, s.raw_size);
        if (rva >= s.rva && rva - s.rva < span) {
            const uint32_t delta = rva - s.rva;
            if (delta < s.raw_size && s.raw_ptr <= size && delta <= size - s.raw_ptr) return s.raw_ptr + delta;
        }
    }
    return 0;
}

std::string pe_arch(uint16_t machine, BinaryArch& arch) {
    switch (machine) {
        case 0x14c: arch = BinaryArch::X86; return "x86";
        case 0x8664: arch = BinaryArch::X64; return "x64";
        case 0x1c0: case 0x1c2: case 0x1c4: arch = BinaryArch::Arm32; return "arm32";
        case 0xaa64: arch = BinaryArch::Arm64; return "arm64";
        case 0x5064: case 0x6264: arch = BinaryArch::Riscv64; return "riscv64";
        default: arch = BinaryArch::Unknown; return {};
    }
}

std::string subsystem_name(uint16_t subsystem) {
    switch (subsystem) {
        case 1: return "native";
        case 2: return "windows-gui";
        case 3: return "windows-console";
        case 7: return "posix-console";
        case 9: return "windows-ce";
        case 10: return "efi-application";
        case 16: return "windows-boot";
        default: return "subsystem-" + std::to_string(subsystem);
    }
}

void parse_pe_imports(const uint8_t* data, size_t size, const PeInfo& pe, BinaryReport& report) {
    if (pe.dirs_at == 0 || pe.num_dirs <= 1) return;
    const size_t dir_at = pe.dirs_at + 8;   // import directory
    if (!in_bounds(dir_at, 8, size)) return;
    const uint32_t rva = u32(data + dir_at);
    const uint32_t dir_size = u32(data + dir_at + 4);
    if (!rva || !dir_size) return;
    const size_t base = rva_to_offset(pe, rva, size);
    if (!base || !in_bounds(base, 20, size)) return;
    const bool plus = pe.magic == 0x20b;
    for (size_t i = 0; i < 512; ++i) {
        const size_t desc = base + i * 20;
        if (!in_bounds(desc, 20, size)) break;
        const uint32_t ilt = u32(data + desc);
        const uint32_t name_rva = u32(data + desc + 12);
        const uint32_t iat = u32(data + desc + 16);
        if (!ilt && !name_rva && !iat) break;
        if (!name_rva) continue;
        const size_t name_off = rva_to_offset(pe, name_rva, size);
        const std::string dll = c_string(data, size, name_off);
        if (dll.empty()) continue;
        add_unique(report.dependencies, dll);
        const uint32_t thunk_rva = ilt ? ilt : iat;
        const size_t thunk_base = rva_to_offset(pe, thunk_rva, size);
        if (!thunk_base) continue;
        const size_t stride = plus ? 8 : 4;
        for (size_t t = 0; t < 512; ++t) {
            const size_t at = thunk_base + t * stride;
            if (!in_bounds(at, stride, size)) break;
            const uint64_t value = plus ? u64(data + at) : u32(data + at);
            if (!value) break;
            const bool by_ordinal = plus ? ((value >> 63) != 0) : ((value & 0x80000000u) != 0);
            if (by_ordinal) {
                add_unique(report.imports, dll + "!#ordinal" + std::to_string(value & 0xffff));
                continue;
            }
            if (value > 0xffffffffull) continue;
            const size_t hint_off = rva_to_offset(pe, static_cast<uint32_t>(value), size);
            if (!hint_off) continue;
            const std::string fn = c_string(data, size, hint_off + 2);
            if (!fn.empty()) add_unique(report.imports, dll + "!" + fn);
        }
    }
}

void parse_pe_delay_imports(const uint8_t* data, size_t size, const PeInfo& pe, BinaryReport& report) {
    if (pe.dirs_at == 0 || pe.num_dirs <= 13) return;
    const size_t dir_at = pe.dirs_at + 13 * 8;
    if (!in_bounds(dir_at, 8, size)) return;
    const uint32_t rva = u32(data + dir_at);
    if (!rva) return;
    const size_t base = rva_to_offset(pe, rva, size);
    if (!base || !in_bounds(base, 32, size)) return;
    for (size_t i = 0; i < 128; ++i) {
        const size_t desc = base + i * 32;
        if (!in_bounds(desc, 32, size)) break;
        const uint32_t attrs = u32(data + desc);
        const uint32_t name_rva = u32(data + desc + 4);
        if (!name_rva && !u32(data + desc + 12)) break;
        if (!name_rva) continue;
        const std::string dll = c_string(data, size, rva_to_offset(pe, name_rva, size));
        if (dll.empty()) continue;
        report.has_delay_imports = true;
        add_unique(report.delay_imports, dll);
        add_unique(report.dependencies, dll);
        const bool rva_based = (attrs & 1u) != 0;
        const uint32_t name_table = u32(data + desc + 16);
        if (!name_table) continue;
        uint32_t table_rva = name_table;
        if (!rva_based) {
            // Old-style VA-based delay import tables: subtract the image base.
            if (name_table > pe.image_base && name_table - pe.image_base <= 0xffffffffull) {
                table_rva = static_cast<uint32_t>(name_table - pe.image_base);
            } else {
                continue;
            }
        }
        const size_t table_off = rva_to_offset(pe, table_rva, size);
        if (!table_off) continue;
        const bool plus = pe.magic == 0x20b;
        const size_t stride = plus ? 8 : 4;
        for (size_t t = 0; t < 128; ++t) {
            const size_t at = table_off + t * stride;
            if (!in_bounds(at, stride, size)) break;
            const uint64_t value = plus ? u64(data + at) : u32(data + at);
            if (!value) break;
            const bool ordinal = plus ? ((value >> 63) != 0) : ((value & 0x80000000u) != 0);
            if (ordinal) {
                add_unique(report.imports, dll + "!#delay-ordinal" + std::to_string(value & 0xffff));
                continue;
            }
            if (value > 0xffffffffull) continue;
            const std::string fn = c_string(data, size, rva_to_offset(pe, static_cast<uint32_t>(value), size) + 2);
            if (!fn.empty()) add_unique(report.imports, dll + "!" + fn);
        }
    }
}

void parse_pe_exports(const uint8_t* data, size_t size, const PeInfo& pe, BinaryReport& report) {
    if (pe.dirs_at == 0 || pe.num_dirs == 0) return;
    if (!in_bounds(pe.dirs_at, 8, size)) return;
    const uint32_t rva = u32(data + pe.dirs_at);
    const uint32_t dir_size = u32(data + pe.dirs_at + 4);
    if (!rva || !dir_size) return;
    const size_t base = rva_to_offset(pe, rva, size);
    if (!base || !in_bounds(base, 40, size)) return;
    const uint32_t count = std::min<uint32_t>(u32(data + base + 24), static_cast<uint32_t>(kMaxTableEntries));
    const uint32_t names_rva = u32(data + base + 32);
    const size_t names = rva_to_offset(pe, names_rva, size);
    if (!count || !names) return;
    for (uint32_t i = 0; i < count; ++i) {
        if (!in_bounds(names + i * 4, 4, size)) break;
        const uint32_t name_rva = u32(data + names + i * 4);
        const std::string name = c_string(data, size, rva_to_offset(pe, name_rva, size));
        if (!name.empty()) add_unique(report.exports, name);
    }
}

void finish_pe(const uint8_t* data, size_t size, const PeInfo& pe, BinaryReport& report) {
    parse_pe_exports(data, size, pe, report);
    parse_pe_imports(data, size, pe, report);
    parse_pe_delay_imports(data, size, pe, report);

    if (pe.dirs_at && pe.num_dirs > 5 && in_bounds(pe.dirs_at + 5 * 8, 8, size)) {
        const uint32_t reloc = u32(data + pe.dirs_at + 5 * 8);
        report.has_relocations = reloc != 0;
    }
    if (pe.dirs_at && pe.num_dirs > 3 && in_bounds(pe.dirs_at + 3 * 8, 8, size)) {
        report.has_exceptions = u32(data + pe.dirs_at + 3 * 8) != 0;
    }
    if (pe.dirs_at && pe.num_dirs > 9 && in_bounds(pe.dirs_at + 9 * 8, 8, size)) {
        report.has_tls = u32(data + pe.dirs_at + 9 * 8) != 0;
    }
    if (pe.dirs_at && pe.num_dirs > 14 && in_bounds(pe.dirs_at + 14 * 8, 8, size)) {
        report.has_clr = u32(data + pe.dirs_at + 14 * 8) != 0;
        report.has_com_descriptor = report.has_clr;
    }
    report.subsystem = subsystem_name(pe.subsystem);
    report.compiler = compiler_hint(data, size);

    const bool mod_entry = std::any_of(report.exports.begin(), report.exports.end(), is_mod_entry);
    if (!mod_entry) {
        report.portability = Portability::BlockedWindowsSpecific;
        report.portability_reason = "the PE exports none of nxp_get_plugin, nxmod_init or nxmod_early; it is not a code mod";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    if (report.has_clr) {
        report.portability = Portability::BlockedWindowsSpecific;
        report.portability_reason = "managed .NET/CLR assembly: no managed runtime or hosting layer is implemented";
        report.unsupported.push_back(report.portability_reason);
        report.actions.push_back("port the managed logic to a native NXP/C++ module");
        return;
    }
    if (report.format != BinaryFormat::PE32Plus || report.arch != BinaryArch::X64) {
        report.portability = Portability::FundamentallyIncompatible;
        report.portability_reason = "the module is not a Windows x64 PE32+ DLL; the native Linux runtime is 64-bit ELF";
        report.unsupported.push_back(report.portability_reason);
        return;
    }

    static const std::set<std::string> kBlockedDlls = {
        "gdi32.dll", "gdiplus.dll", "comctl32.dll", "comdlg32.dll", "shell32.dll",
        "ole32.dll", "oleaut32.dll", "advapi32.dll", "shlwapi.dll", "uxtheme.dll", "dwmapi.dll",
        "d3d9.dll", "d3d10.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll", "opengl32.dll", "vulkan-1.dll",
        "winmm.dll", "ws2_32.dll", "wininet.dll", "winhttp.dll", "crypt32.dll", "version.dll",
        "psapi.dll", "dbghelp.dll", "imm32.dll", "glu32.dll", "xaudio2_8.dll", "xaudio2_9.dll",
        "dinput8.dll", "setupapi.dll", "wintrust.dll", "secur32.dll", "netapi32.dll",
    };
    static const std::set<std::string> kSupportedDlls = {
        "kernel32.dll", "kernelbase.dll", "bcrypt.dll", "msvcrt.dll", "ucrtbase.dll",
        "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll",
        "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll",
    };
    static const char* kPrefixAllowed[] = {"api-ms-win-crt-", "api-ms-win-core-", "vcruntime", "msvcp"};
    static const std::set<std::string> kKernel32Shim = {
        "gettickcount64", "getlocaltime", "getcurrentprocessid", "getmodulefilenamew", "getmodulefilenamea",
        "getfileattributesa", "getfileattributesexa", "findfirstfilea", "findnextfilea", "findclose",
        "loadlibrarya", "getprocaddress", "freelibrary", "interlockedexchange", "interlockedor",
        "virtualquery", "sleep", "getlasterror", "setlasterror",
    };
    static const std::set<std::string> kUser32Shim = {
        "getasynckeystate", "getforegroundwindow", "getwindowthreadprocessid",
    };
    static const std::set<std::string> kUser32InputUnimplemented = {
        "getkeystate", "getactivewindow", "getfocus", "getkeyboardstate",
    };
    static const std::set<std::string> kBcryptShim = {"bcrypthash"};
    static const std::set<std::string> kXinputShim = {"xinputgetstate"};
    static const std::set<std::string> kCrtWindowsOnly = {
        "_wfopen", "_wfreopen", "_wfsopen", "_wopen", "_wsopen", "_wstat", "_wstat64", "_waccess",
        "_beginthread", "_beginthreadex", "_endthread", "_endthreadex", "_msize", "_aligned_malloc",
        "_aligned_free", "_aligned_realloc", "_aligned_recalloc", "_set_se_translator", "_controlfp",
        "_controlfp_s", "_dupenv_s", "_wdupenv_s", "_get_osfhandle", "_open_osfhandle", "_pipe", "_popen",
        "_pclose", "_loaddll", "_unloaddll", "_crtdebugreport",
    };

    auto is_crt_dll = [](const std::string& d) {
        static const std::set<std::string> kCrt = {
            "msvcrt.dll", "ucrtbase.dll", "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll",
        };
        if (kCrt.count(d)) return true;
        if (d.rfind("api-ms-win-crt-", 0) == 0) return true;
        return d.rfind("vcruntime", 0) == 0 || d.rfind("msvcp", 0) == 0;
    };
    auto is_windows_only_crt = [&](const std::string& fn) {
        if (kCrtWindowsOnly.count(fn)) return true;
        static const char* kWindowsOnlyPrefixes[] = {"_spawn", "_wspawn", "_exec", "_wexec"};
        for (const char* prefix : kWindowsOnlyPrefixes) {
            if (fn.rfind(prefix, 0) == 0) return true;
        }
        return false;
    };
    auto shim_function_covered = [&](const std::string& d, const std::string& fn) {
        if (fn.empty() || fn[0] == '#') return false;
        if (is_crt_dll(d)) return !is_windows_only_crt(fn);
        if (d == "kernel32.dll" || d == "kernelbase.dll" || d.rfind("api-ms-win-core-", 0) == 0) {
            return kKernel32Shim.count(fn) != 0;
        }
        if (d == "user32.dll") return kUser32Shim.count(fn) != 0;
        if (d == "bcrypt.dll") return kBcryptShim.count(fn) != 0;
        if (d == "xinput1_4.dll" || d == "xinput1_3.dll" || d == "xinput9_1_0.dll") {
            return kXinputShim.count(fn) != 0;
        }
        return false;
    };

    std::vector<std::string> blocked, allowed, other;
    for (const auto& dep : report.dependencies) {
        const std::string d = lower_copy(dep);
        if (d == "user32.dll") {
            // The shim covers a small input/focus subset of user32. GUI imports need a real GUI port. A known
            // input helper with no shim function goes through the missing-API report instead of being called GUI.
            bool saw_any = false;
            bool gui_import = false;
            for (const auto& imp : report.imports) {
                const size_t bang = imp.find('!');
                if (bang == std::string::npos) continue;
                if (lower_copy(imp.substr(0, bang)) != "user32.dll") continue;
                saw_any = true;
                const std::string fn = lower_copy(imp.substr(bang + 1));
                if (kUser32Shim.count(fn) == 0 && kUser32InputUnimplemented.count(fn) == 0) gui_import = true;
            }
            if (!saw_any || gui_import) {
                blocked.push_back(dep);
            } else {
                allowed.push_back(dep);
            }
            continue;
        }
        if (kBlockedDlls.count(d)) {
            blocked.push_back(dep);
            continue;
        }
        bool ok = kSupportedDlls.count(d) != 0;
        for (const char* prefix : kPrefixAllowed) {
            if (d.rfind(prefix, 0) == 0) ok = true;
        }
        (ok ? allowed : other).push_back(dep);
    }

    if (!blocked.empty()) {
        report.portability = Portability::BlockedWindowsSpecific;
        report.portability_reason = "imports Windows desktop/COM/graphics DLLs that the POSIX shim does not provide: ";
        for (size_t i = 0; i < blocked.size() && i < 4; ++i) {
            if (i) report.portability_reason += ", ";
            report.portability_reason += blocked[i];
        }
        report.unsupported.push_back(report.portability_reason);
        report.actions.push_back("port the GUI/platform code to the host UI API or keep the module Windows-only");
        return;
    }

    // Check every imported function in a DLL family the shim claims to cover. A DLL name alone is not proof:
    // a mod that imports CreateFileW or WaitForSingleObject does not compile against this shim without new wrappers.
    for (const auto& dep : report.dependencies) {
        const std::string d = lower_copy(dep);
        const bool covered_family = d == "kernel32.dll" || d == "kernelbase.dll" || d == "user32.dll" ||
                                    d == "bcrypt.dll" || d == "xinput1_4.dll" || d == "xinput1_3.dll" ||
                                    d == "xinput9_1_0.dll" || is_crt_dll(d) || d.rfind("api-ms-win-core-", 0) == 0;
        if (!covered_family) continue;
        for (const auto& imp : report.imports) {
            const size_t bang = imp.find('!');
            if (bang == std::string::npos) continue;
            if (lower_copy(imp.substr(0, bang)) != d) continue;
            const std::string fn = lower_copy(imp.substr(bang + 1));
            if (!shim_function_covered(d, fn)) add_unique(report.missing_shim_imports, imp);
        }
    }

    if (!report.missing_shim_imports.empty()) {
        report.portability = Portability::SourceRecompile;
        report.portability_reason = "Windows x64 mod imports Win32 APIs outside the current POSIX shim: ";
        for (size_t i = 0; i < report.missing_shim_imports.size() && i < 4; ++i) {
            if (i) report.portability_reason += ", ";
            report.portability_reason += report.missing_shim_imports[i];
        }
        if (report.missing_shim_imports.size() > 4) report.portability_reason += " (and more)";
        report.unsupported.push_back("Win32 APIs with no POSIX shim function: " +
                                     report.missing_shim_imports.front() +
                                     (report.missing_shim_imports.size() > 1 ? " (and others)" : ""));
        report.actions.push_back("add the missing Win32 API replacements to include/trinity/win32_compat and recompile the mod source");
        return;
    }

    if (other.empty()) {
        if (report.has_tls || report.has_delay_imports) {
            report.portability = Portability::SourceRecompile;
            report.portability_reason = "Windows x64 mod with TLS or delay imports; port source against the Trinity compatibility layer";
            report.actions.push_back("recompile the mod source on Linux and replace delay-loaded or TLS-specific Windows code");
            return;
        }
        report.portability = Portability::ShimCompatible;
        report.portability_reason = "Windows x64 mod whose imported DLLs and Win32 API calls are covered by the Trinity POSIX compatibility shim (source recompilation, not PE loading)";
        report.actions.push_back("recompile the mod source on Linux against include/trinity/win32_compat and link trinity_win32_compat");
        return;
    }

    if (!report.has_tls && !report.has_delay_imports && report.imports.size() <= 128) {
        report.portability = Portability::PeExecutionCandidate;
        report.portability_reason = "Windows x64 mod with no desktop/COM/.NET dependency; an optional PE execution layer could be evaluated, but none is implemented and the native runtime never loads PE images";
        report.actions.push_back("recompile from source; PE execution is not provided by Trinity");
        return;
    }

    report.portability = Portability::SourceRecompile;
    report.portability_reason = "Windows x64 mod with imports outside the current shim; port source against the Trinity compatibility layer";
    report.actions.push_back("add any missing Win32 API replacements to include/trinity/win32_compat and recompile the mod source");
}

void inspect_pe(const uint8_t* data, size_t size, BinaryReport& report) {
    if (size < 0x40 || data[0] != 'M' || data[1] != 'Z') return;
    const uint32_t pe_off = u32(data + 0x3c);
    if (pe_off > size || !in_bounds(pe_off, 24, size)) return;
    if (std::memcmp(data + pe_off, "PE\0\0", 4) != 0) return;
    PeInfo pe;
    pe.pe_offset = pe_off;
    pe.machine = u16(data + pe_off + 4);
    pe.section_count = u16(data + pe_off + 6);
    pe.characteristics = u16(data + pe_off + 22);
    pe.optional_size = u16(data + pe_off + 20);
    const size_t opt = static_cast<size_t>(pe_off) + 24;
    if (!in_bounds(opt, 2, size) || pe.optional_size < 2) return;
    pe.magic = u16(data + opt);
    if (pe.magic == 0x10b) {
        report.format = BinaryFormat::PE32;
    } else if (pe.magic == 0x20b) {
        report.format = BinaryFormat::PE32Plus;
    } else {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "PE optional header magic is neither PE32 (0x10b) nor PE32+ (0x20b)";
        return;
    }
    report.is_dll = (pe.characteristics & 0x2000u) != 0;
    pe_arch(pe.machine, report.arch);
    report.machine = pe.machine;
    const bool plus = pe.magic == 0x20b;
    const size_t min_opt = plus ? 112 : 96;
    if (pe.optional_size < min_opt || !in_bounds(opt, min_opt, size)) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "PE optional header is truncated";
        return;
    }
    pe.entry_rva = u32(data + opt + 16);
    report.entry = pe.entry_rva;
    pe.image_base = plus ? u64(data + opt + 24) : u32(data + opt + 28);
    pe.subsystem = u16(data + opt + 68);
    pe.size_of_image = u32(data + opt + 56);
    report.image_size = pe.size_of_image;
    pe.num_dirs = u32(data + opt + (plus ? 108 : 92));
    pe.dirs_at = opt + (plus ? 112 : 96);

    const size_t sections_at = opt + pe.optional_size;
    if (in_bounds(sections_at, 40, size)) {
        pe.sections_at = sections_at;
        for (uint16_t i = 0; i < pe.section_count && i < 96; ++i) {
            const size_t s = sections_at + static_cast<size_t>(i) * 40;
            if (!in_bounds(s, 40, size)) break;
            PeInfo::Section sec;
            char name[9] = {};
            std::memcpy(name, data + s, 8);
            sec.name = name;
            sec.vsize = u32(data + s + 8);
            sec.rva = u32(data + s + 12);
            sec.raw_size = u32(data + s + 16);
            sec.raw_ptr = u32(data + s + 20);
            pe.sections.push_back(sec);
            add_unique(report.sections, sec.name);
        }
    }
    finish_pe(data, size, pe, report);
}

// ---- ELF --------------------------------------------------------------------------------------------------------------

struct ElfInfo {
    bool is64 = false;
    bool little = true;
    uint16_t type = 0;
    uint16_t machine = 0;
    uint64_t entry = 0;
    uint64_t phoff = 0;
    uint64_t shoff = 0;
    uint16_t phentsize = 0;
    uint16_t phnum = 0;
    uint16_t shentsize = 0;
    uint16_t shnum = 0;
    uint16_t shstrndx = 0;
};

uint64_t rd16(const uint8_t* p, bool le) { return le ? u16(p) : be16(p); }
uint64_t rd32(const uint8_t* p, bool le) { return le ? u32(p) : be32(p); }
uint64_t rd64(const uint8_t* p, bool le) {
    if (le) return u64(p);
    return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4);
}

uint64_t vaddr_to_offset(const std::vector<std::array<uint64_t, 4>>& loads, uint64_t vaddr) {
    for (const auto& l : loads) {
        const uint64_t off = l[0], va = l[1], filesz = l[2];
        if (vaddr >= va && vaddr - va < filesz) return off + (vaddr - va);
    }
    return 0;
}

void parse_elf_dynamic(const uint8_t* data, size_t size, const ElfInfo& e,
                       const std::vector<std::array<uint64_t, 4>>& loads, BinaryReport& report) {
    for (uint16_t i = 0; i < e.phnum; ++i) {
        const size_t ph = static_cast<size_t>(e.phoff + static_cast<uint64_t>(i) * e.phentsize);
        if (!in_bounds(ph, 56, size)) break;
        const uint32_t type = static_cast<uint32_t>(rd32(data + ph, e.little));
        if (type != 2) continue;   // PT_DYNAMIC
        const uint64_t off = rd64(data + ph + 8, e.little);
        const uint64_t fsz = rd64(data + ph + 32, e.little);
        if (off > size || fsz > size - off) break;
        struct Dyn { uint64_t tag, val; };
        std::vector<Dyn> dyn;
        const size_t count = std::min<uint64_t>(fsz / 16, kMaxTableEntries);
        for (size_t j = 0; j < count; ++j) {
            const size_t at = static_cast<size_t>(off + j * 16);
            if (!in_bounds(at, 16, size)) break;
            const uint64_t tag = rd64(data + at, e.little);
            const uint64_t val = rd64(data + at + 8, e.little);
            if (tag == 0) break;   // DT_NULL
            dyn.push_back({tag, val});
        }
        uint64_t strtab_vaddr = 0, strsz = 0, soname_off = 0, runpath_off = 0;
        for (const auto& d : dyn) {
            switch (d.tag) {
                case 5: strtab_vaddr = d.val; break;      // DT_STRTAB
                case 10: strsz = d.val; break;            // DT_STRSZ
                case 14: soname_off = d.val; break;       // DT_SONAME
                case 1: break;                            // DT_NEEDED handled below
                default: break;
            }
        }
        const uint64_t strtab_off = vaddr_to_offset(loads, strtab_vaddr);
        for (const auto& d : dyn) {
            if (d.tag == 1 && strtab_off) {   // DT_NEEDED
                const uint64_t at = strtab_off + d.val;
                const uint64_t limit = std::min<uint64_t>(size, strtab_off + (strsz ? strsz : (1ull << 20)));
                if (at < limit) {
                    std::string name;
                    for (uint64_t k = at; k < limit && k < at + kMaxNameLength; ++k) {
                        if (data[k] == 0) break;
                        name.push_back(static_cast<char>(data[k]));
                    }
                    add_unique(report.dependencies, name);
                }
            }
        }
        if (soname_off && strtab_off) {
            const uint64_t at = strtab_off + soname_off;
            if (at < size) report.soname = c_string(data, size, static_cast<size_t>(at));
        }
        (void)runpath_off;
        break;
    }
}

void parse_elf_sections(const uint8_t* data, size_t size, const ElfInfo& e, BinaryReport& report) {
    if (!e.is64 || !e.shoff || !e.shnum || !e.shentsize) return;
    std::vector<std::array<uint64_t, 8>> sh;
    for (uint16_t i = 0; i < e.shnum && i < 256; ++i) {
        const size_t at = static_cast<size_t>(e.shoff + static_cast<uint64_t>(i) * e.shentsize);
        if (!in_bounds(at, 64, size)) break;
        std::array<uint64_t, 8> h{};
        h[0] = static_cast<uint32_t>(rd32(data + at, e.little));         // sh_name
        h[1] = static_cast<uint32_t>(rd32(data + at + 4, e.little));     // sh_type
        h[2] = rd64(data + at + 8, e.little);                            // sh_flags
        h[3] = rd64(data + at + 16, e.little);                           // sh_addr
        h[4] = rd64(data + at + 24, e.little);                           // sh_offset
        h[5] = rd64(data + at + 32, e.little);                           // sh_size
        h[6] = static_cast<uint32_t>(rd32(data + at + 40, e.little));    // sh_link
        h[7] = rd64(data + at + 56, e.little);                           // sh_entsize
        sh.push_back(h);
    }
    auto section_name = [&](size_t idx) -> std::string {
        if (idx >= sh.size() || e.shstrndx >= sh.size()) return {};
        const uint64_t name_off = sh[idx][0];
        const uint64_t table_off = sh[e.shstrndx][4];
        const uint64_t table_len = sh[e.shstrndx][5];
        if (name_off >= table_len || table_off >= size || name_off > size - table_off) return {};
        return c_string(data, size, static_cast<size_t>(table_off + name_off), 64);
    };

    for (size_t i = 0; i < sh.size(); ++i) {
        const auto& h = sh[i];
        const std::string name = section_name(i);
        if (!name.empty() && name != ".shstrtab") add_unique(report.sections, name);
        if (name == ".eh_frame" || name == ".gcc_except_table" || name == ".pdata") report.has_exceptions = true;
        if (name == ".rela.dyn" || name == ".rela.plt" || name == ".rel.dyn") report.has_relocations = true;
        if (name == ".init_array" || name == ".fini_array") report.actions.push_back("ELF constructor/initializer sections run at dlopen");
        if (name == ".comment") {
            const size_t off = static_cast<size_t>(h[4]);
            const size_t len = static_cast<size_t>(std::min<uint64_t>(h[5], 4096));
            if (in_bounds(off, len, size)) {
                std::string comment(reinterpret_cast<const char*>(data + off), len);
                if (comment.find("clang") != std::string::npos) report.compiler = "clang";
                else if (comment.find("GCC") != std::string::npos) report.compiler = "GCC";
                else if (comment.find("rustc") != std::string::npos) report.compiler = "Rust";
            }
        }
        if (h[1] != 11) continue;   // SHT_DYNSYM
        const size_t link = static_cast<size_t>(h[6]);
        if (link >= sh.size()) continue;
        const size_t str_off = static_cast<size_t>(sh[link][4]);
        const size_t str_len = static_cast<size_t>(sh[link][5]);
        if (str_off >= size) continue;
        const size_t entsize = h[7] ? static_cast<size_t>(h[7]) : 24;
        if (entsize < 24) continue;
        const size_t count = static_cast<size_t>(std::min<uint64_t>(h[5] / entsize, kMaxTableEntries));
        for (size_t s = 0; s < count; ++s) {
            const size_t at = static_cast<size_t>(h[4] + s * entsize);
            if (!in_bounds(at, 24, size)) break;
            const uint32_t name_off = static_cast<uint32_t>(rd32(data + at, e.little));
            const uint8_t info = data[at + 4];
            const uint16_t shndx = static_cast<uint16_t>(rd16(data + at + 6, e.little));
            const uint8_t bind = info >> 4;
            const uint8_t type = info & 0xf;
            if (bind != 1 && bind != 2) continue;   // STB_GLOBAL, STB_WEAK
            if (type == 3 || type == 4) continue;   // SECTION, FILE
            if (name_off >= str_len || str_off + name_off >= size) continue;
            const std::string sym = c_string(data, size, str_off + name_off);
            if (sym.empty()) continue;
            if (shndx == 0) add_unique(report.imports, sym);
            else add_unique(report.exports, sym);
        }
    }
}

void inspect_elf(const uint8_t* data, size_t size, BinaryReport& report) {
    if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') return;
    if (size < 52) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "ELF header is truncated";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    ElfInfo e;
    e.is64 = data[4] == 2;
    e.little = data[5] == 1;
    if (data[4] != 1 && data[4] != 2) return;
    if (data[5] != 1 && data[5] != 2) return;
    if (!in_bounds(0, e.is64 ? 64 : 52, size)) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "ELF header is truncated";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    report.format = e.is64 ? BinaryFormat::ELF64 : BinaryFormat::ELF32;
    e.type = static_cast<uint16_t>(rd16(data + 16, e.little));
    e.machine = static_cast<uint16_t>(rd16(data + 18, e.little));
    report.machine = e.machine;
    if (!e.is64) {
        e.entry = static_cast<uint32_t>(rd32(data + 24, e.little));
        e.phoff = static_cast<uint32_t>(rd32(data + 28, e.little));
        e.shoff = static_cast<uint32_t>(rd32(data + 32, e.little));
        e.phentsize = static_cast<uint16_t>(rd16(data + 42, e.little));
        e.phnum = static_cast<uint16_t>(rd16(data + 44, e.little));
        e.shentsize = static_cast<uint16_t>(rd16(data + 46, e.little));
        e.shnum = static_cast<uint16_t>(rd16(data + 48, e.little));
        e.shstrndx = static_cast<uint16_t>(rd16(data + 50, e.little));
    } else {
        e.entry = rd64(data + 24, e.little);
        e.phoff = rd64(data + 32, e.little);
        e.shoff = rd64(data + 40, e.little);
        e.phentsize = static_cast<uint16_t>(rd16(data + 54, e.little));
        e.phnum = static_cast<uint16_t>(rd16(data + 56, e.little));
        e.shentsize = static_cast<uint16_t>(rd16(data + 58, e.little));
        e.shnum = static_cast<uint16_t>(rd16(data + 60, e.little));
        e.shstrndx = static_cast<uint16_t>(rd16(data + 62, e.little));
    }
    report.entry = e.entry;
    report.is_shared_object = e.type == 3 || (e.entry == 0 && e.type == 3);
    switch (e.machine) {
        case 3: report.arch = BinaryArch::X86; break;
        case 62: report.arch = BinaryArch::X64; break;
        case 40: report.arch = BinaryArch::Arm32; break;
        case 183: report.arch = BinaryArch::Arm64; break;
        case 243: report.arch = BinaryArch::Riscv64; break;
        default: report.arch = BinaryArch::Unknown; break;
    }
    report.compiler = compiler_hint(data, size);
    if (report.compiler == "GCC / MinGW") report.compiler = "GCC";
    std::vector<std::array<uint64_t, 4>> loads;
    if (e.is64 && e.phentsize >= 56) {
        for (uint16_t i = 0; i < e.phnum && i < 128; ++i) {
            const size_t ph = static_cast<size_t>(e.phoff + static_cast<uint64_t>(i) * e.phentsize);
            if (!in_bounds(ph, 56, size)) break;
            const uint32_t type = static_cast<uint32_t>(rd32(data + ph, e.little));
            const uint64_t off = rd64(data + ph + 8, e.little);
            const uint64_t va = rd64(data + ph + 16, e.little);
            const uint64_t filesz = rd64(data + ph + 32, e.little);
            const uint64_t memsz = rd64(data + ph + 40, e.little);
            if (type == 1) {   // PT_LOAD
                loads.push_back({off, va, filesz, memsz});
                report.has_relocations = report.has_relocations || filesz < memsz;
                const uint64_t end = va + memsz;
                if (end > report.image_size) report.image_size = end;
            } else if (type == 3) {   // PT_INTERP
                const size_t at = static_cast<size_t>(off);
                if (at < size) {
                    report.interpreter = c_string(data, size, at, 256);
                    report.subsystem = report.interpreter;
                }
            } else if (type == 7) {   // PT_TLS
                report.has_tls = true;
            }
        }
    }
    if (e.is64) parse_elf_dynamic(data, size, e, loads, report);
    parse_elf_sections(data, size, e, report);
    if (e.machine == 8) report.arch = BinaryArch::Unknown;   // MIPS
    if (!report.soname.empty()) report.actions.push_back("ELF shared object");
    if (!report.portability_reason.empty()) return;

    if (report.format != BinaryFormat::ELF64) {
        report.portability = Portability::FundamentallyIncompatible;
        report.portability_reason = "the ELF module is not 64-bit; the native Linux runtime loads ELF64 shared objects";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    if (e.type != 3) {
        report.portability = Portability::FundamentallyIncompatible;
        report.portability_reason = "ELF file is not a shared object (ET_DYN); it cannot be loaded as a mod";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    if (report.arch == BinaryArch::Unknown) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "ELF64 shared object has an unsupported machine architecture";
        report.unsupported.push_back(report.portability_reason);
        return;
    }
    report.portability = Portability::NativeLinux;
    report.portability_reason = "native Linux ELF64 shared object; loaded directly with dlopen and resolved by symbol name";
    const bool mod_entry = std::any_of(report.exports.begin(), report.exports.end(), is_mod_entry);
    if (!mod_entry) {
        report.unsupported.push_back("ELF shared object exports none of nxmod_init, nxmod_early or nxp_get_plugin");
        report.actions.push_back("not a code mod (or compiled without exported entry points; use -fvisibility=default or TRINITY_MOD_EXPORT)");
    }
}

}  // namespace

// ---- public strings ---------------------------------------------------------------------------------------------------

const char* to_string(BinaryFormat format) {
    switch (format) {
        case BinaryFormat::PE32: return "pe32";
        case BinaryFormat::PE32Plus: return "pe32+";
        case BinaryFormat::ELF32: return "elf32";
        case BinaryFormat::ELF64: return "elf64";
        case BinaryFormat::Unknown: return "unknown";
    }
    return "unknown";
}

const char* to_string(BinaryArch arch) {
    switch (arch) {
        case BinaryArch::X86: return "x86";
        case BinaryArch::X64: return "x64";
        case BinaryArch::Arm32: return "arm32";
        case BinaryArch::Arm64: return "arm64";
        case BinaryArch::Riscv64: return "riscv64";
        case BinaryArch::Unknown: return "unknown";
    }
    return "unknown";
}

const char* to_string(Portability portability) {
    switch (portability) {
        case Portability::NativeLinux: return "native-linux";
        case Portability::SourceRecompile: return "source-recompile";
        case Portability::ShimCompatible: return "shim-compatible";
        case Portability::PeExecutionCandidate: return "pe-execution-candidate";
        case Portability::BlockedWindowsSpecific: return "blocked-windows-specific";
        case Portability::FundamentallyIncompatible: return "fundamentally-incompatible";
        case Portability::InsufficientlyUnderstood: return "insufficiently-understood";
        case Portability::Unknown: return "unknown";
    }
    return "unknown";
}

std::string host_platform() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

std::string host_arch() {
#if defined(__x86_64__) || defined(_M_X64)
    return "x64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm32";
#elif defined(__riscv) && __riscv_xlen == 64
    return "riscv64";
#else
    return "unknown";
#endif
}

BinaryReport inspect_binary(const uint8_t* data, size_t size, const std::string& file) {
    BinaryReport report;
    report.file = file;
    if (!data || size < 4) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "file is too short to identify a PE or ELF module";
        return report;
    }
    if (data[0] == 'M' && data[1] == 'Z') {
        inspect_pe(data, size, report);
        if (report.format == BinaryFormat::Unknown) {
            report.portability = Portability::InsufficientlyUnderstood;
            report.portability_reason = "MZ header present but the PE header is missing, truncated or invalid";
            report.unsupported.push_back(report.portability_reason);
            return report;
        }
        if (report.portability == Portability::Unknown) {
            report.portability = Portability::InsufficientlyUnderstood;
            report.portability_reason = "PE parsed but no portability class could be assigned";
        }
        return report;
    }
    if (data[0] == 0x7f && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
        inspect_elf(data, size, report);
        if (report.format == BinaryFormat::Unknown) {
            report.portability = Portability::InsufficientlyUnderstood;
            report.portability_reason = "ELF header is truncated or has an unsupported class/data encoding";
            report.unsupported.push_back(report.portability_reason);
        }
        return report;
    }
    report.portability = Portability::InsufficientlyUnderstood;
    report.portability_reason = "unrecognised container format (not PE or ELF)";
    report.unsupported.push_back(report.portability_reason);
    return report;
}

BinaryReport inspect_binary(const std::vector<uint8_t>& bytes, const std::string& file) {
    return inspect_binary(bytes.data(), bytes.size(), file);
}

BinaryReport inspect_file(const std::string& path, const std::string& report_name) {
    BinaryReport report;
    report.file = report_name.empty() ? path : report_name;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "file cannot be opened for inspection";
        report.unsupported.push_back(report.portability_reason);
        return report;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff end = in.tellg();
    if (end <= 0) {
        report.portability = Portability::InsufficientlyUnderstood;
        report.portability_reason = "file is empty";
        report.unsupported.push_back(report.portability_reason);
        return report;
    }
    const size_t want = static_cast<size_t>(std::min<std::streamoff>(end, static_cast<std::streamoff>(kMaxFileBytes)));
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(want);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(want));
    bytes.resize(static_cast<size_t>(in.gcount()));
    report = inspect_binary(bytes, report.file);
    if (end > static_cast<std::streamoff>(kMaxFileBytes)) {
        report.actions.push_back("inspection was bounded to the first 64 MiB of the file");
    }
    return report;
}

}  // namespace trinity::compat
