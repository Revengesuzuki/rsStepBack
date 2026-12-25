// SPDX-License-Identifier: GPL-3.0-or-later
// Builds small programs and archives in memory, so no foreign binary is needed.
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "binary.hpp"
#include "inflate.hpp"
#include "release.hpp"

using Data = std::vector<uint8_t>;

class Maker {
public:
    explicit Maker(size_t size = 0, bool big = false) : data(size), big_(big) {}
    void put(size_t at, uint64_t value, unsigned bytes) {
        if (data.size() < at + bytes) data.resize(at + bytes);
        for (unsigned i = 0; i < bytes; ++i)
            data[at + i] = static_cast<uint8_t>(value >> (8 * (big_ ? bytes - 1 - i : i)));
    }
    void text(size_t at, const std::string& s) {
        if (data.size() < at + s.size() + 1) data.resize(at + s.size() + 1);
        std::copy(s.begin(), s.end(), data.begin() + static_cast<std::ptrdiff_t>(at));
    }
    Data data;

private:
    bool big_;
};

struct PeOptions {
    bool wide = true, library = false, is_signed = false;
    uint16_t machine = 0x8664;
    uint16_t major = 6, minor = 0;
    std::vector<std::pair<std::string, std::vector<std::string>>> imports{{"KERNEL32.dll", {"ExitProcess"}}};
    std::vector<uint32_t> version{1, 2, 3, 4};  // empty for none
};

inline Data make_pe(const PeOptions& o = {}) {
    Maker m;
    const size_t pe = 0x80, opt = pe + 24, dirs = opt + (o.wide ? 112 : 96), optional = (o.wide ? 112 : 96) + 128;
    m.put(0, 0x5a4d, 2);
    m.put(0x3c, pe, 4);
    m.put(pe, 0x4550, 4);
    m.put(pe + 4, o.machine, 2);
    m.put(pe + 6, 1, 2);
    m.put(pe + 20, optional, 2);
    m.put(pe + 22, o.library ? 0x2002 : 2, 2);
    m.put(opt, o.wide ? 0x20b : 0x10b, 2);
    m.put(opt + 48, o.major, 2);
    m.put(opt + 50, o.minor, 2);
    m.put(opt + 68, 3, 2);
    m.put(dirs - 4, 16, 4);

    // One section, loaded at 0x1000 and stored at 0x400.
    const size_t raw = 0x400, shift = 0x1000 - raw;
    size_t free = raw + 20 * (o.imports.size() + 1);
    const unsigned step = o.wide ? 8 : 4;
    if (!o.imports.empty()) m.put(dirs + 8, raw + shift, 4), m.put(dirs + 12, 40, 4);
    for (size_t i = 0; i < o.imports.size(); ++i) {
        const auto& [library, names] = o.imports[i];
        const size_t at = raw + 20 * i, list = free;
        free += step * (names.size() + 1);
        m.put(at, list + shift, 4);
        m.put(at + 12, free + shift, 4);
        m.text(free, library);
        free += library.size() + 1;
        for (size_t n = 0; n < names.size(); ++n) {
            if (names[n][0] == '#') {  // by number
                m.put(list + step * n, (uint64_t{1} << (o.wide ? 63 : 31)) | 7, step);
                continue;
            }
            m.put(list + step * n, free + shift, step);
            m.put(free, 0, 2);
            m.text(free + 2, names[n]);
            free += names[n].size() + 3;
        }
        m.put(list + step * names.size(), 0, step);
    }
    if (!o.version.empty()) {
        const size_t rs = (free + 15) / 16 * 16;
        m.put(dirs + 16, rs + shift, 4), m.put(dirs + 20, 200, 4);
        const auto node = [&](size_t at, uint32_t id, uint32_t to) {
            m.put(at + 14, 1, 2), m.put(at + 16, id, 4), m.put(at + 20, to, 4);
        };
        node(rs, 16, 0x80000000u | 24);
        node(rs + 24, 1, 0x80000000u | 48);
        node(rs + 48, 1033, 72);
        const size_t block = rs + 96;
        m.put(rs + 72, block + shift, 4), m.put(rs + 76, 92, 4);
        m.put(block + 40, 0xfeef04bd, 4);
        m.put(block + 48, o.version[0] << 16 | o.version[1], 4);
        m.put(block + 52, o.version[2] << 16 | o.version[3], 4);
        free = block + 92;
        m.put(free, 0, 1);
    }
    const size_t sections = opt + optional, stored = m.data.size() - raw;
    m.put(sections + 8, stored, 4), m.put(sections + 12, 0x1000, 4);
    m.put(sections + 16, stored, 4), m.put(sections + 20, raw, 4);
    if (o.is_signed) {
        const size_t at = m.data.size();
        m.put(at, 16, 4), m.put(at + 4, 0x00020200, 4), m.put(at + 8, 0, 8);
        m.put(dirs + 32, at, 4), m.put(dirs + 36, 16, 4);
    }
    return m.data;
}

