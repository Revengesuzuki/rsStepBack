// SPDX-License-Identifier: GPL-3.0-or-later
#include <filesystem>
#include <fstream>

#include "check.hpp"
#include "deflate_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }

// A stored entry turned into a deflated one.
static Data deflated(const Data& packed, uint32_t size, uint32_t crc) {
    Maker m;
    m.data = make_zip({{"a", packed}});
    const size_t directory = 31 + packed.size();
    m.put(8, 8, 2), m.put(directory + 10, 8, 2);
    m.put(directory + 24, size, 4), m.put(directory + 16, crc, 4);
    return m.data;
}

static void unpacking() {
    CHECK(inflate(Bytes(fixed_block), 1000) == bytes("step back, step back, step back"));
    CHECK(inflate(Bytes(dynamic_block), 100000) == bytes(words()));
    CHECK(inflate(Bytes(run_block), 200000) == Data(100000));
    CHECK(inflate(Bytes(dynamic_block), 5) == bytes(words().substr(0, 5)));
    const Data stored{1, 3, 0, 0xfc, 0xff, 'a', 'b', 'c'};
    CHECK(inflate(Bytes(stored), 10) == bytes("abc"));
    DAMAGED("length does not match", inflate(Bytes(Data{1, 3, 0, 0, 0, 'a'}), 10));
    DAMAGED("unknown deflate block", inflate(Bytes(Data{7}), 10));
    DAMAGED("before the start", inflate(Bytes(Data{3, 2, 0, 0}), 1000));
    for (size_t n = 0; n < dynamic_block.size(); ++n)
        DAMAGED("", inflate(Bytes(Data(dynamic_block.begin(), dynamic_block.begin() + static_cast<long>(n))), 100000));
    CHECK(crc32(bytes("123456789")) == 0xcbf43926);
}

static void archives() {
    auto r = release({{"app-1.2/", {}}, {"app-1.2/bin/tool", bytes("x")}, {"app-1.2/lib\\a.txt", bytes("hello")},
                      {"app-1.2/link", bytes("bin/tool"), 0120777}});
    CHECK(r->entries().size() == 3);
    CHECK(r->entries()[0].path == "app-1.2/bin/tool");
    CHECK(r->entries()[1].path == "app-1.2/lib/a.txt");
    CHECK(r->read(1) == bytes("hello"));
    CHECK(r->read(1, 2) == bytes("he"));
    CHECK(r->entries()[2].link == "bin/tool" && r->entries()[2].size == 0);

    r = release({{"a", {}, 0100755}, {"b", {}}});
    CHECK(r->entries()[0].executable && !r->entries()[1].executable);
    // Made on Windows, so the same bits mean something else.
    Maker windows;
    windows.data = make_zip({{"a", {}, 0100755}});
    windows.put(31 + 5, 0, 1);
    CHECK(!open_zip(windows.data)->entries()[0].executable);

    r = release({{"a", bytes("old")}, {"b", {}}, {"a", bytes("new")}});
    CHECK(r->entries().size() == 2);
    CHECK(r->read(0) == bytes("new"));

    const Data text = bytes(words());
    const auto size = static_cast<uint32_t>(text.size());
    CHECK(open_zip(deflated(dynamic_block, size, crc32(text)))->read(0) == text);
    DAMAGED("checksum", open_zip(deflated(dynamic_block, size, 1))->read(0));
    DAMAGED("size does not match", open_zip(deflated(dynamic_block, size - 1, crc32(text)))->read(0));
    DAMAGED("size does not match", open_zip(deflated(dynamic_block, size + 1, crc32(text)))->read(0));
    DAMAGED("impossible size", open_zip(deflated(dynamic_block, 0xfffffff0, 0))->read(0));

    // An installer stub in front of the archive.
    Data stub(100, 'S');
    const Data plain = make_zip({{"a", bytes("hello")}});
    stub.insert(stub.end(), plain.begin(), plain.end());
    CHECK(open_zip(stub)->read(0) == bytes("hello"));

    DAMAGED("not a folder", open_zip(bytes("this is a text file, not an archive")));
    DAMAGED("not a folder", open_zip({}));
    // The message names what it got instead, whatever the file is called.
    const auto starts = [](const std::string& front, size_t zeros = 600) {
        Data out = bytes(front);
        out.resize(out.size() + zeros);
        return out;
    };
    const std::string advice = ", which rsStepBack cannot read. Unpack it first and compare the folder";
    for (const auto& [front, kind] : std::vector<std::pair<std::string, std::string>>{
             {"BZh91AY&SY", "a bzip2 file"}, {"\x28\xb5\x2f\xfd", "a zstd file"}, {"7z\xbc\xaf\x27\x1c", "a 7z archive"}, {"Rar!\x1a\x07", "a RAR archive"},
             {"LZIP\x01", "an lzip file"}, {"\x1f\x9d\x90", "a file packed with compress"}, {"!<arch>\ndebian-binary   ", "a .deb package"}, {"\xed\xab\xee\xdb", "an .rpm package"},
             {"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", "an .msi installer"}, {"MSCF", "a cabinet file"}, {std::string(257, 'x') + "ustar", "a tar archive that is not packed"},
             {std::string(32769, 'x') + "CD001", "a disk image"}, {std::string(2000, 'x') + "koly", "a disk image"}})
        DAMAGED("is " + kind + advice, open_zip(starts(front, front.ends_with("koly") ? 508 : 600)));
    DAMAGED("not a folder", open_zip(starts("!<arch>\ntool.o/         ")));
    DAMAGED("not a folder", open_zip(bytes("BZ")));
    // A download that stopped.
    Data whole = make_zip({{"a.txt", bytes("some text that is long enough to cut")}});
    whole.resize(whole.size() - 10);
    DAMAGED("is a zip file without the list at its end, so it was cut off", open_zip(whole));
    Maker bad;
    bad.data = plain;
    bad.put(6, 1, 2), bad.put(36 + 8, 1, 2);
    DAMAGED("encrypted", open_zip(bad.data)->read(0));
    bad.data = plain;
    bad.put(36 + 10, 14, 2);
    DAMAGED("method 14", open_zip(bad.data)->read(0));

    // Two names for one piece of data.
    bad.data = make_zip({{"a", Data(100)}, {"b", Data(100)}});
    bad.put(262 + 47 + 42, 0, 4);
    DAMAGED("overlap", open_zip(bad.data));
    // The same behind another file, where no place is zero.
    bad.data = make_zip({{"a", Data(100)}, {"b", Data(100)}, {"c", Data(100)}});
    bad.put(3 * 131 + 2 * 47 + 42, 131, 4);
    DAMAGED("overlap", open_zip(bad.data));
}

