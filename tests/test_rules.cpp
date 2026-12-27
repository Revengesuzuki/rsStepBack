// SPDX-License-Identifier: GPL-3.0-or-later
// Rules that no other test missed when they were broken on purpose.
#include "image_run.hpp"

static std::vector<Finding> plain(const std::vector<ZipItem>& a, const std::vector<ZipItem>& b) { return run(a, b, numbers("", "")); }
static Data program(const std::string& glibc, std::vector<std::string> libraries = {}) { return elf(glibc, true, "libc.so.6", std::move(libraries)); }
static Data library(const std::string& glibc) { return elf(glibc, false); }
static bool about(const std::vector<Finding>& r, Level level, const std::string& check, const std::string& path) {
    return std::any_of(r.begin(), r.end(), [&](const Finding& f) {
        return f.level == level && f.check == check && (f.path == path || std::find(f.also.begin(), f.also.end(), path) != f.also.end());
    });
}
static const Data old_glibc = program("GLIBC_2.17"), new_glibc = program("GLIBC_2.38");

// Which old file belongs to which new one.
static void pairs() {
    // The same path comes first, even when another one differs only in its number.
    const ZipItem tool{"tool", old_glibc};
    auto r = plain({tool, {"p-1.4.so", library("GLIBC_2.17")}, {"p-1.5.so", library("GLIBC_2.17")}}, {tool, {"p-1.4.so", library("GLIBC_2.17")}, {"p-1.5.so", library("GLIBC_2.38")}});
    CHECK(about(r, Level::note, "plugin", "p-1.5.so") && !find(r, Level::note, "files"));
    const auto empty = [&](std::vector<ZipItem> a, std::vector<ZipItem> b) {
        a.push_back(tool), b.push_back(tool);
        return find(plain(a, b), Level::lost, "empty") != nullptr;
    };
    CHECK(empty({{"d-1.4.txt", text("a")}, {"d-1.5.txt", text("b")}}, {{"d-1.4.txt", text("a")}, {"d-1.5.txt", {}}}));
    CHECK(empty({{"d-1.4.txt", text("a")}}, {{"d-1.5.txt", {}}}));
    // Modules of Python with one name in two folders, for another Python.
    r = plain({tool, {"a/x.cpython-311-x86_64-linux-gnu.so", library("GLIBC_2.17")}, {"b/x.cpython-311-x86_64-linux-gnu.so", library("GLIBC_2.17")}},
              {tool, {"a/x.cpython-312-x86_64-linux-gnu.so", library("GLIBC_2.17")}, {"b/x.cpython-312-x86_64-linux-gnu.so", library("GLIBC_2.38")}});
    CHECK(about(r, Level::note, "plugin", "b/x.cpython-312-x86_64-linux-gnu.so"));
    // Another folder and another number at once.
    r = plain({tool, {"a/tool-1.4.0", old_glibc}}, {tool, {"b/tool-1.5.0", new_glibc}});
    CHECK(about(r, Level::lost, "glibc", "b/tool-1.5.0"));
    // The program takes the place of the link that led to it. When it also stays where it was, nothing has a new name.
    const ZipItem link = linked("bin/tool", "../lib/tool"), inside{"lib/tool", old_glibc};
    r = plain({link, inside}, {{"bin/tool", new_glibc}});
    CHECK(about(r, Level::note, "renamed", "bin/tool") && about(r, Level::lost, "glibc", "bin/tool"));
    r = plain({link, inside}, {{"bin/tool", old_glibc}, {"lib/tool", new_glibc}});
    CHECK(!find(r, Level::note, "renamed") && about(r, Level::lost, "glibc", "lib/tool"));
}

