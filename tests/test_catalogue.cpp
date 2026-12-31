// SPDX-License-Identifier: GPL-3.0-or-later
// What 0.3.6 got wrong on applications and AppImages from public catalogues, see PLAN.md.
// Every block also holds the real loss that must still fail.
#include "image_run.hpp"
#include "json.hpp"

// Shown as missing. In an AppImage that is a warning unless something loads it at start.
static int missing(const std::vector<Finding>& r) {
    CHECK(lost(r) == 0);
    return static_cast<int>(std::count_if(r.begin(), r.end(), [](const Finding& f) { return f.level == Level::warning && f.check == "gone"; }));
}

static void warnings() {
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, plugin{"usr/plugins/picture.so", elf("GLIBC_2.17", false)}, helper{"usr/libexec/helper", elf("GLIBC_2.17")};
    CHECK(missing(images({tool, plugin}, {tool})) == 1);
    CHECK(missing(images({tool, helper}, {tool})) == 1);
    // In an archive it fails, and so does a library that something loads at start.
    CHECK(lost(run({tool, plugin}, {tool}, numbers("", ""))) == 1);
    const ZipItem user{"usr/bin/tool", elf("GLIBC_2.17", true, "libc.so.6", {"picture.so"})};
    CHECK(lost(images({user, {"usr/lib/picture.so", plugin.data}}, {user})) == 1);
    // The AppImage starts this program itself.
    const ZipItem menu{"tool.desktop", text("[Desktop Entry]\nExec=helper %f\n")}, script{"AppRun", text("#!/bin/sh\nexec \"$APPDIR/usr/libexec/helper\" \"$@\"\n")};
    CHECK(lost(images({tool, helper, menu}, {tool, menu})) == 1);
    CHECK(lost(images({tool, helper, script}, {tool, script})) == 1);
    CHECK(missing(images({tool, helper, {"AppRun", text("exec helper-of-others")}}, {tool, script})) == 1);
    // Links can start it too, and lead there in more than one way.
    const auto link = [](const std::string& name, const std::string& to) { return ZipItem{name, text(to), 0120777}; };
    CHECK(lost(images({tool, helper, link("AppRun", "usr/libexec/helper")}, {tool, link("AppRun", "usr/bin/tool")})) == 1);
    CHECK(missing(images({tool, helper, link("AppRun", "usr/bin/tool")}, {tool, link("AppRun", "usr/bin/tool")})) == 1);
    const ZipItem inside{"usr/share/applications/tool.desktop", menu.data};
    for (const std::string to : {"usr/share/applications/tool.desktop", "./usr/share/applications/tool.desktop", "usr/bin/../share/applications/tool.desktop"})
        CHECK(lost(images({tool, helper, inside, link("tool.desktop", to)}, {tool, inside, link("tool.desktop", to)})) == 1);
    // A newer glibc fails there as everywhere.
    CHECK(lost(images({tool, plugin}, {{tool.name, elf("GLIBC_2.38")}})) == 1);
    Options o = numbers("", "");
    o.name = "Tool-1.5.AppImage", o.accepted = accept("gone usr/plugins/");
    CHECK(find(compare(Image({tool, plugin}), Image({tool}), o), Level::accepted, "gone") && o.accepted.unused().empty());

    Report report;
    report.findings = images({tool, plugin}, {tool});
    CHECK(to_json(report).find("\"result\": \"warning\"") != std::string::npos && to_json(report).find("{\"lost\": 0, \"warning\": 1,") != std::string::npos);
}

// Nobody can use the programs of an AppImage on a system that is too old for the one it starts.
static void first_program() {
    const auto program = [](const std::string& name, const std::string& glibc) { return ZipItem{name, elf(glibc)}; };
    const ZipItem menu{"tool.desktop", text("[Desktop Entry]\nExec=tool %f\n")}, tool = program("usr/bin/tool", "GLIBC_2.28");
    const auto helper = [&](const std::string& glibc) { return program("usr/bin/helper", glibc); };
    const auto r = images({menu, tool, helper("GLIBC_2.18")}, {menu, tool, helper("GLIBC_2.28")});
    CHECK(lost(r) == 0 && find(r, Level::note, "glibc") && find(r, Level::note, "glibc")->path == "usr/bin/helper");
    // It needs more than the first one did, or the first one itself needs more.
    CHECK(lost(images({menu, tool, helper("GLIBC_2.18")}, {menu, tool, helper("GLIBC_2.29")})) == 1);
    CHECK(lost(images({menu, tool, helper("GLIBC_2.18")}, {menu, program("usr/bin/tool", "GLIBC_2.30"), helper("GLIBC_2.30")})) == 2);
    // The AppImage starts either of the two, or nothing says which one, or it is no AppImage.
    const ZipItem both{"AppRun", text("#!/bin/sh\nexec $HERE/usr/bin/helper || exec $HERE/usr/bin/tool\n")};
    CHECK(lost(images({both, tool, helper("GLIBC_2.18")}, {both, tool, helper("GLIBC_2.28")})) == 1);
    CHECK(lost(images({tool, helper("GLIBC_2.18")}, {tool, helper("GLIBC_2.28")})) == 1);
    CHECK(lost(run({menu, tool, helper("GLIBC_2.18")}, {menu, tool, helper("GLIBC_2.28")}, numbers("", ""))) == 1);
    // A small program called AppRun starts the one in the menu entry.
    CHECK(lost(images({program("AppRun", "GLIBC_2.3"), menu, tool, helper("GLIBC_2.18")}, {program("AppRun", "GLIBC_2.3"), menu, tool, helper("GLIBC_2.28")})) == 0);
    // The program in front of the files is older than both here.
    struct Newer : Release {
        explicit Newer(const std::vector<ZipItem>& items) : inner(items) { entries_ = inner.entries(); }
        std::vector<uint8_t> read(size_t i, uint64_t limit) const override { return i ? inner.read(i, limit) : elf("GLIBC_2.14"); }
        Image inner;
    };
    Options o = numbers("", "");
    o.name = "Tool-1.5.AppImage";
    CHECK(lost(compare(Image({menu, tool}), Newer({menu, tool}), o)) == 0);
    const ZipItem old = program("usr/bin/tool", "GLIBC_2.4");
    CHECK(lost(compare(Image({menu, old}), Newer({menu, old}), o)) == 1);
}

// Every desktop has these, and the AppImage project asks to leave them out.
static void of_the_desktop() {
    const auto library = [](const std::string& name) { return ZipItem{"usr/lib/" + name, elf("GLIBC_2.17", false)}; };
    const auto tool = [](const std::string& name) { return ZipItem{"usr/bin/tool", elf("GLIBC_2.17", true, "libc.so.6", {name})}; };
    const std::string known = "libX11-xcb.so.1", other = "libdbus-1.so.3";
    const auto r = images({tool(known), library(known)}, {tool(known)});
    CHECK(missing(r) == 1 && find(r, Level::warning, "gone")->now.find("loads it at start") != std::string::npos);
    CHECK(lost(images({tool(other), library(other)}, {tool(other)})) == 1);
    CHECK(lost(run({tool(known), library(known)}, {tool(known)}, numbers("", ""))) == 1);
    Options o = numbers("", "");
    o.name = "Tool-1.5.AppImage", o.accepted = accept("gone usr/lib/libX11-xcb.so.1");
    CHECK(find(compare(Image({tool(known), library(known)}), Image({tool(known)}), o), Level::accepted, "gone"));
}

static void unreachable() {
    // Only the files in an AppImage can load a library there. No one did, and no one says its name.
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, left{"usr/lib/libshape.so.3", elf("GLIBC_2.17", false)};
    const auto r = images({tool, left}, {tool});
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && find(r, Level::note, "unused")->path == left.name);
    // Its own licence is no use of it.
    CHECK(lost(images({tool, left, {"usr/share/doc/libshape3/copyright", text("libshape")}}, {tool})) == 0);
    // In an archive other programs may use it.
    CHECK(lost(run({tool, left}, {tool}, numbers("", ""))) == 1);
    // A script or a program names it, with or without "lib".
    CHECK(missing(images({tool, left, {"usr/a.py", text("find_library('shape')")}}, {tool})) == 1);
    const auto saying = [](const std::string& name) {
        Data d = elf("GLIBC_2.17");
        d.insert(d.end(), name.begin(), name.end());
        return ZipItem{"usr/bin/tool", d};
    };
    CHECK(missing(images({saying("libshape.so.3"), left}, {saying("libshape.so.3")})) == 1);
    CHECK(lost(images({saying("circle shape square"), left}, {tool})) == 0);
    // glibc loads this one, and puts the name together.
    CHECK(missing(images({tool, {"usr/lib/libnss_shape.so.2", left.data}}, {tool})) == 1);
    // A name without a number is the one of a plugin, which programs find by its folder.
    CHECK(missing(images({tool, {"usr/plugins/libshape.so", left.data}}, {tool})) == 1);
    CHECK(missing(images({tool, left, {"usr/lib/libshape.so", left.data}}, {tool})) == 1);
    // Something still loads it.
    const ZipItem user{"usr/bin/tool", elf("GLIBC_2.17", true, "libshape.so.3")};
    CHECK(lost(images({user, left}, {user})) == 1);
}

