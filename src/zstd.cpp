// SPDX-License-Identifier: GPL-3.0-or-later
// Zstandard as described in RFC 8878, without dictionaries.
#include <algorithm>
#include <array>
#include <bit>

#include "inflate.hpp"

namespace rsb {
namespace {

[[noreturn]] void broken() { throw Damaged("impossible zstd data"); }

unsigned log2(uint32_t v) { return static_cast<unsigned>(std::bit_width(v)) - 1; }

// Bits from the end of the data to its start, the way they are written.
class Backwards {
public:
    explicit Backwards(Bytes data) : data_(data.raw()) {
        if (data_.empty() || !data_.back()) broken();  // the highest bit marks the end
        left_ = static_cast<int64_t>(8 * (data_.size() - 1) + log2(data_.back()));
    }
    // Zeros in front of the start.
    uint32_t peek(unsigned count) const {
        const int64_t from = left_ - count;
        const int64_t first = from >= 0 ? from / 8 : -((7 - from) / 8);
        uint64_t v = 0;
        for (int i = 0; i < 5; ++i)
            if (const int64_t at = first + i; at >= 0 && at < static_cast<int64_t>(data_.size()))
                v |= uint64_t{data_[static_cast<size_t>(at)]} << (8 * i);
        return static_cast<uint32_t>((v >> (from - 8 * first)) & ((uint64_t{1} << count) - 1));
    }
    void drop(unsigned count) { left_ -= count; }
    uint32_t take(unsigned count) {
        const uint32_t v = peek(count);
        drop(count);
        return v;
    }
    int64_t left() const { return left_; }

private:
    std::span<const uint8_t> data_;
    int64_t left_;
};

// Finite state entropy, the code behind weights, lengths and offsets.
struct States {
    struct Row {
        uint8_t symbol, bits;
        uint16_t base;
    };
    unsigned log = 0;
    std::vector<Row> rows;  // empty when there is no table yet

    void build(std::span<const int16_t> counts, unsigned accuracy) {
        log = accuracy;
        const uint32_t size = 1u << log, mask = size - 1, step = (size >> 1) + (size >> 3) + 3;
        rows.assign(size, {});
        std::vector<uint32_t> next(counts.size());
        uint32_t high = size, at = 0;
        for (size_t s = 0; s < counts.size(); ++s)
            if (counts[s] < 0) rows[--high].symbol = static_cast<uint8_t>(s), next[s] = 1;
        for (size_t s = 0; s < counts.size(); ++s) {
            if (counts[s] <= 0) continue;
            next[s] = static_cast<uint32_t>(counts[s]);
            for (int i = 0; i < counts[s]; ++i) {
                rows[at].symbol = static_cast<uint8_t>(s);
                do at = (at + step) & mask;
                while (at >= high);
            }
        }
        for (Row& r : rows) {
            const uint32_t n = next[r.symbol]++;
            r.bits = static_cast<uint8_t>(log - log2(n));
            r.base = static_cast<uint16_t>((n << r.bits) - size);
        }
    }

    void single(uint8_t symbol) { log = 0, rows = {{symbol, 0, 0}}; }