// The copy of a library that lies closest to the program is the one it loads.
static void closest_library() {
    const ZipItem tool{"app/bin/tool", program("GLIBC_2.17", {"libshape.so.3"})};
    const auto release = [&](const std::string& own, const std::string& other) {
        return std::vector<ZipItem>{tool, {"another/lib/libshape.so.3", library(other)}, {"app/lib/libshape.so.3", library(own)}, {"zoo/lib/libshape.so.3", library(other)}};
    };
    CHECK(about(plain(release("GLIBC_2.17", "GLIBC_2.17"), release("GLIBC_2.38", "GLIBC_2.17")), Level::lost, "glibc", "app/bin/tool"));
    const auto r = plain(release("GLIBC_2.17", "GLIBC_2.17"), release("GLIBC_2.17", "GLIBC_2.38"));
    CHECK(lost(r) == 0 && about(r, Level::note, "plugin", "zoo/lib/libshape.so.3"));
    // What a program loads is judged with it, and not once more on its own.
    CHECK(!find(plain(release("GLIBC_2.17", "GLIBC_2.17"), release("GLIBC_2.38", "GLIBC_2.17")), Level::note, "plugin"));
}

// Two programs with the same content do not have the same needs when a library lies next to only one of them.
static void equal_programs() {
    const Data tool = program("GLIBC_2.17", {"libshape.so.3"});
    const ZipItem first{"opt/a/tool", tool}, second{"opt/b/tool", tool};
    const auto r = images({first, second}, {first, second, {"opt/b/libshape.so.3", library("GLIBC_2.38")}});
    CHECK(lost(r) == 1 && about(r, Level::lost, "glibc", second.name) && !about(r, Level::lost, "glibc", first.name));
}

// Only the program says which Windows it is for, and not its libraries.
static void windows_of_a_library() {
    PeOptions o;
    o.imports.push_back({"help.dll", {"f"}});
    const ZipItem tool{"tool.exe", make_pe(o)};
    o = {};
    o.library = true;
    const ZipItem before{"help.dll", make_pe(o)};
    o.major = 10;
    CHECK(lost(plain({tool, before}, {tool, {"help.dll", make_pe(o)}})) == 0);
}

// Functions of the C runtime and libraries of the table or of macOS are nothing new to look into.
static void known_names() {
    PeOptions o;
    const ZipItem before{"tool.exe", make_pe(o)};
    for (const std::string runtime : {"vcruntime140.dll", "msvcp140.dll", "msvcrt.dll", "ucrtbase.dll", "api-ms-win-crt-heap-l1-1-0.dll"}) {
        o.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {runtime, {"f"}}};
        CHECK(!find(plain({before}, {{"tool.exe", make_pe(o)}}), Level::unknown, "windows"));
    }
    o.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {"other.dll", {"f"}}};
    const ZipItem now{"tool.exe", make_pe(o)};
    CHECK(find(plain({before}, {now}), Level::unknown, "windows") && find(plain({before}, {now}), Level::note, "library"));
    Options table = numbers("", "");
    std::istringstream lines("# a comment\r\nf\tother.dll\t6.0\r\n");
    table.windows = WindowsTable(lines);
    const auto r = run({before}, {now}, table);
    CHECK(!find(r, Level::unknown, "windows") && !find(r, Level::note, "library"));

    MachOptions m;
    const ZipItem mac{"tool", make_macho(m)};
    m.libraries.push_back("/usr/lib/libz.1.dylib");
    CHECK(!find(plain({mac}, {{"tool", make_macho(m)}}), Level::note, "library"));
    m.libraries.back() = "@rpath/libother.dylib";
    CHECK(find(plain({mac}, {{"tool", make_macho(m)}}), Level::note, "library"));
}

// Another program of the last release already needed the library, or one of the same runtime.
static void needed_before() {
    const auto tool = [](const std::string& name, const std::string& needs) {
        PeOptions o;
        if (!needs.empty()) o.imports.push_back({needs, {"f"}});
        return ZipItem{name, make_pe(o)};
    };
    for (const auto& [had, needs, losses] : {std::tuple<std::string, std::string, int>{"libshape.dll", "libshape.dll", 0}, {"vcruntime140.dll", "msvcp140.dll", 0},
                                             {"", "libshape.dll", 1}, {"libother.dll", "libshape.dll", 1}, {"vcruntime140.dll", "msvcp120.dll", 1}})
        CHECK(lost(plain({tool("a.exe", had), tool("b.exe", "")}, {tool("a.exe", had), tool("b.exe", needs)})) == losses);
}

