// SPDX-License-Identifier: GPL-3.0-or-later
// Small archives that asked for gigabytes. They are read here with little memory,
// see memory_limit.cpp.
#include "compare_run.hpp"
#include "memory_limit.hpp"

static constexpr size_t mega = 1 << 20;

// Opens the archive and compares it with itself, with `most` MB on top of the file itself.
// A refusal has to give the reason in `refused`.
static void within(const std::string& name, size_t most, const Data& file, const std::string& refused = {}) {
    const size_t before = memory_in_use;
    memory_highest = before, memory_limit = before + most * mega;
    std::string said;
    try {
        const auto r = open_images(open_tar(file));
        Options o;
        o.main = "none";
        (void)compare(*r, *r, o);
    } catch (const std::bad_alloc&) {
        said = "needs more than " + std::to_string(most) + " MB";
    } catch (const std::exception& e) {
        said = e.what();
    }
    memory_limit = SIZE_MAX;
    std::cout << name << ": file " << file.size() / 1024 << " KB, memory " << (memory_highest - before) / mega << " MB\n";
    if (said == refused || (!refused.empty() && said.find(refused) != std::string::npos)) return;
    std::cerr << name << ": " << (said.empty() ? "not refused" : said) << '\n';
    ++failures;
}

static std::vector<TarItem> links(std::vector<TarItem> items, int count, const std::string& to) {
    for (int i = 0; i < count; ++i) items.push_back({"link" + std::to_string(i), {}, '1', to});
    return items;
}

static std::string repeated(const std::string& piece, size_t count) {
    std::string out;
    for (size_t i = 0; i < count; ++i) out += piece;
    return out;
}

static void lists_of_holes() {
    // Each hard link had its own copy of the list.
    std::string list = "100000\n" + repeated("0\n0\n", 100'000);
    list.resize((list.size() + 511) / 512 * 512);
    within("holes, linked", 64, pack_gz(make_tar(links({pax("GNU.sparse.major", "1"), pax("GNU.sparse.realsize", "0"),
                                                       {"a", {list.begin(), list.end()}}}, 1000, "a"))));
    // One list for all files was read again for each of them.
    std::vector<TarItem> files{pax("GNU.sparse.map", repeated("0,0,", 100'000) + "0,0", 'g'), pax("GNU.sparse.size", "0", 'g')};
    for (int i = 0; i < 300; ++i) files.push_back({"a" + std::to_string(i), {}});
    within("holes for all", 64, pack_gz(make_tar(files)));
}

static void long_header() {
    within("long header", 64, pack_gz(make_tar({pax("GNU.sparse.map", repeated("0,", 8 * mega) + "0"), pax("GNU.sparse.size", "0"), {"a", {}}})),
           "header far too long");
}

static void images() {
    // The image was unpacked again for every name of the AppImage.
    Data app = appimage(make_squashfs({}, 3, true));
    CHECK(open_images(release({{"A", app}}))->entries().size() == 4);
    app.resize(mega);
    within("AppImage, linked", 64, pack_gz(make_tar(links({{"A", app}}, 200, "A"))));
    // All pieces of the table stayed in memory. Each holds 8 KB and has less than 50 bytes in the image.
    within("table of an AppImage", 128, pack_gz(make_tar({{"A", appimage(make_squashfs({}, 16'000, true))}})));
}

static void programs() {
    // What a program needs was kept for each of its names.
    PeOptions o;
    for (int i = 0; i < 5000; ++i) o.imports[0].second.push_back("AFunctionWithALongName" + std::to_string(i));
    within("program, linked", 64, pack_gz(make_tar(links({{"a.exe", make_pe(o)}}, 1000, "a.exe"))));
}

int main() {
    // The packer has to be right before anything packed with it says something.
    const Data text = [] {
        const std::string s = words() + repeated("ab", 5000) + words() + words();
        return Data(s.begin(), s.end());
    }();
    CHECK(open_tar(pack_gz(make_tar({{"a", text}})))->read(0) == text);
    for (const auto block : {lists_of_holes, long_header, images, programs})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
