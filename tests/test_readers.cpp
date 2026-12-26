// SPDX-License-Identifier: GPL-3.0-or-later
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
    // Java 17 class file: same start as a universal macOS file.
    CHECK(read({0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 61, 0, 1, 2, 3}).format == Format::none);

    CHECK((parse_version("2.34") == Version{2, 34}));
    for (const char* bad : {"", ".", "2.", "2..3", "a", "2.3a", "99999999999999999999"}) CHECK(!parse_version(bad));
}

int main() {
    pe();
    elf();
    macho();
    others();
    return result();
}
