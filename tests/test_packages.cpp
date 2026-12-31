// SPDX-License-Identifier: GPL-3.0-or-later
// Whole releases: which file belongs to which, what is missing, and the lists of checksums.
#include <filesystem>
#include <fstream>

#include "compare_run.hpp"
#include "packages.hpp"

namespace fs = std::filesystem;

using Files = std::vector<std::pair<std::string, Data>>;

static Data text(const std::string& s) { return {s.begin(), s.end()}; }
static fs::path place;

static std::vector<Finding> whole(const Files& a, const Files& b, Options o = {}, PackageCount* count = nullptr) {
    fs::remove_all(place);
    for (const auto& [side, files] : {std::pair{"old", &a}, {"new", &b}}) {
        fs::create_directories(place / side);
        for (const auto& [name, data] : *files) {
            fs::create_directories((place / side / name).parent_path());
            std::ofstream(place / side / name, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        }
    }
    PackageCount here;
    return compare_packages(place / "old", place / "new", o, count ? *count : here);
}

int main() {
    place = fs::current_path() / "packages-test";
    using Set = std::set<std::string>;
    CHECK(targets_of("tool-1.4-linux-x86_64.tar.gz") == Set{"Linux x86_64"});
    CHECK(targets_of("tool-aarch64-apple-darwin.tar.xz") == Set{"macOS aarch64"});
    CHECK(targets_of("tool-x86_64-pc-windows-msvc.zip") == Set{"Windows x86_64"});
    CHECK(targets_of("tool-i686-pc-windows-gnu.zip") == Set{"Windows x86"});
    CHECK(targets_of("tool_1.4_amd64.deb") == Set{"Linux x86_64"});
    CHECK(targets_of("tool-darwin-universal.zip") == (Set{"macOS aarch64", "macOS x86_64"}));
    CHECK(targets_of("tool-win32-x64.zip") == Set{"Windows x86_64"});
    CHECK(targets_of("tool-win32.zip") == Set{"Windows x86"});
    CHECK(targets_of("tool-mac.dmg") == Set{"macOS"});
    CHECK(targets_of("tool-arm-unknown-linux-gnueabihf.tar.gz") == Set{"Linux arm"});
    CHECK(targets_of("tool-linux-armv7.tar.gz") == Set{"Linux arm"});
    CHECK(targets_of("charm-1.4.zip").empty() && targets_of("winner.zip").empty() && targets_of("tool.jar").empty());
    CHECK(kind_of("SHA256SUMS") == Kind::checksum && kind_of("tool.zip.sig") == Kind::checksum && kind_of("latest-mac.yml") == Kind::update);
    CHECK(kind_of("notes.txt") == Kind::other && kind_of("tool-linux") == Kind::package);
    CHECK(common_version({"a-1.4.0-linux.zip", "a-1.4.0-ubuntu-22.04.deb", "a.zip"}) == "1.4.0");
    CHECK(common_version({"a-1.4.0.zip", "b-2.0.0.zip", "c.zip"}).empty());
    CHECK(package_key("Tool-v1.4.0-x86_64.zip", "1.4.0") == "tool-v#-x86_64.zip");
    CHECK(package_key("tool-1.5.0-rc.2-linux.zip", "1.5.0") == "tool-#-linux.zip");
    CHECK(package_key("tool-1.5.0-arm64.zip", "1.5.0") == "tool-#-arm64.zip" && package_key("tool-1.5.0-beos.zip", "1.5.0") == "tool-#-beos.zip");
    CHECK(package_key("tool-11.5.0.zip", "1.5.0") == "tool-11.5.0.zip" && package_key("tool_1_5_0.zip", "1.5.0") == "tool_#.zip");

    const Data one = make_zip({{"bin/tool", elf("GLIBC_2.17")}}), newer = make_zip({{"bin/tool", elf("GLIBC_2.38")}});
    const Data win = make_zip({{"tool.exe", exe(1)}});
    Options o;
    o.main = "none";
    PackageCount count;
    // Every package is there under its new number.
    auto all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool-1.4.0-windows-x86_64.zip", win}}, {{"tool-1.5.0-linux-x86_64.zip", one}, {"tool-1.5.0-windows-x86_64.zip", win}}, o, &count);
    CHECK(lost(all) == 0 && !find(all, Level::warning, "package") && !find(all, Level::note, "name"));
    CHECK(count.compared == 2 && count.missing == 0 && count.added == 0);
    // One job of the build failed, so a system has no package.
    count = {};
    all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool-1.4.0-linux-aarch64.zip", one}, {"tool-1.4.0-windows-x86_64.zip", win}},
                {{"tool-1.5.0-linux-x86_64.zip", one}, {"tool-1.5.0-windows-x86_64.zip", win}}, o, &count);
    const Finding* f = find(all, Level::lost, "package");
    CHECK(f && f->path == "tool-1.4.0-linux-aarch64.zip" && f->now == "the new release has none for Linux aarch64" && lost(all) == 1 && count.missing == 1);
    for (const char* line : {"package Linux aarch64", "package tool-1.5.0-linux-aarch64.zip", "package Linux"}) {
        o.accepted = accept(line);
        all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool-1.4.0-linux-aarch64.zip", one}}, {{"tool-1.5.0-linux-x86_64.zip", one}}, o);
        CHECK(lost(all) == 0 && find(all, Level::accepted, "package") && !find(all, Level::note, "accept"));
    }
    o.accepted = accept("gone nothing");
    all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool-1.4.0-windows-x86_64.zip", win}}, {{"tool-1.5.0-linux-x86_64.zip", one}, {"tool-1.5.0-windows-x86_64.zip", win}}, o);
    CHECK(std::count_if(all.begin(), all.end(), [](const Finding& x) { return x.check == "accept"; }) == 1);
    o.accepted = {};
    // Another format for the same system is a warning, and so is musl next to glibc.
    all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool-1.4.0-linux-x86_64-musl.zip", one}}, {{"tool-1.5.0-linux-x86_64.zip", one}}, o);
    CHECK(lost(all) == 0 && find(all, Level::warning, "package"));
    o.strict = true;
    all = whole({{"tool-1.4.0-linux-x86_64.zip", one}, {"tool_1.4.0_amd64.deb", text("deb")}}, {{"tool-1.5.0-linux-x86_64.zip", one}}, o);
    CHECK(find(all, Level::lost, "package"));
    o.strict = false;
    // A loss inside a package names it.
    all = whole({{"tool-1.4.0-linux-x86_64.zip", one}}, {{"tool-1.5.0-linux-x86_64.zip", newer}}, o);
    f = find(all, Level::lost, "glibc");
    CHECK(f && f->package == "tool-1.5.0-linux-x86_64.zip" && f->path == "bin/tool");
    // The name has no processor, or not even a system: the programs inside say it.
    all = whole({{"tool-linux.zip", one}, {"tool-mac.zip", win}, {"tool.zip", win}}, {{"tool-linux.zip", one}, {"tool-mac.zip", win}}, o);
    CHECK((f = find(all, Level::lost, "package")) && f->path == "tool.zip" && f->now == "the new release has none for Windows x86_64");
    // A name that says all of it is not mixed with what the programs inside call their processor.
    all = whole({{"tool-1.0.1-a-linux-ppc64le.zip", one}, {"tool-1.0.1-b-linux-ppc64le.zip", one}}, {{"tool-1.0.2-a-linux-ppc64le.zip", one}}, o);
    CHECK(lost(all) == 0 && find(all, Level::warning, "package"));
    // The only package for a system got a new name.
    all = whole({{"tool-linux.zip", one}, {"tool-win.zip", win}}, {{"app-linux.zip", one}, {"tool-win.zip", win}}, o);
    CHECK((f = find(all, Level::note, "name")) && f->path == "app-linux.zip" && f->before == "tool-linux.zip" && lost(all) == 0);
    // The order of the systems in the name of a wheel says nothing, and one for another Python is another package.
    all = whole({{"t-1.0.1-cp310-cp310-manylinux_2_17_x86_64.manylinux2014_x86_64.whl", one}}, {{"t-1.0.2-cp310-cp310-manylinux2014_x86_64.manylinux_2_17_x86_64.whl", one}}, o);
    CHECK(lost(all) == 0 && !find(all, Level::note, "name") && !find(all, Level::warning, "package"));
    all = whole({{"t-1.0.1-cp310-cp310-win_amd64.whl", win}}, {{"t-1.0.2-cp311-cp311-win_amd64.whl", win}}, o);
    CHECK(find(all, Level::warning, "package") && !find(all, Level::note, "name"));
    // The number of a system in a name is not the one of the release, and a plugin can have its own.
    const auto tool = [](uint32_t n) { return make_zip({{"tool.exe", exe(n)}}); };
    Options p;
    all = whole({{"tool-glibc2.17.zip", tool(1)}, {"b-glibc2.17.zip", tool(1)}}, {{"tool-glibc2.17.zip", tool(2)}, {"b-glibc2.17.zip", tool(2)}}, p);
    CHECK(lost(all) == 0 && !find(all, Level::warning, "version"));
    p.old_version = "1.0.1", p.new_version = "1.0.2";
    all = whole({{"tool-win-10.0.zip", tool(1)}}, {{"tool-win-10.0.zip", tool(1)}}, p);
    CHECK((f = find(all, Level::lost, "version")) && f->package == "tool-win-10.0.zip");
    all = whole({{"tool-1.0.1-win.zip", tool(1)}, {"more-1.0.1-win.zip", tool(1)}, {"plugin-1.0.5-win.zip", tool(5)}},
                {{"tool-1.0.2-win.zip", tool(2)}, {"more-1.0.2-win.zip", tool(2)}, {"plugin-1.0.6-win.zip", tool(5)}});
    CHECK(lost(all) == 1 && (f = find(all, Level::lost, "version")) && f->package == "plugin-1.0.6-win.zip");
    // Empty, damaged and unreadable packages.
    all = whole({{"tool-linux.zip", one}, {"tool-win.zip", win}}, {{"tool-linux.zip", {}}, {"tool-win.zip", Data(win.begin(), win.begin() + 40)}}, o);
    CHECK((f = find(all, Level::lost, "empty")) && f->path == "tool-linux.zip");
    CHECK((f = find(all, Level::lost, "damaged")) && f->path == "tool-win.zip");
    all = whole({{"tool-win.msi", text("msi")}}, {{"tool-win.msi", text("msi")}}, o);
    CHECK(lost(all) == 0 && find(all, Level::unknown, "package"));
    // Files that programs use to update themselves, and signatures.
    all = whole({{"tool-win.zip", win}, {"latest.yml", text("a")}, {"tool-win.zip.sig", text("b")}, {"notes.txt", text("c")}}, {{"tool-win.zip", win}}, o);
    CHECK(std::count_if(all.begin(), all.end(), [](const Finding& x) { return x.level == Level::warning && x.check == "package"; }) == 2 && find(all, Level::note, "package"));
    // The checksum of a package that is gone is not another finding.
    all = whole({{"a-linux.zip", one}, {"a-win.zip", win}, {"a-win.zip.sha256", text("b")}}, {{"a-linux.zip", one}}, o);
    CHECK(lost(all) == 1 && !find(all, Level::warning, "package"));
    // Checksums, in the forms that are in use.
    fs::create_directories(place);
    std::ofstream(place / "abc", std::ios::binary) << "abc";
    const std::string abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    CHECK(sha256(place / "abc") == abc);
    std::ofstream(place / "abc", std::ios::binary) << std::string(1000000, 'a');
    CHECK(sha256(place / "abc") == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (const std::string& line : {abc + "  data.bin\n", abc + " *dist/data.bin\r\n", "SHA256 (data.bin) = " + abc + "\n"}) {
        all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"data.bin", text("abc")}, {"SHA256SUMS", text(line)}}, o);
        CHECK(!find(all, Level::lost, "checksum") && !find(all, Level::warning, "checksum"));
        all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"data.bin", text("abd")}, {"SHA256SUMS", text(line)}}, o);
        CHECK((f = find(all, Level::lost, "checksum")) && f->path == "data.bin");
    }
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"tool-win.zip.sha256", text(abc)}}, o);
    CHECK(find(all, Level::lost, "checksum"));
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"SHA256SUMS", text(abc + "  tool-mac.zip")}}, o);
    CHECK(find(all, Level::warning, "checksum"));
    // Folders of the jobs that built the packages are looked into, unpacked packages are not.
    all = whole({{"linux/tool-linux.zip", one}, {"win/tool-win.zip", win}}, {{"tool-linux.zip", one}, {"w/tool-win.zip", win}}, o);
    CHECK(lost(all) == 0 && !find(all, Level::note, "name"));
    DAMAGED("do not unpack", whole({{"a/b/c.zip", one}}, {{"a.zip", one}}, o));
    DAMAGED("has no packages", whole({{"a.zip", one}}, {{"notes.txt", text("x")}}, o));
    fs::remove_all(place);
    return result();
}
