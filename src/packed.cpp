// SPDX-License-Identifier: GPL-3.0-or-later
// Programs that carry other files inside and unpack them when they start.
#include <algorithm>
#include <array>

#include "binary.hpp"
#include "inflate.hpp"

namespace rsb {
namespace {

constexpr std::array<uint8_t, 8> mark{'M', 'E', 'I', 014, 013, 012, 013, 016};

// PyInstaller ends its archive with a block of 88 bytes. Only a signature or a
// few ELF sections can follow it.
std::optional<uint64_t> pyinstaller_end(Bytes file) {
    const auto all = file.raw();
    const auto tail = all.last(std::min<size_t>(all.size(), 1 << 16));
    const auto at = std::find_end(tail.begin(), tail.end(), mark.begin(), mark.end());
    if (at == tail.end()) return std::nullopt;
    return all.size() - tail.size() + static_cast<uint64_t>(at - tail.begin());
}

struct Member {
    std::string name;
    Bytes stored;
    uint64_t size;
    bool packed;
};

std::vector<Member> pyinstaller_members(Bytes file, uint64_t end) {
    const uint64_t length = file.u32(end + 8, true);
    if (length > end + 88) throw Damaged("PyInstaller archive starts before the file");
    const Bytes archive = file.part(end + 88 - length, length);
    const Bytes list = archive.part(file.u32(end + 12, true), file.u32(end + 16, true));
    std::vector<Member> out;
    for (uint64_t at = 0; at < list.size();) {
        const uint32_t size = list.u32(at, true);
        if (size < 19) throw Damaged("PyInstaller entry too short");
        const Bytes entry = list.part(at, size);
        if (entry.u8(17) == 'b')  // a program or library
            out.push_back({entry.text(18), archive.part(entry.u32(4, true), entry.u32(8, true)), entry.u32(12, true),
                           entry.u8(16) != 0});
        at += size;
    }
    return out;
}

}  // namespace

void read_packed(Bytes file, Binary& out) {
    if (!out.program) return;
    if (out.format == Format::elf && file.u8(8) == 'A' && file.u8(9) == 'I') {
        out.packed = "AppImage";
        return;
    }
    const auto end = pyinstaller_end(file);
    if (!end) return;
    out.packed = "PyInstaller";
    if (out.format != Format::elf) return;

    // The libraries inside need a system library as much as the program does.
    try {
        const auto members = pyinstaller_members(file, *end);
        uint64_t total = 0;
        for (const Member& m : members) {
            total += m.packed ? m.size : m.stored.size();
            if (total > (uint64_t{1} << 30)) throw Damaged("PyInstaller archive far too large");
            std::vector<uint8_t> data(m.stored.raw().begin(), m.stored.raw().end());
            if (m.packed) data = inflate(m.stored.part(2, m.stored.size() - 2), m.size);  // after the zlib header
            if (data.size() < 4 || Bytes(data).u32(0) != 0x464c457f) continue;
            Binary inner;
            read_elf(Bytes(data), inner);
            for (const auto& [group, need] : inner.needs) {
                const auto brought = [&](const Member& x) { return x.name.substr(x.name.rfind('/') + 1) == need.library; };
                if (std::any_of(members.begin(), members.end(), brought)) continue;
                Need& top = out.needs[group];
                if (need.version > top.version) top = {need.version, need.why + " in " + m.name + ", packed inside", need.library};
            }
        }
        out.packed_read = true;
    } catch (const Damaged&) {
        // What is packed is not checked then, and the result says so.
    }
}

}  // namespace rsb
