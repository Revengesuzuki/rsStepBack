// SPDX-License-Identifier: GPL-3.0-or-later
#include <filesystem>
#include <fstream>

#include "check.hpp"
#include "compare.hpp"
#include "image_samples.hpp"
#include "samples.hpp"

using namespace rsb;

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
    std::filesystem::remove(path);
}

int main() {
    unpacking();
    images();
    releases();
    return result();
}
