// SPDX-License-Identifier: GPL-3.0-or-later
// What a .deb or .rpm lost apart from its files. Nothing here runs a script of a package, it only looks for words in them.
#include "linux_rules.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <regex>

namespace rsb {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
std::string base_name(const std::string& path) { return path.substr(path.rfind('/') + 1); }

// /lib is a link to /usr/lib on every current system.
std::string place(const std::string& path) {
    const std::string p = path.substr(std::min(path.find_first_not_of('/'), path.size()));
    for (const char* top : {"lib/", "lib64/", "bin/", "sbin/"})
        if (p.starts_with(top)) return "usr/" + p;
    return p;
}

int sign(int64_t v) { return v < 0 ? -1 : v > 0; }

int compare_numbers(std::string a, std::string b) {
    a.erase(0, std::min(a.find_first_not_of('0'), a.size())), b.erase(0, std::min(b.find_first_not_of('0'), b.size()));
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return sign(a.compare(b));
}

std::string take_digits(const std::string& s, size_t& at) {
    const size_t from = at;
    while (at < s.size() && digit(s[at])) ++at;
    return s.substr(from, at - from);
}

int deb_part(const std::string& a, const std::string& b) {
    const auto order = [](const std::string& s, size_t at) {
        if (at >= s.size() || digit(s[at])) return 0;
        return s[at] == '~' ? -1 : letter(s[at]) ? static_cast<int>(s[at]) : static_cast<int>(static_cast<unsigned char>(s[at])) + 256;
    };
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        while ((i < a.size() && !digit(a[i])) || (j < b.size() && !digit(b[j]))) {
            if (const int x = order(a, i), y = order(b, j); x != y) return x < y ? -1 : 1;
            i += i < a.size(), j += j < b.size();
        }
        if (const int c = compare_numbers(take_digits(a, i), take_digits(b, j))) return c;
    }
    return 0;
}

int rpm_part(const std::string& a, const std::string& b) {
    const auto alnum = [](char c) { return digit(c) || letter(c); };
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        while (i < a.size() && !alnum(a[i]) && a[i] != '~' && a[i] != '^') ++i;
        while (j < b.size() && !alnum(b[j]) && b[j] != '~' && b[j] != '^') ++j;
        const char x = i < a.size() ? a[i] : '\0', y = j < b.size() ? b[j] : '\0';
        if (x == '~' || y == '~') {
            if (x != y) return x == '~' ? -1 : 1;
            ++i, ++j;
            continue;
        }
        if (x == '^' || y == '^') {
            if (!x || !y) return x ? 1 : -1;
            if (x != y) return x == '^' ? -1 : 1;
            ++i, ++j;
            continue;
        }
        if (!x || !y) break;
        const auto take = [&](const std::string& s, size_t& at, bool numbers) {
            const size_t from = at;
            while (at < s.size() && (numbers ? digit(s[at]) : letter(s[at]))) ++at;
            return s.substr(from, at - from);
        };
        if (digit(x)) {
            const std::string p = take(a, i, true), q = take(b, j, true);
            if (q.empty()) return 1;
            if (const int c = compare_numbers(p, q)) return c;
        } else {
            const std::string p = take(a, i, false), q = take(b, j, false);
            if (q.empty()) return -1;
            if (const int c = sign(p.compare(q))) return c;
        }
    }
    return i >= a.size() && j >= b.size() ? 0 : i >= a.size() ? -1 : 1;
}

template <class Part>
int compare_versions(const std::string& a, const std::string& b, Part part) {
    const auto pieces = [](const std::string& s) {
        const size_t colon = s.find(':'), start = colon == std::string::npos ? 0 : colon + 1, dash = s.rfind('-');
        const bool revision = dash != std::string::npos && dash >= start;
        return std::array<std::string, 3>{colon == std::string::npos ? "0" : s.substr(0, colon), s.substr(start, revision ? dash - start : std::string::npos), revision ? s.substr(dash + 1) : ""};
    };
    const auto x = pieces(a), y = pieces(b);
    if (const int c = compare_numbers(x[0], y[0])) return c;
    if (const int c = part(x[1], y[1])) return c;
    return part(x[2], y[2]);
}

