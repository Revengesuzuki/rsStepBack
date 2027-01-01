// SPDX-License-Identifier: GPL-3.0-or-later
#include <array>

#include "check.hpp"
#include "samples.hpp"

using namespace rsb;

static Binary read(const Data& d) { return read_binary(Bytes(d)); }

static void pe() {
    PeOptions o;
    o.imports = {{"KERNEL32.dll", {"ExitProcess", "#7", "WaitOnAddress"}}, {"demo.dll", {"run"}}};
    o.major = 10;
    for (const bool wide : {true, false}) {
        o.wide = wide;
        o.machine = wide ? 0x8664 : 0x14c;
        const Binary b = read(make_pe(o));
        CHECK(b.format == Format::pe);
        CHECK(b.program);
        CHECK(b.arch == std::set<std::string>{wide ? "x64" : "x86"});
        CHECK((b.libraries == std::set<std::string>{"kernel32.dll", "demo.dll"}));
        CHECK(b.imports.size() == 3);
        CHECK(b.imports[1].name == "WaitOnAddress" && b.imports[1].library == "kernel32.dll");
        CHECK((b.subsystem == Version{10, 0}));
        CHECK((b.file_version == Version{1, 2, 3, 4}));
        CHECK(b.signature == Signature::absent);
    }
    o.is_signed = true, o.library = true, o.version = {};
    const Binary b = read(make_pe(o));
    CHECK(b.signature == Signature::present);
    CHECK(!b.program);
    CHECK(!b.file_version);
}

static void elf() {
    ElfOptions o;
    o.versions = {{"GLIBC_2.4", false, "a"}, {"GLIBC_2.34", false, "main_start"}, {"GLIBC_2.39", true, "maybe"},
                  {"GLIBC_PRIVATE", false, "hidden"}};
    o.more_libraries = {"libz.so.1"};
    for (const bool wide : {true, false})
        for (const bool big : {true, false}) {
            o.wide = wide, o.big = big;
            const Binary b = read(make_elf(o));
            CHECK(b.format == Format::elf);
            CHECK(b.program);
            CHECK((b.libraries == std::set<std::string>{"libc.so.6", "libz.so.1"}));
            // 2.39 is weak, so the program still starts without it.
            CHECK((b.needs.at("GLIBC").version == Version{2, 34}));
            CHECK(b.needs.at("GLIBC").why == "GLIBC_2.34 from libc.so.6 (main_start)");
        }
    o = {};
    o.versions = {{"GLIBC_2.34", false, "a"}, {"GLIBC_ABI_DT_RELR", false, ""}};
    CHECK((read(make_elf(o)).needs.at("GLIBC").version == Version{2, 36}));
    o.program = false;
    CHECK(!read(make_elf(o)).program);
    o.dynamic = false;
    CHECK(read(make_elf(o)).needs.empty());

    Data object = make_elf();
    object[16] = 1;
    CHECK(read(object).format == Format::none);
}

static void macho() {
    const Binary b = read(make_macho());
    CHECK(b.format == Format::macho);
    CHECK(b.program);
    CHECK(b.arch == std::set<std::string>{"arm64"});
    CHECK((b.needs.at("macOS arm64").version == Version{11, 0}));
    CHECK(b.libraries.contains("@rpath/libdemo.dylib"));
    CHECK(b.signature == Signature::present);

    MachOptions intel;
    intel.cpu = 0x01000007, intel.minimum = 10u << 16 | 15 << 8, intel.signature = 1;
    const Binary both = read(make_fat({make_macho(), make_macho(intel)}));
    CHECK((both.arch == std::set<std::string>{"arm64", "x86_64"}));
    CHECK((both.needs.at("macOS x86_64").version == Version{10, 15}));
    CHECK(both.signature == Signature::ad_hoc);

    // Linkers sign the arm64 part on their own and leave the Intel part alone.
    MachOptions linked, bare;
    linked.signature = 1, bare.signature = 0;
    intel.signature = 0;
    CHECK(read(make_fat({make_macho(intel), make_macho(linked)})).signature == Signature::ad_hoc);
    CHECK(read(make_fat({make_macho(intel), make_macho()})).signature == Signature::absent);
    intel.signature = 1;
    CHECK(read(make_fat({make_macho(intel), make_macho(bare)})).signature == Signature::absent);
}

