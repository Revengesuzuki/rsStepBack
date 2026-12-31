// SPDX-License-Identifier: GPL-3.0-or-later
#include <filesystem>
#include <fstream>

#include "compare_run.hpp"
#include "image_samples.hpp"

static Data bytes(const std::string& s) { return {s.begin(), s.end()}; }
static std::string four() { return words() + words() + words() + words(); }

static void unpacking() {
    CHECK(unxz(Bytes(xz_words), 100000) == bytes(four()));
    CHECK(unzstd(Bytes(zstd_words), 100000) == bytes(four()));
    DAMAGED("more than 0 MB", unxz(Bytes(xz_words), four().size() - 1));
    DAMAGED("more than 0 MB", unzstd(Bytes(zstd_words), four().size() - 1));
    for (size_t n = 0; n < xz_words.size(); ++n)
        DAMAGED("", unxz(Bytes(xz_words).part(0, n), 100000));
    for (size_t n = 1; n < zstd_words.size(); ++n)
        DAMAGED("", unzstd(Bytes(zstd_words).part(0, n), 100000));

    // Two in a row are one file, with zeros in between.
    Data two = xz_words;
    two.resize(two.size() + 4);
    two.insert(two.end(), xz_words.begin(), xz_words.end());
    CHECK(unxz(Bytes(two), 100000) == bytes(four() + four()));
    two = zstd_words;
    two.insert(two.end(), zstd_words.begin(), zstd_words.end());
    CHECK(unzstd(Bytes(two), 100000) == bytes(four() + four()));

    Data changed = xz_words;
    changed[200] ^= 1;
    DAMAGED("", unxz(Bytes(changed), 100000));
}

static void images() {
    for (const auto* image : {&image_gzip, &image_xz, &image_zstd}) {
        const auto r = open_squashfs(*image, 0);
        const auto& e = r->entries();
        CHECK(e.size() == 4);
        CHECK(e[0].path == "AppRun" && e[0].link == "usr/bin/tool");
        CHECK(e[1].path == "usr/bin/tool" && e[1].executable && e[1].size == 3 * words().size());
        CHECK(r->read(1) == bytes(words() + words() + words()));
        CHECK(r->read(1, 5000) == bytes((words() + words()).substr(0, 5000)));
        CHECK(e[2].path == "usr/hole" && r->read(2) == bytes(std::string(8192, '\0') + "end"));
        CHECK(e[3].path == "usr/readme" && !e[3].executable && r->read(3) == bytes("step back"));
    }
    Data other = image_gzip;
    other[20] = 5;
    DAMAGED("compression 5", open_squashfs(other, 0));
}

// The longer forms for files, links and folders, which come with extended attributes.
static void attributes() {
    const auto r = open_squashfs(image_attributes, 0);
    const auto& e = r->entries();
    CHECK(e.size() == 6 && e[0].path == "a/big" && e[0].executable && e[0].size == 4500);
    const auto big = r->read(0);
    CHECK(big.size() == 4500 && std::string(big.begin(), big.begin() + 10) == "big1 big2 " && std::string(big.end() - 10, big.end()) == "big9 big0 ");
    CHECK(e[3].path == "a/link" && e[3].link == "one" && r->read(1) == bytes("step back") && r->read(5) == bytes("another end"));
    // A file, one with the same content, another name for that one, and one with a content of its own.
    CHECK(e[1].path == "a/copy" && e[2].path == "a/hard" && e[4].path == "a/one" && e[1].same == no_entry && e[2].same == 1 && e[4].same == 1 && e[5].same == no_entry);
}

// The last block of a file is shorter, or it is just full.
static void blocks() {
    for (const size_t size : {size_t{1}, size_t{131071}, size_t{131072}, size_t{131073}, size_t{262144}}) {
        Data content(size);
        for (size_t i = 0; i < size; ++i) content[i] = static_cast<uint8_t>(i * i >> 7);
        const auto r = open_squashfs(make_squashfs(content, 1, false), 0);
        CHECK(r->read(0) == content && r->read(0, 5) == Data(content.begin(), content.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(size, 5))));
    }
}

