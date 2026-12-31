// SPDX-License-Identifier: GPL-3.0-or-later
// The bzip2 format, version "h", as common tools write it.
#include <algorithm>
#include <array>
#include <utility>

#include "inflate.hpp"

namespace rsb {
namespace {

[[noreturn]] void broken() { throw Damaged("impossible bzip2 data"); }

class Bits {
public:
    explicit Bits(Bytes data) : data_(data.raw()) {}
    uint32_t take(unsigned count) {  // highest bit first, up to 24
        while (have_ < count) {
            if (at_ == data_.size()) throw Damaged("ends too early");
            held_ = held_ << 8 | data_[at_++], have_ += 8;
        }
        have_ -= count;
        return static_cast<uint32_t>(held_ >> have_ & ((uint64_t{1} << count) - 1));
    }
    void align() { have_ -= have_ % 8; }
    bool finished() const { return at_ == data_.size() && have_ == 0; }

private:
    std::span<const uint8_t> data_;
    size_t at_ = 0;
    uint64_t held_ = 0;
    unsigned have_ = 0;
};

// Codes sorted by their length, as in deflate, but with lengths up to 20.
struct Codes {
    std::array<uint32_t, 22> first{}, start{}, count{};
    std::vector<uint16_t> symbols;

    explicit Codes(const std::vector<uint8_t>& lengths) {
        for (const uint8_t l : lengths) ++count[l];
        uint32_t code = 0, place = 0;
        for (size_t l = 1; l <= 20; ++l) {
            first[l] = code, start[l] = place;
            code += count[l], place += count[l];
            if (code > 1u << l) broken();
            code <<= 1;
            for (size_t s = 0; s < lengths.size(); ++s)
                if (lengths[s] == l) symbols.push_back(static_cast<uint16_t>(s));
        }
    }
    unsigned read(Bits& in) const {
        uint32_t code = 0;
        for (size_t l = 1; l <= 20; ++l) {
            code = code << 1 | in.take(1);
            if (code - first[l] < count[l]) return symbols[start[l] + code - first[l]];
        }
        broken();
    }
};

uint32_t checksum(const std::vector<uint8_t>& data, size_t from) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            t[i] = i << 24;
            for (int bit = 0; bit < 8; ++bit) t[i] = t[i] << 1 ^ (t[i] >> 31 ? 0x04c11db7u : 0u);
        }
        return t;
    }();
    uint32_t sum = ~0u;
    for (size_t i = from; i < data.size(); ++i) sum = sum << 8 ^ table[sum >> 24 ^ data[i]];
    return ~sum;
}

void block(Bits& in, uint32_t most, std::vector<uint8_t>& out, uint64_t limit) {
    if (in.take(1)) throw Unsupported("bzip2 with shuffled blocks is not supported");
    const uint32_t origin = in.take(24);
    const uint32_t groups = in.take(16);
    std::vector<uint8_t> order;  // bytes that appear, the one used last in front
    for (unsigned g = 0; g < 16; ++g) {
        if (!(groups >> (15 - g) & 1)) continue;
        const uint32_t used = in.take(16);
        for (unsigned i = 0; i < 16; ++i)
            if (used >> (15 - i) & 1) order.push_back(static_cast<uint8_t>(16 * g + i));
    }
    if (order.empty()) broken();
    const unsigned tables = in.take(3), choices = in.take(15);
    if (tables < 2 || tables > 6 || !choices) broken();
    std::vector<uint8_t> choice, recent;
    for (unsigned t = 0; t < tables; ++t) recent.push_back(static_cast<uint8_t>(t));
    for (unsigned i = 0; i < choices; ++i) {
        unsigned at = 0;
        while (in.take(1))
            if (++at >= tables) broken();
        std::rotate(recent.begin(), recent.begin() + at, recent.begin() + at + 1);
        choice.push_back(recent[0]);
    }
    const unsigned end = static_cast<unsigned>(order.size()) + 1;
    std::vector<Codes> codes;
    for (unsigned t = 0; t < tables; ++t) {
        std::vector<uint8_t> lengths;
        int length = static_cast<int>(in.take(5));
        for (unsigned s = 0; s <= end; ++s) {
            for (;;) {
                if (length < 1 || length > 20) broken();
                if (!in.take(1)) break;
                length += in.take(1) ? -1 : 1;
            }
            lengths.push_back(static_cast<uint8_t>(length));
        }
        codes.emplace_back(lengths);
    }
    std::vector<uint32_t> cells;  // the byte in the lowest 8 bits, later the way back above it
    uint64_t run = 0, weight = 1;
    for (size_t part = 0, left = 0;; --left) {
        if (!left) {
            if (part == choice.size()) broken();
            left = 50, ++part;
        }
        const unsigned s = codes[choice[part - 1]].read(in);
        if (s < 2) {  // zeros and ones of a number that counts repeats
            if (weight > 2 * uint64_t{most}) broken();
            run += weight << s, weight <<= 1;
            continue;
        }
        if (run > most - cells.size()) broken();
        cells.insert(cells.end(), static_cast<size_t>(run), order[0]);
        run = 0, weight = 1;
        if (s == end) break;
        if (cells.size() == most) broken();
        std::rotate(order.begin(), order.begin() + s - 1, order.begin() + s);
        cells.push_back(order[0]);
    }
    if (origin >= cells.size()) broken();
    std::array<uint32_t, 256> next{};
    for (const uint32_t c : cells) ++next[c];
    uint32_t sum = 0;
    for (uint32_t& n : next) sum += std::exchange(n, sum);
    for (uint32_t i = 0; i < cells.size(); ++i) cells[next[cells[i] & 255]++] |= i << 8;
    uint32_t at = cells[origin] >> 8;
    unsigned same = 0;
    int last = -1;
    for (size_t i = 0; i < cells.size(); ++i) {
        const uint8_t b = static_cast<uint8_t>(cells[at]);
        at = cells[at] >> 8;
        const size_t count = same == 4 ? b : 1;
        if (count > limit - out.size()) throw Damaged("unpacks to more than " + std::to_string(limit >> 20) + " MB");
        if (same == 4) {  // after four equal bytes comes the number of more
            out.insert(out.end(), count, static_cast<uint8_t>(last));
            same = 0, last = -1;
            continue;
        }
        out.push_back(b);
        same = b == last ? same + 1 : 1, last = b;
    }
}

}  // namespace

std::vector<uint8_t> bunzip2(Bytes file, uint64_t limit) {
    Bits in(file);
    std::vector<uint8_t> out;
    do {
        if (in.take(24) != 0x425a68) throw Damaged("unknown data after the bzip2 end");
        const uint32_t level = in.take(8) - '0';
        if (level < 1 || level > 9) broken();
        uint32_t all = 0;
        for (;;) {
            // One after the other, because the order within one expression is left to the compiler.
            uint64_t mark = in.take(24);
            mark = mark << 24 | in.take(24);
            uint32_t said = in.take(16);
            said = said << 16 | in.take(16);
            if (mark == 0x177245385090) {
                if (said != all) throw Damaged("bzip2 checksum does not match");
                break;
            }
            if (mark != 0x314159265359) broken();
            const size_t before = out.size();
            block(in, 100'000 * level, out, limit);
            const uint32_t real = checksum(out, before);
            if (real != said) throw Damaged("bzip2 checksum does not match");
            all = (all << 1 | all >> 31) ^ real;
        }
        in.align();
    } while (!in.finished());
    return out;
}

}  // namespace rsb
