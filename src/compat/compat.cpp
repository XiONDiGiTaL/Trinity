// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity Compat: the analysis engine. See include/trinity/compat.h for the contract.
//
// The engine reads a folder that a host has already extracted. It never runs anything from the package, never writes to
// it, and never follows a link out of it. Every decision it makes is recorded with the reason a host should show.
#include "trinity/compat.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <climits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace trinity::compat {

namespace fs = std::filesystem;

namespace {

// ---- small helpers ----------------------------------------------------------------------------------------------------

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string base_of(const std::string& path) {
    const size_t at = path.find_last_of('/');
    return at == std::string::npos ? path : path.substr(at + 1);
}

std::string ext_of(const std::string& name) {
    const std::string base = base_of(name);
    const size_t at = base.find_last_of('.');
    return at == std::string::npos ? std::string() : lower(base.substr(at + 1));
}

bool is_hex_build(const std::string& text) {
    if (text.size() != 32 && text.size() != 40) return false;
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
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

/// Reads at most `limit` bytes. A package file is untrusted, so nothing here reads a whole large file.
std::string read_prefix(const fs::path& path, size_t limit) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::string data;
    data.resize(limit);
    in.read(&data[0], static_cast<std::streamsize>(limit));
    data.resize(static_cast<size_t>(in.gcount()));
    return data;
}

// ---- a very small JSON reader -----------------------------------------------------------------------------------------
// The manifests are small and flat. A full parser would be a dependency; these helpers read one key at a time and give up
// quietly on anything they do not understand, so a malformed manifest becomes "no metadata", never a crash.

bool json_string(const std::string& text, const std::string& key, std::string& out) {
    const std::string needle = "\"" + key + "\"";
    size_t at = text.find(needle);
    if (at == std::string::npos) return false;
    at = text.find(':', at + needle.size());
    if (at == std::string::npos) return false;
    at = text.find('"', at);
    if (at == std::string::npos) return false;
    std::string value;
    for (size_t i = at + 1; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            value += text[++i];
            continue;
        }
        if (text[i] == '"') {
            out = value;
            return true;
        }
        value += text[i];
    }
    return false;
}

std::vector<std::string> json_strings(const std::string& text, const std::string& key) {
    std::vector<std::string> out;
    const std::string needle = "\"" + key + "\"";
    size_t at = text.find(needle);
    if (at == std::string::npos) return out;
    at = text.find('[', at);
    if (at == std::string::npos) return out;
    const size_t end = text.find(']', at);
    if (end == std::string::npos) return out;
    for (size_t i = at; i < end; ++i) {
        if (text[i] != '"') continue;
        std::string value;
        size_t j = i + 1;
        for (; j < end && text[j] != '"'; ++j) value += text[j];
        out.push_back(value);
        i = j;
    }
    return out;
}

