// SPDX-License-Identifier: GPL-3.0-or-later
// Broken releases that 0.3.2 passed without a word, and small files that kept it
// busy for hours. Found by an audit, see PLAN.md.
#include <chrono>

#include "compare_run.hpp"
#include "image_samples.hpp"
#include "inflate.hpp"

static Data text(const std::string& s) { return {s.begin(), s.end()}; }
static constexpr uint32_t link_mode = 0120777;

// Changes one byte of the content behind the header of the file `name`.
static Data spoil(Data zip, const std::string& name, size_t skip = 0) {
    const auto at = std::search(zip.begin(), zip.end(), name.begin(), name.end());
    *(at + static_cast<std::ptrdiff_t>(name.size() + skip)) ^= 1;
    return zip;
}

static void broken_data() {
    // Only programs and libraries were read to the end.
    const std::vector<ZipItem> files{{"t", elf("GLIBC_2.17")}, {"readme.txt", text("some text to read")}};
    Options o;
    auto r = compare(*release(files), *open_zip(spoil(make_zip(files), "readme.txt", 9)), o);
    CHECK(find(r, Level::lost, "damaged") && find(r, Level::lost, "damaged")->path == "readme.txt");
    // Its header is gone, so not even the first bytes can be read.
    r = compare(*release(files), *open_zip(spoil(make_zip(files), "readme.txt", static_cast<size_t>(-10 - 30))), o);
    CHECK(find(r, Level::lost, "damaged"));
    // A method we do not know is nobody's mistake.
    Data other = make_zip(files);
    const std::string mark = "PK\1\2";
    const auto last = std::find_end(other.begin(), other.end(), mark.begin(), mark.end());
    *(last + 10) = 93;
    r = compare(*release(files), *open_zip(other), o);
    CHECK(lost(r) == 0 && find(r, Level::unknown, "file"));

    // A file that is new in this release has nothing to lose, but it is not fine either.
    const auto more = [&](Data d) {
        auto all = files;
        all.push_back({"new-tool", std::move(d)});
        return all;
    };
    const Data tool = elf("GLIBC_2.17");
    r = run(files, more({tool.begin(), tool.begin() + 300}));
    CHECK(lost(r) == 0 && find(r, Level::unknown, "file") && find(r, Level::unknown, "file")->path == "new-tool");
    CHECK(!find(run(files, more(tool)), Level::unknown, "file"));

    // More than anyone packs into one file. It would have to be read into memory.
    Data huge = make_zip({{"t", tool}, {"data", text("x")}});
    const auto entry = std::find_end(huge.begin(), huge.end(), mark.begin(), mark.end());
    for (const int at : {20, 24}) *(entry + at + 3) = 0xc0;
    DAMAGED("larger than 2048 MB", open_zip(huge)->read(1));
}

static void image_data() {
    // The zlib checksum of a packed block. Nothing else notices a changed byte in it.
    const auto good = open_squashfs(image_gzip, 0);
    size_t wrong = 0, noticed = 0;
    for (size_t at = 96; at < image_gzip.size(); at += 3) {
        Data d = image_gzip;
        d[at] ^= 1;
        try {
            const auto r = open_squashfs(d, 0);
            if (r->entries().size() != good->entries().size()) continue;
            for (size_t i = 0; i < 4; ++i) wrong += r->read(i) != good->read(i) && r->entries()[i].size == good->entries()[i].size;
        } catch (const Damaged&) {
            ++noticed;
        }
    }
    CHECK(noticed > 100);
    CHECK(wrong <= 5);  // very small pieces are stored as they are, without a checksum

    // The same inside a PyInstaller program: header, one stored block, checksum.
    const Data program = make_pyinstaller(elf("GLIBC_2.4"), {{"x.so", elf("GLIBC_2.30", false)}});
    CHECK(read_binary(Bytes(program)).packed_read);
    CHECK(!read_binary(Bytes(spoil(program, "GLIBC_2.30", 3))).packed_read);
}

