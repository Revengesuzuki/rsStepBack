// SPDX-License-Identifier: GPL-3.0-or-later
// Gzip as described in RFC 1952, and the tar headers of POSIX pax and GNU tar.
#include <algorithm>
#include <map>
#include <optional>
#include <string_view>

#include "inflate.hpp"
#include "release.hpp"

namespace rsb {
namespace {

std::vector<uint8_t> gunzip(Bytes file, uint64_t limit) {
    std::vector<uint8_t> out;
    for (uint64_t at = 0; at < file.size();) {
        if (at) {  // several parts in a row are one file, and so is zero padding
            const auto rest = file.part(at, file.size() - at).raw();
            if (std::all_of(rest.begin(), rest.end(), [](uint8_t b) { return b == 0; })) break;
        }
        if (file.u16(at) != 0x8b1f) throw Damaged("unknown data after the gzip end");
        const unsigned flags = file.u8(at + 3);
        if (file.u8(at + 2) != 8 || flags & 0xe0) throw Damaged("unknown kind of gzip file");
        at += 10;
        if (flags & 4) at += 2ull + file.u16(at);
        for (const unsigned text : {8u, 16u})  // name and comment
            if (flags & text)
                while (file.u8(at++)) {}
        if (flags & 2) at += 2;
        if (at > file.size()) throw Damaged("ends too early");

        uint64_t used = 0;
        const uint64_t room = limit - out.size();
        auto part = inflate(file.part(at, file.size() - at), room + 1, &used);
        if (part.size() > room) throw Damaged("unpacks to more than " + std::to_string(limit >> 20) + " MB");
        at += used;
        if (file.u32(at) != crc32(part)) throw Damaged("gzip checksum does not match");
        if (file.u32(at + 4) != static_cast<uint32_t>(part.size())) throw Damaged("gzip size does not match");
        at += 8;
        if (out.empty())
            out = std::move(part);
        else
            for (const uint8_t b : part) out.push_back(b);
    }
    return out;
}

struct Item {
    uint64_t start = 0, stored = 0, size = 0;
    // Where the stored pieces of a file with holes belong: place, size, place, size...
    // Its hard links share the list.
    std::shared_ptr<const std::vector<uint64_t>> pieces;
    std::string problem;  // why the content cannot be read
};

class Tar : public Release {
public:
    Tar(std::vector<uint8_t> data, uint64_t limit) : data_(std::move(data)), file_(data_), limit_(limit) {
        if (file_.size() < block || !checksum_fits(0)) throw Damaged("the packed file does not contain a tar archive");
        uint64_t at = 0;
        // Zeros mark the end. Some writers leave them out, and the
        // checksum of the packed file has already shown that nothing was cut off.
        while (at < file_.size() && !zeros(at)) at = header(at);
        // Unless the program that wrote it was stopped behind a header for the next file.
        if (at >= file_.size() && !next_.empty()) throw Damaged("ends too early");
        std::map<uint64_t, size_t> first;  // hard links start where their file does
        for (size_t i = 0; i < items_.size(); ++i)
            if (entries_[i].link.empty() && items_[i].problem.empty())
                if (const auto [known, added] = first.emplace(items_[i].start, i); !added) entries_[i].same = known->second;
    }

    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        const Item& it = items_.at(index);
        if (!it.problem.empty()) throw Unsupported(it.problem);
        const uint64_t want = std::min(limit, it.size);
        if (!it.pieces) {
            const auto raw = file_.part(it.start, want).raw();
            return {raw.begin(), raw.end()};
        }
        std::vector<uint8_t> out(static_cast<size_t>(want));
        uint64_t from = it.start;
        for (size_t i = 0; i < it.pieces->size(); i += 2) {
            const uint64_t place = (*it.pieces)[i], size = (*it.pieces)[i + 1];
            if (place < want)
                std::ranges::copy(file_.part(from, std::min(size, want - place)).raw(), out.begin() + static_cast<std::ptrdiff_t>(place));
            from += size;
        }
        return out;
    }

private:
    static constexpr uint64_t block = 512;
    using Extra = std::map<std::string, std::string>;

