// SPDX-License-Identifier: GPL-3.0-or-later
// The .xz file format 1.2 with LZMA2, which is all that common tools write.
#include <algorithm>
#include <array>
#include <bit>

#include "inflate.hpp"

namespace rsb {
namespace {

[[noreturn]] void broken() { throw Damaged("impossible xz data"); }

using Chance = uint16_t;  // of a zero bit, out of 2048
constexpr Chance even = 1024;

// The range decoder of LZMA.
class Range {
public:
    explicit Range(Bytes data) : data_(data.raw()) {
        if (data_.size() < 5 || data_[0]) broken();
        for (at_ = 1; at_ < 5; ++at_) code_ = code_ << 8 | data_[at_];
    }
    unsigned bit(Chance& zero) {
        fill();
        const uint32_t bound = (range_ >> 11) * zero;
        if (code_ < bound) {
            range_ = bound;
            zero = static_cast<Chance>(zero + ((2048 - zero) >> 5));
            return 0;
        }
        range_ -= bound, code_ -= bound;
        zero = static_cast<Chance>(zero - (zero >> 5));
        return 1;
    }
    uint32_t plain(unsigned count) {
        uint32_t v = 0;
        for (; count; --count) {
            fill();
            range_ >>= 1;
            const bool one = code_ >= range_;
            if (one) code_ -= range_;
            v = v << 1 | (one ? 1u : 0u);
        }
        return v;
    }
    // Highest bit first.
    template <size_t N>
    unsigned tree(std::array<Chance, N>& chances) {
        unsigned v = 1;
        while (v < N) v = v << 1 | bit(chances[v]);
        return v - static_cast<unsigned>(N);
    }
    bool finished() {
        fill();
        return code_ == 0 && at_ == data_.size();
    }

private:
    void fill() {
        if (range_ >> 24) return;
        if (at_ == data_.size()) broken();
        range_ <<= 8, code_ = code_ << 8 | data_[at_++];
    }
    std::span<const uint8_t> data_;
    size_t at_ = 0;
    uint32_t range_ = 0xffffffff, code_ = 0;
};

template <size_t N>
using Tree = std::array<Chance, N>;

struct Lengths {
    Chance over_8 = even, over_16 = even;
    std::array<Tree<8>, 16> low, middle;
    Tree<256> high;
    Lengths() {
        for (auto* part : {&low, &middle})
            for (auto& t : *part) t.fill(even);
        high.fill(even);
    }
    unsigned read(Range& in, unsigned place) {
        if (!in.bit(over_8)) return 2 + in.tree(low[place]);
        if (!in.bit(over_16)) return 10 + in.tree(middle[place]);
        return 18 + in.tree(high);
    }
};

class Lzma {
public:
    explicit Lzma(std::vector<uint8_t>& out) : out_(out) {}

    void forget_output() { start_ = out_.size(), known_ = true; }
    void properties(uint8_t packed) {
        if (packed >= 225) broken();
        lc_ = packed % 9, lp_ = packed / 9 % 5, pb_ = packed / 45;
        if (lc_ + lp_ > 4) broken();
        ready_ = true;
    }
    void forget_state() {
        if (!ready_) broken();
        model_ = {};
        literals_.assign(size_t{0x300} << (lc_ + lp_), even);
        fresh_ = true;
    }
    void copy(Bytes data) {
        if (!known_) broken();
        out_.insert(out_.end(), data.raw().begin(), data.raw().end());
    }

    void decode(Bytes data, size_t count) {
        if (!known_ || !fresh_) broken();
        Range in(data);
        const size_t end = out_.size() + count;
        while (out_.size() < end) step(in, end);
        if (!in.finished()) broken();
    }

private:
    struct Model {
        unsigned state = 0;
        std::array<uint32_t, 4> last{};  // earlier distances
        std::array<Tree<16>, 12> match, long_last;
        std::array<Chance, 12> repeated, not_first, not_second, not_third;
        std::array<Tree<64>, 4> slot;
        std::array<Chance, 128> middle;
        Tree<16> align;
        Lengths lengths, repeated_lengths;
        Model() {
            for (auto* part : {&match, &long_last})
                for (auto& t : *part) t.fill(even);
            for (auto* part : {&repeated, &not_first, &not_second, &not_third}) part->fill(even);
            for (auto& t : slot) t.fill(even);
            middle.fill(even), align.fill(even);
        }
    };

    void step(Range& in, size_t end) {
        Model& m = model_;
        const size_t position = out_.size() - start_;
        const unsigned place = static_cast<unsigned>(position) & ((1u << pb_) - 1), state = m.state;
        if (!in.bit(m.match[state][place])) return literal(in, position);

        unsigned length = 0;
        if (!in.bit(m.repeated[state])) {
            length = m.lengths.read(in, place);
            m.last = {distance(in, length), m.last[0], m.last[1], m.last[2]};
            m.state = state < 7 ? 7 : 10;
        } else if (!in.bit(m.not_first[state])) {
            if (!in.bit(m.long_last[state][place])) {
                m.state = state < 7 ? 9 : 11;
                return repeat(1, end);
            }
        } else {
            const size_t which = !in.bit(m.not_second[state]) ? 1 : !in.bit(m.not_third[state]) ? 2 : 3;
            std::rotate(m.last.begin(), m.last.begin() + static_cast<std::ptrdiff_t>(which),
                        m.last.begin() + static_cast<std::ptrdiff_t>(which) + 1);
        }
        if (!length) {
            length = m.repeated_lengths.read(in, place);
            m.state = state < 7 ? 8 : 11;
        }
        repeat(length, end);
    }

