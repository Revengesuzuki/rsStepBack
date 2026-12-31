// SPDX-License-Identifier: GPL-3.0-or-later
// Just below and just above the limits for archives, and files that share their content.
#include <chrono>

#include "compare_run.hpp"
#include "image_samples.hpp"

static std::unique_ptr<Release> tar(const std::vector<TarItem>& items) { return open_images(open_tar(make_gz(make_tar(items)))); }

// Counts files as an archive does, without having any.
struct Counter : Release {
    void add(size_t path, size_t link, uint64_t content) { count({std::string(path, 'a'), 0, std::string(link, 'a'), false}, content); }
    std::vector<uint8_t> read(size_t, uint64_t) const override { return {}; }
};

static void counts() {
    Counter content;
    content.add(1, 0, uint64_t{16} << 30);
    content.add(1, 0, 0);
    DAMAGED("16 GB", content.add(1, 0, 1));

    Counter names;
    for (int i = 0; i < 32768; ++i) names.add(4096, 4096, 0);
    DAMAGED("names of the files are far too long", names.add(1, 0, 0));
    DAMAGED("name far too long", Counter().add(4097, 0, 0));
    DAMAGED("name far too long", Counter().add(1, 4097, 0));

    Counter files;
    for (int i = 0; i < 1'000'000; ++i) files.add(1, 0, 0);
    DAMAGED("far too many files", files.add(1, 0, 0));

    CHECK(tar({pax("path", std::string(4096, 'p')), {"a", {}}})->entries().size() == 1);
    DAMAGED("name far too long", tar({pax("path", std::string(4097, 'p')), {"a", {}}}));
}

static void holes() {
    // Every entry of the list is one hole. The last number is the size of the file.
    const auto list = [](size_t holes) {
        std::string map = "0,0";
        for (size_t i = 1; i < holes; ++i) map += ",0,0";
        return tar({pax("GNU.sparse.size", "0"), pax("GNU.sparse.map", map), {"a", {}}});
    };
    CHECK(list(1'000'000)->entries().size() == 1);
    DAMAGED("too many holes", list(1'000'001));
    std::string front = "1000001\n";
    DAMAGED("too many holes", tar({pax("GNU.sparse.major", "1"), pax("GNU.sparse.realsize", "0"), {"a", {front.begin(), front.end()}}}));

    // A list for all files would be read again for each of them.
    const auto all = tar({pax("GNU.sparse.map", "0,1", 'g'), pax("GNU.sparse.size", "1", 'g'), {"a", {'x', 'y'}}});
    CHECK(all->read(0) == Data({'x', 'y'}));

    DAMAGED("header far too long", open_tar(make_gz(make_tar({{"pax", Data((size_t{16} << 20) + 1), 'x'}, {"a", {}}}))));
}

// The first file inside says how large it is unpacked. The number is only believed up to 1 GB.
static void packed() {
    const std::string name = "x.so";
    const Data whole = make_pyinstaller(elf("GLIBC_2.4"), {{name, elf("GLIBC_2.4", false)}});
    const auto claims = [&](size_t size) {
        Data d = whole;
        const auto entry = std::find_end(whole.begin(), whole.end() - 88, name.begin(), name.end()) - 18;
        for (size_t i = 0; i < 4; ++i) d[static_cast<size_t>(entry - whole.begin()) + 12 + i] = static_cast<uint8_t>(size >> 8 * (3 - i));
        return read_binary(Bytes(d));
    };
    CHECK(claims(size_t{1} << 30).packed_read);
    const Binary more = claims((size_t{1} << 30) + 1);
    CHECK(more.packed == "PyInstaller" && !more.packed_read && more.packed_problem.empty());
}

// Counts how often a whole file is read.
struct Reads : Release {
    explicit Reads(std::unique_ptr<Release> r) : inner(std::move(r)) { entries_ = inner->entries(); }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        if (limit == UINT64_MAX) ++whole;
        return inner->read(index, limit);
    }
    std::unique_ptr<Release> inner;
    mutable int whole = 0;
};

