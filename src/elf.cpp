// SPDX-License-Identifier: GPL-3.0-or-later
#include "binary.hpp"

namespace rsb {
namespace {

struct Segment {
    uint64_t address, offset, stored;
};

class Elf {
public:
    explicit Elf(Bytes file) : f(file), wide(file.u8(4) == 2), big(file.u8(5) == 2) {
        if (f.u8(4) < 1 || f.u8(4) > 2 || f.u8(5) < 1 || f.u8(5) > 2) throw Damaged("unknown ELF class");
    }

    uint64_t word(uint64_t at) const { return wide ? f.u64(at, big) : f.u32(at, big); }
    uint32_t u32(uint64_t at) const { return f.u32(at, big); }
    uint16_t u16(uint64_t at) const { return f.u16(at, big); }

    uint64_t place(uint64_t address) const {
        for (const Segment& s : loaded)
            if (address >= s.address && address - s.address < s.stored) return address - s.address + s.offset;
        throw Damaged("ELF address outside every segment");
    }

    Bytes f;
    bool wide, big;
    std::vector<Segment> loaded;
};

std::string arch_name(const Elf& e) {
    const uint16_t machine = e.u16(18);
    switch (machine) {
        case 3: return "x86";
        case 8: return std::string(e.wide ? "mips64" : "mips") + (e.big ? "" : "le");
        case 20: return "ppc";
        case 21: return e.big ? "ppc64" : "ppc64le";
        case 22: return e.wide ? "s390x" : "s390";
        case 40: return "arm";
        case 62: return e.wide ? "x86_64" : "x32";
        case 183: return "aarch64";
        case 243: return e.wide ? "riscv64" : "riscv32";
        case 258: return e.wide ? "loongarch64" : "loongarch32";
        default: return "machine " + std::to_string(machine);
    }
}

// Names of up to three functions that use one version entry. Only evidence,
// so a file without usable tables gives an empty text.
std::string users_of(const Elf& e, uint64_t symbols, uint64_t strings, uint64_t versions, uint64_t hash,
                     uint16_t entry) {
    try {
        uint64_t count = 0;
        const unsigned size = e.wide ? 24 : 16;
        if (hash) count = e.u32(e.place(hash) + 4);
        const uint64_t sections = e.word(e.wide ? 40 : 32);
        const unsigned step = e.u16(e.wide ? 58 : 46), total = e.u16(e.wide ? 60 : 48);
        for (unsigned i = 0; !count && sections && i < total; ++i) {
            const uint64_t at = sections + uint64_t{step} * i;
            if (e.u32(at + 4) == 11) count = e.word(at + (e.wide ? 32 : 20)) / size;
        }
        std::string out;
        int found = 0;
        const uint64_t names = e.place(strings), table = e.place(symbols), marks = e.place(versions);
        for (uint64_t i = 1; i < count && found < 3; ++i) {
            if ((e.u16(marks + 2 * i) & 0x7fff) != entry) continue;
            const uint64_t at = table + size * i;
            if (e.u16(at + (e.wide ? 6 : 14)) != 0) continue;  // defined here
            out += (found++ ? ", " : "") + e.f.text(names + e.u32(at));
        }
        return out;
    } catch (const Damaged&) {
        return {};
    }
}

}  // namespace

void read_elf(Bytes file, Binary& out) {
    Elf e(file);
    const uint16_t type = e.u16(16);
    if (type != 2 && type != 3) return;  // object files and core dumps
    out.format = Format::elf;
    out.arch.insert(arch_name(e));
    out.program = type == 2;
    // NetBSD, Solaris, FreeBSD and OpenBSD. Programs for Linux have 0 or 3 here.
    const uint8_t system = file.u8(7);
    out.system = system == 2 ? "NetBSD" : system == 6 ? "Solaris" : system == 9 ? "FreeBSD" : system == 12 ? "OpenBSD" : "";
    out.elsewhere = !out.system.empty();

    const uint64_t headers = e.word(e.wide ? 32 : 28);
    const unsigned step = e.u16(e.wide ? 54 : 42), count = e.u16(e.wide ? 56 : 44);
    const uint64_t sections = e.word(e.wide ? 40 : 32);
    out.cut = sections && !file.has(sections, uint64_t{e.u16(e.wide ? 58 : 46)} * e.u16(e.wide ? 60 : 48));
    uint64_t dynamic = 0, dynamic_size = 0;
    bool pie = false, named = false;
    for (unsigned i = 0; i < count; ++i) {
        const uint64_t at = headers + uint64_t{step} * i;
        const uint32_t kind = e.u32(at);
        const uint64_t offset = e.word(at + (e.wide ? 8 : 4)), address = e.word(at + (e.wide ? 16 : 8)),
                       stored = e.word(at + (e.wide ? 32 : 16));
        if (kind == 1) {
            if (stored && !file.has(offset, stored)) throw Damaged("cut short");
            e.loaded.push_back({address, offset, stored});
        }
        if (kind == 2) dynamic = offset, dynamic_size = stored;
        if (kind == 3) out.program = true;
    }
    if (!dynamic) return;  // static
    if (!file.has(dynamic, dynamic_size)) throw Damaged("dynamic section outside the file");

    uint64_t strings = 0, needs = 0, need_count = 0, symbols = 0, versions = 0, hash = 0;
    std::vector<uint64_t> libraries;
    const unsigned word = e.wide ? 8 : 4;
    for (uint64_t at = dynamic; at + 2 * word <= dynamic + dynamic_size; at += 2 * word) {
        const uint64_t tag = e.word(at), value = e.word(at + word);
        if (tag == 0) break;
        if (tag == 1) libraries.push_back(value);
        if (tag == 4) hash = value;
        if (tag == 14) named = true;
        if (tag == 5) strings = value;
        if (tag == 6) symbols = value;
        if (tag == 0x6ffffff0) versions = value;
        if (tag == 0x6ffffffb && (value & 0x08000000)) out.program = pie = true;  // DF_1_PIE
        if (tag == 0x6ffffffe) needs = value;
        if (tag == 0x6fffffff) need_count = value;
    }
    // Some libraries print their version when started, such as libQt5Core.so.5.
    if (type == 3 && named) out.program = pie;
    if (libraries.size() > 10'000) throw Damaged("library list far too large");
    if (!libraries.empty() || needs) {
        const uint64_t names = e.place(strings);
        for (const uint64_t at : libraries) out.libraries.insert(file.text(names + at));
        if (!needs) return;

        uint64_t block = e.place(needs), read = 0;
        std::map<std::string, uint16_t> entry_of;
        for (uint64_t i = 0; i < need_count; ++i) {
            if (++read > 100'000) throw Damaged("version list far too large");
            const std::string library = file.text(names + e.u32(block + 4));
            uint64_t at = block + e.u32(block + 8);
            for (unsigned j = 0; j < e.u16(block + 2); ++j) {
                if (++read > 100'000) throw Damaged("version list far too large");
                const std::string name = file.text(names + e.u32(at + 8));
                // The loader starts the program without a version marked weak.
                const bool weak = e.u16(at + 4) & 2;
                const size_t line = name.rfind('_');
                std::optional<Version> version;
                std::string group;
                if (name == "GLIBC_ABI_DT_RELR") {
                    group = "GLIBC", version = Version{2, 36};
                } else if (line != std::string::npos) {
                    group = name.substr(0, line), version = parse_version(name.substr(line + 1));
                }
                if (version && !weak) {
                    Need& need = out.needs[group];
                    if (*version > need.version) {
                        need = {*version, name + " from " + library, library};
                        entry_of[group] = e.u16(at + 6);
                    }
                }
                const uint32_t next = e.u32(at + 12);
                if (!next) break;
                at += next;
            }
            const uint32_t next = e.u32(block + 12);
            if (!next) break;
            block += next;
        }
        if (symbols && versions)
            for (auto& [group, need] : out.needs) {
                if (group != "GLIBC" && group != "GLIBCXX" && group != "CXXABI") continue;
                const std::string users = users_of(e, symbols, strings, versions, hash, entry_of[group]);
                if (!users.empty()) need.why += " (" + users + ")";
            }
    }
}

}  // namespace rsb
