// SPDX-License-Identifier: GPL-3.0-or-later
// Faults that the audits of 3.0.0 and 3.1.0 found, one function for each part of the program.
#include <filesystem>
#include <fstream>

#include "compare_run.hpp"
#include "image_run.hpp"
#include "image_samples.hpp"
#include "linux_samples.hpp"
#include "packages.hpp"

namespace fs = std::filesystem;

static fs::path place;

static bool has(const std::vector<Finding>& all, Level level, const std::string& check, const std::string& part = "") {
    return std::any_of(all.begin(), all.end(), [&](const Finding& f) { return f.level == level && f.check == check && (f.path + '\n' + f.before + '\n' + f.now).find(part) != std::string::npos; });
}

using Files = std::vector<std::pair<std::string, Data>>;
static void write(const std::string& side, const Files& files) {
    fs::create_directories(place / side);
    for (const auto& [name, data] : files)
        std::ofstream(place / side / name, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}
static std::vector<Finding> compare_folders() {
    Options o;
    PackageCount count;
    return compare_packages(place / "old", place / "new", o, count);
}
static std::vector<Finding> whole(const Files& a, const Files& b) {
    fs::remove_all(place);
    write("old", a), write("new", b);
    return compare_folders();
}
static Data marked(uint8_t system, const std::string& c_library = "libc.so.6") {
    Data out = elf("GLIBC_2.17", true, c_library);
    out[7] = system;
    return out;
}

// What a package is for, when only the program inside says it.
static void systems_inside() {
    const Data linux_one = make_zip({{"tool", elf("GLIBC_2.17")}});
    for (const auto& [name, program] : std::vector<std::pair<std::string, Data>>{
             {"Solaris", marked(6)}, {"FreeBSD", marked(9)}, {"NetBSD", marked(2)}, {"OpenBSD", marked(12)}, {"Solaris", marked(0, "libc.so.1")}, {"FreeBSD", marked(0, "libc.so.7")}}) {
        const Data other = make_zip({{"tool", program}});
        const auto gone = whole({{"tool-1.4-linux-x86_64.zip", linux_one}, {"extra-1.4.zip", other}}, {{"tool-1.5-linux-x86_64.zip", linux_one}});
        CHECK(has(gone, Level::lost, "package", "a package for " + name + " x86_64"));
        // The name said it before, and only the program says it now.
        const auto kept = whole({{"tool-1.4-linux-x86_64.zip", linux_one}, {"tool-1.4-" + name + "-x86_64.zip", other}},
                                {{"tool-1.5-linux-x86_64.zip", linux_one}, {"extra-1.5.zip", other}, {"more-1.5.zip", other}});
        CHECK(!has(kept, Level::lost, "package"));
    }
    for (const auto& [name, machine, big] : {std::tuple{"ppc64le", uint16_t{21}, false}, {"ppc64", uint16_t{21}, true}, {"s390x", uint16_t{22}, true}, {"loongarch64", uint16_t{258}, false}, {"mips64le", uint16_t{8}, false}}) {
        ElfOptions o;
        o.machine = machine, o.big = big;
        const Data other = make_zip({{"tool", make_elf(o)}});
        const auto kept = whole({{"tool-1.4-linux-x86_64.zip", linux_one}, {std::string("tool-1.4-linux-") + name + ".zip", other}},
                                {{"tool-1.5-linux-x86_64.zip", linux_one}, {"extra-1.5.zip", other}, {"more-1.5.zip", other}});
        CHECK(!has(kept, Level::lost, "package"));
    }
}

// PowerShell writes a mark in front of a text, and some versions two bytes for each letter.
static void lists_of_checksums() {
    const Data zip = make_zip({{"tool", elf("GLIBC_2.17")}});
    const std::string line = std::string(64, 'a') + "  tool-1.5-linux.zip\r\n";
    std::string wide = "\xff\xfe";
    for (const char c : line) wide += c, wide += '\0';
    for (const std::string& sums : {line, "\xef\xbb\xbf" + line, wide})
        CHECK(has(whole({{"tool-1.4-linux.zip", zip}}, {{"tool-1.5-linux.zip", zip}, {"SHA256SUMS.txt", text(sums)}}), Level::lost, "checksum", "SHA256SUMS.txt says aaaa"));
}

static void links_in_the_old_folder() {
    const Data zip = make_zip({{"tool", elf("GLIBC_2.17")}});
    (void)whole({{"tool-1.4-linux.zip", zip}}, {{"tool-1.5-linux.zip", zip}});
    std::error_code problem;  // Windows makes links only with special rights
    fs::create_symlink(place / "nowhere.zip", place / "old" / "tool-1.4-macos.zip", problem);
    if (!problem) CHECK(has(compare_folders(), Level::unknown, "package", "tool-1.4-macos.zip"));
}

static std::vector<Finding> debs(const PackageOptions& a, const PackageOptions& b) {
    Options o;
    const Data x = make_deb(a), y = make_deb(b);
    return compare(*open_images(open_linux_package(Bytes(x))), *open_images(open_linux_package(Bytes(y))), o);
}
static std::vector<Finding> rpms(const PackageOptions& a, const PackageOptions& b) {
    Options o;
    const Data x = make_rpm(a), y = make_rpm(b);
    return compare(*open_linux_package(Bytes(x)), *open_linux_package(Bytes(y)), o);
}
static void packages_for_linux() {
    PackageOptions a;
    a.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}, {"usr/lib/systemd/system/tool.service", text("[Service]\nExecStart=/usr/bin/tool\n")}};
    PackageOptions b = a;
    b.version = "1.5.0-1";
    // An AppImage inside that cannot be opened any more hid what the package itself lost.
    Data image = appimage(image_gzip);
    a.files.push_back({"opt/part.AppImage", image, 0755});
    image[image.size() - image_gzip.size() + 20] = 3;
    b.files.pop_back();
    b.files.push_back({"opt/part.AppImage", image, 0755});
    CHECK(has(debs(a, b), Level::lost, "service", "tool.service"));

    // The same file in /bin and in /usr/bin.
    PackageOptions c, d;
    c.files = {{"bin/tool", elf("GLIBC_2.17"), 0755}}, c.rights = {{"bin/tool", "cap_net_raw=ep"}};
    d.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}}, d.rights = {{"usr/bin/tool", "cap_net_raw=ep"}}, d.version = "1.5.0-1";
    CHECK(!has(rpms(c, d), Level::lost, "permission"));
    d.rights.clear();
    CHECK(has(rpms(c, d), Level::lost, "permission", "cap_net_raw=ep"));

    // The shell runs the last line also when it ends with a backslash.
    PackageOptions e, f;
    e.files = f.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}, {"usr/lib/systemd/system/tool.service", text("[Service]\nExecStart=/usr/bin/tool\n")}};
    e.scripts = {{"postinst", "#!/bin/sh\nsystemctl enable tool.service\n"}}, f.version = "1.5.0-1";
    f.scripts = {{"postinst", "#!/bin/sh\nsystemctl enable tool.service \\\n"}};
    CHECK(!has(debs(e, f), Level::lost, "script") && !has(debs(e, f), Level::warning, "script"));
}