// The C runtime of Windows is gone and nothing loads it.
static void unused_runtime() {
    const ZipItem tool{"tool.exe", make_pe()};
    PeOptions o;
    o.library = true;
    const auto r = plain({tool, {"ucrtbase.dll", make_pe(o)}}, {tool});
    CHECK(lost(r) == 0 && about(r, Level::note, "unused", "ucrtbase.dll"));
}

static void main_program() {
    const std::vector<ZipItem> a{{"bin/tool.exe", exe(1)}, {"bin/helper.exe", exe(2)}}, b{{"bin/tool.exe", exe(1)}, {"bin/helper.exe", exe(3)}};
    for (const std::string folder : {"", "bin/"}) {
        Options o;
        o.main = folder + "tool.exe";
        CHECK(find(run(a, b, o), Level::lost, "version"));
        o.main = folder + "helper.exe";
        CHECK(!find(run(a, b, o), Level::lost, "version") && !find(run(a, b, o), Level::unknown, "version"));
    }
}

// 1.9 turns up everywhere, so a program without 1.9.0 says nothing.
static void short_numbers() {
    const auto tool = [](const std::string& number) {
        Data d = elf("GLIBC_2.17");
        const std::string s = std::string("the client is called: ") + number + '\0';
        d.insert(d.end(), s.begin(), s.end());
        return std::vector<ZipItem>{{"tool", d}};
    };
    CHECK(find(run(tool("1.9"), tool("1.9"), numbers("1.9.0", "1.10.0", "tool.zip")), Level::unknown, "version"));
    CHECK(find(run(tool("1.9.0"), tool("1.9.0"), numbers("1.9.0", "1.10.0", "tool.zip")), Level::lost, "version"));
    CHECK(find(run(tool("1.9.0"), tool("1.9.0"), numbers("1.9.0", "2.0", "tool.zip")), Level::unknown, "version"));
}

// Only the menu entry in the first folder of the only AppImage has the number of the release.
static void menu_entries() {
    const auto entry = [](const std::string& path, const std::string& number) { return ZipItem{path, text("[Desktop Entry]\nX-AppImage-Version=" + number + "\n")}; };
    const ZipItem tool{"usr/bin/tool", old_glibc}, part = entry("usr/share/applications/a.desktop", "9.9.9");
    const auto check = [&](const std::string& a, const std::string& b) {
        Options o;
        o.name = "Tool-1.5.AppImage";
        return !!find(compare(Image({part, tool, entry("z.desktop", a)}), Image({part, tool, entry("z.desktop", b)}), o), Level::lost, "version");
    };
    CHECK(!check("1.4.0", "1.5.0") && check("1.4.0", "1.4.0"));
    const auto two = [&](const std::string& number) { return std::vector<std::pair<std::string, std::vector<ZipItem>>>{{"a.AppImage", {tool, entry("a.desktop", number)}}, {"b.AppImage", {tool, entry("b.desktop", number)}}}; };
    Options o;
    CHECK(!find(compare(Several(two("1.4.0")), Several(two("1.4.0")), o), Level::lost, "version"));
}

// An AppImage starts two programs, and only one of them needs a new libstdc++.
static void least_of_two() {
    ElfOptions cpp;
    cpp.library = "libstdc++.so.6", cpp.versions = {{"GLIBCXX_3.4.30", false, "f"}};
    const ZipItem menu{"tool.desktop", text("[Desktop Entry]\nExec=tool %f\n[Desktop Action b]\nExec=second\n")}, tool{"usr/bin/tool", old_glibc}, second{"usr/bin/second", make_elf(cpp)};
    const ZipItem before{"usr/bin/third", old_glibc}, now{"usr/bin/third", make_elf(cpp)};
    CHECK(find(images({menu, tool, second, before}, {menu, tool, second, now}), Level::lost, "glibcxx"));
    CHECK(lost(images({menu, {"usr/bin/tool", second.data}, second, before}, {menu, {"usr/bin/tool", second.data}, second, now})) == 0);
}

