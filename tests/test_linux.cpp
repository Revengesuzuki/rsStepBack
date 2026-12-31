// SPDX-License-Identifier: GPL-3.0-or-later
// .deb and .rpm: what is read from them, and one package with a known loss for each rule.
#include <fstream>

#include "compare_run.hpp"
#include "linux_rules.hpp"
#include "linux_samples.hpp"

static const std::string unit = "[Unit]\nDescription=x\n[Service]\nExecStart=/usr/bin/tool --serve\n[Install]\nWantedBy=multi-user.target\n";

static PackageOptions tool() {
    PackageOptions o;
    o.files = {{"usr/bin/tool", elf("GLIBC_2.17"), 0755}};
    return o;
}
static PackageOptions served(const std::string& text = unit) {
    PackageOptions o = tool();
    o.files.push_back({"usr/lib/systemd/system/tool.service", bytes_of(text)});
    return o;
}

static std::vector<Finding> run(const Data& a, const Data& b, Options o = {}) {
    return compare(*open_linux_package(Bytes(a)), *open_linux_package(Bytes(b)), o);
}
// Both kinds of packages. In the .rpm the scripts have other names.
static PackageOptions for_rpm(PackageOptions o) {
    std::map<std::string, std::string> scripts;
    for (const auto& [name, text] : o.scripts) scripts[name == "preinst" ? "%pre" : name == "postinst" ? "%post" : name == "prerm" ? "%preun" : "%postun"] = text;
    o.scripts = scripts;
    return o;
}
static std::vector<Finding> debs(const PackageOptions& a, const PackageOptions& b, const Options& o = {}) { return run(make_deb(a), make_deb(b), o); }
static std::vector<Finding> rpms(const PackageOptions& a, const PackageOptions& b, const Options& o = {}) { return run(make_rpm(for_rpm(a)), make_rpm(for_rpm(b)), o); }

static std::string show(const std::vector<Finding>& all) {
    std::string out;
    for (const Finding& f : all)
        if (f.level != Level::unknown && f.check != "size") out += std::to_string(static_cast<int>(f.level)) + ' ' + f.check + ' ' + f.path + " | " + f.before + " | " + f.now + '\n';
    return out;
}
// Exactly one finding of this check, on this level, with this text in it.
static bool only(const std::vector<Finding>& all, Level level, const std::string& check, const std::string& text = "") {
    size_t found = 0, other = 0;
    for (const Finding& f : all) {
        if (f.level == Level::unknown || f.check == "size" || (f.level == Level::note && level != Level::note)) continue;
        const bool fits = f.level == level && f.check == check && (f.path + '\n' + f.before + '\n' + f.now).find(text) != std::string::npos;
        ++(fits ? found : other);
    }
    if (found != 1 || other) std::cerr << "found:\n" << show(all);
    return found == 1 && !other;
}
static bool quiet(const std::vector<Finding>& all) {
    const bool good = std::none_of(all.begin(), all.end(), [](const Finding& f) { return f.level == Level::lost || f.level == Level::warning; });
    if (!good) std::cerr << "found:\n" << show(all);
    return good;
}
#define BOTH(a, b, test) CHECK(int{test(debs(a, b))} + test(rpms(a, b)) == 2)
#define ONLY(a, b, ...) CHECK(int{only(debs(a, b), __VA_ARGS__)} + only(rpms(a, b), __VA_ARGS__) == 2)

