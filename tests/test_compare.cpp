// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <sstream>

#include "check.hpp"
#include "json.hpp"
#include "samples.hpp"

using namespace rsb;

static std::vector<Finding> run(const std::vector<ZipItem>& a, const std::vector<ZipItem>& b, Options o = {}) {
    return compare(*release(a), *release(b), o);
}
static const Finding* find(const std::vector<Finding>& all, Level level, const std::string& check) {
    const auto it = std::find_if(all.begin(), all.end(), [&](const Finding& f) { return f.level == level && f.check == check; });
    return it == all.end() ? nullptr : &*it;
}
static int lost(const std::vector<Finding>& all) {
    return static_cast<int>(std::count_if(all.begin(), all.end(), [](const Finding& f) { return f.level == Level::lost; }));
}
static Accepted accept(const std::string& text) {
    std::istringstream in(text);
    return Accepted(in);
}
static Data exe(uint32_t build, std::vector<std::string> functions = {"ExitProcess"}, uint16_t major = 6) {
    PeOptions o;
    o.version = {1, 0, build, 0}, o.major = major;
    o.imports = {{"KERNEL32.dll", std::move(functions)}};
    return make_pe(o);
}
static Data elf(const std::string& version, bool program = true, const std::string& needs = "libc.so.6",
                std::vector<std::string> more = {}) {
    ElfOptions o;
    o.program = program, o.library = needs, o.versions = {{version, false, "f"}}, o.more_libraries = std::move(more);
    return make_elf(o);
}

static void windows() {
    auto r = run({{"a.exe", exe(1)}}, {{"a.exe", exe(2)}});
    CHECK(r.empty());

    r = run({{"a.exe", exe(1)}}, {{"a.exe", exe(2, {"ExitProcess"}, 10)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "windows")->now.starts_with("10.0"));

    // Without a table a new function is not called safe.
    const std::vector<ZipItem> a{{"a.exe", exe(1)}}, b{{"a.exe", exe(2, {"ExitProcess", "WaitOnAddress"})}};
    r = run(a, b);
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::unknown, "windows"));

    std::istringstream table("# demo\nExitProcess\tKernel32.dll\t6.0\nWaitOnAddress\tkernel32.dll\t6.2\n");
    Options o;
    o.windows = WindowsTable(table);
    r = run(a, b, o);
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "windows")->now == "6.2  WaitOnAddress from kernel32.dll");
    CHECK(!find(r, Level::unknown, "windows"));

    o.accepted = accept("windows 6.2\ngone other.exe\n");
    r = run(a, b, o);
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::accepted, "windows"));
    CHECK(find(r, Level::note, "accept"));
    o.accepted = accept("windows 6.1");
    CHECK(lost(run(a, b, o)) == 1);
}

static void glibc() {
    auto r = run({{"tool", elf("GLIBC_2.17")}}, {{"tool", elf("GLIBC_2.34")}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "glibc")->before == "2.17  GLIBC_2.17 from libc.so.6 (f)");
    CHECK(run({{"tool", elf("GLIBC_2.34")}}, {{"tool", elf("GLIBC_2.17")}}).size() == 1);  // only "version" not checked

    // Same rise in two programs, shown by different functions.
    ElfOptions other;
    other.versions = {{"GLIBC_2.34", false, "g"}};
    r = run({{"a", elf("GLIBC_2.17")}, {"b", elf("GLIBC_2.17")}}, {{"a", elf("GLIBC_2.34")}, {"b", make_elf(other)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "glibc")->also == std::vector<std::string>{"b"});

    // 2.9 is older than 2.10.
    CHECK(lost(run({{"tool", elf("GLIBC_2.10")}}, {{"tool", elf("GLIBC_2.9")}})) == 0);

    // The rise comes from a library loaded at start, through its link.
    const auto with = [](const std::string& v) {
        return std::vector<ZipItem>{{"bin/tool", elf("GLIBC_2.17", true, "libc.so.6", {"libx.so.1"})},
                                    {"lib/libx.so.1", {'l', 'i', 'b', 'x', '.', 's', 'o', '.', '1', '.', '2'}, 0120777},
                                    {"lib/libx.so.1.2", elf(v, false)}};
    };
    r = run(with("GLIBC_2.17"), with("GLIBC_2.38"));
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "glibc")->path == "bin/tool");
    CHECK(find(r, Level::lost, "glibc")->now.ends_with("in lib/libx.so.1.2"));

    // Nobody loads this one at start, so it is only a note.
    r = run({{"tool", elf("GLIBC_2.17")}, {"plugin.so", elf("GLIBC_2.17", false)}},
            {{"tool", elf("GLIBC_2.17")}, {"plugin.so", elf("GLIBC_2.38", false)}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "plugin"));

    // A release with its own libstdc++ does not need a newer one from the system.
    const Data runtime = elf("GLIBC_2.17", false);
    r = run({{"tool", elf("GLIBCXX_3.4", true, "libstdc++.so.6")}, {"libstdc++.so.6", runtime}},
            {{"tool", elf("GLIBCXX_3.4.30", true, "libstdc++.so.6")}, {"libstdc++.so.6", runtime}});
    CHECK(lost(r) == 0);

    ElfOptions fixed;
    fixed.dynamic = false;
    r = run({{"tool", make_elf(fixed)}}, {{"tool", elf("GLIBC_2.17")}});
    CHECK(find(r, Level::lost, "glibc")->before == "not needed");

    r = run({{"tool", elf("GLIBC_2.17")}}, {{"tool", elf("GLIBC_2.17", true, "libc.so.6", {"libatomic.so.1", "libm.so.6"})}});
    CHECK(find(r, Level::note, "library")->path == "libatomic.so.1");
    CHECK(find(r, Level::note, "library")->also.empty());
}