static void patch(Data& d, size_t at, uint64_t value, unsigned bytes, bool big = false) {
    Maker m(0, big);
    m.data = std::move(d), m.put(at, value, bytes), d = std::move(m.data);
}
static uint64_t value(const Data& d, size_t at, unsigned bytes) {
    uint64_t v = 0;
    for (unsigned i = 0; i < bytes; ++i) v |= uint64_t{d[at + i]} << 8 * i;
    return v;
}
// Where the dynamic section of a 64-bit file from make_elf has this tag.
static size_t tag(const Data& d, uint64_t wanted) {
    size_t at = value(d, 64 + 56 + 8, 8);
    while (value(d, at, 8) != wanted) at += 16;
    return at;
}

static void elf_details() {
    for (const size_t at : {4, 5})
        for (const int wrong : {0, 3}) {
            Data d = make_elf();
            d[at] = static_cast<uint8_t>(wrong);
            DAMAGED("unknown ELF class", read(d));
        }
    ElfOptions o;
    for (const auto& [machine, wide, name] : {std::tuple<uint16_t, bool, std::string>{3, false, "x86"}, {40, false, "arm"}, {62, false, "x32"}, {183, true, "aarch64"},
                                              {243, true, "riscv64"}, {243, false, "riscv32"}, {22, true, "s390x"}, {258, true, "loongarch64"}, {9999, true, "machine 9999"}}) {
        o.machine = machine, o.wide = wide;
        CHECK(read(make_elf(o)).arch == std::set<std::string>{name});
    }

    // Newer files have no old hash table. Then the section list says how many symbols there are.
    for (const bool wide : {true, false}) {
        o = {}, o.wide = wide;
        o.versions = {{"GLIBC_2.34", false, "a"}, {"GLIBC_2.34", false, "b"}, {"GLIBC_2.4", false, "c"}, {"GLIBC_2.34", false, "d"}, {"GLIBC_2.34", false, "e"}};
        Data d = make_elf(o);
        const unsigned w = wide ? 8 : 4;
        size_t at = value(d, 64 + (wide ? 56 + 8 : 32 + 4), w);
        while (value(d, at, w) != 4) at += 2 * w;
        patch(d, at, 0x6ffffef5, w);
        CHECK(read(d).needs.at("GLIBC").why == "GLIBC_2.34 from libc.so.6");
        const size_t sections = (d.size() + 7) / 8 * 8, step = wide ? 64 : 40;
        patch(d, sections + 2 * step + 4, 11, 4), patch(d, sections + 2 * step + (wide ? 32 : 20), 6 * (wide ? 24 : 16), w), patch(d, sections + 3 * step - 1, 0, 1);
        patch(d, wide ? 40 : 32, sections, w), patch(d, wide ? 58 : 46, step, 2), patch(d, wide ? 60 : 48, 3, 2);
        CHECK(read(d).needs.at("GLIBC").why == "GLIBC_2.34 from libc.so.6 (a)");  // the others have marks of their own
    }

    // Two functions with one mark, one that the file has itself, and more than three.
    o = {};
    o.versions = {{"GLIBC_2.34", false, "a"}, {"GLIBC_2.4", false, "b"}, {"GLIBC_2.5", false, "c"}, {"GLIBC_2.6", false, "d"}, {"GLIBC_2.7", false, "e"}};
    Data d = make_elf(o);
    const size_t marks = value(d, tag(d, 0x6ffffff0) + 8, 8) - 0x10000, symbols = value(d, tag(d, 6) + 8, 8) - 0x10000;
    for (size_t i = 2; i < 6; ++i) patch(d, marks + 2 * i, 2 | (i == 3 ? 0x8000 : 0), 2);
    CHECK(read(d).needs.at("GLIBC").why == "GLIBC_2.34 from libc.so.6 (a, b, c)");
    patch(d, symbols + 24 * 2 + 6, 1, 2);
    CHECK(read(d).needs.at("GLIBC").why == "GLIBC_2.34 from libc.so.6 (a, c, d)");

    // A library with a name. The flag for a program that can be moved tells the two apart, wherever it stands.
    o = {}, o.name = "libdemo.so.1", o.program = true, o.more_libraries = {"libz.so.1"};
    d = make_elf(o);
    CHECK(!read(d).program);
    const size_t spare = tag(d, 4);  // the hash table is only good for names
    for (const auto& [kind, flags, program] : {std::tuple<uint64_t, uint64_t, bool>{0x6ffffffb, 0x08000001, true}, {0x6ffffffb, 1, false}, {0x6ffffffc, 0x08000000, false}}) {
        patch(d, spare, kind, 8), patch(d, spare + 8, flags, 8);
        CHECK(read(d).program == program);
    }
    o.name.clear(), o.program = false;
    d = make_elf(o);
    patch(d, tag(d, 4) + 8, 0x08000000, 8), patch(d, tag(d, 4), 0x6ffffffb, 8);
    CHECK(read(d).program);
    patch(d, 16, 2, 2);  // a program that stays where it is
    CHECK(read(d).program);

    // Versions from two libraries.
    o = {};
    o.versions = {{"GLIBC_2.4", false, "a"}};
    d = make_elf(o);
    const size_t first = value(d, tag(d, 0x6ffffffe) + 8, 8) - 0x10000, more = (d.size() + 7) / 8 * 8, names = value(d, tag(d, 5) + 8, 8) - 0x10000;
    patch(d, more, 1, 2), patch(d, more + 2, 1, 2), patch(d, more + 4, more + 32 - names, 4), patch(d, more + 8, 16, 4), patch(d, more + 12, 0, 4);
    patch(d, more + 16 + 4, 4, 2), patch(d, more + 16 + 6, 3, 2), patch(d, more + 16 + 8, more + 48 - names, 4), patch(d, more + 16 + 12, 0, 4);
    for (const auto& [at, s] : {std::pair<size_t, std::string>{more + 32, "libstdc++.so.6"}, {more + 48, "GLIBCXX_3.4.30"}}) {
        for (size_t i = 0; i < s.size(); ++i) patch(d, at + i, static_cast<uint8_t>(s[i]), 1);
        patch(d, at + s.size(), 0, 1);
    }
    patch(d, first + 12, more - first, 4), patch(d, tag(d, 0x6fffffff) + 8, 2, 8), patch(d, 64 + 32, d.size(), 8);
    const Binary two = read(d);
    CHECK((two.needs.at("GLIBCXX").version == Version{3, 4, 30}) && two.needs.at("GLIBCXX").library == "libstdc++.so.6" && two.needs.at("GLIBC").library == "libc.so.6");
    patch(d, tag(d, 0x6fffffff) + 8, 1, 8);
    CHECK(!read(d).needs.contains("GLIBCXX"));
}

