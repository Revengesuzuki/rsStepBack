// SPDX-License-Identifier: GPL-3.0-or-later
#include "compare_run.hpp"
#include "json.hpp"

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

    // A library that can be started too is still a library.
    ElfOptions started;
    started.name = "libQt5Core.so.5";
    CHECK(read_binary(Bytes(make_elf())).program && !read_binary(Bytes(make_elf(started))).program);

    // Two programs on their own, under names that do not match.
    CHECK(lost(run({{"tool_old", elf("GLIBC_2.17")}}, {{"new-tool", elf("GLIBC_2.34")}})) == 1);
    CHECK(find(run({{"tool", elf("GLIBC_2.17")}}, {{"notes.txt", {'x'}}}), Level::lost, "gone"));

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

static void packed() {
    const auto tool = [](const std::string& inside, Data extra = {}) {
        std::vector<std::pair<std::string, Data>> files{{"libpython3.so", elf(inside, false)}};
        if (!extra.empty()) files.emplace_back("lib/libstdc++.so.6", std::move(extra));
        return make_pyinstaller(elf("GLIBC_2.7"), files);
    };
    auto r = run({{"tool", tool("GLIBC_2.31")}}, {{"tool", tool("GLIBC_2.35")}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "glibc")->now == "2.35  GLIBC_2.35 from libc.so.6 (f) in libpython3.so, packed inside");
    CHECK(find(r, Level::unknown, "packed")->now.find("need from the system was compared") != std::string::npos);
    CHECK(lost(run({{"tool", tool("GLIBC_2.31")}}, {{"tool", tool("GLIBC_2.31")}})) == 0);

    // A libstdc++ that is packed too serves the others.
    const auto with = [&](const std::string& v) {
        return make_pyinstaller(elf("GLIBC_2.7"), {{"a.so", elf(v, false, "libstdc++.so.6")}, {"lib/libstdc++.so.6", elf("GLIBC_2.17", false)}});
    };
    CHECK(lost(run({{"tool", with("GLIBCXX_3.4.20")}}, {{"tool", with("GLIBCXX_3.4.30")}})) == 0);

    // What the Python library of a Windows program loads is needed at start. Other modules only add functions.
    const auto windows = [](uint32_t build, std::vector<std::pair<std::string, std::vector<std::string>>> python,
                            std::vector<std::pair<std::string, std::vector<std::string>>> module) {
        PeOptions a, b;
        a.library = b.library = true, a.imports = std::move(python), b.imports = std::move(module);
        return make_pyinstaller(exe(build), {{"python311.dll", make_pe(a)}, {"yaml\\_yaml.pyd", make_pe(b)}, {"libffi-8.dll", make_pe()}});
    };
    const Data plain = windows(1, {{"libffi-8.dll", {"call"}}}, {{"python311.dll", {"init"}}});
    r = run({{"a.exe", plain}}, {{"a.exe", windows(2, {{"libffi-8.dll", {"call", "more"}}}, {{"KERNEL32.dll", {"NewCall"}}, {"libpq.dll", {"open"}}})}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::unknown, "windows")->path == "NewCall (kernel32.dll)");
    CHECK(find(r, Level::unknown, "windows")->also == std::vector<std::string>{"open (libpq.dll)"});
    CHECK(find(r, Level::unknown, "packed"));
    r = run({{"a.exe", plain}}, {{"a.exe", windows(2, {{"libffi-8.dll", {"call"}}, {"VCRUNTIME140.dll", {"memcpy"}}}, {})}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "library")->path == "vcruntime140.dll");

    // The bootloader names an old macOS. The Python library tells more.
    const auto mac = [](uint32_t python, uint32_t module) {
        MachOptions outer, a, b;
        a.type = b.type = 6, a.minimum = python << 16, b.minimum = module << 16;
        a.libraries = {"/usr/lib/libSystem.B.dylib"}, b.libraries = {"@rpath/Python"};
        Data d = make_pyinstaller(make_macho(outer), {{"Python.framework/Versions/3.11/Python", make_macho(a)}, {"b.so", make_macho(b)}});
        d.resize(d.size() + (1 << 16) + 1000);  // a signature follows
        return d;
    };
    const Data ventura = mac(13, 13);
    CHECK(lost(run({{"a", ventura}}, {{"a", ventura}})) == 0);
    r = run({{"a", ventura}}, {{"a", mac(14, 13)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "macos")->now == "14.0  declared in the arm64 part in Python.framework/Versions/3.11/Python, packed inside");
    r = run({{"a", ventura}}, {{"a", mac(13, 14)}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "macos")->now.ends_with("in b.so, packed inside"));

    // A damaged archive does not start. When it was so before, it is only reported.
    Data broken = tool("GLIBC_2.35");
    broken[broken.size() - 79] = 0xff;  // length of the archive
    CHECK(find(run({{"tool", tool("GLIBC_2.31")}}, {{"tool", broken}}), Level::lost, "damaged"));
    r = run({{"tool", broken}}, {{"tool", broken}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::unknown, "packed")->now.ends_with("not read"));

    Data image = elf("GLIBC_2.7");
    image[8] = 'A', image[9] = 'I', image[10] = 2;
    CHECK(find(run({{"tool", image}}, {{"tool", image}}), Level::unknown, "packed")->now.starts_with("AppImage"));
}

static void absent_libraries() {
    const auto windows = [](std::vector<std::string> libraries, uint32_t build = 2) {
        PeOptions o;
        o.version = {1, 0, build, 0};
        for (const auto& l : libraries) o.imports.push_back({l, {"f"}});
        return make_pe(o);
    };
    const std::vector<ZipItem> before{{"a.exe", windows({}, 1)}};
    auto r = run(before, {{"a.exe", windows({"libusb-1.0.dll", "user32.dll"})}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "library")->path == "libusb-1.0.dll");
    CHECK(find(r, Level::note, "library")->path == "user32.dll");
    CHECK(lost(run(before, {{"a.exe", windows({"libusb-1.0.dll"})}, {"libusb-1.0.dll", exe(1)}})) == 0);
    Options o;
    o.accepted = accept("library libusb-1.0.dll");
    CHECK(lost(run(before, {{"a.exe", windows({"libusb-1.0.dll"})}}, o)) == 0);

    // The runtime of Visual Studio is not part of Windows, except for very old ones.
    CHECK(lost(run(before, {{"a.exe", windows({"VCRUNTIME140.dll"})}})) == 1);
    CHECK(lost(run(before, {{"a.exe", windows({"msvcp60.dll", "mfc42.dll", "msvcp_win.dll"})}})) == 0);
    // Whoever had to install it before has the rest of it too.
    CHECK(lost(run({{"a.exe", windows({"VCRUNTIME140.dll"}, 1)}}, {{"a.exe", windows({"VCRUNTIME140.dll", "VCRUNTIME140_1.dll"})}})) == 0);
    CHECK(lost(run({{"a.exe", windows({"VCRUNTIME140.dll"}, 1)}, {"vcruntime140.dll", exe(1)}},
                   {{"a.exe", windows({"VCRUNTIME140.dll", "VCRUNTIME140_1.dll"})}, {"vcruntime140.dll", exe(1)}})) == 1);
    CHECK(lost(run({{"a.exe", windows({"MSVCR120.dll"}, 1)}}, {{"a.exe", windows({"VCRUNTIME140.dll"})}})) == 1);

    MachOptions mac;
    const std::vector<ZipItem> plain{{"a", make_macho(mac)}};
    mac.libraries = {"/opt/homebrew/opt/zstd/lib/libzstd.1.dylib", "/usr/lib/libz.1.dylib"};
    r = run(plain, {{"a", make_macho(mac)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "library")->path == mac.libraries[0]);
    mac.libraries = {"@executable_path/../Frameworks/libzstd.1.dylib"};
    CHECK(lost(run(plain, {{"a", make_macho(mac)}, {"Frameworks/libzstd.1.dylib", make_macho()}})) == 0);
}

static void signers() {
    using Pair = std::pair<std::string, std::string>;
    const auto windows = [](const SignerOptions& s) { return read_signer(Bytes(make_cms(s)), false); };
    const auto apple = [](const SignerOptions& s) { return read_signer(Bytes(make_cms(s)), true); };
    CHECK((windows({"Demo Inc.", "Demo, Inc", ""}) == Pair{"demoinc", "Demo Inc."}));
    CHECK((windows({"Key 2", "Demo Inc.", "Unit"}) == Pair{"demoinc", "Key 2 (Demo Inc.)"}));
    CHECK(windows({"Open Source Developer, A", "Open Source Developer", ""}).first == windows({"Open Source Developer, A.", "Open Source Developer", ""}).first);
    // Some makers of certificates changed the order of the names.
    CHECK(windows({"Open Source Developer, SMITH Ann", "", ""}).first == windows({"Open Source Developer, Ann Smith", "", ""}).first);
    CHECK(windows({"Open Source Developer, SMITH Ann", "", ""}).first != windows({"Open Source Developer, Ann Jones", "", ""}).first);
    CHECK(windows({"Ann Smith", "", ""}).first != windows({"Smith Ann Ltd", "", ""}).first);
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
    Report r{"9.9", "old\\\x01\"", "b\xff\xc3\xa7\xed\xa0\x80", {{Level::lost, "gone", "a", "x", "y", {"b", "c"}, {}, {}}}, {}};
    CHECK(to_json(r) == R"({
  "format": 1,
  "rsstepback": "9.9",
  "result": "lost",
  "old": "old\\\u0001\"",
  "new": "b\ufffdç\ufffd\ufffd\ufffd",
  "count": {"lost": 1, "warning": 0, "accepted": 0, "note": 0, "not checked": 0},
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

    r = {};
    CHECK(to_json(r).ends_with("  \"findings\": []\n}\n"));
    r.now = "\x0f\x10\x1f \x7f\x80";
    CHECK(to_json(r).find("\"new\": \"\\u000f\\u0010\\u001f \\u007f\\ufffd\"") != std::string::npos);
}

// Every start of up to four bytes that UTF-8 has a rule for. What counts as valid is computed
// from the number of the letter here, not looked up byte by byte.
static void letters() {
    const auto valid = [](const std::string& s) {
        const auto byte = [&](size_t i) { return static_cast<uint8_t>(s[i]); };
        uint32_t letter = s.size() == 2 ? byte(0) & 0x1f : s.size() == 3 ? byte(0) & 0x0f : byte(0) & 0x07;
        for (size_t i = 1; i < s.size(); ++i) {
            if (byte(i) >> 6 != 2) return false;
            letter = letter << 6 | (byte(i) & 0x3f);
        }
        if (static_cast<unsigned>(byte(0) >> (7 - s.size())) != (1u << (s.size() + 1)) - 2) return false;
        const uint32_t least = s.size() == 2 ? 0x80 : s.size() == 3 ? 0x800 : 0x10000;
        return letter >= least && letter <= 0x10ffff && letter >> 11 != 0x1b;
    };
    size_t wrong = 0;
    const auto look = [&](const std::string& s) {
        const auto first = static_cast<uint8_t>(s[0]);
        if (first >= 0xc0 && first < (s.size() == 3 ? 0xe0 : s.size() == 4 ? 0xf0 : 0)) return;  // a shorter letter and more
        Report r;
        r.before = s;
        // A piece at the end of the text must not take the quotation mark with it.
        const bool whole = to_json(r).find("\"old\": \"" + s + "\",\n") != std::string::npos;
        wrong += whole != valid(s);
    };
    for (int first = 0x80; first < 0x100; ++first)
        for (const int second : {0x41, 0x7f, 0x80, 0x8f, 0x90, 0x9f, 0xa0, 0xbf, 0xc0}) {
            const std::string two{static_cast<char>(first), static_cast<char>(second)};
            look(two);
            for (const char third : {'\x41', '\x7f', '\x80', '\xbf', '\xc0'}) {
                look(two + third);
                for (const char fourth : {'\x41', '\x7f', '\x80', '\xbf', '\xc0'}) look(two + third + fourth);
            }
        }
    CHECK(wrong == 0);
}

static void mentions() {
    const auto said = [](const std::string& check, const std::string& path, const std::string& notes, const std::string& now = {}) {
        std::vector<Finding> all{{Level::lost, check, path, {}, now, {}, {}, {}}};
        std::istringstream in(notes);
        mention(all, in);
        return all[0].mentioned;
    };
    const std::string notes = "# 2.0\n* We dropped support for older glibc.\n- Remove old-plugin.dll\r\n- Windows 10 is needed now\n- Rename decompiler to reader\n";
    CHECK(said("glibc", "tool", notes) == "We dropped support for older glibc.");
    CHECK(said("gone", "a/Old-Plugin.dll", notes) == "Remove old-plugin.dll");
    CHECK(said("gone", "decompiler.exe", notes) == "Rename decompiler to reader");
    CHECK(said("gone", "old.exe", notes).empty());
    CHECK(said("gone", "decompiler.exe", "fix a crash in decompiler").empty());
    CHECK(said("gone", "plugin.dll", "new subplugin.dll2").empty());
    CHECK(said("windows", "a.exe", notes) == "Windows 10 is needed now");
    CHECK(said("signer", "a.exe", "now with Demo Ltd behind it", "Demo Ltd") == "now with Demo Ltd behind it");
    CHECK(said("signature", "a.exe", notes).empty());
    CHECK(said("signature", "a.exe", "none of this", "none").empty());
    CHECK(said("version", "a.exe", notes).empty());
}

static void files() {
    // The name of a Python module changes with the Python version.
    for (const auto& [was, now] : {std::pair{"a/_yaml.cp310-win_amd64.pyd", "a/_yaml.cp314-win_amd64.pyd"},
                                   {"a/b.cpython-39-darwin.so", "a/b.cpython-310-darwin.so"},
                                   {"30fcd23745efe32ce681__mypyc.so", "81d243bd2c585b0f4821__mypyc.so"}}) {
        CHECK(lost(run({{was, elf("GLIBC_2.17", false)}}, {{now, elf("GLIBC_2.17", false)}, {"x", {'x'}}})) == 0);
        CHECK(lost(run({{was, elf("GLIBC_2.17", false)}}, {{"a/other.so", elf("GLIBC_2.17", false)}, {"x", {'x'}}})) == 1);
    }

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
    // Apple silicon starts nothing without a signature, Intel does.
    MachOptions bare = adhoc;
    bare.signature = 0;
    CHECK(find(run({{"a", make_macho(adhoc)}}, {{"a", make_macho(bare)}}), Level::lost, "signature"));
    MachOptions intel_adhoc = adhoc, intel_bare = bare;
    intel_adhoc.cpu = intel_bare.cpu = intel.cpu;
    CHECK(find(run({{"a", make_macho(intel_adhoc)}}, {{"a", make_macho(intel_bare)}}), Level::note, "signature"));
    r = run({{"a", make_fat({make_macho(), make_macho(intel)})}}, {{"a", make_macho()}});
    CHECK(find(r, Level::lost, "arch")->before == "x86_64");
    MachOptions newer;
    newer.minimum = 14u << 16;
    r = run({{"a", make_macho()}}, {{"a", make_macho(newer)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "macos")->now == "14.0  declared in the arm64 part");
    Options up;
    up.accepted = accept("macos 14.0");
    CHECK(lost(run({{"a", make_macho()}}, {{"a", make_macho(newer)}}, up)) == 0);
    r = run({{"T.app/Contents/Resources/a", make_macho()}}, {{"T.app/Contents/Resources/a", make_macho(newer)}});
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

    // The same for .NET, which names assemblies and native libraries elsewhere.
    CHECK(plain_library("Demo.Core.dll") == "demo.core");
    CHECK(plain_library("a/libDemo.so.1") == "demo");
    CHECK(plain_library("Demo.Social") == "demo.social");
    const auto code = [](std::vector<std::string> references) {
        PeOptions o;
        o.net = 1, o.library = true, o.imports = {}, o.references = std::move(references);
        return make_pe(o);
    };
    CHECK((read_binary(Bytes(code({"native.dll", "Demo.Core"}))).references == std::set<std::string>{"native", "demo.core"}));
    const Data plugin = code({}), native = net(0x8664, 0);
    const std::vector<ZipItem> with{{"a.dll", code({"native.dll", "Demo.Core"})}, {"Demo.Core.dll", plugin}, {"native.dll", native}};
    r = run(with, {{"a.dll", code({})}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "unused")->also == std::vector<std::string>{"native.dll"});
    r = run(with, {{"a.dll", code({"Demo.Core"})}, {"native.dll", native}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release, but a.dll refers to it");
    // Unreadable tables could mention anything.
    Data hidden = code({});
    const uint8_t magic[]{0x42, 0x53, 0x4a, 0x42};
    *std::search(hidden.begin(), hidden.end(), std::begin(magic), std::end(magic)) = 0;
    CHECK(!read_binary(Bytes(hidden)).references_known);
    CHECK(lost(run(with, {{"a.dll", hidden}})) == 2);

    // The other system's file with the same name does not count as missing.
    r = run({{"a.dll", code({"native"})}, {"libnative.so", z}, {"native.dll", native}, {"b.so", z}}, {{"a.dll", code({"native"})}, {"native.dll", native}, {"b.so", z}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release");
    r = run({{"t", user}, {"libz.so.1", z}, {"libq.so.1", z}}, {{"t", alone}, {"libz.so.2", z}, {"libq.so.2", z}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "files")->path == "libz.so.1");
    // Everything for one system gone is one finding.
    r = run({{"a.dll", native}, {"b.so", z}, {"c.so", z}}, {{"a.dll", native}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "system")->before == "2 for Linux");
    CHECK(find(r, Level::lost, "system")->also == std::vector<std::string>{"c.so"});
    Options linux_dropped;
    linux_dropped.accepted = accept("system Linux");
    CHECK(lost(run({{"a.dll", native}, {"b.so", z}}, {{"a.dll", native}}, linux_dropped)) == 0);

    // Twenty files of the C runtime are one finding with one name.
    PeOptions crt;
    crt.imports = {{"api-ms-win-crt-a.dll", {"f"}}, {"ucrtbase.dll", {"g"}}};
    const std::vector<ZipItem> own{{"a.exe", make_pe(crt)}, {"api-ms-win-crt-a.dll", native}, {"api-ms-win-crt-b.dll", native}, {"ucrtbase.dll", native}};
    crt.version = {1, 2, 3, 5};
    r = run(own, {{"a.exe", make_pe(crt)}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "gone")->also.size() == 2);
    Options o;
    o.accepted = accept("gone ucrt");
    CHECK(lost(run(own, {{"a.exe", make_pe(crt)}}, o)) == 0);
    crt.imports = {};
    CHECK(lost(run(own, {{"a.exe", make_pe(crt)}})) == 0);

    const Data lib = elf("GLIBC_2.17", false), text{'x'};
    r = run({{"t", elf("GLIBC_2.17")}, {"old/a.so", lib}, {"b.so", lib}, {"c.so.1.2", lib}, {"read.me", text}},
            {{"t", elf("GLIBC_2.17")}, {"new/a.so", lib}, {"c.so.1.3", lib}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "gone")->path == "b.so");
    CHECK(find(r, Level::note, "files")->path == "read.me");

    // A settings file with the name of the program does not replace it, and
    // neither does the copy for another processor.
    r = run({{"tool", elf("GLIBC_2.17")}, {"etc/tool", text}}, {{"etc/tool", text}, {"a.so", lib}});
    CHECK(find(r, Level::lost, "gone")->path == "tool");
    const Data x86 = net(0x14c, 3), x64_dll = net(0x8664, 0);
    r = run({{"x64/a.dll", x64_dll}, {"x86/a.dll", x86}}, {{"x86/a.dll", x86}});
    CHECK(find(r, Level::lost, "gone")->path == "x64/a.dll");
    r = run({{"x64/a.dll", x64_dll}, {"x86/a.dll", x86}}, {{"new/x64/a.dll", x64_dll}, {"x86/a.dll", x86}});
    CHECK(lost(r) == 0);
    // Whoever loads it needs the one for the same processor.
    PeOptions wide;
    wide.imports = {{"a.dll", {"f"}}};
    r = run({{"x64/t.exe", make_pe(wide)}, {"x64/a.dll", x64_dll}, {"x86/a.dll", x86}}, {{"x64/t.exe", make_pe(wide)}, {"x86/a.dll", x86}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release, but x64/t.exe loads it at start");

    r = run({{"t.exe", make_pe(wide)}, {"a.dll", x64_dll}, {"other/a.dll", x64_dll}}, {{"t.exe", make_pe(wide)}, {"other/a.dll", x64_dll}});
    CHECK(find(r, Level::lost, "gone")->now == "not in the new release, but t.exe loads it at start");

    r = run({{"t.exe", make_pe(wide)}, {"a.dll", x64_dll}, {"other/a.dll", x64_dll}}, {{"t.exe", make_pe(wide)}, {"other/a.dll", x64_dll}, {"a.dll", x64_dll}});
    CHECK(r.size() == 1);  // only the unchanged version

    // Content that is gone while the file is still there.
    r = run({{"t", elf("GLIBC_2.17")}, {"data", text}, {"was", {}}}, {{"t", elf("GLIBC_2.17")}, {"data", {}}, {"was", {}}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "empty")->path == "data");

    // A cut download is a loss, a text file with the same start is not a program.
    Data cut = exe(2);
    cut.resize(0x90);
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", cut}}), Level::lost, "damaged"));
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", {}}}), Level::lost, "damaged"));
    CHECK(find(run({{"a.exe", cut}}, {{"a.exe", exe(1)}}), Level::unknown, "file"));
    // Packed in a way this program cannot read says nothing about the file.
    Maker packed;
    packed.data = make_zip({{"a.exe", exe(2)}});
    packed.put(packed.data.size() - 22 - 51 + 10, 14, 2);
    Options none;
    CHECK(find(compare(*release({{"a.exe", exe(1)}}), *open_zip(packed.data), none), Level::unknown, "file"));
}

static void permissions() {
    const Data tool = elf("GLIBC_2.17"), text{'#', '!', '/', 'b', 'i', 'n', '/', 's', 'h'};
    const auto files = [&](uint32_t mode) {
        return std::vector<ZipItem>{{"tool", tool, mode}, {"run.sh", text, mode}, {"notes", {'x'}, mode}, {"a.so", elf("GLIBC_2.17", false), mode}};
    };
    auto r = run(files(0100755), files(0100644));
    CHECK(lost(r) == 2);
    CHECK(find(r, Level::lost, "permission")->path == "tool");
    // Many scripts are marked and nobody starts them, so this one is a warning without --strict.
    Options lenient;
    r = compare(*release(files(0100755)), *release(files(0100644)), lenient);
    CHECK(lost(r) == 1 && find(r, Level::lost, "permission")->path == "tool" && find(r, Level::lost, "permission")->also.empty());
    CHECK(find(r, Level::warning, "permission") && find(r, Level::warning, "permission")->path == "run.sh");
    CHECK(lost(run(files(0100644), files(0100644))) == 0);
    CHECK(lost(run(files(0100644), files(0100755))) == 0);
    // Windows starts a program without it.
    CHECK(lost(run({{"a.exe", exe(1), 0100755}}, {{"a.exe", exe(2), 0100644}})) == 0);
    Options o;
    o.accepted = accept("permission tool");
    CHECK(find(run(files(0100755), files(0100644), o), Level::accepted, "permission")->path == "tool");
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

static void whole_folders() {
    std::vector<ZipItem> before{{"tool", elf("GLIBC_2.17")}, {"tools/kept", elf("GLIBC_2.17")}}, now = before;
    for (const char* name : {"tools/a", "tools/b", "tools/c", "tools/d", "tools/e", "tools/f"})
        before.push_back({name, elf("GLIBC_2.17")});
    auto r = run(before, now);
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "gone")->also.size() == 5);
    CHECK(lost(run({before.begin(), before.end() - 1}, now)) == 5);
    Options o;
    o.accepted = accept("gone tools/a\ngone tools/b");
    CHECK(lost(run(before, now, o)) == 4);
    // The findings that follow are still put together.
    o.accepted = accept("gone x\ngone y");
    r = run(before, now, o);
    CHECK(lost(r) == 1 && find(r, Level::note, "accept") && find(r, Level::note, "accept")->also.size() == 1);
    o.accepted = accept("gone tools/");
    r = run(before, now, o);
    CHECK(lost(r) == 0);
    CHECK(!find(r, Level::note, "accept"));
    o.accepted = accept("gone tool/");
    CHECK(lost(run(before, now, o)) == 1);
}

static void wrong_system() {
    PeOptions library;
    library.library = true;
    const Data dll = make_pe(library), so = elf("GLIBC_2.17", false), tool = elf("GLIBC_2.17");
    auto r = run({{"tool", tool}, {"a.node", so}}, {{"tool", tool}, {"a.node", dll}});
    CHECK(lost(r) == 1);
    CHECK(find(r, Level::lost, "damaged")->before == "library for Linux");
    CHECK(find(r, Level::lost, "damaged")->now == "library for Windows");
    // A start script in place of the program.
    const auto script = [](const std::string& line) { return ZipItem{"tool", {line.begin(), line.end()}}; };
    CHECK(find(run({{"tool", tool}}, {script("#!/bin/sh\nexec x")}), Level::note, "damaged"));
    CHECK(find(run({{"tool", tool}}, {script("#!/usr/bin/env bash\n")}), Level::note, "damaged"));
    CHECK(find(run({{"tool", tool}}, {script("#!/usr/bin/env python3\nx")}), Level::lost, "damaged")->now == "script, #!/usr/bin/env python3");

    // The next release repairs it.
    r = run({{"tool", tool}, {"a.node", dll}}, {{"tool", tool}, {"a.node", so}});
    CHECK(lost(r) == 0);
    CHECK(find(r, Level::note, "damaged"));
    // One stray library does not make it a release for Windows.
    r = run({{"tool", tool}, {"a.dll", dll}}, {{"tool", tool}});
    CHECK(!find(r, Level::lost, "system"));
    CHECK(find(r, Level::lost, "gone"));
}

// Entries as open_images makes them.
class Image : public Release {
public:
    explicit Image(const std::string& menu) {
        entries_ = {{"T.AppImage", 0, {}, true, true}, {"T.AppImage/t.desktop", 0, "usr/t.desktop", false},
                    {"T.AppImage/usr/t.desktop", menu.size(), {}, false}};
        menu_ = {menu.begin(), menu.end()};
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        if (index != 2) return {};
        return {menu_.begin(), menu_.begin() + static_cast<std::ptrdiff_t>(std::min<uint64_t>(limit, menu_.size()))};
    }

private:
    Data menu_;
};

static void menu_version() {
    const auto check = [](const std::string& a, const std::string& b, const std::string& release = {}, const std::string& accepted = {}) {
        Options o;
        o.old_version = release, o.accepted = accept(accepted);
        return lost(compare(Image("[Desktop Entry]\nX-AppImage-Version=" + a + "\nType=Application\n"),
                            Image("[Desktop Entry]\nX-AppImage-Version=" + b + "\n"), o));
    };
    CHECK(check("1.4.0", "1.5.0") == 0);
    CHECK(check("1.4.0", "1.4.0") == 1);
    CHECK(check("1.4.0", "1.4.0", {}, "version AppImage") == 0);
    CHECK(check("1.10.0-beta", "1.9.0") == 1);
    CHECK(check("1.4.0", "1.4.0", "1.4.0") == 1);
    CHECK(check("23.11.4", "2.10.9", "2.10.0") == 0);  // never the number of the release
    CHECK(check("3fa8c1d", "3fa8c1d") == 0);  // a git hash
}

static void folders() {
    CHECK(shown({"t-1.0/bin/t", "t-1.0/a"}, {"t-1.1/bin/t", "t-1.1/a"}) == "bin/t");
    CHECK(shown({"t-1.0/bin/t"}, {"t-1.1/bin/t", "t-1.1/new"}) == "bin/t");
    CHECK(shown({"t-old/bin/t"}, {"t-new/bin/t"}) == "bin/t");
    CHECK(shown({"bin/t"}, {"bin/t", "new"}) == "bin/t");
    CHECK(shown({"bin/t", "a"}, {"t-1.1/bin/t", "t-1.1/a"}) == "bin/t");
    CHECK(shown({"T.app/t"}, {"T.app/t"}) == "T.app/t");
    // A program with another number is the next version of it.
    CHECK(shown({"bin/t-14", "a"}, {"bin/t-15", "a"}) == "bin/t-15");
    CHECK(lost(run({{"bin/a.exe", exe(1)}, {"bin/t-14", elf("GLIBC_2.17", false)}}, {{"bin/a.exe", exe(2)}, {"bin/t-15", elf("GLIBC_2.17", false)}})) == 1);
}

static void versions() {
    auto r = run({{"a.exe", exe(1)}}, {{"a.exe", exe(1)}});
    CHECK(find(r, Level::lost, "version")->now.starts_with("1.0.1.0"));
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
    o.main = {}, o.name = "a-1.0.2-windows.zip";
    CHECK(run(a, b, o).empty());
    o.name = "helper.zip";
    CHECK(find(run(a, b, o), Level::lost, "version"));
    o.name = "ab-1.0.zip";
    CHECK(find(run(a, b, o), Level::unknown, "version"));
    o.main = "typo.exe";
    CHECK(find(run(a, b, o), Level::unknown, "version"));

    // A field that never follows the release says nothing. One that did does.
    Options n;
    n.old_version = "2.0.0", n.new_version = "2.1.0";
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", exe(1)}}, n), Level::unknown, "version"));
    n.old_version = "1.0.1", n.new_version = "1.0.2";
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", exe(1)}}, n), Level::lost, "version"));
    n.old_version = "1.0";
    CHECK(find(run({{"a.exe", exe(1)}}, {{"a.exe", exe(1)}}, n), Level::lost, "version"));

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
    CHECK(find(r, Level::lost, "version")->now.starts_with("Info.plist 1.4 (14)"));
    CHECK(find(run(app("1.4", "14"), app("1.3", "15")), Level::lost, "version"));
    CHECK(!plist_version("<key>CFBundleShortVersionString</key><string>$(MARKETING_VERSION)</string>"));
    CHECK(!plist_version("<key>CFBundleShortVersionString</key><string>1.2"));
    CHECK(!plist_version("bplist00"));

    const auto needs = [](const std::string& number) {
        const std::string text = "<dict><key>LSMinimumSystemVersion</key><string>" + number + "</string></dict>";
        return std::vector<ZipItem>{{"T.app/Contents/Info.plist", Data(text.begin(), text.end())}};
    };
    CHECK(find(run(needs("11.0"), needs("13.0")), Level::lost, "macos")->now == "13.0  LSMinimumSystemVersion");
    CHECK(!find(run(needs("11"), needs("11.0")), Level::note, "macos") && lost(run(needs("11"), needs("11.0"))) == 0);
    CHECK(!find(run(needs("13.0"), needs("11.0")), Level::note, "macos") && lost(run(needs("13.0"), needs("11.0"))) == 0);
    CHECK(find(run(needs("none"), needs("11.0")), Level::note, "macos")->before == "not named");
    Options o;
    o.accepted = accept("macos 13.0");
    CHECK(find(run(needs("11.0"), needs("13.0"), o), Level::accepted, "macos"));
    // 13 and 13.0 are one version.
    o.accepted = accept("macos 13");
    CHECK(find(run(needs("11.0"), needs("13.0"), o), Level::accepted, "macos"));
    o.accepted = accept("macos 13");
    CHECK(find(run(needs("11.0"), needs("13.1"), o), Level::lost, "macos"));
    CHECK(run(app("11.2", ""), app("11.3b", "")).empty());
    CHECK(find(run(app("1.4", "14"), app("$(VERSION)", "15")), Level::unknown, "version"));
    CHECK(find(run(app("11.2", ""), app("11.2", "")), Level::lost, "version")->now.starts_with("Info.plist 11.2"));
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

// Each name in the table of README.md can stand in the accept file, and its line is used.
static void every_name() {
    const Data tool = elf("GLIBC_2.17");
    PeOptions is_signed, old_kind, new_kind;
    is_signed.is_signed = true, is_signed.version = {1, 0, 0, 0}, old_kind.machine = 0x14c, old_kind.wide = false;
    old_kind.library = new_kind.library = true;
    struct Case {
        std::string line;
        ZipItem before, after;
    };
    const std::vector<Case> cases{
        {"windows 10.0", {"t.exe", exe(1)}, {"t.exe", exe(2, {"ExitProcess"}, 10)}},
        {"glibc 2.38", {"t", tool}, {"t", elf("GLIBC_2.38")}},
        {"glibcxx 3.4.30", {"t", elf("GLIBCXX_3.4.1")}, {"t", elf("GLIBCXX_3.4.30")}},
        {"cxxabi 1.3.9", {"t", elf("CXXABI_1.3")}, {"t", elf("CXXABI_1.3.9")}},
        {"arch x86", {"t.dll", make_pe(old_kind)}, {"t.dll", make_pe(new_kind)}},
        {"signature t.exe", {"t.exe", make_pe(is_signed)}, {"t.exe", exe(1, {"ExitProcess"}, 6)}},
        {"system Linux", {"t", tool}, {"t2.exe", exe(1)}},
        {"gone t", {"t", tool}, {"text", {'a'}}},
        {"library cygwin1.dll", {"t.exe", exe(1)}, {"t.exe", [] {
             PeOptions o;
             o.version = {1, 0, 2, 0}, o.imports = {{"KERNEL32.dll", {"ExitProcess"}}, {"cygwin1.dll", {"f"}}};
             return make_pe(o);
         }()}},
        {"empty data", {"data", {'a'}}, {"data", {}}},
        {"permission t", {"t", tool, 0100755}, {"t", tool, 0100644}},
        {"macos 14.0", {"t", make_macho()}, {"t", [] {
             MachOptions o;
             o.minimum = 14u << 16;
             return make_macho(o);
         }()}},
        {"damaged t", {"t", tool}, {"t", {'a', 'b', 'c', 'd', 'e'}}},
        {"version t.exe", {"t.exe", exe(5)}, {"t.exe", exe(4)}}};
    const ZipItem same{"readme", {'a'}};
    for (const Case& c : cases) {
        Options o;
        CHECK(lost(run({c.before, same}, {c.after, same})) == 1);
        o.accepted = accept(c.line);
        const auto r = run({c.before, same}, {c.after, same}, o);
        if (lost(r) || !find(r, Level::accepted, c.line.substr(0, c.line.find(' '))) || find(r, Level::note, "accept"))
            std::cerr << "not accepted: " << c.line << '\n', ++failures;
    }
}

// A system with the glibc that the last release needed has a libstdc++ of the same age.
static void same_age() {
    const auto with = [](const char* glibc, const char* cpp) {
        ElfOptions o;
        o.library = "libstdc++.so.6", o.versions = {{glibc, false, "f"}, {cpp, false, "g"}};
        return std::vector<ZipItem>{{"a.so", make_elf(o)}};
    };
    CHECK(lost(run(with("GLIBC_2.31", "GLIBCXX_3.4"), with("GLIBC_2.31", "GLIBCXX_3.4.28"))) == 0);
    CHECK(lost(run(with("GLIBC_2.31", "GLIBCXX_3.4"), with("GLIBC_2.31", "GLIBCXX_3.4.29"))) == 1);
    CHECK(lost(run(with("GLIBC_2.30", "GLIBCXX_3.4"), with("GLIBC_2.30", "GLIBCXX_3.4.28"))) == 1);
}

// Node.js itself needs glibc 2.17, so a module for it may as well.
static void node_modules() {
    const auto with = [](const char* name, const char* version) { return std::vector<ZipItem>{{name, elf(version, false)}}; };
    CHECK(lost(run(with("a.node", "GLIBC_2.14"), with("a.node", "GLIBC_2.17"))) == 0);
    CHECK(lost(run(with("a.node", "GLIBC_2.14"), with("a.node", "GLIBC_2.18"))) == 1);
    const auto plain = [&](const char* from, const char* to) { return compare(*release(with("a.so", from)), *release(with("a.so", to)), *std::make_unique<Options>()); };
    CHECK(lost(run(with("a.so", "GLIBC_2.14"), with("a.so", "GLIBC_2.17"))) == 1);
    CHECK(lost(plain("GLIBC_2.14", "GLIBC_2.17")) == 0 && find(plain("GLIBC_2.14", "GLIBC_2.17"), Level::warning, "glibc"));
    CHECK(lost(plain("GLIBC_2.14", "GLIBC_2.18")) == 1);
    // Nobody has a system without this any more.
    CHECK(lost(run(with("a.so", "GLIBC_2.0"), with("a.so", "GLIBC_2.5"))) == 0);
    CHECK(lost(run(with("a.so", "GLIBC_2.2.5"), with("a.so", "GLIBC_2.6"))) == 1);
}

int main() {
    every_name();
    windows();
    glibc();
    packed();
    absent_libraries();
    signers();
    json();
    letters();
    mentions();
    files();
    permissions();
    folders();
    whole_folders();
    wrong_system();
    menu_version();
    versions();
    version_text();
    apple_version();
    lists();
    same_age();
    node_modules();
    return result();
}
