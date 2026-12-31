// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.hpp"
#include "deflate_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }
static std::unique_ptr<Release> open(const std::vector<TarItem>& items) { return open_tar(make_gz(make_tar(items))); }

static void set(Data& tar, size_t at, const std::string& s, size_t header = 0) {
    std::copy(s.begin(), s.end(), tar.begin() + static_cast<std::ptrdiff_t>(at));
    seal_tar(tar, header);
}

static void gzip() {
    const Data tar = make_tar({{"a", bytes("hello")}}), gz = make_gz(tar);
    CHECK(open_tar(gz)->read(0) == bytes("hello"));

    // Every optional header field at once.
    Data full(gz.begin(), gz.begin() + 10);
    full[3] = 2 | 4 | 8 | 16;
    for (const int b : {3, 0, 120, 121, 122, 110, 0, 99, 0, 1, 2}) full.push_back(static_cast<uint8_t>(b));
    full.insert(full.end(), gz.begin() + 10, gz.end());
    CHECK(open_tar(full)->read(0) == bytes("hello"));

    // Cut in two parts, with an empty one between them and padding at the end.
    Data parts;
    for (const Data& part : {make_gz({tar.begin(), tar.begin() + 700}), make_gz({}), make_gz({tar.begin() + 700, tar.end()}), Data(100)})
        parts.insert(parts.end(), part.begin(), part.end());
    CHECK(open_tar(parts)->read(0) == bytes("hello"));

    Data bad = gz;
    bad.push_back('x');
    DAMAGED("", open_tar(bad));
    bad.push_back('y');
    DAMAGED("after the gzip end", open_tar(bad));
    bad = gz;
    bad.insert(bad.end(), {0, 0, 0, 'x'});  // zeros, but not only zeros
    DAMAGED("after the gzip end", open_tar(bad));
    bad = gz, bad[600] ^= 1;
    DAMAGED("checksum", open_tar(bad));
    bad = gz, bad[bad.size() - 1] = 1;
    DAMAGED("gzip size", open_tar(bad));
    bad = gz, bad[2] = 7;
    DAMAGED("unknown kind of gzip", open_tar(bad));
    for (size_t n = 0; n < gz.size(); n += 7) DAMAGED("", open_tar({gz.begin(), gz.begin() + static_cast<long>(n)}));

    DAMAGED("more than 0 MB", open_tar(gz, tar.size() - 1));
    CHECK(open_tar(gz, tar.size())->entries().size() == 1);
    DAMAGED("more than 0 MB", open_tar(parts, tar.size() - 1));
    CHECK(open_tar(parts, tar.size())->entries().size() == 1);
    DAMAGED("does not contain a tar", open_tar(make_gz(bytes("just one packed file"))));
    DAMAGED("does not contain a tar", open_tar(make_gz(Data(2000, 'x'))));
    DAMAGED("does not contain a tar", open_tar(make_gz({})));
}

