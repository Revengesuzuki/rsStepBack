// SPDX-License-Identifier: GPL-3.0-or-later
// Losses that are often none. They are warnings, and fail the run only with --strict.
#include "image_run.hpp"

static std::vector<Finding> plain(const std::vector<ZipItem>& a, const std::vector<ZipItem>& b, Options o = {}) {
    return compare(*release(a), *release(b), o);
}
static Data dll(const std::string& says = {}, std::vector<std::string> needs = {}) {
    PeOptions o;
    o.library = true, o.version = {};
    for (const std::string& name : needs) o.imports.push_back({name, {"f"}});
    Data out = make_pe(o);
    out.insert(out.end(), says.begin(), says.end());
    return out;
}

static void libraries() {
    const ZipItem tool{"tool.exe", exe(1)}, next{"tool.exe", exe(2)};
    // Nothing loads or names it, so nobody can tell from the files whether it is missed.
    auto r = plain({tool, {"part.dll", dll()}}, {next});
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->path == "part.dll");
    CHECK(lost(run({tool, {"part.dll", dll()}}, {next})) == 1);
    Options o;
    o.accepted = accept("gone part.dll");
    r = plain({tool, {"part.dll", dll()}}, {next}, o);
    CHECK(find(r, Level::accepted, "gone") && !find(r, Level::warning, "gone") && !find(r, Level::note, "accept"));

    // A name somewhere inside does not say that it is missed. The other file may only tell about it.
    const auto naming = [](const std::string& name) { Data d = exe(2); d.insert(d.end(), name.begin(), name.end()); return d; };
    CHECK(lost(plain({tool, {"part.dll", dll()}}, {{"tool.exe", naming("cannot open part.dll")}})) == 0);
    CHECK(lost(run({tool, {"part.dll", dll()}}, {{"tool.exe", naming("cannot open part.dll")}})) == 1);

    // A program loads it at start.
    PeOptions user;
    user.version = {1, 0, 2, 0}, user.imports = {{"part.dll", {"f"}}};
    CHECK(lost(plain({tool, {"part.dll", dll()}}, {{"tool.exe", make_pe(user)}})) == 1);
    // The same in a release that has only libraries.
    r = plain({{"a.dll", dll("a")}, {"b.dll", dll("b")}}, {{"a.dll", dll("a")}});
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->path == "b.dll");
    // A translation, with the same name in the folder of every language.
    r = plain({tool, {"de/T.resources.dll", dll("de")}, {"zh-TW/T.resources.dll", dll("tw")}}, {next, {"de/T.resources.dll", dll("de")}});
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->path == "zh-TW/T.resources.dll");
    // The copy for another processor is still there.
    PeOptions x86;
    x86.library = true, x86.version = {}, x86.machine = 0x14c, x86.wide = false;
    CHECK(lost(plain({tool, {"x64/a.dll", dll()}, {"x86/a.dll", make_pe(x86)}}, {next, {"x86/a.dll", make_pe(x86)}})) == 0);
    CHECK(lost(run({tool, {"x64/a.dll", dll()}, {"x86/a.dll", make_pe(x86)}}, {next, {"x86/a.dll", make_pe(x86)}})) == 1);
}