static void linked_in() {
    // A program has the library inside now, in another version.
    const auto with = [](bool program, int from, int to, const std::string& more = {}) {
        Data d = elf("GLIBC_2.17", program);
        for (int i = from; i < to; ++i) {
            const std::string s = '\0' + ("a text of the library, number " + std::to_string(i)) + '\0';
            d.insert(d.end(), s.begin(), s.end());
        }
        d.insert(d.end(), more.begin(), more.end());
        return d;
    };
    const ZipItem large{"libdraw.so", with(false, 0, 200)}, front{"libfront.so", with(false, 900, 905, "lib/libdraw")};
    const ZipItem before{"tool", with(true, 500, 510, "libdraw.so")}, now{"tool", with(true, 100, 510, "libdraw.so")};
    const auto o = numbers("", "");
    const auto r = run({before, large, front}, {now}, o);
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && find(r, Level::note, "unused")->also.size() == 1);
    // Forgotten: the program is as before, or had these texts all the time, or has too few of them.
    CHECK(lost(run({before, large, front}, {before}, o)) == 2);
    CHECK(lost(run({now, large}, {now}, o)) == 1);
    CHECK(lost(run({before, large}, {{"tool", with(true, 150, 510)}}, o)) == 1);
    // The one that names it was forgotten alone, and one that names nothing is another matter.
    CHECK(lost(run({before, large, front}, {before, large}, o)) == 1);
    CHECK(lost(run({before, large, {"libother.so", with(false, 900, 905)}}, {now}, o)) == 1);
}

static void image_is_for_linux() {
    PeOptions windows;
    windows.version = {}, windows.library = true;
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, driver{"usr/lib/driver.dll", make_pe(windows)}, helper{"usr/bin/helper", elf("GLIBC_2.17")};
    CHECK(lost(images({tool, driver}, {tool})) == 0);
    CHECK(missing(images({tool, helper}, {tool})) == 1);
    CHECK(missing(images({tool, driver}, {tool}, "Tool-1.5")) == 1);
}

static void weak_libraries() {
    // The program loads the library, but would start without it.
    const auto mac = [](std::vector<std::string> weak) {
        MachOptions o;
        o.signature = 0, o.libraries = {}, o.weak = std::move(weak);
        return make_macho(o);
    };
    MachOptions l;
    l.signature = 0, l.libraries = {}, l.type = 6;
    const Data library = make_macho(l);
    const std::vector<ZipItem> before{{"T", mac({"@rpath/libcodec.8.dylib"})}, {"libcodec.8.dylib", library}};
    auto r = run(before, {{"T", mac({"@rpath/libcodec.9.dylib"})}, {"libcodec.9.dylib", library}});
    CHECK(lost(r) == 0 && find(r, Level::note, "unused"));
    r = run(before, {{"T", mac({"@rpath/libcodec.8.dylib"})}});
    CHECK(lost(r) == 1 && find(r, Level::lost, "gone")->now.find("T refers to it") != std::string::npos);
    CHECK(lost(run({{"T", mac({})}, {"libcodec.8.dylib", library}}, {{"T", mac({})}})) == 1);
}

static void companies() {
    const auto setup = [](const std::string& organisation, const std::string& number, const std::string& country = "GB") {
        SignerOptions s{organisation, organisation, ""};
        s.number = number, s.country = country;
        PeOptions o;
        o.is_signed = true, o.version = {}, o.certificate = make_cms(s);
        return std::vector<ZipItem>{{"setup.exe", make_pe(o)}};
    };
    const auto o = numbers("", "");
    // The number in the register is the same, so it is the same company.
    CHECK(lost(run(setup("DEMO LTD", "8319162"), setup("DEMO LIMITED", "8319162"), o)) == 0);
    CHECK(find(run(setup("DEMO LTD", "8319162"), setup("OTHER LTD", "8319163"), o), Level::lost, "signer"));
    CHECK(find(run(setup("DEMO LTD", "8319162"), setup("OTHER INC", "8319162", "US"), o), Level::lost, "signer"));
    // A state has no number there, only words.
    CHECK(find(run(setup("CITY OF A", "Government Entity"), setup("CITY OF B", "Government Entity"), o), Level::lost, "signer"));
    // The old certificate had no such number.
    CHECK(lost(run(setup("DEMO LTD", ""), setup("DEMO LTD", "8319162"), o)) == 0);
    CHECK(find(run(setup("DEMO LTD", ""), setup("OTHER LTD", ""), o), Level::lost, "signer"));
}

static void versions() {
    using Numbers = std::vector<uint32_t>;
    const auto setup = [](const Numbers& v) {
        PeOptions o;
        o.version = v;
        return std::vector<ZipItem>{{"setup.exe", make_pe(o)}};
    };
    const auto check = [&](const Numbers& a, const Numbers& b) { return run(setup(a), setup(b), numbers("1.3.33", "1.4.2", "setup.zip")); };
    // The field belongs to the tool that made the setup program.
    const auto r = check({18, 0, 11829, 241}, {18, 0, 11811, 120});
    CHECK(lost(r) == 0 && find(r, Level::note, "version"));
    CHECK(find(check({1, 3, 33, 0}, {1, 3, 30, 0}), Level::lost, "version"));
    CHECK(find(check({1, 3, 33, 0}, {1, 3, 33, 0}), Level::lost, "version"));
    // Without the numbers of the releases nobody can say that.
    CHECK(find(run(setup({18, 0, 2, 0}), setup({18, 0, 1, 0}), numbers("", "", "setup.zip")), Level::lost, "version"));

    // Dates with a time have twelve digits and more.
    CHECK(parse_version("2.3.202505282324"));
    CHECK(to_string(*parse_version("2.3.202505282324")) == "2.3.202505282324");
    CHECK(parse_version("2.3.20250528232459")->back() > parse_version("2.3.20250528232458")->back());
    CHECK(!parse_version("1.99999999999999999999999999"));
}

static void runtimes() {
    const auto windows = [](std::vector<std::string> libraries) {
        PeOptions o;
        o.version = {};
        for (const std::string& l : libraries) o.imports.push_back({l, {"f"}});
        return make_pe(o);
    };
    const Data with = windows({"VCRUNTIME140.dll"}), without = windows({});
    // Another program of the last release needed it already.
    const auto r = run({{"a.exe", with}, {"b.exe", without}}, {{"a.exe", without}, {"b.exe", with}}, numbers("", ""));
    CHECK(lost(r) == 0 && find(r, Level::note, "library") && find(r, Level::note, "library")->before.find("a.exe") != std::string::npos);
    CHECK(find(run({{"a.exe", without}, {"b.exe", without}}, {{"a.exe", without}, {"b.exe", with}}, numbers("", "")), Level::lost, "library"));
    // It came with that program then, and now it does not come with this one.
    CHECK(find(run({{"a.exe", with}, {"vcruntime140.dll", without}, {"b.exe", without}}, {{"a.exe", without}, {"b.exe", with}}, numbers("", "")), Level::lost, "library"));
}

static void lists_of_net() {
    // Two applications in one folder, each with its own list.
    const auto code = [](bool library) {
        PeOptions o;
        o.net = 1, o.library = library, o.imports = {}, o.version = {}, o.references = {"System.Runtime"};
        return make_pe(o);
    };
    const std::string entry = "\"lib/net5.0/Extra.dll\"";
    const auto release = [&](const std::string& first, const std::string& second, bool there) {
        std::vector<ZipItem> all{{"a.exe", code(false)}, {"a.deps.json", text("{" + first + "}")}, {"b.exe", code(false)}, {"b.deps.json", text("{" + second + "}")}};
        if (there) all.push_back({"Extra.dll", code(true)});
        return all;
    };
    CHECK(lost(run(release("", entry, true), release("", "", false), numbers("", ""))) == 0);
    CHECK(lost(run(release(entry, "", true), release("", "", false), numbers("", ""))) == 0);
    CHECK(lost(run(release("", entry, true), release("", entry, false), numbers("", ""))) == 1);
    CHECK(lost(run(release("", "", true), release("", "", false), numbers("", ""))) == 1);
}

static void python() {
    const ZipItem tool{"bin/tool", elf("GLIBC_2.17")};
    const Data module = elf("GLIBC_2.17", false);
    // PyPy writes its own version into the names.
    for (const auto& [a, b] : {std::pair<std::string, std::string>{"lib/_util.pypy-80.so", "lib/_util.pypy-81.so"},
                               {"lib/_util.pypy310-pp73-x86_64-linux-gnu.so", "lib/_util.pypy311-pp73-x86_64-linux-gnu.so"}}) {
        CHECK(lost(run({tool, {a, module}}, {tool, {b, module}})) == 0);
        CHECK(lost(run({tool, {a, module}}, {tool, {"lib/_other.pypy-81.so", module}})) == 1);
    }
    // These files mark a folder as a package and are often empty.
    for (const std::string name : {"p/__init__.py", "p/__init__.pyi"}) {
        const auto r = run({tool, {name, text("# Stubs\n")}}, {tool, {name, {}}});
        CHECK(lost(r) == 0 && find(r, Level::note, "empty"));
    }
    CHECK(find(run({tool, {"p/main.py", text("main()\n")}}, {tool, {"p/main.py", {}}}), Level::lost, "empty"));
}