static void broken_inside() {
    // Python finds out when the program starts. A changed byte in a library:
    const Data good = make_pyinstaller(elf("GLIBC_2.4"), {{"x.so", elf("GLIBC_2.30", false)}});
    CHECK(find(run({{"t", good}}, {{"t", spoil(good, "GLIBC_2.30", 3)}}), Level::lost, "damaged"));
    CHECK(lost(run({{"t", spoil(good, "GLIBC_2.30", 3)}}, {{"t", good}})) == 0);
    // The same in a data file.
    Data other = good;
    const std::string name = "x.so";
    const auto entry = std::find_end(other.begin(), other.end() - 88, name.begin(), name.end());
    *(entry - 1) = 'x';
    CHECK(lost(run({{"t", other}}, {{"t", other}})) == 0);
    CHECK(find(run({{"t", other}}, {{"t", spoil(other, "GLIBC_2.30", 3)}}), Level::lost, "damaged"));
}

static void links() {
    const Data tool = elf("GLIBC_2.17"), newer = elf("GLIBC_2.38");
    const auto to = [](const std::string& target) { return text(target); };
    // The program is a link now, and nothing is where it points.
    CHECK(find(run({{"bin/t", tool}, {"n", {}}}, {{"bin/t", to("t-2"), link_mode}, {"n", {}}}), Level::lost, "gone"));
    CHECK(find(run({{"t", tool}, {"l", to("t"), link_mode}}, {{"t", tool}, {"l", to("t-2"), link_mode}}), Level::lost, "gone"));
    CHECK(find(run({{"bin/t", tool}, {"n", {}}}, {{"bin/t", to("t"), link_mode}, {"n", {}}}), Level::lost, "gone"));  // to itself
    // What it points to is compared.
    auto r = run({{"bin/t", tool}}, {{"bin/t", to("../lib/t/real"), link_mode}, {"lib/t/real", newer}});
    CHECK(find(r, Level::lost, "glibc") && !find(r, Level::lost, "gone"));
    r = run({{"bin/t", tool}}, {{"bin/t", to("./u"), link_mode}, {"bin/u", to("../lib/real"), link_mode}, {"lib/real", tool}});
    CHECK(lost(r) == 0);
    // A link that was dead before, or one to a file of the system, is no loss.
    CHECK(lost(run({{"t", tool}, {"l", to("gone"), link_mode}}, {{"t", tool}, {"l", to("gone"), link_mode}})) == 0);
    r = run({{"t", tool}, {"u", tool}}, {{"t", tool}, {"u", to("/usr/bin/u"), link_mode}});
    CHECK(lost(r) == 0 && find(r, Level::unknown, "file"));

    r = run({{"bin/t", tool}, {"n", {}}}, {{"bin/t", to("../../t"), link_mode}, {"n", {}}});
    CHECK(lost(r) == 0 && find(r, Level::unknown, "file"));
    // Any other file is a note, as it would be without the link.
    const auto readme = [&](const std::string& target) { return run({{"t", tool}, {"d/x", to("x")}, {"a", to("text")}}, {{"t", tool}, {"d/x", to("x")}, {"a", to(target), link_mode}}); };
    r = readme("gone");
    CHECK(lost(r) == 0 && find(r, Level::note, "files") && find(r, Level::note, "files")->path == "a");
    CHECK(!find(readme("d/x"), Level::note, "files") && !find(readme("/etc/a"), Level::note, "files"));
    // A folder cannot be started or loaded.
    r = run({{"bin/t", tool}, {"d/x", to("x")}}, {{"bin/t", to("../d"), link_mode}, {"d/x", to("x")}});
    CHECK(find(r, Level::lost, "gone") && find(r, Level::lost, "gone")->now == "link to ../d, a folder");

    // Frameworks of macOS have a link to a folder on the way.
    const Data kit = [] {
        MachOptions o;
        o.type = 6;
        return make_macho(o);
    }();
    CHECK(lost(run({{"F.framework/F", kit}, {"F.framework/Versions/A/F", kit}},
                   {{"F.framework/F", to("Versions/Current/F"), link_mode}, {"F.framework/Versions/Current", to("A"), link_mode}, {"F.framework/Versions/A/F", kit}})) == 0);

    // tool pointed to tool-1.0. Now there is only tool.
    CHECK(lost(run({{"tool-1.0", tool}, {"tool", to("tool-1.0"), link_mode}}, {{"tool", tool}})) == 0);
    CHECK(find(run({{"tool-1.0", tool}, {"tool", to("tool-1.0"), link_mode}}, {{"tool", newer}}), Level::lost, "glibc"));
    CHECK(find(run({{"tool-1.0", tool}, {"other", tool}, {"tool", to("tool-1.0"), link_mode}}, {{"tool", tool}}), Level::lost, "gone"));
}