bool json_int(const std::string& text, const std::string& key, int& out) {
    const std::string needle = "\"" + key + "\"";
    size_t at = text.find(needle);
    if (at == std::string::npos) return false;
    at = text.find(':', at + needle.size());
    if (at == std::string::npos) return false;
    ++at;
    while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) ++at;
    if (at >= text.size() || !std::isdigit(static_cast<unsigned char>(text[at]))) return false;
    // Parse digits directly instead of std::atoi: newer glibc headers redirect
    // it through the C23 strtol symbol, which would raise the module's glibc
    // requirement above the documented 2.34 Linux baseline.
    int value = 0;
    for (; at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])); ++at) {
        const int digit = text[at] - '0';
        if (value > (INT_MAX - digit) / 10) {
            value = INT_MAX;
            break;
        }
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

/// The `abi` object of a plugin manifest: `{"min":1,"max":1}`.
bool json_abi(const std::string& text, int& min, int& max) {
    const size_t at = text.find("\"abi\"");
    if (at == std::string::npos) return false;
    const size_t open = text.find('{', at);
    if (open == std::string::npos) return false;
    const size_t close = text.find('}', open);
    if (close == std::string::npos) return false;
    const std::string body = text.substr(open, close - open + 1);
    const bool has_min = json_int(body, "min", min);
    const bool has_max = json_int(body, "max", max);
    return has_min || has_max;
}

// ---- component bookkeeping --------------------------------------------------------------------------------------------

Component& slot(std::vector<Component>& list, ComponentKind kind) {
    for (auto& c : list) {
        if (c.kind == kind) return c;
    }
    Component fresh;
    fresh.kind = kind;
    list.push_back(fresh);
    return list.back();
}

int rank(Status status) {
    switch (status) {
        case Status::Direct: return 0;
        case Status::Preparation: return 1;
        case Status::BuildIntegration: return 2;
        case Status::RuntimeIntegration: return 3;
        case Status::NativePortRequired: return 4;
        case Status::Unsupported: return 5;
    }
    return 5;
}

void keep(Component& c, const std::string& rel, size_t limit) {
    if (c.files.size() < limit) c.files.push_back(rel);
}

std::string resolve_in_package(const fs::path& root, const std::string& rel) {
    if (rel.empty() || rel[0] == '/' || rel[0] == '\\') return {};
    const std::string clean = [&] {
        std::string r = rel;
        for (char& ch : r) if (ch == '\\') ch = '/';
        return r;
    }();
    if (clean.find("..") != std::string::npos) return {};
    std::error_code ec;
    const fs::path base = root;
    const char* prefixes[] = {"", "exefs/", "lib/"};
    for (const char* prefix : prefixes) {
        const std::string candidate = std::string(prefix) + clean;
        if (fs::is_regular_file(base / fs::u8path(candidate), ec)) return candidate;
    }
    return {};
}


std::string platform_of(const BinaryReport& b) {
    switch (b.format) {
        case BinaryFormat::PE32:
        case BinaryFormat::PE32Plus: return "windows";
        case BinaryFormat::ELF32:
        case BinaryFormat::ELF64: return "linux";
        default: return {};
    }
}

bool binary_has_mod_entry(const BinaryReport& b, const std::vector<uint8_t>& bytes) {
    if (b.format == BinaryFormat::PE32 || b.format == BinaryFormat::PE32Plus ||
        b.format == BinaryFormat::ELF64 || b.format == BinaryFormat::ELF32) {
        for (const auto& e : b.exports) {
            if (e == "nxmod_init" || e == "nxmod_early" || e == "nxp_get_plugin") return true;
        }
        return false;
    }
    return has_mod_entry(bytes);
}

bool starts_with(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

}  // namespace

// ---- public strings ---------------------------------------------------------------------------------------------------

const char* to_string(Status status) {
    switch (status) {
        case Status::Direct: return "direct";
        case Status::Preparation: return "preparation";
        case Status::BuildIntegration: return "build-integration";
        case Status::RuntimeIntegration: return "runtime-integration";
        case Status::NativePortRequired: return "native-port-required";
        case Status::Unsupported: return "unsupported";
    }
    return "unsupported";
}

const char* to_string(Source source) {
    switch (source) {
        case Source::Folder: return "folder";
        case Source::Archive: return "archive";
        case Source::GameBanana: return "gamebanana";
        case Source::Unknown: return "unknown";
    }
    return "unknown";
}

const char* to_string(Platform platform) {
    switch (platform) {
        case Platform::Switch: return "switch";
        case Platform::Emulator: return "emulator";
        case Platform::Native: return "native";
        case Platform::Unknown: return "unknown";
    }
    return "unknown";
}

const char* to_string(ComponentKind kind) {
    switch (kind) {
        case ComponentKind::RomFs: return "romfs";
        case ComponentKind::ExeFsPatch: return "exefs-patch";
        case ComponentKind::ExeFsCode: return "exefs-code";
        case ComponentKind::HookSites: return "hook-sites";
        case ComponentKind::NativePlugin: return "native-plugin";
        case ComponentKind::EmulatorScript: return "emulator-script";
        case ComponentKind::EmulatorConfig: return "emulator-config";
        case ComponentKind::Metadata: return "metadata";
        case ComponentKind::Unknown: return "unknown";
        case ComponentKind::EmulatorPlugin: return "emulator-plugin";
    }
    return "unknown";
}

bool installable(Status status) {
    return rank(status) <= rank(Status::RuntimeIntegration);
}

// ---- format helpers ---------------------------------------------------------------------------------------------------

IpsPatch parse_ips(const std::vector<uint8_t>& bytes) {
    IpsPatch patch;
    const size_t size = bytes.size();
    if (size < 5) {
        patch.error = "shorter than an IPS header";
        return patch;
    }
    const bool wide = bytes[0] == 'I' && bytes[1] == 'P' && bytes[2] == 'S' && bytes[3] == '3' && bytes[4] == '2';
    const bool narrow = bytes[0] == 'P' && bytes[1] == 'A' && bytes[2] == 'T' && bytes[3] == 'C' && bytes[4] == 'H';
    if (!wide && !narrow) {
        patch.error = "no PATCH or IPS32 header";
        return patch;
    }
    patch.wide = wide;
    size_t at = 5;
    const size_t offset_bytes = wide ? 4 : 3;
    while (at < size) {
        const size_t left = size - at;
        if (!wide && left >= 3 && bytes[at] == 'E' && bytes[at + 1] == 'O' && bytes[at + 2] == 'F') {
            patch.valid = true;
            return patch;
        }
        if (wide && left >= 4 && bytes[at] == 'E' && bytes[at + 1] == 'E' && bytes[at + 2] == 'O' && bytes[at + 3] == 'F') {
            patch.valid = true;
            return patch;
        }
        if (left < offset_bytes + 2) {
            patch.error = "a record header is truncated";
            return patch;
        }
        uint64_t offset = 0;
        for (size_t i = 0; i < offset_bytes; ++i) offset = (offset << 8) | bytes[at + i];
        at += offset_bytes;
        const uint32_t length = (static_cast<uint32_t>(bytes[at]) << 8) | bytes[at + 1];
        at += 2;
        if (length == 0) {
            // RLE: a 2-byte run length and one byte of data.
            if (size - at < 3) {
                patch.error = "a run-length record is truncated";
                return patch;
            }
            const uint32_t run = (static_cast<uint32_t>(bytes[at]) << 8) | bytes[at + 1];
            at += 3;
            patch.bytes += run;
        } else {
            if (size - at < length) {
                patch.error = "a record is longer than the file";
                return patch;
            }
            at += length;
            patch.bytes += length;
        }
        ++patch.records;
        if (offset > (1ull << 32)) {
            patch.error = "a record points past any executable";
            return patch;
        }
    }
    // The file ended exactly at a record boundary. Some writers omit the marker, so this is a valid patch.
    patch.valid = patch.records > 0;
    if (!patch.valid) patch.error = "no records";
    return patch;
}

PchtxtPatch parse_pchtxt(const std::string& text) {
    PchtxtPatch patch;
    std::istringstream in(text);
    std::string line;
    bool saw_header = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        line = line.substr(first);
        if (line[0] == '@') {
            if (starts_with(line, "@nsobid-")) {
                std::string value = line.substr(8);
                const size_t space = value.find_first_of(" \t");
                if (space != std::string::npos) value = value.substr(0, space);
                std::transform(value.begin(), value.end(), value.begin(),
                               [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                if (is_hex_build(value)) patch.build = value;
            }
            saw_header = true;
            continue;
        }
        if (line[0] == '/' || line[0] == '#' || line[0] == ';') continue;
        // "offset data": the offset is hex, the data is space-separated hex bytes, and a comment may follow.
        std::istringstream fields(line);
        std::string offset;
        if (!(fields >> offset)) continue;
        if (offset.empty() || !std::all_of(offset.begin(), offset.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            continue;
        }
        std::string rest = line.substr(line.find(offset) + offset.size());
        const size_t comment = rest.find_first_of(";#");
        if (comment != std::string::npos) rest = rest.substr(0, comment);
        const size_t slashes = rest.find("//");
        if (slashes != std::string::npos) rest = rest.substr(0, slashes);
        std::string data;
        for (char c : rest) {
            if (!std::isspace(static_cast<unsigned char>(c))) data += c;
        }
        if (data.empty() || data.size() % 2 != 0 ||
            !std::all_of(data.begin(), data.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            continue;
        }
        ++patch.records;
        patch.bytes += data.size() / 2;
    }
    if (!saw_header) {
        patch.error = "no @nsobid or @flag header";
        return patch;
    }
    if (patch.records == 0) {
        patch.error = "no patch records";
        return patch;
    }
    patch.valid = true;
    return patch;
}

bool has_mod_entry(const std::vector<uint8_t>& bytes) {
    static const char* kEntries[] = {"nxp_get_plugin", "nxmod_init", "nxmod_early"};
    const std::string data(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    for (const char* entry : kEntries) {
        if (data.find(entry) != std::string::npos) return true;
    }
    return false;
}

std::string build_from_name(const std::string& name) {
    std::string stem = base_of(name);
    const size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    std::string text;
    for (char c : stem) {
        if (std::isxdigit(static_cast<unsigned char>(c))) text += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return is_hex_build(text) ? text : std::string();
}

// ---- analysis ---------------------------------------------------------------------------------------------------------

Package analyze(const std::string& root, const AnalyzeOptions& options) {
    Package package;
    package.root = root;
    package.source = options.source;
    package.name = fs::path(root).filename().string();
    if (package.name.empty()) package.name = root;

    std::error_code ec;
    if (!fs::is_directory(fs::u8path(root), ec)) {
        package.summary = "not a folder";
        package.unsupported.push_back("the package folder cannot be read: " + root);
        return package;
    }

    std::vector<std::string> builds;
    std::vector<std::string> patch_details;
    std::string manifest_text;
    bool atmosphere_layout = false;
    bool saw_emulator = false;
    bool saw_switch = false;
    uint64_t romfs_files = 0;
    uint64_t romfs_bytes = 0;

    fs::recursive_directory_iterator it(fs::u8path(root), fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        package.summary = "not readable";
        package.unsupported.push_back("the package folder cannot be listed: " + ec.message());
        return package;
    }

    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        const fs::path path = it->path();
        std::error_code entry_ec;
        const bool link = fs::is_symlink(path, entry_ec);
        if (link && !options.follow_links) {
            package.notes.push_back("skipped a link: " + fs::relative(path, fs::u8path(root), entry_ec).generic_string());
            if (it->is_directory(entry_ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(entry_ec)) continue;

        const std::string rel = fs::relative(path, fs::u8path(root), entry_ec).generic_string();
        if (rel.empty()) continue;
        const std::string lrel = lower(rel);
        const uint64_t size = static_cast<uint64_t>(fs::file_size(path, entry_ec));
        if (entry_ec) continue;

        ++package.files;
        package.bytes += size;
        if (package.files > options.max_files) {
            package.unsupported.push_back("it holds more than " + std::to_string(options.max_files) + " files, which is not a mod");
            break;
        }
        if (package.bytes > options.max_bytes) {
            package.unsupported.push_back("it unpacks to more than " + std::to_string(options.max_bytes >> 30) + " GiB, which is not a mod");
            break;
        }

        const std::string ext = ext_of(lrel);
        const std::string base = base_of(lrel);

        // A manifest is metadata for the package, not a component of its own.
        if (base == "plugin.json" && lrel.find('/') == std::string::npos) {
            manifest_text = read_prefix(path, 256 * 1024);
            continue;
        }
        if (base == "emblemweave.json" && lrel.find('/') == std::string::npos) {
            const std::string text = read_prefix(path, 64 * 1024);
            json_string(text, "title", package.name);
            json_string(text, "author", package.author);
            json_string(text, "version", package.version);
            continue;
        }
        if (base == "mod.toml" && lrel.find('/') == std::string::npos) {
            const std::string text = read_prefix(path, 64 * 1024);
            json_string(text, "name", package.name);
            json_string(text, "author", package.author);
            json_string(text, "version", package.version);
            continue;
        }

        if (starts_with(lrel, "romfs/")) {
            ++romfs_files;
            romfs_bytes += size;
            saw_switch = true;
            Component& c = slot(package.components, ComponentKind::RomFs);
            c.status = Status::Direct;
            c.detail = "game files under romfs/";
            c.reason = "a RomFS overlay is installed as it is";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            continue;
        }
        if (starts_with(lrel, "atmosphere/contents/")) {
            ++romfs_files;
            romfs_bytes += size;
            atmosphere_layout = true;
            saw_switch = true;
            Component& c = slot(package.components, ComponentKind::RomFs);
            c.status = Status::Preparation;
            c.detail = "game files in an Atmosphere content folder";
            c.reason = "the Atmosphere layout is normalised to romfs/ before install";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            continue;
        }

        const bool in_exefs = starts_with(lrel, "exefs/");
        const bool in_lib = starts_with(lrel, "lib/");
        const bool at_root = lrel.find('/') == std::string::npos;
        if ((in_exefs || in_lib || at_root) && (ext == "dll" || ext == "so")) {
            const std::string head = read_prefix(path, 64u << 20);
            const std::vector<uint8_t> bytes(head.begin(), head.end());
            BinaryReport info = inspect_binary(bytes, rel);
            info.file = rel;
            package.binaries.push_back(info);

            Component c;
            c.kind = ComponentKind::ExeFsCode;
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            const std::string bplatform = platform_of(info);
            const bool have_host = !options.host_platform.empty();
            const bool platform_ok = !have_host || (bplatform == lower(options.host_platform));
            const bool arch_ok = options.host_arch.empty() || info.arch == BinaryArch::Unknown ||
                                 to_string(info.arch) == lower(options.host_arch);
            const bool selected = platform_ok && arch_ok;
            const bool mod_entry = binary_has_mod_entry(info, bytes);
            c.platform = bplatform;
            c.arch = info.arch == BinaryArch::Unknown ? std::string() : to_string(info.arch);
            c.binary_format = info.format == BinaryFormat::Unknown ? std::string() : to_string(info.format);
            c.portability = to_string(info.portability);
            c.portability_reason = info.portability_reason;
            c.selected = selected;

            if (!selected) {
                c.status = Status::Direct;
                c.needs_runtime = false;
                c.detail = "a " + (bplatform.empty() ? std::string("native") : bplatform) + " artifact not selected for this host";
                c.reason = "kept for other platforms; " + lower(options.host_platform) +
                           (options.host_arch.empty() ? "" : "/" + lower(options.host_arch)) + " selects another artifact";
                package.notes.push_back("other-platform artifact kept: " + rel);
            } else if (have_host && bplatform == "windows" && lower(options.host_platform) != "windows") {
                c.selected = false;
                c.needs_runtime = false;
                c.detail = "a Windows DLL (not loadable on " + lower(options.host_platform) + ")";
                if (info.portability == Portability::BlockedWindowsSpecific ||
                    info.portability == Portability::FundamentallyIncompatible) {
                    c.status = Status::Unsupported;
                    c.reason = info.portability_reason.empty() ? "the Windows DLL cannot run on this host" : info.portability_reason;
                } else {
                    c.status = Status::NativePortRequired;
                    c.reason = "Windows DLLs cannot be loaded by the native " + lower(options.host_platform) +
                               " runtime; " + info.portability_reason;
                }
                package.unsupported.push_back(rel + ": " + c.reason);
                if (info.portability == Portability::ShimCompatible || info.portability == Portability::SourceRecompile ||
                    info.portability == Portability::PeExecutionCandidate) {
                    package.conversions.push_back("recompile the mod source against Trinity's mod compatibility layer");
                }
            } else if (mod_entry) {
                if (info.portability == Portability::BlockedWindowsSpecific ||
                    info.portability == Portability::FundamentallyIncompatible) {
                    c.status = Status::Unsupported;
                    c.needs_runtime = false;
                    c.reason = info.portability_reason;
                    package.unsupported.push_back(rel + ": " + info.portability_reason);
                } else if (info.portability == Portability::InsufficientlyUnderstood && info.format != BinaryFormat::Unknown) {
                    c.status = Status::Unsupported;
                    c.needs_runtime = false;
                    c.reason = info.portability_reason.empty() ? "the module could not be inspected" : info.portability_reason;
                    package.unsupported.push_back(rel + ": " + c.reason);
                } else {
                    c.status = Status::RuntimeIntegration;
                    c.needs_runtime = true;
                    c.detail = info.format == BinaryFormat::ELF64 || info.format == BinaryFormat::ELF32
                                   ? "a native ELF module the runtime loads"
                                   : "a native module the runtime loads";
                    c.reason = info.portability_reason.empty()
                                   ? "the module exports a mod entry point; the runtime loads it at start"
                                   : info.portability_reason;
                    if (selected && !have_host) c.selected = true;
                    if (selected) package.selected_artifact = rel;
                    for (const auto& a : info.actions) {
                        if (std::find(package.conversions.begin(), package.conversions.end(), a) == package.conversions.end())
                            package.conversions.push_back(a);
                    }
                }
            } else {
                c.status = Status::Unsupported;
                c.detail = info.format == BinaryFormat::ELF64 || info.format == BinaryFormat::ELF32
                               ? "an ELF module with no mod entry point"
                               : "a DLL with no mod entry point";
                c.reason = base_of(rel) + " exports none of nxp_get_plugin, nxmod_init or nxmod_early";
                package.unsupported.push_back(rel + ": the module exports no mod entry point");
            }
            package.components.push_back(c);
            if (in_exefs || in_lib) saw_switch = true;
            continue;
        }
        if (starts_with(lrel, "exefs/")) {
            if (ext == "sites") {
                Component& c = slot(package.components, ComponentKind::HookSites);
                c.status = Status::BuildIntegration;
                c.needs_build = true;
                c.detail = "hook sites in the original executable";
                c.reason = "hook addresses belong to the original executable and must be mapped while the host builds";
                c.bytes += size;
                keep(c, rel, options.max_files_per_component);
                saw_switch = true;
                continue;
            }
            if (ext == "ips" || ext == "ips32") {
                const std::string head = read_prefix(path, 16 * 1024 * 1024);
                const std::vector<uint8_t> bytes(head.begin(), head.end());
                const IpsPatch patch = parse_ips(bytes);
                Component& c = slot(package.components, ComponentKind::ExeFsPatch);
                c.bytes += size;
                keep(c, rel, options.max_files_per_component);
                if (!patch.valid) {
                    c.status = Status::Unsupported;
                    c.detail = "an IPS patch that cannot be read";
                    c.reason = base_of(rel) + ": " + patch.error;
                    package.unsupported.push_back(rel + ": " + patch.error);
                } else {
                    const std::string build = build_from_name(rel);
                    if (!build.empty()) builds.push_back(build);
                    patch_details.push_back(std::string(patch.wide ? "IPS32" : "IPS") + " patch, " +
                                            std::to_string(patch.records) + " record(s)" +
                                            (build.empty() ? "" : ", build " + build));
                    c.status = Status::BuildIntegration;
                    c.needs_build = true;
                    c.detail = patch.wide ? "an IPS32 patch" : "an IPS patch";
                    c.reason = "the host applies the patch to its own copy of the executable while it builds";
                }
                saw_switch = true;
                continue;
            }
            if (ext == "pchtxt") {
                const std::string text = read_prefix(path, 4 * 1024 * 1024);
                const PchtxtPatch patch = parse_pchtxt(text);
                Component& c = slot(package.components, ComponentKind::ExeFsPatch);
                c.bytes += size;
                keep(c, rel, options.max_files_per_component);
                if (!patch.valid) {
                    c.status = Status::Unsupported;
                    c.detail = "a PCHTXT patch that cannot be read";
                    c.reason = base_of(rel) + ": " + patch.error;
                    package.unsupported.push_back(rel + ": " + patch.error);
                } else {
                    if (!patch.build.empty()) builds.push_back(patch.build);
                    patch_details.push_back("PCHTXT patch, " + std::to_string(patch.records) + " record(s)" +
                                            (patch.build.empty() ? "" : ", build " + patch.build));
                    c.status = Status::BuildIntegration;
                    c.needs_build = true;
                    c.detail = "a PCHTXT patch";
                    c.reason = "the host applies the patch to its own copy of the executable while it builds";
                }
                saw_switch = true;
                continue;
            }
            if (ext == "nro") {
                Component& c = slot(package.components, ComponentKind::EmulatorPlugin);
                c.status = Status::NativePortRequired;
                c.detail = "an NRO plugin for an emulator's loader";
                c.reason = "an NRO runs only inside an emulator's plugin loader; the same behaviour needs a native module";
                c.bytes += size;
                keep(c, rel, options.max_files_per_component);
                package.unsupported.push_back(rel + ": an NRO plugin runs only on an emulator's plugin loader");
                saw_emulator = true;
                continue;
            }
            if (ext == "exe" || ext == "bat" || ext == "cmd" || ext == "ps1" || ext == "sh" || ext == "py" || ext == "js") {
                Component& c = slot(package.components, ComponentKind::EmulatorScript);
                // NRO plugins and scripts share this slot. A script must not
                // overwrite the recoverable native-port status when directory
                // iteration visits it after an NRO file.
                if (c.status != Status::NativePortRequired) c.status = Status::Unsupported;
                c.detail = "a script or program";
                c.reason = "a script is never run during analysis or install";
                c.bytes += size;
                keep(c, rel, options.max_files_per_component);
                package.unsupported.push_back(rel + ": an executable or script is never installed or run");
                saw_emulator = true;
                continue;
            }
            Component& c = slot(package.components, ComponentKind::Unknown);
            c.status = Status::Preparation;
            c.detail = "an exefs file this build does not recognise";
            c.reason = "kept with the mod; the host decides whether it is useful";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            package.notes.push_back("kept with the mod: " + rel);
            continue;
        }

        if (ext == "nro") {
            Component& c = slot(package.components, ComponentKind::EmulatorScript);
            c.status = Status::NativePortRequired;
            c.detail = "an NRO plugin for an emulator's loader";
            c.reason = "an NRO runs only inside an emulator's plugin loader; the same behaviour needs a native module";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            package.unsupported.push_back(rel + ": an NRO plugin runs only on an emulator's plugin loader");
            saw_emulator = true;
            continue;
        }
        if (ext == "exe" || ext == "bat" || ext == "cmd" || ext == "ps1" || ext == "sh" || ext == "py" || ext == "js") {
            Component& c = slot(package.components, ComponentKind::EmulatorScript);
            // Keep NRO's native-port status regardless of directory order.
            if (c.status != Status::NativePortRequired) c.status = Status::Unsupported;
            c.detail = "a script or program";
            c.reason = "a script is never run during analysis or install";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            package.unsupported.push_back(rel + ": an executable or script is never installed or run");
            saw_emulator = true;
            continue;
        }
        if (ext == "ini" || ext == "json" || ext == "yaml" || ext == "yml" || ext == "toml") {
            if (base == "plugin.json") continue;
            Component& c = slot(package.components, ComponentKind::EmulatorConfig);
            c.status = Status::Preparation;
            c.detail = "configuration the mod carries";
            c.reason = "kept beside the mod; the host does not merge it into its own settings";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            continue;
        }
        if (base == "readme" || starts_with(base, "readme.") || starts_with(base, "license") || starts_with(base, "licence") ||
            starts_with(base, "changelog") || ext == "md" || ext == "txt") {
            Component& c = slot(package.components, ComponentKind::Metadata);
            c.status = Status::Direct;
            c.detail = "readme, licence or changelog";
            c.reason = "kept with the mod and never installed into the game";
            c.bytes += size;
            keep(c, rel, options.max_files_per_component);
            continue;
        }
        Component& c = slot(package.components, ComponentKind::Unknown);
        c.status = Status::Preparation;
        c.detail = "a file this build does not recognise";
        c.reason = "kept with the mod; the host decides whether it is useful";
        c.bytes += size;
        keep(c, rel, options.max_files_per_component);
        package.notes.push_back("kept with the mod: " + rel);
    }

    // ---- the plugin manifest, when the package has one ----
    if (!manifest_text.empty()) {
        Component& c = slot(package.components, ComponentKind::NativePlugin);
        std::string id, version;
        json_string(manifest_text, "id", id);
        json_string(manifest_text, "version", version);
        const std::vector<std::string> hosts = json_strings(manifest_text, "hosts");
        const std::vector<std::string> caps = json_strings(manifest_text, "capabilities");
        const std::vector<std::string> requires = json_strings(manifest_text, "requires");
        const std::vector<std::string> game_builds = json_strings(manifest_text, "game_builds");
        int abi_min = 0, abi_max = 0;
        const bool has_abi = json_abi(manifest_text, abi_min, abi_max);
        if (!version.empty()) package.version = version;
        for (const auto& cap : caps) package.capabilities.push_back(cap);
        for (const auto& req : requires) package.capabilities.push_back(req);
        if (!id.empty()) package.notes.push_back("plugin id " + id);
        if (!game_builds.empty()) {
            if (package.target_build.empty()) package.target_build = game_builds.front();
            package.notes.push_back("plugin declares " + std::to_string(game_builds.size()) + " compatible game build(s)");
        }
        const bool has_hook_sites = manifest_text.find("\"hook_sites\"") != std::string::npos;
        if (has_hook_sites) package.notes.push_back("plugin declares hook-site requirements; EmblemWeave checks them against the game build");

        std::string entry_windows, entry_linux, entry_windows_x64, entry_linux_x64, entry_linux_arm64;
        const size_t entry_at = manifest_text.find("\"entry\"");
        if (entry_at != std::string::npos) {
            const size_t open = manifest_text.find('{', entry_at);
            const size_t close = manifest_text.find('}', open == std::string::npos ? entry_at : open);
            if (open != std::string::npos && close != std::string::npos) {
                const std::string body = manifest_text.substr(open, close - open + 1);
                json_string(body, "windows", entry_windows);
                json_string(body, "linux", entry_linux);
                json_string(body, "windows-x64", entry_windows_x64);
                json_string(body, "linux-x64", entry_linux_x64);
                json_string(body, "linux-arm64", entry_linux_arm64);
            }
        }
        auto resolve = [&](const std::string& rel) { return rel.empty() ? std::string() : resolve_in_package(root, rel); };
        const bool entry_present = !resolve(entry_windows).empty() || !resolve(entry_linux).empty() ||
                                   !resolve(entry_windows_x64).empty() || !resolve(entry_linux_x64).empty() ||
                                   !resolve(entry_linux_arm64).empty();
        const std::string wanted = lower(options.host_platform);
        const std::string wanted_arch = lower(options.host_arch);
        std::string chosen, chosen_resolved;
        auto consider = [&](const std::string& rel) {
            if (rel.empty()) return false;
            const std::string resolved = resolve_in_package(root, rel);
            if (resolved.empty()) return false;
            chosen = rel;
            chosen_resolved = resolved;
            return true;
        };
        bool platform_entry_ok = true;
        std::string entry_problem;
        if (wanted == "linux") {
            bool ok = false;
            if (wanted_arch == "arm64") ok = consider(entry_linux_arm64);
            if (!ok && wanted_arch == "x64") ok = consider(entry_linux_x64);
            if (!ok) ok = consider(entry_linux);
            platform_entry_ok = ok;
        } else if (wanted == "windows") {
            bool ok = false;
            if (wanted_arch.empty() || wanted_arch == "x64") ok = consider(entry_windows_x64);
            if (!ok) ok = consider(entry_windows);
            platform_entry_ok = ok;
        } else {
            platform_entry_ok = consider(entry_linux) || consider(entry_windows);
        }
        // A manifest entry must resolve to a real binary that matches the requested platform and architecture; otherwise
        // a package that only ships an x64 ELF is not installable on linux/arm64 through its plugin.json.
        const BinaryReport* chosen_report = nullptr;
        if (platform_entry_ok && !chosen_resolved.empty()) {
            for (const auto& b : package.binaries) {
                if (lower(b.file) == lower(chosen_resolved)) { chosen_report = &b; break; }
            }
            if (!wanted.empty()) {
                if (!chosen_report) {
                    const std::string ext = lower(fs::u8path(chosen_resolved).extension().string());
                    const bool format_ok = (wanted == "linux" && ext == ".so") ||
                                           (wanted == "windows" && (ext == ".dll" || ext == ".exe"));
                    if (!format_ok) {
                        platform_entry_ok = false;
                        entry_problem = "plugin.json selects " + chosen_resolved + " which is not a " + wanted + " module";
                    }
                } else {
                    const std::string fmt_plat = platform_of(*chosen_report);
                    const bool format_ok = wanted == "linux"
                        ? (chosen_report->format == BinaryFormat::ELF32 || chosen_report->format == BinaryFormat::ELF64)
                        : (chosen_report->format == BinaryFormat::PE32 || chosen_report->format == BinaryFormat::PE32Plus);
                    const std::string report_arch = to_string(chosen_report->arch);
                    const bool arch_ok = wanted_arch.empty() || report_arch.empty() || report_arch == "unknown" ||
                                         report_arch == wanted_arch;
                    if (!format_ok || fmt_plat != wanted || !arch_ok) {
                        platform_entry_ok = false;
                        entry_problem = "plugin.json selects " + chosen_resolved + " (" +
                            (chosen_report->format == BinaryFormat::Unknown ? "unknown format" : to_string(chosen_report->format)) +
                            ", " + report_arch + ") which does not match host " + wanted +
                            (wanted_arch.empty() ? "" : "/" + wanted_arch);
                        chosen.clear();
                        chosen_resolved.clear();
                        chosen_report = nullptr;
                    }
                }
            }
        }
        if (!platform_entry_ok) {
            chosen.clear();
            chosen_resolved.clear();
            chosen_report = nullptr;
        }
        if (!chosen_resolved.empty()) {
            c.platform = chosen_report ? platform_of(*chosen_report)
                                       : (lower(fs::u8path(chosen_resolved).extension().string()) == ".so" ? "linux" : "windows");
            if (chosen_report) {
                c.arch = to_string(chosen_report->arch);
                c.binary_format = to_string(chosen_report->format);
                c.portability = to_string(chosen_report->portability);
                c.portability_reason = chosen_report->portability_reason;
            } else {
                c.portability = c.platform == "linux" ? "native-linux" : "source-recompile";
            }
            keep(c, chosen_resolved, options.max_files_per_component);
        }
        const bool host_ok = options.host_id.empty() || hosts.empty() ||
                             std::find(hosts.begin(), hosts.end(), options.host_id) != hosts.end();
        const bool abi_ok = !has_abi || (abi_min <= static_cast<int>(kApiVersion) && static_cast<int>(kApiVersion) <= abi_max);
        bool build_ok = true;
        if (!game_builds.empty() && !options.host_build.empty()) {
            build_ok = false;
            const std::string host_build = lower(options.host_build);
            for (const auto& build : game_builds) if (lower(build) == host_build) build_ok = true;
        }
        if (!entry_present) {
            c.status = Status::Unsupported;
            c.detail = "a plugin manifest with no module beside it";
            c.reason = "plugin.json names an entry file that the package does not contain";
            package.unsupported.push_back("plugin.json names an entry file the package does not contain");
        } else if (!platform_entry_ok) {
            c.status = Status::Unsupported;
            c.detail = "a plugin manifest with no " + (wanted.empty() ? std::string("usable") : wanted) + " module entry";
            c.reason = !entry_problem.empty()
                ? entry_problem
                : ("plugin.json provides no " + wanted + " artifact (windows=" +
                   (entry_windows.empty() ? "none" : entry_windows) + ", linux=" +
                   (entry_linux.empty() ? "none" : entry_linux) + ")");
            package.unsupported.push_back(c.reason);
        } else if (!abi_ok) {
            c.status = Status::Unsupported;
            c.detail = "a plugin for another NXP ABI";
            c.reason = "the manifest asks for NXP ABI " + std::to_string(abi_min) + "-" + std::to_string(abi_max) +
                       "; this build provides " + std::to_string(kApiVersion);
            package.unsupported.push_back(c.reason);
        } else if (!host_ok) {
            c.status = Status::Unsupported;
            c.detail = "a plugin that does not list this host";
            c.reason = "the manifest lists " + std::to_string(hosts.size()) + " host(s) and not " + options.host_id;
            package.unsupported.push_back(c.reason);
        } else if (!build_ok) {
            c.status = Status::Unsupported;
            c.detail = "a plugin for another game build";
            c.reason = "the manifest lists " + std::to_string(game_builds.size()) + " compatible game build(s) and not " +
                       options.host_build;
            package.unsupported.push_back(c.reason);
        } else {
            c.status = Status::RuntimeIntegration;
            c.needs_runtime = true;
            c.detail = "a Trinity/NXP plugin package";
            c.reason = "the runtime loads the module and validates its descriptor";
            if (!chosen_resolved.empty()) {
                c.selected = true;
                package.selected_artifact = chosen_resolved;
            }
        }
        package.platform = Platform::Native;
    }

    // ---- host artifact selection when nothing matched ----
    // A package with another platform's binary (or the wrong architecture) is not installable on this host. Multi-platform
    // packages already have a selected artifact and keep the other binaries as harmless extras.
    if (!options.host_platform.empty() && package.selected_artifact.empty()) {
        const std::string host_plat = lower(options.host_platform);
        const std::string host_arch = lower(options.host_arch);
        bool any_code = false;
        for (const auto& c : package.components) {
            if (c.kind == ComponentKind::ExeFsCode && !c.binary_format.empty()) any_code = true;
        }
        if (any_code) {
            for (auto& c : package.components) {
                if (c.kind != ComponentKind::ExeFsCode || c.binary_format.empty() || c.selected) continue;
                const std::string rel = c.files.empty() ? std::string("the module") : c.files.front();
                const bool wrong_platform = c.platform != host_plat;
                if (wrong_platform && c.platform == "windows" && host_plat != "windows") {
                    const bool blocked = c.portability == "blocked-windows-specific" ||
                                         c.portability == "fundamentally-incompatible";
                    c.status = blocked ? Status::Unsupported : Status::NativePortRequired;
                    c.needs_runtime = false;
                    c.reason = blocked
                                    ? (c.portability_reason.empty() ? "the Windows DLL cannot run on this host" : c.portability_reason)
                                    : "Windows DLLs cannot be loaded by the native " + host_plat + " runtime; " +
                                          c.portability_reason;
                    if (!blocked) {
                        package.conversions.push_back("recompile the mod source against Trinity's mod compatibility layer");
                    }
                } else {
                    c.status = Status::NativePortRequired;
                    c.needs_runtime = false;
                    c.reason = "no " + host_plat + (host_arch.empty() ? "" : "/" + host_arch) + " artifact; " + rel + " is " +
                               (c.platform.empty() ? std::string("unknown platform") : c.platform) +
                               (c.arch.empty() ? "" : "/" + c.arch);
                }
                package.unsupported.push_back(rel + ": " + c.reason);
                package.notes.push_back("no matching host artifact: " + rel);
            }
        }
    }

    // ---- the package's own class ----
    Status best = Status::Direct;
    bool any_installable = false;
    for (const auto& c : package.components) {
        if (c.kind == ComponentKind::Metadata) continue;
        if (!installable(c.status)) continue;
        if (!any_installable) {
            best = c.status;
            any_installable = true;
        } else if (rank(c.status) > rank(best)) {
            best = c.status;
        }
    }
    if (!any_installable) {
        // Nothing can be installed. Report the most recoverable reason: "a native port is needed" is something a user
        // or an author can act on, while "unsupported" is the end of the line. Every refusal is still listed.
        best = Status::Unsupported;
        for (const auto& c : package.components) {
            if (c.kind == ComponentKind::Metadata) continue;
            if (rank(c.status) < rank(best)) best = c.status;
        }
    }
    package.status = best;
    package.installable = any_installable;

    // ---- build ids ----
    std::sort(builds.begin(), builds.end());
    builds.erase(std::unique(builds.begin(), builds.end()), builds.end());
    if (builds.size() == 1) {
        package.target_build = builds.front();
        if (!options.host_build.empty() && lower(options.host_build) != lower(package.target_build)) {
            package.unsupported.push_back("its patches are for build " + package.target_build + ", and this host builds " +
                                          options.host_build);
            for (auto& c : package.components) {
                if (c.kind == ComponentKind::ExeFsPatch) {
                    c.status = Status::Unsupported;
                    c.reason = "the patch is for build " + package.target_build + "; this host builds " + options.host_build;
                }
            }
            package.status = Status::Unsupported;
            package.installable = false;
        }
    } else if (builds.size() > 1) {
        package.notes.push_back("its patches name several builds: " + builds.front() + " and others");
    }

    // ---- conversions a host can perform ----
    for (const auto& c : package.components) {
        switch (c.kind) {
            case ComponentKind::RomFs:
                package.conversions.push_back(atmosphere_layout ? "normalise the Atmosphere layout to romfs/"
                                                                : "install the RomFS overlay as it is");
                break;
            case ComponentKind::ExeFsPatch:
                package.conversions.push_back("apply the patch to the host's own executable while it builds");
                break;
            case ComponentKind::HookSites:
                package.conversions.push_back("map hook addresses onto the host's build");
                break;
            case ComponentKind::ExeFsCode:
            case ComponentKind::NativePlugin:
                package.conversions.push_back("load the native module through the runtime");
                break;
            default:
                break;
        }
    }

    // ---- platform ----
    if (saw_emulator) {
        package.platform = Platform::Emulator;
    } else if (package.platform != Platform::Native) {
        bool native_code = false;
        for (const auto& b : package.binaries) {
            if (b.format == BinaryFormat::ELF64 || b.format == BinaryFormat::ELF32) native_code = true;
        }
        package.platform = native_code ? Platform::Native : (saw_switch ? Platform::Switch : Platform::Unknown);
    }
    if (!options.host_platform.empty()) package.host_platform = lower(options.host_platform);
    if (!options.host_arch.empty()) package.host_arch = lower(options.host_arch);

    // ---- summary ----
    std::ostringstream summary;
    bool first = true;
    size_t unusable = 0;
    for (const auto& c : package.components) {
        if (c.kind == ComponentKind::Metadata) continue;
        if (!installable(c.status)) {
            ++unusable;
            continue;
        }
        // A binary kept for another platform is not installed on this host; do not count it as a second component.
        if (c.kind == ComponentKind::ExeFsCode && !c.selected && !c.platform.empty() && !options.host_platform.empty()) {
            continue;
        }
        if (!first) summary << " + ";
        first = false;
        switch (c.kind) {
            case ComponentKind::RomFs:
                summary << romfs_files << " game file" << (romfs_files == 1 ? "" : "s");
                break;
            case ComponentKind::ExeFsPatch:
                summary << (patch_details.empty() ? "a patch" : patch_details.front());
                break;
            case ComponentKind::ExeFsCode:
                summary << "a code mod";
                break;
            case ComponentKind::HookSites:
                summary << "hook sites";
                break;
            case ComponentKind::NativePlugin:
                summary << "a plugin package";
                break;
            case ComponentKind::EmulatorScript:
                summary << "an emulator-only part";
                break;
            case ComponentKind::EmulatorPlugin:
                summary << "an emulator plugin";
                break;
            case ComponentKind::EmulatorConfig:
                summary << "configuration";
                break;
            default:
                summary << "an unrecognised file";
                break;
        }
    }
    if (first) summary << "nothing this build can install";
    if (unusable > 0) {
        summary << " (" << unusable << " part" << (unusable == 1 ? "" : "s") << " cannot be used)";
    }
    package.summary = summary.str();
    if (romfs_files > 0) package.notes.push_back(std::to_string(romfs_files) + " game file(s), " +
                                                 std::to_string(romfs_bytes) + " bytes");
    return package;
}

// ---- reporting --------------------------------------------------------------------------------------------------------

std::string to_json(const Package& p) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"api_version\": " << p.api_version << ",\n";
    out << "  \"name\": \"" << json_escape(p.name) << "\",\n";
    out << "  \"root\": \"" << json_escape(p.root) << "\",\n";
    out << "  \"source\": \"" << to_string(p.source) << "\",\n";
    out << "  \"platform\": \"" << to_string(p.platform) << "\",\n";
    out << "  \"author\": \"" << json_escape(p.author) << "\",\n";
    out << "  \"version\": \"" << json_escape(p.version) << "\",\n";
    out << "  \"target_game\": \"" << json_escape(p.target_game) << "\",\n";
    out << "  \"target_build\": \"" << json_escape(p.target_build) << "\",\n";
    out << "  \"host_platform\": \"" << json_escape(p.host_platform) << "\",\n";
    out << "  \"host_arch\": \"" << json_escape(p.host_arch) << "\",\n";
    out << "  \"selected_artifact\": \"" << json_escape(p.selected_artifact) << "\",\n";
    out << "  \"status\": \"" << to_string(p.status) << "\",\n";
    out << "  \"installable\": " << (p.installable ? "true" : "false") << ",\n";
    out << "  \"summary\": \"" << json_escape(p.summary) << "\",\n";
    out << "  \"files\": " << p.files << ",\n";
    out << "  \"bytes\": " << p.bytes << ",\n";

    auto strings = [&out](const char* key, const std::vector<std::string>& values, bool last) {
        out << "  \"" << key << "\": [";
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) out << ", ";
            out << "\"" << json_escape(values[i]) << "\"";
        }
        out << "]" << (last ? "\n" : ",\n");
    };
    strings("dependencies", p.dependencies, false);
    strings("capabilities", p.capabilities, false);
    strings("conversions", p.conversions, false);
    strings("unsupported", p.unsupported, false);
    strings("notes", p.notes, false);

    out << "  \"components\": [";
    for (size_t i = 0; i < p.components.size(); ++i) {
        const Component& c = p.components[i];
        out << (i ? ",\n" : "\n");
        out << "    {\"kind\": \"" << to_string(c.kind) << "\", \"status\": \"" << to_string(c.status)
            << "\", \"needs_build\": " << (c.needs_build ? "true" : "false")
            << ", \"needs_runtime\": " << (c.needs_runtime ? "true" : "false")
            << ", \"bytes\": " << c.bytes << ", \"detail\": \"" << json_escape(c.detail)
            << "\", \"reason\": \"" << json_escape(c.reason) << "\", \"files\": [";
        for (size_t f = 0; f < c.files.size(); ++f) {
            if (f) out << ", ";
            out << "\"" << json_escape(c.files[f]) << "\"";
        }
        out << "], \"platform\": \"" << json_escape(c.platform)
            << "\", \"arch\": \"" << json_escape(c.arch)
            << "\", \"binary_format\": \"" << json_escape(c.binary_format)
            << "\", \"portability\": \"" << json_escape(c.portability)
            << "\", \"portability_reason\": \"" << json_escape(c.portability_reason)
            << "\", \"selected\": " << (c.selected ? "true" : "false") << "}";
    }
    out << "\n  ],\n";
    out << "  \"binaries\": [";
    for (size_t i = 0; i < p.binaries.size(); ++i) {
        const BinaryReport& b = p.binaries[i];
        out << (i ? ",\n" : "\n");
        auto arr = [&out](const char* key, const std::vector<std::string>& values) {
            out << "\"" << key << "\": [";
            for (size_t k = 0; k < values.size(); ++k) {
                if (k) out << ", ";
                out << "\"" << json_escape(values[k]) << "\"";
            }
            out << "]";
        };
        out << "    {\"file\": \"" << json_escape(b.file) << "\""
            << ", \"format\": \"" << to_string(b.format) << "\""
            << ", \"arch\": \"" << to_string(b.arch) << "\""
            << ", \"machine\": " << b.machine
            << ", \"entry\": " << b.entry
            << ", \"image_size\": " << b.image_size
            << ", \"is_dll\": " << (b.is_dll ? "true" : "false")
            << ", \"is_shared_object\": " << (b.is_shared_object ? "true" : "false")
            << ", \"has_relocations\": " << (b.has_relocations ? "true" : "false")
            << ", \"has_tls\": " << (b.has_tls ? "true" : "false")
            << ", \"has_exceptions\": " << (b.has_exceptions ? "true" : "false")
            << ", \"has_clr\": " << (b.has_clr ? "true" : "false")
            << ", \"has_delay_imports\": " << (b.has_delay_imports ? "true" : "false")
            << ", \"subsystem\": \"" << json_escape(b.subsystem) << "\""
            << ", \"compiler\": \"" << json_escape(b.compiler) << "\""
            << ", \"soname\": \"" << json_escape(b.soname) << "\""
            << ", \"interpreter\": \"" << json_escape(b.interpreter) << "\""
            << ", \"portability\": \"" << to_string(b.portability) << "\""
            << ", \"portability_reason\": \"" << json_escape(b.portability_reason) << "\", ";
        arr("sections", b.sections); out << ", ";
        arr("exports", b.exports); out << ", ";
        arr("imports", b.imports); out << ", ";
        arr("dependencies", b.dependencies); out << ", ";
        arr("delay_imports", b.delay_imports); out << ", ";
        arr("actions", b.actions); out << ", ";
        arr("unsupported", b.unsupported); out << ", ";
        arr("missing_shim_imports", b.missing_shim_imports);
        out << "}";
    }
    out << "\n  ]\n}\n";
    return out.str();
}

}  // namespace trinity::compat