    void literal(Range& in, size_t position) {
        const unsigned before = position ? out_.back() : 0;
        const size_t set = ((position & ((size_t{1} << lp_) - 1)) << lc_) + (before >> (8 - lc_));
        Chance* const chances = &literals_[0x300 * set];
        unsigned v = 1;
        if (model_.state >= 7) {  // the byte that would have continued the match is a hint
            unsigned hint = at(model_.last[0]);
            while (v < 0x100) {
                hint <<= 1;
                const unsigned expected = hint & 0x100, bit = in.bit(chances[0x100 + expected + v]);
                v = v << 1 | bit;
                if (bit != expected >> 8) break;
            }
        }
        while (v < 0x100) v = v << 1 | in.bit(chances[v]);
        out_.push_back(static_cast<uint8_t>(v));
        unsigned& state = model_.state;
        state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
    }

    uint32_t distance(Range& in, unsigned length) {
        const unsigned slot = in.tree(model_.slot[std::min(length, 5u) - 2]);
        if (slot < 4) return slot;
        const unsigned low = slot / 2 - 1;
        const uint32_t base = (2 | (slot & 1)) << low;
        const auto reversed = [&](Chance* chances, unsigned count) {
            uint32_t v = 0;
            for (unsigned i = 0, node = 1; i < count; ++i) {
                const unsigned bit = in.bit(chances[node]);
                node = node << 1 | bit, v |= bit << i;
            }
            return v;
        };
        if (slot < 14) return base + reversed(&model_.middle[base - slot], low);
        const uint32_t high = in.plain(low - 4) << 4;
        return base + high + reversed(model_.align.data(), 4);
    }

    uint8_t at(uint32_t distance) const {
        if (distance >= out_.size() - start_) broken();
        return out_[out_.size() - distance - 1];
    }
    void repeat(unsigned length, size_t end) {
        const uint32_t distance = model_.last[0];
        if (length > end - out_.size()) broken();
        (void)at(distance);
        for (; length; --length) out_.push_back(out_[out_.size() - distance - 1]);
    }

