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
    CHECK(r->entries()[2].link == "bin/tool");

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

int main() {
    unpacking();
    archives();
    counts();
    unreadable_links();
    folders();
    return result();
}
