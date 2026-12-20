// SPDX-License-Identifier: GPL-3.0-or-later
// The two adapters Trinity ships: byte ranges (fallback, never semantic) and fixed-size records (most game data tables).
#include "trinity/modweave.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace trinity::modweave {
namespace {

uint64_t read_be(const uint8_t* p, uint32_t width, bool& ok) {
    ok = true;
    uint64_t v = 0;
    for (uint32_t i = 0; i < width; ++i) v = (v << 8) | p[i];
    return v;
}

std::string hex_bytes(const std::vector<uint8_t>& b) {
    static const char* kHex = "0123456789abcdef";
    std::string s;
    s.reserve(b.size() * 2);
    for (uint8_t c : b) {
        s += kHex[c >> 4];
        s += kHex[c & 15];
    }
    return s;
}

class ByteRegionAdapter final : public Adapter {
public:
    std::string name() const override { return "byte-region"; }
    uint32_t version() const override { return 1; }
    std::string format() const override { return "bytes"; }
    bool semantic() const override { return false; }

    bool probe(const Asset& asset) const override { return !asset.bytes.empty(); }

    DiffStatus diff(const Asset& base, const Asset& modified, std::vector<Change>& out, Diagnostics& diag) const override {
        out.clear();
        if (base.bytes.size() != modified.bytes.size()) {
            diag.error("the sizes differ (" + std::to_string(base.bytes.size()) + " vs " +
                       std::to_string(modified.bytes.size()) + "): byte ranges cannot describe inserts or removals");
            return DiffStatus::Structural;
        }
        for (size_t i = 0; i < base.bytes.size();) {
            if (base.bytes[i] == modified.bytes[i]) {
                ++i;
                continue;
            }
            size_t j = i;
            while (j < base.bytes.size() && base.bytes[j] != modified.bytes[j]) ++j;
            Change c;
            char name[32];
            std::snprintf(name, sizeof name, "0x%llx", static_cast<unsigned long long>(i));
            c.record = "bytes";
            c.field = name;
            c.offset = i;
            c.width = static_cast<uint32_t>(j - i);
            c.before.assign(base.bytes.begin() + i, base.bytes.begin() + j);
            c.after.assign(modified.bytes.begin() + i, modified.bytes.begin() + j);
            out.push_back(std::move(c));
            i = j;
        }
        return DiffStatus::Ok;
    }

    bool apply(const Asset& base, const std::vector<Change>& changes, Asset& out, Diagnostics& diag) const override {
        out = base;
        for (const Change& c : changes) {
            if (c.width == 0 || c.offset > out.bytes.size() || c.width > out.bytes.size() - c.offset) {
                diag.error("change " + c.field + " is out of bounds");
                out.bytes.clear();
                return false;
            }
            if (c.after.size() != c.width) {
                diag.error("change " + c.field + " has a payload of the wrong width");
                out.bytes.clear();
                return false;
            }
            std::memcpy(out.bytes.data() + c.offset, c.after.data(), c.width);
        }
        out.hash.clear();
        return true;
    }

    bool validate(const Asset& asset, Diagnostics& diag) const override {
        if (asset.bytes.empty()) diag.error("the composed asset is empty");
        return diag.ok;
    }
};

class FixedRecordAdapter final : public Adapter {
public:
    explicit FixedRecordAdapter(FixedRecordSpec spec) : spec_(std::move(spec)) {}

    std::string name() const override { return "fixed-record"; }
    uint32_t version() const override { return 1; }
    std::string format() const override { return "fixed-record"; }

    bool probe(const Asset& asset) const override {
        if (spec_.stride == 0 || spec_.table_offset > asset.bytes.size()) return false;
        if (asset.bytes.size() - spec_.table_offset < spec_.stride) return false;
        if (spec_.table_size != 0 && spec_.table_size > asset.bytes.size() - spec_.table_offset) return false;
        for (const FieldSpec& f : spec_.fields) {
            if (f.width != 1 && f.width != 2 && f.width != 4 && f.width != 8) return false;
            if (f.offset > spec_.stride || f.width > spec_.stride - f.offset) return false;
        }
        return true;
    }

