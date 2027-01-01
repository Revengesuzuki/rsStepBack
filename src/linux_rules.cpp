// SPDX-License-Identifier: GPL-3.0-or-later
// What a .deb or .rpm lost apart from its files. Nothing here runs a script of a package, it only looks for words in them.
#include "linux_rules.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <string_view>
#include <utility>

#include "compare.hpp"

namespace rsb {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
std::string base_name(const std::string& path) { return path.substr(path.rfind('/') + 1); }
std::string folder_of(const std::string& path) { return path.substr(0, std::min(path.rfind('/'), path.size())); }
bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

// Where the word stands alone, as "useradd" does in "/usr/sbin/useradd -r tool" and not in "my_useradd".
size_t find_word(const std::string& line, std::string_view word, size_t from = 0) {
    const auto part = [](char c) { return digit(c) || letter(c) || c == '_'; };
    for (size_t at = line.find(word, from); at != std::string::npos; at = line.find(word, at + 1))
        if ((!at || !part(line[at - 1])) && (at + word.size() == line.size() || !part(line[at + word.size()]))) return at;
    return std::string::npos;
}
bool any_word(const std::string& line, std::initializer_list<std::string_view> words, size_t from = 0) {
    return std::any_of(words.begin(), words.end(), [&](std::string_view w) { return find_word(line, w, from) != std::string::npos; });
}

// The words of a line of a script, without quotes and the marks that end a command.
std::vector<std::string> split_words(const std::string& line) {
    std::vector<std::string> out;
    std::string one;
    for (const char c : line + ' ') {
        if (c == '"' || c == '\'') continue;
        if (c != ' ' && c != '\t' && c != ';' && c != '\r') {
            one += c;
        } else if (!one.empty()) {
            out.push_back(std::move(one));
            one.clear();
        }
    }
    return out;
}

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

// The numbers of glibc and libstdc++ are the ones of the packages in each system.
const std::vector<System> systems{{"Ubuntu 24.04", 39, 33, "14"}, {"Ubuntu 22.04", 35, 30, "12"}, {"Ubuntu 20.04", 31, 28, "10"}, {"Ubuntu 18.04", 27, 25, "8"},
    {"Debian 13", 41, 33, "14"}, {"Debian 12", 36, 30, "12"}, {"Debian 11", 31, 28, "10"}, {"Debian 10", 28, 25, "8"},
    {"Enterprise Linux 10", 39, 33, "14"}, {"Enterprise Linux 9", 34, 29, "11"}, {"Enterprise Linux 8", 28, 25, "8"}, {"Enterprise Linux 7", 17, 19, "4.8"},
    {"Ubuntu 26.04", 43, 35, "16"}, {"Ubuntu 16.04", 23, 21, "5"}, {"Debian 9", 24, 22, "6"}};

struct Unit {
    std::string path, program;  // the first program it starts
    std::string text;

    // The value of a line such as "User=tool".
    std::string value(const std::string& name) const {
        const size_t at = ("\n" + text).find("\n" + name + "=");
        if (at == std::string::npos) return "";
        const size_t from = at + name.size() + 1;
        return text.substr(from, text.find_first_of(" \t\r\n", from) - from);
    }
};

// Folders in which systemd looks for its units.
bool of_systemd(const std::string& path) {
    const std::string folder = folder_of(path), kind = path.substr(std::min(path.rfind('.'), path.size()));
    if (folder != "usr/lib/systemd/system" && folder != "usr/lib/systemd/user" && folder != "etc/systemd/system" && folder != "etc/systemd/user") return false;
    return kind == ".service" || kind == ".socket" || kind == ".timer" || kind == ".path" || kind == ".target" || kind == ".mount" || kind == ".slice";
}

struct Side {
    const Release& release;
    const PackageInfo& info;
    std::map<std::string, size_t> files;                // by place()
    std::map<std::string, Unit> units, starters;         // of systemd, and scripts in init.d, by name
    std::map<std::string, std::vector<size_t>> names;    // files by the last part of their path
    std::vector<std::string> install;                    // the lines of the scripts that run while installing, without comments
    std::string scripts;                                 // all of them