struct ElfVersion {
    std::string name;
    bool weak = false;
    std::string user;  // function that uses it
};
struct ElfOptions {
    bool wide = true, big = false, program = true, dynamic = true;
    uint16_t machine = 62;
    std::string library = "libc.so.6";
    std::vector<std::string> more_libraries;
    std::vector<ElfVersion> versions{{"GLIBC_2.17", false, "puts"}};
};

inline Data make_elf(const ElfOptions& o = {}) {
    Maker m(0, o.big);
    const unsigned w = o.wide ? 8 : 4;
    m.data = {0x7f, 'E', 'L', 'F', static_cast<uint8_t>(o.wide ? 2 : 1), static_cast<uint8_t>(o.big ? 2 : 1), 1};
    m.put(16, 3, 2), m.put(18, o.machine, 2);
    const size_t headers = 64;
    m.put(o.wide ? 32 : 28, headers, w);
    m.put(o.wide ? 54 : 42, o.wide ? 56 : 32, 2);
    m.put(o.wide ? 56 : 44, 3, 2);
    const auto segment = [&](size_t i, uint32_t kind, uint64_t offset, uint64_t address, uint64_t size) {
        const size_t at = headers + i * (o.wide ? 56 : 32);
        m.put(at, kind, 4), m.put(at + (o.wide ? 8 : 4), offset, w);
        m.put(at + (o.wide ? 16 : 8), address, w), m.put(at + (o.wide ? 32 : 16), size, w);
    };
    const uint64_t load = 0x10000;
    std::string strings(1, '\0');
    const auto string = [&](const std::string& s) {
        const size_t at = strings.size();
        strings += s + '\0';
        return at;
    };
    size_t at = 0x200;
    std::vector<std::pair<uint64_t, uint64_t>> tags;
    if (o.dynamic) {
        if (!o.library.empty()) tags.push_back({1, string(o.library)});
        for (const auto& l : o.more_libraries) tags.push_back({1, string(l)});
        if (!o.versions.empty()) {
            const size_t needs = at, n = o.versions.size(), symbols = (needs + 16 + 16 * n + 7) / 8 * 8;
            const unsigned size = o.wide ? 24 : 16;
            const size_t marks = symbols + size * (n + 1), hash = (marks + 2 * (n + 1) + 7) / 8 * 8;
            m.put(needs, 1, 2), m.put(needs + 2, n, 2), m.put(needs + 4, string(o.library), 4);
            m.put(needs + 8, 16, 4), m.put(needs + 12, 0, 4);
            for (size_t i = 0; i < n; ++i) {
                const size_t v = needs + 16 + 16 * i;
                m.put(v + 4, o.versions[i].weak ? 2 : 0, 2), m.put(v + 6, i + 2, 2);
                m.put(v + 8, string(o.versions[i].name), 4), m.put(v + 12, i + 1 < n ? 16 : 0, 4);
                m.put(symbols + size * (i + 1), string(o.versions[i].user), 4);
                m.put(symbols + size * (i + 1) + size - 1, 0, 1);
                m.put(marks + 2 * (i + 1), i + 2, 2);
            }
            m.put(hash, 1, 4), m.put(hash + 4, n + 1, 4);
            at = hash + 8;
            tags.push_back({0x6ffffffe, load + needs}), tags.push_back({0x6fffffff, 1});
            tags.push_back({6, load + symbols}), tags.push_back({0x6ffffff0, load + marks});
            tags.push_back({4, load + hash});
        }
        const size_t names = at;
        m.text(names, strings);
        tags.push_back({5, load + names}), tags.push_back({0, 0});
        const size_t dynamic = (m.data.size() + 7) / 8 * 8;
        for (size_t i = 0; i < tags.size(); ++i)
            m.put(dynamic + 2 * w * i, tags[i].first, w), m.put(dynamic + 2 * w * i + w, tags[i].second, w);
        segment(1, 2, dynamic, load + dynamic, 2 * w * tags.size());
    }
    if (o.program) segment(2, 3, 0, 0, 0);
    const size_t end = std::max<size_t>(m.data.size(), 0x200);
    m.put(end, 0, 1);
    segment(0, 1, 0, load, m.data.size());
    return m.data;
}

