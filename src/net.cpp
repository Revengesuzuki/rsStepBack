// SPDX-License-Identifier: GPL-3.0-or-later
// The names of other files inside a .NET file. Tables and columns are those of
// ECMA-335, partition II, chapters 22 and 24.
#include <algorithm>
#include <array>
#include <string_view>

#include "binary.hpp"

namespace rsb {
namespace {

// Columns of the tables up to AssemblyRef, one letter each:
// 2, 4  a number of that many bytes
// s g b an index into the heap of names, GUIDs or blobs
// t     an index into the table named by the next two hexadecimal digits
// A-K   an index that can point into one of several tables, listed below
constexpr std::array<std::string_view, 0x24> tables{
    "2sggg", "Kss",     "4ssAt04t06", "t04",    "2sb",    "t06",  "422sbt08", "t08",  "22s",  "t02A",     "Fsb",   "2Bb",
    "CJb",   "Db",      "2Eb",        "24t02",  "4t04",   "b",    "t02t14",   "t14",  "2sA",  "t02t17",   "t17",   "2sb",
    "2t06G", "t02HH",   "s",          "b",      "2Ist1a", "4t04", "44",       "4",    "422224bss", "4",   "444",   "22224bssb"};
constexpr size_t module_ref = 0x1a, assembly_ref = 0x23;

struct Choice {
    unsigned bits;  // that say which table is meant
    std::string_view tables;
};
constexpr std::array<Choice, 11> choices{{{2, "02011b"},
                                          {2, "040817"},
                                          {5, "0604010208090a000e1714111a1b20232627282a2c2b"},
                                          {1, "0408"},
                                          {2, "020620"},
                                          {3, "02011a061b"},
                                          {1, "1417"},
                                          {1, "060a"},
                                          {1, "0406"},
                                          {3, "060a"},
                                          {2, "001a2301"}}};

size_t table_number(std::string_view two) {
    const auto digit = [](char c) { return static_cast<size_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    return digit(two[0]) * 16 + digit(two[1]);
}

class Tables {
public:
    Tables(Bytes data, Bytes names) : data_(data), names_(names) {
        heaps_ = data.u8(6);
        const uint64_t present = data.u64(8);
        uint64_t at = 24;
        for (size_t i = 0; i < 64; ++i)
            if (present >> i & 1) rows_[i] = data.u32(at), at += 4;
        if (heaps_ & 0x40) at += 4;
        for (size_t i = 0; i < tables.size(); ++i) {
            start_[i] = at;
            at += uint64_t{rows_[i]} * width(tables[i]);
        }
    }

    // The names in one table. They are in the column after `skip`.
    void names(size_t table, std::string_view skip, std::set<std::string>& out) const {
        const uint64_t row = width(tables[table]), column = width(skip);
        data_.part(start_[table], rows_[table] * row);  // all of it must be there
        if (rows_[table] > 100'000) throw Damaged("list of references far too large");
        for (uint64_t i = 0; i < rows_[table]; ++i) {
            const uint64_t at = start_[table] + i * row + column;
            const uint32_t name = heaps_ & 1 ? data_.u32(at) : data_.u16(at);
            if (name) out.insert(plain_library(names_.text(name)));
        }
    }

private:
    uint64_t width(std::string_view columns) const {
        uint64_t sum = 0;
        for (size_t i = 0; i < columns.size(); ++i) {
            const char c = columns[i];
            if (c == '2' || c == '4') {
                sum += static_cast<unsigned>(c - '0');
            } else if (c == 's' || c == 'g' || c == 'b') {
                sum += heaps_ & (c == 's' ? 1 : c == 'g' ? 2 : 4) ? 4 : 2;
            } else if (c == 't') {
                sum += rows_[table_number(columns.substr(i + 1, 2))] > 0xffff ? 4 : 2;
                i += 2;
            } else {
                const Choice& choice = choices[static_cast<size_t>(c - 'A')];
                uint32_t most = 0;
                for (size_t k = 0; k < choice.tables.size(); k += 2)
                    most = std::max(most, rows_[table_number(choice.tables.substr(k, 2))]);
                sum += most >= 1u << (16 - choice.bits) ? 4 : 2;
            }
        }
        return sum;
    }

    Bytes data_, names_;
    unsigned heaps_ = 0;
    std::array<uint32_t, 64> rows_{};
    std::array<uint64_t, tables.size()> start_{};
};

}  // namespace

std::string plain_library(const std::string& name) {
    std::string out = name.substr(name.find_last_of("/\\") + 1);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    for (const std::string end : {".dll", ".exe", ".dylib", ".so"})
        if (out.size() > end.size() && out.ends_with(end)) out.erase(out.size() - end.size());
    if (const size_t at = out.find(".so."); at != std::string::npos && at + 4 < out.size() && out[at + 4] <= '9') out.erase(at);
    return out.starts_with("lib") ? out.substr(3) : out;
}

void read_net(Bytes metadata, std::set<std::string>& out) {
    if (metadata.u32(0) != 0x424a5342) throw Damaged("unknown .NET metadata");
    uint64_t at = 16 + uint64_t{metadata.u32(12)};
    const unsigned streams = metadata.u16(at + 2);
    at += 4;
    Bytes tables_part, names;
    for (unsigned i = 0; i < streams; ++i) {
        const Bytes part = metadata.part(metadata.u32(at), metadata.u32(at + 4));
        const std::string name = metadata.text(at + 8, 32);
        if (name == "#~" || name == "#-") tables_part = part;
        if (name == "#Strings") names = part;
        at += 8 + (name.size() + 4) / 4 * 4;
    }
    const Tables all(tables_part, names);
    all.names(module_ref, "", out);
    all.names(assembly_ref, "22224b", out);
}

}  // namespace rsb
