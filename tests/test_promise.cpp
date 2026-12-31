// SPDX-License-Identifier: GPL-3.0-or-later
// One release against the systems its project names. Each rule with a release that breaks it and one that does not.
#include <filesystem>
#include <fstream>
#include <tuple>

#include "compare_run.hpp"
#include "linux_samples.hpp"
#include "packages.hpp"

namespace fs = std::filesystem;

static Promise promise(const std::string& text) {
    std::istringstream in(text);
    return Promise(in);
}
static std::vector<Finding> held(const Release& r, const std::string& lines, const std::string& name = "tool.zip", Options o = {}) {
    o.promise = promise(lines), o.name = name;
    return check(r, o);
}
static std::vector<Finding> held(const std::vector<ZipItem>& files, const std::string& lines, const std::string& name = "tool.zip", Options o = {}) {
    return held(*release(files), lines, name, std::move(o));
}
static std::vector<Finding> held(const Data& package, const std::string& lines, const std::string& name) { return held(*open_linux_package(Bytes(package)), lines, name); }

// The levels in their order and the text of the first finding, "L" for a loss.
static bool is(const std::vector<Finding>& all, const std::string& levels, const std::string& text = "") {
    std::string got, shown;
    for (const Finding& f : all) {
        got += "LWAN?"[static_cast<int>(f.level)];
        shown += f.check + ' ' + f.path + " | " + f.before + " | " + f.now + '\n';
    }
    const bool good = got == levels && shown.find(text) != std::string::npos;
    if (!good) std::cerr << "found " << got << ":\n" << shown;
    return good;
}

static Data pe(uint16_t major, uint16_t minor = 0, const std::string& library = "KERNEL32.dll", const std::string& function = "ExitProcess", uint16_t machine = 0x8664) {
    PeOptions o;
    o.major = major, o.minor = minor, o.machine = machine;
    o.imports = {{library, {function}}};
    return make_pe(o);
}
static Data mac(uint32_t major, uint32_t minor = 0, uint32_t cpu = 0x01000007) {
    MachOptions o;
    o.cpu = cpu, o.minimum = major << 16 | minor << 8, o.libraries = {"/usr/lib/libSystem.B.dylib"};
    return make_macho(o);
}
// The first command of make_macho() says which system it is built for, 1 for macOS and 2 for iOS.
static Data built_for(uint32_t platform, uint32_t command = 0x32) {
    Data out = mac(17);
    out[32] = static_cast<uint8_t>(command), out[40] = static_cast<uint8_t>(platform);
    return out;
}
// The byte behind the version of ELF names the system, 9 for FreeBSD.
static Data elf_for(uint8_t system, bool dynamic) {
    ElfOptions o;
    o.dynamic = dynamic;
    Data out = make_elf(o);
    out[7] = system;
    return out;
}
static Data plist(const std::string& version) {
    return bytes_of("<plist><dict><key>LSMinimumSystemVersion</key><string>" + version + "</string></dict></plist>");
}

static void lines() {
    CHECK(promise("# all\n\n  Ubuntu   22.04 \r\nenterprise linux 9\nglibc 2.17\nwindows 8.1\nmacos 11\n").lines.size() == 5);
    CHECK(promise("Ubuntu   22.04").lines[0].text == "ubuntu 22.04");
    for (const char* wrong : {"ubuntu 22.10", "ubuntu", "fedora 40", "windows 9", "windows", "macos big", "glibc 2", "glibc", "22.04", "debian 12 or 13"}) DAMAGED("no system that rsStepBack knows", promise(wrong));
    DAMAGED("line 3: \"debian 12\" is there twice", promise("debian 12\n\nDebian 12"));
    DAMAGED("names no system", promise("# nothing\n"));
}