static void names() {
    const std::string longer = "app-1.2/" + std::string(200, 'n');
    auto r = open({{"./app-1.2/", {}, '5'}, {"./app-1.2//bin/./tool", bytes("x")}, {"app-1.2/old-folder/", {}},
                   {"app-1.2/link", {}, '2', "bin/tool"}, {"app-1.2/pipe", {}, '6'}, {"app-1.2/hard", {}, '1', "app-1.2/bin/tool"}});
    CHECK(r->entries().size() == 3);
    CHECK(r->entries()[0].path == "app-1.2/bin/tool");
    CHECK(r->entries()[1].link == "bin/tool");
    CHECK(r->entries()[2].size == 1);
    CHECK(r->read(2) == bytes("x"));

    // Three ways to write a long name, and none of them reaches the next file.
    r = open({pax("path", longer), {"short", bytes("1")}, {"next", bytes("2")}});
    CHECK(r->entries()[0].path == longer);
    CHECK(r->entries()[1].path == "next");
    r = open({{"././@LongLink", bytes(longer + '\0'), 'L'}, {"././@LongLink", bytes("far/away"), 'K'}, {"short", {}, '2', "x"}, {"next", {}}});
    CHECK(r->entries()[0].path == longer);
    CHECK(r->entries()[0].link == "far/away");
    CHECK(r->entries()[1].path == "next");
    Data tar = make_tar({{"file", bytes("1")}});
    std::fill_n(tar.begin() + 345, 155, uint8_t{'p'});
    seal_tar(tar, 0);
    CHECK(open_tar(make_gz(tar))->entries()[0].path == std::string(155, 'p') + "/file");
    // GNU tar keeps times in the same place.
    std::copy_n("ustar  ", 8, tar.begin() + 257);
    seal_tar(tar, 0);
    CHECK(open_tar(make_gz(tar))->entries()[0].path == "file");

    r = open({pax("path", "all", 'g'), {"a", bytes("1")}, pax("path", ""), {"b", bytes("2")}});
    CHECK(r->entries()[0].path == "all");
    CHECK(r->entries()[1].path == "b");

    // The last of two equal names wins, but a hard link made before keeps its content.
    r = open({{"a", bytes("old")}, {"b", {}, '1', "a"}, {"a", bytes("new")}});
    CHECK(r->entries().size() == 2);
    CHECK(r->read(0) == bytes("new"));
    CHECK(r->read(1) == bytes("old"));
}

static void contents() {
    CHECK(open_tar(make_gz(make_tar({{"a", bytes("hello")}}, false)))->read(0) == bytes("hello"));
    // But a longer name with no file behind it can only be half an archive.
    DAMAGED("ends too early", open_tar(make_gz(make_tar({{"a", bytes("hello")}, pax("path", "b")}, false))));
    DAMAGED("ends too early", open_tar(make_gz(make_tar({{"a", bytes("hello")}, {"././@LongLink", bytes("b"), 'L'}}, false))));
    // The size as a pax record and as a binary number.
    Data tar = make_tar({pax("size", "5"), {"a", bytes("hello")}});
    std::fill_n(tar.begin() + 1024 + 124, 11, uint8_t{'0'});
    seal_tar(tar, 1024);
    CHECK(open_tar(make_gz(tar))->read(0) == bytes("hello"));
    tar = make_tar({{"a", bytes("hello")}});
    std::fill_n(tar.begin() + 124, 12, uint8_t{0});
    tar[124] = 0x80, tar[135] = 5;
    seal_tar(tar, 0);
    CHECK(open_tar(make_gz(tar))->read(0) == bytes("hello"));
    tar[124] = 0xff;
    seal_tar(tar, 0);
    DAMAGED("impossible number", open_tar(make_gz(tar)));
    tar[124] = 0x80, tar[126] = 1;
    seal_tar(tar, 0);
    DAMAGED("impossible number", open_tar(make_gz(tar)));

    tar = make_tar({{"a", bytes("hello")}, {"b", {}}});
    tar[1024 + 3] ^= 1;
    DAMAGED("header checksum", open_tar(make_gz(tar)));
    tar = make_tar({{"a", Data(600)}});
    tar.resize(1000);
    DAMAGED("ends too early", open_tar(make_gz(tar)));

    tar = make_tar({{"a", {}}, {"b", {}}, {"c", {}, '1', "a"}});
    std::ranges::copy(bytes("0000755"), tar.begin() + 100);
    seal_tar(tar, 0);
    const auto modes = open_tar(make_gz(tar));
    CHECK(modes->entries()[0].executable && !modes->entries()[1].executable && modes->entries()[2].executable);

    for (const std::string mode : {"0000100", "0000010", "0000001"}) {  // for the owner, the group or all others
        set(tar, 100, mode);
        CHECK(open_tar(make_gz(tar))->entries()[0].executable);
    }

    // What cannot be read is named instead of guessed.
    const auto r = open({{"b", {}, '1', "a"}, {"e", bytes("x")}});
    CHECK(r->entries().size() == 2);
    DAMAGED("not in the archive", r->read(0));
    CHECK(r->read(1) == bytes("x"));
    DAMAGED("extended tar header", open({{"pax", bytes("9 path=a"), 'x'}, {"a", {}}}));
    DAMAGED("extended tar header", open({{"pax", bytes("999999999999999999999999 path=a\n"), 'x'}, {"a", {}}}));
    DAMAGED("extended tar header", open({{"pax", bytes("0 path=a\n"), 'x'}, {"a", {}}}));
    DAMAGED("one part of a larger", open({{"a", bytes("x"), 'M'}}));
}