    explicit Side(const Release& r) : release(r), info(*r.package()) {
        for (size_t i = 0; i < r.entries().size(); ++i) {
            const std::string p = place(r.entries()[i].path);
            files.emplace(p, i);
            names[base_name(p)].push_back(i);
            if (of_systemd(p))
                add_unit(i);
            else if (folder_of(p) == "etc/init.d" || folder_of(p) == "etc/rc.d/init.d")
                starters.emplace(base_name(p), Unit{r.entries()[i].path, "", ""});
        }
        for (const auto& [name, text] : info.scripts) {
            // Real ones have a few kilobytes.
            if (text.size() > 1 << 20) continue;
            const bool installs = name == "preinst" || name == "postinst" || name == "%pre" || name == "%post" || name == "%pretrans" || name == "%posttrans";
            for (std::string& line : commands(text)) {
                scripts += line + '\n';
                if (installs) install.push_back(std::move(line));
            }
        }
        // A script of the package that these start belongs to them.
        std::set<size_t> called;
        for (const std::string& line : install)
            for (std::string before; const std::string& word : split_words(line)) {
                static const std::set<std::string> starts{"", "sh", "bash", "/bin/sh", "/bin/bash", ".", "source", "exec", "then", "&&", "||", "{", "!", "if"};
                if (const auto it = word.starts_with('/') && starts.contains(before) ? files.find(place(word)) : files.end(); it != files.end() && !it->first.starts_with("etc/")) called.insert(it->second);
                before = word;
            }
        for (const size_t i : called) {
            const std::string text = r.entries()[i].size > 1 << 20 ? "" : content(i);
            if (!text.starts_with("#!")) continue;
            for (std::string& line : commands(text)) scripts += line + '\n', install.push_back(std::move(line));
        }
        // Some packages keep the unit elsewhere, and a script copies it.
        for (const auto& [name, places] : names)
            if (name.ends_with(".service") && !units.contains(name) && std::any_of(install.begin(), install.end(), [&, &unit = name](const std::string& l) { return brings(l, unit); })) add_unit(places[0]);
    }

    std::string content(size_t i) const {
        if (!release.entries()[i].link.empty()) return "";
        try {
            const auto raw = release.read(i, 1 << 20);
            return {raw.begin(), raw.end()};
        } catch (const Damaged&) {  // the comparison of the files says so
            return "";
        }
    }
    void add_unit(size_t i) {
        Unit u{release.entries()[i].path, "", content(i)};
        u.program = started(u.text);
        units.emplace(base_name(u.path), std::move(u));
    }

    // Whether the line puts this unit in its place, as "cp tool.service /usr/lib/systemd/system" does.
    static bool brings(const std::string& line, const std::string& unit) {
        if (!contains(line, unit)) return false;
        if (any_word(line, {"cp", "mv", "ln", "install", "tee"})) return true;
        const size_t to = line.find('>');
        return (to != std::string::npos && line.find(unit, to) != std::string::npos && line.find("/dev/null", to) == std::string::npos) || (any_word(line, {"systemctl"}) && contains(line, "/" + unit));
    }