    DiffStatus diff(const Asset& base, const Asset& modified, std::vector<Change>& out, Diagnostics& diag) const override {
        out.clear();
        if (!probe(base) || !probe(modified)) {
            diag.error("the bytes are not a fixed-record table this adapter can read");
            return DiffStatus::Invalid;
        }
        const uint64_t base_records = record_count(base);
        const uint64_t mod_records = record_count(modified);
        if (base_records != mod_records) {
            char msg[160];
            std::snprintf(msg, sizeof msg, "the record counts differ (%llu vs %llu): the mod was built on another revision",
                          static_cast<unsigned long long>(base_records), static_cast<unsigned long long>(mod_records));
            diag.error(msg);
            return DiffStatus::DifferentBase;
        }
        std::string dup_key;
        uint64_t dup_first = 0, dup_second = 0;
        if (duplicate_record_key(base, dup_key, dup_first, dup_second)) {
            diag.error("the baseline has duplicate record key " + dup_key + " at records " + std::to_string(dup_first) +
                       " and " + std::to_string(dup_second) + "; record identity is ambiguous");
            return DiffStatus::Ambiguous;
        }
        if (duplicate_record_key(modified, dup_key, dup_first, dup_second)) {
            diag.error("the modified asset has duplicate record key " + dup_key + " at records " +
                       std::to_string(dup_first) + " and " + std::to_string(dup_second) +
                       "; record identity is ambiguous");
            return DiffStatus::Ambiguous;
        }
        for (uint64_t r = 0; r < base_records; ++r) {
            const std::string key = record_key(base, r);
            for (const FieldSpec& f : spec_.fields) {
                const uint64_t at = spec_.table_offset + r * spec_.stride + f.offset;
                const uint8_t* a = base.bytes.data() + at;
                const uint8_t* b = modified.bytes.data() + at;
                if (std::memcmp(a, b, f.width) == 0) continue;
                Change c;
                c.record = key;
                c.field = f.name;
                c.offset = at;
                c.width = f.width;
                c.before.assign(a, a + f.width);
                c.after.assign(b, b + f.width);
                out.push_back(std::move(c));
            }
        }
        return DiffStatus::Ok;
    }

    bool apply(const Asset& base, const std::vector<Change>& changes, Asset& out, Diagnostics& diag) const override {
        if (!probe(base)) {
            diag.error("the baseline is not a fixed-record table this adapter can read");
            return false;
        }
        out = base;
        const uint64_t end = spec_.table_offset + record_count(base) * spec_.stride;
        if (end > out.bytes.size()) {
            diag.error("the record table extends beyond the baseline asset");
            out.bytes.clear();
            return false;
        }
        for (const Change& c : changes) {
            if (c.width == 0 || c.after.size() != c.width) {
                diag.error("change " + c.record + "/" + c.field + " has a payload of the wrong width");
                out.bytes.clear();
                return false;
            }
            if (c.offset < spec_.table_offset || c.offset > end || c.width > end - c.offset) {
                diag.error("change " + c.record + "/" + c.field + " is outside the record table");
                out.bytes.clear();
                return false;
            }
            if (!c.before.empty()) {
                if (c.before.size() != c.width || std::memcmp(out.bytes.data() + c.offset, c.before.data(), c.width) != 0) {
                    diag.error("change " + c.record + "/" + c.field + " is stale: the baseline bytes differ");
                    out.bytes.clear();
                    return false;
                }
            }
            std::memcpy(out.bytes.data() + c.offset, c.after.data(), c.width);
        }
        out.hash.clear();
        return true;
    }

    bool validate(const Asset& asset, Diagnostics& diag) const override {
        if (!probe(asset)) {
            diag.error("the composed asset is not a valid record table");
            return false;
        }
        std::string dup_key;
        uint64_t dup_first = 0, dup_second = 0;
        if (duplicate_record_key(asset, dup_key, dup_first, dup_second)) {
            diag.error("the composed asset has duplicate record key " + dup_key + " at records " +
                       std::to_string(dup_first) + " and " + std::to_string(dup_second) +
                       "; record identity is ambiguous");
            return false;
        }
        return true;
    }

private:
    uint64_t record_count(const Asset& a) const {
        uint64_t bytes = spec_.table_size ? spec_.table_size : a.bytes.size() - spec_.table_offset;
        return bytes / spec_.stride;
    }

    std::string record_key(const Asset& a, uint64_t r) const {
        if (spec_.key_field.empty()) return std::to_string(r);
        for (const FieldSpec& f : spec_.fields) {
            if (f.name != spec_.key_field) continue;
            const uint8_t* p = a.bytes.data() + spec_.table_offset + r * spec_.stride + f.offset;
            bool ok = false;
            const uint64_t v = read_be(p, f.width, ok);
            char buf[24];
            std::snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(v));
            return buf;
        }
        return std::to_string(r);
    }

    bool duplicate_record_key(const Asset& a, std::string& key, uint64_t& first, uint64_t& second) const {
        if (spec_.key_field.empty()) return false;
        std::map<std::string, uint64_t> seen;
        const uint64_t count = record_count(a);
        for (uint64_t r = 0; r < count; ++r) {
            const std::string k = record_key(a, r);
            const auto it = seen.find(k);
            if (it != seen.end()) {
                key = k;
                first = it->second;
                second = r;
                return true;
            }
            seen.emplace(k, r);
        }
        return false;
    }

    FixedRecordSpec spec_;
};

}  // namespace

std::unique_ptr<Adapter> make_byte_region_adapter() { return std::make_unique<ByteRegionAdapter>(); }

std::unique_ptr<Adapter> make_fixed_record_adapter(FixedRecordSpec spec) {
    return std::make_unique<FixedRecordAdapter>(std::move(spec));
}

}  // namespace trinity::modweave