    bool zeros(uint64_t at) const {
        const auto raw = file_.part(at, std::min(block, file_.size() - at)).raw();
        return std::all_of(raw.begin(), raw.end(), [](uint8_t b) { return b == 0; });
    }

    bool checksum_fits(uint64_t at) const {
        const auto raw = file_.part(at, block).raw();
        uint32_t plain = 0;
        int32_t with_sign = 0;  // written by some very old programs
        for (size_t i = 0; i < block; ++i) {
            const uint8_t b = i >= 148 && i < 156 ? uint8_t{' '} : raw[i];
            plain += b, with_sign += static_cast<int8_t>(b);
        }
        try {
            const uint64_t said = number(at + 148, 8);
            return said == plain || (with_sign >= 0 && said == static_cast<uint32_t>(with_sign));
        } catch (const Damaged&) {
            return false;
        }
    }

    // Octal text, or a binary number when the first bit is set.
    uint64_t number(uint64_t at, unsigned count) const {
        uint64_t v = 0;
        if (file_.u8(at) & 0x80) {
            if (file_.u8(at) != 0x80) throw Damaged("impossible number in the tar archive");
            for (unsigned i = 1; i < count; ++i) {
                if (v >> 56) throw Damaged("impossible number in the tar archive");
                v = v << 8 | file_.u8(at + i);
            }
            return v;
        }
        const std::string text = field(at, count);
        for (size_t i = text.find_first_not_of(' '); i < text.size() && text[i] != ' '; ++i) {
            if (text[i] < '0' || text[i] > '7') throw Damaged("impossible number in the tar archive");
            v = v << 3 | static_cast<unsigned>(text[i] - '0');
        }
        return v;
    }

    // Text that may fill its whole field and then has no zero at the end.
    std::string field(uint64_t at, uint64_t count) const {
        const auto raw = file_.part(at, count).raw();
        return {raw.begin(), std::find(raw.begin(), raw.end(), 0)};
    }

    // Lines of "length key=value".
    static void records(Bytes text, Extra& out) {
        const auto raw = text.raw();
        for (size_t at = 0; at < raw.size();) {
            size_t length = 0, i = at;
            for (; i < raw.size() && raw[i] >= '0' && raw[i] <= '9' && length < raw.size(); ++i)
                length = length * 10 + raw[i] - '0';
            if (i == raw.size() || raw[i] != ' ' || length > raw.size() - at || at + length < i + 2 ||
                raw[at + length - 1] != '\n')
                throw Damaged("unreadable extended tar header");
            const std::string line(raw.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                                   raw.begin() + static_cast<std::ptrdiff_t>(at + length) - 1);
            const size_t equals = line.find('=');
            if (equals == std::string::npos) throw Damaged("unreadable extended tar header");
            const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
            if (key == "GNU.sparse.offset" || key == "GNU.sparse.numbytes")  // one line for every number
                out["GNU.sparse.map"] += value + ",";
            else
                out[key] = value;
            at += length;
        }
    }

    // An empty value takes an earlier one back.
    std::optional<std::string> extra(const std::string& key) const {
        for (const Extra* from : {&next_, &all_})
            if (const auto it = from->find(key); it != from->end())
                return it->second.empty() ? std::nullopt : std::optional(it->second);
        return std::nullopt;
    }

    // Only for the next file. Such a line for all files would be read again for each.
    std::optional<std::string> own(const std::string& key) const {
        const auto it = next_.find(key);
        return it == next_.end() || it->second.empty() ? std::nullopt : std::optional(it->second);
    }

    static std::vector<uint64_t> numbers(std::string_view text, char end) {
        std::vector<uint64_t> out;
        for (size_t at = 0; at < text.size();) {
            if (out.size() > most_numbers) throw Damaged("far too many holes in the tar archive");
            const size_t stop = std::min(text.find(end, at), text.size());
            out.push_back(decimal(text.substr(at, stop - at)));
            at = stop + 1;
        }
        return out;
    }

    static uint64_t decimal(std::string_view text) {
        uint64_t v = 0;
        if (text.empty()) throw Damaged("impossible number in the tar archive");
        for (const char c : text) {
            if (c < '0' || c > '9' || v > UINT64_MAX / 10 - 1) throw Damaged("impossible number in the tar archive");
            v = v * 10 + static_cast<unsigned>(c - '0');
        }
        return v;
    }

