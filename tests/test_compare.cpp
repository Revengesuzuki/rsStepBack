// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <sstream>

#include "check.hpp"
#include "compare.hpp"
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
    files();
    folders();
    versions();
    lists();
    return result();
}
