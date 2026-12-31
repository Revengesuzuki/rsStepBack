// SPDX-License-Identifier: GPL-3.0-or-later
// Whole releases: which file belongs to which, what is missing, and the lists of checksums.
#include <filesystem>
#include <fstream>

#include "compare_run.hpp"
#include "linux_samples.hpp"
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
    // Processors that are written in other ways, and the ones of routers. Without them such a package counted as one for any processor.
    for (const auto& [name, target] : std::vector<std::pair<const char*, const char*>>{
             {"tool-linux-mips.tar.gz", "Linux mips"}, {"tool_linux_mipsle", "Linux mipsle"}, {"tool-linux-mipsel.zip", "Linux mipsle"},
             {"tool-linux-mips64le.zip", "Linux mips64le"}, {"tool-linux-mips64.zip", "Linux mips64"}, {"tool-linux-ppc64el", "Linux ppc64le"},
             {"tool-powerpc64le-unknown-linux-gnu.zip", "Linux ppc64le"}, {"tool-powerpc64-unknown-linux-musl.zip", "Linux ppc64"}, {"tool-linux-ppcle_64.zip", "Linux ppc64le"},
             {"tool-linux-powerpc", "Linux ppc"}, {"tool-linux-s390_64.zip", "Linux s390x"}, {"tool-osx-aarch_64.zip", "macOS aarch64"},
             {"tool-linux-loong64.zip", "Linux loongarch64"}, {"tool-riscv64gc-unknown-linux-gnu.zip", "Linux riscv64"}, {"btool-m68k-linux.zip", "Linux m68k"},
             {"tool_1.4_windows_x32.zip", "Windows x86"}, {"tool_1.4_linux_32-bit.tar.gz", "Linux x86"}, {"tool-1.4-64-bit.exe", "Windows x86_64"},
             {"tool-win-64.zip", "Windows x86_64"}, {"tool-osx-64.zip", "macOS x86_64"}, {"tool-winx64.zip", "Windows x86_64"}, {"tool-linux-arm7.zip", "Linux arm"},
             {"tool-darwin64.zip", "macOS x86_64"}, {"tool-macos-intel.dmg", "macOS x86_64"}, {"tool-macos-apple-silicon.dmg", "macOS aarch64"},
             {"tool-1.4.pkg", "macOS"}, {"tool-1.4-1-x86_64.pkg.tar.zst", "Linux x86_64"}, {"tool-x86_64-musl.zip", "Linux x86_64"}, {"tool-gnu-amd64.zip", "Linux x86_64"},
             {"tool-sunos-x86_64.tar.gz", "Solaris x86_64"}, {"tool-dragonfly-amd64.zip", "DragonFly x86_64"}, {"tool-aix-ppc64.tar.gz", "AIX ppc64"},
             {"tool-haiku-amd64.zip", "Haiku x86_64"}, {"tool-plan9-386.zip", "Plan 9 x86"}, {"tool-illumos-amd64.zip", "illumos x86_64"},
             {"twin_tool-linux-x64.zip", "Linux x86_64"}, {"tool-v1.4-x86.64.AppImage", "Linux x86_64"}})
        if (targets_of(name) != Set{target}) ++failures, std::cerr << name << ": " << (targets_of(name).empty() ? "nothing" : *targets_of(name).begin()) << '\n';
    // Tools that work with phones or WebAssembly have those words in their own names.
    CHECK(targets_of("demo-ios-linux.zip").contains("Linux") && targets_of("demo-ios-win.zip").contains("Windows") && targets_of("demo-ios-mac.zip").contains("macOS"));
    CHECK(targets_of("demo-wasm-1.4.0-x86_64-linux.tar.gz") == Set{"Linux x86_64"} && targets_of("demo-wasi-24.0-arm64-macos.tar.gz") == Set{"macOS aarch64"});
    CHECK(targets_of("demo-android-1.4-linux-x86_64.zip").contains("Linux x86_64") && targets_of("demo-android_1.4_amd64.deb").contains("Linux x86_64"));
    CHECK(targets_of("tool-aarch64-linux-android.zip") == Set{"Android aarch64"} && targets_of("tool-aarch64-apple-ios.zip") == Set{"iOS aarch64"});
    CHECK(targets_of("tool-armv7-linux-androideabi.zip") == Set{"Android arm"} && targets_of("tool-aarch64-unknown-linux-ohos.zip") == Set{"OpenHarmony aarch64"});
    CHECK(targets_of("tool-wasm32-wasi.zip") == Set{"WebAssembly"} && targets_of("tool-ios.zip") == Set{"iOS"} && targets_of("tool-tvos.zip") == Set{"tvOS, watchOS or visionOS"});
    CHECK(targets_of("charm-1.4.zip").empty() && targets_of("winner.zip").empty() && targets_of("tool.jar").empty());
    CHECK(kind_of("SHA256SUMS") == Kind::checksum && kind_of("tool.zip.sig") == Kind::checksum && kind_of("latest-mac.yml") == Kind::update);
    for (const char* name : {"SHASUMS256.txt", "tool-1.4-SHA-256.txt", "tool.zip.sha256.txt", "tool_1.4_checksums.txt", "SHA1SUMS", "tool.zip.sha384", "SHA2-256SUMS", "tool.deb.gpgsig", "tool.zip.minisig2", "release.pub"}) CHECK(kind_of(name) == Kind::checksum);
    CHECK(kind_of("checksum-tool-1.4-linux.zip") == Kind::package && kind_of("tool-1.4.gz") == Kind::package);
    for (const char* name : {"tool.1.gz", "tool.fish", "tool.desktop", "VERSION"}) CHECK(kind_of(name) == Kind::other);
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
    // A word in the name of the project does not hide that the package for macOS is gone.
    all = whole({{"demo-wasm-1.4.0-x86_64-linux.zip", one}, {"demo-wasm-1.4.0-x86_64-macos.zip", win}}, {{"demo-wasm-1.5.0-x86_64-linux.zip", one}}, o);
    CHECK((f = find(all, Level::lost, "package")) && f->path == "demo-wasm-1.4.0-x86_64-macos.zip" && f->now == "the new release has none for macOS x86_64");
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
    // Packages for Linux are opened like the others.
    PackageOptions old_one, new_one;
    old_one.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}, {"usr/lib/systemd/system/tool.service", text("[Service]\nExecStart=/usr/bin/tool\n")}};
    new_one.files = {old_one.files[0]}, new_one.version = "1.5.0-1";
    all = whole({{"tool_1.4.0-1_amd64.deb", make_deb(old_one)}, {"tool-1.4.0-1.x86_64.rpm", make_rpm(old_one)}}, {{"tool_1.5.0-1_amd64.deb", make_deb(new_one)}, {"tool-1.5.0-1.x86_64.rpm", make_rpm(new_one)}}, o);
    CHECK(lost(all) == 2 && (f = find(all, Level::lost, "service")) && f->package.starts_with("tool") && !find(all, Level::unknown, "package"));
    new_one.version = old_one.version;
    all = whole({{"tool_1.4.0-1_amd64.deb", make_deb(old_one)}}, {{"tool_1.5.0-1_amd64.deb", make_deb(new_one)}}, o);
    CHECK((f = find(all, Level::lost, "version")) && f->package == "tool_1.5.0-1_amd64.deb");
    for (const bool rpm : {false, true}) {
        const Data good = rpm ? make_rpm(old_one) : make_deb(old_one);
        const std::string name = rpm ? "tool.x86_64.rpm" : "tool_amd64.deb";
        all = whole({{name, good}}, {{name, Data(good.begin(), good.end() - 200)}}, o);
        CHECK(lost(all) == 1 && find(all, Level::lost, "damaged"));
    }
    // Files that programs use to update themselves, and signatures.
    all = whole({{"tool-win.zip", win}, {"latest.yml", text("a")}, {"tool-win.zip.sig", text("b")}, {"notes.txt", text("c")}}, {{"tool-win.zip", win}}, o);
    CHECK(std::count_if(all.begin(), all.end(), [](const Finding& x) { return x.level == Level::warning && x.check == "package"; }) == 2 && find(all, Level::note, "package"));
    // The checksum of a package that is gone is not another finding.
    all = whole({{"a-linux.zip", one}, {"a-win.zip", win}, {"a-win.zip.sha256", text("b")}}, {{"a-linux.zip", one}}, o);
    CHECK(lost(all) == 1 && !find(all, Level::warning, "package"));
    // Another processor does not stand for the one that is gone, also when few programs are built for it.
    all = whole({{"tool-linux-arm64", text("a")}, {"tool-linux-mips", text("b")}}, {{"tool-linux-mips", text("b")}}, o);
    CHECK((f = find(all, Level::lost, "package")) && f->path == "tool-linux-arm64" && f->now == "the new release has none for Linux aarch64");
    // An .apk is for Android when it is a zip file and for Alpine Linux otherwise.
    all = whole({{"tool-x86_64.apk", one}, {"tool-x86_64.deb", text("deb")}}, {{"tool-x86_64.deb", text("deb")}}, o);
    CHECK((f = find(all, Level::lost, "package")) && f->now == "the new release has none for Android x86_64");
    all = whole({{"tool-x86_64.apk", text("\x1f\x8b")}, {"tool-x86_64.deb", text("deb")}}, {{"tool-x86_64.deb", text("deb")}}, o);
    CHECK(lost(all) == 0 && find(all, Level::warning, "package"));
    // Releases that are only counted, or named by a date.
    for (const auto& [x, y] : {std::pair<std::string, std::string>{"131", "132"}, {"9", "10"}, {"2026-11-30", "2026-12-31"}, {"20261130", "20261231"}, {"20261130-113634-bbcac864", "20261231-202157-1e552d76"}, {"1.4.0-1", "1.5.0"}}) {
        all = whole({{"tool-v" + x + "-linux-x86_64.zip", one}, {"tool-v" + x + "-node.zip", one}, {"tool-v" + x + "-node.zip.sha256", text("a")}},
                    {{"tool-v" + y + "-linux-x86_64.zip", one}, {"tool-v" + y + "-node.zip", one}, {"tool-v" + y + "-node.zip.sha256", text("a")}}, o, &(count = {}));
        CHECK(count.compared == 2 && count.missing == 0 && !find(all, Level::note, "name") && !find(all, Level::warning, "package"));
    }
    // The signature of a package with a new name has a new name too.
    all = whole({{"tool-linux.zip", one}, {"tool-linux.zip.sig", text("b")}}, {{"app-linux.zip", one}, {"app-linux.zip.sig", text("b")}}, o);
    CHECK(find(all, Level::note, "name") && !find(all, Level::warning, "package"));
    // Many new names are one finding.
    Files many[2];
    for (const char* t : {"linux-x86_64", "linux-arm64", "freebsd-x86_64", "freebsd-arm64", "openbsd-x86_64", "netbsd-x86_64"})
        many[0].push_back({std::string("tool-") + t + ".zip", one}), many[1].push_back({std::string("app_") + t + ".zip", one});
    all = whole(many[0], many[1], o);
    CHECK((f = find(all, Level::note, "name")) && f->also.size() == 5 && std::count_if(all.begin(), all.end(), [](const Finding& x) { return x.check == "name"; }) == 1);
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
    // GitHub puts dots in the place of spaces and brackets when a file is uploaded.
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"My.Tool.x64.bin", text("abc")}, {"SHA256SUMS", text(abc + "  My Tool (x64).bin")}}, o);
    CHECK(!find(all, Level::warning, "checksum") && !find(all, Level::lost, "checksum"));
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"My.Tool.x64.bin", text("abd")}, {"SHA256SUMS", text(abc + "  My Tool (x64).bin")}}, o);
    CHECK(find(all, Level::lost, "checksum"));
    // Two files with one name, each next to its own checksum.
    for (const bool only_hash : {true, false}) {
        const std::string rest = only_hash ? "" : "  tool";
        const Files both = {{"linux/tool", text("abc")}, {"linux/tool.sha256", text(abc + rest)}, {"mac/tool", text("")}, {"mac/tool.sha256", text("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" + rest)}};
        all = whole(both, both, o);
        CHECK(!find(all, Level::lost, "checksum") && !find(all, Level::warning, "checksum"));
    }
    // Only a hash, in a file that is not called like the package.
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"SHA256SUMS", text(abc)}}, o);
    CHECK(!find(all, Level::lost, "checksum") && !find(all, Level::warning, "checksum") && find(all, Level::unknown, "checksum"));
    all = whole({{"tool-win.zip", win}}, {{"tool-win.zip", win}, {"tool-win.sha256", text(abc)}}, o);
    CHECK((f = find(all, Level::lost, "checksum")) && f->path == "tool-win.zip");
    // Folders of the jobs that built the packages are looked into, unpacked packages are not.
    all = whole({{"linux/tool-linux.zip", one}, {"win/tool-win.zip", win}}, {{"tool-linux.zip", one}, {"w/tool-win.zip", win}}, o);
    CHECK(lost(all) == 0 && !find(all, Level::note, "name"));
    DAMAGED("do not unpack", whole({{"a/b/c.zip", one}}, {{"a.zip", one}}, o));
    DAMAGED("has no packages", whole({{"a.zip", one}}, {{"notes.txt", text("x")}}, o));
    fs::remove_all(place);
    return result();
}