// A name with a sign that is not part of a word.
static void odd_names() {
    const ZipItem tool{"usr/bin/tool", old_glibc}, odd{"usr/bin/c++edit", old_glibc};
    for (const auto& [line, losses] : {std::pair<std::string, int>{"Exec=c++edit %f", 1}, {"Exec=/usr/bin/c++edit", 1}, {"Exec=my-c++edit", 0}, {"Exec=c++editor", 0}, {"Exec=c++editor c++edit", 1}, {"Exec=tool", 0}}) {
        const ZipItem menu{"tool.desktop", text("[Desktop Entry]\n" + line + "\n")};
        CHECK(lost(images({tool, odd, menu}, {tool, menu})) == losses);
    }
}

// Only the menu entry in the first folder counts, and any link to the program can be the one it names.
static void where_the_menu_is() {
    const ZipItem tool{"usr/bin/tool", old_glibc}, helper{"usr/libexec/helper", old_glibc}, entry{"tool.desktop", text("[Desktop Entry]\nExec=start\n")};
    const ZipItem deeper{"usr/share/applications/helper.desktop", text("[Desktop Entry]\nExec=helper\n")};
    CHECK(lost(images({tool, entry, deeper, helper}, {tool, entry, deeper})) == 0);
    const ZipItem one = linked("usr/bin/begin", "../libexec/helper"), two = linked("usr/bin/start", "../libexec/helper");
    CHECK(lost(images({tool, entry, one, two, helper}, {tool, entry})) == 1 && lost(images({tool, entry, one, helper}, {tool, entry})) == 0);
}

static void missing_test_program() {
    const auto r = plain({{"tool", old_glibc}, {"bin/test-parser", old_glibc}}, {{"tool", old_glibc}});
    CHECK(lost(r) == 0 && about(r, Level::note, "files", "bin/test-parser"));
}

// A licence names a library, but nobody loads it for that.
static void named_in_a_licence() {
    const ZipItem tool{"usr/bin/tool", old_glibc}, shape{"usr/lib/libshape.so.3", library("GLIBC_2.17")};
    const ZipItem licence{"usr/share/doc/shape/copyright", text("libshape is free software")}, script{"usr/share/app/start", text("load libshape")};
    CHECK(about(images({tool, shape, licence}, {tool, licence}), Level::note, "unused", shape.name));
    CHECK(about(images({tool, shape, script}, {tool, script}), Level::warning, "gone", shape.name));
}

static Data with_texts(bool is_program, int from, int to) {
    Data d = elf("GLIBC_2.17", is_program);
    for (int i = from; i < to; ++i) {
        const std::string s = '\0' + ("a text of the library, number " + std::to_string(i)) + '\0';
        d.insert(d.end(), s.begin(), s.end());
    }
    return d;
}

// Only a program in the same folder can have taken the library in.
static void taken_in() {
    const ZipItem other{"other", old_glibc}, part{"a/part.so", with_texts(false, 0, 200)};
    for (const std::string folder : {"a/", "b/"}) {
        const auto r = plain({other, {folder + "tool", program("GLIBC_2.17")}, part}, {other, {folder + "tool", with_texts(true, 0, 200)}});
        CHECK(lost(r) == (folder == "b/"));
    }
}