// The count says two and the list holds three, as after a program that adds files by itself.
static void counts() {
    const Data three = make_zip({{"a", bytes("1")}, {"b", bytes("2")}, {"c", bytes("3")}});
    for (const uint8_t count : {uint8_t{0}, uint8_t{2}, uint8_t{4}}) {
        Data wrong = three;
        wrong[wrong.size() - 12] = count;
        DAMAGED("zip directory", open_zip(wrong));
    }
    // Old writers let the count start again after 65,535.
    CHECK(open_zip(make_zip(std::vector<ZipItem>(65537, {"a", {}})))->entries().size() == 1);
}

// One link that cannot be read is no reason to give up the other files.
static void unreadable_links() {
    const Data good = make_zip({{"a", bytes("text")}, {"l", bytes("a"), 0120777}});
    const std::string mark = "PK\1\2";
    const auto last = std::find_end(good.begin(), good.end(), mark.begin(), mark.end()) - good.begin();
    Data hidden = good;
    hidden[static_cast<size_t>(last) + 8] = 1;
    Data broken = good;
    broken[static_cast<size_t>(last) + 16] ^= 1;
    for (const auto& [data, reason] : {std::pair{hidden, "encrypted"}, {broken, "checksum"}}) {
        const auto r = open_zip(data);
        CHECK(r->entries().size() == 2 && r->read(0) == bytes("text") && r->entries()[1].link.empty());
        DAMAGED(reason, r->read(1));
    }
}

static void folders() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "rsstepback-test-folder";
    fs::remove_all(root);
    fs::create_directories(root / "tool-1.0" / "bin");
    std::ofstream(root / "tool-1.0" / "bin" / "x.txt") << "hello";
    std::ofstream(root / "tool-1.0" / "empty");
    const auto r = open_release(root);
    CHECK(r->entries().size() == 2);
    for (size_t i = 0; i < r->entries().size(); ++i) {
        const Entry& e = r->entries()[i];
        CHECK(e.path == "tool-1.0/bin/x.txt" || e.path == "tool-1.0/empty");
        CHECK(r->read(i) == bytes(e.path == "tool-1.0/empty" ? "" : "hello"));
    }
    DAMAGED("does not exist", open_release(root / "nothing"));
    fs::remove_all(root);
}