static void signers() {
    using Pair = std::pair<std::string, std::string>;
    const auto windows = [](const SignerOptions& s) { return read_signer(Bytes(make_cms(s)), false); };
    const auto apple = [](const SignerOptions& s) { return read_signer(Bytes(make_cms(s)), true); };
    CHECK((windows({"Demo Inc.", "Demo, Inc", ""}) == Pair{"demoinc", "Demo Inc."}));
    CHECK((windows({"Key 2", "Demo Inc.", "Unit"}) == Pair{"demoinc", "Key 2 (Demo Inc.)"}));
    CHECK(windows({"Open Source Developer, A", "Open Source Developer", ""}).first == "opensourcedevelopera");
    CHECK((windows({"Only Name", "", "Unit"}) == Pair{"onlyname", "Only Name"}));
    CHECK((windows({std::string("\0D\x01\x5f", 4), "", "", 0x1e}).second == "D\xc5\x9f"));
    CHECK((windows({"Caf\xe9", "", "", 0x14}).second == "Caf\xc3\xa9"));
    CHECK((windows({"Demo", "", "", 0x0c, false, 9}) == Pair{}));
    CHECK((read_signer(Bytes(), false) == Pair{}));
    CHECK((apple({"Developer ID Application: Demo (AB12)", "Demo", "AB12", 0x0c, true}) ==
           Pair{"developeridapplicationab12", "Developer ID Application: Demo (AB12)"}));
    CHECK(apple({"Developer ID Application: Demo (AB12)", "", "AB12"}).first ==
          apple({"Developer ID Application: New Name (AB12)", "", "AB12"}).first);
    CHECK(apple({"Developer ID Application: Demo (AB12)", "", "AB12"}).first !=
          apple({"Apple Development: Demo (XY99)", "", "AB12"}).first);

    const auto file = [](const std::string& name, uint32_t build, bool library = false) {
        PeOptions o;
        o.is_signed = true, o.library = library, o.version = {1, 0, build, 0};
        if (!name.empty()) o.certificate = make_cms({name, "", ""});
        return make_pe(o);
    };
    CHECK(run({{"a.exe", file("Demo, Inc.", 1)}}, {{"a.exe", file("DEMO INC", 2)}}).empty());
    auto r = run({{"a.exe", file("Demo", 1)}, {"b.dll", file("Demo", 1, true)}}, {{"a.exe", file("Test", 2)}, {"b.dll", file("Test", 1, true)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "signer")->now == "Test");
    CHECK(find(r, Level::note, "signer")->path == "b.dll");
    Options o;
    o.accepted = accept("signer Test");
    CHECK(find(run({{"a.exe", file("Demo", 1)}}, {{"a.exe", file("Test", 2)}}, o), Level::accepted, "signer"));
    o.accepted = accept("signer Other");
    CHECK(find(run({{"a.exe", file("Demo", 1)}}, {{"a.exe", file("Test", 2)}}, o), Level::lost, "signer"));
    r = run({{"a.exe", file("Demo", 1)}}, {{"a.exe", file("", 2)}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::unknown, "signer")->before == "Demo");

    const auto mac = [](const std::string& team, uint32_t cpu = 0x0100000c) {
        MachOptions m;
        m.cpu = cpu, m.certificate = make_cms({"Developer ID Application: X (" + team + ")", "X", team, 0x0c, true});
        return make_macho(m);
    };
    CHECK(!find(run({{"a", mac("A1")}}, {{"a", mac("A1")}}), Level::lost, "signer"));
    CHECK(find(run({{"a", mac("A1")}}, {{"a", mac("B2")}}), Level::lost, "signer"));
    // One part signed by someone else is enough.
    CHECK(find(run({{"a", make_fat({mac("A1"), mac("A1", 0x01000007)})}}, {{"a", make_fat({mac("A1"), mac("B2", 0x01000007)})}}),
               Level::lost, "signer"));
}

static void json() {
    Report r{"9.9", "old\\\x01\"", "b\xff\xc3\xa7\xed\xa0\x80", {{Level::lost, "gone", "a", "x", "y", {"b", "c"}, {}}}, {}};
    CHECK(to_json(r) == R"({
  "format": 1,
  "rsstepback": "9.9",
  "result": "lost",
  "old": "old\\\u0001\"",
  "new": "b\ufffdç\ufffd\ufffd\ufffd",
  "count": {"lost": 1, "accepted": 0, "note": 0, "not checked": 0},
  "findings": [
    {"level": "lost", "check": "gone", "files": ["a", "b", "c"], "old": "x", "new": "y"}
  ]
}
)");
    r.findings.clear();
    CHECK(to_json(r).find("\"result\": \"nothing lost\"") != std::string::npos);
    r.error = "why";
    CHECK(to_json(r).find("\"result\": \"not finished\",\n  \"error\": \"why\"") != std::string::npos);
    CHECK(to_json(r).find("findings") == std::string::npos);
}