static void shared() {
    const auto files = [](const Data& program, const std::string& first) {
        std::vector<TarItem> all{{"note.txt", {'x'}}, {first, program}, {"link", {}, '2', first}};
        for (int i = 0; i < 50; ++i) all.push_back({first + std::to_string(i), {}, '1', first});
        return all;
    };
    const Data tool = elf("GLIBC_2.17"), newer = elf("GLIBC_2.38");
    const Reads a(tar(files(tool, "t"))), b(tar(files(newer, "t"))), c(tar(files(tool, "u")));
    CHECK(a.entries()[3].same == 1 && a.entries()[52].same == 1);
    CHECK(a.entries()[0].same == no_entry && a.entries()[1].same == no_entry && a.entries()[2].same == no_entry);
    Options o;
    o.main = "none";
    auto r = compare(a, b, o);
    // The result names every one of them.
    CHECK(lost(r) == 1 && find(r, Level::lost, "glibc") && find(r, Level::lost, "glibc")->also.size() == 50);
    CHECK(a.whole == 1 && b.whole == 1);
    // Nobody can say which of 51 equal programs goes on under which name.
    r = compare(a, c, o);
    CHECK(find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->also.size() == 50);
    CHECK(a.whole <= 4 && c.whole <= 3);

    // The last of two equal names wins, and the first content is gone with it.
    const auto twice = tar({{"a", tool}, {"b", {}, '1', "a"}, {"a", newer}, {"c", {}, '1', "a"}});
    CHECK(twice->entries().size() == 3 && twice->read(0) == newer && twice->read(1) == tool && twice->read(2) == newer);
    CHECK(twice->entries()[1].same == no_entry && twice->entries()[2].same == 0);
}

static void images() {
    // Hard links to one AppImage: the image is opened once and its files are listed for each.
    const Data app = appimage(image_zstd);
    const auto r = tar({{"n", {'x'}}, {"A", app}, {"B", {}, '1', "A"}, {"m", {}, '1', "n"}, {"C", {}, '1', "A"}});
    const auto& e = r->entries();
    CHECK(e.size() == 17);
    CHECK(e[1].opened && e[6].opened && e[12].opened && e[6].same == 1 && e[12].same == 1);
    CHECK(e[8].path == "B/usr/bin/tool" && e[8].same == 3 && r->read(8) == r->read(3));
    CHECK(e[11].path == "m" && e[11].same == 0 && r->read(11) == Data{'x'});
    CHECK(e[14].path == "C/usr/bin/tool" && e[14].same == 3);
    CHECK(e[7].path == "B/AppRun" && e[7].link == "usr/bin/tool");
    Options o;
    o.main = "none";
    CHECK(lost(compare(*r, *r, o)) == 0);

    // 163 names for one program inside an image. Each was unpacked and read again.
    for (const bool apart : {false, true}) {
        const Reads many(open_squashfs(make_squashfs(elf("GLIBC_2.17"), 163, apart), 0));
        CHECK(many.entries().size() == 163 && many.entries()[162].same == 0);
        CHECK(lost(compare(many, many, o)) == 0);
        CHECK(many.whole == 2);
    }
}

// The tests with the sanitizers are built without NDEBUG and need less work for the same result.
#ifdef NDEBUG
static constexpr int links = 100'000, names = 10'000, libraries = 500, modules = 40, most = 10;
#else
static constexpr int links = 30'000, names = 1000, libraries = 300, modules = 20, most = 20;
#endif

static void quick(const std::string& what, const Release& before, const Release& now, int losses) {
    Options o;
    o.main = "none";
    const auto start = std::chrono::steady_clock::now();
    CHECK(lost(compare(before, now, o)) == losses);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (seconds > most) std::cerr << what << " took " << seconds << " seconds\n", ++failures;
}

static void quick(const std::string& what, const std::vector<TarItem>& items) {
    const auto r = tar(items);
    quick(what, *r, *r, 0);
}

static void many_links() {
    // Links that lead nowhere, each to another name. 0.3.4 needed half a minute for them.
    std::vector<TarItem> items{{"t", elf("GLIBC_2.17")}};
    for (int i = 0; i < links; ++i) items.push_back({"d/" + std::to_string(i), {}, '2', "no/" + std::to_string(i)});
    quick("links to nothing", items);

    // Every name of a program was judged by all functions it uses, up to 0.3.5.
    PeOptions o;
    for (int i = 0; i < 5000; ++i) o.imports[0].second.push_back("Function" + std::to_string(i));
    items = {{"t.exe", make_pe(o)}};
    for (int i = 0; i < names; ++i) items.push_back({"d/" + std::to_string(i) + ".exe", {}, '1', "t.exe"});
    quick("names for one program", items);
}