struct Unit {
    std::string path, program;  // the first program it starts
    std::string text;
};

struct Side {
    const Release& release;
    const PackageInfo& info;
    std::map<std::string, size_t> files;                // by place()
    std::map<std::string, Unit> units, starters;         // of systemd, and scripts in init.d, by name
    std::string install;                                 // the scripts that run while installing, without comments
    std::string scripts;                                 // all of them

    explicit Side(const Release& r) : release(r), info(*r.package()) {
        for (size_t i = 0; i < r.entries().size(); ++i) {
            const std::string p = place(r.entries()[i].path);
            files.emplace(p, i);
            static const std::regex unit("(usr/lib|etc)/systemd/(system|user)/[^/]+\\.(service|socket|timer|path|target|mount|slice)"), init("etc/(rc\\.d/)?init\\.d/[^/]+");
            const bool of_systemd = std::regex_match(p, unit);
            if (!of_systemd && !std::regex_match(p, init)) continue;
            Unit u{r.entries()[i].path, "", ""};
            if (r.entries()[i].link.empty()) try {
                    const auto raw = r.read(i, 1 << 20);
                    u.text.assign(raw.begin(), raw.end());
                } catch (const Damaged&) {  // the comparison of the files says so
                }
            if (of_systemd) u.program = started(u.text);
            (of_systemd ? units : starters).emplace(base_name(p), std::move(u));
        }
        for (const auto& [name, text] : info.scripts) {
            const std::string plain = without_comments(text);
            scripts += plain;
            if (name == "preinst" || name == "postinst" || name == "%pre" || name == "%post" || name == "%pretrans" || name == "%posttrans") install += plain;
        }
    }

    static std::string without_comments(const std::string& text) {
        std::string out;
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find('\n', at), text.size()), from = text.find_first_not_of(" \t", at);
            if (from < end && text[from] != '#' && text.compare(from, 5, "echo ") != 0) out.append(text, at, end - at).push_back('\n');
            at = end + 1;
        }
        return out;
    }

    // "ExecStart=-/usr/bin/tool --serve" -> "usr/bin/tool"
    static std::string started(const std::string& unit) {
        size_t at = unit.starts_with("ExecStart=") ? 0 : unit.find("\nExecStart=");
        while (at != std::string::npos) {
            at = unit.find('=', at) + 1;
            at = unit.find_first_not_of(" \t-@:+!\"'", at);
            if (at == std::string::npos) return "";
            if (unit[at] == '/') return place(unit.substr(at, unit.find_first_of(" \t\r\n\"'\\", at) - at));
            at = unit.find("\nExecStart=", at - 1);
        }
        return "";
    }

    bool has(const std::string& p) const { return files.contains(p); }
    bool folder(const std::string& start) const {
        const auto it = files.lower_bound(start);
        return it != files.end() && it->first.starts_with(start);
    }
    bool program(const std::string& name) const {
        return std::any_of(files.begin(), files.end(), [&](const auto& f) { return release.entries()[f.second].executable && base_name(f.first) == name; });
    }
};

struct Action {
    const char* what;
    const char* words;
};
const Action user{"makes a user or group", "\\b(useradd|adduser|groupadd|addgroup|systemd-sysusers)\\b"};
const Action service{"starts or enables a service", "systemctl[^\\n]*\\b(enable|reenable|preset|start|restart|try-restart|reload-or-restart|condrestart)\\b|deb-systemd-helper|deb-systemd-invoke|update-rc\\.d|invoke-rc\\.d|\\bchkconfig\\b|\\bservice [^\\n]*start\\b"};
const Action raise{"gives a program special rights", "\\bsetcap\\b|\\bchmod [^\\n]*([ 0][246][0-7]{3}\\b|[ug]\\+s)"};
const Action owner{"sets the owner or the rights of files", "\\b(chown|chmod|chgrp)\\b"};
const Action link{"makes a link", "\\bln -|\\bupdate-alternatives\\b|\\balternatives --"};