static void files() {
    PeOptions s;
    s.is_signed = true;
    const Data is_signed = make_pe(s);
    s.is_signed = false, s.version = {1, 2, 3, 5};
    auto r = run({{"a.exe", is_signed}}, {{"a.exe", make_pe(s)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "signature"));

    MachOptions adhoc;
    adhoc.signature = 1;
    r = run({{"a", make_macho()}}, {{"a", make_macho(adhoc)}});
    CHECK(find(r, Level::lost, "signature")->now == "ad hoc, no certificate");
    MachOptions intel;
    intel.cpu = 0x01000007;
    r = run({{"a", make_fat({make_macho(), make_macho(intel)})}}, {{"a", make_macho()}});
    CHECK(find(r, Level::lost, "arch")->before == "x86_64");
    MachOptions newer;
    newer.minimum = 14u << 16;
    r = run({{"a", make_macho()}}, {{"a", make_macho(newer)}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "macos"));

    const auto net = [](uint16_t machine, uint32_t flags, bool library = true) {
        PeOptions o;
        o.wide = machine != 0x14c, o.machine = machine, o.net = flags, o.library = library;
        return make_pe(o);
    };
    const Data any = net(0x14c, 1), only_x86 = net(0x14c, 3), x64 = net(0x8664, 1);
    CHECK(read_binary(Bytes(any)).arch == std::set<std::string>{"any"});
    CHECK(read_binary(Bytes(only_x86)).arch == std::set<std::string>{"x86"});
    CHECK(run({{"a.dll", x64}}, {{"a.dll", any}}).empty());
    CHECK(run({{"a.dll", any}}, {{"a.dll", x64}}).empty());
    CHECK(lost(run({{"a.dll", only_x86}}, {{"a.dll", x64}})) == 1);
    CHECK(find(run({{"a.exe", net(0x14c, 1, false)}}, {{"a.exe", net(0x8664, 1, false)}}), Level::lost, "arch")->before == "any");

    // The signature was cut off, the program is still there.
    Data stripped = is_signed;
    stripped.resize(stripped.size() - 16);
    r = run({{"a.dll", is_signed}}, {{"a.dll", stripped}});
    CHECK(find(r, Level::lost, "signature")->now == "points outside the file");
    CHECK(!find(r, Level::lost, "damaged"));

    // A library that nothing loads any more was linked in or dropped on purpose.
    const Data user = elf("GLIBC_2.17", true, "libc.so.6", {"libz.so.1"}), alone = elf("GLIBC_2.17");
    const Data z = elf("GLIBC_2.17", false);
    r = run({{"t", user}, {"libz.so.1", z}}, {{"t", alone}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "unused")->path == "libz.so.1");
    r = run({{"t", user}, {"libz.so.1", z}}, {{"t", user}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release, but t loads it at start");
    r = run({{"t", alone}, {"libz.so.1", z}}, {{"t", alone}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release");

    const Data lib = elf("GLIBC_2.17", false), text{'x'};
    r = run({{"t", elf("GLIBC_2.17")}, {"old/a.so", lib}, {"b.so", lib}, {"c.so.1.2", lib}, {"read.me", text}},
            {{"t", elf("GLIBC_2.17")}, {"new/a.so", lib}, {"c.so.1.3", lib}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "gone")->path == "b.so");
    CHECK(find(r, Level::note, "files")->path == "read.me");

    // A cut download is a loss, a text file with the same start is not a program.
    Data cut = exe(2);
    cut.resize(0x90);
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", cut}}), Level::lost, "damaged"));
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", {}}}), Level::lost, "damaged"));
    CHECK(find(run({{"a.exe", cut}}, {{"a.exe", exe(1)}}), Level::unknown, "file"));
}

// The path shown for one program under several ways of packing it.
static std::string shown(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    std::vector<ZipItem> x{{a[0], elf("GLIBC_2.17")}}, y{{b[0], elf("GLIBC_2.34")}};
    for (size_t i = 1; i < a.size(); ++i) x.push_back({a[i], {'x'}});
    for (size_t i = 1; i < b.size(); ++i) y.push_back({b[i], {'x'}});
    const auto r = run(x, y);
    CHECK(lost(r) == 1);
    CHECK(!find(r, Level::note, "files"));
    const Finding* f = find(r, Level::lost, "glibc");
    return f ? f->path : "";
}

static void folders() {
    CHECK(shown({"t-1.0/bin/t", "t-1.0/a"}, {"t-1.1/bin/t", "t-1.1/a"}) == "bin/t");
    CHECK(shown({"t-1.0/bin/t"}, {"t-1.1/bin/t", "t-1.1/new"}) == "bin/t");
    CHECK(shown({"t-old/bin/t"}, {"t-new/bin/t"}) == "bin/t");
    CHECK(shown({"bin/t"}, {"bin/t", "new"}) == "bin/t");
    CHECK(shown({"bin/t", "a"}, {"t-1.1/bin/t", "t-1.1/a"}) == "bin/t");
    CHECK(shown({"T.app/t"}, {"T.app/t"}) == "T.app/t");
}

static void versions() {
    auto r = run({{"a.exe", exe(1)}}, {{"a.exe", exe(1)}});
    CHECK(find(r, Level::lost, "version")->now == "1.0.1.0");
    CHECK(find(run({{"a.exe", exe(2)}}, {{"a.exe", exe(1)}}), Level::lost, "version"));

    // A helper keeps its version. Only the named program counts.
    const std::vector<ZipItem> a{{"a.exe", exe(1)}, {"helper.exe", exe(1)}}, b{{"a.exe", exe(2)}, {"helper.exe", exe(1)}};
    r = run(a, b);
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::unknown, "version"));
    Options o;
    o.main = "a.exe";
    CHECK(run(a, b, o).empty());
    o.main = "helper.exe";
    CHECK(find(run(a, b, o), Level::lost, "version"));
    o.main = "typo.exe";
    CHECK(find(run(a, b, o), Level::unknown, "version"));

    PeOptions blank;
    blank.version = {0, 0, 0, 0};
    CHECK(find(run({{"a.exe", make_pe(blank)}}, {{"a.exe", make_pe(blank)}}), Level::unknown, "version"));
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", make_pe(blank)}}), Level::lost, "version"));
}

static Data with_text(Data program, const std::string& text) {
    program.insert(program.end(), text.begin(), text.end());
    return program;
}

// Programs without a version field, told apart by the text inside.
static void version_text() {
    const auto check = [](const std::string& a, const std::string& b, const std::string& was = "1.4.0",
                          const std::string& now = "1.5.0") {
        Options o;
        o.old_version = was, o.new_version = now;
        const auto r = run({{"t", with_text(elf("GLIBC_2.17"), a)}}, {{"t", with_text(elf("GLIBC_2.17"), b)}}, o);
        if (r.empty()) return std::string("fine");
        CHECK(r.size() == 1 && r[0].check == "version");
        return (r[0].level == Level::lost ? "lost: " : "unknown: ") + r[0].now;
    };
    const std::string name = "this is tool version ", library = " made with somelib/";
    CHECK(check(name + "1.4.0", name + "1.5.0") == "fine");
    CHECK(check(name + "1.4.0", name + "1.4.0") == "lost: still contains 1.4.0, not 1.5.0");
    // The old number may stay as the version of a library.
    CHECK(check(name + "1.4.0" + library + "1.4.0", name + "1.5.0" + library + "1.4.0") == "fine");
    CHECK(check(name + "1.4.0", name + "x" + library + "1.4.0") == "unknown: the new program does not contain 1.5.0");
    // The new number may come from a library while the program is stale.
    CHECK(check(name + "1.4.0" + library + "1.5.0", name + "1.4.0" + library + "1.5.0") ==
          "unknown: contains both 1.4.0 and 1.5.0");
    CHECK(check("none", name + "1.5.0") == "unknown: no version field inside, and the old program does not contain 1.4.0");
    CHECK(check(name + "11.4.0", name + "1.5.0").find("does not contain 1.4.0") != std::string::npos);
    CHECK(check("4.7", "4.8", "4.7", "4.8").find("too short") != std::string::npos);
    CHECK(check(name, name, "1.4.0", "1.4.0").find("both releases are called 1.4.0") != std::string::npos);
    CHECK(check(name, name, "", "1.4.0").find("do not say") != std::string::npos);

    CHECK((find_version("v1.2.3 11.2.3 1.2.34 1.2.3.4 0.1.2.3 (1.2.3).", "1.2.3") == std::vector<size_t>{1, 38}));
    CHECK(version_in("tool-1.2.3-linux-x86_64.zip") == "1.2.3");
    CHECK(version_in("tool_v10.0.zip") == "10.0");
    CHECK(version_in("tool-1.2.3-for-10.15.zip").empty());
    CHECK(version_in("tool-x86_64.zip").empty());
    CHECK(version_in("1.2.3/1.2.3") == "1.2.3");
}

static void apple_version() {
    const auto app = [](const std::string& shown, const std::string& build) {
        const std::string text = "<plist><dict><key>CFBundleShortVersionString</key>\n\t<string>" + shown +
                                 "</string>\n<key>CFBundleVersion</key><string>" + build + "</string></dict></plist>";
        MachOptions plain;
        plain.signature = 0;
        return std::vector<ZipItem>{{"T.app/Contents/MacOS/T", make_macho(plain)},
                                    {"T.app/Contents/Info.plist", Data(text.begin(), text.end())}};
    };
    CHECK(run(app("1.4", "14"), app("1.5", "15")).empty());
    CHECK(run(app("1.4", "14"), app("1.4", "15")).empty());
    const auto r = run(app("1.4", "14"), app("1.4", "14"));
    CHECK(find(r, Level::lost, "version")->now == "Info.plist 1.4 (14)");
    CHECK(find(run(app("1.4", "14"), app("1.3", "15")), Level::lost, "version"));
    CHECK(!plist_version("<key>CFBundleShortVersionString</key><string>$(MARKETING_VERSION)</string>"));
    CHECK(!plist_version("<key>CFBundleShortVersionString</key><string>1.2"));
    CHECK(!plist_version("bplist00"));
}

static void lists() {
    CHECK(without_versions("app-1.2.3/lib.so.4") == "app-#/lib.so.4");
    CHECK(without_versions("x86_64/v2/7z.exe") == "x86_64/v2/7z.exe");
    CHECK(without_versions("1.2") == "#");
    DAMAGED("line 2", accept("# fine\nwindows ten\n"));
    DAMAGED("line 1", accept("windoes 10.0"));
    DAMAGED("line 1", accept("gone"));
    std::istringstream table("a\tb\n");
    DAMAGED("line 1", WindowsTable(table));
}

int main() {
    windows();
    glibc();
    signers();
    json();
    files();
    folders();
    versions();
    version_text();
    apple_version();
    lists();
    return result();
}