static void packages_with_a_scope() {
    const ZipItem tool{"tool", old_glibc}, module{"resources/app.asar.unpacked/node_modules/@kit/base/build/base.node", library("GLIBC_2.17")};
    const auto asar = [](const std::string& packages, const std::string& code) {
        const std::string list = "{\"files\":{\"node_modules\":{\"files\":{" + packages + "}}}}";
        std::string all(16, '\0');
        for (size_t i = 0; i < 4; ++i) all[12 + i] = static_cast<char>(list.size() >> 8 * i);
        return ZipItem{"resources/app.asar", text(all + list + code)};
    };
    const std::string without = "\"@kit\":{\"files\":{\"other\":{\"files\":{}}}}", with = "\"@kit\":{\"files\":{\"other\":{\"files\":{}},\"base\":{\"files\":{}}}}";
    const auto check = [&](const std::string& now, const std::string& code) { return lost(plain({tool, module, asar(with, "")}, {tool, asar(now, code)})); };
    CHECK(check(without, "") == 0 && check(without, "require('@kit/other')") == 0 && check(without, "require('base')") == 0);
    CHECK(check(with, "") == 1 && check(without, "require('@kit/base')") == 1 && check(without, "import a from \"@kit/base/part\"") == 1);
}

// The last release had a left-over for another processor under this name. Its place is taken by the right one.
static void wrong_processor() {
    ElfOptions o;
    o.machine = 183;
    const ZipItem tool{"tool", old_glibc}, before{"helper", make_elf(o)}, now{"helper", old_glibc};
    Options named = numbers("", "");
    named.name = "tool-1.5-linux-x86_64.tar.gz";
    CHECK(lost(run({tool, before}, {tool, now}, named)) == 0 && about(run({tool, before}, {tool, now}, named), Level::note, "arch", "helper"));
    CHECK(about(plain({tool, before}, {tool, now}), Level::lost, "arch", "helper"));
    // One for 32-bit ARM is left over too.
    o.wide = false, o.machine = 40;
    const ZipItem arm{"arm/helper", make_elf(o)};
    CHECK(lost(run({tool, arm}, {tool}, named)) == 0 && lost(plain({tool, arm}, {tool})) == 1);
}

static void sizes() {
    const ZipItem tool{"tool", old_glibc};
    const auto check = [&](size_t a, size_t b) {
        const size_t rest = tool.data.size();
        return !!find(plain({tool, {"data", Data(a - rest, 'x')}}, {tool, {"data", Data(b - rest, 'x')}}), Level::note, "size");
    };
    CHECK(!check(10000, 12500) && check(10000, 12501) && !check(10000, 8000) && check(10000, 7999));
}

// The words that each kind of loss is looked for with.
static void words_in_notes() {
    const auto line = [](Level level, const std::string& check, const std::string& path, const std::string& before, const std::string& now, const std::string& notes) {
        std::vector<Finding> all(1);
        all[0].level = level, all[0].check = check, all[0].path = path, all[0].before = before, all[0].now = now;
        std::istringstream in(notes);
        mention(all, in);
        return all[0].mentioned;
    };
    for (const Level level : {Level::lost, Level::warning, Level::accepted, Level::note, Level::unknown})
        CHECK(line(level, "gone", "lib/a-part.so", "library", "", "* Remove a-part.so").empty() == (level == Level::note || level == Level::unknown));
    // A short name without its ending is too often a word like any other.
    CHECK(!line(Level::lost, "gone", "part.so", "library", "", "Remove part.so").empty() && line(Level::lost, "gone", "part.so", "library", "", "Remove part of it").empty());
    CHECK(line(Level::lost, "cxxabi", "tool", "", "", "Build with a newer libstdc++") == "Build with a newer libstdc++");
    CHECK(line(Level::lost, "glibc", "tool", "", "", "x\n- needs glibc 2.38 now\n") == "needs glibc 2.38 now");
    CHECK(line(Level::lost, "signature", "tool", "", "", "The builds are unsigned for now") == "The builds are unsigned for now");
    CHECK(line(Level::lost, "arch", "tool", "x86", "", "No more 32-bit builds") == "No more 32-bit builds");
    CHECK(line(Level::lost, "arch", "tool", "arm64", "", "No more signed builds").empty());
    CHECK(line(Level::lost, "library", "libshape.so.3", "", "", "Load libshape.so.3 from the system") == "Load libshape.so.3 from the system");
    CHECK(line(Level::lost, "system", "tool", "2 for Linux", "none for Linux", "Drop Linux") == "Drop Linux");
    CHECK(line(Level::lost, "library", "shape", "", "", "reshape shapes, shape") == "reshape shapes, shape");
    CHECK(line(Level::lost, "library", "shape", "", "", "reshape shapes").empty());
}

