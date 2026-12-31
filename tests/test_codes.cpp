// SPDX-License-Identifier: GPL-3.0-or-later
// Every length and distance that deflate and zstd have a code for. The tables here are
// computed from the rules in RFC 1951 and RFC 8878 and not copied from the program.
#include <algorithm>
#include <array>

#include "check.hpp"
#include "inflate.hpp"
#include "samples.hpp"

using namespace rsb;

struct Range {
    uint32_t base;
    unsigned bits;
};
static std::vector<Range> ranges(uint32_t base, const std::vector<unsigned>& bits) {
    std::vector<Range> out;
    for (const unsigned b : bits) out.push_back({base, b}), base += 1u << b;
    return out;
}
static Data noise(size_t size) {
    Data out(size);
    uint32_t v = 1;
    for (uint8_t& b : out) v = v * 1103515245 + 12345, b = static_cast<uint8_t>(v >> 16);
    return out;
}
static void repeat(Data& out, size_t distance, size_t length) {
    for (; length; --length) out.push_back(out[out.size() - distance]);
}

// Lowest bit first, but codes with their highest bit first.
class Forwards {
public:
    void put(uint32_t v, unsigned count) {
        for (unsigned i = 0; i < count; ++i, ++used_) {
            if (used_ % 8 == 0) data.push_back(0);
            data.back() = static_cast<uint8_t>(data.back() | (v >> i & 1) << used_ % 8);
        }
    }
    void code(uint32_t v, unsigned count) {
        while (count--) put(v >> count & 1, 1);
    }
    Data data;

private:
    size_t used_ = 0;
};

static void fixed_deflate() {
    std::vector<unsigned> bits;
    for (unsigned c = 0; c < 28; ++c) bits.push_back(c < 8 ? 0 : (c - 4) / 4);
    auto lengths = ranges(3, bits);
    lengths.push_back({258, 0});
    bits.clear();
    for (unsigned c = 0; c < 30; ++c) bits.push_back(c < 4 ? 0 : c / 2 - 1);
    const auto distances = ranges(1, bits);

    Forwards out;
    Data expected = noise(40000);
    out.put(0, 3), out.put(0, 5);
    out.put(40000, 16), out.put(~40000u & 0xffff, 16);
    out.data.insert(out.data.end(), expected.begin(), expected.end());
    out.put(1, 1), out.put(1, 2);
    const auto copy = [&](unsigned l, uint32_t more_length, unsigned d, uint32_t more_distance) {
        const unsigned s = 257 + l;
        s < 280 ? out.code(s - 256, 7) : out.code(0xc0 + s - 280, 8);
        out.put(more_length, lengths[l].bits), out.code(d, 5), out.put(more_distance, distances[d].bits);
        repeat(expected, distances[d].base + more_distance, lengths[l].base + more_length);
    };
    for (unsigned l = 0; l < 29; ++l)
        for (const uint32_t more : {0u, l == 27 ? 30u : (1u << lengths[l].bits) - 1}) copy(l, more, 20, 5);
    for (unsigned d = 0; d < 30; ++d)
        for (const uint32_t more : {0u, (1u << distances[d].bits) - 1}) copy(7, 0, d, more);
    for (const unsigned literal : {0u, 143u, 144u, 255u}) {
        literal < 144 ? out.code(0x30 + literal, 8) : out.code(0x190 + literal - 144, 9);
        expected.push_back(static_cast<uint8_t>(literal));
    }
    out.code(0, 7);
    CHECK(inflate(Bytes(out.data), 1 << 20) == expected);
}