static void on_linux() {
    CHECK(is(held({{"tool", elf("GLIBC_2.35")}}, "ubuntu 22.04"), ""));
    CHECK(is(held({{"tool", elf("GLIBC_2.36")}}, "ubuntu 22.04"), "L", "promise tool | ubuntu 22.04, which has glibc 2.35 | needs GLIBC_2.36 from libc.so.6"));
    CHECK(is(held({{"tool", elf("GLIBC_2.36")}}, "ubuntu 22.04\ndebian 12\ndebian 11"), "LL"));
    CHECK(is(held({{"tool", elf("GLIBC_2.18")}}, "glibc 2.17"), "L", "| glibc 2.17 |"));
    CHECK(is(held({{"tool", elf("GLIBC_2.17")}}, "glibc 2.17\nenterprise linux 7"), ""));
    // Red Hat has added a part of 2.35.
    CHECK(is(held({{"tool", elf("GLIBC_2.35")}}, "enterprise linux 9"), "?", "a part of 2.35"));
    CHECK(is(held({{"tool", elf("GLIBC_2.36")}}, "enterprise linux 9"), "L"));
    // libstdc++, by both of its names. "glibc" says nothing about it.
    CHECK(is(held({{"tool", elf("GLIBCXX_3.4.31", true, "libstdc++.so.6")}}, "ubuntu 22.04"), "L", "which has libstdc++.so.6.0.30"));
    CHECK(is(held({{"tool", elf("GLIBCXX_3.4.30", true, "libstdc++.so.6")}}, "ubuntu 22.04"), ""));
    CHECK(is(held({{"tool", elf("CXXABI_1.3.14", true, "libstdc++.so.6")}}, "ubuntu 22.04"), "L"));
    CHECK(is(held({{"tool", elf("CXXABI_1.3.13", true, "libstdc++.so.6")}}, "ubuntu 22.04"), ""));
    CHECK(is(held({{"tool", elf("GLIBCXX_3.4.31", true, "libstdc++.so.6")}}, "glibc 2.17"), ""));
    CHECK(is(held({{"bin/tool", elf("GLIBCXX_3.4.33", true, "libstdc++.so.6")}, {"lib/libstdc++.so.6", elf("GLIBC_2.17", false)}}, "ubuntu 20.04"), ""));
    // A library that the program loads counts, one that nothing loads does not.
    const Data user = elf("GLIBC_2.17", true, "libc.so.6", {"libpart.so.1"});
    CHECK(is(held({{"tool", user}, {"libpart.so.1", elf("GLIBC_2.38", false)}}, "ubuntu 22.04"), "L", "in libpart.so.1"));
    CHECK(is(held({{"tool", user}, {"plugin.so", elf("GLIBC_2.38", false)}}, "ubuntu 22.04"), ""));
    // A release of libraries, programs for tests, and copies.
    CHECK(is(held({{"libpart.so.1", elf("GLIBC_2.38", false)}}, "ubuntu 22.04"), "L"));
    CHECK(is(held({{"tool", elf("GLIBC_2.17")}, {"tests/tool_test", elf("GLIBC_2.38")}}, "ubuntu 22.04"), ""));
    const auto twice = held({{"a", elf("GLIBC_2.38")}, {"b", elf("GLIBC_2.38")}}, "ubuntu 22.04");
    CHECK(is(twice, "L") && twice[0].also == std::vector<std::string>{"b"});
    // Programs for musl start without glibc or not at all.
    ElfOptions musl;
    musl.library = "libc.musl-x86_64.so.1", musl.versions = {};
    CHECK(is(held({{"tool", make_elf(musl)}}, "ubuntu 22.04"), "?", "is built for musl"));
    // Solaris and Android have a library called "libc.so" too, so that name alone does not say which system it is.
    musl.library = "libc.so";
    CHECK(is(held({{"tool", make_elf(musl)}}, "ubuntu 22.04"), "?", "needs libc.so, the C library of musl, Android or Solaris"));
    musl.library = "libc.so.1";
    CHECK(is(held({{"tool", make_elf(musl)}}, "ubuntu 22.04"), "?", "has no program for it"));
    musl.library = "libc.so", musl.more_libraries = {"liblog.so"};
    CHECK(is(held({{"tool", make_elf(musl)}}, "ubuntu 22.04"), "?", "has no program for it"));
    // A project can have a library with the name of the one for messages on Android.
    ElfOptions own;
    own.more_libraries = {"liblog.so"}, own.versions = {{"GLIBC_2.38", false, "puts"}};
    CHECK(is(held({{"tool", make_elf(own)}}, "ubuntu 22.04"), "L", "needs GLIBC_2.38"));
    ElfOptions alone;
    alone.dynamic = false;
    CHECK(is(held({{"tool", make_elf(alone)}}, "ubuntu 16.04\nglibc 2.5"), ""));
    Data cut = elf("GLIBC_2.38");
    cut.resize(cut.size() / 2);
    CHECK(is(held({{"tool", elf("GLIBC_2.17")}, {"cut", cut}}, "ubuntu 22.04"), "?", "promise cut |  | could not be read"));
    CHECK(is(held({{"notes.txt", bytes_of("nothing")}}, "ubuntu 22.04"), "?", "has no program for it"));
    CHECK(is(held({{"tool.exe", pe(6)}}, "ubuntu 22.04"), "?", "has no program for it"));
}