static void many_fragments() {
    // The place of 512 of them fits into one piece of the table.
    const Data image = make_fragments(600);
    const auto r = open_squashfs(image, 0);
    CHECK(r->entries().size() == 600);
    for (const uint32_t i : {0u, 1u, 511u, 512u, 513u, 599u}) CHECK(r->read(i) == Data{static_cast<uint8_t>(i)});
    const auto changed = [&](size_t at, uint64_t value, unsigned size) {
        Maker m;
        m.data = image, m.put(at, value, size);
        return m.data;
    };
    DAMAGED("fragment does not exist", open_squashfs(changed(16, 599, 4), 0)->read(599));
    DAMAGED("folder inside itself", open_squashfs(make_fragments(1, true), 0));
    DAMAGED("not a squashfs 4 image", open_squashfs(changed(28, 3, 2), 0));
    DAMAGED("not a squashfs 4 image", open_squashfs(changed(0, 0x73717369, 4), 0));
    for (const uint32_t size : {4095u, (1u << 20) + 1}) DAMAGED("block size", open_squashfs(changed(12, size, 4), 0));
    CHECK(open_squashfs(changed(12, 1 << 20, 4), 0)->entries().size() == 600);
}

// The image starts behind the section table, whose place and size are at other places in a program for x86.
static void where_it_starts() {
    for (const bool wide : {true, false}) {
        ElfOptions o;
        o.wide = wide, o.machine = wide ? 62 : 3;
        const Data program = make_elf(o);
        const size_t end = program.size() + 3 * 40;
        Maker m;
        m.data = program;
        m.put(wide ? 40 : 32, program.size(), wide ? 8 : 4), m.put(wide ? 58 : 46, 40, 2), m.put(wide ? 60 : 48, 3, 2), m.put(end - 1, 0, 1);
        CHECK(!find_image(Bytes(m.data)) && !is_appimage(Bytes(m.data)));
        const std::string mark = "DWARFS", close = "DWARFT";
        Data other = m.data, text = m.data;
        other.insert(other.end(), mark.begin(), mark.end()), text.insert(text.end(), close.begin(), close.end());
        CHECK(is_appimage(Bytes(other)) && !is_appimage(Bytes(text)));
        text[8] = 'A';
        CHECK(!is_appimage(Bytes(text)));
        text[9] = 'I';
        CHECK(is_appimage(Bytes(text)));
        m.data.insert(m.data.end(), image_zstd.begin(), image_zstd.end());
        CHECK(find_image(Bytes(m.data)) == end);
    }
}

static void releases() {
    const Data app = appimage(image_zstd);
    const auto r = open_images(release({{"a.txt", {'x'}}, {"Tool.AppImage", app}, {"b.txt", {'y'}}}));
    CHECK(r->entries().size() == 7);
    CHECK(r->entries()[1].opened && !r->entries()[2].opened);
    CHECK(r->entries()[5].path == "Tool.AppImage/usr/readme" && r->read(5) == bytes("step back"));
    CHECK(r->entries()[6].path == "b.txt" && r->read(6) == bytes("y"));
    Options options;
    for (const Finding& f : compare(*r, *r, options)) CHECK(f.check != "packed");

    // An image that cannot be read is listed.
    Data other = image_gzip;
    other[20] = 5;
    const auto unknown = open_images(release({{"Tool.AppImage", appimage(other)}}));
    CHECK(unknown->entries().size() == 1);
    const auto all = compare(*unknown, *unknown, options);
    CHECK(!all.empty() && all[0].check == "packed" && all[0].level == Level::unknown);

    // On its own, without a folder in the paths.
    const auto path = std::filesystem::temp_directory_path() / "rsstepback-image-test.AppImage";
    const auto open = [&](const Data& d) {
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
        return open_release(path);
    };
    const auto alone = open(app);
    CHECK(alone->entries().size() == 5);
    CHECK(alone->entries()[0].path == "AppImage runtime" && alone->entries()[2].path == "usr/bin/tool");
    CHECK(open(make_elf())->entries()[0].path == "rsstepback-image-test.AppImage");
    CHECK(open(appimage(other))->entries().size() == 1 && open(appimage(other))->entries()[0].path == "AppImage runtime");
    // Some have a small image with a message in front of one in another format.
    Data second = app;
    second.resize(second.size() + 100000);
    const std::string mark = "DWARFS";
    second.insert(second.end(), mark.begin(), mark.end());
    CHECK(open(second)->entries().size() == 1);
    // Only one of the two can be read. Then no file inside is missing.
    for (const auto& [a, b] : {std::pair(app, second), std::pair(second, app)}) {
        const auto x = open(a), y = open(b);
        const auto found = compare(*x, *y, options);
        CHECK(std::none_of(found.begin(), found.end(), [](const Finding& f) { return f.check == "gone" || f.check == "files" || f.check == "size"; }));
        CHECK(std::any_of(found.begin(), found.end(), [](const Finding& f) { return f.check == "packed" && f.level == Level::unknown; }));
    }
    Data cut = app;
    cut.resize(cut.size() - 1);
    DAMAGED("cut short", open(cut));
    // An impossible size is no reason to look for the mark in the program in front.
    Data endless = app;
    const size_t start = app.size() - image_zstd.size();
    endless.insert(endless.end(), mark.begin(), mark.end());
    for (size_t i = 0; i < 8; ++i) endless[start + 40 + i] = 0xff;
    DAMAGED("cut short", open(endless));
    std::filesystem::remove(path);
}