// "from" to "to" are the numbers of the texts in it.
static Data texts(bool program, int from, int to) {
    Data d = elf("GLIBC_2.17", program);
    for (int i = from; i < to; ++i) {
        const std::string s = '\0' + ("a text of the library, number " + std::to_string(i)) + '\0';
        d.insert(d.end(), s.begin(), s.end());
    }
    return d;
}

static void joined() {
    // Another library of the AppImage contains the plugin now, in a newer version of it.
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, plugin{"usr/lib/loaders/jpeg-loader.so", texts(false, 0, 20)};
    const std::string shared = "usr/lib/libpicture.so.0";
    const ZipItem before{shared, texts(false, 500, 600)}, now{shared, texts(false, 11, 600)};
    const auto r = images({tool, before, plugin}, {tool, now});
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && find(r, Level::note, "unused")->path == plugin.name);
    // The same for a program that became part of another one.
    CHECK(lost(images({tool, before, {"usr/libexec/load", texts(true, 0, 20)}}, {tool, before, {"usr/libexec/convert", texts(true, 5, 90)}})) == 0);
    // Forgotten: nothing else changed, only a few texts are elsewhere, or a second build of it stayed.
    CHECK(missing(images({tool, before, plugin}, {tool, before})) == 1);
    CHECK(missing(images({tool, before, plugin}, {tool, {shared, texts(false, 13, 600)}})) == 1);
    const ZipItem twin{"usr/lib/other/jpeg-loader2.so", texts(false, 0, 21)};
    CHECK(missing(images({tool, before, plugin, twin}, {tool, before, twin})) == 1);
    // Or a second copy under another name stayed.
    CHECK(missing(images({tool, before, plugin, {"usr/lib/loaders/jpeg-loader.so.2", plugin.data}}, {tool, before, {"usr/lib/loaders/jpeg-loader.so.2", plugin.data}})) == 1);
    // Four texts say nothing.
    CHECK(missing(images({tool, before, {"usr/lib/loaders/small.so", texts(false, 0, 4)}}, {tool, now, {"usr/lib/a.so", texts(false, 0, 9)}})) == 1);
    // Something loads it by its name.
    const ZipItem user{"usr/bin/tool", elf("GLIBC_2.17", true, "libc.so.6", {"jpeg-loader.so"})};
    CHECK(lost(images({user, before, {"usr/lib/jpeg-loader.so", plugin.data}}, {user, now})) == 1);
}

// An application with Electron keeps its packages in one archive and the native parts next to it.
static Data asar(const std::string& packages, const std::string& code) {
    const std::string list = "{\"files\":{\"main.js\":{\"size\":9,\"offset\":\"0\"},\"node_modules\":{\"files\":{" + packages + "}}}}";
    Data d(16);
    d[0] = 4;
    for (size_t i = 0; i < 4; ++i) d[12 + i] = static_cast<uint8_t>(list.size() >> 8 * i);
    d.insert(d.end(), list.begin(), list.end());
    d.insert(d.end(), code.begin(), code.end());
    return d;
}

static void packages_of_electron() {
    const ZipItem tool{"tool", elf("GLIBC_2.17")};
    const auto release = [&](const std::string& packages, const std::string& code, const std::string& module = {}) {
        std::vector<ZipItem> all{tool, {"resources/app.asar", asar(packages, code)}};
        if (!module.empty()) all.push_back({"resources/app.asar.unpacked/node_modules/" + module + "/build/base.node", elf("GLIBC_2.17", false)});
        return all;
    };
    const auto package = [](const std::string& name) { return "\"" + name + "\":{\"files\":{\"build\":{\"files\":{\"base.node\":{\"size\":5,\"unpacked\":true}}}}}"; };
    const std::string other = "\"left\":{\"files\":{\"base\":{\"size\":1,\"offset\":\"9\"}}}", both = other + "," + package("base");
    const std::string scoped = "\"@org\":{\"files\":{" + package("base") + "}}";
    const auto o = numbers("", "");
    const auto r = run(release(both, "require(\"base\")", "base"), release(other, "main()"), o);
    CHECK(lost(r) == 0 && find(r, Level::note, "unused"));
    CHECK(lost(run(release(scoped, "", "@org/base"), release(other, ""), o)) == 0);
    // Forgotten: the package is still in the list, or the code still asks for it.
    CHECK(lost(run(release(both, "", "base"), release(both, ""), o)) == 1);
    CHECK(lost(run(release(scoped, "", "@org/base"), release(scoped, ""), o)) == 1);
    CHECK(lost(run(release(both, "", "base"), release(other, "var a=require('base')"), o)) == 1);
    CHECK(lost(run(release(both, "", "base"), release(other, "import a from\"base/lib\""), o)) == 1);
    // The archive never had it, is broken, or is gone.
    CHECK(lost(run(release(other, "", "base"), release(other, ""), o)) == 1);
    CHECK(lost(run(release(both, "", "base"), {tool, {"resources/app.asar", text("{\"files\":{")}}, o)) == 1);
    CHECK(lost(run(release(both, "", "base"), release("\"left\":{\"files\":{", ""), o)) == 1);
    CHECK(lost(run(release(both, "", "base"), {tool}, o)) == 1);
}

// What one AppImage brings is of no use to the other one.
static void several() {
    const auto tool = [](const std::string& name, std::vector<std::string> more = {}, const std::string& version = "GLIBC_2.17") {
        return ZipItem{"usr/bin/" + name, elf(version, true, "libc.so.6", std::move(more))};
    };
    const ZipItem shape{"usr/lib/libshape.so.3", elf("GLIBC_2.17", false)}, runtime{"usr/lib/libstdc++.so.6", elf("GLIBC_2.17", false)};
    const auto two = [&](const std::vector<ZipItem>& a, const std::string& number) {
        return Several({{"one-" + number + ".AppImage", a}, {"two-" + number + ".AppImage", {tool("two", {"libshape.so.3"}), shape, runtime, {"usr/plugins/picture.so", shape.data}}}});
    };
    const auto check = [&](const std::vector<ZipItem>& a, const std::vector<ZipItem>& b, const std::string& number = "1.5") {
        Options o = numbers("", "");
        return compare(two(a, "1.4"), two(b, number), o);
    };
    const ZipItem user = tool("one", {"libshape.so.3"});
    for (const std::string number : {"1.4", "1.5"}) {
        CHECK(lost(check({user, shape}, {user, shape}, number)) == 0);
        CHECK(find(check({user, shape}, {user}, number), Level::lost, "gone"));
        CHECK(missing(check({tool("one"), {"usr/lib/plugin.so", shape.data}}, {tool("one")}, number)) == 1);
        // The other one has a copy of this one.
        CHECK(missing(check({tool("one"), {"usr/plugins/picture.so", shape.data}}, {tool("one")}, number)) == 1);
    }
    // The first one brought its own C++ library, and the second one still does.
    ElfOptions o;
    o.library = "libstdc++.so.6", o.versions = {{"GLIBCXX_3.4.30", false, "f"}};
    const ZipItem cpp{"usr/bin/one", make_elf(o)};
    CHECK(find(check({cpp, runtime}, {cpp}), Level::lost, "glibcxx"));
    // The next release is an archive and not an AppImage any more.
    Options plain = numbers("", "");
    CHECK(find(compare(Image({user, shape}), *release({user}), plain), Level::lost, "gone"));
}

// The AppImage starts a link, and the program has another name.
static void started_by_link() {
    const ZipItem menu{"tool.desktop", text("[Desktop Entry]\nExec=tool %f\n")}, link{"usr/bin/tool", text("../lib/tool/tool-bin"), 0120777};
    const auto program = [](const std::string& name, const std::string& glibc) { return ZipItem{name, elf(glibc)}; };
    const ZipItem other = program("usr/bin/other", "GLIBC_2.17"), third = program("usr/bin/third", "GLIBC_2.16"), start = program("usr/lib/tool/tool-bin", "GLIBC_2.28");
    CHECK(lost(images({menu, link, start, other, third}, {menu, other, third})) == 1);
    CHECK(lost(images({menu, link, start, other}, {menu, link, start, program(other.name, "GLIBC_2.28")})) == 0);
    CHECK(lost(images({menu, link, start, other}, {menu, link, start, program(other.name, "GLIBC_2.29")})) == 1);
}

// The name that programs ask for is a link to a file with a longer number.
static void of_the_desktop_by_link() {
    const auto tool = [](const std::string& name) { return ZipItem{"usr/bin/tool", elf("GLIBC_2.17", true, "libc.so.6", {name})}; };
    for (const auto& [asked, file, losses] : {std::tuple<std::string, std::string, int>{"libz.so.1", "libz.so.1.3.1", 0}, {"libdbus-1.so.3", "libdbus-1.so.3.19.4", 1}}) {
        const auto r = images({tool(asked), {"usr/lib/" + file, elf("GLIBC_2.17", false)}, {"usr/lib/" + asked, text(file), 0120777}}, {tool(asked)});
        CHECK(lost(r) == losses && !!find(r, Level::warning, "gone") == !losses);
    }
}