static void programs() {
    // It often has a new name, or was a copy. The files do not say which.
    const Options o = numbers("", "", "tool-1.5.zip");
    const ZipItem tool{"tool.exe", exe(1)}, next{"tool.exe", exe(2)}, other{"helper.exe", exe(1)};
    const auto r = plain({tool, other}, {next}, o);
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->before == "program");
    CHECK(lost(run({tool, other}, {next}, o)) == 1);
    // The one called like the release and the one that --main names are certain.
    CHECK(lost(plain({tool, other}, {{"helper.exe", exe(2)}}, o)) == 1);
    // A second copy, or the same under a longer name.
    CHECK(lost(plain({tool, {"dist/tool.exe", exe(3)}}, {next}, o)) == 0);
    CHECK(lost(plain({tool, {"tool-1.5.exe", exe(1, {"Sleep"})}}, {{"tool-1.5.exe", exe(2, {"Sleep"})}}, o)) == 0);
    CHECK(lost(plain({tool, {"dist/tool.exe", exe(3)}}, {next, {"readme.txt", text("Start tool.exe")}}, o)) == 0);
    CHECK(lost(plain({{"tool2.exe", exe(1)}, other}, {{"helper.exe", exe(2)}}, numbers("", "", "tool2.1-win.zip"))) == 1);
    // The last release put its number into the name.
    CHECK(lost(plain({{"tool-1.4.exe", exe(1)}, other}, {{"helper.exe", exe(2)}}, o)) == 1);
    CHECK(lost(plain({{"tool-1.4.exe", exe(1)}, {"tool.exe", exe(3, {"Sleep"})}, other}, {{"helper.exe", exe(2)}, {"tool.exe", exe(4, {"Sleep"})}}, o)) == 0);
    Options named = o;
    named.main = "helper.exe";
    CHECK(lost(plain({tool, other}, {next}, named)) == 1);
    CHECK(lost(plain({tool, other}, {next, {"start.cmd", text("start HELPER.exe")}}, o)) == 0);
    CHECK(lost(plain({other, {"a.dll", dll()}}, {{"a.dll", dll()}}, o)) == 0 && lost(run({other, {"a.dll", dll()}}, {{"a.dll", dll()}}, o)) == 1);
    // Nothing is left for a system. Build tools leave such files behind.
    const ZipItem linux_one{"build/a.out", elf("GLIBC_2.4")};
    const auto s = plain({tool, linux_one}, {next}, o);
    CHECK(lost(s) == 0 && find(s, Level::warning, "system") && lost(run({tool, linux_one}, {next}, o)) == 1);
}

static void other_names() {
    // A library with the name of the program is no other build of it, and libpart.dll is none of part.dll.
    const ZipItem tool{"tool.exe", exe(1)}, next{"tool.exe", exe(2)};
    PeOptions user;
    user.version = {1, 0, 1, 0}, user.imports = {{"part.dll", {"f"}}};
    const auto r = plain({{"tool.exe", make_pe(user)}, {"part.dll", dll()}, {"libpart.dll", dll("lib")}}, {next, {"libpart.dll", dll("lib")}});
    CHECK(!find(r, Level::warning, "gone") && find(r, Level::note, "unused") && find(r, Level::note, "unused")->path == "part.dll");
    // A program that cannot be read has no version to compare, and one line says so.
    Maker packed;
    packed.data = make_zip({{"tool.exe", exe(2)}});
    packed.put(packed.data.size() - 22 - 54 + 10, 14, 2);
    Options o;
    const auto unread = compare(*release({tool}), *open_zip(packed.data), o);
    CHECK(find(unread, Level::unknown, "file") && !find(unread, Level::warning, "version") && unread.size() == 1);
}

static void of_net() {
    // A program that moved to .NET 8 does not ship what .NET has itself.
    const auto code = [](std::vector<std::string> references) {
        PeOptions p;
        p.net = 1, p.library = true, p.imports = {}, p.references = std::move(references);
        return make_pe(p);
    };
    const std::vector<ZipItem> was{{"T.exe", exe(1)}, {"part.dll", code({"System.Memory"})}, {"System.Memory.dll", code({})}};
    std::vector<ZipItem> now{{"T.exe", exe(2)}, {"part.dll", code({"System.Memory"})}};
    CHECK(lost(plain(was, now)) == 1);
    now.push_back({"T.runtimeconfig.json", text("{}")});
    CHECK(lost(plain(was, now)) == 0 && find(plain(was, now), Level::warning, "gone"));
    CHECK(lost(plain({{"T.exe", exe(1)}, {"part.dll", code({"Demo.Core"})}, {"Demo.Core.dll", code({})}},
                     {{"T.exe", exe(2)}, {"part.dll", code({"Demo.Core"})}, {"T.runtimeconfig.json", text("{}")}})) == 1);
}