static void reading() {
    PackageOptions o = served();
    o.version = "2:1.4.0-1", o.is_signed = true;
    o.needs = {"libc6 (>= 2.34)", "libssl3"}, o.replaces = {"old-tool"}, o.config = {"etc/tool.conf"};
    o.files.push_back({"etc/tool.conf", {'a'}});
    o.files.push_back({"usr/bin/t", {}, 0777, "tool"});
    o.files.push_back({"usr/bin/root", {'b'}, 04755});
    o.files.push_back({".hidden/x", {'c'}});
    o.scripts = {{"postinst", "true"}, {"prerm", "false"}};
    PackageOptions r = for_rpm(o);
    r.rights = {{"usr/bin/tool", "cap_net_raw=ep"}};
    for (const bool rpm : {false, true}) {
        const Data file = rpm ? make_rpm(r) : make_deb(o);
        CHECK(linux_package(Bytes(file)));
        const auto opened = open_linux_package(Bytes(file));
        const PackageInfo& p = *opened->package();
        CHECK(p.rpm == rpm && p.is_signed && p.name == "tool" && p.version == "2:1.4.0-1");
        CHECK(p.needs == (std::vector<std::string>{"libc6 (>= 2.34)", "libssl3"}));
        CHECK(p.replaces.contains("old-tool"));
        CHECK(p.config == std::set<std::string>{"etc/tool.conf"});
        CHECK(p.scripts.size() == 2 && p.scripts.at(rpm ? "%post" : "postinst") == "true" && p.scripts.at(rpm ? "%preun" : "prerm") == "false");
        CHECK(p.rights.size() == (rpm ? 1 : 0));
        const auto& e = opened->entries();
        CHECK(e.size() == 6);
        CHECK(e[0].path == "usr/bin/tool" && e[0].executable && !e[0].raised && opened->read(0, UINT64_MAX) == elf("GLIBC_2.17"));
        CHECK(e[2].path == "etc/tool.conf" && !e[2].executable && opened->read(2, UINT64_MAX) == Data{'a'});
        CHECK(e[3].link == "tool" && e[4].raised && e[5].path == ".hidden/x");
        CHECK(opened->read(0, 4).size() == 4);
    }
    // Hard links in an .rpm: only the last one has the content.
    PackageOptions two = tool();
    const Data content = make_cpio({{"./a", {}, 0100755, 7, 2}, {"./b", {'x', 'y'}, 0100755, 7, 2}, {"./c", {}, 0100644, 8, 2}, {"./d", {}, 0040755, 9, 2}});
    const Data file = make_rpm(two, content);
    const auto linked = open_linux_package(Bytes(file));
    CHECK(linked->entries().size() == 3 && linked->read(0, UINT64_MAX) == linked->read(1, UINT64_MAX) && linked->entries()[0].size == 2 && linked->entries()[2].size == 0);
    CHECK(linked->entries()[1].same == 0);
    // The short form of rpm 6 holds the same.
    r.files.push_back({"usr/bin/one", {'x', 'y'}, 0755, "", 7}), r.files.push_back({"usr/bin/two", {'x', 'y'}, 0755, "", 7});
    const Data brief = make_brief_rpm(r);
    const auto now = open_linux_package(Bytes(brief));
    CHECK(now->entries().size() == 8 && now->entries()[7].same == 6);
    for (size_t i = 0; i < 6; ++i) {
        const Data whole = make_rpm(r);
        const auto then = open_linux_package(Bytes(whole));
        const Entry &x = now->entries()[i], &y = then->entries()[i];
        CHECK(x.path == y.path && x.size == y.size && x.link == y.link && x.executable == y.executable && x.raised == y.raised && now->read(i, UINT64_MAX) == then->read(i, UINT64_MAX));
    }
    CHECK(now->read(6, UINT64_MAX) == now->read(7, UINT64_MAX) && now->read(6, UINT64_MAX) == bytes_of("xy"));
}

// A package that only asks for others.
static void without_files() {
    const auto pack = [](const Data& data, const std::string& name) {
        return make_ar({{"debian-binary", bytes_of("2.0\n")}, {"control.tar", make_tar({{"control", bytes_of("Package: a\nVersion: 1\nDepends: b\n")}})}, {name, data}});
    };
    for (const Data& data : {Data(1024), Data(), make_tar({{"./", {}, '5'}})}) {
        const Data plain = pack(data, "data.tar"), packed = pack(make_gz(data), "data.tar.gz");
        CHECK(open_linux_package(Bytes(plain))->entries().empty() && open_linux_package(Bytes(packed))->entries().empty());
        CHECK(quiet(run(plain, packed)));
    }
}