static std::vector<Finding> promised(const std::string& systems, const std::string& name, const std::vector<ZipItem>& items) {
    std::istringstream in(systems);
    Options o;
    o.promise = Promise(in), o.name = name;
    return check(*release(items), o);
}
static void promises() {
    // The library is only a link that leads nowhere, so the one of the system counts.
    const ZipItem tool{"tool", elf("GLIBCXX_3.4.33", true, "libstdc++.so.6")};
    CHECK(has(promised("ubuntu 22.04", "tool.zip", {tool, linked("libstdc++.so.6", "libstdc++.so.6.0.33")}), Level::lost, "promise"));
    CHECK(!has(promised("ubuntu 22.04", "tool.zip", {tool, linked("libstdc++.so.6", "libstdc++.so.6.0.33"), {"libstdc++.so.6.0.33", elf("GLIBC_2.17", false)}}), Level::lost, "promise"));

    const std::vector<ZipItem> late{{"tool", elf("GLIBC_2.38")}};
    const auto xenial = promised("ubuntu 16.04\nubuntu 22.04\ndebian 9", "tool-1.5-xenial.zip", late), stretch = promised("ubuntu 16.04\ndebian 9\ndebian 12", "tool-1.5-stretch.zip", late);
    CHECK(has(xenial, Level::lost, "promise", "ubuntu 16.04") && !has(xenial, Level::lost, "promise", "ubuntu 22.04") && !has(xenial, Level::lost, "promise", "debian 9"));
    CHECK(has(stretch, Level::lost, "promise", "debian 9") && !has(stretch, Level::lost, "promise", "debian 12") && !has(stretch, Level::lost, "promise", "ubuntu 16.04"));
    for (const char* older : {"tool-1.5-trusty.zip", "tool-1.5-jessie.zip", "tool-1.5.fc28.zip"}) CHECK(!has(promised("ubuntu 22.04", older, late), Level::lost, "promise"));
}

