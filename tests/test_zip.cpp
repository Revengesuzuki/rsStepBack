// SPDX-License-Identifier: GPL-3.0-or-later
#include <filesystem>
#include <fstream>

#include "check.hpp"
#include "deflate_samples.hpp"
#include "samples.hpp"

using namespace rsb;

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }

static std::string words() {
    std::string out;
    for (int i = 0; i < 300; ++i)
        out += std::to_string(i * 7919 % 1000) + (i % 3 == 0 ? " alpha\n" : i % 3 == 1 ? " beta\n" : " gamma\n");
    return out;
}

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
    folders();
    return result();
}
