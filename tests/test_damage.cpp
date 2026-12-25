// SPDX-License-Identifier: GPL-3.0-or-later
// Cuts and corrupts every sample. The readers may refuse a file or read it, but
// they must not crash, hang or touch memory outside it. Meant for RSB_SANITIZE.
#include <algorithm>
#include <random>

#include "check.hpp"
#include "compare.hpp"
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

static void archive(const Data& d) {
    try {
        const auto r = open_zip(d);
        for (size_t i = 0; i < r->entries().size(); ++i) (void)r->read(i);
        Options options;
        (void)compare(*r, *r, options);
        ++read_anyway;
    } catch (const Damaged&) {
        ++refused;
    }
}

template <class F>
static void damage(const Data& good, F&& use, std::mt19937& random, int rounds) {
    for (size_t n = 0; n < good.size(); ++n) use(Data(good.begin(), good.begin() + static_cast<long>(n)));
    static constexpr uint8_t nasty[] = {0, 1, 0x7f, 0x80, 0xff};
    for (size_t at = 0; at < good.size(); ++at)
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

int main() {
    std::mt19937 random(20261225);
    std::vector<Data> programs{make_pe(), make_elf(), make_macho(), make_fat({make_macho(), make_macho()})};
    PeOptions narrow;
    narrow.wide = false, narrow.is_signed = true;
    programs.push_back(make_pe(narrow));
    ElfOptions old;
    old.wide = false, old.big = true, old.versions.push_back({"GLIBC_2.30", true, "x"});
    programs.push_back(make_elf(old));

    for (const Data& d : programs) damage(d, program, random, 20000);
    damage(make_zip({{"a/tool.exe", make_pe()}, {"a/link", {'t'}, 0120777}, {"a/text", {'h', 'i'}}}), archive, random, 20000);
    expensive();

    CHECK(refused > 1000);
    CHECK(read_anyway > 1000);
    std::cout << refused << " refused, " << read_anyway << " read\n";
    return result();
}
