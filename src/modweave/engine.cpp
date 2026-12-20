// SPDX-License-Identifier: GPL-3.0-or-later
// The format-independent half of ModWeave. Everything here works on Changes and Assets only; the adapter is the only
// component that knows a game format.
#include "trinity/modweave.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>

#include "sha256.h"

namespace trinity::modweave {
namespace fs = std::filesystem;

std::string sha256_hex(const void* data, size_t size) {
    return detail::sha256_hex(static_cast<const uint8_t*>(data), size);
}
std::string sha256_hex(const std::vector<uint8_t>& bytes) {
    return detail::sha256_hex(bytes.empty() ? nullptr : bytes.data(), bytes.size());
}

const char* to_string(ConflictKind kind) {
    switch (kind) {
    case ConflictKind::Compatible: return "compatible";
    case ConflictKind::Identical: return "identical";
    case ConflictKind::OverlappingField: return "overlapping-field";
    case ConflictKind::Structural: return "structural";
    case ConflictKind::DifferentBase: return "different-base";
    case ConflictKind::MissingBaseline: return "missing-baseline";
    case ConflictKind::UnsupportedFormat: return "unsupported-format";
    case ConflictKind::InvalidModification: return "invalid-modification";
    case ConflictKind::Ambiguous: return "ambiguous";
    }
    return "unknown";
}

bool blocks(ConflictKind kind) {
    switch (kind) {
    case ConflictKind::Compatible:
    case ConflictKind::Identical: return false;
    default: return true;
    }
}

namespace {

std::string field_key(const Change& c) { return c.record + '\x1f' + c.field; }

std::string hex(const std::vector<uint8_t>& bytes) {
    static const char* k = "0123456789abcdef";
    std::string s;
    s.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        s += k[b >> 4];
        s += k[b & 15];
    }
    return s;
}

bool parse_hash(const std::string& text, std::string& out) {
    const std::string marker = "\"output_hash\":";
    const size_t at = text.find(marker);
    if (at == std::string::npos) return false;
    const size_t from = text.find('"', at + marker.size());
    if (from == std::string::npos) return false;
    const size_t to = text.find('"', from + 1);
    if (to == std::string::npos) return false;
    out = text.substr(from + 1, to - from - 1);
    return out.size() == 64;
}

Conflict make_conflict(ConflictKind kind, std::vector<std::string> mods, std::string detail) {
    Conflict c;
    c.kind = kind;
    c.mods = std::move(mods);
    c.detail = std::move(detail);
    return c;
}

}  // namespace

std::string fingerprint(const Asset& base_in, const std::vector<ModInput>& mods_in, const Adapter& adapter,
                         const ComposeOptions& options) {
    Asset base = base_in;
    if (base.hash.empty()) base.hash = sha256_hex(base.bytes);

    std::vector<ModInput> mods = mods_in;
    std::sort(mods.begin(), mods.end(), [](const ModInput& a, const ModInput& b) { return a.name < b.name; });

    std::string s;
    s += "modweave/1\n";
    s += "asset " + base.path + " " + base.game + " " + base.hash + "\n";
    s += "adapter " + adapter.name() + " " + std::to_string(adapter.version()) + " " + adapter.format() + "\n";
    for (const ModInput& m : mods) {
        std::string h = m.asset.hash.empty() ? sha256_hex(m.asset.bytes) : m.asset.hash;
        s += "mod " + m.name + " " + m.version + " " + h + "\n";
    }
    s += std::string("option allow_binary=") + (options.allow_binary_regions ? "1" : "0") + "\n";
    s += std::string("option last_mod_wins=") + (options.resolution.last_mod_wins ? "1" : "0") + "\n";
    std::vector<std::string> dis = options.resolution.disable;
    std::sort(dis.begin(), dis.end());
    for (const std::string& d : dis) s += "disable " + d + "\n";
    for (const auto& [k, v] : options.resolution.prefer) s += "prefer " + k + "=" + v + "\n";
    return sha256_hex(s.data(), s.size());
}

