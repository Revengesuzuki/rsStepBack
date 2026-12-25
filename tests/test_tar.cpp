// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.hpp"
#include "deflate_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }
static std::unique_ptr<Release> open(const std::vector<TarItem>& items) { return open_tar_gz(make_gz(make_tar(items))); }
static TarItem pax(const std::string& key, const std::string& value, char kind = 'x') {
    const std::string line = " " + key + "=" + value + "\n";
    size_t length = line.size() + 1;
    while (std::to_string(length).size() + line.size() != length) ++length;
    return {"pax", bytes(std::to_string(length) + line), kind};
}

static void gzip() {
    const Data tar = make_tar({{"a", bytes("hello")}}), gz = make_gz(tar);
    CHECK(open_tar_gz(gz)->read(0) == bytes("hello"));

    // Every optional header field at once.
    Data full(gz.begin(), gz.begin() + 10);
    full[3] = 2 | 4 | 8 | 16;
    for (const int b : {3, 0, 120, 121, 122, 110, 0, 99, 0, 1, 2}) full.push_back(static_cast<uint8_t>(b));
    full.insert(full.end(), gz.begin() + 10, gz.end());
    CHECK(open_tar_gz(full)->read(0) == bytes("hello"));

    // Cut in two parts, with an empty one between them and padding at the end.
    Data parts;
    for (const Data& part : {make_gz({tar.begin(), tar.begin() + 700}), make_gz({}), make_gz({tar.begin() + 700, tar.end()}), Data(100)})
        parts.insert(parts.end(), part.begin(), part.end());
    CHECK(open_tar_gz(parts)->read(0) == bytes("hello"));

    Data bad = gz;
    bad.push_back('x');
    DAMAGED("", open_tar_gz(bad));
    bad.push_back('y');
    DAMAGED("after the gzip end", open_tar_gz(bad));
    bad = gz, bad[600] ^= 1;
    DAMAGED("checksum", open_tar_gz(bad));
    bad = gz, bad[bad.size() - 1] = 1;
    DAMAGED("gzip size", open_tar_gz(bad));
    bad = gz, bad[2] = 7;
    DAMAGED("unknown kind of gzip", open_tar_gz(bad));
    for (size_t n = 0; n < gz.size(); n += 7) DAMAGED("", open_tar_gz({gz.begin(), gz.begin() + static_cast<long>(n)}));

    DAMAGED("more than 0 MB", open_tar_gz(gz, tar.size() - 1));
    CHECK(open_tar_gz(gz, tar.size())->entries().size() == 1);
    DAMAGED("does not contain a tar", open_tar_gz(make_gz(bytes("just one packed file"))));
    DAMAGED("does not contain a tar", open_tar_gz(make_gz(Data(2000, 'x'))));
    DAMAGED("does not contain a tar", open_tar_gz(make_gz({})));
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
    CHECK(open_tar_gz(make_gz(tar))->entries()[0].path == std::string(155, 'p') + "/file");
    // GNU tar keeps times in the same place.
    std::copy_n("ustar  ", 8, tar.begin() + 257);
    seal_tar(tar, 0);
    CHECK(open_tar_gz(make_gz(tar))->entries()[0].path == "file");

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
    CHECK(open_tar_gz(make_gz(make_tar({{"a", bytes("hello")}}, false)))->read(0) == bytes("hello"));
    // The size as a pax record and as a binary number.
    Data tar = make_tar({pax("size", "5"), {"a", bytes("hello")}});
    std::fill_n(tar.begin() + 1024 + 124, 11, uint8_t{'0'});
    seal_tar(tar, 1024);
    CHECK(open_tar_gz(make_gz(tar))->read(0) == bytes("hello"));
    tar = make_tar({{"a", bytes("hello")}});
    std::fill_n(tar.begin() + 124, 12, uint8_t{0});
    tar[124] = 0x80, tar[135] = 5;
    seal_tar(tar, 0);
    CHECK(open_tar_gz(make_gz(tar))->read(0) == bytes("hello"));
    tar[124] = 0xff;
    seal_tar(tar, 0);
    DAMAGED("impossible number", open_tar_gz(make_gz(tar)));
    tar[124] = 0x80, tar[126] = 1;
    seal_tar(tar, 0);
    DAMAGED("impossible number", open_tar_gz(make_gz(tar)));

    tar = make_tar({{"a", bytes("hello")}, {"b", {}}});
    tar[1024 + 3] ^= 1;
    DAMAGED("header checksum", open_tar_gz(make_gz(tar)));
    tar = make_tar({{"a", Data(600)}});
    tar.resize(1000);
    DAMAGED("ends too early", open_tar_gz(make_gz(tar)));

    // What cannot be read is named instead of guessed.
    auto r = open({{"b", {}, '1', "a"}, pax("GNU.sparse.major", "1"), {"c", bytes("map")}, {"d", bytes("map"), 'S'}, {"e", bytes("x")}});
    CHECK(r->entries().size() == 4);
    DAMAGED("not in the archive", r->read(0));
    DAMAGED("sparse", r->read(1));
    DAMAGED("sparse", r->read(2));
    CHECK(r->read(3) == bytes("x"));
    DAMAGED("extended tar header", open({{"pax", bytes("9 path=a"), 'x'}, {"a", {}}}));
    DAMAGED("extended tar header", open({{"pax", bytes("999999999999999999999999 path=a\n"), 'x'}, {"a", {}}}));
    DAMAGED("extended tar header", open({{"pax", bytes("0 path=a\n"), 'x'}, {"a", {}}}));
    DAMAGED("one part of a larger", open({{"a", bytes("x"), 'M'}}));
}

int main() {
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