// Two entries with extra fields and a comment, and sizes that are written the long way.
struct Wide {
    std::string archive_comment;
    Data front;
    bool signed_list = false;
    uint32_t record = 0x06064b50;
    uint8_t maker = 3;
    size_t more = 0;  // bytes at the end of the record, for programs to come
};
static Data wide(const Wide& o = {}) {
    Maker m, list;
    m.data = o.front;
    for (const std::string name : {"a", "b"}) {
        const Data data = bytes("hello " + name), other{0x99, 0x99, 3, 0, 1, 0, 9};
        const size_t at = m.data.size() - o.front.size(), here = m.data.size(), c = list.data.size();
        m.put(here, 0x04034b50, 4), m.put(here + 26, 1, 2), m.put(here + 28, other.size(), 2);
        for (const Data& part : {bytes(name), other, data}) m.data.insert(m.data.end(), part.begin(), part.end());
        list.put(c, 0x02014b50, 4), list.put(c + 5, o.maker, 1), list.put(c + 16, crc32(data), 4), list.put(c + 20, 0xffffffff, 4);
        list.put(c + 24, 0xffffffff, 4), list.put(c + 28, 1, 2), list.put(c + 30, other.size() + 28, 2), list.put(c + 32, 5, 2);
        list.put(c + 38, uint64_t{0100755} << 16, 4), list.put(c + 42, 0xffffffff, 4);
        list.data.insert(list.data.end(), name.begin(), name.end()), list.data.insert(list.data.end(), other.begin(), other.end());
        const size_t extra = list.data.size();
        list.put(extra, 1, 2), list.put(extra + 2, 24, 2), list.put(extra + 4, data.size(), 8), list.put(extra + 12, data.size(), 8);
        list.put(extra + 20, at, 8), list.put(extra + 28, 0x2121212121, 5);
    }
    if (o.signed_list) list.put(list.data.size(), 0x05054b50, 4), list.put(list.data.size(), 0, 2);
    const size_t start = m.data.size() - o.front.size();
    m.data.insert(m.data.end(), list.data.begin(), list.data.end());
    const size_t record = m.data.size(), locator = record + 56 + o.more, end = locator + 20;
    m.put(record, o.record, 4), m.put(record + 4, 44 + o.more, 8), m.put(record + 24, 2, 8), m.put(record + 32, 2, 8);
    m.put(record + 40, list.data.size(), 8), m.put(record + 48, start, 8);
    m.put(locator, 0x07064b50, 4), m.put(locator + 8, record - o.front.size(), 8), m.put(locator + 16, 1, 4);
    m.put(end, 0x06054b50, 4), m.put(end + 8, 0xffffffff, 4), m.put(end + 12, 0xffffffffffffffff, 8), m.put(end + 20, o.archive_comment.size(), 2);
    m.data.insert(m.data.end(), o.archive_comment.begin(), o.archive_comment.end());
    return m.data;
}

static void long_numbers() {
    const auto check = [](const Data& zip) {
        const auto r = open_zip(zip);
        CHECK(r->entries().size() == 2 && r->entries()[1].path == "b" && r->entries()[0].size == 7 && r->entries()[1].executable);
        CHECK(r->read(0) == bytes("hello a") && r->read(1) == bytes("hello b"));
    };
    Wide o;
    check(wide());
    o.more = 8;
    check(wide(o));
    o.more = 0;
    o.maker = 19;  // macOS
    check(wide(o));
    o.archive_comment = "made on a Tuesday";
    check(wide(o));
    o.archive_comment = std::string(65535, 'c');
    check(wide(o));
    o.signed_list = true;
    check(wide(o));
    // A script in front of the archive, which no place in there knows about.
    o.front = bytes("#!/bin/sh\nexec unpack \"$0\"\n");
    check(wide(o));
    o.record = 1;
    DAMAGED("zip64 end record", open_zip(wide(o)));
    o.front.clear();
    DAMAGED("zip64 end record", open_zip(wide(o)));
}

int main() {
    unpacking();
    archives();
    counts();
    long_numbers();
    unreadable_links();
    folders();
    return result();
}
