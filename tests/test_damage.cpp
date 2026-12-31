// SPDX-License-Identifier: GPL-3.0-or-later
// Cuts and corrupts every sample. The readers may refuse a file or read it, but
// they must not crash, hang or touch memory outside it. Meant for RSB_SANITIZE.
#include <algorithm>
#include <random>

#include "check.hpp"
#include "compare.hpp"
#include "image_samples.hpp"
#include "linux_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static size_t refused = 0, read_anyway = 0;

static void program(const Data& d) {
    try {
        // An exact copy, so that reading one byte too far is noticed.
        const std::vector<uint8_t> exact(d);
        (void)read_binary(Bytes(exact));
        ++read_anyway;
    } catch (const Damaged&) {
        ++refused;
    }
}

template <class Open>
static void archive(Open&& open) {
    try {
        const auto r = open();
        for (size_t i = 0; i < r->entries().size(); ++i) (void)r->read(i);
        Options options;
        (void)compare(*r, *r, options);
        ++read_anyway;
    } catch (const Damaged&) {
        ++refused;
    }
}

template <class F>
static void damage(const Data& good, F&& use, std::mt19937& random, int rounds, size_t step = 1) {
    for (size_t n = 0; n < good.size(); n += step) use(Data(good.begin(), good.begin() + static_cast<long>(n)));
    static constexpr uint8_t nasty[] = {0, 1, 0x7f, 0x80, 0xff};
    for (size_t at = 0; at < good.size(); at += step)
        for (const uint8_t v : nasty) {
            Data d = good;
            d[at] = v;
            use(d);
        }
    for (int i = 0; i < rounds; ++i) {
        Data d = good;
        for (unsigned n = 1 + random() % 8; n; --n) {
            const size_t at = random() % d.size();
            if (random() % 2) {
                d[at] = static_cast<uint8_t>(random());
            } else {
                const uint8_t v = random() % 2 ? 0xff : 0;
                for (size_t k = at; k < std::min(d.size(), at + 4); ++k) d[k] = v;
            }
        }
        use(d);
    }
}

// Few bytes that ask for a lot of work.
static void expensive() {
    PeOptions o;
    o.version = {};
    o.imports = {{"a.dll", std::vector<std::string>(5000, "f")}};
    for (int i = 0; i < 2000; ++i) o.imports.push_back({"b.dll", {}});
    Maker m;
    m.data = make_pe(o);
    for (size_t i = 1; i <= 2000; ++i) m.put(0x400 + 20 * i, 0x1000 + 20 * 2002, 4);  // all use the long list
    DAMAGED("far too large", read_binary(Bytes(m.data)));
}

static void damage_programs() {
    std::mt19937 random(20261225);
    std::vector<Data> programs{make_pe(), make_elf(), make_macho(), make_fat({make_macho(), make_macho()})};
    MachOptions apple;
    apple.certificate = make_cms({"Demo", "", "AB12", 0x0c, true});
    programs.push_back(make_macho(apple));
    PeOptions narrow;
    narrow.wide = false, narrow.is_signed = true, narrow.certificate = make_cms({"Demo", "Demo Inc.", ""});
    programs.push_back(make_pe(narrow));
    ElfOptions old;
    old.wide = false, old.big = true, old.versions.push_back({"GLIBC_2.30", true, "x"});
    programs.push_back(make_elf(old));

    PeOptions net;
    net.net = 1, net.references = {"native.dll", "Demo.Core"};
    programs.push_back(make_pe(net));
    programs.push_back(make_pyinstaller(make_elf(), {{"a.so", make_elf()}, {"b.so", make_elf(old)}}));

    PeOptions library;
    library.library = true;
    programs.push_back(make_pyinstaller(make_pe(), {{"python3.dll", make_pe(library)}}));
    programs.push_back(make_pyinstaller(make_macho(), {{"Python", make_macho()}}));

    for (const Data& d : programs) damage(d, program, random, 20000);
}