    // The lines of a script without comments and without text that it only shows.
    static std::vector<std::string> commands(const std::string& text) {
        std::vector<std::string> out;
        std::string shown;  // ends the text behind "cat <<EOF"
        std::string begun;
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find('\n', at), text.size()), from = std::min(text.find_first_not_of(" \t", at), end);
            std::string line = text.substr(from, end - from);
            at = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            // It goes on in the next one, unless it is a comment.
            if (shown.empty() && line.ends_with('\\') && !(begun.empty() && line[0] == '#')) {
                line.pop_back();
                if (at < text.size()) {
                    begun += line;
                    continue;
                }
            }
            line.insert(0, std::exchange(begun, ""));
            if (!shown.empty()) {
                if (line == shown) shown.clear();
                continue;
            }
            if (line.empty() || line[0] == '#' || line.starts_with("echo ") || line.starts_with("printf ")) continue;
            if (const size_t mark = line.find("<<"); mark != std::string::npos && line.starts_with("cat") && !contains(line, ">") && !contains(line, "<<<")) {
                const auto words = split_words(line.substr(mark + 2));
                if (!words.empty()) shown = words[0].substr(words[0][0] == '-');
                continue;
            }
            out.push_back(std::move(line));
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

bool makes_user(const std::string& l) { return any_word(l, {"useradd", "adduser", "groupadd", "addgroup", "systemd-sysusers"}); }
bool starts_service(const std::string& l) {
    if (any_word(l, {"update-rc.d", "chkconfig", "insserv"})) return true;
    const size_t old = find_word(l, "service");
    for (const char* command : {"systemctl", "deb-systemd-helper", "deb-systemd-invoke", "systemd-update-helper", "invoke-rc.d"}) {
        const size_t at = find_word(l, command), end = at == std::string::npos ? at : at + std::string_view(command).size();
        // Not the folder "deb-systemd-helper-enabled". What stands in a variable is taken as good.
        if (at == std::string::npos || l.compare(end, 1, " ") != 0) continue;
        if (l[end + 1] == '$' || any_word(l, {"enable", "reenable", "preset", "start", "restart", "try-restart", "reload-or-restart", "condrestart", "unmask", "install-system-units", "install-user-units", "mark-restart-system-units"}, end)) return true;
    }
    return old != std::string::npos && l.compare(old + 7, 1, " ") == 0 && any_word(l, {"start", "restart", "condrestart"}, old);
}
bool gives_rights(const std::string& l) {
    if (any_word(l, {"setcap"})) return true;
    if (!any_word(l, {"chmod"})) return false;
    for (std::string w : split_words(l)) {
        if (contains(w, "u+s") || contains(w, "g+s")) return true;
        if (w.size() == 5 && w[0] == '0') w.erase(0, 1);
        if (w.size() == 4 && (w[0] == '2' || w[0] == '4' || w[0] == '6') && std::all_of(w.begin(), w.end(), [](char c) { return c >= '0' && c <= '7'; })) return true;
    }
    return false;
}
bool sets_owner(const std::string& l) { return any_word(l, {"chown", "chmod", "chgrp"}); }
bool makes_link(const std::string& l) {
    if (const size_t at = find_word(l, "ln"); at != std::string::npos && l.compare(at + 2, 2, " -") == 0) return true;
    return any_word(l, {"update-alternatives", "alternatives"}) && contains(l, "--install");
}

struct Action {
    const char* what;
    bool (*shows)(const std::string& line);
};
const Action user{"makes a user or group", makes_user}, service{"starts or enables a service", starts_service}, raise{"gives a program special rights", gives_rights},
    owner{"sets the owner or the rights of files", sets_owner}, link{"makes a link", makes_link};

bool does(const std::vector<std::string>& script, const Action& action) { return std::any_of(script.begin(), script.end(), action.shows); }

// A name such as "libssl1.1" is the library and its number: "libssl", "1.1". "libgtk-3-0t64" has the number "3-0t64".
std::pair<std::string, std::string> library_number(const std::string& name, bool rpm) {
    if (!name.starts_with("lib")) return {};
    const auto small = [](char c) { return c >= 'a' && c <= 'z'; };
    if (rpm) {  // "libssl.so.1.1()(64bit)"
        const size_t so = name.find(".so."), end = name.find('(');
        if (so == std::string::npos || end == std::string::npos || so > end || !digit(name[so + 4])) return {};
        const std::string number = name.substr(so + 4, end - so - 4), width = name.substr(end);
        if (number.find_first_not_of("0123456789.") != std::string::npos || (width != "()" && width != "()(64bit)")) return {};
        return {name.substr(0, so + 3) + width, number};
    }
    for (size_t at = 4; at < name.size(); ++at) {
        const size_t stem = name[at - 1] == '-' ? at - 1 : at;
        if (!digit(name[at]) || stem < 4 || !(small(name[stem - 1]) || name[stem - 1] == '+')) continue;
        std::string rest = name.substr(std::min(name.find_first_not_of("0123456789.-", at), name.size()));
        if (rest.ends_with("t64")) rest.resize(rest.size() - 3);
        if (rest.empty() || (rest.size() == 1 && small(rest[0]))) return {name.substr(0, stem), name.substr(at)};
    }
    return {};
}

// The names that Debian gives the package with a library: "libssl.so.3" -> "libssl3", "libgtk-3.so.0" -> "libgtk-3-0".
bool holds(const std::string& package, const std::string& library) {
    std::string name = library;
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c == '_' ? '-' : c; });
    const size_t so = name.find(".so.");
    if (so == std::string::npos) return false;
    if (name == "libz.so.1") return package == "zlib1g";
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
            // Some tools write "libc6(>=2.17)".
            const size_t space = one.find_first_of(info.rpm ? " " : " (");
            std::string name = one.substr(0, space), version;
            if (const size_t sign = one.find(">=", std::min(space, one.size())); sign != std::string::npos) {
                const size_t from = std::min(one.find_first_not_of(' ', sign + 2), one.size());
                version = one.substr(from, one.find_first_of(" )", from) - from);
            }
            if (!info.rpm) name = name.substr(0, name.find(':'));
            if (!name.empty()) n.names.emplace_back(name, version);
        }
        if (!n.names.empty()) out.push_back(std::move(n));
    }
    return out;
}

