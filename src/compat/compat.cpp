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
    out = std::atoi(text.c_str() + at);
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

        if (starts_with(lrel, "exefs/")) {
            const std::string inner = lrel.substr(6);
            if (ext == "dll" || ext == "so") {
                const std::string head = read_prefix(path, 4 * 1024 * 1024);
                const std::vector<uint8_t> bytes(head.begin(), head.end());
                Component& c = slot(package.components, ComponentKind::ExeFsCode);
                if (has_mod_entry(bytes)) {
                    c.status = Status::RuntimeIntegration;
                    c.needs_runtime = true;
                    c.detail = "a native module the runtime loads";
                    c.reason = "the module exports a mod entry point; the runtime loads it at start";
                    keep(c, rel, options.max_files_per_component);
                } else {
                    c.status = Status::Unsupported;
                    c.detail = "a DLL with no mod entry point";
                    c.reason = base_of(rel) + " exports none of nxp_get_plugin, nxmod_init or nxmod_early";
                    package.unsupported.push_back(rel + ": the DLL exports no mod entry point");
                }
                c.bytes += size;
                saw_switch = true;
                continue;
            }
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
                c.status = Status::Unsupported;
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
            c.status = Status::Unsupported;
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
        std::string id, version, entry_windows, entry_linux;
        json_string(manifest_text, "id", id);
        json_string(manifest_text, "version", version);
        const std::vector<std::string> hosts = json_strings(manifest_text, "hosts");
        const std::vector<std::string> caps = json_strings(manifest_text, "capabilities");
        int abi_min = 0, abi_max = 0;
        const bool has_abi = json_abi(manifest_text, abi_min, abi_max);
        if (!version.empty()) package.version = version;
        for (const auto& cap : caps) package.capabilities.push_back(cap);
        if (!id.empty()) package.notes.push_back("plugin id " + id);

        const size_t entry_at = manifest_text.find("\"entry\"");
        if (entry_at != std::string::npos) {
            const size_t open = manifest_text.find('{', entry_at);
            const size_t close = manifest_text.find('}', open == std::string::npos ? entry_at : open);
            if (open != std::string::npos && close != std::string::npos) {
                const std::string body = manifest_text.substr(open, close - open + 1);
                json_string(body, "windows", entry_windows);
                json_string(body, "linux", entry_linux);
            }
        }
        const bool entry_present = (!entry_windows.empty() && fs::exists(fs::u8path(root) / "exefs" / entry_windows, ec)) ||
                                   (!entry_linux.empty() && fs::exists(fs::u8path(root) / "exefs" / entry_linux, ec));
        const bool host_ok = options.host_id.empty() || hosts.empty() ||
                             std::find(hosts.begin(), hosts.end(), options.host_id) != hosts.end();
        const bool abi_ok = !has_abi || (abi_min <= static_cast<int>(kApiVersion) && static_cast<int>(kApiVersion) <= abi_max);
        if (!entry_present) {
            c.status = Status::Unsupported;
            c.detail = "a plugin manifest with no module beside it";
            c.reason = "plugin.json names an entry file that the package does not contain";
            package.unsupported.push_back("plugin.json names an entry file the package does not contain");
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
        } else {
            c.status = Status::RuntimeIntegration;
            c.needs_runtime = true;
            c.detail = "a Trinity/NXP plugin package";
            c.reason = "the runtime loads the module and validates its descriptor";
        }
        package.platform = Platform::Native;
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
        package.platform = saw_switch ? Platform::Switch : Platform::Unknown;
    }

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
        out << "]}";
    }
    out << "\n  ]\n}\n";
    return out.str();
}

}  // namespace trinity::compat