static void menu_version() {
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")};
    const auto compared = [](std::vector<ZipItem> a, std::vector<ZipItem> b) {
        Options o;
        o.name = "Tool-1.5.AppImage";
        return compare(Image(std::move(a)), Image(std::move(b)), o);
    };
    const auto all = [&](const std::string& number, const std::string& to) {
        return std::vector<ZipItem>{tool, {"usr/share/applications/tool.desktop", text("[Desktop Entry]\nX-AppImage-Version=" + number + "\n")}, {"tool.desktop", text(to), 0120777}};
    };
    for (const std::string to : {"usr/share/applications/tool.desktop", "./usr/share/applications/tool.desktop"}) {
        CHECK(find(compared(all("1.4.0", to), all("1.4.0", to)), Level::lost, "version"));
        CHECK(!find(compared(all("1.4.0", to), all("1.5.0", to)), Level::unknown, "version"));
    }
}

static void other_processor() {
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, plugin{"usr/lib/loaders/jpeg-loader.so", texts(false, 0, 20)};
    ElfOptions o;
    o.program = false, o.wide = false, o.machine = 3;
    Data small = make_elf(o);
    const Data more = texts(false, 0, 40);
    small.insert(small.end(), more.begin() + static_cast<std::ptrdiff_t>(elf("GLIBC_2.17", false).size()), more.end());
    CHECK(missing(images({tool, plugin}, {tool, {"usr/lib32/libpicture.so.0", small}})) == 1);
}

static void asked_in_other_ways() {
    // Code in a text, and code that only looks for the file.
    const ZipItem tool{"tool", elf("GLIBC_2.17")}, module{"resources/app.asar.unpacked/node_modules/base/build/base.node", elf("GLIBC_2.17", false)};
    const std::string other = "\"left\":{\"files\":{}}", both = other + ",\"base\":{\"files\":{}}";
    for (const std::string code : {"eval(\"module.exports = require(\\\"base\\\");\")", "require.resolve('base')", "require ( 'base' )"})
        CHECK(lost(run({tool, module, {"resources/app.asar", asar(both, "")}}, {tool, {"resources/app.asar", asar(other, code)}}, numbers("", ""))) == 1);
    // The archive lies in an AppImage in an archive, and the number in its name is new.
    const auto packed = [&](const std::string& number, std::vector<ZipItem> files) { return Several({{"Tool-" + number + ".AppImage", std::move(files)}}); };
    Options o = numbers("", "");
    const auto r = compare(packed("1.4.0", {tool, module, {"resources/app.asar", asar(both, "")}}), packed("1.5.0", {tool, {"resources/app.asar", asar(other, "")}}), o);
    CHECK(find(r, Level::note, "unused") && !find(r, Level::warning, "gone"));
}

// GLIBCXX and CXXABI are both in libstdc++, so a program that needs GCC 11 for one of them has the other one too.
static void one_library() {
    const auto tool = [](const std::string& library, const std::string& abi) {
        ElfOptions o;
        o.library = "libstdc++.so.6", o.versions = {{library, false, "f"}, {abi, false, "g"}};
        return std::vector<ZipItem>{{"tool", make_elf(o)}};
    };
    const auto check = [&](const std::string& a, const std::string& b, const std::string& c, const std::string& d) { return run(tool(a, b), tool(c, d), numbers("", "")); };
    const auto r = check("GLIBCXX_3.4.29", "CXXABI_1.3.11", "GLIBCXX_3.4.29", "CXXABI_1.3.13");
    CHECK(lost(r) == 0 && find(r, Level::note, "cxxabi"));
    CHECK(find(check("GLIBCXX_3.4.28", "CXXABI_1.3.11", "GLIBCXX_3.4.28", "CXXABI_1.3.13"), Level::lost, "cxxabi"));
    CHECK(lost(check("GLIBCXX_3.4.21", "CXXABI_1.3.13", "GLIBCXX_3.4.29", "CXXABI_1.3.13")) == 0);
    CHECK(find(check("GLIBCXX_3.4.21", "CXXABI_1.3.13", "GLIBCXX_3.4.30", "CXXABI_1.3.13"), Level::lost, "glibcxx"));
    // A number that is newer than this list.
    CHECK(find(check("GLIBCXX_3.4.99", "CXXABI_1.3.11", "GLIBCXX_3.4.99", "CXXABI_1.3.99"), Level::lost, "cxxabi"));
}

// The files of 1.9.7.0 say 1.9.7.
static void zeros_at_the_end() {
    const auto tool = [](const std::string& number) {
        Data d = elf("GLIBC_2.17");
        const std::string s = std::string("before client 1.9.5p8 or older") + '\0' + "the client is called: " + number + '\0';
        d.insert(d.end(), s.begin(), s.end());
        return std::vector<ZipItem>{{"tool", d}};
    };
    CHECK(!find(run(tool("1.9.5"), tool("1.9.7"), numbers("1.9.5", "1.9.7.0", "tool.zip")), Level::lost, "version"));
    CHECK(!find(run(tool("1.9.6"), tool("1.9.7"), numbers("1.9.6.0", "1.9.7.0", "tool.zip")), Level::unknown, "version"));
    CHECK(find(run(tool("1.9.6"), tool("1.9.6"), numbers("1.9.6.0", "1.9.7.0", "tool.zip")), Level::lost, "version"));
    CHECK(find(run(tool("1.9.6"), tool("1.9.6"), numbers("1.9.6", "1.9.7.0", "tool.zip")), Level::lost, "version"));
    // The two differ only in the zero.
    CHECK(find(run(tool("1.9.6"), tool("1.9.6"), numbers("1.9.6", "1.9.6.0", "tool.zip")), Level::lost, "version"));
    // A program that leaves out the last number says the same in 1.9.7.1.
    CHECK(lost(run(tool("1.9.7"), tool("1.9.7"), numbers("1.9.7.0", "1.9.7.1", "tool.zip"))) == 0);
    CHECK(find(run(tool("1.9.7.0"), tool("1.9.7.0"), numbers("1.9.7.0", "1.9.7.1", "tool.zip")), Level::lost, "version"));
}

// Modules of Python and examples are often marked as programs, and nobody can start one in an AppImage.
static void modules_marked() {
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, package{"usr/lib/app/part/__init__.py", text("#")};
    const auto script = [](const std::string& name, uint32_t mode) { return ZipItem{name, text("#!/usr/bin/env python3\n"), mode}; };
    for (const std::string name : {"usr/lib/python3.12/uu.py", "usr/lib/app/part/convert.py", "usr/share/doc/util/example.sh"}) {
        const std::vector<ZipItem> a{tool, package, script(name, 0100755)}, b{tool, package, script(name, 0100644)};
        const auto r = images(a, b);
        CHECK(lost(r) == 0 && find(r, Level::note, "permission"));
        CHECK(lost(run(a, b, numbers("", ""))) == 1);
    }
    for (const std::string name : {"usr/bin/start.py", "usr/bin/start"}) {
        const auto r = images({tool, package, script(name, 0100755)}, {tool, package, script(name, 0100644)});
        CHECK(lost(r) == 0 && find(r, Level::warning, "permission"));
    }
    // The last release was no AppImage.
    Options o = numbers("", "");
    const auto r = compare(*release({tool, script("usr/bin/start", 0100755)}), Image({tool, script("usr/bin/start", 0100644)}), o);
    CHECK(lost(r) == 0 && find(r, Level::warning, "permission"));
    CHECK(lost(images({tool, package, script("AppRun", 0100755)}, {tool, package, script("AppRun", 0100644)})) == 1);
}

// A library or program that one AppImage lost came into another one at the same time.
static void changed_sides() {
    const ZipItem one{"usr/bin/one", elf("GLIBC_2.17", true, "libc.so.6", {"libshape.so.3"})}, two{"usr/bin/two", elf("GLIBC_2.17")};
    const ZipItem shape{"usr/lib/libshape.so.3", elf("GLIBC_2.17", false)}, helper{"usr/libexec/helper", texts(true, 0, 40)};
    for (const std::string number : {"1.4", "1.5"}) {
        const std::string first = "one-" + number + ".AppImage", second = "two-" + number + ".AppImage";
        CHECK(find(archives({{"one-1.4.AppImage", {one, shape}}, {"two-1.4.AppImage", {two}}}, {{first, {one}}, {second, {two, shape}}}), Level::lost, "gone"));
        const auto r = archives({{"one-1.4.AppImage", {two, helper}}, {"two-1.4.AppImage", {two}}}, {{first, {two}}, {second, {two, helper}}});
        CHECK(missing(r) == 1 && !find(r, Level::note, "renamed"));
    }
    // The only program of the last release is gone, and the only new one is in the other AppImage.
    const ZipItem read_me{"read.me", text("#")};
    CHECK(missing(archives({{"one.AppImage", {read_me, helper}}, {"two.AppImage", {read_me}}}, {{"one.AppImage", {read_me}}, {"two.AppImage", {read_me, two}}})) == 1);
    // Both have a new folder for the same program.
    const auto in = [](const std::string& name, const std::string& place, const std::string& glibc) { return std::pair(name, std::vector<ZipItem>{{place + "tool", elf(glibc)}}); };
    CHECK(find(archives({in("tool-a.AppImage", "usr/bin/", "GLIBC_2.17"), in("tool-b.AppImage", "usr/bin/", "GLIBC_2.17")},
                        {in("tool-a.AppImage", "opt/tool/", "GLIBC_2.38"), in("tool-b.AppImage", "opt/tool/", "GLIBC_2.38")}), Level::lost, "glibc"));
}