static void spaces_in_the_accept_file() {
    Options o = numbers("", "");
    o.accepted = accept("gone helper \t \r\n\n");
    CHECK(find(run({{"tool", old_glibc}, {"helper", old_glibc}}, {{"tool", old_glibc}}, o), Level::accepted, "gone"));
}

static Data mac(uint32_t minimum = 11, uint32_t type = 2, std::vector<std::string> loads = {}) {
    MachOptions o;
    o.signature = 0, o.libraries = std::move(loads), o.minimum = minimum << 16, o.type = type;
    return make_macho(o);
}
static ZipItem info(const std::string& place, const std::string& key, const std::string& value) {
    return {place + "Info.plist", text("<dict><key>" + key + "</key><string>" + value + "</string></dict>")};
}

// Another build of a framework may do without a helper, the same build may not.
static void helpers_of_a_framework() {
    const std::string app = "T.app/Contents/", f = app + "Frameworks/S.framework/Versions/";
    const Data lib = mac(11, 6), newer = mac(11, 6, {"/usr/lib/libobjc.A.dylib"});
    const ZipItem tool{app + "MacOS/T", mac()}, helper{f + "A/relaunch", mac()};
    const std::vector<ZipItem> before{tool, {f + "A/S", lib}, {f + "A/Libraries/libpart.dylib", lib}, helper};
    const auto gone = [&](const std::vector<ZipItem>& a, const std::vector<ZipItem>& b) { return about(plain(a, b), Level::lost, "gone", helper.name); };
    CHECK(!gone(before, {tool, {f + "B/S", newer}, {f + "B/Libraries/libpart.dylib", lib}}));
    CHECK(gone(before, {tool, before[1], {before[2].name, newer}}));  // only a part of it is new
    CHECK(gone(before, {tool, before[2]}) && gone(before, {tool}));
    CHECK(gone(before, {tool, before[1], before[2], {f + "A/Resources/S", text("a note")}}));
    // A framework of the same name in another application.
    std::vector<ZipItem> a = before, b{tool, before[1], before[2]};
    a.push_back({"U.app/Contents/Frameworks/S.framework/Versions/A/S", lib}), b.push_back({"U.app/Contents/Frameworks/S.framework/Versions/A/S", newer});
    CHECK(gone(a, b));

    // An archive without links had the helper twice, and the one that is left is signed again. It has the same size.
    const std::string copy = f + "Current/relaunch";
    const auto copies = [&](const Data& now) {
        const auto r = plain({tool, {f + "A/S", lib}, helper, {copy, helper.data}}, {tool, {f + "A/S", lib}, {helper.name, now}});
        return find(r, Level::lost, "gone") != nullptr;
    };
    CHECK(mac(12).size() == helper.data.size() && !copies(mac(12)) && copies(mac(11, 2, {"/usr/lib/libobjc.A.dylib"})));
}