static void pe_details() {
    const size_t pe = 0x80, opt = pe + 24, dirs = opt + 112;
    for (const auto& [machine, name] : {std::pair<uint16_t, std::string>{0xaa64, "arm64"}, {0x01c4, "arm"}, {0x0200, "machine 512"}}) {
        PeOptions o;
        o.machine = machine;
        CHECK(read(make_pe(o)).arch == std::set<std::string>{name});
    }
    PeOptions o;
    o.major = 5, o.minor = 2, o.imports = {{"AZaz.dll", {"f"}}};
    Data d = make_pe(o);
    CHECK((read(d).subsystem == Version{5, 2}) && read(d).libraries == std::set<std::string>{"azaz.dll"});
    for (const auto& [subsystem, program] : {std::pair<uint16_t, bool>{1, false}, {2, true}, {3, true}, {4, false}, {10, false}}) {
        patch(d, opt + 68, subsystem, 2);
        CHECK(read(d).program == program);
    }
    // The other list of names, when there is only one.
    const uint64_t lookup = value(d, 0x400, 4);
    patch(d, 0x400, 0, 4), patch(d, 0x400 + 16, lookup, 4);
    CHECK(read(d).imports.size() == 1 && read(d).imports[0].name == "f");

    // Icons with names and numbers in front of the version.
    d = make_pe();
    const size_t shift = 0x1000 - 0x400, rs = value(d, dirs + 16, 4) - shift, at = (d.size() + 15) / 16 * 16;
    const uint32_t version = static_cast<uint32_t>(value(d, rs + 20, 4));
    patch(d, at + 12, 1, 2), patch(d, at + 14, 3, 2);
    for (const auto& [i, id, to] : {std::tuple<size_t, uint32_t, uint32_t>{0, 0x80000010, 5}, {1, 3, 6}, {2, 16, version + 0}, {3, 24, 7}})
        patch(d, at + 16 + 8 * i, id, 4), patch(d, at + 20 + 8 * i, to, 4);
    // Places in this tree count from its start, so the rest of the old one comes along.
    const Data rest(d.begin() + static_cast<std::ptrdiff_t>(rs) + 24, d.begin() + static_cast<std::ptrdiff_t>(rs) + 96);
    for (size_t i = 0; i < rest.size(); ++i) patch(d, at + 48 + i, rest[i], 1);
    patch(d, at + 16 + 8 * 2 + 4, 0x80000000u | 48, 4), patch(d, at + 48 + 20, 0x80000000u | 72, 4), patch(d, at + 72 + 20, 96, 4);
    patch(d, dirs + 16, at + shift, 4);
    const size_t section = opt + 112 + 128;
    patch(d, section + 8, d.size() - 0x400, 4), patch(d, section + 16, d.size() - 0x400, 4);
    CHECK((read(d).file_version == Version{1, 2, 3, 4}));
    patch(d, at + 16 + 8 * 2, 17, 4);
    CHECK(!read(d).file_version);

    // A signature that says nothing, one that is too short and one behind the end.
    o.is_signed = true;
    d = make_pe(o);
    const uint64_t size = value(d, dirs + 36, 4);
    for (const auto& [length, kind] : {std::pair<uint64_t, Signature>{0, Signature::absent}, {7, Signature::broken}, {size, Signature::present}, {size + 1, Signature::broken}}) {
        patch(d, dirs + 36, length, 4);
        CHECK(read(d).signature == kind);
    }
}

