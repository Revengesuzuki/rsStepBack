// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.hpp"
#include "deflate_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }
static std::unique_ptr<Release> open(const std::vector<TarItem>& items) { return open_tar(make_gz(make_tar(items))); }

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
    bad = gz, bad[600] ^= 1;
    DAMAGED("checksum", open_tar(bad));
    bad = gz, bad[bad.size() - 1] = 1;
    DAMAGED("gzip size", open_tar(bad));
    bad = gz, bad[2] = 7;
    DAMAGED("unknown kind of gzip", open_tar(bad));
    for (size_t n = 0; n < gz.size(); n += 7) DAMAGED("", open_tar({gz.begin(), gz.begin() + static_cast<long>(n)}));

    DAMAGED("more than 0 MB", open_tar(gz, tar.size() - 1));
    CHECK(open_tar(gz, tar.size())->entries().size() == 1);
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

int main() {
    shared();
    holes();
    gzip();
    names();
    contents();
    // How many packed bytes were read, which finds the end of a gzip part.
    uint64_t used = 0;
    Data more = dynamic_block;
    more.resize(more.size() + 9);
    (void)inflate(Bytes(more), 100000, &used);
    CHECK(used == dynamic_block.size());
    return result();
}
