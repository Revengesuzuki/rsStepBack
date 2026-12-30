// SPDX-License-Identifier: GPL-3.0-or-later
// What 0.3.0 got wrong on releases that no rule had seen, see PLAN.md. Every
// block also holds the real loss that must still fail.
#include "compare_run.hpp"

static Data text(const std::string& s) { return {s.begin(), s.end()}; }
static Options numbers(const std::string& a, const std::string& b, const std::string& name = {}) {
    Options o;
    o.old_version = a, o.new_version = b, o.name = name;
    return o;
}
static Data windows_file(uint16_t machine, uint32_t net = 0, bool library = false, std::vector<std::string> loads = {}) {
    PeOptions o;
    o.wide = machine != 0x14c, o.machine = machine, o.net = net, o.library = library, o.version = {};
    for (const std::string& l : loads) o.imports.push_back({l, {"f"}});
    return make_pe(o);
}
static Data mac(std::vector<std::string> loads, uint32_t minimum = 11u << 16, uint32_t type = 2, uint32_t cpu = 0x0100000c) {
    MachOptions o;
    o.signature = 0, o.libraries = std::move(loads), o.minimum = minimum, o.type = type, o.cpu = cpu;
    return make_macho(o);
}
static Data plist(const std::string& minimum) {
    return text("<dict><key>LSMinimumSystemVersion</key><string>" + minimum + "</string></dict>");
}
static constexpr uint32_t ventura = 13u << 16, sierra = 10u << 16 | 12u << 8, intel = 0x01000007;