// The name of a package says which system it is for.
static void named() {
    const std::vector<ZipItem> newest{{"tool", elf("GLIBC_2.38")}};
    CHECK(is(held(newest, "ubuntu 22.04\nubuntu 24.04", "tool-ubuntu-24.04.zip"), "?", "| ubuntu 22.04 | has no program"));
    CHECK(is(held(newest, "ubuntu 22.04", "tool-ubuntu-22.04.zip"), "L"));
    CHECK(is(held(newest, "enterprise linux 8\ndebian 11", "tool-ubuntu.zip"), "??"));
    CHECK(is(held(newest, "ubuntu 22.04", "tool-ubuntu.zip"), "L"));
    CHECK(is(held(newest, "ubuntu 22.04", "tool-1.4.fc40.x86_64.zip"), "?"));
    // Between two versions of the table, and with a number that is the one of the release.
    CHECK(is(held(newest, "ubuntu 22.04\nglibc 2.17", "tool-Ubuntu-25.04-x86_64.zip"), "??"));
    CHECK(is(held(newest, "ubuntu 22.04", "tool-ubuntu64-questing.zip"), "?"));
    CHECK(is(held(newest, "enterprise linux 8\nenterprise linux 9", "tool-RHEL-AlmaLinux-9.zip"), "L?", "| enterprise linux 9,"));
    CHECK(is(held(newest, "debian 11\ndebian 12", "tool-debian-12.zip"), "L?", "| debian 12,"));
    CHECK(is(held(newest, "debian 11", "tool-debian-1.4.0.zip"), "L"));
    // A file for Windows in a package for Linux is not what the promise is about.
    CHECK(is(held({{"tool", elf("GLIBC_2.17")}, {"launcher.exe", pe(10)}}, "windows 7", "tool-linux-x86_64.zip"), "?"));
}