// 16 symbols with codes of 1 to 15 bits, and the end among them.
static void long_deflate_codes() {
    const auto pack = [](unsigned literals, unsigned distances, unsigned spare) {
        Forwards out;
        out.put(1, 1), out.put(2, 2), out.put(literals - 257, 5), out.put(distances - 1, 5), out.put(15, 4);
        // 13 lengths of 4 bits and 6 of 5 bits, in the order of the RFC.
        const auto small = [](unsigned s) { return s < 13 ? 4u : 5u; };
        for (const unsigned s : {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15}) out.put(small(s), 3);
        const auto put = [&](unsigned s) { out.code(s < 13 ? s : 26 + s - 13, small(s)); };
        for (unsigned s = 1; s < 16; ++s) put(s);  // symbols 0 to 14
        put(18), out.put(127, 7), put(18), out.put(256 - 15 - 138 - 11, 7);
        put(15);  // 256
        for (unsigned i = 257; i < literals; ++i) put(0);
        for (unsigned i = 0; i < distances; ++i) put(i < 2 ? 1 : 0);
        const auto code = [&](unsigned s) { s < 15 ? out.code((1u << (s + 1)) - 2, s + 1) : out.code(0x7fff, 15); };
        for (unsigned s = 0; s < 15; ++s) code(s);
        code(15 + spare);
        return out.data;
    };
    Data expected;
    for (uint8_t s = 0; s < 15; ++s) expected.push_back(s);
    for (const unsigned literals : {257u, 286u})
        for (const unsigned distances : {2u, 30u}) CHECK(inflate(Bytes(pack(literals, distances, 0)), 100) == expected);
    DAMAGED("impossible deflate code", inflate(Bytes(pack(287, 2, 0)), 100));
    DAMAGED("impossible deflate code", inflate(Bytes(pack(257, 31, 0)), 100));
}

// The fields of a zstd bit stream in the order they are read, from the end to the start.
static Data backwards(const std::vector<std::pair<uint32_t, unsigned>>& fields) {
    std::vector<bool> bits{true};
    for (const auto& [v, count] : fields)
        for (unsigned i = count; i-- > 0;) bits.push_back(v >> i & 1);
    Data out((bits.size() + 7) / 8);
    for (size_t i = 0; i < bits.size(); ++i) {
        const size_t place = bits.size() - 1 - i;
        out[place / 8] = static_cast<uint8_t>(out[place / 8] | bits[i] << place % 8);
    }
    return out;
}
static void join(Data& to, const Data& from) { to.insert(to.end(), from.begin(), from.end()); }
static void add_block(Data& to, unsigned kind, const Data& body, bool last) {
    const size_t v = body.size() << 3 | kind << 1 | last;
    for (int i = 0; i < 3; ++i) to.push_back(static_cast<uint8_t>(v >> 8 * i));
    join(to, body);
}
static const Data frame{0x28, 0xb5, 0x2f, 0xfd, 0, 0x58};

static void zstd_sequences() {
    std::vector<unsigned> bits(16, 0), more_bits(32, 0);
    for (const unsigned b : {1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}) bits.push_back(b);
    for (const unsigned b : {1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}) more_bits.push_back(b);
    const auto literals = ranges(0, bits), matches = ranges(3, more_bits);
    const Data start = noise(131072);
    const auto check = [&](unsigned l, uint32_t more_l, unsigned o, uint32_t more_o, unsigned m, uint32_t more_m) {
        const uint32_t plain = literals[l].base + more_l, length = matches[m].base + more_m;
        Data body;
        for (const uint32_t b : {(plain & 15) << 4 | 0xd, plain >> 4 & 255, plain >> 12}) body.push_back(static_cast<uint8_t>(b));  // one byte many times
        join(body, {'z', 1, 0x54, static_cast<uint8_t>(l), static_cast<uint8_t>(o), static_cast<uint8_t>(m)});
        join(body, backwards({{more_o, o}, {more_m, matches[m].bits}, {more_l, literals[l].bits}}));
        Data file = frame, expected = start;
        add_block(file, 0, start, false), add_block(file, 2, body, true);
        expected.resize(expected.size() + plain, 'z');
        repeat(expected, (1u << o) + more_o - 3, length);
        return unzstd(Bytes(file), 1 << 20) == expected;
    };
    for (unsigned l = 0; l < literals.size(); ++l)
        for (const uint32_t more : {0u, (1u << literals[l].bits) - 1}) CHECK(l == 35 && more ? check(l, 60000, 10, 0, 0, 0) : check(l, more, 10, 0, 0, 0));
    for (unsigned m = 0; m < matches.size(); ++m)
        for (const uint32_t more : {0u, (1u << matches[m].bits) - 1}) CHECK(m == 52 && more ? check(3, 0, 10, 1, m, 65000) : check(3, 0, 10, 1, m, more));
    for (unsigned o = 2; o < 17; ++o)
        for (const uint32_t more : {0u, (1u << o) - 1}) CHECK(check(1, 0, o, more, 2, 0));
}