// A service that is now a part of the framework by the same makers.
static void services_taken_over() {
    const std::string id = "CFBundleIdentifier", app = "T.app/Contents/", f = app + "Frameworks/Up.framework/Versions/";
    const auto lost_one = [&](const std::string& path, const ZipItem& about_it, const Data& program, const std::string& makers = "org.up.Up") {
        std::vector<ZipItem> a{{app + "MacOS/T", mac()}, info(app, id, "net.demo.T"), {f + "A/Up", mac(11, 6)}, info(f + "A/Resources/", id, makers)}, b = a;
        a.push_back({path, program}), a.push_back(about_it);
        b.push_back({f + "A/XPCServices/Install.xpc/Contents/MacOS/Install", mac()});
        return about(plain(a, b), Level::lost, "gone", path);
    };
    const std::string service = app + "XPCServices/Launcher.xpc/Contents/";
    const ZipItem named = info(service, id, "org.up.Launcher");
    CHECK(!lost_one(service + "MacOS/Launcher", named, mac()));
    CHECK(lost_one(service + "MacOS/Launcher", named, mac(11, 6)));  // a library, which something may load
    CHECK(lost_one(service + "Helpers/Launcher", named, mac()));
    CHECK(lost_one("Launcher.xpc/Contents/MacOS/Launcher", info("Launcher.xpc/Contents/", id, "org.up.Launcher"), mac()));  // in no application
    CHECK(lost_one(service + "MacOS/Launcher", info(service, id, "org.us.Launcher"), mac()));
    CHECK(lost_one(service + "MacOS/Launcher", info(service, id, "Launcher"), mac(), "Up"));  // no makers in there
    const std::string inside = app + "Frameworks/Other.framework/Versions/A/Launcher.xpc/Contents/";
    CHECK(lost_one(inside + "MacOS/Launcher", info(inside, id, "org.up.Launcher"), mac()));  // another framework has it
}

// Which macOS an application needed when its Info.plist did not say it.
static void macos_of_an_application() {
    const std::string app = "T.app/Contents/", key = "LSMinimumSystemVersion";
    const ZipItem silent = info(app, "CFBundleExecutable", "T");
    const auto refused = [&](std::vector<ZipItem> files, const std::string& now, const ZipItem& before) {
        auto next = files;
        files.push_back(before), next.push_back(info(app, key, now));
        return about(plain(files, next), Level::lost, "macos", app + "Info.plist");
    };
    const ZipItem tool{app + "MacOS/T", mac(11)};
    CHECK(refused({tool}, "12.0", silent) && !refused({tool}, "11.0", silent));
    // Another program there can be for a newer one, wherever it is in the archive.
    const ZipItem first{app + "MacOS/A", mac(13)}, last{app + "MacOS/Z", mac(13)}, nowhere = info(app, "CFBundleName", "T");
    for (const auto& files : {std::vector<ZipItem>{first, tool}, {tool, last}, {first, tool, last}})
        for (const ZipItem& before : {silent, nowhere}) CHECK(refused(files, "12.0", before) && !refused(files, "11.0", before));
    CHECK(!refused({{first.name, mac(10)}, tool}, "11.0", silent));  // nobody starts that one alone
    // Neither a program elsewhere nor a library counts.
    for (const ZipItem& before : {silent, nowhere})
        CHECK(!refused({tool, {app + "Resources/Z", mac(10)}, {app + "MacOS/libz.dylib", mac(10, 6)}}, "11.0", before));
    // A template for other applications is only data.
    const std::string template_ = app + "Resources/Template/";
    CHECK(lost(plain({tool, info(template_, key, "11.0")}, {tool, info(template_, key, "12.0")})) == 0);

    // Behind the program of PyInstaller only what is loaded at start counts.
    const auto packed = [](uint32_t python, uint32_t module) { return make_pyinstaller(mac(11), {{"Python", mac(python, 6)}, {"b.so", mac(module, 6)}}); };
    CHECK(!refused({{tool.name, packed(13, 10)}}, "13.0", silent) && refused({{tool.name, packed(12, 14)}}, "13.0", silent));
}