static void packages_for_linux() {
    PackageOptions o;
    o.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}};
    o.needs = {"libc6 (>= 2.36)"};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "L", "asks for libc6 (>= 2.36)"));
    CHECK(is(held(make_deb(o), "debian 12", "tool.deb"), ""));
    CHECK(is(held(make_deb(o), "enterprise linux 9", "tool.deb"), "?"));
    o.needs = {"libstdc++6 (>= 13.1)"};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "L", "asks for libstdc++6"));
    CHECK(is(held(make_deb(o), "ubuntu 24.04", "tool.deb"), ""));
    // One of two is enough, and other packages are not in the table.
    o.needs = {"libc6 (>= 2.38) | libc6-old", "libssl3 (>= 9)", "libc6 (<< 2.17)"};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), ""));
    o.needs = {"libc6 (>= 2.36)"}, o.version = "1.4.0-1~noble";
    CHECK(is(held(make_deb(o), "ubuntu 22.04\nubuntu 24.04", "tool.deb"), "?", "| ubuntu 22.04 |"));
    // The package itself counts for a promise only when a program in it does, or when it has none. iPhones have .deb packages too.
    o.needs = {"libc6 (>= 2.17)"}, o.version = "1.4.0-1";
    o.files = {{"Applications/Tool.app/Tool", built_for(2), 0755}};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "?", "has no program for it"));
    o.files = {{"var/tmp/Tool.ipa", bytes_of("x"), 0644}};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "?", "has no program for it"));
    ElfOptions musl;
    musl.library = "libc.musl-x86_64.so.1", musl.versions = {};
    o.files = {{"usr/bin/tool", make_elf(musl), 0755}};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "?", "is built for musl"));
    o.files.push_back({"usr/bin/other", elf("GLIBC_2.17"), 0755});
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), ""));
    o.files = {{"usr/bin/tool", bytes_of("#!/bin/sh\n"), 0755}};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), ""));
    o.needs = {"libc6 (>= 2.36)"}, o.files = {{"usr/bin/tool", make_elf(musl), 0755}};
    CHECK(is(held(make_deb(o), "ubuntu 22.04", "tool.deb"), "L", "asks for libc6 (>= 2.36)"));
    o.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}};
    o.needs = {"glibc >= 2.38"};
    CHECK(is(held(make_rpm(o), "enterprise linux 9", "tool.rpm"), "L", "asks for glibc >= 2.38"));
    CHECK(is(held(make_rpm(o), "enterprise linux 10\n", "tool.rpm"), ""));
    CHECK(is(held(make_rpm(o), "ubuntu 24.04", "tool.rpm"), "?"));
    o.needs = {}, o.files = {{"usr/bin/tool", elf("GLIBC_2.38"), 0755}};
    CHECK(is(held(make_rpm(o), "enterprise linux 9\nglibc 2.38", "tool.rpm"), "L"));
}

static void on_windows() {
    Options table;
    std::istringstream text("ExitProcess\tkernel32.dll\t5.0\nLater\tkernel32.dll\t10.0.14393\nNewest\tkernel32.dll\t10.0.22000\n");
    table.windows = WindowsTable(text);
    const auto run = [&](const Data& program, const std::string& line) { return held({{"tool.exe", program}}, line, "tool.zip", table); };
    CHECK(is(run(pe(6, 1), "windows 7"), ""));
    CHECK(is(run(pe(6, 2), "windows 7"), "L", "is for Windows 6.2 and newer"));
    CHECK(is(run(pe(10), "windows 8.1"), "L"));
    CHECK(is(run(pe(10), "windows 10\nwindows 11"), ""));
    CHECK(is(run(pe(6, 0, "api-ms-win-core-synch-l1-2-1.dll", "Sleep"), "windows 7"), "L?", "loads api-ms-win-core-synch-l1-2-1.dll at start"));
    CHECK(is(run(pe(6, 0, "api-ms-win-core-synch-l1-2-1.dll", "Sleep"), "windows 10"), "?"));
    CHECK(is(run(pe(6, 0, "api-ms-win-crt-runtime-l1-1-0.dll", "exit"), "windows 7"), "N", "after an update"));
    CHECK(is(run(pe(6, 0, "KERNEL32.dll", "Later"), "windows 8"), "L", "uses Later from kernel32.dll, which is there since 10.0.14393"));
    CHECK(is(run(pe(6, 0, "KERNEL32.dll", "Later"), "windows 10"), "?", "uses Later"));
    CHECK(is(run(pe(6, 0, "KERNEL32.dll", "Later"), "windows 11"), ""));
    CHECK(is(run(pe(6, 0, "KERNEL32.dll", "Newest"), "windows 10"), "L"));
    CHECK(is(run(pe(6, 0, "KERNEL32.dll", "Unknown"), "windows 10"), "?", "not in the Windows table"));
    CHECK(is(held({{"tool.exe", pe(6)}}, "windows 10"), "?", "without --windows-table"));
    // Windows for ARM begins with version 10.
    CHECK(is(run(pe(10, 0, "KERNEL32.dll", "ExitProcess", 0xaa64), "windows 7\nwindows 10"), "?", "| windows 7 | has no program"));
}