class Rules {
public:
    Rules(const Release& a, const Release& b, const Known& known) : a_(a), b_(b), known_(known) {}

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
        out_.push_back({kind, check, path, accept, shorten(before), shorten(now)});
    }
    static std::string shorten(const std::string& s) { return s.size() > 400 ? s.substr(0, 400) + "..." : s; }
    const std::string file_ = "(package)";

    void identity() {
        const PackageInfo &a = a_.info, &b = b_.info;
        // dpkg looks at no signature unless someone sets it up, rpm warns or refuses.
        if (a.is_signed && !b.is_signed) say(a.rpm ? Kind::lost : Kind::warning, "signature", file_, file_, "signed", "none");
        if (a.name != b.name) {
            const bool follows = b.replaces.contains(a.name);
            say(follows ? Kind::note : Kind::warning, "name", file_, b.name, a.name, b.name + (follows ? ", which takes the place of the old one" : ". Systems with the old name get no update"));
            return;
        }
        const int order = a.rpm ? compare_rpm_versions(b.version, a.version) : compare_deb_versions(b.version, a.version);
        if (order < 0)
            // A repair for an older line, compared with the newest release. Its name says so.
            say(known_.older ? Kind::note : Kind::lost, "version", file_, file_, a.version, b.version + (a.rpm ? " is lower for rpm" : " is lower for dpkg") + ", so systems do not update to it");
        else if (order == 0 && !known_.number.empty() && contains(a.version, known_.number))
            say(Kind::lost, "version", file_, file_, a.version, "the same, so systems do not update to it");
    }

    // Whether a script of the new package puts the unit in its place, or lets the program do it.
    bool made_by_script(const std::string& unit, const std::string& program) const {
        return std::any_of(b_.install.begin(), b_.install.end(), [&](const std::string& l) {
            return Side::brings(l, unit) || (!program.empty() && find_word(l, program) != std::string::npos && any_word(l, {"install"}, find_word(l, program)));
        });
    }

    void units() {
        for (const auto& [name, u] : a_.units) {
            if (b_.units.contains(name)) continue;
            const std::string kind = name.substr(name.rfind('.') + 1), program = base_name(u.program);
            if (kind != "service") {
                const std::string sibling = name.substr(0, name.rfind('.')) + ".service";
                const auto left = b_.units.find(sibling);
                const bool idle = kind == "timer" && left != b_.units.end() && left->second.value("WantedBy").empty() && !made_by_script(name, "");
                say(idle ? Kind::lost : Kind::warning, "service", u.path, name, kind, idle ? "not in the new release, so nothing starts " + sibling + " any more" : "not in the new release");
                continue;
            }
            const auto other = std::find_if(b_.units.begin(), b_.units.end(), [&](const auto& n) { return !u.program.empty() && n.second.program == u.program && !a_.units.contains(n.first); });
            const bool made = made_by_script(name, program);
            if (other != b_.units.end()) {
                say(made || contains(other->second.text, "Alias=" + name) ? Kind::note : Kind::warning, "service", u.path, name, "service", "not in the new release. " + other->first + " starts the same program");
            } else if (!u.program.empty() && a_.has(u.program) && (b_.has(u.program) || b_.program(program))) {
                say(made ? Kind::warning : Kind::lost, "service", u.path, name, "starts " + program, "not in the new release, which still has " + program);
            } else {
                say(Kind::warning, "service", u.path, name, "service", "not in the new release");
            }
        }
        for (const auto& [name, u] : a_.starters) {
            if (b_.starters.contains(name)) continue;
            const auto unit = std::find_if(b_.units.begin(), b_.units.end(), [&](const auto& n) { return n.first == name + ".service" || base_name(n.second.program) == name; });
            if (unit != b_.units.end()) {
                say(Kind::note, "service", u.path, name, "start script", "not in the new release, which has " + unit->first);
                continue;
            }
            const bool still = b_.program(name) && a_.program(name) && !a_.units.contains(name + ".service") && !made_by_script(name + ".service", name);
            say(still ? Kind::lost : Kind::warning, "service", u.path, name, "start script", still ? "not in the new release, which still has " + name : "not in the new release");
        }
    }

    void config() {
        for (const std::string& path : a_.info.config) {
            const std::string folder = folder_of(place(path));
            if (b_.info.config.contains(path) || ((folder == "etc/init.d" || folder == "etc/rc.d/init.d") && !b_.has(place(path)))) continue;  // see units()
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

    void scripts() {
        for (const Action* action : {&user, &service, &raise, &owner, &link}) {
            if (!does(a_.install, *action) || does(b_.install, *action)) continue;
            std::string line = *std::find_if(a_.install.begin(), a_.install.end(), action->shows);  // the first one that shows it
            std::string now = b_.install.empty() ? "the new package has no such script" : "no script of the new package does that";
            Kind kind = Kind::warning;
            if (action == &user) {
                if (b_.folder("usr/lib/sysusers.d/")) continue;
                for (const auto& [name, u] : b_.units) {
                    const std::string as = u.value("User"), dynamic = u.value("DynamicUser");
                    if (as.empty() || as == "root" || as == "nobody" || contains(as, "%") || dynamic == "yes" || dynamic == "true" || dynamic == "1") continue;
                    if (std::none_of(a_.install.begin(), a_.install.end(), [&](const std::string& l) { return find_word(l, as) != std::string::npos; })) continue;
                    kind = Kind::lost, now += ", and " + name + " runs as " + as;
                    break;
                }
            } else if (action == &service) {
                const bool own = !a_.units.empty() || !a_.starters.empty();
                if (own && b_.units.empty() && b_.starters.empty()) continue;  // said above
                // Without a unit in the package its program can bring one, as "/usr/bin/tool service install" does. The rest starts services of others.
                const auto starts = std::find_if(a_.install.begin(), a_.install.end(), [&](const std::string& l) {
                    const auto words = split_words(l);
                    return starts_service(l) && std::any_of(words.begin(), words.end(), [&](const std::string& w) { return w.starts_with('/') && b_.has(place(w)); });
                });
                if (!own && starts != a_.install.end()) line = *starts;
                // A link in "tool.target.wants" does it without a script.
                if (std::any_of(b_.files.begin(), b_.files.end(), [](const auto& f) { return contains(f.first, ".wants/"); })) continue;
                if (b_.install.empty() && (own || starts != a_.install.end())) kind = Kind::lost;
            } else if (action == &raise) {
                if (!still_without(line, kind)) continue;
            } else if (action == &owner) {
                if (does(a_.install, raise) || b_.folder("usr/lib/tmpfiles.d/")) continue;
                const auto kept = std::find_if(a_.install.begin(), a_.install.end(), [&](const std::string& l) { return sets_owner(l) && !of_gone_files(l); });
                if (kept == a_.install.end()) continue;
                line = *kept;
            } else if (!link_gone(line, kind)) {
                continue;
            }
            if (line.size() > 100) line = line.substr(0, 100) + "...";
            say(kind, "script", std::string("(") + action->what + ")", action->what, line, now);
        }
    }

    // Whether the line names files of the old package, and the new one has none of them.
    bool of_gone_files(const std::string& line) const {
        bool named = false;
        for (const std::string& w : split_words(line)) {
            if (!w.starts_with('/') || !a_.has(place(w))) continue;
            if (b_.has(place(w))) return false;
            named = true;
        }
        return named;
    }

    // Whether a file that got special rights from the old script may be without them. Certain when the line names it.
    bool still_without(std::string& line, Kind& kind) const {
        bool unclear = false;
        for (const std::string& l : a_.install) {
            if (!gives_rights(l)) continue;
            bool named = false;
            for (const std::string& w : split_words(l)) {
                const std::string name = base_name(w);
                if (!a_.names.contains(name)) continue;
                named = true;
                const auto now = b_.names.find(name);
                if (now == b_.names.end()) continue;
                for (const size_t i : now->second) {
                    const Entry& e = b_.release.entries()[i];
                    if (e.raised || !e.link.empty() || b_.info.rights.contains(e.path)) continue;
                    kind = Kind::lost, line = l;
                    return true;
                }
            }
            unclear |= !named;
        }
        return unclear;
    }

    // Whether a link that the old script made may be gone. Certain when no script is left and the line names both ends.
    bool link_gone(std::string& line, Kind& kind) const {
        bool unclear = false;
        for (const std::string& l : a_.install) {
            if (!makes_link(l)) continue;
            const auto words = split_words(l);
            const auto by = std::find(words.begin(), words.end(), "--install");
            std::vector<std::string> ends;  // target, link
            if (by != words.end() && words.end() - by > 3)
                ends = {by[3], by[1]};
            else if (by == words.end())
                std::copy_if(std::find_if(words.begin(), words.end(), [](const std::string& w) { return base_name(w) == "ln"; }), words.end(), std::back_inserter(ends),
                             [](const std::string& w) { return base_name(w) != "ln" && !w.starts_with('-') && !w.starts_with('>') && !w.starts_with("2>"); });
            if (ends.size() != 2 || contains(ends[0] + ends[1], "$") || !ends[0].starts_with('/') || !ends[1].starts_with('/') || ends[1].ends_with('/')) {
                unclear = true;
                continue;
            }
            if (b_.has(place(ends[1])) || !b_.has(place(ends[0]))) continue;
            line = l, kind = b_.install.empty() ? Kind::lost : Kind::warning;
            return true;
        }
        return unclear;
    }

    void needs() {
        const std::vector<Need> before = read_needs(a_.info), now = read_needs(b_.info);
        const bool rpm = a_.info.rpm;
        const auto newer = [&](const std::string& x, const std::string& y) { return y.empty() ? !x.empty() : !x.empty() && (rpm ? compare_rpm_versions(x, y) : compare_deb_versions(x, y)) > 0; };
        // Name -> the highest of the lowest versions. "libc6 (>= 2.34), libc6 (<< 3)" are two needs.
        const auto by_name = [&](const std::vector<Need>& all) {
            std::map<std::string, std::string> out;
            for (const Need& n : all)
                for (const auto& [name, version] : n.names)
                    if (std::string& highest = out[name]; newer(version, highest)) highest = version;
            return out;
        };
        const auto had = by_name(before), have = by_name(now);
        const System* const system = made_for(a_.release, b_.release);
        for (const auto& [name, version] : have) {
            const auto old = had.find(name);
            if (old == had.end() || !c_library(name) || !newer(version, old->second)) continue;
            // This library got its name with version 10.
            if (name == "libgcc-s1" && !newer(version, "10")) continue;
            const bool c = name == "libc6" || name == "glibc", known = c && !newer(version, known_.glibc);
            if (system && !newer(version, c ? "2." + std::to_string(system->glibc) + "-999" : system->gcc + ".999")) {
                say(Kind::note, "depends", file_, name, old->second, name + " (>= " + version + "), which " + system->name + " has");
                continue;
            }
            // The same limits as for the programs, see compare_needs() in compare.cpp.
            const auto within = [&](const char* highest) { return !newer(version, highest); };
            std::string base = known_.glibc;
            for (const char* library : {"libc6", "glibc"})
                if (const auto it = had.find(library); it != had.end() && newer(it->second, base)) base = it->second;
            static constexpr std::pair<const char*, const char*> pairs[] = {{"2.23", "5.999"}, {"2.27", "7.999"}, {"2.31", "10.999"}, {"2.34", "11.999"}, {"2.35", "12.999"}};
            const bool comes_along = !c && std::any_of(std::begin(pairs), std::end(pairs), [&](const auto& p) { return !newer(p.first, base) && within(p.second); });
            const bool ancient = c && within("2.5-999"), old_enough = within(c ? "2.17-999" : "4.8.999");
            say(known || comes_along || ancient ? Kind::note : old_enough ? Kind::warning : Kind::lost, "depends", file_, name, name + (old->second.empty() ? "" : " (>= " + old->second + ")"),
                name + " (>= " + version + "). " + (known ? "The programs in the old package needed that already" : comes_along ? "Systems with the glibc that the old package needed have it" : ancient ? "Every Linux since 2007 has it" : "Systems with an older one refuse the package"));
        }
        std::set<std::string> followers;
        std::vector<const Need*> loaded, dropped;  // still loaded by a program, and the others
        for (const Need& n : before) {
            if (rpm && a_.info.replaces.contains(n.names[0].first)) continue;  // the package itself has it
            if (std::any_of(n.names.begin(), n.names.end(), [&](const auto& x) { return have.contains(x.first); })) continue;
            const std::string& name = n.names[0].first;
            if (rpm && (contains(name, "(GLIBC") || contains(name, "CXX") || contains(name, "(GCC") || name.starts_with("rtld("))) continue;
            // The same library with another number, unless the old package asked for that one as well.
            const std::string stem = library_number(name, rpm).first;
            const auto next = std::find_if(now.begin(), now.end(), [&](const Need& m) {
                return !stem.empty() && std::all_of(m.names.begin(), m.names.end(), [&](const auto& x) { return library_number(x.first, rpm).first == stem && !had.contains(x.first); });
            });
            if (next != now.end()) {
                followers.insert(next->text);
                // "libtool_part.so.1.4.0" has the number of the package and comes with another one of the same release.
                const std::string number = library_number(name, rpm).second, upstream = a_.info.version.substr(a_.info.version.find(':') + 1);
                const bool own = contains(number, ".") && upstream.starts_with(number);
                if (own)
                    say(Kind::note, "depends", file_, name, n.text, next->text);
                else  // it can come from the same project, or be there in the system that the package is for. The file does not say
                    say(Kind::warning, "depends", file_, name, n.text, next->text + (system ? ". The package is for " + system->name + ", which has to have it" : ". Systems that only have the old one refuse the package"));
                continue;
            }
            // "tool-r1.30.3" for "tool-r1.30.2", which is another package only by name.
            const auto numbered = std::find_if(now.begin(), now.end(), [&](const Need& m) { return !had.contains(m.names[0].first) && without_number(m.names[0].first) == without_number(name); });
            if (numbered != now.end() && stem.empty()) {
                followers.insert(numbered->text);
                say(Kind::note, "depends", file_, name, n.text, numbered->text);
                continue;
            }
            const bool used = std::any_of(known_.loaded.begin(), known_.loaded.end(), [&](const std::string& library) { return rpm ? name.starts_with(library + "(") : holds(name, library); });
            if (used)
                loaded.push_back(&n);
            else if (stem.empty() && !(rpm && contains(name, ".so")) && name != "/bin/sh" && name != "/usr/bin/sh")
                say(Kind::warning, "depends", file_, name, n.text, "not asked for any more");
            else
                dropped.push_back(&n);
        }
        // When no library is left in the list, nobody wrote it. Otherwise another package may bring this one along.
        // Every system has the ones of the compiler.
        const bool empty = std::none_of(now.begin(), now.end(), [&](const Need& n) { return std::any_of(n.names.begin(), n.names.end(), [&](const auto& x) { return !library_number(x.first, rpm).first.empty() && !everywhere(x.first); }); }) &&
                           std::any_of(loaded.begin(), loaded.end(), [](const Need* n) { return !everywhere(n->names[0].first); });
        together(loaded, empty ? Kind::lost : Kind::warning, "not asked for any more, but a program in the package still loads it");
        together(dropped, Kind::note, "not asked for any more");
        std::vector<const Need*> added;
        for (const Need& n : now) {
            if (followers.contains(n.text) || (rpm && contains(n.names[0].first, "("))) continue;
            if (std::none_of(n.names.begin(), n.names.end(), [&](const auto& x) { return had.contains(x.first); })) added.push_back(&n);
        }
        if (added.size() > 5) return say(Kind::note, "depends", file_, "", "", "asks for " + some_of(added) + " now");
        for (const Need* n : added) say(Kind::note, "depends", file_, "", "", "asks for " + n->text + " now");
    }

    static std::string some_of(const std::vector<const Need*>& all) {
        std::string some;
        for (size_t i = 0; i < 4; ++i) some += (i ? ", " : "") + all[i]->text;
        return some + " and " + std::to_string(all.size() - 4) + " more";
    }

    // "tool-r1.30.3" and "tool-abi-590f84a4f475d2364d27" without their numbers.
    static std::string without_number(const std::string& name) {
        const size_t last = name.rfind('-') + 1;
        if (last && name.size() - last >= 16 && name.find_first_not_of("0123456789abcdef", last) == std::string::npos) return name.substr(0, last);
        return without_versions(name);
    }

    // More than five are one finding.
    void together(const std::vector<const Need*>& all, Kind kind, const std::string& text) {
        if (all.size() <= 5) {
            for (const Need* n : all) say(kind, "depends", file_, n->names[0].first, n->text, text);
            return;
        }
        say(kind, "depends", file_, "libraries", some_of(all), text);
    }

    static bool everywhere(const std::string& name) {
        if (c_library(name)) return true;
        for (const char* start : {"libc.so.", "libm.so.", "libdl.so.", "librt.so.", "libpthread.so.", "libresolv.so.", "libutil.so.", "ld-linux", "libgcc_s.so.", "libstdc++.so."})
            if (name.starts_with(start)) return true;
        return name == "libgcc1";
    }
    static bool c_library(const std::string& name) { return name == "libc6" || name == "libstdc++6" || name == "libgcc-s1" || name == "glibc" || name == "libstdc++"; }

    void rights() {
        for (const auto& [path, i] : a_.files) {
            const Entry& e = a_.release.entries()[i];
            const auto it = b_.files.find(path);
            if (it == b_.files.end()) continue;
            // It can lie in /bin in one package and in /usr/bin in the other.
            const auto had = a_.info.rights.find(e.path), has = b_.info.rights.find(b_.release.entries()[it->second].path);
            const bool caps = had != a_.info.rights.end() && has == b_.info.rights.end();
            if (!caps && (!e.raised || b_.release.entries()[it->second].raised)) continue;
            // The script can do it, as for the sandbox of Electron.
            if (std::any_of(b_.install.begin(), b_.install.end(), [&](const std::string& l) { return gives_rights(l) && contains(l, base_name(path)); })) continue;
            if (!b_.release.entries()[it->second].link.empty()) continue;
            say(Kind::lost, "permission", e.path, e.path, caps ? "has the rights " + had->second : "runs with the rights of its owner or group", "an ordinary file");
        }
    }

    // Files that other programs of the system look for in one folder.
    static const char* used_by_others(const std::string& path) {
        const std::string folder = folder_of(path), above = folder_of(folder), top = folder.substr(folder.find('/') + 1);
        const bool either = folder.starts_with("usr/lib/") || folder.starts_with("etc/");
        const std::string kind = folder.starts_with("usr/lib/") ? folder.substr(8) : top;
        if (path.ends_with(".desktop") && folder == "usr/share/applications") return "menu entry";
        if (path.ends_with(".desktop") && folder == "etc/xdg/autostart") return "started with the desktop";
        if (either && kind == "udev/rules.d") return "rule for udev";
        if (above == "usr/share/dbus-1" || above == "etc/dbus-1") return "file for D-Bus";
        if (above == "usr/share/polkit-1" || above == "etc/polkit-1") return "file for polkit";
        if (folder.starts_with("etc/cron.")) return "job for cron";
        if (either && (kind == "tmpfiles.d" || kind == "sysusers.d")) return "file for systemd";
        if (folder == "etc/apparmor.d" || folder == "etc/logrotate.d") return "file for the system";
        return nullptr;
    }

    void other_files() {
        std::map<std::string, std::set<std::string>> now, before;  // kind -> names
        for (const auto& [side, names] : {std::pair{&a_, &before}, {&b_, &now}})
            for (const auto& [path, i] : side->files)
                if (const char* what = used_by_others(path)) (*names)[what].insert(base_name(path));
        std::map<std::string, std::vector<std::string>> fresh;
        for (const auto& [what, names] : now) std::set_difference(names.begin(), names.end(), before[what].begin(), before[what].end(), std::back_inserter(fresh[what]));
        for (const auto& [path, i] : a_.files) {
            const char* what = used_by_others(path);
            const std::string& written = a_.release.entries()[i].path;
            // It may lie in the other folder for the same kind, /etc or /usr.
            if (!what || b_.has(path) || now[what].contains(base_name(path)) || a_.info.config.contains(written)) continue;
            if (auto& others = fresh[what]; !others.empty()) {
                say(Kind::note, "system-file", written, written, what, "not in the new release, which has " + others.back() + " now");
                others.pop_back();
            } else {
                say(Kind::warning, "system-file", written, written, what, "not in the new release");
            }
        }
    }

    Side a_, b_;
    const Known& known_;
    std::vector<SystemLoss> out_;
};

}  // namespace