static void nothing_to_compare() {
    // Every check starts at a program or library of the last release.
    auto r = run({{"a.txt", text("a")}, {"in.zip", make_zip({{"t", elf("GLIBC_2.17")}})}}, {{"a.txt", text("a")}, {"in.zip", text("no")}});
    CHECK(find(r, Level::unknown, "release"));
    CHECK(!find(run({{"t", elf("GLIBC_2.17")}}, {{"t", elf("GLIBC_2.17")}}), Level::unknown, "release"));
}

static void lost_archive() {
    // PyInstaller packs everything behind a small program. Cut off, that one can still be read.
    const std::string words = "Could not load PyInstaller's embedded PKG archive from the executable (%s)";
    Data start = elf("GLIBC_2.4");
    start.insert(start.end(), words.begin(), words.end());
    const Data whole = make_pyinstaller(start, {{"x.so", elf("GLIBC_2.4", false)}});
    const Data cut(whole.begin(), whole.end() - 100);
    CHECK(find(run({{"t", whole}}, {{"t", cut}}), Level::lost, "damaged"));
    CHECK(lost(run({{"t", whole}}, {{"t", whole}})) == 0);
    CHECK(lost(run({{"t", cut}}, {{"t", cut}})) == 0);
    CHECK(lost(run({{"t", whole}}, {{"t", elf("GLIBC_2.4")}})) == 0);  // no longer made with PyInstaller
}