// Two programs with one name. Only one of them can have moved to the new place.
static void one_place_for_two() {
    const ZipItem tool{"tool", elf("GLIBC_2.17")}, first{"bin/helper", elf("GLIBC_2.17")}, second{"lib/helper", elf("GLIBC_2.16")}, moved{"libexec/helper", elf("GLIBC_2.15")};
    CHECK(lost(run({tool, first}, {tool, moved}, numbers("", ""))) == 0);
    CHECK(lost(run({tool, first, second}, {tool, moved}, numbers("", ""))) == 1);
    CHECK(lost(run({tool, first, second}, {tool, moved, {"share/helper", second.data}}, numbers("", ""))) == 0);
}

// The library lies in the folder of the program, and the name of a folder above it has the number of the release.
static void beside_the_program() {
    const ZipItem user{"usr/bin/one", elf("GLIBC_2.17", true, "libc.so.6", {"libshape.so.3"})}, shape{"usr/bin/libshape.so.3", elf("GLIBC_2.17", false)};
    CHECK(find(archives({{"one-1.4.AppImage", {user, shape}}}, {{"one-1.5.AppImage", {user}}}), Level::lost, "gone"));
    CHECK(find(archives({{"one-1.4.AppImage", {user, shape}}}, {{"one-1.4.AppImage", {user}}}), Level::lost, "gone"));
    const ZipItem read_me{"read.me", text("#")};
    CHECK(find(run({read_me, {"tool-1.4/one", user.data}, {"tool-1.4/libshape.so.3", shape.data}}, {read_me, {"tool-1.5/one", user.data}}, numbers("", "")), Level::lost, "gone"));
    PeOptions o;
    o.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {"shape.dll", {"draw"}}};
    const Data program = make_pe(o);
    o.library = true, o.imports = {{"KERNEL32.dll", {"ExitProcess"}}};
    const ZipItem update{"Update.exe", exe(1)}, dll{"app-1.4.0/shape.dll", make_pe(o)};
    CHECK(find(run({update, {"app-1.4.0/tool.exe", program}, dll}, {update, {"app-1.5.0/tool.exe", program}}, numbers("", "")), Level::lost, "gone"));
}

// Of two AppImages one kept its name.
static void one_renamed() {
    const ZipItem user{"usr/bin/one", elf("GLIBC_2.17", true, "libc.so.6", {"libshape.so.3"})}, shape{"usr/lib/libshape.so.3", elf("GLIBC_2.17", false)};
    const std::vector<ZipItem> all{user, shape};
    const auto r = archives({{"tool.AppImage", all}, {"tool-arm.AppImage", all}}, {{"tool-intel.AppImage", {user}}, {"tool-arm.AppImage", all}});
    CHECK(std::any_of(r.begin(), r.end(), [](const Finding& f) { return f.level == Level::lost && f.path.ends_with("libshape.so.3"); }));
}

// A link or the menu entry starts the script itself, and then the mark counts.
static void script_by_link() {
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, package{"usr/share/app/__init__.py", text("#")}, menu{"app.desktop", text("[Desktop Entry]\nExec=app %f\n")};
    const auto script = [](const std::string& name, uint32_t mode) { return ZipItem{name, text("#!/usr/bin/env python3\n"), mode}; };
    for (const std::string name : {"usr/share/app/start.py", "usr/lib/python3/dist-packages/app/start.py"}) {
        const auto check = [&](const std::vector<ZipItem>& more) {
            std::vector<ZipItem> a{tool, package, script(name, 0100755)}, b{tool, package, script(name, 0100644)};
            a.insert(a.end(), more.begin(), more.end()), b.insert(b.end(), more.begin(), more.end());
            return lost(images(a, b));
        };
        CHECK(check({menu, linked("usr/bin/app", "../../" + name)}) == 1);
        CHECK(check({linked("AppRun", name)}) == 1);
        CHECK(check({menu, linked("usr/bin/other", "../../" + name)}) == 0);
    }
}

// A library for another processor has the right name, but the program cannot load it.
static void name_of_another_processor() {
    ElfOptions o;
    o.library = "libstdc++.so.6", o.versions = {{"GLIBCXX_3.4.30", false, "f"}};
    const ZipItem user{"usr/bin/tool", make_elf(o)}, wide{"usr/lib/libstdc++.so.6", elf("GLIBC_2.17", false)};
    o = {};
    o.program = false, o.wide = false, o.machine = 3;
    const ZipItem small{"usr/lib32/libstdc++.so.6", make_elf(o)}, link{"usr/lib32/libstdc++.so", text("libstdc++.so.6"), 0120777};
    CHECK(find(images({user, wide, small}, {user, small}), Level::lost, "glibcxx"));
    CHECK(!find(images({user, small}, {user, small}), Level::lost, "glibcxx"));
    CHECK(lost(images({user, wide, small, link}, {user, wide, small, link})) == 0);
    // The program starts to need a library, and only one for x86 is there.
    PeOptions p;
    const Data before = make_pe(p);
    p.imports.push_back({"libshape.dll", {"draw"}});
    const Data now = make_pe(p);
    p.imports.pop_back(), p.library = true;
    const Data right = make_pe(p);
    p.machine = 0x14c, p.wide = false;
    CHECK(lost(run({{"tool.exe", before}}, {{"tool.exe", now}, {"libshape.dll", right}}, numbers("", ""))) == 0);
    CHECK(find(run({{"tool.exe", before}}, {{"tool.exe", now}, {"libshape.dll", make_pe(p)}}, numbers("", "")), Level::lost, "library"));
}

// A library for Windows and what others say about it.
static Data dll(const std::string& says = {}, std::vector<std::string> loads = {"KERNEL32.dll"}, uint16_t machine = 0x8664) {
    PeOptions o;
    o.library = true, o.version = {}, o.machine = machine, o.wide = machine != 0x14c, o.imports = {};
    for (const std::string& l : loads) o.imports.push_back({l, {"f"}});
    Data d = make_pe(o);
    d.insert(d.end(), says.begin(), says.end());
    return d;
}

static Data windows_program(const std::string& loads) {
    PeOptions o;
    o.version = {}, o.imports = {{loads, {"f"}}};
    return make_pe(o);
}

static void other_numbers() {
    // The number of the release is part of the name.
    const ZipItem demo13{"bin/az13_rt.dll", dll()}, demo14{"bin/az14_rt.dll", dll()}, demo15{"bin/az15_rt.dll", dll()}, readme{"readme.txt", text("text")};
    const auto o = numbers("1.3", "1.4");
    auto r = run({demo13, readme}, {demo14, readme}, o);
    CHECK(lost(r) == 0 && find(r, Level::note, "renamed") && find(r, Level::note, "renamed")->before == demo13.name && find(r, Level::note, "renamed")->path == demo14.name);
    // Something still names the old one, in capital letters or with two bytes for each.
    CHECK(lost(run({demo13, readme}, {demo14, {"readme.txt", text("load AZ13_rt")}}, o)) == 1);
    std::string wide;
    for (const char c : std::string("az13_rt")) wide += c, wide += '\0';
    CHECK(lost(run({demo13, readme}, {demo14, {"tool.dat", text(wide)}}, o)) == 1);
    // Forgotten: the numbers stand for languages or kinds, so one more or less says nothing.
    CHECK(lost(run({demo13, demo14}, {demo14, demo15}, o)) == 1);
    CHECK(lost(run({demo13, demo14}, {demo14}, o)) == 1);
    CHECK(lost(run({demo13}, {demo14, demo15}, o)) == 1);
    // The other one is for another processor, in another folder, or a program.
    CHECK(lost(run({demo13, readme}, {{demo14.name, dll({}, {"KERNEL32.dll"}, 0x14c)}, readme}, o)) == 1);
    CHECK(lost(run({demo13, readme}, {{"lib/az14_rt.dll", dll()}, readme}, o)) == 1);
    CHECK(lost(run({demo13, readme}, {{demo14.name, make_pe()}, readme}, o)) == 1);
    // A program still loads it at start.
    const ZipItem user{"bin/tool.exe", windows_program("az13_rt.dll")};
    CHECK(find(run({demo13, user}, {demo14, user}, o), Level::lost, "gone"));

    // Python 2.5 wants another ending.
    const ZipItem code{"demo.py", text("import _demo")};
    r = run({{"_demo.dll", dll()}, code}, {{"_demo.pyd", dll()}, code}, o);
    CHECK(lost(r) == 0 && find(r, Level::note, "renamed"));
    CHECK(lost(run({{"_demo.dll", dll()}, code}, {{"_demo.pyd", dll()}, {"demo.py", text("load('_demo.dll')")}}, o)) == 1);
    CHECK(lost(run({{"_demo.dll", dll()}, code}, {code}, o)) == 1);
}