// Headers as other programs write them, and as none should.
static void headers() {
    // Very old programs added the bytes up as numbers with a sign.
    Data tar = make_tar({{"caf\xc3\xa9", bytes("x")}});
    int sum = 0;
    for (size_t i = 0; i < 512; ++i) sum += i >= 148 && i < 156 ? ' ' : static_cast<int8_t>(tar[i]);
    for (size_t i = 6; i-- > 0; sum /= 8) tar[148 + i] = static_cast<uint8_t>('0' + sum % 8);
    CHECK(open_tar(make_gz(tar))->entries().size() == 1);
    tar[153] ^= 1;
    DAMAGED("does not contain a tar", open_tar(make_gz(tar)));

    // Numbers of several bytes, and signs that are no digits.
    tar = make_tar({{"a", Data(300, 'x')}});
    set(tar, 124, std::string("\x80\0\0\0\0\0\0\0\0\0\x01\x2c", 12));
    CHECK(open_tar(make_gz(tar))->entries()[0].size == 300);
    for (const std::string wrong : {"00000000009", "0000000000/", "-0000000001"}) {
        set(tar, 124, wrong + '\0');
        DAMAGED("impossible number", open_tar(make_gz(tar)));
    }
    set(tar, 124, "       454 \0");
    CHECK(open_tar(make_gz(tar))->entries()[0].size == 300);

    // The zeros at the end may be shorter than a block.
    tar = make_tar({{"a", bytes("x")}}, false);
    tar.resize(tar.size() + 100);
    CHECK(open_tar(make_gz(tar))->entries().size() == 1);
    tar.back() = 1;
    DAMAGED("", open_tar(make_gz(tar)));

    for (const std::string wrong : {"12", "9x", "5xa=b\n", "4 a\n", "2 \n", "3 \n", "9 a=b\n", "7 a=bcd\n", "6 a=b\n1"})
        DAMAGED("extended tar header", open({{"pax", bytes(wrong), 'x'}, {"a", {}}}));
    for (const std::string wrong : {"5x", "x", "-5", "99999999999999999999", "18446744073709551616"})
        DAMAGED("impossible number", open({pax("size", wrong), {"a", bytes("hello")}}));

    // A size for all files is not one for the headers between them.
    tar = make_tar({pax("size", "5", 'g'), {"././@LongLink", bytes("a longer name"), 'L'}, {"x", bytes("hello")}, pax("path", "b"), {"x", bytes("world")}});
    const auto r = open_tar(make_gz(tar));
    CHECK(r->entries().size() == 2 && r->entries()[0].path == "a longer name" && r->read(0) == bytes("hello"));
    CHECK(r->entries()[1].path == "b" && r->read(1) == bytes("world"));
}

