// SPDX-License-Identifier: GPL-3.0-or-later
// Deflate as described in RFC 1951.
#include "inflate.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace rsb {
namespace {

class Bits {
public:
    explicit Bits(Bytes data) : data_(data.raw()) {}

    // Next bits without using them up, zeros past the end.
    uint32_t peek(unsigned count) {
        while (held_ < count) {
            if (next_ < data_.size()) hold_ |= uint64_t{data_[next_]} << held_;
            ++next_;
            held_ += 8;
        }
        return static_cast<uint32_t>(hold_ & ((uint64_t{1} << count) - 1));
    }
    void drop(unsigned count) {
        hold_ >>= count;
        held_ -= count;
        // Whole bytes still held were not really read yet.
        if (used() > data_.size()) throw Damaged("packed data ends too early");
    }
    uint32_t take(unsigned count) {
        const uint32_t v = peek(count);
        drop(count);
        return v;
    }
    void align() { drop(held_ % 8); }
    uint64_t size() const { return data_.size(); }
    uint64_t used() const { return next_ - held_ / 8; }

private:
    std::span<const uint8_t> data_;
    size_t next_ = 0;
    uint64_t hold_ = 0;
    unsigned held_ = 0;
};

class Code {
public:
    explicit Code(std::span<const uint8_t> lengths) {
        std::array<uint16_t, 16> count{}, next{};
        for (const uint8_t l : lengths) ++count[l];
        count[0] = 0;
        int room = 1;
        for (unsigned l = 1; l < 16; ++l) {
            room = room * 2 - count[l];
            if (room < 0) throw Damaged("impossible deflate code");
            next[l] = static_cast<uint16_t>((next[l - 1] + count[l - 1]) << 1);
        }
        while (longest_ && !count[longest_]) --longest_;
        table_.assign(size_t{1} << longest_, 0);
        for (size_t s = 0; s < lengths.size(); ++s) {
            const unsigned l = lengths[s];
            if (!l) continue;
            unsigned code = next[l]++, turned = 0;
            for (unsigned i = 0; i < l; ++i) turned |= ((code >> i) & 1) << (l - 1 - i);
            for (unsigned i = turned; i < table_.size(); i += 1u << l)
                table_[i] = static_cast<uint16_t>(s << 4 | l);
        }
    }
    unsigned read(Bits& in) const {
        const uint16_t e = table_[in.peek(longest_)];
        if (!(e & 15)) throw Damaged("unused deflate code");
        in.drop(e & 15);
        return e >> 4;
    }

private:
    unsigned longest_ = 15;
    std::vector<uint16_t> table_;
};

constexpr std::array<uint16_t, 29> length_base{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<uint8_t, 29> length_bits{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                              2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<uint16_t, 30> distance_base{1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                 33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<uint8_t, 30> distance_bits{0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

std::pair<Code, Code> fixed_codes() {
    std::array<uint8_t, 288> l{};
    for (unsigned i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    std::array<uint8_t, 30> d{};
    d.fill(5);
    return {Code(l), Code(d)};
}

std::pair<Code, Code> sent_codes(Bits& in) {
    const unsigned literals = in.take(5) + 257, distances = in.take(5) + 1, sent = in.take(4) + 4;
    if (literals > 286 || distances > 30) throw Damaged("impossible deflate code");
    static constexpr std::array<uint8_t, 19> order{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<uint8_t, 19> small{};
    for (unsigned i = 0; i < sent; ++i) small[order[i]] = static_cast<uint8_t>(in.take(3));
    const Code lengths_code(small);
    std::vector<uint8_t> lengths;
    while (lengths.size() < literals + distances) {
        const unsigned s = lengths_code.read(in);
        if (s < 16) {
            lengths.push_back(static_cast<uint8_t>(s));
            continue;
        }
        if (s == 16 && lengths.empty()) throw Damaged("impossible deflate code");
        const uint8_t value = s == 16 ? lengths.back() : uint8_t{0};
        const unsigned times = s == 16 ? 3 + in.take(2) : s == 17 ? 3 + in.take(3) : 11 + in.take(7);
        lengths.insert(lengths.end(), times, value);
    }
    if (lengths.size() != literals + distances) throw Damaged("impossible deflate code");
    const std::span<const uint8_t> all(lengths);
    return {Code(all.first(literals)), Code(all.subspan(literals))};
}

}  // namespace

namespace {

std::vector<uint8_t> unpack(Bits& in, uint64_t limit) {
    std::vector<uint8_t> out;
    // Programs rarely shrink to less than a quarter. Growing step by step
    // would need the memory twice.
    out.reserve(static_cast<size_t>(std::min(limit, 4 * in.size())));
    for (bool last = false; !last;) {
        last = in.take(1);
        const unsigned kind = in.take(2);
        if (kind == 3) throw Damaged("unknown deflate block");
        if (kind == 0) {
            in.align();
            const unsigned length = in.take(16);
            if (in.take(16) != (length ^ 0xffff)) throw Damaged("deflate block length does not match");
            for (unsigned i = 0; i < length; ++i) {
                if (out.size() == limit) return out;
                out.push_back(static_cast<uint8_t>(in.take(8)));
            }
            continue;
        }
        static const auto fixed = fixed_codes();
        const auto sent = kind == 1 ? std::nullopt : std::optional(sent_codes(in));
        const auto& [literal, distance] = sent ? *sent : fixed;
        for (;;) {
            if (out.size() == limit) return out;
            const unsigned s = literal.read(in);
            if (s < 256) {
                out.push_back(static_cast<uint8_t>(s));
                continue;
            }
            if (s == 256) break;
            if (s > 285) throw Damaged("impossible deflate length");
            const unsigned length = length_base[s - 257] + in.take(length_bits[s - 257]);
            const unsigned d = distance.read(in);
            if (d > 29) throw Damaged("impossible deflate distance");
            const size_t back = distance_base[d] + in.take(distance_bits[d]);
            if (back > out.size()) throw Damaged("deflate distance before the start");
            for (unsigned i = 0; i < length && out.size() < limit; ++i) out.push_back(out[out.size() - back]);
        }
    }
    return out;
}

}  // namespace

std::vector<uint8_t> inflate(Bytes packed, uint64_t limit, uint64_t* used) {
    Bits in(packed);
    auto out = unpack(in, limit);
    if (used) *used = in.used();
    return out;
}

std::vector<uint8_t> unzlib(Bytes packed, uint64_t limit) {
    if (packed.size() < 2) throw Damaged("ends too early");
    uint64_t used = 0;
    // One byte more than allowed, so that the end is reached.
    auto out = inflate(packed.part(2, packed.size() - 2), limit + 1, &used);
    if (out.size() > limit) throw Damaged("unpacks to more than expected");
    uint32_t a = 1, b = 0;
    for (const uint8_t v : out) a = (a + v) % 65521, b = (b + a) % 65521;
    if (packed.u32(2 + used, true) != (b << 16 | a)) throw Damaged("zlib checksum does not match");
    return out;
}

uint32_t crc32(std::span<const uint8_t> data) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k) v = v & 1 ? 0xedb88320u ^ (v >> 1) : v >> 1;
            t[i] = v;
        }
        return t;
    }();
    uint32_t v = 0xffffffff;
    for (const uint8_t b : data) v = table[(v ^ b) & 255] ^ (v >> 8);
    return ~v;
}

}  // namespace rsb
