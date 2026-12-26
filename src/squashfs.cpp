// SPDX-License-Identifier: GPL-3.0-or-later
// The file system image of an AppImage, squashfs 4.0. It is read in memory and never mounted.
#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <tuple>

#include "inflate.hpp"
#include "release.hpp"

namespace rsb {
namespace {

constexpr uint32_t whole = 1u << 24;  // in the size of a block that is not packed
constexpr uint32_t no_fragment = 0xffffffff;

struct Item {
    uint64_t start = 0, size = 0;
    uint32_t fragment = no_fragment, offset = 0;
    std::vector<uint32_t> blocks;
};

class Squashfs : public Release {
public:
    Squashfs(std::vector<uint8_t> data, uint64_t offset) : data_(std::move(data)) {
        const Bytes file(data_);
        f_ = file.part(offset, file.size() - offset);
        if (f_.u32(0) != 0x73717368 || f_.u16(28) != 4) throw Damaged("not a squashfs 4 image");
        if (f_.u64(40) > f_.size()) throw Damaged("squashfs image cut short");
        block_ = f_.u32(12), kind_ = f_.u16(20);
        if (block_ < 4096 || block_ > 1 << 20) throw Damaged("impossible squashfs block size");
        if (kind_ != 1 && kind_ != 4 && kind_ != 6)
            throw Unsupported("squashfs compression " + std::to_string(kind_) + " is not supported");
        folder(f_.u64(32), "", 0);
    }

    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        const Item& it = items_.at(index);
        const uint64_t want = std::min(limit, it.size);
        std::vector<uint8_t> out;
        out.reserve(static_cast<size_t>(std::min(want, 8 * f_.size())));
        uint64_t at = it.start;
        for (const uint32_t block : it.blocks) {
            if (out.size() >= want) return out;
            const uint64_t full = std::min<uint64_t>(block_, it.size - out.size()), part = std::min(full, want - out.size());
            const uint32_t stored = block & (whole - 1);
            if (!stored) {  // a hole
                out.resize(out.size() + static_cast<size_t>(part));
                continue;
            }
            const auto data = unpack(f_.part(at, stored), block & whole, block_);
            if (data.size() != full) throw Damaged("squashfs block has the wrong size");
            out.insert(out.end(), data.begin(), data.begin() + static_cast<std::ptrdiff_t>(part));
            at += stored;
        }
        if (out.size() < want) {
            const Bytes tail = Bytes(fragment(it.fragment)).part(it.offset, it.size - out.size());
            const auto raw = tail.part(0, want - out.size()).raw();
            out.insert(out.end(), raw.begin(), raw.end());
        }
        return out;
    }

    void check(size_t index) const override { (void)read(index, UINT64_MAX); }

private:
    struct Meta {
        std::vector<uint8_t> data;
        uint64_t next;
    };

    std::vector<uint8_t> unpack(Bytes from, bool plain, uint64_t limit) const {
        if (plain) return {from.raw().begin(), from.raw().end()};
        if (kind_ == 4) return unxz(from, limit);
        if (kind_ == 6) return unzstd(from, limit);
        return unzlib(from, limit);
    }

    const Meta& meta(uint64_t at) const {
        const auto known = meta_.find(at);
        if (known != meta_.end()) return known->second;
        const uint16_t header = f_.u16(at);
        const uint32_t size = header & 0x7fff;
        Meta m{unpack(f_.part(at + 2, size), header & 0x8000, 8192), at + 2 + size};
        if (m.data.empty()) throw Damaged("empty squashfs table");
        // Pieces are asked for again and again, but not all of a very large table need to stay.
        if (meta_.size() >= 8192) meta_.clear();
        return meta_.emplace(at, std::move(m)).first->second;
    }

    // Tables are cut into packed pieces of 8 KB, and an entry may span two.
    class Cursor {
    public:
        Cursor(const Squashfs& image, uint64_t block, uint64_t offset) : image_(image), block_(block), offset_(offset) {
            if (offset > image.meta(block).data.size()) throw Damaged("squashfs place outside its table");
        }
        std::vector<uint8_t> take(size_t count) {
            std::vector<uint8_t> out;
            while (out.size() < count) {
                const Meta& m = image_.meta(block_);
                if (offset_ == m.data.size()) {
                    block_ = m.next, offset_ = 0;
                    continue;
                }
                const size_t part = std::min(count - out.size(), m.data.size() - static_cast<size_t>(offset_));
                const auto from = m.data.begin() + static_cast<std::ptrdiff_t>(offset_);
                out.insert(out.end(), from, from + static_cast<std::ptrdiff_t>(part));
                offset_ += part;
            }
            return out;
        }
        std::string text(size_t count) {
            const auto raw = take(count);
            return {raw.begin(), raw.end()};
        }

    private:
        const Squashfs& image_;
        uint64_t block_, offset_;
    };

    // `place` is where the table piece starts and the offset inside it.
    Cursor inode(uint64_t place) const { return {*this, f_.u64(64) + (place >> 16), place & 0xffff}; }