// AppImages between other files, where only one of the two can be read.
static void in_archives() {
    const Data app = appimage(image_zstd), helper = elf("GLIBC_2.17");
    const std::string mark = "DWARFS";
    Data other = app, cut = app;
    other.insert(other.end(), mark.begin(), mark.end());
    cut.resize(cut.size() - 1);
    const auto pack = [&](const std::string& name, const Data& d) { return open_images(release({{"helper", helper}, {name, d}})); };
    const auto check = [&](const std::string& x, const Data& a, const std::string& y, const Data& b) {
        Options o;
        o.main = "none";
        auto found = compare(*pack(x, a), *pack(y, b), o);
        CHECK(!find(found, Level::note, "files") && !find(found, Level::warning, "gone") && !find(found, Level::lost, "gone"));
        return found;
    };
    const std::string old_name = "Tool-1.4.0.AppImage", new_name = "Tool-1.5.0.AppImage";
    CHECK(find(check(old_name, app, new_name, other), Level::unknown, "packed"));
    CHECK(find(check(old_name, other, new_name, app), Level::unknown, "packed"));
    // The only one on both sides has a new name.
    const auto only = [](const std::string& name, const Data& d) { return open_images(release({{name, d}})); };
    for (const auto& [a, b] : {std::pair(app, other), std::pair(other, app)}) {
        Options o;
        const auto found = compare(*only(old_name, a), *only("Other.AppImage", b), o);
        CHECK(find(found, Level::unknown, "packed") && !find(found, Level::note, "files") && lost(found) == 0);
    }
    // It was fine and is broken now.
    const auto broken = check(old_name, app, new_name, cut);
    CHECK(find(broken, Level::lost, "damaged") && find(broken, Level::lost, "damaged")->now.find("cut short") != std::string::npos);
    CHECK(!find(check(old_name, cut, new_name, cut), Level::lost, "damaged"));
    CHECK(find(check(old_name, cut, new_name, app), Level::unknown, "packed"));
    // A broken one that is new.
    Options o;
    o.main = "none";
    CHECK(find(compare(*release({{"helper", helper}}), *pack(new_name, cut), o), Level::unknown, "file"));

    // Some makers clear the three bytes that mark an AppImage.
    Data plain = other;
    plain[8] = plain[9] = plain[10] = 0;
    CHECK(find(check(old_name, plain, new_name, plain), Level::unknown, "packed"));
    CHECK(find(check(old_name, app, new_name, plain), Level::unknown, "packed"));

    // The same file twice. Only one of the two has a counterpart that cannot be read.
    const auto two = [&] { return open_images(open_tar(make_gz(make_tar({{"a.AppImage", app}, {"b.AppImage", {}, '1', "a.AppImage"}, {"c", helper}})))); };
    const auto now = open_images(release({{"a.AppImage", other}, {"b.AppImage", app}, {"c", helper}}));
    const auto found = compare(*two(), *now, o);
    CHECK(!find(found, Level::note, "files") && lost(found) == 0 && find(found, Level::unknown, "packed"));
}