    // GNU tar has written files with holes in four ways.
    void sparse(uint64_t header, char kind, Item& it) {
        std::vector<uint64_t> pieces;
        if (kind == 'S') {
            it.size = number(header + 483, 12);
            const auto list = [&](uint64_t at, int count) {
                for (int i = 0; i < count && file_.u8(at); ++i, at += 24)
                    pieces.push_back(number(at, 12)), pieces.push_back(number(at + 12, 12));
            };
            list(header + 386, 4);
            for (uint64_t at = header + block; at < it.start; at += block) list(at, 21);
        } else {
            const auto size = own("GNU.sparse.realsize"), old_size = own("GNU.sparse.size"), map = own("GNU.sparse.map");
            it.size = decimal(size.value_or(old_size.value_or("")));
            if (map) {
                pieces = numbers(*map, ',');
            } else if (own("GNU.sparse.major")) {  // the list is in front of the content, one number per line
                uint64_t at = it.start;
                const auto line = [&] {
                    std::string text;
                    for (char c; (c = static_cast<char>(file_.u8(at++))) != '\n';) {
                        text += c;
                        if (text.size() > 20) throw Damaged("impossible number in the tar archive");
                    }
                    return decimal(text);
                };
                const uint64_t count = line();
                if (count > most_numbers / 2) throw Damaged("far too many holes in the tar archive");
                for (uint64_t left = count; left; --left) pieces.push_back(line()), pieces.push_back(line());
                const uint64_t used = (at - it.start + block - 1) / block * block;
                if (used > it.stored) throw Damaged("impossible list of holes in the tar archive");
                it.start += used, it.stored -= used;
            }
        }
        uint64_t sum = 0;
        if ((numbers_ += pieces.size()) > most_numbers) throw Damaged("far too many holes in the tar archive");
        if (pieces.size() % 2) throw Damaged("impossible list of holes in the tar archive");
        for (size_t i = 0; i < pieces.size(); i += 2) {
            const uint64_t place = pieces[i], size = pieces[i + 1];
            if (size > it.stored - sum || place > it.size || size > it.size - place)
                throw Damaged("impossible list of holes in the tar archive");
            sum += size;
        }
        it.pieces = std::make_shared<const std::vector<uint64_t>>(std::move(pieces));
        if (it.size > limit_) it.problem = "unpacks to more than " + std::to_string(limit_ >> 20) + " MB";
    }

    static std::string tidy(const std::string& path) {
        std::string out;
        for (size_t at = 0; at <= path.size();) {
            const size_t end = std::min(path.find('/', at), path.size());
            const std::string piece = path.substr(at, end - at);
            if (!piece.empty() && piece != ".") out += (out.empty() ? "" : "/") + piece;
            at = end + 1;
        }
        return out;
    }