static void nobody_names_it() {
    const auto o = numbers("", "");
    const ZipItem tool{"tool.exe", windows_program("KERNEL32.dll")}, stray{"libhistory8.dll", dll()};
    const auto list = [](const std::string& s) { return ZipItem{"list.txt", text(s)}; };
    // Nothing ever loaded or named the numbered library of MinGW. It came along with others.
    const auto r = run({tool, stray, list("nothing")}, {tool, list("nothing")}, o);
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && find(r, Level::note, "unused")->path == stray.name);
    // Something names it, in one of the two releases.
    CHECK(lost(run({tool, stray, list("history8")}, {tool, list("history8")}, o)) == 1);
    CHECK(lost(run({tool, stray, list("nothing")}, {tool, list("history8")}, o)) == 1);
    // A program without files for its loaders writes an empty list of them, so an entry that went away with the file explains nothing.
    CHECK(lost(run({tool, stray, list("history8")}, {tool, list("nothing")}, o)) == 1);
    CHECK(lost(run({tool, {"loaders/draw.dll", dll()}, list("loaders/draw.dll")}, {tool, list("nothing")}, o)) == 1);
    // Without a number or without the "lib" it can be a plugin, which programs find by its folder.
    CHECK(lost(run({tool, {"libhistory.dll", dll()}}, {tool}, o)) == 1);
    CHECK(lost(run({tool, {"history8.dll", dll()}}, {tool}, o)) == 1);
    CHECK(lost(run({tool, {"libhistory8.so", elf("GLIBC_2.17", false)}}, {tool}, o)) == 1);
    // A name of a plugin can end with a number too, as in libencode264.dll. Windows looks for libraries next to a program and not in this folder.
    CHECK(lost(run({tool, {"lib/encoders/libencode264.dll", dll()}}, {tool}, o)) == 1);
    CHECK(lost(run({{"bin/tool.exe", tool.data}, {"bin/libhistory8.dll", dll()}}, {{"bin/tool.exe", tool.data}}, o)) == 0);
    CHECK(lost(run({tool, {"libhistory8.pyd", dll()}}, {tool}, o)) == 1);
    CHECK(lost(run({list("history8"), tool, stray}, {tool}, o)) == 1);
    // Without a program the libraries are what people came for.
    CHECK(lost(run({stray, {"libother.dll", dll()}}, {{"libother.dll", dll()}}, o)) == 1);
    CHECK(lost(run({stray, list("nothing")}, {list("nothing")}, o)) == 1);
    // Names that are too short turn up anywhere. One of these does not excuse the next one, in any order.
    const ZipItem link{"a.link", text("tool.exe"), 0120777};
    CHECK(lost(run({link, {"lib3d8.dll", dll()}, stray, {"libother9.dll", dll()}, list("other9"), tool}, {tool, list("nothing")}, o)) == 2);

    // A file that cannot be read could name anything.
    const std::vector<ZipItem> without{tool, {"data", text("step back")}};
    Data zip = make_zip(without);
    const std::string stored = "step back";
    *std::find_end(zip.begin(), zip.end(), stored.begin(), stored.end()) ^= 1;
    Options copy = o;
    copy.strict = true;
    const auto before = release({tool, stray});
    CHECK(lost(compare(*before, *release(without), copy)) == 0);
    CHECK(lost(compare(*before, *open_zip(zip), copy)) == 1);

    // These two belong to compilers.
    CHECK(lost(run({tool, {"mingwm10.dll", dll()}}, {tool}, o)) == 0);
    CHECK(lost(run({tool, {"pthreadGC2.dll", dll()}}, {tool}, o)) == 0);
    const ZipItem user{"tool.exe", windows_program("mingwm10.dll")};
    CHECK(lost(run({user, {"mingwm10.dll", dll()}}, {user}, o)) == 1);
}