static void of_net_for_two_systems() {
    // The .dll refers to "demo", and the files do not say for which system. One of the two is still there.
    PeOptions p;
    p.net = 1, p.library = true, p.imports = {}, p.references = {"demo"};
    const ZipItem code{"part.dll", make_pe(p)}, linux_one{"linux/libdemo.so", elf("GLIBC_2.17", false)}, windows{"win/demo.dll", dll()};
    const auto r = plain({{"T.exe", exe(1)}, code, linux_one, windows}, {{"T.exe", exe(2)}, code, linux_one});
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->path == "win/demo.dll");
    CHECK(lost(plain({{"T.exe", exe(1)}, code, windows}, {{"T.exe", exe(2)}, code})) == 1);
}

static void other_folder() {
    // Windows does not look there by itself, so something else puts the two together, as in packages for Python.
    PeOptions u;
    u.library = true, u.version = {}, u.imports = {{"part-1a2b.dll", {"f"}}};
    const ZipItem module{"tool/core.pyd", make_pe(u)}, part{"tool.libs/part-1a2b.dll", dll()};
    const auto r = plain({module, part}, {module});
    const Finding* const f = find(r, Level::warning, "gone");
    CHECK(lost(r) == 0 && f && f->path == part.name && f->now == "not in the new release, but tool/core.pyd loads it at start, from a folder where Windows does not look");
    CHECK(lost(run({module, part}, {module})) == 1);
    // Every Windows has this one, wherever the copy lay.
    PeOptions c;
    c.version = {1, 0, 1, 0}, c.imports = {{"msvcrt.dll", {"f"}}};
    const ZipItem program{"T.exe", make_pe(c)};
    const auto own = plain({program, {"tools/msvcrt.dll", dll()}}, {program}, numbers("", "", "T.zip"));
    CHECK(!find(own, Level::warning, "gone") && find(own, Level::note, "unused"));
    // The program loaded it at start, and now only .NET code refers to it.
    PeOptions p;
    p.net = 1, p.library = true, p.imports = {}, p.references = {"demo"};
    PeOptions user;
    user.version = {1, 0, 1, 0}, user.imports = {{"demo.dll", {"f"}}};
    const ZipItem code{"part.dll", make_pe(p)};
    CHECK(lost(plain({{"T.exe", make_pe(user)}, code, {"demo.dll", dll()}}, {{"T.exe", exe(2)}, code})) == 1);
}

static void main_in_image() {
    // Nothing in the AppImage starts the helper, but --main names it.
    const ZipItem tool{"usr/bin/tool", elf("GLIBC_2.17")}, helper{"usr/bin/helper", elf("GLIBC_2.17", true, "libc.so.6", {"libm.so.6"})};
    Options o = numbers("", "");
    CHECK(lost(compare(Image({tool, helper}), Image({tool}), o)) == 0);
    o.main = "helper";
    CHECK(lost(compare(Image({tool, helper}), Image({tool}), o)) == 1);
}