// Weights that are written as they are: 3, 2, 1 and, left out, another 1.
static void zstd_weights() {
    const std::vector<std::pair<uint32_t, unsigned>> codes{{1, 1}, {1, 2}, {0, 3}, {1, 3}};
    std::vector<std::pair<uint32_t, unsigned>> fields;
    Data expected;
    for (unsigned i = 0; i < 40; ++i) expected.push_back(static_cast<uint8_t>(i * i % 7 % 4)), fields.push_back(codes[expected.back()]);
    const auto file = [&](const Data& weights) {
        Data packed = weights;
        join(packed, backwards(fields));
        const size_t v = 2 | 40 << 4 | packed.size() << 14;
        Data body{static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v >> 16)}, out = frame;
        join(body, packed), body.push_back(0);
        add_block(out, 2, body, true);
        return out;
    };
    CHECK(unzstd(Bytes(file({130, 0x32, 0x10})), 1000) == expected);
    DAMAGED("impossible zstd data", unzstd(Bytes(file({130, 0x32, 0x30})), 1000));  // the sum leaves no single symbol
    DAMAGED("impossible zstd data", unzstd(Bytes(file({130, 0xc2, 0x10})), 1000));
    DAMAGED("impossible zstd data", unzstd(Bytes(file({130, 0, 0})), 1000));
}

// One block with `more.size()` sequences that all have the same three codes. `more` has the bits for each distance.
static Data same_codes(unsigned l, unsigned o, unsigned m, const std::vector<uint32_t>& more, uint32_t plain) {
    Data body;
    for (const uint32_t b : {(plain & 15) << 4 | 0xd, plain >> 4 & 255, plain >> 12}) body.push_back(static_cast<uint8_t>(b));
    body.push_back('z');
    const size_t n = more.size();
    if (n < 128)
        body.push_back(static_cast<uint8_t>(n));
    else if (n < 0x7f00)
        body.push_back(static_cast<uint8_t>((n >> 8) + 128)), body.push_back(static_cast<uint8_t>(n));
    else
        join(body, {255, static_cast<uint8_t>(n - 0x7f00), static_cast<uint8_t>((n - 0x7f00) >> 8)});
    join(body, {0x54, static_cast<uint8_t>(l), static_cast<uint8_t>(o), static_cast<uint8_t>(m)});
    std::vector<std::pair<uint32_t, unsigned>> fields;
    for (const uint32_t v : more) fields.push_back({v, o});
    join(body, backwards(fields));
    return body;
}

static void zstd_repeats() {
    const Data start = noise(5000);
    for (const size_t n : {127u, 128u, 255u, 256u, 1000u, 0x7effu, 0x7f00u, 0x8001u})
        for (const unsigned l : {0u, 1u}) {
            std::vector<uint32_t> more(n);
            for (size_t i = 0; i < n; ++i) more[i] = i * i / 7 % 3 == 0;
            const auto plain = static_cast<uint32_t>(l * n);
            if (plain + 3 * n > 131072) continue;
            Data expected = start;
            // Values 2 and 3 name one of the last three distances. Without a literal in between they move on by one.
            std::vector<size_t> last{1, 4, 8};
            for (uint32_t& v : more) {
                if (!l && last[0] == 1) v = 0;  // there is no distance 0
                expected.resize(expected.size() + l, 'z');
                const size_t which = 1 + v + (l ? 0 : 1);
                const size_t distance = which < 3 ? last[which] : last[0] - 1;
                if (which < 3) last.erase(last.begin() + static_cast<std::ptrdiff_t>(which));
                last.insert(last.begin(), distance), last.resize(3);
                repeat(expected, distance, 3);
            }
            Data file = frame;
            add_block(file, 0, start, false), add_block(file, 2, same_codes(l, 1, 0, more, plain), true);
            CHECK(unzstd(Bytes(file), 1 << 20) == expected);
        }
    Data file = frame;
    add_block(file, 2, same_codes(1, 5, 0, {0}, 1), true);
    DAMAGED("impossible zstd data", unzstd(Bytes(file), 1000));  // from before the start
    // Not even from the frame in front of it.
    Data two = frame;
    add_block(two, 0, start, true), join(two, file);
    DAMAGED("impossible zstd data", unzstd(Bytes(two), 10000));
}