const System* named_in(const std::string& version) {
    struct Name {
        std::string text;
        size_t system;
    };
    static const std::vector<Name> names = [] {
        std::vector<Name> out{{"noble", 0}, {"jammy", 1}, {"focal", 2}, {"bionic", 3}, {"trixie", 4}, {"bookworm", 5}, {"bullseye", 6}, {"buster", 7}, {".el10", 8}, {".el9", 9}, {".el8", 10}, {".el7", 11}, {"resolute", 12}, {"ubuntu26.04", 12}, {"ubuntu-26.04", 12}};
        const char* const ubuntu[] = {"24.04", "22.04", "20.04", "18.04"};
        for (size_t i = 0; i < 4; ++i)
            for (const char* before : {"ubuntu", "ubuntu.", "ubuntu-", "ubu", "pgdg"}) out.push_back({before + std::string(ubuntu[i]), i});
        const char* const debian[] = {"13", "12", "11", "10"};
        for (size_t i = 0; i < 4; ++i)
            for (const char* before : {"deb", "debian", "debian.", "pgdg"}) out.push_back({before + std::string(debian[i]), i + 4});
        return out;
    }();
    for (const Name& n : names)
        for (size_t at = version.find(n.text); at != std::string::npos; at = version.find(n.text, at + 1)) {
            const size_t end = at + n.text.size();
            const bool whole = end == version.size() || !(digit(n.text.back()) ? digit(version[end]) : letter(version[end]));
            if (whole && (at == 0 || !letter(n.text[0]) || !letter(version[at - 1]))) return &systems[n.system];
        }
    return nullptr;
}