ComposeResult compose(const Asset& base_in, const std::vector<ModInput>& mods_in, const Adapter& adapter,
                      const ComposeOptions& options) {
    ComposeResult r;
    Asset base = base_in;
    if (base.hash.empty()) base.hash = sha256_hex(base.bytes);
    r.provenance.base = AssetIdentity{base.path, base.game, base.hash, adapter.format(), adapter.name(), adapter.version()};
    r.provenance.adapter = adapter.name();
    r.provenance.adapter_version = adapter.version();

    if (base.bytes.empty()) {
        r.conflicts.push_back(make_conflict(ConflictKind::MissingBaseline, {}, "the original asset is not available"));
        r.reason = r.conflicts.back().detail;
        return r;
    }
    if (!adapter.probe(base)) {
        r.conflicts.push_back(make_conflict(ConflictKind::UnsupportedFormat, {},
                                            "no adapter can interpret " + (base.path.empty() ? base.hash : base.path)));
        r.reason = r.conflicts.back().detail;
        return r;
    }
    if (!adapter.semantic() && !options.allow_binary_regions) {
        r.conflicts.push_back(make_conflict(
            ConflictKind::Ambiguous, {},
            "this format has no semantic adapter: byte ranges alone cannot prove two changes are independent"));
        r.reason = r.conflicts.back().detail;
        return r;
    }

    std::set<std::string> disabled(options.resolution.disable.begin(), options.resolution.disable.end());
    std::vector<ModInput> mods;
    for (const ModInput& m : mods_in) {
        if (disabled.count(m.name)) continue;
        mods.push_back(m);
    }
    std::sort(mods.begin(), mods.end(), [](const ModInput& a, const ModInput& b) { return a.name < b.name; });
    if (mods.empty()) {
        r.conflicts.push_back(make_conflict(ConflictKind::Ambiguous, {}, "no enabled mod supplies this asset"));
        r.reason = r.conflicts.back().detail;
        return r;
    }

    // 1. what each mod changed, relative to the same baseline
    std::vector<std::vector<Change>> per_mod(mods.size());
    for (size_t i = 0; i < mods.size(); ++i) {
        if (mods[i].asset.hash.empty()) mods[i].asset.hash = sha256_hex(mods[i].asset.bytes);
        r.provenance.mods.emplace_back(mods[i].name, mods[i].asset.hash);

        Diagnostics diag;
        const DiffStatus status = adapter.diff(base, mods[i].asset, per_mod[i], diag);
        if (status == DiffStatus::Ok) continue;
        ConflictKind kind = ConflictKind::InvalidModification;
        if (status == DiffStatus::DifferentBase) kind = ConflictKind::DifferentBase;
        if (status == DiffStatus::Structural) kind = ConflictKind::Structural;
        if (status == DiffStatus::Ambiguous) kind = ConflictKind::Ambiguous;
        for (auto& c : per_mod[i]) c.mod = mods[i].name;
        Conflict c = make_conflict(kind, {mods[i].name}, diag.errors.empty() ? "the modification cannot be read" : diag.errors.front());
        r.conflicts.push_back(std::move(c));
        r.reason = mods[i].name + ": " + r.conflicts.back().detail;
        return r;
    }

    // 2. group by field: identical writes collapse, different writes conflict
    struct Pick {
        Change change;
        std::vector<std::string> mods;
    };
    std::map<std::string, std::vector<Change>> by_field;
    for (size_t i = 0; i < mods.size(); ++i) {
        for (const Change& c : per_mod[i]) {
            Change copy = c;
            copy.mod = mods[i].name;
            by_field[field_key(c)].push_back(std::move(copy));
        }
    }

    std::vector<Pick> picks;
    std::vector<Conflict> blocking;
    for (auto& [key, group] : by_field) {
        const Change& first = group.front();
        bool identical = true;
        for (const Change& c : group) {
            if (c.after != first.after || c.offset != first.offset || c.width != first.width) {
                identical = false;
                break;
            }
        }
        if (identical) {
            Pick p{first, {}};
            for (const Change& c : group) p.mods.push_back(c.mod);
            picks.push_back(std::move(p));
            if (picks.back().mods.size() > 1) {
                Conflict note = make_conflict(ConflictKind::Identical, picks.back().mods,
                                              "both mods write the same value to " + first.record + "/" + first.field);
                note.resolved = true;
                r.conflicts.push_back(std::move(note));
            }
            continue;
        }

        Conflict c = make_conflict(ConflictKind::OverlappingField, {}, "");
        c.record = first.record;
        c.field = first.field;
        for (const Change& ch : group) c.mods.push_back(ch.mod);
        c.detail = first.record + "/" + first.field + " is changed differently by " + c.mods.front() + " and " +
                   c.mods.back();

        // resolutions are written the way a host shows them: "<record>/<field>" or a whole record
        const std::string by_field_key = first.record + "/" + first.field;
        const std::string by_record = first.record;
        auto chosen = group.end();
        const auto pref = options.resolution.prefer.find(by_field_key);
        const auto pref_rec = options.resolution.prefer.find(by_record);
        const std::string* winner = nullptr;
        if (pref != options.resolution.prefer.end()) winner = &pref->second;
        else if (pref_rec != options.resolution.prefer.end()) winner = &pref_rec->second;
        if (winner) {
            for (auto it = group.begin(); it != group.end(); ++it) {
                if (it->mod == *winner) {
                    chosen = it;
                    break;
                }
            }
            if (chosen == group.end()) winner = nullptr;
        }
        if (chosen == group.end() && options.resolution.last_mod_wins) {
            chosen = group.end() - 1;  // deterministic: mods are sorted by name, matching the host's load order
            winner = &chosen->mod;
            c.detail += " (last mod wins, legacy behaviour)";
        }
        if (chosen != group.end()) {
            c.resolved = true;
            c.detail += "; resolved in favour of " + *winner;
            r.conflicts.push_back(c);
            picks.push_back(Pick{*chosen, {*winner}});
        } else {
            c.detail += "; a decision is required";
            blocking.push_back(std::move(c));
        }
    }
    r.conflicts.insert(r.conflicts.end(), blocking.begin(), blocking.end());
    if (!blocking.empty()) {
        r.reason = blocking.front().detail;
        return r;
    }

    // 3. no two chosen writes may share a byte (a field-level hierarchy that overlaps means an ambiguous format)
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) {
        if (a.change.offset != b.change.offset) return a.change.offset < b.change.offset;
        return a.change.mod < b.change.mod;
    });
    for (size_t i = 1; i < picks.size(); ++i) {
        const Change& prev = picks[i - 1].change;
        const Change& cur = picks[i].change;
        if (prev.offset + prev.width > cur.offset) {
            Conflict c = make_conflict(ConflictKind::OverlappingField, {prev.mod, cur.mod},
                                       "the change ranges of " + prev.record + "/" + prev.field + " and " + cur.record +
                                           "/" + cur.field + " overlap");
            c.record = cur.record;
            c.field = cur.field;
            r.conflicts.push_back(c);
            r.reason = c.detail;
            return r;
        }
    }

    std::vector<Change> chosen;
    for (const Pick& p : picks) chosen.push_back(p.change);

    Diagnostics diag;
    Asset out;
    if (!adapter.apply(base, chosen, out, diag)) {
        Conflict c = make_conflict(ConflictKind::InvalidModification, {},
                                   diag.errors.empty() ? "the composed asset could not be written" : diag.errors.front());
        r.conflicts.push_back(c);
        r.reason = c.detail;
        return r;
    }
    out.path = base.path;
    out.game = base.game;
    if (!adapter.validate(out, diag)) {
        Conflict c = make_conflict(ConflictKind::InvalidModification, {},
                                   diag.errors.empty() ? "the composed asset failed validation" : diag.errors.front());
        r.conflicts.push_back(c);
        r.reason = c.detail;
        return r;
    }
    out.hash = sha256_hex(out.bytes);

    r.composed = true;
    r.output = std::move(out);
    r.provenance.applied = chosen;
    r.provenance.conflicts = r.conflicts;
    r.provenance.output_hash = r.output.hash;
    r.provenance.fingerprint = fingerprint(base, mods, adapter, options);
    return r;
}