// A text file, and then an AppImage whose menu entry is a link that leads nowhere.
struct Mixed : Release {
    explicit Mixed(const std::string& number) {
        inner = open_zip(make_zip({{"a.txt", text("x\nX-AppImage-Version=" + number + "\n")}, {"Tool.AppImage", elf("GLIBC_2.4")}, linked("Tool.AppImage/tool.desktop", "gone.desktop")}));
        entries_ = inner->entries();
        entries_[1].opened = true;
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override { return inner->read(index, limit); }
    std::unique_ptr<Release> inner;
};
static void files() {
    Options o;
    CHECK(!has(compare(Mixed("1.4.0"), Mixed("1.4.0"), o), Level::lost, "version"));

    const ZipItem tool{"tool", elf("GLIBC_2.17"), 0100755};
    const auto outside = run({tool, linked("start", "tool")}, {tool, linked("start", "/usr/bin/tool")});
    CHECK(has(outside, Level::unknown, "file", "outside the release"));
    CHECK(!has(run({tool, linked("start", "/usr/bin/tool")}, {tool, linked("start", "/usr/bin/tool")}), Level::unknown, "file"));

    Options named;
    named.main = "tool";
    const std::vector<ZipItem> two{{"a/tool", elf("GLIBC_2.17")}, {"b/tool", elf("GLIBC_2.18")}};
    CHECK(has(run(two, two, named), Level::unknown, "version", "give the path of one"));

    for (const char* library : {"libmvec.so.1", "libanl.so.1", "libBrokenLocale.so.1"})
        CHECK(!has(run({{"tool", elf("GLIBC_2.17")}}, {{"tool", elf("GLIBC_2.17", true, "libc.so.6", {library})}}), Level::note, "library"));
}

// The part that is loaded can end long before the file does. Behind it come names for debuggers and the table of sections.
static void cut_programs() {
    for (const bool wide : {true, false}) {
        ElfOptions o;
        o.wide = wide;
        Data part = make_elf(o);
        const uint64_t table = part.size();
        for (unsigned i = 0; i < (wide ? 8u : 4u); ++i) part[(wide ? 40u : 32u) + i] = static_cast<uint8_t>(table >> (8 * i));
        const size_t sizes = wide ? 58 : 46;
        part[sizes] = wide ? 64 : 40, part[sizes + 1] = 0, part[sizes + 2] = 1, part[sizes + 3] = 0;
        Data whole_file = part;
        whole_file.resize(part.size() + 64);
        CHECK(has(run({{"tool", whole_file}}, {{"tool", part}}), Level::lost, "damaged", "cut short"));
        CHECK(!has(run({{"tool", whole_file}}, {{"tool", whole_file}}), Level::lost, "damaged"));
        CHECK(!has(run({{"tool", part}}, {{"tool", part}}), Level::lost, "damaged"));
        // What the program needs is still known, and the loader does not ask for the table.
        CHECK(has(run({{"tool", elf("GLIBC_2.4")}}, {{"tool", part}}), Level::lost, "damaged", "cut short"));
    }
}

int main() {
    place = fs::current_path() / "repairs-test";
    systems_inside();
    lists_of_checksums();
    links_in_the_old_folder();
    packages_for_linux();
    promises();
    files();
    cut_programs();
    fs::remove_all(place);
    return result();
}