// An AppImage, and another name for it. The files inside the second one stand for those in the first.
static void copies() {
    const Data app = appimage(image_attributes);
    const auto r = open_images(open_tar(make_gz(make_tar({{"text", {'x'}}, {"a", app}, {"b", {}, '1', "a"}, {"more", {}, '1', "text"}, {"last", {'y'}}, {"most", {}, '1', "last"}}))));
    const auto& e = r->entries();
    CHECK(e.size() == 18);
    if (e.size() != 18) return;
    CHECK(e[17].path == "most" && e[17].same == 16 && r->read(17) == bytes("y"));
    CHECK(e[1].opened && e[8].path == "b" && e[8].opened && e[8].same == 1 && e[15].path == "more" && e[15].same == 0);
    for (size_t i = 0; i < 6; ++i) {
        CHECK(e[9 + i].path == "b" + e[2 + i].path.substr(1) && r->read(9 + i) == r->read(2 + i) && !e[2 + i].opened);
        const size_t inside = i == 2 || i == 4 ? 3 : no_entry;  // twice in the image itself, see attributes()
        CHECK(e[2 + i].same == inside && e[9 + i].same == (inside == no_entry ? 2 + i : inside));
    }

    // A broken file next to one is still noticed.
    Data zip = make_zip({{"a", app}, {"b", bytes("step back")}});
    const std::string stored = "step back";
    *std::find_end(zip.begin(), zip.end(), stored.begin(), stored.end()) ^= 1;
    const auto both = open_images(open_zip(zip));
    both->check(1);
    DAMAGED("checksum", both->check(both->entries().size() - 1));

    // The reason why it cannot be read counts for both.
    for (const bool broken : {false, true}) {
        Data other = image_gzip;
        if (broken)
            other.resize(other.size() / 2);
        else
            other[20] = 5;
        const auto closed = open_images(open_tar(make_gz(make_tar({{"a", appimage(other)}, {"b", {}, '1', "a"}}))));
        CHECK(closed->entries().size() == 2 && !closed->entries()[0].problem.empty() && closed->entries()[1].problem == closed->entries()[0].problem);
        CHECK(closed->entries()[0].broken == broken && closed->entries()[1].broken == broken);
    }
    // In a format that nobody here can read.
    Data dwarfs = make_elf();
    dwarfs[8] = 'A', dwarfs[9] = 'I', dwarfs[10] = 2;
    dwarfs.resize(dwarfs.size() + 5000);
    CHECK(open_images(release({{"a", dwarfs}}))->entries()[0].problem == "not a squashfs image");
}

// Folders, single files and what is neither.
static void on_disk() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "rsstepback-folder-test";
    fs::remove_all(root);
    fs::create_directories(root / "b/c");
    const auto write = [&](const std::string& name, const Data& d) {
        std::ofstream(root / name, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
    };
    for (const char* name : {"z", "b/c/tool", "b/a", "a.txt"}) write(name, bytes(name));
    const auto r = open_release(root);
    const auto& e = r->entries();
    // In the same order on every file system.
    CHECK(e.size() == 4 && e[0].path == "a.txt" && e[1].path == "b/a" && e[2].path == "b/c/tool" && e[3].path == "z");
    CHECK(e.size() == 4 && e[2].size == 8 && r->read(2) == bytes("b/c/tool") && r->read(2, 3) == bytes("b/c"));
#ifndef _WIN32
    CHECK(r->knows_executable());
    fs::permissions(root / "z", fs::perms::owner_exec, fs::perm_options::add);
    fs::permissions(root / "a.txt", fs::perms::group_exec, fs::perm_options::add);
    fs::create_symlink("c/tool", root / "b/link");
    const auto again = open_release(root);
    const auto& f = again->entries();
    CHECK(f.size() == 5 && f[4].executable && !f[0].executable && !f[1].executable);
    CHECK(f.size() == 5 && f[3].path == "b/link" && f[3].link == "c/tool" && f[3].size == 0);
    // A link to a folder, as in the frameworks of macOS, and one that leads out of the release are not opened.
    fs::create_symlink("c", root / "b/folder");
    fs::create_symlink("/dev/zero", root / "b/out");
    const auto links = open_release(root);
    CHECK(links->entries().size() == 7 && links->read(3) == bytes("c") && links->read(5) == bytes("/dev/zero"));
    fs::remove(root / "b/folder");
    fs::remove(root / "b/out");
#endif
    // A download is one file without permissions, so it counts as one that can be started.
    write("one", appimage(image_attributes));
    const auto one = open_release(root / "one");
    CHECK(one->entries().size() == 7 && one->entries()[0].path == "AppImage runtime" && one->entries()[0].executable && one->entries()[0].opened);
    CHECK(one->entries().size() == 7 && one->entries()[2].same == no_entry && one->entries()[3].same == 2 && one->entries()[5].same == 2);
    CHECK(one->entries().size() == 7 && one->read(3) == bytes("step back"));
    DAMAGED("does not exist", open_release(root / "missing"));
#ifndef _WIN32
    DAMAGED("neither a folder nor a regular file", open_release("/dev/null"));
#endif
    fs::remove_all(root);
}