// A name such as "libssl1.1" is the library and its number: "libssl", "1.1". "libgtk-3-0t64" has the number "3-0t64".
std::pair<std::string, std::string> library_number(const std::string& name, bool rpm) {
    static const std::regex deb("(lib[a-z0-9+._-]*?[a-z+])-?([0-9][0-9.-]*[a-z]?(?:t64)?)"), soname("(lib[^()]*?\\.so)\\.([0-9][0-9.]*)\\(\\)(\\(64bit\\))?");
    std::smatch m;
    if (!std::regex_match(name, m, rpm ? soname : deb)) return {};
    return {m[1].str() + (rpm ? m[3].str() : ""), m[2].str()};
}

// The names that Debian gives the package with a library: "libssl.so.3" -> "libssl3", "libgtk-3.so.0" -> "libgtk-3-0".
bool holds(const std::string& package, const std::string& library) {
    std::string name = library;
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c == '_' ? '-' : c; });
    const size_t so = name.find(".so.");
    if (so == std::string::npos) return false;
    const std::string start = name.substr(0, so), number = name.substr(so + 4);
    const std::string full = start + (digit(start.empty() ? ' ' : start.back()) ? "-" : "") + number;
    return package == full || package == full + "t64" || package == start + '-' + number;
}

struct Need {
    std::string text;
    std::vector<std::pair<std::string, std::string>> names;  // with the lowest version, if there is one
};

std::vector<Need> read_needs(const PackageInfo& info) {
    std::vector<Need> out;
    for (const std::string& text : info.needs) {
        Need n{text, {}};
        for (size_t at = 0; at <= text.size();) {
            size_t end = info.rpm ? text.size() : std::min(text.find('|', at), text.size());
            std::string one = text.substr(at, end - at);
            at = end + 1;
            one.erase(0, std::min(one.find_first_not_of(' '), one.size()));
            const size_t space = one.find(' ');
            std::string name = one.substr(0, space), version;
            if (const size_t from = one.find(">= ", space == std::string::npos ? one.size() : space); from != std::string::npos) version = one.substr(from + 3, one.find(')', from) - from - 3);
            if (!info.rpm) name = name.substr(0, name.find(':'));
            if (!name.empty()) n.names.emplace_back(name, version);
        }
        if (!n.names.empty()) out.push_back(std::move(n));
    }
    return out;
}

class Rules {
public:
    Rules(const Release& a, const Release& b, const std::set<std::string>& loaded, bool numbers_differ) : a_(a), b_(b), loaded_(loaded), differ_(numbers_differ) {}

    std::vector<SystemLoss> run() {
        identity();
        units();
        config();
        scripts();
        needs();
        rights();
        other_files();
        return std::move(out_);
    }

private:
    using Kind = SystemLoss::Kind;
    void say(Kind kind, const std::string& check, const std::string& path, const std::string& accept, const std::string& before, const std::string& now) {
        out_.push_back({kind, check, path, accept, before, now});
    }
    const std::string file_ = "(package)";

    void identity() {
        const PackageInfo &a = a_.info, &b = b_.info;
        if (a.is_signed && !b.is_signed) say(Kind::lost, "signature", file_, file_, "signed", "none");
        if (a.name != b.name) {
            const bool follows = b.replaces.contains(a.name);
            say(follows ? Kind::note : Kind::warning, "name", file_, b.name, a.name, b.name + (follows ? ", which takes the place of the old one" : ". Systems with the old name get no update"));
            return;
        }
        const int order = a.rpm ? compare_rpm_versions(b.version, a.version) : compare_deb_versions(b.version, a.version);
        if (order < 0)
            say(Kind::lost, "version", file_, file_, a.version, b.version + (a.rpm ? " is lower for rpm" : " is lower for dpkg") + ", so systems do not update to it");
        else if (order == 0 && differ_)
            say(Kind::lost, "version", file_, file_, a.version, "the same, so systems do not update to it");
    }