static void whole_folder() {
    const auto o = numbers("", "");
    // Libraries that nothing loads at start, in a folder with a program next to it.
    const auto folder = [](const std::vector<std::string>& names, const std::vector<ZipItem>& more = {}) {
        std::vector<ZipItem> out{{"tool.exe", windows_program("KERNEL32.dll")}};
        for (const std::string& n : names) out.push_back({"parts/" + n, dll()});
        out.insert(out.end(), more.begin(), more.end());
        return out;
    };
    const auto names = [&](const std::vector<std::string>& a, const std::vector<std::string>& b, const std::vector<ZipItem>& more = {}) { return run(folder(a, more), folder(b, more), o); };
    const auto r = names({"red.dll", "Green.dll", "blue.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"});
    CHECK(lost(r) == 0 && std::count_if(r.begin(), r.end(), [](const Finding& f) { return f.level == Level::note && f.check == "renamed" && f.path == "parts/wx" + f.before.substr(6); }) == 2);
    CHECK(lost(names({"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {"red.dll", "green.dll", "blue.dll"})) == 0);
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll"}, {"red-mt.dll", "green-mt.dll", "blue-mt.dll"})) == 3);
    // One of them was forgotten, or has other letters. Two files are not enough.
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll", "grey.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"})) == 1);
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll", "grey.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll", "gtkgrey.dll"})) == 1);
    CHECK(lost(names({"red.dll", "green.dll"}, {"wxred.dll", "wxgreen.dll"})) == 2);
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll"}, {"wxred.dll", "wxgreen.dll", "blue-mt.dll"})) == 3);
    // Another file still has the old name. In the new one it is a part.
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {{"list.txt", text("wxred.dll RED.dll")}})) == 1);
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {{"list.txt", text("wxred.dll wxgreen.dll")}})) == 0);
    // A new library with the name of the old file inside says nothing about the others.
    std::vector<ZipItem> self = folder({"wxred.dll", "wxgreen.dll"});
    self.push_back({"parts/wxblue.dll", dll("blue.dll")});
    CHECK(lost(run(folder({"red.dll", "green.dll", "blue.dll"}), self, o)) == 0);
    // Another processor, another folder, or a program loads the old one at start.
    std::vector<ZipItem> other = folder({"wxred.dll", "wxgreen.dll"});
    other.push_back({"parts/wxblue.dll", dll({}, {"KERNEL32.dll"}, 0x14c)});
    CHECK(lost(run(folder({"red.dll", "green.dll", "blue.dll"}), other, o)) == 3);
    other.back() = {"more/wxblue.dll", dll()};
    CHECK(lost(run(folder({"red.dll", "green.dll", "blue.dll"}), other, o)) == 3);
    const ZipItem user{"parts/user.exe", windows_program("red.dll")};
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {user})) == 1);
    // Shorter names, but the old ones do not end with them.
    CHECK(lost(names({"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {"rad.dll", "graan.dll", "blua.dll"})) == 3);
    // One of the new files was there before.
    CHECK(lost(names({"red.dll", "green.dll", "blue.dll", "wxred.dll"}, {"wxred.dll", "wxgreen.dll", "wxblue.dll"})) == 3);
    // Two ways to pair them. The one for more files comes first, and what it leaves over is too little for the other.
    const auto two = names({"red.dll", "green.dll", "blue.dll", "grey.dll", "pink.dll"}, {"gtkblue.dll", "gtkgrey.dll", "gtkpink.dll", "wxred.dll", "wxgreen.dll", "wxblue.dll", "wxgrey.dll"});
    CHECK(lost(two) == 1 && find(two, Level::lost, "gone")->path == "parts/pink.dll");
    CHECK(std::count_if(two.begin(), two.end(), [](const Finding& f) { return f.check == "renamed" && f.path.starts_with("parts/wx"); }) == 4);
    // Other folders and other kinds of files come first and do not matter.
    const auto mixed = [&](const std::string& front, const std::vector<ZipItem>& more) {
        std::vector<ZipItem> out{{"a/" + front + "lone.dll", dll()}, {"parts/" + front + "send.exe", windows_program("KERNEL32.dll")}};
        for (const char* n : {"red.dll", "green.dll", "blue.dll"}) out.push_back({"parts/" + front + n, dll()});
        out.insert(out.end(), more.begin(), more.end());
        return out;
    };
    CHECK(lost(run(mixed("", {}), mixed("wx", {}), o)) == 1);
    CHECK(lost(run(mixed("", {}), mixed("wx", {{"list.txt", text("green.dll")}}), o)) == 2);
    CHECK(lost(run(folder({"red.dll", "green.dll", "blue.dll"}), {{"tool.exe", windows_program("KERNEL32.dll")}, {"parts/wxred.dll", windows_program("KERNEL32.dll")}, {"parts/wxgreen.dll", dll()}, {"parts/wxblue.dll", dll()}}, o)) == 3);
    // The old name can stand in the first file, behind a link, with two bytes for each letter, or in a file next to its own.
    const auto now = [&](std::vector<ZipItem> first, const std::string& says = {}) {
        const auto rest = folder({"wxgreen.dll", "wxblue.dll"});
        first.push_back({"parts/wxred.dll", dll(says)});
        first.insert(first.end(), rest.begin(), rest.end());
        return lost(run(folder({"red.dll", "green.dll", "blue.dll"}), first, o));
    };
    CHECK(now({}) == 0 && now({}, "red.dll") == 0 && now({}, "red.dll green.dll") == 1);
    CHECK(now({{"list.txt", text("red.dll")}}) == 1);
    CHECK(now({{"a.link", text("tool.exe"), 0120777}, {"list.txt", text("red.dll")}}) == 1);
    std::string wide;
    for (const char c : std::string("Red.dll")) wide += c, wide += '\0';
    CHECK(now({{"tool.dat", text(wide)}}) == 1);
    // A file that cannot be read could name all of them.
    auto items = folder({"wxred.dll", "wxgreen.dll", "wxblue.dll"}, {{"data", text("step back")}});
    Data zip = make_zip(items);
    const std::string stored = "step back";
    *std::find_end(zip.begin(), zip.end(), stored.begin(), stored.end()) ^= 1;
    Options copy = o;
    copy.strict = true;
    const auto r3 = compare(*release(folder({"red.dll", "green.dll", "blue.dll"})), *open_zip(zip), copy);
    CHECK(std::count_if(r3.begin(), r3.end(), [](const Finding& f) { return f.level == Level::lost && f.check == "gone"; }) == 3);
    // Programs are compared under their new names.
    const auto programs = [](const std::string& front, const std::string& glibc) {
        return std::vector<ZipItem>{{"bin/" + front + "one", elf("GLIBC_2.17")}, {"bin/" + front + "two", elf("GLIBC_2.17")}, {"bin/" + front + "three", elf(glibc)}};
    };
    CHECK(lost(run(programs("", "GLIBC_2.17"), programs("x", "GLIBC_2.17"), o)) == 0);
    const auto newer = run(programs("", "GLIBC_2.17"), programs("x", "GLIBC_2.38"), o);
    CHECK(lost(newer) == 1 && find(newer, Level::lost, "glibc") && find(newer, Level::lost, "glibc")->path == "bin/xthree");
    // Libraries for Linux too, with the number behind the ending.
    const auto linux_ = [](const std::string& front) {
        return std::vector<ZipItem>{{"tool", elf("GLIBC_2.17")}, {"lib/" + front + "red.so", elf("GLIBC_2.17", false)}, {"lib/" + front + "blue.so.1", elf("GLIBC_2.17", false)}, {"lib/" + front + "green.so.1.2", elf("GLIBC_2.17", false)}};
    };
    CHECK(lost(run(linux_("tool_"), linux_(""), o)) == 0);
    // Not in an AppImage.
    CHECK(missing(images(linux_("tool_"), linux_(""))) == 3);
    // Folders for three versions count as one place, but a new file takes the place of one old file only. The copies for
    // the other two are gone.
    const auto copies = [](const std::string& name, const std::vector<std::string>& versions, const std::vector<std::string>& more = {}) {
        std::vector<ZipItem> out{{"tool", elf("GLIBC_2.17")}};
        for (const std::string& v : versions) out.push_back({"parts-" + v + "/" + name, elf("GLIBC_2.17", false)});
        for (const std::string& next : more) out.push_back({"parts-2.0/" + next, elf("GLIBC_2.17", false)});
        return out;
    };
    CHECK(lost(run(copies("red.so", {"1.0", "1.1", "1.2"}), copies("xred.so", {"1.2"}, {"green.so", "blue.so"}), o)) == 3);
    // Nor are three new files three new names for the same old one.
    CHECK(lost(run(copies("red.so", {"1.0"}, {"green.so", "blue.so"}), copies("xred.so", {"1.0", "1.1", "1.2"}), o)) == 3);
    // Each copy goes with the one in its own folder.
    const auto each = run(copies("red.so", {"1.0", "1.1", "1.2"}), copies("xred.so", {"1.0", "1.1", "1.2"}), o);
    CHECK(lost(each) == 0);
    for (const char* v : {"1.0", "1.1", "1.2"})
        CHECK(std::any_of(each.begin(), each.end(), [&](const Finding& f) { return f.check == "renamed" && f.before == "parts-" + std::string(v) + "/red.so" && f.now == "parts-" + std::string(v) + "/xred.so"; }));
}

// One release for two processors. Each has its libraries under the same names, and links with the same names to them.
static void two_processors() {
    const auto o = numbers("1.0", "1.1");
    const auto file = [](bool wide, bool program, const std::string& needs) {
        ElfOptions e;
        e.wide = wide, e.machine = wide ? 62 : 3, e.program = program, e.library = needs;
        return make_elf(e);
    };
    const auto both = [&](const std::string& programs, const std::string& libraries, const std::string& number, const std::string& needs = "libshape.so.1", bool shipped = true) {
        std::vector<ZipItem> out;
        for (const bool wide : {false, true}) {
            const std::string kind = wide ? "x64" : "x32";
            const auto place = [&](std::string where) { return where.replace(where.find('*'), 1, kind); };
            out.push_back({place(programs) + "tool", file(wide, true, needs)});
            if (!shipped) continue;
            out.push_back({place(libraries) + "libshape.so.1", text("libshape.so.1." + number), 0120777});
            out.push_back({place(libraries) + "libshape.so.1." + number, file(wide, false, "libc.so.6")});
        }
        return out;
    };
    // The new ones lie next to the programs.
    const auto old = both("*/bin/", "*/lib/", "14"), now = both("bin/*/", "bin/*/", "15");
    CHECK(lost(run(old, now, o)) == 0);
    CHECK(lost(run(old, {now.rbegin(), now.rend()}, o)) == 0);
    // Without the library both programs miss it, and when they need it no longer, both copies are a note.
    CHECK(lost(run(both("*/bin/", "*/lib/", "14"), both("*/bin/", "*/lib/", "14", "libshape.so.1", false), o)) == 2);
    CHECK(lost(run(both("*/bin/", "*/lib/", "14"), both("*/bin/", "*/lib/", "14", "libc.so.6", false), o)) == 0);
}

// Libraries that Windows has only since version 10, or not at all, and nobody said so.
static void newly_needed() {
    const auto o = numbers("", "", "T.zip");
    const auto file = [](std::vector<std::string> needs, bool library = false) {
        PeOptions p;
        p.library = library, p.version = {}, p.imports = {{"KERNEL32.dll", {"ExitProcess"}}};
        for (const std::string& name : needs) p.imports.push_back({name, {name.find("synch-l1-2-0") == std::string::npos ? "f" : "WaitOnAddress"}});
        return make_pe(p);
    };
    const std::string heap = "api-ms-win-crt-heap-l1-1-0.dll", math = "api-ms-win-crt-math-l1-1-0.dll";
    const auto notes = [&](const std::vector<ZipItem>& a, const std::vector<ZipItem>& b) {
        const auto r = run(a, b, o);
        CHECK(lost(r) == 0);
        return std::count_if(r.begin(), r.end(), [](const Finding& f) { return f.level == Level::note && f.check == "library"; });
    };
    const ZipItem plain{"T.exe", file({})}, modern{"T.exe", file({heap, math})};
    CHECK(notes({plain}, {modern}) == 1);
    CHECK(find(run({plain}, {modern}, o), Level::note, "library")->path == "C runtime of Windows");
    CHECK(notes({plain}, {{"T.exe", file({"ucrtbase.dll"})}}) == 1);
    // A library that the program loads counts too.
    CHECK(notes({{"T.exe", file({"part.dll"})}, {"part.dll", file({}, true)}}, {{"T.exe", file({"part.dll"})}, {"part.dll", file({heap}, true)}}) == 1);
    // The last release needed it already, or the runtime of Visual Studio that brings it, or the new one ships it.
    CHECK(notes({{"T.exe", file({heap})}}, {modern}) == 0);
    CHECK(notes({{"T.exe", file({"vcruntime140.dll"})}}, {{"T.exe", file({"vcruntime140.dll", heap})}}) == 0);
    CHECK(notes({plain}, {modern, {heap, file({}, true)}, {math, file({}, true)}}) == 0);
    PeOptions ten;
    ten.major = 10, ten.version = {}, ten.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {heap, {"f"}}};
    CHECK(find(run({plain}, {{"T.exe", make_pe(ten)}}, o), Level::lost, "windows"));
    CHECK(!find(run({plain}, {{"T.exe", make_pe(ten)}}, o), Level::note, "library"));

    // Names for parts of Windows. Version 7 has 35 of them, and a program that loads another one at start does not start there.
    const std::string wait = "api-ms-win-core-synch-l1-2-0.dll", beep = "ext-ms-win-ntuser-misc-l1-1-0.dll";
    const auto r = run({plain}, {{"T.exe", file({wait, beep})}}, o);
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "library")->path == wait && find(r, Level::lost, "library")->also == std::vector<std::string>{beep});
    CHECK(find(r, Level::lost, "library")->now == "T.exe loads it at start, and Windows 7 does not have it");
    CHECK(lost(run({{"T.exe", file({"part.dll"})}, {"part.dll", file({}, true)}}, {{"T.exe", file({"part.dll"})}, {"part.dll", file({wait}, true)}}, o)) == 1);
    CHECK(notes({plain}, {{"T.exe", file({"API-MS-Win-Core-Synch-L1-1-0.dll", "api-ms-win-service-management-l2-1-0.dll", "api-ms-win-security-sddl-l1-1-0.dll"})}}) == 0);
    CHECK(lost(run({plain}, {{"T.exe", file({"api-ms-win-core-synch-l2-1-0.dll"})}}, o)) == 1 && lost(run({plain}, {{"T.exe", file({"api-ms-win-core-winrt-l1-1-0.dll"})}}, o)) == 1);
    Options meant = o;
    meant.accepted = accept("library " + wait);
    CHECK(lost(run({plain}, {{"T.exe", file({wait})}}, meant)) == 0);
    // The last release needed one already, the header says it, or the new one ships it.
    CHECK(notes({{"T.exe", file({"api-ms-win-core-path-l1-1-0.dll"})}}, {{"T.exe", file({"api-ms-win-core-path-l1-1-0.dll", wait})}}) == 0);
    PeOptions eight;
    eight.major = 6, eight.minor = 2, eight.version = {}, eight.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {wait, {"WaitOnAddress"}}};
    CHECK(!find(run({plain}, {{"T.exe", make_pe(eight)}}, o), Level::lost, "library"));
    eight.minor = 1;
    CHECK(find(run({plain}, {{"T.exe", make_pe(eight)}}, o), Level::lost, "library"));
    CHECK(notes({plain}, {{"T.exe", file({wait})}, {wait, file({}, true)}}) == 0);

    // Version 7 gets seven more with the update that brings the C runtime, as part of it. Functions of Windows 8 are not in there.
    PeOptions update;
    update.version = {}, update.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {wait, {"SleepConditionVariableCS"}}, {"api-ms-win-core-timezone-l1-1-0.dll", {"f"}}};
    CHECK(notes({plain}, {{"T.exe", make_pe(update)}}) == 1);
    CHECK(notes({modern}, {{"T.exe", make_pe(update)}}) == 0);
    update.imports.push_back({"api-ms-win-core-file-l1-2-0.dll", {"CreateFile2"}});
    CHECK(lost(run({plain}, {{"T.exe", make_pe(update)}}, o)) == 1);
    // One of the seven in the last release did not keep it from starting on version 7, and says that the runtime was needed.
    PeOptions before;
    before.version = {}, before.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {wait, {"SleepConditionVariableCS"}}};
    PeOptions modern_part = before;
    modern_part.imports.push_back({"api-ms-win-core-winrt-l1-1-0.dll", {"f"}});
    CHECK(lost(run({{"T.exe", make_pe(before)}}, {{"T.exe", make_pe(modern_part)}}, o)) == 1);
    CHECK(notes({{"T.exe", make_pe(before)}}, {modern}) == 0);
    // The same name as before, and now with a function of Windows 8, in the same program or in another one.
    CHECK(lost(run({{"T.exe", make_pe(before)}}, {{"T.exe", file({wait})}}, o)) == 1);
    CHECK(lost(run({plain, {"U.exe", make_pe(before)}}, {{"T.exe", file({wait})}, {"U.exe", make_pe(before)}}, o)) == 1);
    CHECK(notes({{"T.exe", file({wait})}}, {{"T.exe", file({wait, beep})}}) == 0);
    // The last release brought its own copy, so it did not need that of Windows.
    CHECK(lost(run({{"T.exe", file({"api-ms-win-core-path-l1-1-0.dll"})}, {"api-ms-win-core-path-l1-1-0.dll", file({}, true)}},
                   {{"T.exe", file({"api-ms-win-core-path-l1-1-0.dll", beep})}, {"api-ms-win-core-path-l1-1-0.dll", file({}, true)}}, o)) == 1);
    // Another program of the last release needed such a part, so it did not start on version 7 before either.
    const ZipItem second{"U.exe", file({"api-ms-win-core-path-l1-1-0.dll"})};
    CHECK(notes({plain, second}, {{"T.exe", file({wait})}, second}) == 1);

    // A plugin that nothing loads at start.
    const auto plugin = [&](std::vector<std::string> needs, const ZipItem& program) { return std::vector<ZipItem>{program, {"plugins/red.dll", file(std::move(needs), true)}}; };
    const auto two = run(plugin({}, plain), plugin({"msvcr100.dll", "msvcp100.dll"}, plain), o);
    CHECK(lost(two) == 0 && find(two, Level::note, "library") && find(two, Level::note, "library")->also.size() == 1);
    CHECK(notes(plugin({"msvcr100.dll"}, plain), plugin({"msvcr100.dll", "msvcp100.dll"}, plain)) == 0);
    CHECK(notes(plugin({}, {"T.exe", file({"msvcr100.dll"})}), plugin({"msvcr100.dll"}, {"T.exe", file({"msvcr100.dll"})})) == 0);
    CHECK(notes(plugin({}, plain), {plain, {"plugins/red.dll", file({"msvcr100.dll"}, true)}, {"plugins/msvcr100.dll", file({}, true)}}) == 0);
    // The program misses it as well, and one loss is enough.
    CHECK(find(run(plugin({}, plain), plugin({"msvcr100.dll"}, {"T.exe", file({"msvcr100.dll"})}), o), Level::lost, "library"));
    CHECK(!find(run(plugin({}, plain), plugin({"msvcr100.dll"}, {"T.exe", file({"msvcr100.dll"})}), o), Level::note, "library"));
}

