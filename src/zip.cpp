// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <map>
#include <optional>
#include <string_view>

#include "inflate.hpp"
#include "release.hpp"

namespace rsb {
namespace {

struct Item {
    uint64_t header = 0, packed = 0, size = 0;
    uint32_t crc = 0;
    uint16_t method = 0, flags = 0;
};

// Why this is no release that can be read. The first bytes count and not the name, because a bzip2 file can be called .tgz.
std::string other_file(Bytes file) {
    const auto at = [&](uint64_t place, std::string_view text) {
        return file.has(place, text.size()) && std::ranges::equal(file.part(place, text.size()).raw(), text, {}, {}, [](char c) { return static_cast<uint8_t>(c); });
    };
    if (at(0, "PK\x03\x04")) return "is a zip file without the list at its end, so it was cut off or something else was added there";
    const std::pair<const char*, bool> kinds[] = {
        {"a bzip2 file", at(0, "BZh")},
        {"a zstd file", at(0, "\x28\xb5\x2f\xfd")},
        {"a 7z archive", at(0, "7z\xbc\xaf\x27\x1c")},
        {"a RAR archive", at(0, "Rar!\x1a\x07")},
        {"an lzip file", at(0, "LZIP")},
        {"a file packed with compress", at(0, "\x1f\x9d")},
        {"a .deb package", at(0, "!<arch>\ndebian-binary")},
        {"an .rpm package", at(0, "\xed\xab\xee\xdb")},
        {"an .msi installer", at(0, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1")},
        {"a cabinet file", at(0, "MSCF")},
        {"a tar archive that is not packed", at(257, "ustar")},
        {"a disk image", at(32769, "CD001") || (file.size() >= 512 && at(file.size() - 512, "koly"))},
    };
    for (const auto& [kind, found] : kinds)
        if (found) return std::string("is ") + kind + ", which rsStepBack cannot read. Unpack it first and compare the folder";
    return "not a folder, a program or a complete zip, tar.gz or tar.xz file";
}

class Zip : public Release {
public:
    explicit Zip(std::vector<uint8_t> data) : data_(std::move(data)), file_(data_) {
        const uint64_t end = find_end();
        uint64_t count = file_.u16(end + 10), size = file_.u32(end + 12), start = file_.u32(end + 16);
        uint64_t stop = end, most = 0xffff;
        if (end >= 20 && file_.u32(end - 20) == 0x07064b50) {  // zip64
            const auto record = [&](uint64_t at) { return file_.has(at, 56) && file_.u32(at) == 0x06064b50; };
            uint64_t at = file_.u64(end - 12);
            // With other data in front the place is wrong, but the record still lies right before this one.
            if (!record(at) && end >= 76) at = end - 76;
            if (!record(at)) throw Damaged("zip64 end record missing");
            count = file_.u64(at + 32), size = file_.u64(at + 40), start = file_.u64(at + 48);
            stop = at, most = UINT64_MAX;
        }
        if (size > stop || start > stop - size) throw Damaged("zip directory outside the file");
        base_ = stop - size - start;  // data put in front of the archive
        // Writers without zip64 let the count start again after 65,535.
        if ((directory(stop - size, stop) & most) != count) throw Damaged("zip directory does not have as many files as it says");
    }

    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        const Item& it = items_.at(index);
        if (it.flags & 1) throw Unsupported("encrypted");
        const uint64_t want = std::min(limit, it.size);
        // Deflate cannot shrink by more than 1032 to 1.
        if (it.method == 8 && it.size / 1032 > it.packed) throw Damaged("claims an impossible size");
        if (want > uint64_t{2} << 30) throw Unsupported("larger than 2048 MB");
        const Bytes packed = file_.part(data_start(it), it.packed);
        std::vector<uint8_t> out;
        if (it.method == 0) {
            if (it.packed != it.size) throw Damaged("stored size does not match");
            const auto raw = packed.part(0, want).raw();
            out.assign(raw.begin(), raw.end());
        } else if (it.method == 8) {
            // One byte more than promised shows a wrong size.
            out = inflate(packed, want == it.size ? want + 1 : want);
            if (out.size() != want) throw Damaged("unpacked size does not match");
        } else {
            throw Unsupported("zip method " + std::to_string(it.method) + " is not supported");
        }
        if (want == it.size && crc32(out) != it.crc) throw Damaged("checksum does not match");
        return out;
    }

    void check(size_t index) const override { (void)read(index, UINT64_MAX); }

private:
    uint64_t find_end() const {
        if (file_.size() < 22) throw Damaged(other_file(file_));
        const uint64_t last = file_.size() - 22, first = last > 65535 ? last - 65535 : 0;
        for (uint64_t at = last;; --at) {
            if (file_.u32(at) == 0x06054b50 && at + 22 + file_.u16(at + 20) == file_.size()) return at;
            if (at == first) break;
        }
        // electron-builder appends a list of blocks, and its length in the last four bytes.
        const uint64_t list = file_.u32(file_.size() - 4, true);
        if (file_.size() >= list + 26)
            if (const uint64_t at = file_.size() - list - 26; file_.u32(at) == 0x06054b50 && file_.u16(at + 20) == 0) return at;
        throw Damaged(other_file(file_));
    }

    uint64_t data_start(const Item& it) const {
        if (file_.u32(it.header) != 0x04034b50) throw Damaged("zip entry header missing");
        return it.header + 30 + file_.u16(it.header + 26) + file_.u16(it.header + 28);
    }

    // Returns how many files and folders it lists.
    uint64_t directory(uint64_t at, uint64_t stop) {
        std::map<std::string, size_t> known;
        uint64_t count = 0;
        for (; at < stop && file_.u32(at) != 0x05054b50; ++count) {  // a signature may follow the list
            if (file_.u32(at) != 0x02014b50) throw Damaged("zip directory is incomplete");
            Item it;
            it.flags = file_.u16(at + 8), it.method = file_.u16(at + 10), it.crc = file_.u32(at + 16);
            it.packed = file_.u32(at + 20), it.size = file_.u32(at + 24), it.header = file_.u32(at + 42);
            const unsigned name = file_.u16(at + 28), extra = file_.u16(at + 30), comment = file_.u16(at + 32);
            const uint8_t maker = file_.u8(at + 5);
            const bool unix_made = maker == 3 || maker == 19;  // 19 is macOS
            const uint32_t mode = file_.u32(at + 38) >> 16;
            const auto letters = file_.part(at + 46, name).raw();
            Entry e{{letters.begin(), letters.end()}, 0, {}, false};
            zip64(file_.part(at + 46 + name, extra), it);
            at += 46ull + name + extra + comment;
            it.header += base_;
            std::replace(e.path.begin(), e.path.end(), '\\', '/');
            if (e.path.empty() || e.path.back() == '/') continue;
            e.size = it.size;
            e.executable = unix_made && (mode & 0111);
            items_.push_back(it);
            const size_t index = items_.size() - 1;
            if (unix_made && (mode & 0170000) == 0120000) try {
                    const auto target = read(index, 4096);
                    e.link.assign(target.begin(), target.end());
                    e.size = 0;  // as in a folder or a tar archive
                } catch (const Damaged&) {
                    // Whoever reads the entry gets the reason again.
                }
            // The last of two equal names wins, as in unzip.
            if (const auto [old, added] = known.emplace(e.path, index); !added) {
                entries_[old->second] = std::move(e);
                items_[old->second] = it;
                items_.pop_back();
            } else {
                entries_.push_back(std::move(e));
            }
        }
        overlaps();
        return count;
    }

    static void zip64(Bytes extra, Item& it) {
        for (uint64_t at = 0; at + 4 <= extra.size();) {
            const unsigned id = extra.u16(at), size = extra.u16(at + 2);
            if (id == 1) {
                uint64_t from = at + 4;
                for (uint64_t* field : {&it.size, &it.packed, &it.header})
                    if (*field == 0xffffffff) *field = extra.u64(from), from += 8;
                return;
            }
            at += 4ull + size;
        }
    }

    // Entries that share their data are how small files unpack to terabytes.
    void overlaps() const {
        std::vector<Item> sorted = items_;
        std::sort(sorted.begin(), sorted.end(), [](const Item& a, const Item& b) { return a.header < b.header; });
        for (size_t i = 1; i < sorted.size(); ++i)
            if (sorted[i - 1].packed > sorted[i].header - sorted[i - 1].header) throw Damaged("zip entries overlap");
    }

    std::vector<uint8_t> data_;
    Bytes file_;
    uint64_t base_ = 0;
    std::vector<Item> items_;
};

}  // namespace

std::unique_ptr<Release> open_zip(std::vector<uint8_t> data) { return std::make_unique<Zip>(std::move(data)); }

}  // namespace rsb
