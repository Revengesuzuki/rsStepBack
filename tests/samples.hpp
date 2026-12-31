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

// Text with some repetition, for the packed samples.
inline std::string words() {
    std::string out;
    for (int i = 0; i < 300; ++i)
        out += std::to_string(i * 7919 % 1000) + (i % 3 == 0 ? " alpha\n" : i % 3 == 1 ? " beta\n" : " gamma\n");
    return out;
}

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

inline Data tagged(uint8_t tag, const std::vector<Data>& parts, bool open_end = false) {
    Data body;
    for (const Data& p : parts) body.insert(body.end(), p.begin(), p.end());
    Data out{tag};
    if (open_end) {
        out.push_back(0x80);
        body.resize(body.size() + 2);
    } else if (body.size() < 0x80) {
        out.push_back(static_cast<uint8_t>(body.size()));
    } else {
        for (const size_t b : {size_t{0x82}, body.size() >> 8, body.size() & 255}) out.push_back(static_cast<uint8_t>(b));
    }
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

struct SignerOptions {
    std::string common, organisation, unit;
    uint8_t text = 0x0c;    // UTF-8
    bool open_end = false;  // lengths left out, as Apple writes them
    uint8_t wanted = 7;     // serial number the signature names, the certificate has 7
    std::string number = {}, country = {};  // of the company in the public register
};

// The parts of a signature that name its certificate, without real keys.
inline Data make_cms(const SignerOptions& o) {
    const auto name = [&](const std::string& common, const std::string& organisation, const std::string& unit,
                          const std::string& number = {}, const std::string& country = {}) {
        std::vector<Data> parts;
        for (const auto& [kind, value] : {std::pair{uint8_t{6}, country}, {uint8_t{11}, unit}, {uint8_t{10}, organisation}, {uint8_t{5}, number}, {uint8_t{3}, common}})
            if (!value.empty())
                parts.push_back(tagged(0x31, {tagged(0x30, {{6, 3, 0x55, 4, kind}, tagged(o.text, {{value.begin(), value.end()}})})}));
        return tagged(0x30, parts);
    };
    const Data issuer = name("Some CA", "", ""), other = name("Other CA", "", ""), empty = tagged(0x30, {});
    const auto certificate = [&](uint8_t serial, const Data& by, const Data& subject) {
        return tagged(0x30, {tagged(0x30, {{0xa0, 3, 2, 1, 2}, {2, 1, serial}, empty, by, empty, subject, empty}), empty});
    };
    const Data signed_data = tagged(0x30, {{2, 1, 1}, {0x31, 0}, empty,
        tagged(0xa0, {{0xa1, 2, 5, 0}, certificate(1, issuer, issuer), certificate(7, other, other), certificate(7, issuer, name(o.common, o.organisation, o.unit, o.number, o.country))}, o.open_end),
        tagged(0x31, {tagged(0x30, {{2, 1, 1}, tagged(0x30, {issuer, {2, 1, o.wanted}}), empty})})}, o.open_end);
    return tagged(0x30, {{6, 9, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 7, 2}, tagged(0xa0, {signed_data}, o.open_end)}, o.open_end);
}

// Tables of a .NET file: one method, one native library when the first name
// ends in .dll, and the other names as assemblies.
inline Data make_net(const std::vector<std::string>& names) {
    std::string strings(1, '\0');
    std::vector<size_t> native, managed;
    for (const std::string& n : names) {
        (n.ends_with(".dll") ? native : managed).push_back(strings.size());
        strings += n + '\0';
    }
    Maker t;
    t.put(4, 2, 1), t.put(6, 0, 1);
    t.put(8, uint64_t{1} | uint64_t{1} << 6 | uint64_t{1} << 0x1a | uint64_t{1} << 0x23, 8), t.put(16, 0, 8);
    t.put(24, 1, 4), t.put(28, 1, 4), t.put(32, native.size(), 4), t.put(36, managed.size(), 4);
    size_t at = 40 + 10 + 14;  // after the module and the method
    t.put(at, 0, 2);
    for (const size_t n : native) t.put(at, n, 2), at += 2;
    for (const size_t n : managed) t.put(at + 14, n, 2), t.put(at + 18, 0, 2), at += 20;
    Maker m;
    m.put(0, 0x424a5342, 4), m.put(12, 4, 4), m.text(16, "v4"), m.put(20, 0, 2), m.put(22, 2, 2);
    const size_t first = 24 + 12 + 20, second = first + t.data.size();
    m.put(24, first, 4), m.put(28, t.data.size(), 4), m.text(32, "#~");
    m.put(36, second, 4), m.put(40, strings.size(), 4), m.text(44, "#Strings");
    m.put(first - 1, 0, 1);
    m.data.insert(m.data.end(), t.data.begin(), t.data.end());
    m.data.insert(m.data.end(), strings.begin(), strings.end());
    return m.data;
}

struct PeOptions {
    bool wide = true, library = false, is_signed = false;
    Data certificate;  // CMS message for a signed file
    uint32_t net = 0;  // flags of a .NET file
    std::vector<std::string> references;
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
    if (o.net) {
        const size_t at = (free + 7) / 8 * 8;
        m.put(dirs + 112, at + shift, 4), m.put(dirs + 116, 72, 4), m.put(at + 16, o.net, 4), m.put(at + 71, 0, 1);
        const Data metadata = make_net(o.references);
        m.put(at + 8, at + 72 + shift, 4), m.put(at + 12, metadata.size(), 4);
        m.data.insert(m.data.end(), metadata.begin(), metadata.end());
        free = m.data.size();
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
        const size_t size = 8 + std::max<size_t>(o.certificate.size(), 8);
        m.put(at, size, 4), m.put(at + 4, 0x00020200, 4), m.put(at + size - 1, 0, 1);
        std::copy(o.certificate.begin(), o.certificate.end(), m.data.begin() + static_cast<std::ptrdiff_t>(at) + 8);
        m.put(dirs + 32, at, 4), m.put(dirs + 36, size, 4);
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
    std::string name;  // of a library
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
        if (!o.name.empty()) tags.push_back({14, string(o.name)});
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

// `program` with files packed behind it the way PyInstaller does it. The first one is compressed
// and named as the Python library.
// `last` is the kind of the last file: b for a program or library, x for data.
inline Data make_pyinstaller(Data program, const std::vector<std::pair<std::string, Data>>& files, char last = 'b') {
    Maker content(0, true), list(0, true);
    for (const auto& [name, data] : files) {
        const size_t at = content.data.size(), entry = list.data.size();
        const bool packed = at == 0;
        if (packed) {  // zlib header and one stored block
            for (const size_t b : {size_t{0x78}, size_t{1}, size_t{1}, data.size() & 255, data.size() >> 8, ~data.size() & 255, ~(data.size() >> 8) & 255})
                content.data.push_back(static_cast<uint8_t>(b));
        }
        content.data.insert(content.data.end(), data.begin(), data.end());
        if (packed) {
            uint32_t low = 1, high = 0;
            for (const uint8_t v : data) low = (low + v) % 65521, high = (high + low) % 65521;
            content.put(content.data.size(), high << 16 | low, 4);
        }
        list.put(entry, 18 + name.size() + 1, 4), list.put(entry + 4, at, 4), list.put(entry + 8, content.data.size() - at, 4);
        list.put(entry + 12, data.size(), 4), list.put(entry + 16, packed, 1), list.put(entry + 17, static_cast<uint8_t>(&data == &files.back().second ? last : 'b'), 1), list.text(entry + 18, name);
    }
    const size_t where = content.data.size();
    content.data.insert(content.data.end(), list.data.begin(), list.data.end());
    const size_t end = content.data.size();
    content.put(end, 0x4d45490c0b0a0b0e, 8), content.put(end + 8, end + 88, 4), content.put(end + 12, where, 4);
    content.put(end + 16, list.data.size(), 4), content.put(end + 20, 311, 4), content.put(end + 87, 0, 1);
    content.text(end + 24, files[0].first.substr(files[0].first.rfind('/') + 1));
    program.insert(program.end(), content.data.begin(), content.data.end());
    return program;
}

struct MachOptions {
    uint32_t cpu = 0x0100000c;
    uint32_t type = 2;
    uint32_t minimum = 11u << 16;
    int signature = 2;  // 0 none, 1 ad hoc, 2 certificate
    Data certificate;   // CMS message
    std::vector<std::string> libraries{"@rpath/libdemo.dylib"};
    std::vector<std::string> weak = {};  // the program starts without these
    size_t content = 0;  // size of a segment at the end, for a file without signature
};

inline Data make_macho(const MachOptions& o = {}) {
    Maker m;
    m.put(0, 0xfeedfacf, 4), m.put(4, o.cpu, 4), m.put(12, o.type, 4);
    size_t at = 32;
    uint32_t commands = 1;
    m.put(at, 0x32, 4), m.put(at + 4, 24, 4), m.put(at + 8, 1, 4), m.put(at + 12, o.minimum, 4), m.put(at + 20, 0, 4);
    at += 24;
    for (size_t i = 0; i < o.libraries.size() + o.weak.size(); ++i) {
        const bool weak = i >= o.libraries.size();
        const std::string& l = weak ? o.weak[i - o.libraries.size()] : o.libraries[i];
        const size_t size = (24 + l.size() + 8) / 8 * 8;
        m.put(at + size - 1, 0, 1);
        m.put(at, weak ? 0x80000018 : 0x0c, 4), m.put(at + 4, size, 4), m.put(at + 8, 24, 4), m.text(at + 24, l);
        at += size, ++commands;
    }
    if (o.signature) {
        const size_t blob = at + 16, size = 56 + o.certificate.size();
        m.put(at, 0x1d, 4), m.put(at + 4, 16, 4), m.put(at + 8, blob, 4), m.put(at + 12, size, 4);
        Maker s(size, true);
        s.put(0, 0xfade0cc0, 4), s.put(4, size, 4), s.put(8, 2, 4), s.put(12, 0, 4), s.put(16, 28, 4);
        s.put(20, 0x10000, 4), s.put(24, 48, 4);
        s.put(28, 0xfade0c02, 4), s.put(40, o.signature == 1 ? 2 : 0, 4);
        s.put(48, 0xfade0b01, 4), s.put(52, 8 + o.certificate.size(), 4);
        std::copy(o.certificate.begin(), o.certificate.end(), s.data.begin() + 56);
        m.data.resize(blob);
        m.data.insert(m.data.end(), s.data.begin(), s.data.end());
        ++commands;
    }
    if (o.content) {
        const size_t start = at + 200;
        m.put(at + 71, 0, 1);
        m.put(at, 0x19, 4), m.put(at + 4, 72, 4), m.put(at + 40, start, 8), m.put(at + 48, o.content, 8);
        m.data.resize(start + o.content);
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

// A program with a squashfs image behind it.
inline Data appimage(const Data& image) {
    Data d = make_elf();
    d[8] = 'A', d[9] = 'I', d[10] = 2;
    Maker m;
    m.data = d;
    m.put(40, d.size(), 8);  // an empty section table marks the end of the program
    m.data.insert(m.data.end(), image.begin(), image.end());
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

struct TarItem {
    std::string name;
    Data data;
    char kind = '0';
    std::string link = {};
    unsigned mode = 0;
};

inline void seal_tar(Data& d, size_t at) {
    std::fill_n(d.begin() + static_cast<std::ptrdiff_t>(at) + 148, 8, uint8_t{' '});
    uint32_t sum = 0;
    for (size_t i = 0; i < 512; ++i) sum += d[at + i];
    for (int i = 5; i >= 0; --i, sum /= 8) d[at + 148 + static_cast<size_t>(i)] = static_cast<uint8_t>('0' + sum % 8);
    d[at + 154] = 0;
}

inline Data make_tar(const std::vector<TarItem>& items, bool end = true) {
    Data out;
    for (const TarItem& t : items) {
        const size_t at = out.size();
        out.resize(at + 512);
        const auto text = [&](size_t to, const std::string& s) {
            std::copy(s.begin(), s.end(), out.begin() + static_cast<std::ptrdiff_t>(at + to));
        };
        text(0, t.name.substr(0, 100)), text(157, t.link), text(257, "ustar"), text(263, "00");
        size_t size = t.data.size();
        for (size_t i = 11; i-- > 0; size /= 8) out[at + 124 + i] = static_cast<uint8_t>('0' + size % 8);
        out[at + 156] = static_cast<uint8_t>(t.kind);
        for (unsigned i = 0, mode = t.mode; i < 7; ++i, mode /= 8) out[at + 106 - i] = static_cast<uint8_t>('0' + mode % 8);
        seal_tar(out, at);
        out.insert(out.end(), t.data.begin(), t.data.end());
        out.resize((out.size() + 511) / 512 * 512);
    }
    if (end) out.resize(out.size() + 1024);
    return out;
}

// One line about the next file, or with 'g' about all that follow.
inline TarItem pax(const std::string& key, const std::string& value, char kind = 'x') {
    const std::string line = " " + key + "=" + value + "\n";
    size_t length = line.size() + 1;
    while (std::to_string(length).size() + line.size() != length) ++length;
    const std::string all = std::to_string(length) + line;
    return {"pax", {all.begin(), all.end()}, kind};
}

// Stored without packing.
inline Data make_gz(const Data& content) {
    Data out{0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
    for (size_t at = 0;;) {
        const size_t n = std::min<size_t>(content.size() - at, 65535);
        const bool last = at + n == content.size();
        for (const size_t v : {size_t{last}, n & 255, n >> 8, ~n & 255, ~n >> 8 & 255}) out.push_back(static_cast<uint8_t>(v));
        out.insert(out.end(), content.begin() + static_cast<std::ptrdiff_t>(at), content.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        if (last) break;
    }
    for (const uint32_t v : {rsb::crc32(content), static_cast<uint32_t>(content.size())})
        for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> 8 * i));
    return out;
}

// Really packed, so that a small file can become a large one: one block with the fixed
// codes, where repeated bytes are taken from the last place that began with the same four.
inline Data pack_gz(const Data& content) {
    Data out{0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
    uint32_t held = 0;
    unsigned count = 0;
    const auto bits = [&](uint32_t v, unsigned n) {
        for (held |= v << count, count += n; count >= 8; count -= 8, held >>= 8) out.push_back(static_cast<uint8_t>(held));
    };
    const auto code = [&](uint32_t v, unsigned n) {  // the first bit of a code comes first
        uint32_t turned = 0;
        for (unsigned i = 0; i < n; ++i) turned |= (v >> i & 1) << (n - 1 - i);
        bits(turned, n);
    };
    const auto symbol = [&](unsigned s) {
        if (s < 144) code(0x30 + s, 8);
        else if (s < 256) code(0x190 + s - 144, 9);
        else if (s < 280) code(s - 256, 7);
        else code(0xc0 + s - 280, 8);
    };
    bits(1, 1), bits(1, 2);
    std::vector<size_t> last(1 << 16, SIZE_MAX);
    const size_t size = content.size();
    for (size_t at = 0; at < size;) {
        size_t length = 0, from = 0;
        if (at + 258 <= size) {
            uint32_t four = 0;
            for (size_t i = 0; i < 4; ++i) four = four << 8 | content[at + i];
            size_t& place = last[four * 2654435761u >> 16];
            from = std::exchange(place, at);
            if (from != SIZE_MAX && at - from <= 32768)
                while (length < 258 && content[from + length] == content[at + length]) ++length;
        }
        if (length < 258) {  // only the longest matches, that is enough here
            symbol(content[at++]);
            continue;
        }
        symbol(285);
        const size_t distance = at - from;
        unsigned extra = 0;
        while (distance - 1 >= size_t{4} << extra) ++extra;
        const size_t half = (distance - 1) >> extra;  // 0 to 3
        code(static_cast<uint32_t>(2 * extra + half), 5), bits(static_cast<uint32_t>((distance - 1) & ((size_t{1} << extra) - 1)), extra);
        at += 258;
    }
    symbol(256);
    if (count) bits(0, 8 - count);
    for (const uint32_t v : {rsb::crc32(content), static_cast<uint32_t>(size)})
        for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> 8 * i));
    return out;
}

// A squashfs image with one folder, where `count` names show the same content. They are hard
// links, or with `apart` files of their own, each in its own packed piece of the table.
inline Data make_squashfs(const Data& content, size_t count, bool apart) {
    const auto number = [](Data& d, uint64_t v, unsigned bytes) {
        for (; bytes; --bytes, v >>= 8) d.push_back(static_cast<uint8_t>(v));
    };
    // As zlib data: the gzip form without its first ten and last eight bytes, and another checksum.
    const auto piece = [&](Data d) {
        d.resize(8192);
        const Data gz = pack_gz(d);
        uint32_t low = 1, high = 0;
        for (const uint8_t b : d) low = (low + b) % 65521, high = (high + low) % 65521;
        Data out;
        number(out, gz.size() - 18 + 6, 2), out.push_back(0x78), out.push_back(1);
        out.insert(out.end(), gz.begin() + 10, gz.end() - 8);
        for (const uint32_t v : {high >> 8, high & 255, low >> 8, low & 255}) out.push_back(static_cast<uint8_t>(v));
        return out;
    };
    constexpr size_t block = 131072;
    Data one, list, folder, table, names;
    number(one, 2, 2), number(one, 0755, 2), number(one, 0, 8), number(one, 1, 4);
    number(one, 96, 4), number(one, 0xffffffff, 4), number(one, 0, 4), number(one, content.size(), 4);
    for (size_t at = 0; at < content.size(); at += block) number(one, 1 << 24 | std::min(block, content.size() - at), 4);
    const Data packed = piece(one);
    for (size_t i = 0; i < count; ++i) {
        const std::string name = std::to_string(100'000 + i);
        if (i == 0 || apart) table.insert(table.end(), packed.begin(), packed.end());
        number(list, 0, 4), number(list, table.size() - packed.size(), 4), number(list, 1, 4);
        number(list, 0, 2), number(list, 0, 2), number(list, 2, 2), number(list, name.size() - 1, 2);
        list.insert(list.end(), name.begin(), name.end());
    }
    const size_t root = table.size(), inodes = 96 + content.size();
    number(folder, 8, 2), number(folder, 0755, 2), number(folder, 0, 8), number(folder, 9, 4);
    number(folder, 1, 4), number(folder, list.size() + 3, 4), number(folder, 0, 8), number(folder, 0, 8);
    const Data last = piece(folder);
    table.insert(table.end(), last.begin(), last.end());
    for (size_t at = 0; at < list.size(); at += 8192) {
        const size_t n = std::min<size_t>(8192, list.size() - at);
        number(names, 0x8000 | n, 2);
        names.insert(names.end(), list.begin() + static_cast<std::ptrdiff_t>(at), list.begin() + static_cast<std::ptrdiff_t>(at + n));
    }
    Maker m;
    m.put(0, 0x73717368, 4), m.put(12, block, 4), m.put(20, 1, 2), m.put(28, 4, 2), m.put(32, root << 16, 8);
    m.put(40, inodes + table.size() + names.size(), 8), m.put(64, inodes, 8), m.put(72, inodes + table.size(), 8), m.put(95, 0, 1);
    for (const Data& part : {content, table, names}) m.data.insert(m.data.end(), part.begin(), part.end());
    return m.data;
}

// A squashfs image in which every file is one byte, the lowest one of its number, in a fragment of its own.
// Nothing in it is packed. With `loop` the only entry is the folder itself.
inline Data make_fragments(size_t count, bool loop = false) {
    const auto number = [](Data& d, uint64_t v, unsigned bytes) {
        for (; bytes; --bytes, v >>= 8) d.push_back(static_cast<uint8_t>(v));
    };
    // Tables are cut into pieces of 8 KB with their size in front.
    const auto pieces = [&](const Data& d) {
        Data out;
        for (size_t at = 0; at < d.size(); at += 8192) {
            const size_t n = std::min<size_t>(8192, d.size() - at);
            number(out, 0x8000 | n, 2);
            out.insert(out.end(), d.begin() + static_cast<std::ptrdiff_t>(at), d.begin() + static_cast<std::ptrdiff_t>(at + n));
        }
        return out;
    };
    const auto place = [](size_t at) { return at / 8192 * 8194 << 16 | at % 8192; };
    Data content, inodes, list, parts;
    for (size_t i = 0; i < count; ++i) {
        const std::string name = std::to_string(100'000 + i);
        number(list, 0, 4), number(list, (loop ? 0 : place(inodes.size())) >> 16, 4), number(list, 1, 4);
        number(list, loop ? 0 : place(inodes.size()) & 0xffff, 2), number(list, 0, 2), number(list, loop ? 1 : 2, 2), number(list, name.size() - 1, 2);
        list.insert(list.end(), name.begin(), name.end());
        number(parts, 96 + i, 8), number(parts, 1 << 24 | 1, 4), number(parts, 0, 4);
        content.push_back(static_cast<uint8_t>(i));
        if (loop) break;
        number(inodes, 2, 2), number(inodes, 0644, 2), number(inodes, 0, 8), number(inodes, i + 1, 4);
        number(inodes, 0, 4), number(inodes, i, 4), number(inodes, 0, 4), number(inodes, 1, 4);
    }
    const uint64_t root = place(inodes.size());
    number(inodes, 8, 2), number(inodes, 0755, 2), number(inodes, 0, 8), number(inodes, count + 1, 4);
    number(inodes, 2, 4), number(inodes, list.size() + 3, 4), number(inodes, 0, 8), number(inodes, 0, 8);
    const Data table = pieces(inodes), names = pieces(list), places = pieces(parts);
    Data index;
    const size_t at = 96 + content.size(), third = at + table.size() + names.size();
    for (size_t i = 0; i < parts.size(); i += 8192) number(index, third + i / 8192 * 8194, 8);
    Maker m;
    m.put(0, 0x73717368, 4), m.put(12, 4096, 4), m.put(16, content.size(), 4), m.put(20, 1, 2), m.put(28, 4, 2), m.put(32, root, 8);
    m.put(40, third + places.size() + index.size(), 8), m.put(64, at, 8), m.put(72, at + table.size(), 8);
    m.put(80, third + places.size(), 8), m.put(95, 0, 1);
    for (const Data& part : {content, table, names, places, index}) m.data.insert(m.data.end(), part.begin(), part.end());
    return m.data;
}

// A release that lives in memory.
inline std::unique_ptr<rsb::Release> release(const std::vector<ZipItem>& items) {
    return rsb::open_zip(make_zip(items));
}