static void refused() {
    const auto open = [](const Data& d) { return open_linux_package(Bytes(d)); };
    const PackageOptions o = tool();
    const Data deb = make_deb(o), rpm = make_rpm(o);
    CHECK(!linux_package(Bytes(bytes_of("!<arch>\nother.o/       "))));
    DAMAGED("ends too early", open(Data(deb.begin(), deb.end() - 3)));
    DAMAGED("has no data.tar", open(make_ar({{"debian-binary", bytes_of("2.0\n")}, {"control.tar", make_tar({{"control", bytes_of("Package: a\n")}})}})));
    DAMAGED("has no control.tar", open(make_ar({{"debian-binary", bytes_of("2.0\n")}})));
    DAMAGED("not a .deb file of version 2", open(make_ar({{"debian-binary", bytes_of("3.0\n")}})));
    DAMAGED("no name in its control file", open(make_ar({{"debian-binary", bytes_of("2.0\n")}, {"control.tar", make_tar({{"control", bytes_of("Version: 1\n")}})}, {"data.tar", make_tar({})}})));
    Data bad = deb;
    bad[8 + 58] = 'x';
    DAMAGED("unreadable ar header", open(bad));
    bad = deb, bad[8 + 48] = 'x';
    DAMAGED("impossible number in the ar header", open(bad));
    DAMAGED("lzma", open(make_ar({{"debian-binary", bytes_of("2.0\n")}, {"control.tar", make_tar({{"control", bytes_of("Package: a\n")}})}, {"data.tar.lzma", {0x5d, 0, 0, 0, 1}}})));

    DAMAGED("ends too early", open(Data(rpm.begin(), rpm.begin() + 96)));
    bad = rpm, bad[96] = 0;
    DAMAGED("has no rpm header", open(bad));
    bad = rpm, bad[96 + 8] = 1;
    DAMAGED("far too long", open(bad));
    bad = rpm, bad[96 + 16 + 12] = 1;
    DAMAGED("4 million values", open(bad));
    DAMAGED("format drpm", open(make_rpm(o, make_cpio({}), "drpm")));
    DAMAGED("unreadable list of files", open(make_rpm(o, bytes_of("070707 and more than that"))));
    DAMAGED("ends too early", open(make_rpm(o, bytes_of("07070X00000000"))));
    DAMAGED("impossible number in the .rpm", open(make_rpm(o, bytes_of("07070X00000001"))));
    Data cpio = make_cpio({{"./a", {'x'}}});
    DAMAGED("ends too early", open(make_rpm(o, Data(cpio.begin(), cpio.begin() + 112))));
    cpio[6 + 8] = 'g';
    DAMAGED("impossible number in the .rpm", open(make_rpm(o, cpio)));
    DAMAGED("link without a target", open(make_rpm(o, make_cpio({{"./a", {}, 0120777}}))));
    PackageOptions greedy = o;
    for (int i = 0; i < 20'001; ++i) greedy.needs.push_back("p" + std::to_string(i));
    DAMAGED("more than 20000", open(make_deb(greedy)));
    DAMAGED("more than 20000", open(make_rpm(greedy)));
    PackageOptions none = o;
    none.name.clear();
    DAMAGED("no name in its header", open(make_rpm(none)));
}

static void versions() {
    const auto check = [](int (*compare)(const std::string&, const std::string&), std::initializer_list<const char*> rising) {
        for (auto a = rising.begin(); a != rising.end(); ++a)
            for (auto b = rising.begin(); b != rising.end(); ++b)
                if (const int c = compare(*a, *b); (c > 0) - (c < 0) != (a > b) - (a < b)) std::cerr << *a << " and " << *b << '\n', ++failures;
    };
    check(compare_deb_versions, {"1.0~rc1-1", "1.0-1", "1.0-1ubuntu1", "1.0-2", "1.0-10", "1.0a-1", "1.0+b1-1", "1.0.1-1", "1.10-1", "1:0.1-1"});
    check(compare_rpm_versions, {"1.0~rc1-1", "1.0-1", "1.0-1.fc41", "1.0-2", "1.0-10", "1.0^git1-1", "1.0a-1", "1.0.1-1", "1.10-1", "1:0.1-1"});
    CHECK(compare_rpm_versions("1.0-1", "1_0-1") == 0 && compare_deb_versions("1.0-1", "1.00-01") == 0 && compare_deb_versions("1.0", "1.0-0") == 0);

    PackageOptions a = tool(), b = tool();
    b.version = "1.3.9-1";
    ONLY(a, b, Level::lost, "version", "is lower for");
    b.version = "2024.1-1", a.version = "1:1.4.0-1";
    ONLY(a, b, Level::lost, "version", "is lower for");
    Options o;
    o.old_version = "1.4.0", o.new_version = "1.5.0";
    b.version = a.version;
    CHECK(only(debs(a, b, o), Level::lost, "version", "the same"));
    BOTH(a, b, quiet);
    PackageOptions apart = a;  // a package that does not follow the number of the release
    apart.version = "2.0-1";
    CHECK(quiet(debs(apart, apart, o)));
    // A repair of an older line, after a newer release.
    PackageOptions older = a;
    older.version = "1:1.3.9-1", o.new_version = "1.3.9";
    CHECK(quiet(debs(a, older, o)));
    o.new_version = "1.5.0";
    CHECK(only(debs(a, older, o), Level::lost, "version", "is lower for"));
    o.old_version.clear();  // nothing says that these are two versions
    CHECK(quiet(debs(a, b, o)));

    b.name = "tool-ce", b.version = "1.5.0-1";
    ONLY(a, b, Level::warning, "name", "get no update");
    b.replaces = {a.name};
    BOTH(a, b, quiet);
    b = a, a.is_signed = true;
    CHECK(only(debs(a, b), Level::warning, "signature"));
    CHECK(only(rpms(a, b), Level::lost, "signature"));
}

static void services() {
    PackageOptions a = served(), b = tool();
    ONLY(a, b, Level::lost, "service", "still has tool");
    Options o;
    o.accepted = accept("service tool.service\n");
    CHECK(quiet(debs(a, b, o)));
    // A script that only speaks of the program or stops the service does not bring it back.
    b.scripts = {{"postinst", "chown -R root /usr/bin/tool\nif [ -f /etc/systemd/system/tool.service ]; then\nrm -f /etc/systemd/system/tool.service\nfi\n"}};
    ONLY(a, b, Level::lost, "service");
    for (const char* line : {"cat > /etc/systemd/system/tool.service <<EOF", "cp /usr/share/tool/tool.service /usr/lib/systemd/system", "/usr/bin/tool service install", "systemctl enable /usr/share/tool/tool.service"}) {
        b.scripts = {{"postinst", std::string(line) + '\n'}};
        ONLY(a, b, Level::warning, "service");
    }
    // The unit lies elsewhere and a script puts it in its place.
    PackageOptions kept = tool();
    kept.files.push_back({"usr/share/tool/tool.service", bytes_of(unit)});
    BOTH(a, (kept.scripts = {{"postinst", "cp -f /usr/share/tool/tool.service \\\n  /usr/lib/systemd/system/\n"}}, kept), quiet);
    b = kept, b.files.pop_back();
    ONLY(kept, b, Level::warning, "service");
    b.scripts = {{"postinst", "systemctl daemon-reload >/dev/null\n"}};
    CHECK(find(debs(kept, b), Level::lost, "service"));
    b = tool(), b.files[0].path = "usr/sbin/tool";
    ONLY(a, b, Level::lost, "service");
    // In /lib, which is a link to /usr/lib.
    b = tool(), b.files.push_back({"lib/systemd/system/tool.service", bytes_of(unit)});
    BOTH(a, b, quiet);
    // Another name for it.
    b = tool(), b.files.push_back({"usr/lib/systemd/system/toold.service", bytes_of(unit)});
    ONLY(a, b, Level::warning, "service", "toold.service starts the same program");
    b.files.back().data = bytes_of(unit + "Alias=tool.service\n");
    BOTH(a, b, quiet);
    // Together with its program.
    a.files.push_back({"usr/bin/other", elf("GLIBC_2.17"), 0755}), b = a;
    b.files.erase(b.files.begin(), b.files.begin() + 2);
    CHECK(find(debs(a, b), Level::warning, "service") && !find(debs(a, b), Level::lost, "service"));

    // A timer and the service that only it starts.
    const std::string once = "[Service]\nExecStart=/usr/bin/tool --once\n";
    a = served(once), b = a;
    a.files.push_back({"usr/lib/systemd/system/tool.timer", bytes_of("[Timer]\nOnCalendar=daily\n")});
    ONLY(a, b, Level::lost, "service", "nothing starts tool.service");
    b.files[1].data = bytes_of(unit);
    ONLY(a, b, Level::warning, "service");
    a.files.back().path = "usr/lib/systemd/system/tool.socket";
    ONLY(a, b, Level::warning, "service", "socket");

    a = tool(), b = tool();
    a.files.push_back({"etc/init.d/tool", bytes_of("#!/bin/sh\n"), 0755});
    ONLY(a, b, Level::lost, "service", "start script");
    b.files.push_back({"usr/lib/systemd/system/toold.service", bytes_of(unit)});
    BOTH(a, b, quiet);
}

static void configuration() {
    PackageOptions a = tool();
    a.files.push_back({"etc/tool.conf", {'a'}}), a.config = {"etc/tool.conf"};
    PackageOptions b = a;
    b.config.clear();
    CHECK(only(debs(a, b), Level::lost, "config", "replaces what the user changed"));
    CHECK(only(rpms(a, b), Level::warning, "config"));
    b.files.pop_back();
    ONLY(a, b, Level::warning, "config", "not in the new release");
    b.scripts = {{"postinst", "ucf /usr/share/tool/tool.conf /etc/tool.conf\n"}};
    BOTH(a, b, quiet);
    // With the name of a start script that is still there.
    a = tool(), a.files.push_back({"etc/init.d/tool", {'x'}, 0755}), b = a;
    a.files.push_back({"etc/default/tool", {'a'}}), a.config = {"etc/default/tool"};
    ONLY(a, b, Level::warning, "config", "not in the new release");
}

static void scripts() {
    const auto with = [](PackageOptions o, const std::string& text) {
        o.scripts = {{"postinst", "#!/bin/sh\n" + text}};
        return o;
    };
    // A user that the service needs.
    const PackageOptions as = served("[Service]\nExecStart=/usr/bin/tool\nUser=tool\n[Install]\nWantedBy=multi-user.target\n");
    ONLY(with(as, "useradd -r tool\n"), with(as, "true\n"), Level::lost, "script", "runs as tool");
    ONLY(with(served(), "useradd -r tool\n"), with(served(), "true\n"), Level::warning, "script", "makes a user");
    ONLY(with(as, "useradd -r tool\n"), with(as, "# useradd\necho useradd\n"), Level::lost, "script", "runs as tool");
    BOTH(with(as, "useradd -r tool\n"), with(as, "# see below \\\nuseradd -r tool\n"), quiet);  // a comment ends with its line
    BOTH(with(as, "useradd -r tool\n"), with(as, "useradd -r tool \\"), quiet);
    ONLY(with(as, "useradd -r tool\n"), with(as, "cat <<EOF\nuseradd tool\nEOF\n"), Level::lost, "script", "runs as tool");
    BOTH(with(as, "useradd -r tool\n"), with(as, "adduser --system tool\n"), quiet);
    PackageOptions sysusers = as;
    sysusers.files.push_back({"usr/lib/sysusers.d/tool.conf", bytes_of("u tool -\n")});
    BOTH(with(as, "useradd -r tool\n"), sysusers, quiet);

    // In a script of the package that the first one calls.
    PackageOptions calls = with(as, "/usr/share/tool/setup\n"), empty = calls;
    calls.files.push_back({"usr/share/tool/setup", bytes_of("#!/bin/sh\nuseradd -r \\\n  tool\n"), 0755});
    empty.files.push_back({"usr/share/tool/setup", bytes_of("#!/bin/sh\n"), 0755});
    BOTH(with(as, "useradd -r tool\n"), calls, quiet);
    ONLY(calls, empty, Level::lost, "script", "runs as tool");

    // Starting the service.
    const std::string start = "if true; then\n  systemctl enable --now tool.service || :\nfi\n";
    ONLY(with(served(), start), served(), Level::lost, "script", "systemctl enable --now tool.service");
    ONLY(with(served(), start), with(served(), "systemctl daemon-reload\nsystemctl is-enabled tool\n"), Level::warning, "script", "enables a service");
    for (const char* line : {"deb-systemd-helper enable tool.service", "/usr/lib/systemd/systemd-update-helper install-system-units tool.service", "service tool restart", "update-rc.d tool defaults"})
        BOTH(with(served(), start), with(served(), line), quiet);
    PackageOptions wants = served();
    wants.files.push_back({"usr/lib/systemd/system/multi-user.target.wants/tool.service", {}, 0777, "../tool.service"});
    BOTH(with(served(), start), wants, quiet);
    PackageOptions after = served();
    after.scripts = {{"postrm", start}};  // only when it is removed
    ONLY(with(served(), start), after, Level::lost, "script");

    ONLY(with(served(), start), with(served(), "echo x > /var/lib/systemd/deb-systemd-helper-enabled/tool.service.dsh-also\ntrue\n"), Level::warning, "script", "enables a service");
    BOTH(with(served(), start), with(served(), "deb-systemd-invoke $action tool.service\n"), quiet);
    // The program brings its own service, or the script restarts one of another package.
    ONLY(with(tool(), "/usr/bin/tool service install\n/usr/bin/tool service start\n"), tool(), Level::lost, "script", "/usr/bin/tool service start");
    ONLY(with(tool(), "systemctl restart other.service\n"), tool(), Level::warning, "script", "other.service");

    // Special rights.
    ONLY(with(tool(), "setcap cap_net_bind_service=+ep /usr/bin/tool\n"), with(tool(), "true\n"), Level::lost, "script", "setcap cap_net");
    ONLY(with(tool(), "chmod 4755 \"$DIR/tool\"\n"), tool(), Level::lost, "script", "special rights");
    ONLY(with(tool(), "chmod u+s \"$FILE\"\n"), tool(), Level::warning, "script", "special rights");
    PackageOptions own = tool();
    own.files[0].mode = 04755;
    BOTH(with(tool(), "chmod 4755 /usr/bin/tool\n"), own, quiet);
    PackageOptions helper = tool();
    helper.files.push_back({"opt/helper", {'x'}, 0755});
    CHECK(!find(debs(with(helper, "chmod 4755 /opt/helper\n"), tool()), Level::lost, "script"));  // gone together
    ONLY(with(tool(), "chmod 0755 /usr/bin/tool\n"), tool(), Level::warning, "script", "sets the owner");

    PackageOptions starter = tool();
    starter.files.push_back({"etc/init.d/toold", {'x'}, 0755}), starter.config = {"etc/init.d/toold"};
    ONLY(with(starter, "chmod +x \"/etc/init.d/toold\" >/dev/null\n"), with(tool(), "true\n"), Level::warning, "service", "start script");

    // Links.
    const std::string link = "ln -sf /usr/bin/tool /usr/bin/t\n";
    ONLY(with(tool(), link), tool(), Level::lost, "script", "makes a link");
    ONLY(with(tool(), link), with(tool(), "true\n"), Level::warning, "script", "makes a link");
    ONLY(with(tool(), "/bin/ln -sf ${A:-/usr}/bin/tool /usr/bin/t\n"), tool(), Level::warning, "script", "makes a link");
    ONLY(with(tool(), "[ -e /usr/bin/t ] || /bin/ln -s /usr/bin/tool /usr/bin/t > /dev/null 2>&1\n"), tool(), Level::warning, "script", "makes a link");
    ONLY(with(tool(), "ln -sf \"$A\" /usr/bin/t\n"), tool(), Level::warning, "script", "makes a link");
    ONLY(with(tool(), "update-alternatives --install /usr/bin/t t /usr/bin/tool 50\n"), tool(), Level::lost, "script", "makes a link");
    PackageOptions linked = tool();
    linked.files.push_back({"usr/bin/t", {}, 0777, "tool"});
    BOTH(with(tool(), link), linked, quiet);
    PackageOptions both = tool();
    both.files.push_back({"opt/app", {'x'}});
    BOTH(with(both, "ln -s /opt/gone /usr/bin/t\n"), both, quiet);
    // One long line must not take long, or all memory for calls.
    const std::string filler(3'000'000, 'x');
    (void)debs(with(tool(), "chmod " + filler + "\nservice " + filler + "\nsystemctl " + filler), tool());
}

static void needed() {
    const auto with = [](std::vector<std::string> needs, std::vector<std::string> libraries = {}, const std::string& glibc = "GLIBC_2.17") {
        PackageOptions o = tool();
        o.needs = std::move(needs);
        o.files[0].data = elf(glibc, true, "libc.so.6", std::move(libraries));
        return o;
    };
    // A newer C library.
    CHECK(only(debs(with({"libc6 (>= 2.17)"}), with({"libc6 (>= 2.38)"})), Level::lost, "depends", "libc6 (>= 2.38)"));
    CHECK(only(rpms(with({"glibc (>= 2.17)"}), with({"glibc (>= 2.38)"})), Level::lost, "depends", "2.38"));
    CHECK(quiet(debs(with({"libc6 (>= 2.17)"}, {}, "GLIBC_2.38"), with({"libc6 (>= 2.38)"}, {}, "GLIBC_2.38"))));  // it always was so
    CHECK(quiet(debs(with({"libc6 (<< 3)", "libc6 (>= 2.17)"}), with({"libc6 (<< 3)", "libc6 (>= 2.17)"}))));
    CHECK(quiet(debs(with({"libc6 (>= 2.17)", "libc6 (<< 3)"}), with({"libc6 (<< 3)", "libc6 (>= 2.17)"}))));
    CHECK(quiet(debs(with({"libgcc-s1 (>= 3.0)"}), with({"libgcc-s1 (>= 4.2)"}))));
    CHECK(only(debs(with({"libstdc++6 (>= 9)"}), with({"libstdc++6 (>= 13.1)"})), Level::lost, "depends", "libstdc++6"));
    Options o;
    o.accepted = accept("depends libc6\n");
    CHECK(quiet(debs(with({"libc6 (>= 2.17)"}), with({"libc6 (>= 2.38)"}), o)));

    // Old ones, and a libstdc++ that comes with the glibc that was needed before.
    CHECK(only(debs(with({"libc6 (>= 2.14)"}, {}, "GLIBC_2.14"), with({"libc6 (>= 2.17)"}, {}, "GLIBC_2.14")), Level::warning, "depends", "refuse"));
    CHECK(only(debs(with({"libc6 (>= 2.14)"}, {}, "GLIBC_2.14"), with({"libc6 (>= 2.18)"}, {}, "GLIBC_2.14")), Level::lost, "depends", "refuse"));
    CHECK(quiet(debs(with({"libc6 (>= 2.2.5)"}, {}, "GLIBC_2.2.5"), with({"libc6 (>= 2.4)"}, {}, "GLIBC_2.2.5"))));
    CHECK(quiet(debs(with({"libc6 (>= 2.34)", "libstdc++6 (>= 9)"}), with({"libc6 (>= 2.34)", "libstdc++6 (>= 11)"}))));
    CHECK(only(debs(with({"libc6 (>= 2.34)", "libstdc++6 (>= 9)"}), with({"libc6 (>= 2.34)", "libstdc++6 (>= 12)"})), Level::lost, "depends", "libstdc++6"));
    CHECK(quiet(debs(with({"libstdc++6 (>= 9)"}, {}, "GLIBC_2.31"), with({"libstdc++6 (>= 10.2)"}, {}, "GLIBC_2.31"))));
    // Without the spaces.
    CHECK(only(debs(with({"libc6 (>=2.17)"}), with({"libc6(>=2.38)"})), Level::lost, "depends", "libc6 (>= 2.38)"));

    // Packages for one system may need what it has.
    for (const auto& [version, highest, beyond] : {std::tuple{"1.4.0-1~noble", "2.39", "2.40"}, {"1.4.0-1+ubuntu24.04.1", "2.39", "2.40"}, {"1.4-1.el9", "2.34", "2.35"}, {"1.4-1.el9_4", "2.34", "2.35"},
                                                   {"1.4-1.pgdg12+1", "2.36", "2.37"}, {"1.4-1~deb12u1", "2.36", "2.37"}, {"1.4-1", "2.17", "2.18"}, {"24.04-1", "2.17", "2.18"}, {"1.4-1.el90", "2.17", "2.18"}, {"1.4-noblesse", "2.17", "2.18"}}) {
        for (const bool rpm : {false, true}) {
            const std::string name = rpm ? "glibc" : "libc6";
            PackageOptions a = with({name + " (>= 2.17)"}), b = with({name + " (>= " + highest + ")"}, {}, std::string("GLIBC_") + highest), c = with({name + " (>= " + beyond + ")"}, {}, std::string("GLIBC_") + beyond);
            a.version = b.version = c.version = version;
            const auto good = rpm ? rpms(a, b) : debs(a, b), bad = rpm ? rpms(a, c) : debs(a, c);
            CHECK(quiet(good));
            CHECK(find(bad, Level::lost, "depends") && find(bad, Level::lost, "glibc"));
            b.version = "1.5-1.el8";  // for another system than before
            if (highest != std::string("2.17")) CHECK(lost(rpm ? rpms(a, b) : debs(a, b)) >= 2);
        }
    }

    // Another number of a library.
    CHECK(only(debs(with({"libssl1.1 (>= 1.1.0)"}), with({"libssl3 (>= 3.0)"})), Level::warning, "depends", "only have the old one"));
    CHECK(only(debs(with({"libgtk-3-0 (>= 3)"}), with({"libgtk-3-0t64 (>= 3)"})), Level::warning, "depends", "libgtk-3-0t64"));
    CHECK(quiet(debs(with({"libgtk-3-0"}), with({"libgtk-3-0t64 | libgtk-3-0"}))));
    CHECK(quiet(debs(with({"libpcre3", "libpcre2-8-0"}), with({"libpcre2-8-0"}))));
    CHECK(only(rpms(with({"libssl.so.1.1()(64bit)"}), with({"libssl.so.3()(64bit)"})), Level::warning, "depends", "libssl.so.3"));
    CHECK(quiet(rpms(with({"libssl.so.3()(64bit)", "libssl.so.3(OPENSSL_3.0.0)(64bit)"}), with({"libssl.so.3()(64bit)"}))));

    CHECK(quiet(rpms(with({"libtool_part.so.1.4.0()(64bit)"}), with({"libtool_part.so.1.5.0()(64bit)"}))));  // the number of the package
    PackageOptions common = with({"tool-common"}), provides = with({"libown.so.1()(64bit)"});
    common.replaces = {"tool-common"}, provides.replaces = {"libown.so.1()(64bit)"};
    CHECK(only(debs(common, with({})), Level::warning, "depends", "tool-common"));
    CHECK(show(rpms(provides, with({}))).find("depends") == std::string::npos);  // the package has it itself
    PackageOptions el = with({"libicu.so.67()(64bit)"}), other = with({"libicu.so.74()(64bit)"});
    el.version = "1.4.0-1.el9", other.version = "1.5.0-1.el9";
    CHECK(only(rpms(el, other), Level::warning, "depends", "for Enterprise Linux 9"));
    CHECK(quiet(debs(with({"varnish-abi-ce1b315b0c35477c666e"}), with({"varnish-abi-590f84a4f475d2364d27"}))));
    CHECK(quiet(debs(with({"tool-r1.30.2"}), with({"tool-r1.30.3"}))));
    CHECK(only(debs(with({"tool-r1.30.2"}), with({"other-r1.30.3"})), Level::warning, "depends"));

    // Not asked for any more.
    const std::vector<std::string> loads{"libssl.so.3", "libz.so.1"};
    CHECK(lost(debs(with({"libc6 (>= 2.17)", "libssl3", "zlib1g"}, loads), with({}, loads))) == 3);
    CHECK(only(debs(with({"libc6 (>= 2.17)", "libssl3"}, loads), with({"libc6 (>= 2.17)"}, loads)), Level::lost, "depends", "still loads it"));
    CHECK(only(debs(with({"libssl3", "libcurl4"}, loads), with({"libcurl4"}, loads)), Level::warning, "depends", "libssl3"));
    CHECK(only(debs(with({"libc6 (>= 2.17)"}), with({})), Level::warning, "depends", "libc6"));  // every system has it
    CHECK(only(rpms(with({"libssl.so.3()(64bit)"}, loads), with({}, loads)), Level::lost, "depends", "still loads it"));
    CHECK(quiet(debs(with({"libssl3"}, loads), with({}))));  // nothing loads it
    CHECK(quiet(rpms(with({"/bin/sh"}), with({}))));  // every system has it
    CHECK(only(debs(with({"adduser"}), with({})), Level::warning, "depends", "adduser"));
    const std::vector<std::string> many{"liba.so.1", "libb.so.1", "libd.so.1", "libe.so.1", "libf.so.1", "libg.so.1"};
    CHECK(only(debs(with({"liba1", "libb1", "libd1", "libe1", "libf1", "libg1"}, many), with({}, many)), Level::lost, "depends", "liba1, libb1, libd1, libe1 and 2 more"));
    const auto more = debs(with({}), with({"curl", "wget (>= 1)"}));
    CHECK(quiet(more) && show(more).find("asks for wget (>= 1) now") != std::string::npos);
}

static void rights() {
    PackageOptions a = tool(), b = tool();
    a.files[0].mode = 04755;
    ONLY(a, b, Level::lost, "permission", "rights of its owner");
    b.scripts = {{"postinst", "chmod 4755 /usr/bin/tool\n"}};
    BOTH(a, b, quiet);
    b.scripts = {{"postinst", "chmod 4755 /usr/bin/other\n"}};
    ONLY(a, b, Level::lost, "permission");
    a = tool(), b = tool();
    a.rights = {{"usr/bin/tool", "cap_net_raw=ep"}};
    CHECK(only(rpms(a, b), Level::lost, "permission", "cap_net_raw=ep"));
    CHECK(quiet(rpms(b, a)));
}

static void other_files() {
    for (const char* path : {"usr/share/applications/tool.desktop", "etc/xdg/autostart/tool.desktop", "lib/udev/rules.d/60-tool.rules", "etc/dbus-1/system.d/tool.conf",
                             "usr/share/polkit-1/actions/tool.policy", "etc/cron.daily/tool", "usr/lib/tmpfiles.d/tool.conf", "etc/logrotate.d/tool"}) {
        PackageOptions a = tool();
        a.files.push_back({path, {'a'}});
        ONLY(a, tool(), Level::warning, "system-file", path);
        PackageOptions b = tool();
        b.files.push_back({std::string(path) + "x.desktop", {'a'}});
        BOTH(a, b, quiet);
    }
    PackageOptions a = tool(), b = tool();
    a.files.push_back({"etc/udev/rules.d/60-tool.rules", {'a'}}), b.files.push_back({"usr/lib/udev/rules.d/60-tool.rules", {'a'}});
    BOTH(a, b, quiet);
    a = tool(), a.files.push_back({"usr/share/tool/tool.desktop", {'a'}});
    BOTH(a, tool(), quiet);
}

// The files are compared like those of an archive.
static void files() {
    PackageOptions a = tool(), b = tool();
    b.files[0].data = elf("GLIBC_2.38");
    ONLY(a, b, Level::lost, "glibc", "2.38");
    b = tool(), b.files[0].mode = 0644;
    ONLY(a, b, Level::lost, "permission", "");
    BOTH(a, a, quiet);
    // One of each kind has nothing in common but the files.
    CHECK(quiet(run(make_deb(served()), make_rpm(served()))));
    // Tools for Python bring small programs for Windows, which nobody starts here.
    a = tool(), b = tool();
    PeOptions pe;
    pe.imports = {{"KERNEL32.dll", {"CreateFileW"}}};
    a.files.push_back({"opt/tool/cli-32.exe", make_pe(pe), 0755});
    pe.imports.push_back({"VCRUNTIME140.dll", {"memcpy"}});
    b.files.push_back({"opt/tool/cli-32.exe", make_pe(pe), 0755});
    ONLY(a, b, Level::warning, "library", "vcruntime140.dll");
}

int main(int count, char** words) {
    if (count == 2) {  // writes a package without files for cli.cmake
        PackageOptions o;
        const Data file = make_deb(o);
        std::ofstream(words[1], std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
        return 0;
    }
    for (const auto test : {reading, without_files, refused, versions, services, configuration, scripts, needed, rights, other_files, files}) test();
    return result();
}