// Links and devices have nothing behind their header, even when it names a size.
static void without_content() {
    for (const char kind : {'1', '2', '3', '4', '5', '6'}) {
        Data tar = make_tar({{"a", bytes("x")}, {"other", {}, kind, "a"}, {"next", bytes("n")}});
        set(tar, 1024 + 124, "00000001000", 1024);
        const auto r = open_tar(make_gz(tar));
        const bool link = kind == '1' || kind == '2';
        CHECK(r->entries().size() == (link ? 3u : 2u) && r->entries().back().path == "next" && r->read(r->entries().size() - 1) == bytes("n"));
    }
    // The name of the archive, and the list of a folder in a backup.
    CHECK(open({{"a volume", {}, 'V'}, {"folder", bytes("Ya\0"), 'D'}, {"a", bytes("x")}})->entries().size() == 1);
    const auto r = open({{"a", {}, '1', "gone"}, {"b", {}, '1', "gone"}, {"c", {}, '2', "a"}, {"d", {}, '2', "a"}});
    CHECK(r->entries().size() == 4);
    for (const Entry& e : r->entries()) CHECK(e.same == no_entry);
    // A second name for a link is a link too.
    const auto two = open({{"a", {}, '2', "x"}, {"b", {}, '1', "a"}});
    CHECK(two->entries()[1].link == "x" && two->entries()[1].same == no_entry);
}

// Files with holes, in the four ways GNU tar has written them.
static void holes() {
    Data whole(30);
    std::ranges::copy(bytes("abcde"), whole.begin() + 10);
    std::ranges::copy(bytes("fg"), whole.begin() + 20);
    const auto together = [](std::vector<TarItem> lines, TarItem file) {  // one pax header with every line
        TarItem all{"pax", {}, 'x'};
        for (const TarItem& l : lines) all.data.insert(all.data.end(), l.data.begin(), l.data.end());
        return std::vector<TarItem>{all, std::move(file), {"next", bytes("n")}};
    };
    const auto check = [&](const std::unique_ptr<Release>& r, const std::string& name) {
        CHECK(r->entries().size() == 2);
        CHECK(r->entries()[0].path == name);
        CHECK(r->entries()[0].size == 30);
        CHECK(r->read(0) == whole);
        CHECK(r->read(0, 12) == Data(whole.begin(), whole.begin() + 12));
        CHECK(r->read(1) == bytes("n"));
    };
    check(open(together({pax("GNU.sparse.size", "30"), pax("GNU.sparse.numblocks", "2"), pax("GNU.sparse.offset", "10"),
                         pax("GNU.sparse.numbytes", "5"), pax("GNU.sparse.offset", "20"), pax("GNU.sparse.numbytes", "2")},
                        {"a", bytes("abcdefg")})), "a");
    check(open(together({pax("GNU.sparse.size", "30"), pax("GNU.sparse.name", "real"), pax("GNU.sparse.map", "10,5,20,2")},
                        {"GNUSparseFile.0/real", bytes("abcdefg")})), "real");
    Data listed = bytes("2\n10\n5\n20\n2\n");
    listed.resize(512);
    std::ranges::copy(bytes("abcdefg"), std::back_inserter(listed));
    const std::vector<TarItem> newest{pax("GNU.sparse.major", "1"), pax("GNU.sparse.name", "real"), pax("GNU.sparse.realsize", "30")};
    check(open(together(newest, {"GNUSparseFile.0/real", listed})), "real");
    listed[0] = '9';
    DAMAGED("tar archive", open(together(newest, {"GNUSparseFile.0/real", listed})));

    // In the header, with one piece there and one in a block behind it.
    Data tar = make_tar({{"a", bytes("abcdefg"), 'S'}, {"next", bytes("n")}});
    const auto octal = [&](size_t at, size_t value) {
        for (size_t i = 11; i-- > 0; value /= 8) tar[at + i] = static_cast<uint8_t>('0' + value % 8);
    };
    tar.insert(tar.begin() + 512, 512, uint8_t{0});
    octal(386, 10), octal(398, 5), octal(483, 30), octal(512, 20), octal(524, 2);
    tar[482] = 1;
    seal_tar(tar, 0);
    check(open_tar(make_gz(tar)), "a");
    octal(398, 6);
    seal_tar(tar, 0);
    DAMAGED("list of holes", open_tar(make_gz(tar)));

    // 26 pieces: 4 in the header, 21 in the block behind it and one in the next.
    std::string content;
    for (char c = 'a'; c <= 'z'; ++c) content += c;
    tar = make_tar({{"a", bytes(content), 'S'}, {"next", bytes("n")}});
    tar.insert(tar.begin() + 512, 1024, uint8_t{0});
    for (size_t i = 0; i < 26; ++i) {
        const size_t at = i < 4 ? 386 + 24 * i : i < 25 ? 512 + 24 * (i - 4) : 1024;
        octal(at, 1000 + 3 * i), octal(at + 12, 1);
    }
    octal(483, 1100);
    tar[482] = tar[512 + 504] = 1;
    seal_tar(tar, 0);
    Data spread(1100);
    for (size_t i = 0; i < 26; ++i) spread[1000 + 3 * i] = static_cast<uint8_t>('a' + i);
    const auto many = open_tar(make_gz(tar));
    CHECK(many->entries().size() == 2 && many->read(0) == spread && many->read(1) == bytes("n"));

    // A list that just fills its block.
    std::string full = "13\n";
    for (int i = 0; i < 26; ++i) {
        const std::string number = i == 24 ? "10" : i == 25 ? "5" : "0";
        full += std::string((i < 15 ? 19 : 18) - number.size(), '0') + number + "\n";
    }
    CHECK(full.size() == 512);
    Data first = whole;
    std::fill(first.begin() + 15, first.end(), uint8_t{0});
    CHECK(open(together(newest, {"x", bytes(full + "abcde")}))->read(0) == first);

    for (const std::string wrong : {"40,0", "28,5", "31,0", "10", "1,8"})
        DAMAGED("list of holes", open(together({pax("GNU.sparse.size", "30"), pax("GNU.sparse.map", wrong)}, {"a", bytes("abcdefg")})));

    CHECK(open(together({pax("GNU.sparse.size", "30")}, {"a", {}}))->read(0) == Data(30));
    const auto huge = open(together({pax("GNU.sparse.size", "9999999999999")}, {"a", {}}));
    DAMAGED("more than 2048 MB", huge->read(0));
    CHECK(huge->read(1) == bytes("n"));
}