// ---- cache -------------------------------------------------------------------------------------------------------------

Cache::Cache(std::string dir) : dir_(std::move(dir)) {
    std::error_code ec;
    fs::create_directories(fs::u8path(dir_), ec);
}
Cache::~Cache() = default;
Cache::Cache(Cache&&) noexcept = default;
Cache& Cache::operator=(Cache&&) noexcept = default;

bool Cache::load(const std::string& fp, Asset& out) const {
    const fs::path bin = fs::u8path(dir_) / (fp + ".bin");
    const fs::path meta = fs::u8path(dir_) / (fp + ".json");
    std::ifstream m(meta, std::ios::binary);
    if (!m) return false;
    const std::string text((std::istreambuf_iterator<char>(m)), std::istreambuf_iterator<char>());
    std::string want;
    if (!parse_hash(text, want)) return false;

    std::ifstream in(bin, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (sha256_hex(bytes) != want) return false;  // corrupt entry: a miss, never a wrong answer
    out.bytes = std::move(bytes);
    out.hash = want;
    return true;
}

bool Cache::store(const std::string& fp, const Asset& output, const Provenance& provenance) const {
    std::error_code ec;
    fs::create_directories(fs::u8path(dir_), ec);
    const fs::path bin = fs::u8path(dir_) / (fp + ".bin");
    const fs::path meta = fs::u8path(dir_) / (fp + ".json");
    const fs::path bin_tmp = fs::u8path(dir_) / (fp + ".bin.tmp");
    const fs::path meta_tmp = fs::u8path(dir_) / (fp + ".json.tmp");

    {
        std::ofstream o(bin_tmp, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        o.write(reinterpret_cast<const char*>(output.bytes.data()), static_cast<std::streamsize>(output.bytes.size()));
        o.flush();
        if (!o) return false;
    }
    {
        std::ofstream o(meta_tmp, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        o << to_json(provenance);
        o.flush();
        if (!o) return false;
    }
    std::error_code rm;
    fs::remove(bin, rm);
    fs::remove(meta, rm);
    fs::rename(bin_tmp, bin, ec);
    if (ec) return false;
    fs::rename(meta_tmp, meta, ec);
    return !ec;
}

bool Cache::evict(const std::string& fp) const {
    std::error_code ec;
    const bool a = fs::remove(fs::u8path(dir_) / (fp + ".bin"), ec);
    const bool b = fs::remove(fs::u8path(dir_) / (fp + ".json"), ec);
    return a || b;
}

size_t Cache::evict_adapter_version(const std::string& adapter, uint32_t version) const {
    size_t removed = 0;
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(dir_), ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        if (p.extension() != ".json") continue;
        std::ifstream in(p, std::ios::binary);
        if (!in) continue;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string want_adapter = "\"adapter\":\"" + adapter + "\"";
        const std::string want_version = "\"adapter_version\":" + std::to_string(version);
        if (text.find(want_adapter) != std::string::npos || text.find(want_version) != std::string::npos) continue;
        fs::remove(p, ec);
        fs::remove(p.parent_path() / (p.stem().string() + ".bin"), ec);
        ++removed;
    }
    return removed;
}

// ---- reporting -----------------------------------------------------------------------------------------------------------

namespace {

std::string json_escape(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                out += b;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

}  // namespace

std::string to_json(const Provenance& p) {
    std::string s = "{\n";
    s += "  \"modweave\": " + std::to_string(kApiVersion) + ",\n";
    s += "  \"base\": {\"path\":" + json_escape(p.base.path) + ",\"game\":" + json_escape(p.base.game) +
         ",\"hash\":" + json_escape(p.base.hash) + ",\"format\":" + json_escape(p.base.format) + "},\n";
    s += "  \"adapter\": " + json_escape(p.adapter) + ",\n";
    s += "  \"adapter_version\": " + std::to_string(p.adapter_version) + ",\n";
    s += "  \"output_hash\": " + json_escape(p.output_hash) + ",\n";
    s += "  \"fingerprint\": " + json_escape(p.fingerprint) + ",\n";
    s += "  \"mods\": [";
    for (size_t i = 0; i < p.mods.size(); ++i) {
        if (i) s += ", ";
        s += "{\"name\":" + json_escape(p.mods[i].first) + ",\"hash\":" + json_escape(p.mods[i].second) + "}";
    }
    s += "],\n";
    s += "  \"applied\": [";
    for (size_t i = 0; i < p.applied.size(); ++i) {
        const Change& c = p.applied[i];
        if (i) s += ", ";
        s += "{\"record\":" + json_escape(c.record) + ",\"field\":" + json_escape(c.field) +
             ",\"offset\":" + std::to_string(c.offset) + ",\"width\":" + std::to_string(c.width) +
             ",\"before\":" + json_escape(hex(c.before)) + ",\"after\":" + json_escape(hex(c.after)) +
             ",\"mod\":" + json_escape(c.mod) + "}";
    }
    s += "],\n";
    s += "  \"conflicts\": [";
    for (size_t i = 0; i < p.conflicts.size(); ++i) {
        const Conflict& c = p.conflicts[i];
        if (i) s += ", ";
        s += "{\"kind\":" + json_escape(to_string(c.kind)) + ",\"record\":" + json_escape(c.record) +
             ",\"field\":" + json_escape(c.field) + ",\"resolved\":";
        s += c.resolved ? "true" : "false";
        s += ",\"mods\":[";
        for (size_t j = 0; j < c.mods.size(); ++j) {
            if (j) s += ",";
            s += json_escape(c.mods[j]);
        }
        s += "],\"detail\":" + json_escape(c.detail) + "}";
    }
    s += "]\n}\n";
    return s;
}

}  // namespace trinity::modweave