const System* system_called(const std::string& name) {
    const auto it = std::find_if(systems.begin(), systems.end(), [&](const System& s) { 
        std::string small = s.name;
        for (char& c : small)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return small == name;
    });
    return it == systems.end() ? nullptr : &*it;
}

std::string too_new_for(const PackageInfo& info, const System& system) {
    // The same C library has another name in each family.
    const auto refused = [&](const std::pair<std::string, std::string>& need) {
        const auto& [name, version] = need;
        const bool c = name == "libc6" || name == "glibc", cpp = name == "libstdc++6" || name == "libstdc++";
        if (version.empty() || (!c && !cpp)) return false;
        const std::string has = c ? "2." + std::to_string(system.glibc) + "-999" : system.gcc + ".999";
        return (info.rpm ? compare_rpm_versions(version, has) : compare_deb_versions(version, has)) > 0;
    };
    for (const auto& n : read_needs(info))
        if (std::all_of(n.names.begin(), n.names.end(), refused)) return n.text;
    return {};
}

const System* made_for(const Release& before, const Release& now) {
    if (!before.package() || !now.package()) return nullptr;
    const System* const a = named_in(before.package()->version);
    return a == named_in(now.package()->version) ? a : nullptr;
}

int compare_deb_versions(const std::string& a, const std::string& b) { return compare_versions(a, b, deb_part); }
int compare_rpm_versions(const std::string& a, const std::string& b) { return compare_versions(a, b, rpm_part); }

std::vector<SystemLoss> compare_packaging(const Release& before, const Release& now, const Known& known) {
    if (!before.package() || !now.package() || before.package()->rpm != now.package()->rpm) return {};
    return Rules(before, now, known).run();
}

}  // namespace rsb