    void units() {
        for (const auto& [name, u] : a_.units) {
            if (b_.units.contains(name)) continue;
            const std::string kind = name.substr(name.rfind('.') + 1);
            const std::string sibling = name.substr(0, name.rfind('.')) + ".service";
            if (kind != "service") {
                const bool left = kind == "timer" && b_.units.contains(sibling);
                say(left ? Kind::lost : Kind::warning, "service", u.path, name, kind, left ? "not in the new release, so nothing starts " + sibling + " any more" : "not in the new release");
                continue;
            }
            const auto other = std::find_if(b_.units.begin(), b_.units.end(), [&](const auto& n) { return !u.program.empty() && n.second.program == u.program && !a_.units.contains(n.first); });
            const bool known = b_.scripts.find(name) != std::string::npos || b_.scripts.find(name.substr(0, name.size() - 8)) != std::string::npos;
            if (other != b_.units.end()) {
                const bool alias = other->second.text.find("Alias=" + name) != std::string::npos;
                say(alias || known ? Kind::note : Kind::warning, "service", u.path, name, "service", "not in the new release. " + other->first + " starts the same program");
            } else if (!u.program.empty() && a_.has(u.program) && (b_.has(u.program) || b_.program(base_name(u.program)))) {
                say(known ? Kind::warning : Kind::lost, "service", u.path, name, "starts " + base_name(u.program), "not in the new release, which still has " + base_name(u.program));
            } else {
                say(Kind::warning, "service", u.path, name, "service", "not in the new release");
            }
        }
        for (const auto& [name, u] : a_.starters) {
            if (b_.starters.contains(name)) continue;
            if (b_.units.contains(name + ".service")) {
                say(Kind::note, "service", u.path, name, "start script", "not in the new release, which has " + name + ".service");
                continue;
            }
            const bool still = b_.program(name) && a_.program(name) && !a_.units.contains(name + ".service");
            say(still ? Kind::lost : Kind::warning, "service", u.path, name, "start script", still ? "not in the new release, which still has " + name : "not in the new release");
        }
    }

    void config() {
        for (const std::string& path : a_.info.config) {
            if (b_.info.config.contains(path)) continue;
            const auto it = b_.files.find(place(path));
            if (it == b_.files.end()) {
                if (b_.scripts.find(base_name(path)) == std::string::npos) say(Kind::warning, "config", path, path, "configuration file", "not in the new release");
            } else if (!a_.info.rpm && b_.release.entries()[it->second].link.empty()) {
                say(Kind::lost, "config", path, path, "configuration file", "no longer marked as one, so an update replaces what the user changed");
            } else if (a_.info.rpm) {
                say(Kind::warning, "config", path, path, "configuration file", "no longer marked as one");
            }
        }
    }

    bool does(const std::string& script, const Action& action) const { return std::regex_search(script, std::regex(action.words)); }