static void on_macos() {
    CHECK(is(held({{"tool", mac(11)}}, "macos 11"), ""));
    CHECK(is(held({{"tool", mac(11)}}, "macos 10.15"), "L", "is for macOS 11"));
    CHECK(is(held({{"tool", mac(12, 3)}}, "macos 12"), "L"));
    // The first macOS for Apple's processors is 11.
    CHECK(is(held({{"tool", make_fat({mac(10, 13), mac(11, 0, 0x0100000c)})}}, "macos 10.13"), ""));
    CHECK(is(held({{"tool", make_fat({mac(10, 13), mac(12, 0, 0x0100000c)})}}, "macos 11"), "L", "by the header for arm64"));
    // The Finder goes by the Info.plist.
    const std::string in = "Tool.app/Contents/";
    CHECK(is(held({{in + "Info.plist", plist("12.0")}, {in + "MacOS/tool", mac(11)}}, "macos 11"), "L", "Info.plist | macos 11 | is for macOS 12.0"));
    CHECK(is(held({{in + "Info.plist", plist("11.0")}, {in + "MacOS/tool", mac(12)}}, "macos 11"), ""));
}

// Programs in the same formats for systems that no line can name. They keep no promise and break none.
static void for_others() {
    CHECK(is(held({{"Payload/Tool.app/Tool", built_for(2)}}, "macos 12"), "?", "has no program for it"));
    CHECK(is(held({{"tool", built_for(0, 0x25)}}, "macos 12"), "?", "has no program for it"));
    CHECK(is(held({{"tool", make_fat({built_for(2), built_for(7)})}}, "macos 12"), "?", "has no program for it"));
    CHECK(is(held({{"libpart.dylib", built_for(2)}, {"tool", mac(13)}}, "macos 12"), "L"));
    // A part for macOS is enough, and an application for both kinds of Apple's systems runs there too.
    CHECK(is(held({{"tool", make_fat({mac(11), built_for(2)})}}, "macos 12"), ""));
    CHECK(is(held({{"tool", built_for(6)}}, "macos 12"), ""));

    for (const uint8_t system : {2, 6, 9, 12}) CHECK(is(held({{"tool", elf_for(system, false)}}, "ubuntu 22.04"), "?", "has no program for it"));
    for (const uint8_t system : {0, 3}) CHECK(is(held({{"tool", elf_for(system, false)}}, "ubuntu 22.04"), ""));
    // An application for Android, whose name does not say so.
    const Data part = elf("GLIBC_2.17", false);
    ElfOptions o;
    o.library = "libc.so", o.versions = {}, o.program = false;
    for (const Data& library : {part, make_elf(o)}) {
        CHECK(is(held({{"AndroidManifest.xml", bytes_of("x")}, {"lib/arm64-v8a/libtool.so", library}}, "ubuntu 22.04", "app-release.apk"), "?", "has no program for it"));
        CHECK(is(held({{"base/manifest/AndroidManifest.xml", bytes_of("x")}, {"base/lib/arm64-v8a/libtool.so", library}}, "ubuntu 22.04", "app.aab"), "?", "has no program for it"));
    }
    CHECK(is(held({{"docs/AndroidManifest.xml", bytes_of("x")}, {"tool", elf("GLIBC_2.38")}}, "ubuntu 22.04"), "L"));
}