// Small archives that claim a lot: names and contents that many files share.
static void shared() {
    CHECK(open({pax("linkpath", std::string(4096, 'a'), 'g'), {"l", {}, '2', "x"}})->entries()[0].link.size() == 4096);
    DAMAGED("name far too long", open({pax("linkpath", std::string(4097, 'a'), 'g'), {"l", {}, '2', "x"}}));

    const auto files = [](int count) {
        std::vector<TarItem> all{pax("GNU.sparse.size", std::to_string(1 << 30)), {"a", {}}};
        for (int i = 1; i < count; ++i) all.push_back({"b" + std::to_string(i), {}, '1', "a"});
        return all;
    };
    CHECK(open(files(16))->entries().size() == 16);
    DAMAGED("16 GB", open(files(17)));
}

// Tools that pack with several processors at once put a note in front of every zstd frame.
static void zstd_with_notes() {
    const Data tar = make_tar({{"a", bytes("hello")}});
    const size_t block = tar.size() << 3 | 1;  // the last block, not packed
    Data file{0x50, 0x2a, 0x4d, 0x18, 4, 0, 0, 0, 1, 2, 3, 4, 0x28, 0xb5, 0x2f, 0xfd, 0, 0x58};
    for (int shift = 0; shift < 24; shift += 8) file.push_back(static_cast<uint8_t>(block >> shift));
    file.insert(file.end(), tar.begin(), tar.end());
    CHECK(packed_tar(Bytes(file)) && open_tar(file)->read(0) == bytes("hello"));
}

int main() {
    zstd_with_notes();
    shared();
    holes();
    gzip();
    names();
    contents();
    headers();
    without_content();
    // How many packed bytes were read, which finds the end of a gzip part.
    uint64_t used = 0;
    Data more = dynamic_block;
    more.resize(more.size() + 9);
    (void)inflate(Bytes(more), 100000, &used);
    CHECK(used == dynamic_block.size());
    return result();
}