    std::vector<uint8_t>& out_;
    size_t start_ = 0;  // earlier output is out of reach
    unsigned lc_ = 0, lp_ = 0, pb_ = 0;
    bool known_ = false, ready_ = false, fresh_ = false;
    Model model_;
    std::vector<Chance> literals_;
};

uint64_t crc64(std::span<const uint8_t> data) {
    static const auto table = [] {
        std::array<uint64_t, 256> t{};
        for (unsigned i = 0; i < 256; ++i) {
            uint64_t v = i;
            for (int k = 0; k < 8; ++k) v = v & 1 ? 0xc96c5795d7870f42u ^ (v >> 1) : v >> 1;
            t[i] = v;
        }
        return t;
    }();
    uint64_t v = ~uint64_t{0};
    for (const uint8_t b : data) v = table[(v ^ b) & 255] ^ (v >> 8);
    return ~v;
}

std::array<uint8_t, 32> sha256(std::span<const uint8_t> data) {
    static constexpr std::array<uint32_t, 64> steps{
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::array<uint32_t, 8> sum{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const auto block = [&](Bytes from) {
        std::array<uint32_t, 64> w;
        for (size_t i = 0; i < 16; ++i) w[i] = from.u32(4 * i, true);
        for (size_t i = 16; i < 64; ++i) {
            const uint32_t a = w[i - 15], b = w[i - 2];
            w[i] = w[i - 16] + w[i - 7] + (std::rotr(a, 7) ^ std::rotr(a, 18) ^ a >> 3) + (std::rotr(b, 17) ^ std::rotr(b, 19) ^ b >> 10);
        }
        auto [a, b, c, d, e, f, g, h] = sum;
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t one = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + steps[i] + w[i];
            const uint32_t two = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + one, d = c, c = b, b = a, a = one + two;
        }
        const std::array<uint32_t, 8> now{a, b, c, d, e, f, g, h};
        for (size_t i = 0; i < 8; ++i) sum[i] += now[i];
    };
    const Bytes all(data);
    const uint64_t whole = all.size() / 64 * 64, bits = all.size() * 8;
    for (uint64_t at = 0; at < whole; at += 64) block(all.part(at, 64));
    // The rest, a bit, zeros and the length fill one or two more blocks.
    std::array<uint8_t, 128> last{};
    const size_t rest = data.size() - static_cast<size_t>(whole), size = rest < 56 ? 64 : 128;
    std::ranges::copy(data.last(rest), last.begin());
    last[rest] = 0x80;
    for (size_t i = 0; i < 8; ++i) last[size - 1 - i] = static_cast<uint8_t>(bits >> 8 * i);
    for (size_t at = 0; at < size; at += 64) block(Bytes(std::span<const uint8_t>(last).subspan(at, 64)));
    std::array<uint8_t, 32> out;
    for (size_t i = 0; i < 32; ++i) out[i] = static_cast<uint8_t>(sum[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}

class Xz {
public:
    Xz(Bytes file, uint64_t limit) : f_(file), limit_(limit) {}

    std::vector<uint8_t> run() {
        out_.reserve(static_cast<size_t>(std::min(limit_, 4 * f_.size())));
        do {
            stream();
            while (at_ < f_.size() && f_.u8(at_) == 0) ++at_;  // padding between streams
        } while (at_ < f_.size());
        return std::move(out_);
    }

private:
    void checked(uint64_t from, uint64_t count) const {
        if (f_.u32(from + count) != crc32(f_.part(from, count).raw())) throw Damaged("xz checksum does not match");
    }

    static uint64_t number(Bytes from, uint64_t& at) {
        uint64_t v = 0;
        for (unsigned shift = 0; shift < 63; shift += 7) {
            const uint8_t b = from.u8(at++);
            v |= uint64_t{b & 0x7fu} << shift;
            if (!(b & 0x80)) return v;
        }
        broken();
    }

    void stream() {
        if (f_.u32(at_) != 0x587a37fd || f_.u16(at_ + 4) != 0x5a) throw Damaged("unknown data after the xz end");
        checked(at_ + 6, 2);
        const unsigned check = f_.u16(at_ + 6) >> 8;
        if (check > 15) broken();
        static constexpr std::array<uint8_t, 16> sizes{0, 4, 4, 4, 8, 8, 8, 16, 16, 16, 32, 32, 32, 64, 64, 64};
        at_ += 12;
        uint64_t blocks = 0;
        for (; f_.u8(at_); ++blocks) block(check, sizes[check]);

        // The index at the end shows that no block is missing.
        const uint64_t start = at_++;
        if (number(f_, at_) != blocks) broken();
        for (uint64_t i = 0; i < 2 * blocks; ++i) (void)number(f_, at_);
        at_ = padded(start);
        checked(start, at_ - start);
        at_ += 4;
        if (f_.u32(at_) != crc32(f_.part(at_ + 4, 6).raw())) throw Damaged("xz checksum does not match");
        if (f_.u16(at_ + 10) != 0x5a59 || (f_.u32(at_ + 4) + uint64_t{1}) * 4 != at_ - start) broken();
        at_ += 12;
    }

    uint64_t padded(uint64_t start) const { return start + (at_ - start + 3) / 4 * 4; }

    void block(unsigned check, unsigned check_size) {
        const uint64_t size = (f_.u8(at_) + uint64_t{1}) * 4;
        checked(at_, size - 4);
        const Bytes header = f_.part(at_, size - 4);
        const unsigned flags = header.u8(1);
        uint64_t at = 2;
        for (const unsigned known : {0x40u, 0x80u})
            if (flags & known) (void)number(header, at);
        if (flags & 0x3c) broken();
        if (flags & 3 || number(header, at) != 0x21) throw Unsupported("an xz filter other than LZMA2 is not supported");

        at_ += size;
        const uint64_t start = at_, from = out_.size();
        lzma2();
        at_ = padded(start);
        const auto made = std::span<const uint8_t>(out_).subspan(static_cast<size_t>(from));
        if ((check == 1 && f_.u32(at_) != crc32(made)) || (check == 4 && f_.u64(at_) != crc64(made)) ||
            (check == 10 && !std::ranges::equal(f_.part(at_, 32).raw(), sha256(made))))
            throw Damaged("xz checksum does not match");
        at_ += check_size;
    }

    void lzma2() {
        Lzma lzma(out_);
        while (const uint8_t kind = f_.u8(at_)) {
            if (kind > 2 && kind < 0x80) broken();
            const bool packed = kind >= 0x80;
            const uint64_t size = (packed ? (kind & 0x1fu) << 16 : 0u) + f_.u16(at_ + 1, true) + 1ull;
            if (size > limit_ - out_.size()) throw Damaged("unpacks to more than " + std::to_string(limit_ >> 20) + " MB");
            if (kind == 1 || kind >= 0xe0) lzma.forget_output();
            if (!packed) {
                lzma.copy(f_.part(at_ + 3, size));
                at_ += 3 + size;
                continue;
            }
            const uint64_t stored = f_.u16(at_ + 3, true) + 1ull;
            at_ += 5;
            if (kind >= 0xc0) lzma.properties(f_.u8(at_++));
            if (kind >= 0xa0) lzma.forget_state();
            lzma.decode(f_.part(at_, stored), static_cast<size_t>(size));
            at_ += stored;
        }
        ++at_;
    }

    Bytes f_;
    uint64_t limit_, at_ = 0;
    std::vector<uint8_t> out_;
};

}  // namespace

std::vector<uint8_t> unxz(Bytes file, uint64_t limit) { return Xz(file, limit).run(); }

}  // namespace rsb