    void scripts() {
        if (a_.install.empty()) return;
        const auto line = [&](const Action& action) {  // the first one that shows it
            std::smatch m;
            std::regex_search(a_.install, m, std::regex(action.words));
            const size_t at = static_cast<size_t>(m.position(0)), from = a_.install.rfind('\n', at) + 1;
            std::string text = a_.install.substr(from, a_.install.find('\n', at) - from);
            text.erase(0, std::min(text.find_first_not_of(" \t"), text.size()));
            return text.size() > 100 ? text.substr(0, 100) + "..." : text;
        };
        for (const Action* action : {&user, &service, &raise, &owner, &link}) {
            if (!does(a_.install, *action) || does(b_.install, *action)) continue;
            Kind kind = Kind::warning;
            std::string now = b_.install.empty() ? "the new package has no such script" : "no script of the new package does that";
            if (action == &user) {
                if (b_.folder("usr/lib/sysusers.d/")) continue;
                static const std::regex as("\\nUser=([^\\s%]+)");
                for (const auto& [name, u] : b_.units) {
                    std::smatch m;
                    if (!std::regex_search(u.text, m, as) || m[1] == "root" || m[1] == "nobody" || u.text.find("DynamicUser=yes") != std::string::npos || u.text.find("DynamicUser=true") != std::string::npos) continue;
                    if (a_.install.find(m[1].str()) == std::string::npos) continue;
                    kind = Kind::lost, now += ", and " + name + " runs as " + m[1].str();
                    break;
                }
            } else if (action == &service) {
                if (b_.units.empty() && b_.starters.empty()) continue;  // said above
                if (b_.install.empty()) kind = Kind::lost;
            } else if (action == &raise) {
                kind = Kind::lost;
                if (!b_.info.rights.empty() || std::any_of(b_.release.entries().begin(), b_.release.entries().end(), [](const Entry& e) { return e.raised; })) continue;
            } else if (action == &owner) {
                if (does(a_.install, raise) || b_.folder("usr/lib/tmpfiles.d/")) continue;
            } else if (b_.install.empty()) {
                kind = Kind::lost;
            }
            say(kind, "script", std::string("(") + action->what + ")", action->what, line(*action), now);
        }
    }

    void needs() {
        const std::vector<Need> before = read_needs(a_.info), now = read_needs(b_.info);
        const bool rpm = a_.info.rpm;
        std::map<std::string, std::string> have;  // name -> version
        for (const Need& n : now)
            for (const auto& [name, version] : n.names) have.emplace(name, version);
        const auto compare_them = [&](const std::string& x, const std::string& y) { return rpm ? compare_rpm_versions(x, y) : compare_deb_versions(x, y); };
        std::set<std::string> followers;
        const bool any_library = std::any_of(now.begin(), now.end(), [&](const Need& n) { return std::any_of(n.names.begin(), n.names.end(), [&](const auto& x) { return !library_number(x.first, rpm).first.empty() && !c_library(x.first); }); });
        for (const Need& n : before) {
            const auto kept = std::find_if(n.names.begin(), n.names.end(), [&](const auto& x) { return have.contains(x.first); });
            if (kept != n.names.end()) {
                const std::string& newer = have.at(kept->first);
                if (c_library(kept->first) && !newer.empty() && (kept->second.empty() || compare_them(newer, kept->second) > 0))
                    say(Kind::lost, "depends", file_, kept->first + ' ' + newer, n.text, kept->first + " (>= " + newer + "). Systems with an older one refuse the package");
                continue;
            }
            const std::string& name = n.names[0].first;
            if (rpm && (name.find("(GLIBC") != std::string::npos || name.find("CXX") != std::string::npos || name.find("(GCC") != std::string::npos || name.starts_with("rtld("))) continue;
            // The same library with another number.
            const auto [stem, number] = library_number(name, rpm);
            const auto next = std::find_if(now.begin(), now.end(), [&](const Need& m) { return !stem.empty() && std::all_of(m.names.begin(), m.names.end(), [&](const auto& x) { return library_number(x.first, rpm).first == stem; }); });
            if (next != now.end()) {
                followers.insert(next->text);
                say(Kind::lost, "depends", file_, name, n.text, next->text + ". Systems that only have the old one refuse the package");
                continue;
            }
            const bool used = std::any_of(loaded_.begin(), loaded_.end(), [&](const std::string& library) { return rpm ? name.starts_with(library + "(") : holds(name, library); });
            if (used && !any_library)
                say(Kind::lost, "depends", file_, name, n.text, "not asked for any more, but a program in the package still loads it");
            else if (rpm && name.find(".so") != std::string::npos)
                say(Kind::note, "depends", file_, name, n.text, "not asked for any more");
            else
                say(stem.empty() || used ? Kind::warning : Kind::note, "depends", file_, name, n.text, used ? "not asked for any more, but a program in the package still loads it" : "not asked for any more");
        }
        for (const Need& n : now) {
            if (followers.contains(n.text) || (rpm && n.text.find('(') != std::string::npos && n.text.find(" (") != n.text.find('('))) continue;
            if (std::none_of(n.names.begin(), n.names.end(), [&](const auto& x) { return std::any_of(before.begin(), before.end(), [&](const Need& m) { return std::any_of(m.names.begin(), m.names.end(), [&](const auto& y) { return y.first == x.first; }); }); }))
                say(Kind::note, "depends", file_, n.names[0].first, "", "asks for " + n.text + " now");
        }
    }
    static bool c_library(const std::string& name) { return name == "libc6" || name == "libstdc++6" || name == "libgcc-s1" || name == "glibc" || name == "libstdc++"; }

