// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of an xz file one by one: checksums, block headers, stored pieces and the index.
#include <algorithm>

#include "check.hpp"
#include "inflate.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }
static void add(Data& to, const Data& from) { to.insert(to.end(), from.begin(), from.end()); }
static void fill(Data& d) { d.resize((d.size() + 3) / 4 * 4); }
static void add_crc(Data& d, size_t from) {
    const uint32_t crc = crc32(std::span<const uint8_t>(d).subspan(from));
    for (unsigned i = 0; i < 4; ++i) d.push_back(static_cast<uint8_t>(crc >> 8 * i));
}

// words() as xz packs it with --check=sha256 --lzma2=preset=9,lc=1,lp=2,pb=1
static const Data unusual{
    253, 55, 122, 88, 90, 0, 0, 10, 225, 251, 12, 161, 2, 0, 33, 1, 28, 0, 0, 0, 16, 207, 88, 204, 224, 11, 48, 2, 102, 64,
    0, 24, 8, 8, 136, 49, 201, 194, 180, 153, 243, 38, 108, 152, 86, 204, 15, 47, 164, 29, 230, 83, 39, 118, 215, 135, 153, 152, 175, 189,
    40, 132, 152, 207, 247, 136, 144, 151, 54, 48, 245, 101, 41, 134, 196, 2, 105, 173, 209, 5, 186, 114, 199, 5, 82, 36, 17, 36, 143, 149,
    53, 153, 54, 217, 89, 178, 144, 91, 2, 71, 125, 233, 196, 219, 225, 167, 30, 35, 215, 135, 74, 28, 20, 95, 232, 213, 226, 93, 200, 151,
    157, 69, 228, 188, 97, 39, 164, 184, 169, 126, 107, 94, 120, 92, 137, 95, 36, 112, 156, 96, 143, 185, 177, 23, 176, 187, 255, 72, 169, 79,
    69, 208, 195, 9, 14, 24, 75, 7, 222, 146, 193, 203, 126, 66, 227, 230, 107, 183, 173, 112, 232, 175, 154, 164, 93, 39, 150, 52, 19, 173,
    217, 132, 138, 4, 64, 237, 190, 210, 74, 139, 159, 170, 221, 224, 237, 52, 142, 204, 9, 62, 182, 24, 206, 81, 98, 186, 220, 232, 132, 77,
    165, 14, 31, 198, 24, 72, 83, 133, 10, 230, 74, 46, 49, 64, 210, 93, 254, 245, 14, 184, 252, 66, 112, 15, 244, 26, 145, 139, 179, 173,
    72, 47, 83, 95, 7, 153, 131, 66, 70, 250, 18, 81, 41, 37, 25, 37, 105, 224, 99, 116, 54, 148, 144, 167, 92, 113, 219, 7, 148, 27,
    62, 247, 163, 13, 69, 29, 227, 230, 84, 97, 69, 171, 61, 33, 152, 4, 225, 219, 30, 151, 188, 219, 31, 254, 86, 143, 239, 246, 238, 249,
    206, 168, 40, 224, 68, 246, 222, 116, 207, 58, 4, 1, 239, 231, 4, 209, 168, 135, 23, 39, 197, 36, 73, 142, 255, 228, 49, 152, 247, 222,
    220, 102, 20, 154, 102, 87, 188, 242, 223, 9, 200, 87, 140, 24, 86, 106, 172, 17, 35, 23, 123, 179, 173, 158, 203, 248, 234, 193, 241, 253,
    158, 81, 41, 194, 230, 128, 184, 202, 197, 134, 239, 246, 104, 8, 107, 242, 212, 199, 70, 62, 32, 77, 190, 153, 79, 15, 48, 254, 6, 108,
    26, 51, 162, 116, 164, 14, 221, 143, 62, 16, 142, 147, 35, 77, 176, 149, 83, 179, 106, 217, 79, 216, 3, 92, 176, 26, 153, 129, 113, 184,
    117, 81, 137, 65, 178, 23, 46, 176, 43, 185, 4, 59, 222, 194, 6, 147, 175, 233, 133, 247, 123, 65, 99, 103, 107, 111, 247, 141, 231, 199,
    1, 51, 128, 61, 97, 226, 158, 40, 214, 64, 225, 205, 117, 222, 133, 97, 169, 78, 171, 93, 96, 76, 46, 113, 161, 211, 156, 27, 186, 70,
    95, 161, 114, 8, 2, 141, 85, 234, 226, 181, 216, 127, 209, 195, 35, 133, 3, 149, 128, 198, 103, 96, 188, 154, 139, 117, 59, 182, 243, 200,
    254, 28, 99, 218, 116, 2, 96, 133, 215, 233, 17, 223, 40, 211, 0, 14, 140, 224, 31, 96, 195, 33, 30, 96, 84, 60, 243, 197, 238, 147,
    219, 106, 2, 59, 127, 18, 216, 90, 176, 7, 98, 221, 191, 144, 161, 117, 72, 150, 135, 219, 115, 110, 7, 125, 230, 57, 196, 134, 170, 197,
    172, 3, 7, 160, 86, 133, 148, 149, 144, 211, 178, 139, 50, 167, 39, 233, 213, 243, 185, 3, 126, 218, 179, 56, 154, 37, 43, 137, 80, 78,
    51, 198, 210, 230, 1, 132, 60, 164, 29, 23, 169, 118, 34, 251, 198, 223, 244, 97, 120, 152, 222, 17, 187, 207, 63, 74, 82, 65, 223, 100,
    190, 60, 66, 50, 90, 179, 83, 41, 201, 150, 185, 83, 174, 104, 217, 0, 0, 0, 134, 208, 117, 1, 182, 0, 159, 160, 6, 2, 115, 254,
    41, 194, 72, 41, 158, 131, 7, 91, 101, 116, 168, 95, 200, 152, 101, 95, 118, 179, 209, 185, 0, 1, 154, 5, 177, 22, 0, 0, 181, 152,
    45, 10, 182, 233, 223, 28, 2, 0, 0, 0, 0, 10, 89, 90};