// The forms of a frame and of the bytes that a block has as they are.
static void zstd_frames() {
    const Data text = noise(300);
    for (int flags = 0; flags < 256; ++flags) {
        Data file{0x28, 0xb5, 0x2f, 0xfd, static_cast<uint8_t>(flags)};
        const bool single = flags & 0x20;
        const size_t dictionary = std::array<size_t, 4>{0, 1, 2, 4}[flags & 3], size = flags >> 6 ? size_t{1} << (flags >> 6) : single;
        file.resize(file.size() + (single ? 0 : 1) + dictionary + size);
        const size_t named = file.size() - size - 1;
        add_block(file, 0, text, false), add_block(file, 1, {7}, true);
        file[file.size() - 4] = static_cast<uint8_t>(9 << 3 | 1 << 1 | 1);  // nine times the 7
        if (flags & 4) join(file, {0x41, 0xb9, 0x3b, 0xdf});  // from another program
        if (flags & 8) {
            DAMAGED("impossible zstd data", unzstd(Bytes(file), 1000));
            continue;
        }
        Data expected = text;
        expected.resize(309, 7);
        CHECK(unzstd(Bytes(file), 1000) == expected);
        if (flags & 4) {
            Data wrong = file;
            wrong.back() ^= 1;
            DAMAGED("zstd checksum does not match", unzstd(Bytes(wrong), 1000));
        }
        // Notes for other programs, and another frame.
        for (const uint8_t kind : {uint8_t{0x50}, uint8_t{0x5f}}) {
            Data more = file, twice = expected;
            join(more, {kind, 0x2a, 0x4d, 0x18, 3, 0, 0, 0, 1, 2, 3}), join(more, file), join(twice, expected);
            CHECK(unzstd(Bytes(more), 1000) == twice);
        }
        if (dictionary) {
            file[named] = 1;
            DAMAGED("dictionary", unzstd(Bytes(file), 1000));
        }
    }
    DAMAGED("after the zstd end", unzstd(Bytes(Data{0x60, 0x2a, 0x4d, 0x18, 0, 0, 0, 0}), 1000));
    for (const size_t size : {0u, 1u, 31u, 32u, 4095u, 4096u, 100000u, 131072u})
        for (const unsigned format : {0u, 1u, 3u}) {
            const unsigned header = format == 1 ? 2 : format == 3 ? 3 : 1;
            if (size >> (header == 1 ? 5 : header == 2 ? 12 : 20)) continue;
            const Data plain = noise(size);
            const size_t v = size << (header == 1 ? 3 : 4) | format << 2;
            Data body, file = frame;
            for (unsigned i = 0; i < header; ++i) body.push_back(static_cast<uint8_t>(v >> 8 * i));
            join(body, plain), body.push_back(0);
            if (body.size() > 131072) continue;
            add_block(file, 2, body, true);
            CHECK(unzstd(Bytes(file), 1 << 20) == plain);
        }
}

int main() {
    fixed_deflate();
    long_deflate_codes();
    zstd_sequences();
    zstd_weights();
    zstd_repeats();
    zstd_frames();
    return result();
}