static void versions() {
    const auto o = [](const std::string& a, const std::string& b) { return numbers(a, b, "T.zip"); };
    const auto more = [](Data d) { d.push_back(1); return d; };
    const Data was = exe(1), rebuilt = more(exe(1));  // both say 1.0.1.0
    const auto level = [&](const Data& a, const Data& b, const Options& options) {
        const auto r = plain({{"T.exe", a}}, {{"T.exe", b}}, options);
        return lost(r) ? "lost" : find(r, Level::warning, "version") ? "warning" : "other";
    };
    using S = std::string;
    // The same program under a new number.
    CHECK(level(was, was, o("1.0.1", "1.0.2")) == S("lost"));
    // Another program, and nobody changed the number in it.
    CHECK(level(was, rebuilt, o("1.0.1", "1.0.2")) == S("warning"));
    // Nothing says that this is the number of the release. It can be the one of a script language.
    CHECK(level(was, was, o("", "")) == S("warning"));
    CHECK(level(exe(2), was, o("", "")) == S("warning"));
    // It fell, and it was the one of the release.
    CHECK(level(exe(2), was, o("1.0.2", "1.0.3")) == S("lost"));
    // Whoever names the program wants to know.
    Options named = o("", "");
    named.main = "T.exe";
    CHECK(level(was, was, named) == S("lost") && level(was, rebuilt, named) == S("lost"));
    Options strict = o("", "");
    strict.strict = true;
    CHECK(level(was, was, strict) == S("lost"));
    Options accepted = o("", "");
    accepted.accepted = accept("version T.exe");
    CHECK(level(was, was, accepted) == S("other"));

    // The same for an application of macOS.
    const auto app = [&](const std::string& number, bool other) {
        Data program = make_macho();
        if (other) program = more(program);
        return std::vector<ZipItem>{{"T.app/Contents/MacOS/T", program},
                                    {"T.app/Contents/Info.plist", text("<dict><key>CFBundleShortVersionString</key><string>" + number + "</string></dict>")}};
    };
    const auto mac = [&](const std::vector<ZipItem>& a, const std::vector<ZipItem>& b, const Options& options) {
        const auto r = plain(a, b, options);
        return lost(r) ? "lost" : find(r, Level::warning, "version") ? "warning" : "other";
    };
    CHECK(mac(app("1.4.0", false), app("1.4.0", false), o("1.4.0", "1.5.0")) == S("lost"));
    CHECK(mac(app("1.4.0", false), app("1.4.0", true), o("1.4.0", "1.5.0")) == S("warning"));
    CHECK(mac(app("1.4.0", false), app("1.4.0", false), o("", "")) == S("warning"));
    // 1.4 and 1.4.0 are one number.
    CHECK(mac(app("1.4", false), app("1.4.0", true), o("1.4", "1.5")) == S("warning"));
    CHECK(mac(app("1.4.0", false), app("1.4", true), o("1.4.0", "1.5.0")) == S("warning"));
}

static void library_archives() {
    // A copy of the .dll lay there under the name of the import library. Now the right file does.
    const std::string archive = "!<arch>\n/               0           0     0     0       4         `\n";
    const auto r = plain({{"tool.exe", exe(1)}, {"part.lib", dll()}}, {{"tool.exe", exe(2)}, {"part.lib", text(archive)}});
    CHECK(lost(r) == 0 && find(r, Level::note, "damaged") && find(r, Level::note, "damaged")->now == "static or import library");
    CHECK(lost(plain({{"tool.exe", exe(1)}, {"part.dll", dll()}}, {{"tool.exe", exe(2)}, {"part.dll", text(archive)}})) == 1);
}

static void of_windows() {
    // Every Windows has this one, so a program that loads it does not miss the copy.
    PeOptions a, b;
    a.version = {1, 0, 1, 0}, b.version = {1, 0, 2, 0};
    a.imports = b.imports = {{"MSVCRT.dll", {"f"}}, {"part.dll", {"f"}}};
    const ZipItem part{"part.dll", dll()};
    const auto r = plain({{"tool.exe", make_pe(a)}, part, {"msvcrt.dll", dll("c")}}, {{"tool.exe", make_pe(b)}, part});
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && !find(r, Level::warning, "gone"));
    CHECK(lost(plain({{"tool.exe", make_pe(a)}, part, {"msvcrt.dll", dll("c")}}, {{"tool.exe", make_pe(b)}, {"msvcrt.dll", dll("c")}})) == 1);
}

int main() {
    libraries();
    programs();
    other_names();
    of_net();
    of_net_for_two_systems();
    other_folder();
    main_in_image();
    versions();
    library_archives();
    of_windows();
    return result();
}