// One part of a file for macOS, with load commands of 4 bytes per number.
static Data slice(uint32_t magic, uint32_t cpu, uint32_t type, const std::vector<std::vector<uint32_t>>& commands, bool big, bool wide) {
    Maker m(0, big);
    m.put(0, magic, 4), m.put(4, cpu, 4), m.put(12, type, 4), m.put(16, commands.size(), 4);
    size_t at = wide ? 32 : 28;
    for (const auto& c : commands) {
        m.put(at, c[0], 4), m.put(at + 4, 4 + 4 * c.size(), 4);
        for (size_t i = 1; i < c.size(); ++i) m.put(at + 4 + 4 * i, c[i], 4);
        at += 4 + 4 * c.size();
    }
    m.put(at, 0, 1);
    return m.data;
}

static void macho_details() {
    const std::vector<uint32_t> tiger{0x24, 10u << 16 | 14 << 8 | 4, 0};
    for (const auto& [magic, cpu, big, wide, arch] :
         {std::tuple<uint32_t, uint32_t, bool, bool, std::string>{0xfeedface, 7, false, false, "x86"}, {0xfeedface, 12, false, false, "arm"}, {0xfeedface, 18, true, false, "ppc"},
          {0xfeedfacf, 0x01000012, true, true, "ppc64"}, {0xfeedfacf, 0x01000007, false, true, "x86_64"}, {0xfeedfacf, 99, false, true, "cpu 99"}}) {
        const Binary b = read(slice(magic, cpu, 2, {tiger}, big, wide));
        CHECK(b.program && b.arch == std::set<std::string>{arch} && (b.needs.at("macOS " + arch).version == Version{10, 14, 4}));
    }
    const auto one = [](uint32_t type, const std::vector<std::vector<uint32_t>>& commands) { return read(slice(0xfeedfacf, 7, type, commands, false, true)); };
    CHECK(one(6, {}).format == Format::macho && one(8, {}).format == Format::macho && !one(8, {}).program);
    for (const uint32_t type : {1u, 7u, 10u}) CHECK(one(type, {}).format == Format::none);  // object file, loader, symbols
    CHECK(one(2, {{0x32, 2, 15u << 16, 0, 0}}).needs.empty());  // built for iOS
    CHECK(one(2, {{0x25, 15u << 16, 0}}).needs.empty());
    // "libz" behind the header of each kind of command. Only the weak one may be missing.
    for (const uint32_t kind : {0x0cu, 0x8000001fu, 0x80000023u, 0x80000018u, 0x0du}) {
        const Binary b = one(2, {{kind, 24, 0, 0, 0, 0x7a62696c, 0}});
        CHECK(b.libraries.contains("libz") == (kind != 0x80000018 && kind != 0x0d) && b.references.contains("z") == (kind == 0x80000018));
    }
    // A segment of 32 bits, whole and cut off.
    const auto segment = [](uint32_t size) { return slice(0xfeedface, 7, 2, {{1, 0, 0, 0, 0, 0, 0, 20, size}}, false, false); };
    const auto all = static_cast<uint32_t>(segment(0).size());
    CHECK(read(segment(all - 20)).program);
    DAMAGED("cut short", read(segment(all - 19)));
    DAMAGED("too short", read([] { Data d = slice(0xfeedface, 7, 2, {{1}}, false, false); d[32] = 7; return d; }()));

    // Two parts and a static library between them, with places of 8 bytes.
    const std::vector<Data> parts{slice(0xfeedfacf, 0x01000007, 2, {tiger}, false, true), {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'}, slice(0xfeedfacf, 0x0100000c, 2, {tiger}, false, true)};
    Maker fat(0, true);
    fat.put(0, 0xcafebabf, 4), fat.put(4, 3, 4), fat.put(8 + 32 * 3 - 1, 0, 1);
    for (size_t i = 0; i < parts.size(); ++i) {
        fat.put(8 + 32 * i + 8, fat.data.size(), 8), fat.put(8 + 32 * i + 16, parts[i].size(), 8);
        fat.data.insert(fat.data.end(), parts[i].begin(), parts[i].end());
    }
    CHECK((read(fat.data).arch == std::set<std::string>{"arm64", "x86_64"}));
}

// The tables of a .NET file have columns of 2 or 4 bytes, depending on how long the lists are that they point into.
static void net_tables() {
    using Wider = std::vector<std::pair<size_t, size_t>>;  // table and number of wider columns
    // Bytes in a row when every column is narrow, and which of them point to names, GUIDs and blobs.
    const std::array<size_t, 36> narrow{10, 6, 14, 2, 6, 2, 14, 2, 6, 4, 6, 6, 6, 4, 6, 8, 6, 2, 4, 2, 6, 4, 2, 6, 6, 6, 2, 2, 8, 6, 8, 4, 22, 4, 12, 20};
    const Wider names{{0, 1}, {1, 2}, {2, 2}, {4, 1}, {6, 1}, {8, 1}, {10, 1}, {20, 1}, {23, 1}, {26, 1}, {28, 1}, {32, 2}, {35, 2}}, guids{{0, 3}},
        blobs{{4, 1}, {6, 1}, {10, 1}, {11, 1}, {12, 1}, {13, 1}, {14, 1}, {17, 1}, {23, 1}, {27, 1}, {32, 1}, {35, 2}};
    const auto check = [&](unsigned heaps, size_t table, uint32_t rows, const Wider& wider) {
        auto size = narrow;
        for (const auto& [bit, list] : {std::pair{1u, &names}, {2u, &guids}, {4u, &blobs}})
            if (heaps & bit)
                for (const auto& [t, n] : *list) size[t] += 2 * n;
        for (const auto& [t, n] : wider) size[t] += 2 * n;
        Maker t;
        t.put(6, heaps, 1), t.put(8, (uint64_t{1} << 36) - 1, 8), t.put(16, 0, 8);
        for (size_t i = 0; i < 36; ++i) t.put(24 + 4 * i, i == table ? rows : 1, 4);
        size_t at = 24 + 4 * 36 + (heaps & 0x40 ? 4 : 0);
        for (size_t i = 0; i < 36; at += size[i] * (i == table ? rows : 1), ++i) {
            if (i == 26) t.put(at, 1, heaps & 1 ? 4 : 2);
            if (i == 35) t.put(at + (heaps & 4 ? 16 : 14), 8, heaps & 1 ? 4 : 2);
        }
        t.put(at + 3, 0, 1);
        const std::string strings{"\0native\0managed\0", 16};
        Maker m;
        m.put(0, 0x424a5342, 4), m.put(12, 4, 4), m.put(16, 0, 4), m.put(20, 0, 2), m.put(22, 2, 2);
        m.put(24, 56, 4), m.put(28, t.data.size(), 4), m.text(32, "#~"), m.put(35, 0, 1);
        m.put(36, 56 + t.data.size(), 4), m.put(40, strings.size(), 4), m.text(44, "#Strings"), m.put(55, 0, 1);
        m.data.insert(m.data.end(), t.data.begin(), t.data.end()), m.data.insert(m.data.end(), strings.begin(), strings.end());
        std::set<std::string> out;
        read_net(Bytes(m.data), out);
        return out == std::set<std::string>{"native", "managed"};
    };
    for (unsigned heaps = 0; heaps < 8; ++heaps) CHECK(check(heaps, 0, 1, {}));
    CHECK(check(0x40, 0, 1, {}));
    for (const auto& [table, rows, wider] : std::vector<std::tuple<size_t, uint32_t, Wider>>{
             {0x02, 0x7ff, {}}, {0x02, 0x800, {{12, 1}}}, {0x02, 0x1fff, {{12, 1}}}, {0x02, 0x4000, {{2, 1}, {9, 1}, {10, 1}, {12, 1}, {14, 1}, {20, 1}}},
             {0x02, 0xffff, {{2, 1}, {9, 1}, {10, 1}, {12, 1}, {14, 1}, {20, 1}}},
             {0x02, 0x10000, {{2, 1}, {9, 2}, {10, 1}, {12, 1}, {14, 1}, {15, 1}, {18, 1}, {20, 1}, {21, 1}, {25, 1}}},
             {0x04, 0x8000, {{11, 1}, {12, 1}, {13, 1}, {28, 1}}}, {0x04, 0x10000, {{2, 1}, {3, 1}, {11, 1}, {12, 1}, {13, 1}, {16, 1}, {28, 1}, {29, 1}}},
             {0x06, 0x2000, {{10, 1}, {12, 2}}}, {0x06, 0x8000, {{10, 1}, {12, 2}, {14, 1}, {25, 2}, {28, 1}}},
             {0x06, 0x10000, {{2, 1}, {5, 1}, {10, 1}, {12, 2}, {14, 1}, {24, 1}, {25, 2}, {28, 1}}}, {0x08, 0x10000, {{6, 1}, {7, 1}, {11, 1}, {12, 1}, {13, 1}}},
             {0x0a, 0x8000, {{12, 2}, {25, 2}}}, {0x14, 0x8000, {{12, 1}, {24, 1}}}, {0x14, 0x10000, {{12, 1}, {18, 1}, {19, 1}, {24, 1}}},
             {0x17, 0x4000, {{11, 1}, {12, 1}}}, {0x17, 0x10000, {{11, 1}, {12, 1}, {21, 1}, {22, 1}, {24, 1}}},
             {0x1a, 0x4000, {{1, 1}, {10, 1}, {12, 1}}}, {0x1a, 0x10000, {{1, 1}, {10, 1}, {12, 1}, {28, 1}}}})
        CHECK(check(0, table, rows, wider));

    for (const auto& [file, name] : {std::pair<std::string, std::string>{"/usr/lib/libz.1.dylib", "z.1"}, {"C:\\x\\AZaz.DLL", "azaz"}, {"libz.so.1.2", "z"}, {"a.so.x", "a.so.x"},
                                     {"b.so.9", "b"}, {"b.so.", "b.so."}, {".dll", ".dll"}, {"tool.exe", "tool"}})
        CHECK(plain_library(file) == name);
}

// Letters of two and three bytes in a name, and values that a signature cannot have.
static void names_in_signatures() {
    SignerOptions s;
    s.text = 0x1e;
    s.common = std::string("\0A\0\x7f\0\x80\0\xe9\x07\xff\x08\0\x20\xac\xff\xfd", 16);
    CHECK(read_signer(Bytes(make_cms(s)), false).second == "A\x7f\xc2\x80\xc3\xa9\xdf\xbf\xe0\xa0\x80\xe2\x82\xac\xef\xbf\xbd");
    s = {}, s.common = "AZaz 09-/:@[`{";
    CHECK(read_signer(Bytes(make_cms(s)), false).first == "azaz09");
    const Data good = make_cms({"Demo", "", ""});
    CHECK(!read_signer(Bytes(good), false).first.empty());
    for (const auto& [at, wrong] : {std::pair<size_t, uint8_t>{0, 0x3f}, {0, 0x10}, {1, 0x85}, {1, 0x80}}) {
        Data d = good;
        d[at] = wrong;
        CHECK(read_signer(Bytes(d), false).first.empty());
    }
    // 45 values inside each other.
    Data deep{0x30, 0x80};
    for (int i = 0; i < 45; ++i) deep.insert(deep.end(), {0x30, 0x80});
    deep.resize(deep.size() + 92);
    CHECK(read_signer(Bytes(deep), false).first.empty());
}

static void others() {
    CHECK(read({}).format == Format::none);
    CHECK(read({'M', 'Z', 0}).format == Format::none);
    CHECK(read({'#', '!', '/', 'b', 'i', 'n', '/', 's', 'h'}).format == Format::none);
    // Half a program, with headers that are still fine.
    Data half = make_pe();
    half.resize(half.size() - 1);
    DAMAGED("cut short", read(half));
    half = make_elf();
    half.resize(half.size() - 1);
    DAMAGED("cut short", read(half));
    MachOptions segment;
    segment.content = 4096, segment.signature = 0;
    CHECK(read(make_macho(segment)).format == Format::macho);
    half = make_macho(segment);
    half.resize(half.size() - 1);
    DAMAGED("cut short", read(half));

    // A DOS program, and a Windows program that was cut off.
    Data dos(64, 0xff);
    dos[0] = 'M', dos[1] = 'Z', dos[0x18] = 0x1e, dos[0x19] = 0;
    CHECK(read(dos).format == Format::none);
    dos[0x18] = 0x40;
    DAMAGED("readable PE header", read(dos));
    CHECK(read({'M', 'Z', 1, 2, 3, 4}).format == Format::none);  // too short for either
    // Java 17 class file: same start as a universal macOS file.
    CHECK(read({0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 61, 0, 1, 2, 3}).format == Format::none);

    CHECK((parse_version("2.34") == Version{2, 34}));
    for (const char* bad : {"", ".", "2.", "2..3", "a", "2.3a", "99999999999999999999"}) CHECK(!parse_version(bad));
    for (const char* large : {"1844674407370955159", "18446744073709551609"}) CHECK(to_string(*parse_version(large)) == large);
    CHECK(!parse_version("18446744073709551616"));
}

int main() {
    pe();
    elf();
    macho();
    elf_details();
    pe_details();
    macho_details();
    net_tables();
    names_in_signatures();
    others();
    return result();
}
