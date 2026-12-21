// SPDX-License-Identifier: GPL-3.0-or-later
// trinity-modweave: the host-facing front end. EmblemWeave (Rust) invokes this instead of linking C++, so the engine stays
// in Trinity and the launcher only orchestrates.
//
//   trinity-modweave compose --base Item.bin --asset GameData/Item.bin \
//       --mod "Firebird's Weave=fb.bin" --mod "Weapon Durability=wd.bin" \
//       --adapter fixed --record-size 456 --field durability=75:1 \
//       [--table-offset 320] [--key id] [--out composed.bin] [--provenance report.json] [--cache dir]
//
// Exit codes: 0 composed, 2 refused (conflict or unsupported), 1 usage/I/O error.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "trinity/modweave.h"

namespace mw = trinity::modweave;

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: trinity-modweave compose --base FILE --asset GAMEPATH --mod NAME=FILE [--mod NAME=FILE ...]\n"
                 "         --adapter byte|fixed [--record-size N] [--table-offset N] [--table-size N]\n"
                 "         [--key FIELD] [--field NAME=OFFSET:WIDTH ...] [--game ID]\n"
                 "         [--allow-binary] [--last-mod-wins] [--prefer KEY=MOD] [--disable MOD]\n"
                 "         [--out FILE] [--provenance FILE] [--cache DIR]\n");
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool write_file(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream o(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    if (!o) return false;
    o.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(o);
}

bool split(const std::string& s, char sep, std::string& a, std::string& b) {
    const size_t at = s.find(sep);
    if (at == std::string::npos) return false;
    a = s.substr(0, at);
    b = s.substr(at + 1);
    return true;
}

bool parse_uint(const std::string& s, uint64_t& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtoull(s.c_str(), &end, 0);
    return end && *end == '\0';
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || std::strcmp(argv[1], "compose") != 0) {
        usage();
        return 1;
    }

    mw::Asset base;
    std::vector<mw::ModInput> mods;
    mw::ComposeOptions options;
    mw::FixedRecordSpec spec;
    std::string adapter_name = "byte";
    std::string base_path, out_path, prov_path, cache_dir;
    bool text_seen = false;
    bool verbose = false;

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](std::string& dst) {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        std::string v;
        if (arg == "--base") {
            if (!next(base_path) || !read_file(base_path, base.bytes)) {
                std::fprintf(stderr, "modweave: cannot read the baseline\n");
                return 1;
            }
        } else if (arg == "--asset") {
            if (!next(base.path)) return 1;
        } else if (arg == "--game") {
            if (!next(base.game)) return 1;
        } else if (arg == "--mod") {
            std::string name, file;
            if (!next(v) || !split(v, '=', name, file)) {
                std::fprintf(stderr, "modweave: --mod needs NAME=FILE\n");
                return 1;
            }
            mw::ModInput m;
            m.name = name;
            if (!read_file(file, m.asset.bytes)) {
                std::fprintf(stderr, "modweave: cannot read %s\n", file.c_str());
                return 1;
            }
            m.asset.path = base.path;
            m.asset.game = base.game;
            mods.push_back(std::move(m));
        } else if (arg == "--adapter") {
            if (!next(adapter_name)) return 1;
        } else if (arg == "--record-size") {
            uint64_t n = 0;
            if (!next(v) || !parse_uint(v, n) || n == 0 || n > 0xffffffffull) return 1;
            spec.stride = static_cast<uint32_t>(n);
            text_seen = true;
        } else if (arg == "--table-offset") {
            if (!next(v) || !parse_uint(v, spec.table_offset)) return 1;
        } else if (arg == "--table-size") {
            if (!next(v) || !parse_uint(v, spec.table_size)) return 1;
        } else if (arg == "--key") {
            if (!next(spec.key_field)) return 1;
        } else if (arg == "--field") {
            std::string name, def, off, width;
            if (!next(v) || !split(v, '=', name, def) || !split(def, ':', off, width)) {
                std::fprintf(stderr, "modweave: --field needs NAME=OFFSET:WIDTH\n");
                return 1;
            }
            mw::FieldSpec f;
            f.name = name;
            uint64_t o = 0, w = 0;
            if (!parse_uint(off, o) || !parse_uint(width, w) || w == 0 || w > 8) return 1;
            f.offset = static_cast<uint32_t>(o);
            f.width = static_cast<uint32_t>(w);
            spec.fields.push_back(f);
            text_seen = true;
        } else if (arg == "--allow-binary") {
            options.allow_binary_regions = true;
            text_seen = true;
        } else if (arg == "--last-mod-wins") {
            options.resolution.last_mod_wins = true;
        } else if (arg == "--prefer") {
            std::string key, mod;
            if (!next(v) || !split(v, '=', key, mod)) return 1;
            options.resolution.prefer[key] = mod;
        } else if (arg == "--disable") {
            if (!next(v)) return 1;
            options.resolution.disable.push_back(v);
        } else if (arg == "--out") {
            if (!next(out_path)) return 1;
        } else if (arg == "--provenance") {
            if (!next(prov_path)) return 1;
        } else if (arg == "--verbose") {
            verbose = true;
        } else if (arg == "--cache") {
            if (!next(cache_dir)) return 1;
        } else {
            std::fprintf(stderr, "modweave: unknown option %s\n", arg.c_str());
            usage();
            return 1;
        }
    }

    if (base.bytes.empty() || mods.empty() || !text_seen) {
        usage();
        return 1;
    }

    std::unique_ptr<mw::Adapter> adapter;
    if (adapter_name == "fixed") {
        if (spec.fields.empty()) {
            std::fprintf(stderr, "modweave: the fixed adapter needs at least one --field\n");
            return 1;
        }
        adapter = mw::make_fixed_record_adapter(spec);
    } else if (adapter_name == "byte") {
        adapter = mw::make_byte_region_adapter();
    } else {
        std::fprintf(stderr, "modweave: unknown adapter %s\n", adapter_name.c_str());
        return 1;
    }

    const std::string fp = mw::fingerprint(base, mods, *adapter, options);
    mw::Asset cached;
    if (!cache_dir.empty()) {
        mw::Cache cache(cache_dir);
        if (cache.load(fp, cached)) {
            std::cout << "{\"cached\":true,\"composed\":true,\"output_hash\":\"" << cached.hash << "\"}\n";
            if (!out_path.empty() && !write_file(out_path, cached.bytes)) return 1;
            return 0;
        }
    }

    mw::ComposeResult result = mw::compose(base, mods, *adapter, options);
    if (verbose) {
        std::cout << mw::to_json(result.provenance);
    } else {
        std::cout << "{\"composed\":" << (result.composed ? "true" : "false")
                  << ",\"output_hash\":\"" << result.output.hash << "\",\"applied\":"
                  << result.provenance.applied.size() << ",\"conflicts\":[";
        for (size_t i = 0; i < result.conflicts.size(); ++i) {
            if (i) std::cout << ",";
            std::cout << "\"" << mw::to_string(result.conflicts[i].kind) << "\"";
        }
        std::cout << "],\"reason\":\"" << result.reason << "\"}\n";
    }
    if (!result.composed) {
        std::fprintf(stderr, "modweave: refused: %s\n", result.reason.c_str());
        return 2;
    }

    if (!out_path.empty() && !write_file(out_path, result.output.bytes)) {
        std::fprintf(stderr, "modweave: cannot write %s\n", out_path.c_str());
        return 1;
    }
    if (!prov_path.empty()) {
        std::ofstream o(std::filesystem::u8path(prov_path), std::ios::binary | std::ios::trunc);
        if (!o) return 1;
        o << mw::to_json(result.provenance);
    }
    if (!cache_dir.empty()) {
        mw::Cache cache(cache_dir);
        if (!cache.store(fp, result.output, result.provenance))
            std::fprintf(stderr, "modweave: warning: the composition cache was not written\n");
    }
    return 0;
}