// A block of an xz file. `packed` holds the pieces of LZMA2 without the zero behind them.
struct Block {
    Data packed, check;
    Data filter{0x21, 1, 0};  // LZMA2 and the size of its dictionary
    uint8_t flags = 0;
};
struct Changes {
    uint8_t blocks = 0, footer_mark = 'Y', mark = 0;
    uint32_t footer_size = 0;
};

static Data make_xz(uint8_t kind, const std::vector<Block>& blocks, const Changes& change = {}) {
    Data out{0xfd, '7', 'z', 'X', static_cast<uint8_t>('Z' + change.mark), 0, 0, kind};
    add_crc(out, 6);
    Data index{0, static_cast<uint8_t>(blocks.size() + change.blocks)};
    for (const Block& b : blocks) {
        Data header{0, b.flags};
        if (b.flags & 0x40) add(header, {0x81, 1});  // sizes, which nobody needs
        if (b.flags & 0x80) header.push_back(5);
        add(header, b.filter), fill(header);
        header[0] = static_cast<uint8_t>(header.size() / 4);
        add_crc(header, 0);
        add(out, header), add(out, b.packed), out.push_back(0), fill(out), add(out, b.check);
        add(index, {0x85, 1, 9});
    }
    fill(index), add_crc(index, 0), add(out, index);
    Maker footer;
    footer.put(0, index.size() / 4 - 1 + change.footer_size, 4), footer.put(4, 0, 1), footer.put(5, kind, 1);
    Data end = footer.data;
    add_crc(end, 0);
    std::rotate(end.begin(), end.end() - 4, end.end());
    add(end, {change.footer_mark, 'Z'}), add(out, end);
    return out;
}
static Data stored(uint8_t kind, const std::string& s) {
    Data out{kind, static_cast<uint8_t>((s.size() - 1) >> 8), static_cast<uint8_t>(s.size() - 1)};
    add(out, bytes(s));
    return out;
}
static Data unpacked(const Data& xz) { return unxz(Bytes(xz), 100000); }
static Data crc_of(const std::string& s) {
    Data out;
    add(out, bytes(s)), add_crc(out, 0);
    return {out.end() - 4, out.end()};
}
static const std::string content = "step back";
static const Data plain = stored(1, content);