static void accepted() {
    const std::vector<ZipItem> newest{{"tool", elf("GLIBC_2.38")}, {"other", elf("GLIBC_2.39")}};
    const auto with = [&](const std::string& line) {
        Options o;
        o.accepted = accept(line);
        return held(newest, "ubuntu 22.04\nubuntu 20.04", "tool-1.4.zip", o);
    };
    CHECK(is(with("promise ubuntu 22.04"), "LLAA"));
    CHECK(is(with("promise Ubuntu 22.04 tool"), "LLLA"));
    CHECK(is(with("promise ubuntu 22.04 tool-1.3.zip"), "LLAA"));
    // The number of the system counts, and a line for nothing is reported.
    CHECK(is(with("promise ubuntu 18.04"), "LLLLN", "matched nothing"));
    CHECK(is(with("promise ubuntu 22.04 another"), "LLLLN"));
}

// Next to the comparison with an older release.
static void both() {
    Options o;
    o.promise = promise("ubuntu 22.04"), o.accepted = accept("promise ubuntu 22.04"), o.name = "tool.zip";
    const std::vector<ZipItem> files{{"tool", elf("GLIBC_2.38")}};
    const auto all = compare(*release(files), *release(files), o);
    CHECK(find(all, Level::accepted, "promise") && !find(all, Level::note, "accept") && !lost(all));
    CHECK(!find(run(files, files), Level::lost, "promise"));
}