    // Reads one header with its content and returns the place of the next one.
    uint64_t header(uint64_t at) {
        if (!checksum_fits(at)) throw Damaged("tar header checksum does not match");
        const char kind = static_cast<char>(file_.u8(at + 156));
        const bool described = kind != 'x' && kind != 'g' && kind != 'L' && kind != 'K';
        uint64_t size = number(at + 124, 12);
        if (const auto said = extra("size"); described && said) size = decimal(*said);
        // Links, devices and folders have no content, whatever the size says.
        if (kind >= '1' && kind <= '6') size = 0;
        uint64_t start = at + block;
        if (kind == 'S')  // the list of holes may go on in more blocks
            for (uint64_t more = at + 482; file_.u8(more); more = start - block + 504) start += block;
        if (!file_.has(start, size)) throw Damaged("ends too early");
        const uint64_t next = std::min(start + (size + block - 1) / block * block, file_.size());

        if (!described && size > uint64_t{16} << 20) throw Damaged("extended tar header far too long");
        switch (kind) {
            case 'x': records(file_.part(start, size), next_); return next;
            case 'g': records(file_.part(start, size), all_); return next;
            case 'L': next_["path"] = field(start, size); return next;
            case 'K': next_["linkpath"] = field(start, size); return next;
            default: break;
        }
        std::string path = field(at, 100), link = field(at + 157, 100);
        const auto magic = file_.part(at + 257, 6).raw();
        if (std::string(magic.begin(), magic.end()) == std::string("ustar\0", 6))
            if (const std::string folder = field(at + 345, 155); !folder.empty()) path = folder + "/" + path;
        path = extra("path").value_or(path);
        link = extra("linkpath").value_or(link);
        if (path.size() > 4096 || link.size() > 4096) throw Damaged("name far too long");
        Item it{start, size, size, {}, {}};
        if (kind == 'S' || own("GNU.sparse.major") || own("GNU.sparse.map") || own("GNU.sparse.size")) {
            path = own("GNU.sparse.name").value_or(path);
            sparse(at, kind, it);
        }
        next_.clear();

        const bool folder = kind == '5' || (!path.empty() && path.back() == '/');
        path = tidy(path);
        // Folders, devices, and the notes GNU tar keeps about a backup.
        if (folder || path.empty() || kind == '3' || kind == '4' || kind == '6' || kind == 'V' || kind == 'D')
            return next;
        if (kind == 'M') throw Damaged("is one part of a larger tar archive");
        Entry e{path, it.size, {}, (number(at + 100, 8) & 0111) != 0};
        e.raised = (number(at + 100, 8) & 06000) != 0;
        if (kind == '2') {
            if (link.empty()) throw Damaged("tar link without a target");
            e.link = link;
        }
        if (kind == '1') {  // a second name for an earlier file
            const auto first = known_.find(tidy(link));
            if (first == known_.end()) {
                it.problem = "a hard link to " + link + ", which is not in the archive";
            } else {
                it = items_[first->second];
                const Entry& same = entries_[first->second];
                e.size = same.size, e.link = same.link, e.executable = same.executable, e.raised = same.raised;
            }
        }
        count(e, it.problem.empty() ? it.size : 0);
        // The last of two equal names wins, as when unpacking.
        if (const auto [old, added] = known_.emplace(path, items_.size()); !added) {
            entries_[old->second] = std::move(e);
            items_[old->second] = std::move(it);
        } else {
            entries_.push_back(std::move(e));
            items_.push_back(std::move(it));
        }
        return next;
    }

    std::vector<uint8_t> data_;
    Bytes file_;
    uint64_t limit_;
    static constexpr uint64_t most_numbers = 2'000'000;  // for the holes of all files, two for each
    uint64_t numbers_ = 0;
    std::vector<Item> items_;
    std::map<std::string, size_t> known_;
    Extra next_, all_;  // pax records for the next file and for all that follow
};

}  // namespace

bool packed_tar(Bytes start) {
    return (start.has(0, 2) && (start.u16(0) == 0x8b1f || start.u16(0) == 0x37fd)) || (start.has(0, 4) && (start.u32(0) == 0xfd2fb528 || (start.u32(0) & 0xfffffff0) == 0x184d2a50 || (start.u32(0) & 0xffffff) == 0x685a42)) ||
           (start.has(0, 262) && start.u32(257, true) == 0x75737461 && start.u8(261) == 'r');
}

std::vector<uint8_t> unpack(Bytes file, uint64_t limit) {
    if (file.has(0, 2) && file.u16(0) == 0x8b1f) return gunzip(file, limit);
    if (file.has(0, 2) && file.u16(0) == 0x37fd) return unxz(file, limit);
    if (file.has(0, 4) && (file.u32(0) == 0xfd2fb528 || (file.u32(0) & 0xfffffff0) == 0x184d2a50)) return unzstd(file, limit);
    if (file.has(0, 3) && file.u16(0) == 0x5a42 && file.u8(2) == 'h') return bunzip2(file, limit);
    if (file.has(0, 3) && file.u16(0) == 0x005d && file.u8(2) == 0) throw Unsupported("is packed with lzma");
    if (file.size() > limit) throw Damaged("unpacks to more than " + std::to_string(limit >> 20) + " MB");
    return {file.raw().begin(), file.raw().end()};
}

std::unique_ptr<Release> open_tar(Bytes file, uint64_t limit) { return std::make_unique<Tar>(unpack(file, limit), limit); }

}  // namespace rsb