static void damage_archives() {
    std::mt19937 random(20261226);
    const auto zip = [](const Data& d) { archive([&] { return open_zip(d); }); };
    damage(make_zip({{"a/tool.exe", make_pe()}, {"a/link", {'t'}, 0120777}, {"a/text", {'h', 'i'}}}), zip, random, 20000);

    for (const Data* image : {&image_gzip, &image_xz, &image_zstd})
        damage(*image, [](const Data& d) { archive([&] { return open_squashfs(d, 0); }); }, random, 2000, 7);
    const auto packed = [](auto unpack) {
        return [unpack](const Data& d) {
            try {
                (void)unpack(Bytes(d), uint64_t{1} << 20);
                ++read_anyway;
            } catch (const Damaged&) {
                ++refused;
            }
        };
    };
    damage(xz_words, packed(unxz), random, 2000, 3);
    damage(zstd_words, packed(unzstd), random, 4000);

    // Once around the gzip data, once inside it, where the checksum cannot help.
    const std::string path = "22 path=a/long-name.so\n";
    const Data tar = make_tar({{"a/tool", make_elf()}, {"pax", {path.begin(), path.end()}, 'x'}, {"short", {'x'}},
                               {"a/hard", {}, '1', "a/tool"}, {"a/soft", {}, '2', "tool"}, {"a/text", {'h', 'i'}, 'S'}});
    const auto gz = [](const Data& d) { archive([&] { return open_tar(d); }); };
    damage(make_gz(tar), gz, random, 2000, 11);
    damage(tar, [&](const Data& d) { gz(make_gz(d)); }, random, 2000, 11);
    // Any header field with a checksum that fits again.
    for (size_t at = 0; at < 512; ++at)
        for (const int v : {0, 0x31, 0x80, 0xff})
            for (const size_t header : {size_t{0}, tar.size() - 1024 - 1024 - 512}) {
                Data d = tar;
                d[header + at] = static_cast<uint8_t>(v);
                seal_tar(d, header);
                gz(make_gz(d));
            }

    // Packages for Linux, compared with a good one so that their rules see the damage too.
    PackageOptions o;
    const std::string unit = "[Service]\nExecStart=/usr/bin/tool\nUser=tool\n[Install]\nWantedBy=multi-user.target\n";
    o.files = {{"usr/bin/tool", make_elf(), 04755}, {"usr/lib/systemd/system/tool.service", bytes_of(unit)}, {"etc/tool.conf", {'a'}}, {"usr/bin/t", {}, 0777, "tool"},
               {"usr/share/applications/tool.desktop", {'b'}}};
    o.config = {"etc/tool.conf"}, o.packed = false, o.is_signed = true;
    o.needs = {"libc6 (>= 2.34)", "libssl3 (>= 3.0) | libssl1.1", "adduser"}, o.replaces = {"old-tool"};
    o.scripts = {{"postinst", "useradd -r tool\nln -s /usr/bin/tool /usr/bin/x\nsetcap cap_net_raw+ep /usr/bin/tool\nsystemctl enable tool\n"}};
    const auto package = [&](const Data& good) {
        return [&](const Data& d) {
            try {
                const auto r = open_linux_package(Bytes(d)), other = open_linux_package(Bytes(good));
                for (size_t i = 0; i < r->entries().size(); ++i) (void)r->read(i), r->check(i);
                Options options;
                (void)compare(*r, *other, options), (void)compare(*other, *r, options);
                ++read_anyway;
            } catch (const Damaged&) {
                ++refused;
            }
        };
    };
    const Data deb = make_deb(o);
    damage(deb, package(deb), random, 2000, 29);
    o.scripts = {{"%post", o.scripts.at("postinst")}}, o.needs = {"libc.so.6()(64bit)", "libssl.so.3()(64bit)", "shadow-utils (>= 4.0)"}, o.rights = {{"usr/bin/tool", "cap_net_raw=ep"}};
    const Data rpm = make_rpm(o);
    damage(rpm, package(rpm), random, 4000, 5);
    const Data brief = make_brief_rpm(o);
    damage(brief, package(brief), random, 1000, 23);
}

// Two halves that take about the same time, so that ctest can run them side by side.
int main(int argc, char** argv) {
    const std::string half = argc > 1 ? argv[1] : "";
    if (half != "archives") {
        damage_programs();
        expensive();
    }
    if (half != "programs") damage_archives();

    CHECK(refused > 1000);
    CHECK(read_anyway > 1000);
    std::cout << refused << " refused, " << read_anyway << " read\n";
    return result();
}