struct MachOptions {
    uint32_t cpu = 0x0100000c;
    uint32_t type = 2;
    uint32_t minimum = 11u << 16;
    int signature = 2;  // 0 none, 1 ad hoc, 2 certificate
    std::vector<std::string> libraries{"@rpath/libdemo.dylib"};
};

inline Data make_macho(const MachOptions& o = {}) {
    Maker m;
    m.put(0, 0xfeedfacf, 4), m.put(4, o.cpu, 4), m.put(12, o.type, 4);
    size_t at = 32;
    uint32_t commands = 1;
    m.put(at, 0x32, 4), m.put(at + 4, 24, 4), m.put(at + 8, 1, 4), m.put(at + 12, o.minimum, 4), m.put(at + 20, 0, 4);
    at += 24;
    for (const auto& l : o.libraries) {
        const size_t size = (24 + l.size() + 8) / 8 * 8;
        m.put(at + size - 1, 0, 1);
        m.put(at, 0x0c, 4), m.put(at + 4, size, 4), m.put(at + 8, 24, 4), m.text(at + 24, l);
        at += size, ++commands;
    }
    if (o.signature) {
        const size_t blob = at + 16;
        m.put(at, 0x1d, 4), m.put(at + 4, 16, 4), m.put(at + 8, blob, 4), m.put(at + 12, 40, 4);
        Maker s(40, true);
        s.put(0, 0xfade0cc0, 4), s.put(4, 40, 4), s.put(8, 1, 4), s.put(12, 0, 4), s.put(16, 20, 4);
        s.put(20, 0xfade0c02, 4), s.put(32, o.signature == 1 ? 2 : 0, 4);
        m.data.resize(blob);
        m.data.insert(m.data.end(), s.data.begin(), s.data.end());
        ++commands;
    }
    m.put(16, commands, 4);
    return m.data;
}

inline Data make_fat(const std::vector<Data>& parts) {
    Maker m(0, true);
    m.put(0, 0xcafebabe, 4), m.put(4, parts.size(), 4);
    size_t at = 8 + 20 * parts.size();
    for (size_t i = 0; i < parts.size(); ++i) {
        m.put(8 + 20 * i + 8, at, 4), m.put(8 + 20 * i + 12, parts[i].size(), 4), m.put(8 + 20 * i + 16, 0, 4);
        at += parts[i].size();
    }
    for (const Data& p : parts) m.data.insert(m.data.end(), p.begin(), p.end());
    return m.data;
}

struct ZipItem {
    std::string name;
    Data data;
    uint32_t mode = 0100644;
};

inline Data make_zip(const std::vector<ZipItem>& items) {
    Maker m, d;
    for (const ZipItem& i : items) {
        const size_t at = m.data.size(), c = d.data.size();
        const uint32_t crc = rsb::crc32(i.data);
        m.put(at, 0x04034b50, 4), m.put(at + 14, crc, 4), m.put(at + 18, i.data.size(), 4);
        m.put(at + 22, i.data.size(), 4), m.put(at + 26, i.name.size(), 2), m.put(at + 28, 0, 2);
        m.data.insert(m.data.end(), i.name.begin(), i.name.end());
        m.data.insert(m.data.end(), i.data.begin(), i.data.end());
        d.put(c, 0x02014b50, 4), d.put(c + 5, 3, 1), d.put(c + 16, crc, 4), d.put(c + 20, i.data.size(), 4);
        d.put(c + 24, i.data.size(), 4), d.put(c + 28, i.name.size(), 2);
        d.put(c + 38, static_cast<uint64_t>(i.mode) << 16, 4), d.put(c + 42, at, 4);
        d.data.insert(d.data.end(), i.name.begin(), i.name.end());
    }
    const size_t start = m.data.size();
    m.data.insert(m.data.end(), d.data.begin(), d.data.end());
    const size_t end = m.data.size();
    m.put(end, 0x06054b50, 4), m.put(end + 8, items.size(), 2), m.put(end + 10, items.size(), 2);
    m.put(end + 12, end - start, 4), m.put(end + 16, start, 4), m.put(end + 20, 0, 2);
    return m.data;
}

// A release that lives in memory.
inline std::unique_ptr<rsb::Release> release(const std::vector<ZipItem>& items) {
    return rsb::open_zip(make_zip(items));
}