// Which of the files behind a PyInstaller program count.
static void inside_pyinstaller() {
    const Data old_python = elf("GLIBC_2.17", false), start = elf("GLIBC_2.7");
    const auto tool = [](const Data& d) { return std::vector<ZipItem>{{"tool", d}}; };
    const std::vector<ZipItem> before = tool(make_pyinstaller(start, {{"libpython3.so", old_python}, {"part", library("GLIBC_2.17")}}));
    const auto with = [&](const Data& part, char kind) { return tool(make_pyinstaller(start, {{"libpython3.so", old_python}, {"part", part}}, kind)); };
    CHECK(lost(plain(before, with(library("GLIBC_2.38"), 'b'))) == 1);
    // Data, such as an example, stored as it is or packed.
    CHECK(lost(plain(before, with(library("GLIBC_2.38"), 'x'))) == 0);
    const auto alone = [&](const Data& part, char kind) { return tool(make_pyinstaller(start, {{"part", part}}, kind)); };
    CHECK(lost(plain(alone(old_python, 'x'), alone(library("GLIBC_2.38"), 'x'))) == 0 && lost(plain(alone(old_python, 'b'), alone(library("GLIBC_2.38"), 'b'))) == 1);
    // A library for Windows says nothing about Linux, and the other way round.
    CHECK(lost(plain({{"tool.exe", make_pyinstaller(make_pe(), {{"python3.dll", make_pe()}})}},
                     {{"tool.exe", make_pyinstaller(make_pe(), {{"python3.dll", make_pe()}, {"part", library("GLIBC_2.38")}})}})) == 0);
    // The Python library is in there, so nobody else has to bring it.
    CHECK(!find(plain(tool(start), before), Level::note, "library") && lost(plain(tool(start), before)) == 1);

    // Names of files for Windows can have other cases than the ones that load them.
    const auto loads = [](std::vector<std::string> names) {
        PeOptions o;
        o.library = true;
        for (const std::string& n : names) o.imports.push_back({n, {"f"}});
        return std::vector<ZipItem>{{"tool.exe", make_pyinstaller(make_pe(), {{"python3.dll", make_pe(o)}, {"LIBAZ.DLL", make_pe()}})}};
    };
    CHECK(lost(plain(loads({}), loads({"libaz.dll"}))) == 0 && lost(plain(loads({}), loads({"libother.dll"}))) == 1);

    // What could not be read before is said, because then every need looks new.
    Data broken = before[0].data;
    broken[broken.size() - 79] = 0xff;
    const auto r = plain(tool(broken), before);
    CHECK(lost(r) == 0 && std::any_of(r.begin(), r.end(), [](const Finding& f) {
        return f.level == Level::unknown && f.check == "packed" && f.before == "PyInstaller put other files inside, which could not be read";
    }));
}

// A library that is suddenly for another system, in a release that has programs for both now.
static void for_another_system() {
    PeOptions o;
    o.library = true;
    const ZipItem tool{"tool", old_glibc}, other{"tool.exe", make_pe()}, before{"part.node", library("GLIBC_2.17")}, now{"part.node", make_pe(o)};
    CHECK(about(plain({tool, before}, {tool, other, now}), Level::lost, "damaged", "part.node"));
    CHECK(about(plain({tool, now}, {tool, before}), Level::note, "damaged", "part.node"));  // it was the wrong one before
    CHECK(about(plain({tool, now}, {other, before}), Level::lost, "damaged", "part.node"));
    CHECK(about(plain({tool, {"part", old_glibc}}, {tool, {"part", make_pe()}}), Level::lost, "damaged", "part"));
}

static void newly_signed() {
    MachOptions o;
    const ZipItem with{"tool", make_macho(o)};
    o.signature = 0;
    const auto r = plain({{"tool", make_macho(o)}}, {with});
    CHECK(lost(r) == 0 && !find(r, Level::unknown, "signer") && !find(r, Level::note, "signer"));
}

int main() {
    for (const auto block : {pairs, closest_library, equal_programs, windows_of_a_library, known_names, needed_before, unused_runtime, main_program, short_numbers, menu_entries, least_of_two,
                             odd_names, where_the_menu_is, missing_test_program, named_in_a_licence, taken_in, packages_with_a_scope, wrong_processor, sizes, words_in_notes, spaces_in_the_accept_file, helpers_of_a_framework, services_taken_over,
                             macos_of_an_application, inside_pyinstaller, for_another_system, newly_signed})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
