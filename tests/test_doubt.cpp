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

    // A file of the new release still has the name inside, so it may open the library later.
    const auto naming = [](const std::string& name) { Data d = exe(2); d.insert(d.end(), name.begin(), name.end()); return d; };
    CHECK(lost(plain({tool, {"part.dll", dll()}}, {{"tool.exe", naming("cannot open Part.dll")}})) == 1);
    CHECK(lost(plain({tool, {"part.dll", dll()}}, {next, {"tool.ini", text("load=part.dll")}})) == 1);
    CHECK(lost(plain({tool, {"part.dll", dll()}, {"other.dll", dll("x")}}, {{"tool.exe", naming("other.dll")}})) == 1);

    // A program loads it at start.
    PeOptions user;
    user.version = {1, 0, 2, 0}, user.imports = {{"part.dll", {"f"}}};
    CHECK(lost(plain({tool, {"part.dll", dll()}}, {{"tool.exe", make_pe(user)}})) == 1);
    // Programs are started by name, from anywhere.
    CHECK(lost(plain({tool, {"helper.exe", exe(1)}}, {next})) == 1);
    // Without a program the libraries are what people came for.
    CHECK(lost(plain({{"a.dll", dll("a")}, {"b.dll", dll("b")}}, {{"a.dll", dll("a")}})) == 1);
    // A translation, with the same name in the folder of every language.
    r = plain({tool, {"de/T.resources.dll", dll("de")}, {"zh-TW/T.resources.dll", dll("tw")}}, {next, {"de/T.resources.dll", dll("de")}});
    CHECK(lost(r) == 0 && find(r, Level::warning, "gone") && find(r, Level::warning, "gone")->path == "zh-TW/T.resources.dll");
    // The copy for another processor is still there.
    PeOptions x86;
    x86.library = true, x86.version = {}, x86.machine = 0x14c, x86.wide = false;
    CHECK(lost(plain({tool, {"x64/a.dll", dll()}, {"x86/a.dll", make_pe(x86)}}, {next, {"x86/a.dll", make_pe(x86)}})) == 1);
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
    versions();
    library_archives();
    of_windows();
    return result();
}
