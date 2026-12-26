// SPDX-License-Identifier: GPL-3.0-or-later
// Programs that carry other files inside and unpack them when they start.
#include <algorithm>
#include <array>

#include "binary.hpp"
#include "inflate.hpp"
#include "release.hpp"

namespace rsb {
namespace {

constexpr std::array<uint8_t, 8> mark{'M', 'E', 'I', 014, 013, 012, 013, 016};

// PyInstaller ends its archive with a block of 88 bytes. Only a signature or a
// few ELF sections can follow it. On macOS the signature holds a checksum for
// every 4 KB of the program.
std::optional<uint64_t> pyinstaller_end(Bytes file) {
    const auto all = file.raw();
    const auto tail = all.last(std::min<size_t>(all.size(), (1 << 16) + all.size() / 32));
    const auto at = std::find_end(tail.begin(), tail.end(), mark.begin(), mark.end());
    if (at == tail.end()) return std::nullopt;
    return all.size() - tail.size() + static_cast<uint64_t>(at - tail.begin());
}

struct Member {
    std::string name;
    Bytes stored;
    uint64_t size;
    bool packed;
    bool binary;  // a program or library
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
        const bool binary = entry.u8(17) == 'b', packed = entry.u8(16) != 0;
        if (binary || packed)  // the others have no checksum
            out.push_back({entry.text(18), archive.part(entry.u32(4, true), entry.u32(8, true)), entry.u32(12, true), packed, binary});
        at += size;
    }
    return out;
}

std::string file_name(const std::string& path) {
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return name;
}

struct Inner {
    std::string name;
    Binary binary;
    bool at_start = false;
};

std::vector<Inner> read_members(const std::vector<Member>& members) {
    std::vector<Inner> out;
    uint64_t total = 0, functions = 0;
    for (const Member& m : members) {
        total += m.packed ? m.size : m.stored.size();
        if (total > (uint64_t{1} << 30)) throw Unsupported("PyInstaller archive far too large");
        std::vector<uint8_t> data;
        if (m.packed)
            data = unzlib(m.stored, m.size);  // also shows that nothing in it was changed
        else
            data.assign(m.stored.raw().begin(), m.stored.raw().end());
        if (!m.binary) continue;
        out.push_back({m.name, read_binary(Bytes(data), false)});
        // Many entries can share one library.
        functions += out.back().binary.imports.size();
        if (functions > 2'000'000) throw Unsupported("PyInstaller archive far too large");
    }
    return out;
}

// The program loads the Python library first, and that one loads others.
void mark_start(std::vector<Inner>& inner, const std::string& python) {
    std::vector<std::string> next{file_name(python)};
    while (!next.empty()) {
        const std::string name = std::move(next.back());
        next.pop_back();
        for (Inner& i : inner)
            if (!i.at_start && file_name(i.name) == name) {
                i.at_start = true;
                for (const std::string& l : i.binary.libraries) next.push_back(file_name(l));
            }
    }
}

}  // namespace

void read_packed(Bytes file, Binary& out) {
    if (!out.program) return;
    if (out.format == Format::elf && is_appimage(file)) {
        out.packed = "AppImage";
        return;
    }
    const auto end = pyinstaller_end(file);
    if (!end) return;
    out.packed = "PyInstaller";
    try {
        auto inner = read_members(pyinstaller_members(file, *end));
        const std::string python = Bytes(file.part(*end + 24, 64)).text(0, 64);
        mark_start(inner, python);
        std::set<std::string> brought;
        for (const Inner& i : inner) brought.insert(file_name(i.name));
        // Without "one file" the Python library lies next to the program.
        if (!python.empty() && !brought.contains(file_name(python))) out.libraries.insert(python);

        // What the files inside need from the system, the program needs too.
        for (const Inner& i : inner) {
            const Binary& b = i.binary;
            if (b.format != out.format) continue;
            for (const auto& [group, need] : b.needs) {
                if (brought.contains(file_name(need.library))) continue;
                // Modules that are not loaded at start are kept apart, as they would be in a folder.
                const bool later = b.format == Format::macho && !i.at_start;
                Need& top = out.needs[later ? group + packed_later : group];
                if (need.version > top.version) top = {need.version, need.why + " in " + i.name + ", packed inside", need.library};
            }
            for (const Import& f : b.imports)
                if (!brought.contains(f.library)) out.imports.push_back(f);
            for (const std::string& l : b.libraries)
                if (i.at_start && !brought.contains(file_name(l))) out.libraries.insert(l);
        }
        out.packed_read = true;
    } catch (const Unsupported&) {
        // What is packed is not checked then, and the result says so.
    } catch (const Damaged& problem) {
        out.packed_problem = problem.what();
    }
}

}  // namespace rsb