static void checksums() {
    CHECK(unpacked(unusual) == bytes(words()));
    const Data sha{0xe2, 0x16, 0xa6, 0x48, 0x67, 0xed, 0xcf, 0x62, 0x54, 0xc4, 0x58, 0x45, 0x37, 0x7c, 0x64, 0x75,
                   0x41, 0x58, 0xc3, 0x04, 0xf7, 0xc6, 0x61, 0x17, 0xd2, 0x58, 0xba, 0xd8, 0x09, 0xc6, 0xf1, 0x76};
    // Nothing else notices a changed byte in a stored piece.
    for (const auto& [kind, check] : {std::pair<uint8_t, Data>{0, {}}, {1, crc_of(content)}, {10, sha}}) {
        CHECK(unpacked(make_xz(kind, {{plain, check}})) == bytes(content));
        if (kind) DAMAGED("xz checksum", unpacked(make_xz(kind, {{stored(1, "step bacK"), check}})));
    }
    // The padding of SHA-256 needs a block of its own from 56 bytes on.
    for (const auto& [size, hex] : {std::pair<size_t, std::string>{1, "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb"},
                                    {55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
                                    {56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
                                    {63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
                                    {64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
                                    {65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
                                    {119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb"},
                                    {120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c"},
                                    {1000, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"},
                                    {9000, "0598aa54768194ade580b9806ac98ace43a0310aeceae95762f62491625eee52"}}) {
        Data check;
        for (size_t i = 0; i < 64; i += 2) check.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
        CHECK(unpacked(make_xz(10, {{stored(1, std::string(size, 'a')), check}})) == Data(size, 'a'));
        check[31] ^= 1;
        DAMAGED("xz checksum", unpacked(make_xz(10, {{stored(1, std::string(size, 'a')), check}})));
    }
}

static void pieces() {
    CHECK(unpacked(make_xz(0, {{stored(1, "ab"), {}}, {stored(1, "cd"), {}}})) == bytes("abcd"));
    // The packed piece of the sample again, behind stored ones and with less forgotten in front of it.
    const Data piece(unusual.begin() + 24, unusual.begin() + 24 + 6 + 0x267);
    const auto again = [&](uint8_t kind, bool properties) {
        Data out = piece;
        out[0] = static_cast<uint8_t>(kind | (piece[0] & 0x1f));
        if (!properties) out.erase(out.begin() + 5);
        return out;
    };
    Data all = stored(1, "four");
    add(all, again(0xc0, true)), add(all, stored(2, "abc")), add(all, again(0xa0, false)), add(all, stored(2, std::string(300, 'x')));
    const std::string expected = "four" + words() + "abc" + words() + std::string(300, 'x');
    CHECK(unpacked(make_xz(1, {{all, crc_of(expected)}})) == bytes(expected));
    all = stored(1, "odd");
    add(all, again(0xe0, true));
    CHECK(unpacked(make_xz(1, {{all, crc_of("odd" + words())}})) == bytes("odd" + words()));

    for (const Data& wrong : {stored(2, "a"), stored(3, "a"), stored(0x7f, "a"), again(0xa0, false), again(0x80, false)})
        DAMAGED("impossible xz data", unpacked(make_xz(0, {{wrong, {}}})));
    // Properties and a new state, but nothing said that earlier output may be forgotten. And the other way round.
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{again(0xc0, true), {}}})));
    all = stored(1, "a");
    add(all, again(0x80, false));
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{all, {}}})));
    // Sizes that are one off.
    Data other = piece;
    for (const int unpacked_size : {-1, 1}) {
        other = piece, other[2] = static_cast<uint8_t>(other[2] + unpacked_size);
        DAMAGED("impossible xz data", unpacked(make_xz(0, {{other, {}}})));
    }
    other = piece, ++other[4], other.push_back(0);
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{other, {}}})));
    other = piece;
    for (const int properties : {225, 255, 44}) {  // the last one has lc 8 and lp 4
        other[5] = static_cast<uint8_t>(properties);
        DAMAGED("impossible xz data", unpacked(make_xz(0, {{other, {}}})));
    }
    other = piece, other[6] = 1;  // packed data starts with a zero
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{other, {}}})));
    DAMAGED("more than 0 MB", unxz(Bytes(make_xz(0, {{stored(1, "ab"), {}}, {stored(1, "cd"), {}}})), 3));
    CHECK(unxz(Bytes(make_xz(0, {{stored(1, "ab"), {}}, {stored(1, "cd"), {}}})), 4) == bytes("abcd"));
}

static void frames() {
    for (const int flags : {0x40, 0x80, 0xc0}) CHECK(unpacked(make_xz(0, {{plain, {}, {0x21, 1, 0}, static_cast<uint8_t>(flags)}})) == bytes(content));
    for (const int flags : {0x04, 0x20}) DAMAGED("impossible xz data", unpacked(make_xz(0, {{plain, {}, {0x21, 1, 0}, static_cast<uint8_t>(flags)}})));
    DAMAGED("other than LZMA2", unpacked(make_xz(0, {{plain, {}, {4, 0, 0x21, 1, 0}, 1}})));
    DAMAGED("other than LZMA2", unpacked(make_xz(0, {{plain, {}, {0x21, 1, 0, 4, 0}, 1}})));
    DAMAGED("other than LZMA2", unpacked(make_xz(0, {{plain, {}, {4, 0}, 0}})));
    Changes c;
    c.blocks = 1;
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{plain, {}}}, c)));
    c = {}, c.footer_mark = 'X';
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{plain, {}}}, c)));
    c = {}, c.footer_size = 1;
    DAMAGED("impossible xz data", unpacked(make_xz(0, {{plain, {}}}, c)));
    c = {}, c.mark = 1;
    DAMAGED("after the xz end", unpacked(make_xz(0, {{plain, {}}}, c)));
    CHECK(unpacked(make_xz(0, {})).empty());
}

int main() {
    checksums();
    pieces();
    frames();
    return result();
}