    void rights() {
        for (const auto& [path, i] : a_.files) {
            const Entry& e = a_.release.entries()[i];
            const auto it = b_.files.find(path);
            if (it == b_.files.end()) continue;
            const auto had = a_.info.rights.find(e.path), has = b_.info.rights.find(e.path);
            const bool caps = had != a_.info.rights.end() && has == b_.info.rights.end();
            if (!caps && (!e.raised || b_.release.entries()[it->second].raised)) continue;
            // The script can do it, as for the sandbox of Electron.
            if (b_.install.find(base_name(path)) != std::string::npos && does(b_.install, raise)) continue;
            if (!b_.release.entries()[it->second].link.empty()) continue;
            say(Kind::lost, "permission", e.path, e.path, caps ? "has the rights " + had->second : "runs with the rights of its owner or group", "an ordinary file");
        }
    }

    void other_files() {
        static const std::pair<std::regex, const char*> kinds[] = {
            {std::regex("usr/share/applications/[^/]+\\.desktop"), "menu entry"}, {std::regex("etc/xdg/autostart/[^/]+\\.desktop"), "started with the desktop"},
            {std::regex("(usr/lib|etc)/udev/rules\\.d/[^/]+"), "rule for udev"}, {std::regex("(usr/share|etc)/dbus-1/[^/]+/[^/]+"), "file for D-Bus"},
            {std::regex("(usr/share|etc)/polkit-1/[^/]+/[^/]+"), "file for polkit"}, {std::regex("etc/cron\\.[a-z]+/[^/]+"), "job for cron"},
            {std::regex("(usr/lib|etc)/(tmpfiles|sysusers)\\.d/[^/]+"), "file for systemd"}, {std::regex("etc/(apparmor|logrotate)\\.d/[^/]+"), "file for the system"}};
        for (const auto& [path, i] : a_.files) {
            if (b_.has(path)) continue;
            for (const auto& [form, what] : kinds) {
                if (!std::regex_match(path, form)) continue;
                // In the other folder for the same kind, /etc or /usr.
                const bool moved = std::any_of(b_.files.begin(), b_.files.end(), [&](const auto& f) { return base_name(f.first) == base_name(path) && std::regex_match(f.first, form); });
                if (!moved && !a_.info.config.contains(a_.release.entries()[i].path)) say(Kind::warning, "system-file", a_.release.entries()[i].path, a_.release.entries()[i].path, what, "not in the new release");
                break;
            }
        }
    }

    Side a_, b_;
    const std::set<std::string>& loaded_;
    bool differ_;
    std::vector<SystemLoss> out_;
};

}  // namespace

int compare_deb_versions(const std::string& a, const std::string& b) { return compare_versions(a, b, deb_part); }
int compare_rpm_versions(const std::string& a, const std::string& b) { return compare_versions(a, b, rpm_part); }

std::vector<SystemLoss> compare_packaging(const Release& before, const Release& now, const std::set<std::string>& loaded, bool numbers_differ) {
    if (!before.package() || !now.package() || before.package()->rpm != now.package()->rpm) return {};
    return Rules(before, now, loaded, numbers_differ).run();
}

}  // namespace rsb