    void folder(uint64_t place, const std::string& path, int depth) {
        if (depth > 100 || !folders_.insert(place).second) throw Damaged("squashfs folder inside itself");
        Cursor in = inode(place);
        const auto head = in.take(16);
        const unsigned type = Bytes(head).u16(0);
        if (type != 1 && type != 8) throw Damaged("squashfs folder is something else");
        const auto body = in.take(type == 1 ? 16 : 24);
        const Bytes b(body);
        const uint64_t size = type == 1 ? b.u16(8) : b.u32(4), start = b.u32(type == 1 ? 0 : 8);
        const uint16_t offset = b.u16(type == 1 ? 10 : 18);
        if (size <= 3) return;  // empty
        Cursor list(*this, f_.u64(72) + start, offset);
        for (uint64_t left = size - 3; left;) {
            const auto group = list.take(12);
            const uint32_t count = Bytes(group).u32(0) + 1, inodes = Bytes(group).u32(4);
            if (count > 256 || left < 12) throw Damaged("impossible squashfs folder");
            left -= 12;
            for (uint32_t i = 0; i < count; ++i) {
                // Folders can share one list.
                if (++listed_ > 1'000'000) throw Damaged("far too many files");
                const auto entry = list.take(8);
                const Bytes e(entry);
                const uint64_t used = 9ull + e.u16(6);
                if (used > left) throw Damaged("impossible squashfs folder");
                left -= used;
                const std::string name = path + list.text(e.u16(6) + size_t{1});
                const uint64_t child = uint64_t{inodes} << 16 | e.u16(0);
                if (e.u16(4) == 1)
                    folder(child, name + '/', depth + 1);
                else
                    file(child, name);
            }
        }
    }

    void file(uint64_t place, const std::string& path) {
        Cursor in = inode(place);
        const auto head = in.take(16);
        const unsigned type = Bytes(head).u16(0);
        Entry e{path, 0, {}, (Bytes(head).u16(2) & 0111) != 0};
        Item it;
        if (type == 3 || type == 10) {
            const auto body = in.take(8);
            const uint32_t size = Bytes(body).u32(4);
            if (!size || size > 65535) throw Damaged("impossible squashfs link");
            e.link = in.text(size);
        } else if (type == 2 || type == 9) {
            const auto body = in.take(type == 2 ? 16 : 40);
            const Bytes b(body);
            it.start = type == 2 ? b.u32(0) : b.u64(0), it.size = type == 2 ? b.u32(12) : b.u64(8);
            it.fragment = b.u32(type == 2 ? 4 : 28), it.offset = b.u32(type == 2 ? 8 : 32);
            if (it.size > uint64_t{2} << 30) throw Damaged("file in the squashfs image far too large");
            const bool has_tail = it.fragment != no_fragment;
            const size_t blocks = static_cast<size_t>((it.size + (has_tail ? 0 : block_ - 1)) / block_);
            const auto sizes = in.take(4 * blocks);
            for (size_t i = 0; i < blocks; ++i) it.blocks.push_back(Bytes(sizes).u32(4 * i));
            e.size = it.size;
            // Hard links, and equal files that were packed once.
            const auto [first, added] = known_.emplace(std::tuple(it.start, it.size, it.fragment, it.offset), items_.size());
            if (!added && items_[first->second].blocks == it.blocks) e.same = first->second;
        } else {
            return;  // devices
        }
        count(e, it.size);
        entries_.push_back(std::move(e));
        items_.push_back(std::move(it));
    }

    // The ends of several files share a block.
    const std::vector<uint8_t>& fragment(uint32_t number) const {
        if (number == no_fragment || number >= f_.u32(16)) throw Damaged("squashfs fragment does not exist");
        if (number != fragment_number_) {
            const uint64_t table = f_.u64(f_.u64(80) + 8ull * (number / 512));
            const auto entry = Cursor(*this, table, 16ull * (number % 512)).take(16);
            const uint32_t size = Bytes(entry).u32(8);
            fragment_ = unpack(f_.part(Bytes(entry).u64(0), size & (whole - 1)), size & whole, block_);
            fragment_number_ = number;
        }
        return fragment_;
    }

    std::vector<uint8_t> data_;
    Bytes f_;
    uint32_t block_ = 0;
    unsigned kind_ = 0;
    std::vector<Item> items_;
    std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t>, size_t> known_;
    std::set<uint64_t> folders_;
    uint64_t listed_ = 0;
    mutable std::map<uint64_t, Meta> meta_;
    mutable std::vector<uint8_t> fragment_;
    mutable uint32_t fragment_number_ = no_fragment;
};

}  // namespace

// Where the ELF file ends, and that is the section table.
static uint64_t program_end(Bytes program) {
    const bool wide = program.u8(4) == 2;
    return (wide ? program.u64(40) : program.u32(32)) + uint64_t{program.u16(wide ? 58 : 46)} * program.u16(wide ? 60 : 48);
}

std::optional<uint64_t> find_image(Bytes program) {
    try {
        if (program.u32(0) != 0x464c457f) return std::nullopt;
        const uint64_t at = program_end(program);
        if (program.u32(at) == 0x73717368) return at;
    } catch (const Damaged&) {
    }
    return std::nullopt;
}

bool is_appimage(Bytes program) {
    if (program.size() < 64 || program.u32(0) != 0x464c457f) return false;
    const uint64_t at = program_end(program);
    if (at == program.size()) return false;  // only the part in front
    // Some makers clear the bytes "AI" that mark an AppImage.
    if (program.u8(8) == 'A' && program.u8(9) == 'I') return true;
    return program.has(at, 6) && program.u32(at) == 0x52415744 && program.u16(at + 4) == 0x5346;  // "DWARFS"
}

std::unique_ptr<Release> open_squashfs(std::vector<uint8_t> data, uint64_t offset) {
    // The files can be in a DwarFS image. Some of these have a small squashfs in front with a message.
    static constexpr std::string_view other = "DWARFS";
    const uint64_t used = Bytes(data).u64(offset + 40), all = data.size() - offset;
    if (used < all) {
        const auto from = data.begin() + static_cast<std::ptrdiff_t>(offset + used);
        const auto to = from + static_cast<std::ptrdiff_t>(std::min<uint64_t>(all - used, 1 << 20));
        if (std::search(from, to, other.begin(), other.end()) != to) throw Unsupported("its files are in a DwarFS image");
    }
    return std::make_unique<Squashfs>(std::move(data), offset);
}

}  // namespace rsb