    // Reads the description of a table and returns its size in bytes.
    uint64_t read(Bytes from, unsigned most_log, size_t most_symbols) {
        uint64_t bit = 0;
        const auto peek = [&](unsigned count) {
            uint32_t v = 0;
            for (unsigned i = 0; i < 3; ++i)
                if (const uint64_t at = bit / 8 + i; at < from.size()) v |= uint32_t{from.u8(at)} << (8 * i);
            return (v >> (bit % 8)) & ((1u << count) - 1);
        };
        const unsigned accuracy = peek(4) + 5;
        bit += 4;
        if (accuracy > most_log) broken();
        std::vector<int16_t> counts;
        for (int32_t left = 1 << accuracy; left > 0;) {
            const unsigned bits = log2(static_cast<uint32_t>(left) + 1) + 1;
            const uint32_t half = (1u << (bits - 1)) - 1, spare = (1u << bits) - 2 - static_cast<uint32_t>(left);
            uint32_t v = peek(bits);
            if ((v & half) < spare) {
                v &= half, bit += bits - 1;
            } else {
                if (v > half) v -= spare;
                bit += bits;
            }
            const int32_t count = static_cast<int32_t>(v) - 1;
            left -= count < 0 ? 1 : count;
            counts.push_back(static_cast<int16_t>(count));
            for (uint32_t more = count ? 0 : 3; more == 3;) {
                more = peek(2), bit += 2;
                counts.insert(counts.end(), more, 0);
                if (counts.size() > most_symbols) broken();
            }
            if (left < 0 || counts.size() > most_symbols) broken();
        }
        const uint64_t used = (bit + 7) / 8;
        if (used > from.size()) broken();
        build(counts, accuracy);
        return used;
    }
};

class Reader {
public:
    Reader(const States& table, Backwards& in) : rows_(table.rows), at_(in.take(table.log)) {}
    unsigned symbol() const { return rows_[at_].symbol; }
    void next(Backwards& in) { at_ = rows_[at_].base + in.take(rows_[at_].bits); }

private:
    const std::vector<States::Row>& rows_;
    uint32_t at_;
};

struct Huffman {
    struct Row {
        uint8_t symbol, bits;
    };
    unsigned log = 0;
    std::vector<Row> rows;

    uint64_t read(Bytes from) {
        const unsigned first = from.u8(0);
        std::vector<uint8_t> weights;
        uint64_t used = 1;
        if (first >= 128) {
            const unsigned count = first - 127;
            for (unsigned i = 0; i < count; ++i) weights.push_back(from.u8(1 + i / 2) >> (i % 2 ? 0 : 4) & 15);
            used += (count + 1) / 2;
        } else {
            const Bytes packed = from.part(1, first);
            used += first;
            States table;
            const uint64_t start = table.read(packed, 6, 16);
            Backwards in(packed.part(start, packed.size() - start));
            // Two states take turns until the bits run out.
            Reader readers[2]{{table, in}, {table, in}};
            for (unsigned turn = 0;; turn ^= 1) {
                if (weights.size() > 253) broken();
                weights.push_back(static_cast<uint8_t>(readers[turn].symbol()));
                readers[turn].next(in);
                if (in.left() >= 0) continue;
                weights.push_back(static_cast<uint8_t>(readers[turn ^ 1].symbol()));
                break;
            }
        }
        build(weights);
        return used;
    }