static void readers() {
    // UPX leaves an empty segment that starts behind the end of the file.
    Data d = make_elf();
    d.resize(d.size() + 64);
    const size_t third = 64 + 2 * 56;
    d[third] = 1, d[third + 11] = 9;
    CHECK(read_binary(Bytes(d)).format == Format::elf);
    d[third + 32] = 1;
    DAMAGED("cut short", read_binary(Bytes(d)));

    // Godot puts the game into a section that says 8 bytes and stores millions.
    d = windows_file(0x8664);
    const size_t sections = 0x80 + 24 + 112 + 128;
    const std::vector<uint8_t> first(d.begin() + sections, d.begin() + sections + 40);
    std::copy(first.begin(), first.end(), d.begin() + sections + 40);
    d[0x86] = 2;
    d[sections + 8] = 8, d[sections + 9] = 0;       // span in memory
    d[sections + 12] = 0, d[sections + 13] = 0x0f;  // one page earlier, 0x0f00
    d[sections + 17] = 2, d[sections + 21] = 2;     // 0x200 bytes stored at 0x200
    CHECK(read_binary(Bytes(d)).libraries.contains("kernel32.dll"));

    // electron-builder appends a list of blocks and its length to the zip file.
    Data z = make_zip({{"a.txt", text("content")}});
    for (int i = 0; i < 70'000; ++i) z.push_back(static_cast<uint8_t>(i));
    for (const uint8_t b : {uint8_t{0}, uint8_t{1}, uint8_t{0x11}, uint8_t{0x70}}) z.push_back(b);
    CHECK(open_zip(z)->entries().size() == 1);
    z.back() ^= 1;
    DAMAGED("without the list at its end", open_zip(z));
}

static void numbers_inside() {
    // Go names its functions like this.
    CHECK(find_version("marshal.func1.2.6", "1.2.6").empty());
    CHECK(find_version("parts/libpart-8fb1c9f6.so.1.2.6", "1.2.6", {"tool"}).empty());
    CHECK(find_version("lib/libtool.so.1.2.6", "1.2.6", {"tool"}).size() == 1);
    CHECK(find_version("tool v1.2.6 demo1.2.6", "1.2.6").size() == 2);  // Rust leaves out the space

    // Electron is the program, and the application with its number lies next to it.
    const auto electron = [](const std::string& s) {
        Data d = elf("GLIBC_2.17");
        const Data more = text("some library, version 1.4.1");
        d.insert(d.end(), more.begin(), more.end());
        return std::vector<ZipItem>{{"demo", d}, {"resources/app.asar", text(s)}};
    };
    auto r = run(electron("1.4.1"), electron("1.5.0"), numbers("1.4.1", "1.5.0"));
    CHECK(lost(r) == 0 && find(r, Level::unknown, "version"));

    // The last release already had this number by mistake, and now it is right.
    const auto app = [](const std::string& n) {
        return std::vector<ZipItem>{{"T.app/Contents/MacOS/T", mac({})},
                                    {"T.app/Contents/Info.plist", text("<key>CFBundleShortVersionString</key><string>" + n + "</string>")}};
    };
    CHECK(lost(run(app("1.4.1"), app("1.4.1"), numbers("1.4.0", "1.4.1"))) == 0);
    CHECK(find(run(app("1.4.0"), app("1.4.0"), numbers("1.4.0", "1.4.1")), Level::lost, "version"));
}

static void swift() {
    // From macOS 10.14.4 on the Swift libraries are part of the system.
    const Data lib = mac({}, 11u << 16, 6);
    const std::string core = "T.app/Contents/Frameworks/libswiftCore.dylib", program = "T.app/Contents/MacOS/T";
    const std::vector<ZipItem> a{{program, mac({"@rpath/libswiftCore.dylib"}, sierra)}, {core, lib}};
    CHECK(lost(run(a, {{program, mac({"/usr/lib/swift/libswiftCore.dylib"}, sierra)}})) == 0);
    CHECK(lost(run(a, {{program, mac({"@rpath/libswiftCore.dylib"}, 10u << 16 | 14u << 8)}, {"T.app/Contents/Info.plist", plist("10.14.6")}})) == 0);
    CHECK(find(run(a, {{program, mac({"@rpath/libswiftCore.dylib"}, sierra)}}), Level::lost, "gone"));
    const std::string kit = "T.app/Contents/Frameworks/K.framework/K", info = "T.app/Contents/Info.plist";
    const Data loads = mac({"@rpath/libswiftCore.dylib"}, sierra, 6);  // the framework is older than the application
    CHECK(lost(run({{program, mac({}, sierra)}, {kit, loads}, {core, lib}, {info, plist("11.0")}}, {{program, mac({}, sierra)}, {kit, loads}, {info, plist("11.0")}})) == 0);
    // This one is a debugging help that nothing loads.
    CHECK(lost(run({{program, mac({})}, {"T.app/Contents/Resources/libswiftRemoteMirror.dylib", lib}}, {{program, mac({})}})) == 0);
    // Newly needed and not there. Only the system may have it.
    CHECK(find(run({{program, mac({})}}, {{program, mac({"@rpath/libswiftCompatibilitySpan.dylib"})}}), Level::note, "library"));
}

static void whose_library() {
    // The second program brings Python and libexpat. The first takes the one of the system.
    const Data expat = elf("GLIBC_2.38", false), main = elf("GLIBC_2.17", true, "libc.so.6", {"libexpat.so.1"}), other = elf("GLIBC_2.17");
    auto r = run({{"demo", main}, {"backend/helper", other}, {"backend/libexpat.so.1", elf("GLIBC_2.17", false)}},
                 {{"demo", main}, {"backend/helper", other}, {"backend/libexpat.so.1", expat}});
    CHECK(lost(r) == 0);
    r = run({{"demo", main}, {"backend/helper", other}, {"backend/libexpat.so.1", expat}}, {{"demo", main}, {"backend/helper", other}});
    CHECK(!find(r, Level::lost, "gone") || !find(r, Level::lost, "gone")->now.ends_with("loads it at start"));
    // Without a helper next to it nobody else can be meant.
    r = run({{"demo", main}, {"lib/libexpat.so.1", expat}}, {{"demo", main}});
    CHECK(find(r, Level::lost, "gone"));

    // A PyInstaller program without "one file" loads the Python library next to it.
    const auto folder_of = [](const std::string& glibc) {
        Data d = make_pyinstaller(elf("GLIBC_2.4"), {{"x.so", elf("GLIBC_2.4", false)}});
        const std::string python = "libpython3.so";
        std::copy(python.begin(), python.end() + 1, d.end() - 64);
        return std::vector<ZipItem>{{"b/t", d}, {"b/libpython3.so", elf(glibc, false)}};
    };
    CHECK(find(run(folder_of("GLIBC_2.17"), folder_of("GLIBC_2.25")), Level::lost, "glibc"));

    // Windows also looks into the folder of the program for a library in lib/.
    const Data user = windows_file(0x8664, 0, true, {"libssl.dll"}), ssl = windows_file(0x8664, 0, true), exe_file = windows_file(0x8664);
    CHECK(lost(run({{"t.exe", exe_file}, {"libssl.dll", ssl}, {"lib/u.dll", user}, {"lib/libssl.dll", ssl}}, {{"t.exe", exe_file}, {"lib/u.dll", user}, {"libssl.dll", ssl}})) == 0);
    CHECK(find(run({{"t.exe", exe_file}, {"x/libssl.dll", ssl}, {"lib/u.dll", user}, {"lib/libssl.dll", ssl}}, {{"t.exe", exe_file}, {"lib/u.dll", user}, {"x/libssl.dll", ssl}}), Level::lost, "gone"));
}

static void left_over() {
    const Data exe_file = windows_file(0x8664), dll = windows_file(0x8664, 0, true);
    // Compiler runtimes are never loaded by hand, so nobody misses this one.
    for (const std::string name : {"libgcc_s_sjlj-1.dll", "msvcp140_1.dll", "concrt140.dll"})
        CHECK(lost(run({{"t.exe", exe_file}, {name, dll}}, {{"t.exe", exe_file}})) == 0);
    CHECK(find(run({{"t.exe", exe_file}, {"plugin.dll", dll}}, {{"t.exe", exe_file}}), Level::lost, "gone"));

    // One of two copies went away.
    const Data gl = elf("GLIBC_2.17", false), tool = elf("GLIBC_2.17");
    CHECK(lost(run({{"t", tool}, {"libEGL.so", gl}, {"swiftshader/libEGL.so", gl}}, {{"t", tool}, {"libEGL.so", gl}})) == 0);
    CHECK(find(run({{"t", tool}, {"swiftshader/libEGL.so", gl}}, {{"t", tool}}), Level::lost, "gone"));

    // A framework that is still there takes care of its own helpers.
    const std::string f = "T.app/Contents/Frameworks/S.framework/Versions/";
    const Data lib = mac({}, 11u << 16, 6), helper = mac({});
    CHECK(lost(run({{"T.app/Contents/MacOS/T", helper}, {f + "A/S", lib}, {f + "A/Resources/relaunch", helper}},
                   {{"T.app/Contents/MacOS/T", helper}, {f + "B/S", mac({"@rpath/libnew.dylib", "/usr/lib/libobjc.A.dylib"}, 11u << 16, 6)}})) == 0);
    const std::vector<ZipItem> whole{{"T.app/Contents/MacOS/T", helper}, {f + "A/S", lib}, {f + "A/Resources/relaunch", helper}};
    CHECK(find(run(whole, {whole[0], whole[1]}), Level::lost, "gone"));  // the same build needs its helper
    CHECK(find(run(whole, {whole[0], whole[2]}), Level::lost, "gone"));
    CHECK(lost(run({whole[0], whole[1], {f + "Current/S", lib}}, {whole[0], whole[1]})) == 0);
    const Data words = windows_file(0x8664, 0, true);
    CHECK(find(run({{"t.exe", exe_file}, {"de/t.resources.dll", words}, {"tr/t.resources.dll", words}}, {{"t.exe", exe_file}, {"de/t.resources.dll", words}}), Level::lost, "gone"));
    CHECK(find(run({{"T.app/Contents/MacOS/T", helper}, {f + "A/S", lib}}, {{"T.app/Contents/MacOS/T", helper}}), Level::lost, "gone"));

    // Python 3.6 wrote its modules down in another way than 3.9 and kept them elsewhere.
    CHECK(lost(run({{"t", tool}, {"py/_bz2.cpython-36m-x86_64-linux-gnu.so", gl}, {"py/a/u.cpython-34m.so", gl}},
                   {{"t", tool}, {"py/lib-dynload/_bz2.cpython-39-x86_64-linux-gnu.so", gl}, {"py/a/u.cpython-36m-x86_64-linux-gnu.so", gl}})) == 0);
    CHECK(find(run({{"t", tool}, {"py/_bz2.cpython-36m-x86_64-linux-gnu.so", gl}}, {{"t", tool}}), Level::lost, "gone"));
}

static void processors() {
    // A file for arm64 that was built for Intel by mistake.
    const auto one = [](uint32_t cpu) { return std::vector<ZipItem>{{"tool", mac({}, 11u << 16, 2, cpu)}}; };
    CHECK(lost(run(one(intel), one(0x0100000c), numbers("", "", "tool-darwin-arm64"))) == 0);
    CHECK(find(run(one(intel), one(0x0100000c), numbers("", "", "tool-darwin")), Level::lost, "arch"));
    CHECK(find(run(one(intel), one(0x0100000c), numbers("", "", "tool-x86_64-arm64")), Level::lost, "arch"));

    // Every Windows starts programs for x86, but not with libraries for something else.
    const Data x64 = windows_file(0x8664), x86 = windows_file(0x14c), any = windows_file(0x14c, 1);
    CHECK(lost(run({{"t.exe", x64}}, {{"t.exe", x86}})) == 0);
    CHECK(lost(run({{"t.exe", any}}, {{"t.exe", x86}})) == 0);
    CHECK(find(run({{"t.exe", x86}}, {{"t.exe", x64}}), Level::lost, "arch"));
    const Data dll64 = windows_file(0x8664, 0, true), dll86 = windows_file(0x14c, 0, true);
    CHECK(lost(run({{"t.exe", x64}, {"a.dll", dll64}}, {{"t.exe", x86}, {"a.dll", dll86}})) == 0);
    CHECK(find(run({{"t.exe", x64}, {"a.dll", dll64}}, {{"t.exe", x64}, {"a.dll", dll86}}), Level::lost, "arch"));
}

static void lowest_macos() {
    const std::string app = "T.app/Contents/", inner = app + "Frameworks/S.framework/Versions/B/U.app/Contents/";
    const auto both = [&](const std::string& outside, const std::string& inside) {
        return std::vector<ZipItem>{{app + "Info.plist", plist(outside)}, {inner + "Info.plist", plist(inside)}};
    };
    CHECK(lost(run(both("26.0", "10.13"), both("26.0", "12.0"))) == 0);
    CHECK(lost(run(both("11.0", "10.13"), both("11.0", "12.0"))) == 1);

    // Without a number in the Info.plist the one in the program counts.
    const auto plain = [&](uint32_t minimum, const std::string& named = {}) {
        return std::vector<ZipItem>{{app + "MacOS/T", mac({}, minimum)}, {app + "Info.plist", named.empty() ? text("<dict></dict>") : plist(named)}};
    };
    CHECK(lost(run(plain(sierra), plain(ventura))) == 1);
    CHECK(lost(run(plain(sierra), plain(ventura, "13.0"))) == 1);
    CHECK(lost(run(plain(sierra, "10.12"), plain(ventura, "10.12"))) == 0);
    CHECK(find(run({{"t", mac({}, 10u << 16 | 14u << 8)}}, {{"t", mac({}, 10u << 16 | 14u << 8 | 4)}}), Level::lost, "macos"));
}

static void development_certificates() {
    const auto by = [](const std::string& common, const std::string& unit) {
        SignerOptions s;
        s.common = common, s.organisation = "Demo", s.unit = unit;
        MachOptions o;
        o.certificate = make_cms(s);
        return std::vector<ZipItem>{{"t", make_macho(o)}};
    };
    const auto old_name = by("Mac Developer: Demo (A)", "TEAM1"), development = by("Apple Development: Demo (A)", "TEAM1"),
               everyone = by("Developer ID Application: Demo (TEAM1)", "TEAM1");
    CHECK(!find(run(old_name, development), Level::lost, "signer"));  // Apple renamed them in 2019
    CHECK(!find(run(development, everyone), Level::lost, "signer"));
    CHECK(find(run(everyone, development), Level::lost, "signer"));
    CHECK(find(run(development, by("Developer ID Application: Other (TEAM2)", "TEAM2")), Level::lost, "signer"));
}

static void renamed() {
    // The only program of an AppImage or folder got a new name. Its needs still count.
    const Data lib = elf("GLIBC_2.17", false);
    auto r = run({{"first", elf("GLIBC_2.17")}, {"libEGL.so", lib}}, {{"second", elf("GLIBC_2.17")}, {"libEGL.so", lib}});
    CHECK(lost(r) == 0 && find(r, Level::note, "renamed"));
    r = run({{"app/one", elf("GLIBC_2.17")}, {"libEGL.so", lib}}, {{"two", elf("GLIBC_2.34")}, {"libEGL.so", lib}});
    CHECK(find(r, Level::lost, "glibc") && !find(r, Level::lost, "gone"));
    // With a second program nobody can say which one replaced it.
    r = run({{"a", elf("GLIBC_2.17")}, {"b", elf("GLIBC_2.17")}}, {{"a", elf("GLIBC_2.17")}, {"c", elf("GLIBC_2.17")}});
    CHECK(find(r, Level::lost, "gone"));
}

// A file with texts of its own, as every real program has.
static Data with_texts(Data d, const std::string& subject, int count = 20) {
    for (int i = 0; i < count; ++i) {
        const Data line = text(subject + " message " + std::to_string(i));
        d.insert(d.end(), line.begin(), line.end());
        d.push_back(0);
    }
    return d;
}

static void other_names() {
    // main became demo-cli, and a second program shares the texts of a library with it.
    const Data plain = with_texts(elf("GLIBC_2.17"), "library", 200);
    const Data cli = with_texts(plain, "cli"), server = with_texts(plain, "server"), bench = with_texts(plain, "bench");
    auto r = run({{"main", cli}, {"server", server}}, {{"demo-cli", cli}, {"server", server}});
    CHECK(lost(r) == 0 && find(r, Level::note, "renamed"));
    r = run({{"main", cli}, {"server", server}}, {{"demo-server", server}, {"demo-cli", cli}, {"demo-bench", bench}});
    CHECK(lost(r) == 0);
    // Its needs are compared with those of the old one.
    r = run({{"main", cli}, {"server", server}}, {{"demo-cli", with_texts(with_texts(elf("GLIBC_2.34"), "library", 200), "cli")}, {"server", server}});
    CHECK(find(r, Level::lost, "glibc") && !find(r, Level::lost, "gone"));
    // A new program that only shares the library does not replace the old one.
    r = run({{"main", cli}, {"server", server}}, {{"demo-bench", bench}, {"server", server}});
    CHECK(find(r, Level::lost, "gone"));
    // Too little of its own to tell.
    const Data few = with_texts(plain, "cli", 4);
    CHECK(find(run({{"main", few}, {"server", server}}, {{"demo-cli", few}, {"server", server}}), Level::lost, "gone"));
    // Programs for another system do not count.
    CHECK(find(run({{"main", cli}, {"server", server}}, {{"demo.exe", with_texts(windows_file(0x8664), "cli")}, {"server", server}}), Level::lost, "gone"));

    // A plugin with another name. When a program loads it at start, the name matters.
    const Data library = elf("GLIBC_2.17", false), a = with_texts(library, "codec"), b = with_texts(library, "filter");
    r = run({{"t", server}, {"p/codec.so", a}, {"p/filter.so", b}}, {{"t", server}, {"p/demo_codec.so", a}, {"p/filter.so", b}});
    CHECK(lost(r) == 0 && find(r, Level::note, "renamed"));
    CHECK(find(run({{"t", server}, {"p/codec.so", a}, {"p/filter.so", b}}, {{"t", server}, {"p/other.so", with_texts(library, "other")}, {"p/filter.so", b}}), Level::lost, "gone"));
    const Data user = with_texts(elf("GLIBC_2.17", true, "libc.so.6", {"codec.so"}), "server");
    CHECK(find(run({{"t", user}, {"codec.so", a}}, {{"t", user}, {"demo_codec.so", a}}), Level::lost, "gone"));
    // Without a program the library is what people link to.
    CHECK(find(run({{"codec.so", a}, {"filter.so", b}}, {{"demo_codec.so", a}, {"filter.so", b}}), Level::lost, "gone"));
}

static void test_programs() {
    const Data tool = elf("GLIBC_2.17"), library = elf("GLIBC_2.17", false);
    for (const std::string name : {"test-parser", "bin/test_parser", "parser_test", "parser-unittest", "tests/parser", "lib/test/helper"})
        CHECK(lost(run({{"tool", tool}, {"other", tool}, {name, tool}}, {{"tool", tool}, {"other", tool}})) == 0);
    CHECK(lost(run({{"tool", tool}, {"tests/plugin.so", library}}, {{"tool", tool}})) == 0);
    for (const std::string name : {"test", "speedtest", "speed-test", "testdisk", "latest", "contest/parser"})
        CHECK(find(run({{"tool", tool}, {"other", tool}, {name, tool}}, {{"tool", tool}, {"other", tool}}), Level::lost, "gone"));
    // Nothing but tests was in the release.
    CHECK(find(run({{"test-a", tool}, {"test-b", tool}}, {{"test-a", tool}}), Level::lost, "gone"));
}

static void into_the_framework() {
    // An updater framework took over the services that lay next to it.
    const auto named = [](const std::string& id) { return text("<dict><key>CFBundleIdentifier</key>\n\t<string>" + id + "</string></dict>"); };
    const Data program = mac({}), kit = mac({}, 11u << 16, 6), newer = mac({"/usr/lib/libobjc.A.dylib"}, 11u << 16, 6);
    const std::string app = "T.app/Contents/", f = app + "Frameworks/Up.framework/Versions/", service = app + "XPCServices/org.up.Launcher.xpc/Contents/";
    const auto before = [&](const std::string& id) {
        return std::vector<ZipItem>{{app + "MacOS/T", program}, {app + "Info.plist", named("net.demo.T")}, {f + "A/Up", kit},
                                    {f + "A/Resources/Info.plist", named("org.up.Up")}, {f + "A/relaunch", program},
                                    {service + "MacOS/org.up.Launcher", program}, {service + "Info.plist", named(id)}};
    };
    std::vector<ZipItem> after{{app + "MacOS/T", program}, {app + "Info.plist", named("net.demo.T")}, {f + "B/Up", newer},
                               {f + "B/Resources/Info.plist", named("org.up.Up")}, {f + "B/relaunch", program},
                               {f + "B/XPCServices/Install.xpc/Contents/MacOS/Install", program}};
    CHECK(lost(run(before("org.up.Launcher"), after)) == 0);
    CHECK(find(run(before("net.demo.Launcher"), after), Level::lost, "gone"));  // a service of the application itself
    CHECK(find(run(before("org.other.Launcher"), after), Level::lost, "gone"));
    after.pop_back();  // the framework has no new program
    CHECK(find(run(before("org.up.Launcher"), after), Level::lost, "gone"));
    // An application by the makers of the framework.
    after.push_back({f + "B/XPCServices/Install.xpc/Contents/MacOS/Install", program});
    auto own = before("org.up.Launcher");
    own[1].data = after[1].data = named("org.up.T");
    CHECK(find(run(own, after), Level::lost, "gone"));
}

int main() {
    for (const auto block : {readers, numbers_inside, swift, whose_library, left_over, processors, lowest_macos, development_certificates, renamed,
                             other_names, test_programs, into_the_framework})
        try {
            block();
        } catch (const Damaged& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