// Every name of an imported function was looked for in all parts of the program. A file of 6 MB kept 0.4.8 busy for 22 seconds.
static void many_sections() {
    PeOptions o;
    for (int i = 0; i < 3000; ++i) o.imports[0].second.push_back("F" + std::to_string(i));
    Maker m;
    m.data = make_pe(o);
    const size_t pe = 0x80, opt = pe + 24, real = opt + 240, table = m.data.size(), decoys = 60'000;
    const Data last(m.data.begin() + real, m.data.begin() + real + 40);
    m.put(pe + 20, table - opt, 2), m.put(pe + 6, decoys + 1, 2);
    for (size_t i = 0; i < decoys; ++i) m.put(table + 40 * i + 12, 0x70000000, 4), m.put(table + 40 * i + 36, 0, 4);
    m.data.insert(m.data.end(), last.begin(), last.end());
    DAMAGED("far too many sections", read_binary(Bytes(m.data)));
}

// All of it is in an AppImage. The first entry is the program in front.
struct Inside : Release {
    explicit Inside(const std::vector<TarItem>& items) : inner(tar(items)) {
        entries_ = inner->entries();
        entries_[0].opened = true, entries_[0].path = "AppImage runtime";
    }
    std::vector<uint8_t> read(size_t i, uint64_t limit) const override { return inner->read(i, limit); }
    std::unique_ptr<Release> inner;
};

// In 0.4.1 every program looked through all files for the menu entry that may name it.
static void many_programs() {
    const std::string menu = "[Desktop Entry]\nExec=tool\n";
    std::vector<TarItem> items{{"front", elf("GLIBC_2.4")}, {"tool.desktop", {menu.begin(), menu.end()}}, {"tool", elf("GLIBC_2.17")}};
    for (int i = 0; i < names; ++i) items.push_back({"bin/" + std::to_string(i), {}, '1', "tool"});
    for (int i = 0; i < 2 * links; ++i) items.push_back({"share/" + std::to_string(i), {}, '2', "no"});
    quick("programs of an AppImage", Inside(items), Inside(items), 0);
}

// Up to 0.4.0 every missing file was compared with every new one, or looked for in the whole archive.
static void many_missing() {
    const auto library = [](int number) {
        Data d = elf("GLIBC_2.17", false);
        for (int i = 0; i < 1000; ++i) {
            const std::string s = "text " + std::to_string(number) + " and " + std::to_string(i) + '\0';
            d.insert(d.end(), s.begin(), s.end());
        }
        return d;
    };
    const TarItem tool{"tool", elf("GLIBC_2.17")};
    std::vector<TarItem> before{tool}, now{tool};
    for (int i = 0; i < libraries; ++i) {
        before.push_back({"plugins/old" + std::to_string(i) + "x.so", library(i)});
        now.push_back({"plugins/new" + std::to_string(i) + "y.so", library(1'000'000 + i)});
    }
    quick("missing plugins", Inside(before), Inside(now), 0);

    std::string code, list;
    while (code.size() < 20'000'000) code += "const a = require('./file'); import b from \"left\";\n";
    before = now = {tool};
    for (int i = 0; i < modules; ++i) {
        const std::string name = "package" + std::to_string(i);
        list += ",\"" + name + "\":{\"files\":{}}";
        before.push_back({"app.asar.unpacked/node_modules/" + name + "/a.node", library(0)});
    }
    const auto archive = [&](const std::string& packages) {
        const std::string all = "{\"files\":{\"node_modules\":{\"files\":{\"left\":{\"files\":{}}" + packages + "}}}}";
        Data d(16);
        for (size_t i = 0; i < 4; ++i) d[12 + i] = static_cast<uint8_t>(all.size() >> 8 * i);
        d.insert(d.end(), all.begin(), all.end()), d.insert(d.end(), code.begin(), code.end());
        return d;
    };
    before.push_back({"app.asar", archive(list)}), now.push_back({"app.asar", archive("")});
    quick("packages of Electron", *tar(before), *tar(now), 0);
}

int main() {
    for (const auto block : {counts, holes, packed, shared, images, many_links, many_sections, many_programs, many_missing})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
