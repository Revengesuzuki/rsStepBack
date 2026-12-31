// SPDX-License-Identifier: GPL-3.0-or-later
#include <utility>

#include "binary.hpp"

namespace rsb {
namespace {

struct Section {
    uint32_t address, size, offset, stored;
};

class Pe {
public:
    Pe(Bytes file, uint32_t header) : file_(file), header_(header) {
        optional_ = header + 24ull;
        wide_ = file.u16(optional_) == 0x20b;
        if (!wide_ && file.u16(optional_) != 0x10b) throw Damaged("unknown PE optional header");
        directories_ = optional_ + (wide_ ? 112 : 96);
        directory_count_ = file.u32(directories_ - 4);
        const uint64_t table = optional_ + file.u16(header + 20ull);
        for (unsigned i = 0; i < file.u16(header + 6ull); ++i) {
            const uint64_t at = table + 40ull * i;
            sections_.push_back({file.u32(at + 12), file.u32(at + 8), file.u32(at + 20), file.u32(at + 16)});
            const Section& s = sections_.back();
            if (s.offset && s.stored && !file.has(s.offset, s.stored)) throw Damaged("cut short");
        }
    }

    std::pair<uint32_t, uint32_t> directory(uint32_t index) const {
        if (index >= directory_count_) return {0, 0};
        const uint64_t at = directories_ + 8ull * index;
        return {file_.u32(at), file_.u32(at + 4)};
    }

    // Loaded address to place in the file.
    uint64_t place(uint64_t address) const {
        // Some sections store more than their size. Godot puts a whole game into one
        // of 8 bytes, so the sections that really have the address come first.
        if ((looked_at_ += 2 * sections_.size()) > 200'000'000) throw Damaged("far too many sections for its import table");
        for (const bool strict : {true, false})
            for (const Section& s : sections_)
                if (address >= s.address && address - s.address < s.stored && (!strict || address - s.address < s.size))
                    return address - s.address + s.offset;
        throw Damaged("PE address outside every section");
    }

    void header(Binary& out) const {
        const uint16_t machine = file_.u16(header_ + 4ull);
        switch (machine) {
            case 0x014c: out.arch.insert(portable() ? "any" : "x86"); break;
            case 0x8664: out.arch.insert("x64"); break;
            case 0xaa64: out.arch.insert("arm64"); break;
            case 0x01c4: out.arch.insert("arm"); break;
            default: out.arch.insert("machine " + std::to_string(machine));
        }
        const bool library = file_.u16(header_ + 22ull) & 0x2000;
        const uint16_t subsystem = file_.u16(optional_ + 68);
        out.program = !library && (subsystem == 2 || subsystem == 3);
        out.subsystem = Version{file_.u16(optional_ + 48), file_.u16(optional_ + 50)};
    }

    void signature(Binary& out) const {
        // The only directory that holds a file offset instead of an address.
        const auto [at, size] = directory(4);
        if (!at || !size) return;
        if (size < 8 || !file_.has(at, size)) {
            out.signature = Signature::broken;
            return;
        }
        out.signature = Signature::present;
        const uint32_t length = file_.u32(at);
        const bool whole = length >= 8 && length <= size;
        const Bytes cms = whole ? file_.part(at + 8ull, length - 8) : Bytes();
        const auto signer = *out.signers.insert(read_signer(cms, false)).first;
        out.registered[signer.first] = read_register(cms);
    }

    void imports(Binary& out) const {
        const auto [start, size] = directory(1);
        if (!start) return;
        size_t names = 0, letters = 0;
        for (uint64_t at = place(start);; at += 20) {
            const uint32_t lookup = file_.u32(at), name = file_.u32(at + 12), bound = file_.u32(at + 16);
            if (!name) break;
            std::string library = file_.text(place(name));
            for (char& c : library)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            out.libraries.insert(library);
            letters += library.size();
            const unsigned step = wide_ ? 8 : 4;
            for (uint64_t t = place(lookup ? lookup : bound);; t += step) {
                const uint64_t entry = wide_ ? file_.u64(t) : file_.u32(t);
                if (!entry) break;
                // Many tables pointing at one long list would never finish.
                if (++names > 500'000 || letters > 64'000'000) throw Damaged("import table far too large");
                if (entry >> (wide_ ? 63 : 31)) continue;  // by number, no name
                out.imports.push_back({library, file_.text(place(entry & 0x7fffffff) + 2)});
                letters += out.imports.back().name.size() + library.size();
            }
            if (++names > 500'000) throw Damaged("import table far too large");
        }
    }

    std::optional<Version> file_version() const {
        const auto [start, size] = directory(2);
        if (!start) return std::nullopt;
        const uint64_t base = place(start);
        // type 16 (version) -> first name -> first language
        const uint32_t type = child(base, 0, 16);
        if (!(type >> 31)) return std::nullopt;
        const uint32_t name = child(base, type & 0x7fffffff, std::nullopt);
        if (!(name >> 31)) return std::nullopt;
        const uint32_t leaf = child(base, name & 0x7fffffff, std::nullopt);
        if (!leaf || leaf >> 31) return std::nullopt;
        const uint64_t block = place(file_.u32(base + leaf));
        for (uint64_t at = block + 36; at <= block + 44; at += 4) {
            if (file_.u32(at) != 0xfeef04bd) continue;
            const uint32_t high = file_.u32(at + 8), low = file_.u32(at + 12);
            return Version{high >> 16, high & 0xffff, low >> 16, low & 0xffff};
        }
        return std::nullopt;
    }

    void references(Binary& out) const {
        const auto [start, size] = directory(14);
        if (!start) return;
        try {
            const uint64_t at = place(start);
            read_net(file_.part(place(file_.u32(at + 8)), file_.u32(at + 12)), out.references);
        } catch (const Damaged&) {
            out.references_known = false;  // some protectors hide these tables
        }
    }

private:
    // .NET files that run on every processor say x86 in the PE header.
    bool portable() const {
        const auto [start, size] = directory(14);
        if (!start) return false;
        const uint32_t flags = file_.u32(place(start) + 16);
        return (flags & 3) == 1;  // only .NET code, 32 bits not required
    }

    // Entry with this number, or the first entry. 0 when there is none.
    uint32_t child(uint64_t base, uint32_t node, std::optional<uint32_t> number) const {
        const uint64_t at = base + node;
        const unsigned count = unsigned{file_.u16(at + 12)} + file_.u16(at + 14);
        for (unsigned i = 0; i < count; ++i)
            if (!number || file_.u32(at + 16 + 8ull * i) == *number) return file_.u32(at + 20 + 8ull * i);
        return 0;
    }

    Bytes file_;
    uint32_t header_;
    uint64_t optional_ = 0, directories_ = 0;
    uint32_t directory_count_ = 0;
    bool wide_ = false;
    std::vector<Section> sections_;
    mutable uint64_t looked_at_ = 0;
};

}  // namespace

void read_pe(Bytes file, uint32_t header, Binary& out) {
    const Pe pe(file, header);
    out.format = Format::pe;
    pe.header(out);
    pe.signature(out);
    pe.imports(out);
    pe.references(out);
    try {
        out.file_version = pe.file_version();
    } catch (const Damaged&) {
        // Packers move resources around. No version is reported as unknown later.
    }
}

}  // namespace rsb