// Several AppImages whose names alone do not say which two belong together.
static void many_in_archives() {
    const Data app = appimage(image_zstd);
    Data other = app;
    const std::string mark = "DWARFS";
    other.insert(other.end(), mark.begin(), mark.end());
    const auto pack = [&](const std::string& x, const Data& a, const std::string& y, const Data& b) { return open_images(release({{x, a}, {y, b}})); };
    const auto check = [&](const Release& a, const Release& b, int unread) {
        Options o;
        o.main = "none";
        const auto r = compare(a, b, o);
        CHECK(!find(r, Level::note, "files") && !find(r, Level::warning, "gone") && lost(r) == 0);
        const Finding* f = find(r, Level::unknown, "packed");
        CHECK(f && static_cast<int>(f->also.size()) + 1 == unread);
    };
    // One name in two folders.
    check(*pack("x64/T.AppImage", app, "arm/T.AppImage", app), *pack("x64/T.AppImage", other, "arm/T.AppImage", other), 2);
    check(*pack("x64/T.AppImage", app, "arm/T.AppImage", app), *pack("x64/T.AppImage", other, "arm/T.AppImage", app), 1);
    check(*pack("x64-1.4/T.AppImage", other, "arm-1.4/T.AppImage", app), *pack("x64-1.5/T.AppImage", app, "arm-1.5/T.AppImage", app), 1);
    // A date in the name.
    check(*pack("A-20240101.AppImage", app, "B-20240101.AppImage", app), *pack("A-20250101.AppImage", other, "B-20250101.AppImage", app), 1);
    // The files inside are at the same place, whatever the name.
    Options o;
    o.main = "none";
    CHECK(!find(compare(*pack("A-20240101.AppImage", app, "a.txt", {}), *pack("A-20250101.AppImage", app, "a.txt", {}), o), Level::note, "files"));
}

// What makes an AppImage is not always in the three bytes that mark one, and they do not make one.
static void marks() {
    const std::string mark = "DWARFS";
    const Data app = appimage(image_zstd);
    const auto pack = [](const Data& d) { return open_images(release({{"helper", elf("GLIBC_2.17")}, {"T.AppImage", d}})); };
    Options o;
    o.main = "none";
    // The DwarFS image follows the program at once, and nothing marks the file.
    Data direct = appimage({mark.begin(), mark.end()});
    direct.resize(direct.size() + 1000);
    CHECK(find(compare(*pack(direct), *pack(direct), o), Level::unknown, "packed"));
    direct[8] = direct[9] = direct[10] = 0;
    CHECK(find(compare(*pack(direct), *pack(direct), o), Level::unknown, "packed"));
    CHECK(!find(compare(*pack(app), *pack(direct), o), Level::warning, "gone"));
    // Tools that make AppImages bring the program in front on its own.
    const Data front = appimage({});
    CHECK(!find(compare(*pack(front), *pack(front), o), Level::unknown, "packed"));
}

int main() {
    unpacking();
    attributes();
    blocks();
    many_fragments();
    where_it_starts();
    many_in_archives();
    marks();
    images();
    releases();
    in_archives();
    copies();
    on_disk();
    return result();
}