template <class F>
static void quick(int line, F&& work) {
    const auto start = std::chrono::steady_clock::now();
    try {
        work();
    } catch (const Damaged&) {
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (seconds > 20) std::cerr << "line " << line << ": " << seconds << " seconds\n", ++failures;
}
#define QUICK(...) quick(__LINE__, [&] { __VA_ARGS__; })

static void little_work() {
    // Empty deflate blocks of ten bits, each with its own code tables.
    Data blocks;
    for (int i = 0; i < 100'000; ++i)
        for (const uint8_t b : {uint8_t{2}, uint8_t{8}, uint8_t{32}, uint8_t{128}, uint8_t{0}}) blocks.push_back(b);
    QUICK((void)inflate(Bytes(blocks), 1 << 20));

    // Many commands for one long signature.
    constexpr size_t many = 60'000;
    Maker m;
    m.put(0, 0xfeedfacf, 4), m.put(4, 0x0100000c, 4), m.put(12, 2, 4), m.put(16, many, 4);
    const size_t blob = 32 + 16 * many, size = 12 + 8 * many + 64;
    for (size_t i = 0; i < many; ++i) {
        const size_t at = 32 + 16 * i;
        m.put(at, 0x1d, 4), m.put(at + 4, 16, 4), m.put(at + 8, blob, 4), m.put(at + 12, size, 4);
    }
    Maker s(size, true);
    s.put(0, 0xfade0cc0, 4), s.put(8, many, 4), s.put(16, 12 + 8 * many, 4), s.put(size - 1, 0, 1);
    m.data.insert(m.data.end(), s.data.begin(), s.data.end());
    QUICK((void)read_binary(Bytes(m.data)));

    // One name of 1 MB that every file in the archive gets.
    std::string line = " path=" + std::string(1'000'000, 'a') + '\n';
    line = std::to_string(line.size() + 7) + line;
    std::vector<TarItem> files{{"all", text(line), 'g'}, {"x", {}}};
    DAMAGED("name far too long", open_tar(make_gz(make_tar(files))));
}

// A squashfs image without packing: `folders` that all show the same list of `count` things.
static Data shared_list(size_t folders, size_t count, unsigned kind, const Data& thing) {
    Data inodes, list;
    const auto number = [](Data& d, uint64_t v, unsigned bytes) {
        for (; bytes; --bytes, v >>= 8) d.push_back(static_cast<uint8_t>(v));
    };
    const auto place = [](size_t at) { return (at / 8192 * 8194) << 16 | at % 8192; };
    inodes = thing;
    const auto group = [&](size_t n, uint64_t block) { number(list, n - 1, 4), number(list, block, 4), number(list, 1, 4); };
    for (size_t i = 0; i < count; ++i) {
        if (i % 256 == 0) group(std::min<size_t>(256, count - i), 0);
        number(list, 0, 2), number(list, 0, 2), number(list, kind, 2), number(list, 1, 2), list.push_back('a'), list.push_back('b');
    }
    const size_t shared = list.size(), first = inodes.size();
    const auto folder = [&](size_t size, size_t at) {
        number(inodes, 8, 2), number(inodes, 0755, 2), number(inodes, 0, 12), number(inodes, 1, 4), number(inodes, size + 3, 4);
        number(inodes, place(at) >> 16, 4), number(inodes, 0, 4), number(inodes, 0, 2), number(inodes, place(at) & 0xffff, 2), number(inodes, 0, 4);
    };
    for (size_t i = 0; i < folders; ++i) folder(shared, 0);
    for (size_t i = 0; i < folders; ++i) {
        const uint64_t at = place(first + 40 * i);
        group(1, at >> 16), number(list, at & 0xffff, 2), number(list, 0, 2), number(list, 1, 2), number(list, 3, 2);
        for (const char c : std::to_string(1000 + i)) list.push_back(static_cast<uint8_t>(c));
    }
    const size_t root = inodes.size();
    folder(list.size() - shared, shared);

    const auto pieces = [&](const Data& table) {
        Data out;
        for (size_t at = 0; at < table.size(); at += 8192) {
            const size_t n = std::min<size_t>(8192, table.size() - at);
            number(out, 0x8000 | n, 2);
            out.insert(out.end(), table.begin() + static_cast<std::ptrdiff_t>(at), table.begin() + static_cast<std::ptrdiff_t>(at + n));
        }
        return out;
    };
    const Data a = pieces(inodes), b = pieces(list);
    Maker m;
    m.put(0, 0x73717368, 4), m.put(12, 4096, 4), m.put(20, 1, 2), m.put(28, 4, 2), m.put(32, place(root), 8);
    m.put(40, 96 + a.size() + b.size(), 8), m.put(64, 96, 8), m.put(72, 96 + a.size(), 8), m.put(95, 0, 1);
    m.data.insert(m.data.end(), a.begin(), a.end()), m.data.insert(m.data.end(), b.begin(), b.end());
    return m.data;
}

static void shared_lists() {
    Data device(16);
    device[0] = 4;
    device.resize(24);
    CHECK(open_squashfs(shared_list(3, 5, 4, device), 0)->entries().empty());
    DAMAGED("far too many files", open_squashfs(shared_list(1500, 1000, 4, device), 0));

    // A file of 1 GB with nothing but holes has a list of 262,144 blocks.
    Data holes(16);
    holes[0] = 2;
    Maker body;
    body.put(0, 0, 4), body.put(4, 0xffffffff, 4), body.put(8, 0, 4), body.put(12, 1u << 30, 4), body.put(16 + (1u << 20) - 1, 0, 1);
    holes.insert(holes.end(), body.data.begin(), body.data.end());
    CHECK(open_squashfs(shared_list(1, 5, 2, holes), 0)->entries().size() == 5);
    DAMAGED("16 GB", open_squashfs(shared_list(1, 200, 2, holes), 0));
}

int main() {
    for (const auto block : {broken_data, image_data, broken_inside, links, nothing_to_compare, lost_archive, little_work, shared_lists})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