static void whole() {
    const fs::path place = fs::current_path() / "promise-test";
    const auto folder = [&](const std::string& side, const std::vector<std::pair<std::string, Data>>& files) {
        fs::create_directories(place / side);
        for (const auto& [name, data] : files) std::ofstream(place / side / name, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return place / side;
    };
    const auto run_on = [&](const fs::path& at, const std::string& lines, const std::string& accepted = "# none") {
        Options o;
        o.promise = promise(lines), o.accepted = accept(accepted);
        PackageCount count;
        return check_packages(at, o, count);
    };
    fs::remove_all(place);
    const Data old_enough = make_zip({{"tool", elf("GLIBC_2.17")}}), too_new = make_zip({{"tool", elf("GLIBC_2.38")}});
    const fs::path one = folder("one", {{"tool-1.4-linux-x86_64.zip", old_enough}, {"tool-1.4-ubuntu-24.04.zip", too_new}, {"tool-1.4.sha256", bytes_of("x")}});
    CHECK(is(run_on(one, "ubuntu 22.04\nubuntu 24.04\nglibc 2.17"), ""));
    // All packages are here, so a system without one is a loss.
    CHECK(is(run_on(one, "macos 11"), "L", "(release) | macos 11 | has no program for it"));
    CHECK(is(run_on(one, "macos 11", "promise macos 11"), "A"));
    const fs::path phones = folder("phones", {{"app-1.4.apk", make_zip({{"AndroidManifest.xml", bytes_of("x")}, {"lib/arm64-v8a/libtool.so", elf("GLIBC_2.17", false)}})}, {"app-1.4.ipa", make_zip({{"Payload/Tool.app/Tool", built_for(2)}})}});
    CHECK(is(run_on(phones, "ubuntu 22.04\nmacos 12"), "LL", "has no program for it"));
    // Words such as "ios" or "wasm" in the name of the project say nothing about the system.
    const fs::path tools = folder("tools", {{"demo-ios-linux.zip", old_enough}, {"demo-ios-mac.zip", make_zip({{"tool", mac(11)}})}});
    CHECK(is(run_on(tools, "ubuntu 22.04\nmacos 11"), ""));
    CHECK(is(run_on(folder("wasm", {{"demo-wasm-1.4.0-x86_64-linux.zip", too_new}}), "ubuntu 22.04"), "L", "needs GLIBC_2.38"));
    CHECK(is(run_on(folder("plain", {{"demo-wasm-1.4.0-x86_64.zip", too_new}}), "ubuntu 22.04"), "L", "needs GLIBC_2.38"));
    // An application for a phone does not take the place of the package for macOS or Linux.
    for (const auto& [desktop, content, phone, inside] : std::vector<std::tuple<std::string, Data, std::string, Data>>{
             {"macos", make_zip({{"tool", mac(11)}}), ".ipa", make_zip({{"Payload/Tool.app/Tool", built_for(2)}})},
             {"linux", old_enough, ".aab", make_zip({{"base/manifest/AndroidManifest.xml", bytes_of("x")}, {"base/lib/x86_64/libtool.so", elf("GLIBC_2.17", false)}})}}) {
        Options plain;
        PackageCount missing;
        const auto left = compare_packages(folder("old-" + desktop, {{"tool-1.3-" + desktop + ".zip", content}, {"app-1.3" + phone, inside}}), folder("new-" + desktop, {{"app-1.4" + phone, inside}}), plain, missing);
        CHECK(std::count_if(left.begin(), left.end(), [](const Finding& f) { return f.check == "package" && f.level == Level::lost; }) == 1);
    }
    // Unless it is in a file that cannot be opened.
    const fs::path two = folder("two", {{"tool-1.4-linux.zip", too_new}, {"tool-1.4.dmg", bytes_of("something else")}});
    CHECK(is(run_on(two, "macos 11"), "??", "tool-1.4.dmg could not be opened"));
    const auto broken = run_on(two, "ubuntu 22.04");
    CHECK(is(broken, "L?") && broken[0].package == "tool-1.4-linux.zip");
    // With an older release: the promise is checked once, also for a package that is new.
    Options o;
    o.promise = promise("ubuntu 22.04");
    PackageCount count;
    const auto all = compare_packages(folder("three", {{"tool-1.3-linux.zip", too_new}}), folder("four", {{"tool-1.4-linux.zip", too_new}, {"extra-1.4-linux.zip", too_new}}), o, count);
    CHECK(std::count_if(all.begin(), all.end(), [](const Finding& f) { return f.check == "promise" && f.level == Level::lost; }) == 2);

    // A new package without a counterpart in the old release, which nothing else would mention.
    Options p;
    p.promise = promise("ubuntu 22.04");
    const auto added = compare_packages(folder("five", {{"tool-1.3-linux.zip", old_enough}}), folder("six", {{"tool-1.4-linux.zip", old_enough}, {"extra-1.4-linux.7z", bytes_of("something else")}}), p, count);
    CHECK(std::count_if(added.begin(), added.end(), [](const Finding& f) { return f.level == Level::unknown && f.path == "extra-1.4-linux.7z" && f.now.starts_with("could not be opened"); }) == 1);
    // One that the old release had too is there once.
    Options q;
    q.promise = promise("ubuntu 22.04");
    const auto known = compare_packages(folder("seven", {{"tool-1.3-linux.7z", bytes_of("something else")}}), folder("eight", {{"tool-1.4-linux.7z", bytes_of("something new")}}), q, count);
    CHECK(std::count_if(known.begin(), known.end(), [](const Finding& f) { return f.level == Level::unknown && f.path == "tool-1.4-linux.7z"; }) == 1);

    // A link is not followed, so it is no proof that a system was left out. Windows makes one only with special rights.
    std::error_code no_link;
    fs::create_symlink(place / "nine.zip", one / "tool-1.4-macos.zip", no_link);
    if (!no_link) {
        CHECK(is(run_on(one, "macos 11"), "??", "tool-1.4-macos.zip is a link"));
        CHECK(is(run_on(one, "windows 10"), "L?", "has no program for it"));
    }
    fs::remove_all(place);
}

int main() {
    lines();
    on_linux();
    named();
    packages_for_linux();
    on_windows();
    on_macos();
    for_others();
    accepted();
    both();
    whole();
    return result();
}