static void numbers_that_say_nothing() {
    // 0.0.0 is what a tool wrote there that did not know better.
    const auto app = [](const std::string& number, const std::string& build) {
        return std::vector<ZipItem>{{"T.app/Contents/MacOS/T", make_macho()},
                                    {"T.app/Contents/Info.plist", text("<dict><key>CFBundleShortVersionString</key><string>" + number +
                                                                       "</string><key>CFBundleVersion</key><string>" + build + "</string></dict>")}};
    };
    const auto o = numbers("", "", "T.zip");
    CHECK(!find(run(app("0.0.0", "0.0.0"), app("0.0.0", "0.0.0"), o), Level::lost, "version"));
    CHECK(find(run(app("0.0.0", "0.0.0"), app("0.0.0", "0.0.0"), o), Level::unknown, "version"));
    CHECK(find(run(app("0.0.0", "7"), app("0.0.0", "7"), o), Level::lost, "version"));
    CHECK(find(run(app("1.0.0", "1.0.0"), app("0.0.0", "0.0.0"), o), Level::lost, "version"));

    // The field is gone. Nobody can say that the number did not rise.
    PeOptions with, without;
    with.version = {1, 1, 0, 0}, without.version = {};
    Options plain = o;
    const auto r = compare(*release({{"T.exe", make_pe(with)}}), *release({{"T.exe", make_pe(without)}}), plain);
    CHECK(lost(run({{"T.exe", make_pe(with)}}, {{"T.exe", make_pe(without)}}, o)) == 1);
    CHECK(lost(r) == 0 && find(r, Level::warning, "version") && find(r, Level::warning, "version")->before == "1.1.0.0");

    CHECK(version_in("tool-win-1_3_1.zip") == "1.3.1");
    CHECK(version_in("tool_1_3_1_x86_64.zip") == "1.3.1");
    CHECK(version_in("tool-1.3-x86_64_2_1.zip") == "1.3");
    // The kind of processor is no part of the number, and a "v" in front of it changes nothing.
    CHECK(version_in("tool_1_3_1_64.zip") == "1.3.1" && version_in("tool_1_3_1_32.zip") == "1.3.1" && version_in("tool_1_3_64.zip").empty());
    CHECK(version_in("tool_1_3_12_64.zip") == "1.3.12" && version_in("x86_64-tool-1_3_1.zip") == "1.3.1");
    PeOptions same;
    same.version = {1, 3, 1, 0};
    const auto from_names = numbers(version_in("tool_1_3_1_64.zip"), version_in("tool_1_3_2_64.zip"), "T.zip");
    CHECK(find(run({{"T.exe", make_pe(same)}}, {{"T.exe", make_pe(same)}}, from_names), Level::lost, "version"));
    CHECK(version_in("tool-v1_3_1.zip") == "1.3.1" && version_in("V1_3_1") == "1.3.1" && version_in("rev1_3_1.zip").empty());
    CHECK(version_in("9_0_1") == "9.0.1" && version_in("tool-1_2-for-x-1_9_0") == "1.9.0");
    for (const char* none : {"tool-x86_64.zip", "tool-1_3.zip", "tool1_3_1.zip", "tool-1_3_1b.zip", "tool-1_3_1-for-10_4_11.zip", "a_b_c"}) CHECK(version_in(none).empty());
}

int main() {
    for (const auto block : {changed_sides, one_place_for_two, name_of_another_processor, beside_the_program, one_renamed, script_by_link, one_library, zeros_at_the_end, modules_marked, several, started_by_link, of_the_desktop_by_link, menu_version, other_processor, asked_in_other_ways, warnings, first_program, of_the_desktop, unreachable, linked_in, joined, packages_of_electron, image_is_for_linux, weak_libraries, companies, versions, runtimes, lists_of_net, python})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    other_numbers();
    nobody_names_it();
    whole_folder();
    two_processors();
    newly_needed();
    numbers_that_say_nothing();
    return result();
}