    std::vector<uint8_t> decode(Bytes data, uint64_t count) const {
        std::vector<uint8_t> out(static_cast<size_t>(count));
        Backwards in(data);
        for (uint8_t& b : out) {
            const Row r = rows[in.peek(log)];
            b = r.symbol;
            in.drop(r.bits);
            if (in.left() < 0) broken();
        }
        if (in.left()) broken();
        return out;
    }

private:
    void build(std::vector<uint8_t>& weights) {
        uint32_t sum = 0;
        for (const uint8_t w : weights) {
            if (w > 11) broken();
            sum += w ? 1u << (w - 1) : 0;
        }
        if (!sum || sum >= 1u << 11) broken();
        log = log2(sum) + 1;
        const uint32_t rest = (1u << log) - sum;  // belongs to the last symbol, which is left out
        if (!std::has_single_bit(rest)) broken();
        weights.push_back(static_cast<uint8_t>(log2(rest) + 1));
        rows.clear();
        for (unsigned w = 1; w <= log; ++w)
            for (size_t s = 0; s < weights.size(); ++s)
                if (weights[s] == w) rows.insert(rows.end(), size_t{1} << (w - 1), {static_cast<uint8_t>(s), static_cast<uint8_t>(log + 1 - w)});
    }
};

struct Range {
    uint32_t base;
    uint8_t bits;
};
constexpr std::array<Range, 36> literal_lengths{{
    {0, 0},   {1, 0},   {2, 0},   {3, 0},   {4, 0},    {5, 0},    {6, 0},     {7, 0},     {8, 0},     {9, 0},      {10, 0},     {11, 0},
    {12, 0},  {13, 0},  {14, 0},  {15, 0},  {16, 1},   {18, 1},   {20, 1},    {22, 1},    {24, 2},    {28, 2},     {32, 3},     {40, 3},
    {48, 4},  {64, 6},  {128, 7}, {256, 8}, {512, 9},  {1024, 10}, {2048, 11}, {4096, 12}, {8192, 13}, {16384, 14}, {32768, 15}, {65536, 16}}};
// Codes below 32 stand for the lengths 3 to 34.
constexpr std::array<Range, 21> match_lengths{{{35, 1}, {37, 1}, {39, 1}, {41, 1}, {43, 2}, {47, 2}, {51, 3},
    {59, 3}, {67, 4}, {83, 4}, {99, 5}, {131, 7}, {259, 8}, {515, 9}, {1027, 10}, {2051, 11}, {4099, 12},
    {8195, 13}, {16387, 14}, {32771, 15}, {65539, 16}}};
constexpr std::array<int16_t, 36> usual_literals{4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2,
                                                 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
constexpr std::array<int16_t, 29> usual_offsets{1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1,
                                                1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};
constexpr std::array<int16_t, 53> usual_matches{1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};

constexpr uint64_t most_block = 1 << 17;

// The checksum of zstd, XXH64 with the seed 0.
uint64_t xxh64(std::span<const uint8_t> raw) {
    constexpr uint64_t a = 0x9e3779b185ebca87, b = 0xc2b2ae3d27d4eb4f, c = 0x165667b19e3779f9, d = 0x85ebca77c2b2ae63, e = 0x27d4eb2f165667c5;
    const Bytes data(raw);
    const auto round = [](uint64_t sum, uint64_t v) { return std::rotl(sum + v * b, 31) * a; };
    uint64_t at = 0, h = e;
    if (data.size() >= 32) {
        std::array<uint64_t, 4> v{a + b, b, 0, 0 - a};
        for (; data.size() - at >= 32; at += 32)
            for (size_t i = 0; i < 4; ++i) v[i] = round(v[i], data.u64(at + 8 * i));
        h = std::rotl(v[0], 1) + std::rotl(v[1], 7) + std::rotl(v[2], 12) + std::rotl(v[3], 18);
        for (const uint64_t x : v) h = (h ^ round(0, x)) * a + d;
    }
    h += data.size();
    for (; data.size() - at >= 8; at += 8) h = std::rotl(h ^ round(0, data.u64(at)), 27) * a + d;
    if (data.size() - at >= 4) h = std::rotl(h ^ data.u32(at) * a, 23) * b + c, at += 4;
    for (; at < data.size(); ++at) h = std::rotl(h ^ data.u8(at) * e, 11) * a;
    h = (h ^ h >> 33) * b;
    h = (h ^ h >> 29) * c;
    return h ^ h >> 32;
}

class Zstd {
public:
    Zstd(Bytes file, uint64_t limit) : f_(file), limit_(limit) {}

    std::vector<uint8_t> run() {
        out_.reserve(static_cast<size_t>(std::min(limit_, 4 * f_.size())));
        for (uint64_t at = 0; at < f_.size();) {
            const uint32_t magic = f_.u32(at);
            if ((magic & 0xfffffff0) == 0x184d2a50)  // notes for other programs
                at += 8ull + f_.u32(at + 4);
            else if (magic == 0xfd2fb528)
                at = frame(at + 4);
            else
                throw Damaged("unknown data after the zstd end");
        }
        return std::move(out_);
    }

private:
    uint64_t frame(uint64_t at) {
        const unsigned flags = f_.u8(at++);
        if (flags & 8) broken();
        const bool single = flags & 0x20;
        if (!single) ++at;  // window size
        static constexpr std::array<uint8_t, 4> dictionary{0, 1, 2, 4}, size{0, 2, 4, 8};
        for (unsigned i = 0; i < dictionary[flags & 3]; ++i)
            if (f_.u8(at++)) throw Unsupported("zstd with a dictionary is not supported");
        at += single && flags < 0x40 ? 1 : size[flags >> 6];

        start_ = out_.size();
        last_ = {1, 4, 8};
        huffman_ = {}, literals_ = {}, offsets_ = {}, matches_ = {};
        for (bool last = false; !last;) {
            const uint32_t header = f_.u16(at) | uint32_t{f_.u8(at + 2)} << 16, count = header >> 3;
            at += 3;
            last = header & 1;
            if (count > most_block) broken();
            const unsigned kind = header >> 1 & 3;
            if (kind < 2) room(count);
            if (kind == 0) {
                const auto raw = f_.part(at, count).raw();
                out_.insert(out_.end(), raw.begin(), raw.end());
            } else if (kind == 1) {
                out_.insert(out_.end(), count, f_.u8(at));
            } else if (kind == 2) {
                block(f_.part(at, count));
            } else {
                broken();
            }
            at += kind == 1 ? 1 : count;
        }
        if (flags & 4) {
            if (f_.u32(at) != static_cast<uint32_t>(xxh64(std::span(out_).subspan(start_)))) throw Damaged("zstd checksum does not match");
            at += 4;
        }
        if (at > f_.size()) throw Damaged("ends too early");
        return at;
    }

    void room(uint64_t count) const {
        if (count > limit_ - out_.size()) throw Damaged("unpacks to more than " + std::to_string(limit_ >> 20) + " MB");
    }

    // Bytes that appear in the block as they are. Returns the place after them.
    uint64_t literals(Bytes b, std::vector<uint8_t>& out) {
        const unsigned first = b.u8(0), kind = first & 3, format = first >> 2 & 3;
        if (kind < 2) {
            const unsigned header = format == 1 ? 2 : format == 3 ? 3 : 1;
            uint64_t count = 0;
            for (unsigned i = 0; i < header; ++i) count |= uint64_t{b.u8(i)} << (8 * i);
            count >>= header == 1 ? 3 : 4;
            if (count > most_block) broken();
            if (kind == 1) {
                out.assign(static_cast<size_t>(count), b.u8(header));
                return header + 1ull;
            }
            const auto raw = b.part(header, count).raw();
            out.assign(raw.begin(), raw.end());
            return header + count;
        }
        const unsigned header = format < 2 ? 3 : format + 2, bits = format < 2 ? 10 : format == 2 ? 14 : 18;
        uint64_t sizes = 0;
        for (unsigned i = 0; i < header; ++i) sizes |= uint64_t{b.u8(i)} << (8 * i);
        const uint64_t mask = (uint64_t{1} << bits) - 1, count = sizes >> 4 & mask, stored = sizes >> (4 + bits) & mask;
        if (count > most_block) broken();
        Bytes data = b.part(header, stored);
        if (kind == 2) {
            const uint64_t used = huffman_.read(data);
            data = data.part(used, data.size() - used);
        }
        if (huffman_.rows.empty()) broken();
        if (format == 0) {
            out = huffman_.decode(data, count);
        } else {
            const uint64_t part = (count + 3) / 4;
            if (3 * part > count) broken();
            uint64_t at = 6;
            for (unsigned i = 0; i < 4; ++i) {
                const uint64_t size = i < 3 ? data.u16(2 * i) : data.size() - at;
                const auto piece = huffman_.decode(data.part(at, size), i < 3 ? part : count - 3 * part);
                out.insert(out.end(), piece.begin(), piece.end());
                at += size;
            }
        }
        return header + stored;
    }

    void block(Bytes b) {
        std::vector<uint8_t> text;
        uint64_t at = literals(b, text);
        uint32_t count = b.u8(at++);
        if (count == 255)
            count = b.u16(at) + 0x7f00u, at += 2;
        else if (count > 127)
            count = (count - 128) << 8 | b.u8(at++);

        size_t next = 0;
        const auto copy = [&](size_t length) {
            if (length > text.size() - next) broken();
            room(length);
            const auto from = text.begin() + static_cast<std::ptrdiff_t>(next);
            out_.insert(out_.end(), from, from + static_cast<std::ptrdiff_t>(length));
            next += length;
        };
        const size_t before = out_.size();
        if (count) {
            const unsigned modes = b.u8(at++);
            if (modes & 3) broken();
            at += table(literals_, modes >> 6, b, at, 9, 6, usual_literals);
            at += table(offsets_, modes >> 4 & 3, b, at, 8, 5, usual_offsets);
            at += table(matches_, modes >> 2 & 3, b, at, 9, 6, usual_matches);
            Backwards in(b.part(at, b.size() - at));
            Reader literal(literals_, in), offset(offsets_, in), match(matches_, in);
            for (uint32_t i = 0; i < count; ++i) {
                if (offset.symbol() > 31 || literal.symbol() >= literal_lengths.size() ||
                    match.symbol() >= 32 + match_lengths.size())
                    broken();
                const uint64_t distance = (uint64_t{1} << offset.symbol()) + in.take(offset.symbol());
                const Range m = match.symbol() < 32 ? Range{match.symbol() + 3, 0} : match_lengths[match.symbol() - 32];
                const uint32_t length = m.base + in.take(m.bits);
                const Range l = literal_lengths[literal.symbol()];
                const uint32_t plain = l.base + in.take(l.bits);
                if (i + 1 < count) literal.next(in), match.next(in), offset.next(in);
                if (in.left() < 0) broken();
                copy(plain);
                repeat(from(distance, plain), length);
                if (out_.size() - before > most_block) broken();
            }
            if (in.left()) broken();
        } else if (at != b.size()) {
            broken();
        }
        copy(text.size() - next);
        if (out_.size() - before > most_block) broken();
    }

    // Distances 1 to 3 stand for one of the last three.
    uint64_t from(uint64_t distance, uint32_t plain) {
        if (distance > 3) {
            last_ = {distance - 3, last_[0], last_[1]};
            return last_[0];
        }
        const size_t which = static_cast<size_t>(distance) - (plain ? 1 : 0);
        if (which == 3) {
            last_ = {last_[0] - 1, last_[0], last_[1]};
        } else {
            const auto first = last_.begin(), it = first + static_cast<std::ptrdiff_t>(which);
            std::rotate(first, it, it + 1);
        }
        return last_[0];
    }

    void repeat(uint64_t distance, uint32_t length) {
        if (!distance || distance > out_.size() - start_) broken();
        room(length);
        for (; length; --length) out_.push_back(out_[out_.size() - static_cast<size_t>(distance)]);
    }

    template <size_t N>
    static uint64_t table(States& t, unsigned mode, Bytes b, uint64_t at, unsigned most_log, unsigned usual_log,
                          const std::array<int16_t, N>& usual) {
        if (mode == 0) return t.build(usual, usual_log), 0;
        if (mode == 1) return t.single(b.u8(at)), 1;
        if (mode == 2) return t.read(b.part(at, b.size() - at), most_log, 53);
        if (t.rows.empty()) broken();
        return 0;
    }

    Bytes f_;
    uint64_t limit_;
    std::vector<uint8_t> out_;
    size_t start_ = 0;  // of this frame
    std::array<uint64_t, 3> last_{};
    Huffman huffman_;
    States literals_, offsets_, matches_;
};

}  // namespace

std::vector<uint8_t> unzstd(Bytes file, uint64_t limit) { return Zstd(file, limit).run(); }

}  // namespace rsb
