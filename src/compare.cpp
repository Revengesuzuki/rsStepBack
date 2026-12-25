// SPDX-License-Identifier: GPL-3.0-or-later
#include "compare.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace rsb {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string folder(const std::string& path) { return path.substr(0, path.rfind('/') + 1); }
std::string base_name(const std::string& path) { return path.substr(path.rfind('/') + 1); }

struct File {
    const Entry* entry;
    std::string path;
    Binary binary;
    std::string error;
    bool unsupported;  // what the error is about
    std::string script;  // the first line when it names an interpreter
    bool is_binary() const { return binary.format != Format::none; }
};

struct Side {
    const Release& source;
    std::vector<File> files;
    std::multimap<std::string, size_t> by_name;  // lower case file name
    uint64_t total = 0;

    explicit Side(const Release& release) : source(release) {
        for (size_t i = 0; i < release.entries().size(); ++i) {
            const Entry& e = release.entries()[i];
            File f{&e, e.path, {}, {}, false, {}};
            total += e.size;
            if (e.link.empty()) try {
                    const auto start = release.read(i, 4);
                    if (start.size() > 2 && start[0] == '#' && start[1] == '!') {
                        const auto line = release.read(i, 128);
                        f.script.assign(line.begin(), std::find(line.begin(), line.end(), '\n'));
                    }
                    if (looks_like_binary(Bytes(start))) {
                        const auto data = release.read(i);
                        f.binary = read_binary(Bytes(data));
                        if (e.opened) f.binary.packed.clear();
                    }
                } catch (const Unsupported& problem) {
                    f.error = problem.what(), f.unsupported = true;
                } catch (const Damaged& problem) {
                    f.error = problem.what();
                    f.binary = {};
                }
            by_name.emplace(lower(base_name(e.path)), i);
            files.push_back(std::move(f));
        }
    }

    std::string text(size_t index) const {
        try {
            const auto data = source.read(index);
            return {data.begin(), data.end()};
        } catch (const Damaged&) {
            return {};
        }
    }

    // Info.plist of the macOS application a program belongs to.
    std::string plist(const File& program) const {
        const size_t at = program.path.rfind("MacOS/");
        if (at == std::string::npos) return {};
        const std::string path = program.path.substr(0, at) + "Info.plist";
        for (size_t i = 0; i < files.size(); ++i)
            if (files[i].path == path) return text(i);
        return {};
    }

    bool has_program(Format format) const {
        return std::any_of(files.begin(), files.end(), [&](const File& f) { return f.binary.program && f.binary.format == format; });
    }

    // The version in the menu entry of the only AppImage. A git hash is no version.
    std::optional<Version> image_version() const {
        const auto image = std::find_if(files.begin(), files.end(), [](const File& f) { return f.entry->opened; });
        if (image == files.end() || std::any_of(image + 1, files.end(), [](const File& f) { return f.entry->opened; })) return std::nullopt;
        const std::string inside = has_folder(image->path + '/') ? image->path + '/' : "";
        for (size_t i = 0; i < files.size(); ++i) {
            if (!files[i].path.ends_with(".desktop") || folder(files[i].path) != inside) continue;
            const std::string& link = files[i].entry->link;
            size_t from = i;
            for (size_t k = 0; !link.empty() && k < files.size(); ++k)
                if (files[k].path == inside + link) from = k;
            const std::string all = text(from), key = "\nX-AppImage-Version=";
            const size_t at = all.find(key);
            if (at == std::string::npos) continue;
            const size_t start = at + key.size();
            const auto found = parse_version(all.substr(start, all.find_first_not_of("0123456789.", start) - start));
            if (found && found->size() > 1) return found;
        }
        return std::nullopt;
    }

    // The folder that holds everything, empty when there is none.
    std::string top() const {
        std::string out;
        for (const File& f : files) {
            const std::string first = f.path.substr(0, f.path.find('/') + 1);
            if (first.empty() || (!out.empty() && first != out)) return {};
            out = first;
        }
        return out;
    }
    bool has_folder(const std::string& name) const {
        return std::any_of(files.begin(), files.end(), [&](const File& f) { return f.path.starts_with(name); });
    }
    void drop(size_t letters) {
        for (File& f : files) f.path.erase(0, letters);
    }

    bool ships(const std::string& library) const { return by_name.contains(lower(base_name(library))); }

    // The shipped copy the loader would most likely take.
    std::optional<size_t> library(const File& user, const std::string& name) const {
        std::optional<size_t> best;
        size_t best_shared = 0;
        const auto [from, to] = by_name.equal_range(lower(base_name(name)));
        for (auto it = from; it != to; ++it) {
            size_t i = it->second;
            for (int hops = 0; hops < 8 && !files[i].entry->link.empty(); ++hops) {
                const auto next = by_name.find(lower(base_name(files[i].entry->link)));
                if (next == by_name.end()) break;
                i = next->second;
            }
            const File& f = files[i];
            if (f.binary.format != user.binary.format) continue;
            if (std::none_of(f.binary.arch.begin(), f.binary.arch.end(),
                             [&](const std::string& a) { return user.binary.arch.contains(a); }))
                continue;
            const std::string &a = f.path, &b = user.path;
            const size_t most = std::min(a.size(), b.size());
            size_t shared = 1;
            while (shared <= most && a[shared - 1] == b[shared - 1]) ++shared;
            if (folder(a) == folder(b)) shared = most + 2;  // next to the program comes first
            if (shared > best_shared) best = i, best_shared = shared;
        }
        return best;
    }

    // A program and every shipped library loaded with it.
    std::vector<size_t> loaded_with(size_t start) const {
        std::vector<size_t> list{start};
        std::set<size_t> seen{start};
        for (size_t i = 0; i < list.size(); ++i)
            for (const std::string& name : files[list[i]].binary.libraries)
                if (const auto next = library(files[list[i]], name); next && seen.insert(*next).second)
                    list.push_back(*next);
        return list;
    }
};

// Releases are often packed as name-1.2.3/..., which differs every time.
void align(Side& a, Side& b) {
    for (;;) {
        const std::string x = a.top(), y = b.top();
        if (x == y) return;
        const bool cut_a = !x.empty() && !b.has_folder(x), cut_b = !y.empty() && !a.has_folder(y);
        if (cut_a) a.drop(x.size());
        if (cut_b) b.drop(y.size());
        if (!cut_a && !cut_b) return;
    }
}

const Version vista{6, 0};
const char* const groups[] = {"GLIBC", "GLIBCXX", "CXXABI"};

bool c_runtime(const std::string& library) {
    return library.starts_with("api-ms-win-crt-") || library.starts_with("vcruntime") ||
           library.starts_with("msvcp") || library == "ucrtbase.dll" || library == "msvcrt.dll";
}

bool part_of_windows_10(const std::string& library) {
    return library.starts_with("api-ms-win-") || library == "ucrtbase.dll";
}

bool part_of_glibc(const std::string& library) {
    for (const char* name : {"libc.so", "libm.so", "libdl.so", "librt.so", "libpthread.so", "libutil.so",
                             "libresolv.so", "libnsl.so", "ld-linux", "ld64.so", "ld.so"})
        if (library.starts_with(name)) return true;
    return false;
}

// The number in msvcp140.dll or vcruntime140_1.dll, 0 for every other library.
// Older ones, such as msvcp60.dll and mfc42.dll, are part of Windows.
int visual_studio(const std::string& library) {
    for (const std::string name : {"vcruntime", "msvcp", "msvcr", "concrt", "vcomp", "mfc"}) {
        if (!library.starts_with(name)) continue;
        int number = 0;
        for (size_t i = name.size(); i < library.size() && i < name.size() + 3 && std::isdigit(static_cast<unsigned char>(library[i])); ++i)
            number = number * 10 + (library[i] - '0');
        return number >= 70 ? number : 0;
    }
    return 0;
}

// True only when the system certainly does not have the library itself.
bool never_in_system(Format format, const std::string& path) {
    const std::string name = lower(base_name(path));
    if (format == Format::pe) return name.starts_with("lib") || name.starts_with("cyg") || name.starts_with("msys-") || visual_studio(name);
    if (format != Format::macho) return false;
    for (const char* place : {"/usr/local/", "/opt/homebrew/", "/opt/local/", "@executable_path/", "@loader_path/"})
        if (path.starts_with(place)) return true;
    return false;
}

const char* system_name(Format f) { return f == Format::pe ? "Windows" : f == Format::elf ? "Linux" : "macOS"; }

std::string without_numbers(const std::string& path) {
    std::string out;
    for (const char c : path)
        if (!std::isdigit(static_cast<unsigned char>(c))) out += c;
        else if (!out.ends_with('#')) out += '#';
    return out;
}

// Python modules carry the Python version, as in _yaml.cp310-win_amd64.pyd, or a
// name that differs with every build, as in 30fcd23745efe32ce681__mypyc.so.
std::string without_python(const std::string& path) {
    std::string out = path;
    for (const std::string tag : {".cpython-", ".cp"}) {
        const size_t at = out.find(tag, out.rfind('/') + 1);
        if (at == std::string::npos) continue;
        size_t end = at + tag.size();
        while (end < out.size() && std::isdigit(static_cast<unsigned char>(out[end]))) ++end;
        out.erase(at + tag.size(), end - at - tag.size());
    }
    if (const size_t at = out.find("__mypyc."); at != std::string::npos)
        if (const size_t start = out.rfind('/') + 1; at == start + 20 && out.find_first_not_of("0123456789abcdef", start) == at)
            out.erase(start, 20);
    return out;
}

class Comparison {
public:
    Comparison(const Release& before, const Release& now, Options& options)
        : old_(before), new_(now), options_(options) {}

    std::vector<Finding> run() {
        align(old_, new_);
        pair_files();
        for (const auto& [a, b] : pairs_) same_file(old_.files[a], new_.files[b]);
        requirements();
        applications();
        version();
        gone();
        size();
        for (const std::string& line : options_.accepted.unused())
            add(Level::note, "accept", line, "", "this line matched nothing and can go");
        std::stable_sort(out_.begin(), out_.end(), [](const Finding& a, const Finding& b) { return a.level < b.level; });
        return std::move(out_);
    }

private:
    void add(Level level, std::string check, std::string path, std::string before, std::string now,
             std::string same = {}) {
        if (same.empty()) same = before + '\n' + now;
        for (Finding& f : out_)
            if (f.level == level && f.check == check && f.same == same && check != "gone") {
                f.also.push_back(std::move(path));
                return;
            }
        out_.push_back({level, std::move(check), std::move(path), std::move(before), std::move(now), {}, std::move(same), {}});
    }

    void lost(const std::string& check, const std::string& path, const std::string& accept_value,
              const std::string& before, const std::string& now) {
        add(options_.accepted.name(check, accept_value) ? Level::accepted : Level::lost, check, path, before, now);
    }

    // Same path first, then the same path with other version numbers in it,
    // then programs and libraries that moved to another folder.
    void pair_files() {
        std::map<size_t, size_t> to_new;
        std::set<size_t> taken;
        const auto match = [&](auto key, bool binaries_only, bool programs_only = false) {
            const auto wanted = [&](const File& f) { return (!binaries_only || f.is_binary()) && (!programs_only || f.binary.program); };
            std::map<std::string, std::vector<size_t>> a, b;
            for (size_t i = 0; i < old_.files.size(); ++i)
                if (!to_new.contains(i) && wanted(old_.files[i]))
                    a[key(old_.files[i].path)].push_back(i);
            for (size_t i = 0; i < new_.files.size(); ++i)
                if (!taken.contains(i) && wanted(new_.files[i]))
                    b[key(new_.files[i].path)].push_back(i);
            for (const auto& [name, list] : a)
                if (const auto it = b.find(name); list.size() == 1 && it != b.end() && it->second.size() == 1)
                    to_new[list[0]] = it->second[0], taken.insert(it->second[0]);
        };
        match([](const std::string& p) { return p; }, false);
        match(without_versions, false);
        match([](const std::string& p) { return without_versions(base_name(p)); }, true);
        match(without_python, true);
        // clang-14 became clang-15. A library with another number is another library.
        match([](const std::string& p) { return without_numbers(p); }, true, true);
        // Two programs given on their own belong together under any name.
        if (old_.files.size() == 1 && new_.files.size() == 1 && old_.files[0].is_binary() && new_.files[0].is_binary()) to_new[0] = 0;
        pairs_ = std::move(to_new);
    }

    void same_file(const File& a, const File& b) {
        const std::string& path = b.path;
        const bool started = (a.binary.program && a.binary.format != Format::pe) || !a.script.empty();
        if (started && a.entry->executable && !b.entry->executable && b.entry->link.empty() &&
            old_.source.knows_executable() && new_.source.knows_executable())
            lost("permission", path, path, "can be started", "not marked as executable");
        if (!a.error.empty()) {
            add(Level::unknown, "file", path, "the old copy could not be read: " + a.error, "");
            return;
        }
        if (a.entry->size && !b.entry->size && a.entry->link.empty() && b.entry->link.empty() && !a.is_binary())
            return lost("empty", path, path, std::to_string(a.entry->size) + " bytes", "empty");
        if (!a.is_binary()) {
            if (!b.error.empty()) add(Level::unknown, "file", path, "", "could not be read: " + b.error);
            return;
        }
        if (!b.entry->link.empty()) return;
        if (b.unsupported) return add(Level::unknown, "file", path, "", "could not be read: " + b.error);
        if (!b.error.empty()) return lost("damaged", path, path, "readable", b.error);
        if (a.binary.format != b.binary.format) {
            const std::string kind = a.binary.program ? "program for " : "library for ", was = kind + system_name(a.binary.format);
            if (!b.script.empty()) {
                // Every system has a shell. Any other interpreter is something new to install.
                const bool shell = b.script.ends_with("sh") || b.script.find("sh ") != std::string::npos;
                const std::string script = "script, " + b.script;
                return shell && a.binary.format != Format::pe ? add(Level::note, "damaged", path, was, script) : lost("damaged", path, path, was, script);
            }
            if (!b.is_binary()) return lost("damaged", path, path, was, "neither a program nor a library");
            const std::string now = (b.binary.program ? "program for " : "library for ") + std::string(system_name(b.binary.format));
            // The last release had one for the wrong system between its programs.
            const bool repaired = !old_.has_program(a.binary.format) && new_.has_program(b.binary.format);
            if (repaired) return add(Level::note, "damaged", path, was, now);
            return lost("damaged", path, path, was, now);
        }
        if (!b.binary.packed.empty())
            add(Level::unknown, "packed", path, "",
                b.binary.packed + (b.binary.packed_read ? " put other files inside, only what they need from the system was compared"
                                                        : " put other files inside, which were not read"));
        for (const std::string& arch : a.binary.arch)
            if (!b.binary.arch.contains(arch) && !b.binary.arch.contains("any") && (arch != "any" || b.binary.program)) {
                std::string now;
                for (const std::string& n : b.binary.arch) now += (now.empty() ? "" : ", ") + n;
                lost("arch", path, arch, arch, now);
            }
        if (b.binary.signature < a.binary.signature) {
            const auto name = [](Signature s) {
                return s == Signature::absent   ? "none"
                       : s == Signature::broken ? "points outside the file"
                       : s == Signature::ad_hoc ? "ad hoc, no certificate"
                                                : "signed";
            };
            // Only Apple's own processors insist on a signature without a certificate.
            if (a.binary.signature == Signature::ad_hoc && !b.binary.arch.contains("arm64"))
                add(Level::note, "signature", path, name(a.binary.signature), name(b.binary.signature));
            else
                lost("signature", path, path, name(a.binary.signature), name(b.binary.signature));
        } else if (b.binary.signature == Signature::present && a.binary.signature == Signature::present) {
            signer(path, a.binary, b.binary);
        }
    }

    // Shipped libraries often come signed by someone else, so there it is a note.
    void signer(const std::string& path, const Binary& a, const Binary& b) {
        const auto names = [](const Binary& binary) {
            std::string out;
            for (const auto& [id, name] : binary.signers) out += (out.empty() ? "" : ", ") + name;
            return out;
        };
        if (a.signers.contains("") || b.signers.contains("")) {
            const char* const why = "signed, but the certificate could not be read";
            add(Level::unknown, "signer", path, a.signers.contains("") ? why : names(a), b.signers.contains("") ? why : names(b));
            return;
        }
        if (std::ranges::equal(a.signers, b.signers, {}, &std::pair<const std::string, std::string>::first,
                               &std::pair<const std::string, std::string>::first))
            return;
        const std::string now = names(b);
        const Level level = !b.program                              ? Level::note
                            : options_.accepted.name("signer", now) ? Level::accepted
                                                                    : Level::lost;
        add(level, "signer", path, names(a), now);
    }

    std::map<std::string, Need> needs(const Side& side, const std::vector<size_t>& files) const {
        std::map<std::string, Need> out;
        const auto raise = [&](const std::string& key, Need need, size_t i) {
            Need& top = out[key];
            if (need.version <= top.version) return;
            if (i != files[0]) need.why += " in " + side.files[i].path;
            top = std::move(need);
        };
        for (const size_t i : files) {
            const Binary& b = side.files[i].binary;
            if (b.format == Format::pe) {
                raise("Windows", {vista, "nothing newer than Windows Vista", {}}, files[0]);
                if (b.program && *b.subsystem > vista)
                    raise("Windows", {*b.subsystem, "subsystem version in the PE header", {}}, i);
                for (const Import& f : b.imports)
                    if (const auto v = options_.windows.find(f); v && *v > vista && !side.ships(f.library))
                        raise("Windows", {*v, f.name + " from " + f.library, {}}, i);
            }
            for (const auto& [group, need] : b.needs) {
                const bool known = std::find(std::begin(groups), std::end(groups), group) != std::end(groups);
                if (!known && !group.starts_with("macOS")) continue;
                if (!need.library.empty() && side.ships(need.library)) continue;  // brings its own
                raise(group, need, i);
            }
        }
        return out;
    }

    void compare_needs(const std::string& path, const std::map<std::string, Need>& a,
                       const std::map<std::string, Need>& b, bool at_start) {
        for (const auto& [group, now] : b) {
            const auto it = a.find(group);
            if (it != a.end() && now.version <= it->second.version) continue;
            const bool macos = group.starts_with("macOS");
            if (it == a.end() && macos) continue;  // a new architecture
            const std::string before =
                it == a.end() ? "not needed" : to_string(it->second.version) + "  " + it->second.why;
            const std::string after = to_string(now.version) + "  " + now.why;
            const std::string check = macos ? "macos" : lower(group);
            // Many programs with one rise are one finding, whichever function shows it first.
            const std::string same = (it == a.end() ? "" : to_string(it->second.version)) + " to " + to_string(now.version);
            // For an application the Finder goes by its Info.plist, see applications().
            if (macos && (!at_start || group.ends_with(packed_later) || path.find(".app/Contents/") != std::string::npos)) {
                add(Level::note, "macos", path, before, after);
            } else if (!at_start) {
                add(Level::note, "plugin", path, group + " " + before, group + " " + after);
            } else {
                add(options_.accepted.version(check, now.version) ? Level::accepted : Level::lost, check, path, before,
                    after, same);
            }
        }
    }

    void requirements() {
        const bool programs = std::any_of(old_.files.begin(), old_.files.end(),
                                          [](const File& f) { return f.binary.program; });
        std::set<size_t> started;
        std::set<std::string> new_functions, new_libraries;
        std::map<std::string, std::string> absent_libraries;  // library -> file that loads it
        for (const auto& [a, b] : pairs_) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (!x.is_binary() || x.binary.format != y.binary.format) continue;
            if (programs && !x.binary.program) continue;
            const auto before = old_.loaded_with(a), now = new_.loaded_with(b);
            started.insert(now.begin(), now.end());
            compare_needs(y.path, needs(old_, before), needs(new_, now), true);
            new_names(before, now, new_functions, new_libraries, absent_libraries);
        }
        for (const auto& [a, b] : pairs_) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (started.contains(b) || !x.is_binary() || x.binary.format != y.binary.format) continue;
            compare_needs(y.path, needs(old_, {a}), needs(new_, {b}), false);
        }
        for (const auto& [name, user] : absent_libraries)
            lost("library", name, name, "not needed", user + " loads it at start, and it is neither here nor part of the system");
        for (const std::string& name : new_libraries) add(Level::note, "library", name, "", "newly needed, not in the release");
        if (!new_functions.empty()) {
            auto it = new_functions.begin();
            Finding f{Level::unknown, "windows", *it, "",
                      options_.windows.empty() ? "newly used, first Windows version unknown without --windows-table"
                                               : "newly used, not in the Windows table",
                      {}, {}, {}};
            f.also.assign(++it, new_functions.end());
            out_.push_back(std::move(f));
        }
    }

    // The Finder refuses to open an application on an older macOS than this.
    void applications() {
        for (const auto& [a, b] : pairs_) {
            const std::string& path = new_.files[b].path;
            if (!path.ends_with(".app/Contents/Info.plist")) continue;
            const char* const key = "LSMinimumSystemVersion";
            const auto before = plist_number(old_.text(a), key), now = plist_number(new_.text(b), key);
            if (!now || (before && !newer(*now, *before))) continue;
            const Level level = !before                                   ? Level::note  // the limit may be old and only new here
                                : options_.accepted.version("macos", *now) ? Level::accepted
                                                                           : Level::lost;
            add(level, "macos", path, before ? to_string(*before) + "  " + key : "not named", to_string(*now) + "  " + key);
        }
    }

    // 11.0 is not newer than 11.
    static bool newer(Version a, Version b) {
        a.resize(std::max(a.size(), b.size())), b.resize(a.size());
        return a > b;
    }

    // Functions and libraries from outside the release that the old one did not use.
    void new_names(const std::vector<size_t>& before, const std::vector<size_t>& now, std::set<std::string>& functions,
                   std::set<std::string>& libraries, std::map<std::string, std::string>& absent) const {
        std::set<std::string> known_functions, known_libraries;
        std::set<int> studios;  // Visual Studio runtimes the user had to have already
        for (const size_t i : before) {
            const Binary& b = old_.files[i].binary;
            for (const Import& f : b.imports) known_functions.insert(f.name);
            for (const std::string& l : b.libraries) {
                known_libraries.insert(lower(base_name(l)));
                if (!old_.ships(l)) studios.insert(visual_studio(lower(base_name(l))));
            }
        }
        for (const size_t i : now) {
            const Binary& b = new_.files[i].binary;
            for (const Import& f : b.imports)
                if (!known_functions.contains(f.name) && !new_.ships(f.library) && !c_runtime(f.library) &&
                    !options_.windows.find(f))
                    functions.insert(f.name + " (" + f.library + ")");
            for (const std::string& l : b.libraries) {
                const std::string name = lower(base_name(l));
                if (known_libraries.contains(name) || new_.ships(name) || part_of_glibc(name)) continue;
                if (never_in_system(b.format, l) && !studios.contains(visual_studio(name) ? visual_studio(name) : -1)) {
                    absent.emplace(l, new_.files[i].path);
                    continue;
                }
                if (b.format == Format::macho) continue;
                if (name.starts_with("api-ms-win-") || options_.windows.has_library(name)) continue;
                libraries.insert(l);
            }
        }
    }

    void version() {
        if (options_.main.empty())
            if (const auto was = old_.image_version(), now = new_.image_version();
                // One project had 23.11.4 there in every release.
                was && now && (options_.old_version.empty() || build_of(*was, *parse_version(options_.old_version)))) {
                if (*now <= *was)
                    lost("version", "(AppImage)", "AppImage", "X-AppImage-Version " + to_string(*was), "X-AppImage-Version " + to_string(*now));
                return;
            }
        std::vector<std::pair<size_t, size_t>> found;
        for (const auto& pair : pairs_) {
            const File& f = new_.files[pair.second];
            if (!old_.files[pair.first].binary.program || f.entry->opened) continue;
            const std::string& path = f.path;
            if (options_.main.empty() || without_versions(path) == without_versions(options_.main) ||
                without_versions(base_name(path)) == without_versions(options_.main))
                found.push_back(pair);
        }
        if (found.empty() && options_.main.empty()) return;
        if (found.size() > 1 && options_.main.empty()) {
            // tool.exe is the main program of tool-1.5-windows.zip.
            auto named = found;
            std::erase_if(named, [&](const auto& pair) { return !called_like(new_.files[pair.second].path, options_.name); });
            if (named.size() == 1) found = std::move(named);
        }
        if (found.size() != 1) {
            add(Level::unknown, "version", options_.main.empty() ? "(release)" : options_.main, "",
                found.empty() ? "not a program in both releases" : "several programs, name one with --main");
            return;
        }
        const File &a = old_.files[found[0].first], &b = new_.files[found[0].second];
        const Version none{0, 0, 0, 0};
        const auto &was_field = a.binary.file_version, &now_field = b.binary.file_version;
        // Some projects never touch the field. It stays the same and differs
        // from the number of the release, so it says nothing.
        const bool unused = was_field && now_field == was_field && !options_.old_version.empty() &&
                            !build_of(*was_field, *parse_version(options_.old_version));
        if (was_field && *was_field != none && !unused) {
            const auto& now = now_field;
            if (!now || *now <= *a.binary.file_version)
                lost("version", b.path, b.path, to_string(*a.binary.file_version), now ? to_string(*now) : "none");
            return;
        }
        const std::string plist_a = old_.plist(a), plist_b = new_.plist(b);
        if (const auto was = plist_version(plist_a)) {
            const auto now = plist_version(plist_b);
            if (!now && plist_b.find("CFBundleShortVersionString") != std::string::npos)
                add(Level::unknown, "version", b.path, "Info.plist " + shown(*was), "Info.plist without a number");
            else if (!now || *now <= *was)
                lost("version", b.path, b.path, "Info.plist " + shown(*was), now ? "Info.plist " + shown(*now) : "none");
            return;
        }
        version_text(b.path, old_.text(found[0].first) + '\n' + plist_a, new_.text(found[0].second) + '\n' + plist_b);
    }

    static std::string shown(const std::pair<Version, Version>& v) {
        return to_string(v.first) + (v.second.empty() ? "" : " (" + to_string(v.second) + ")");
    }

    // 1.4.0.77 is a build of 1.4.
    static bool build_of(Version field, const Version& release) {
        field.resize(release.size());
        return field == release;
    }

    static bool called_like(const std::string& path, const std::string& release) {
        std::string name = lower(base_name(path));
        if (name.ends_with(".exe")) name.resize(name.size() - 4);
        const std::string all = lower(release);
        return all.starts_with(name) && (all.size() == name.size() || !std::isalnum(static_cast<unsigned char>(all[name.size()])));
    }

    // Most programs can print their version, so it is somewhere inside as text.
    // The release names say which number to expect.
    void version_text(const std::string& path, const std::string& a, const std::string& b) {
        const std::string &was = options_.old_version, &now = options_.new_version;
        const auto unknown = [&](const std::string& why) { add(Level::unknown, "version", path, "", why); };
        if (was.empty() || now.empty())
            return unknown("no version field inside, and the names of the releases do not say which number to look for");
        if (was == now) return unknown("no version field inside, and both releases are called " + now);
        // "4.8" turns up in any large file by chance.
        if (std::count(now.begin(), now.end(), '.') < 2 || std::count(was.begin(), was.end(), '.') < 2)
            return unknown("no version field inside, and " + now + " is too short to search for");
        const auto places = find_version(a, was);
        if (places.empty()) return unknown("no version field inside, and the old program does not contain " + was);
        // Libraries inside a program have versions too, so look at the text in
        // front of the number as well.
        const auto same_place = [&](const std::vector<size_t>& found) {
            for (const size_t at : found)
                for (const size_t before : places) {
                    size_t same = 0;
                    while (same < 12 && same < at && same < before && b[at - 1 - same] == a[before - 1 - same]) ++same;
                    if (same == 12) return true;
                }
            return false;
        };
        const auto risen = find_version(b, now);
        const bool leftover = same_place(find_version(b, was));
        if (!risen.empty() && (!leftover || same_place(risen))) return;
        if (!risen.empty()) return unknown("contains both " + was + " and " + now);
        if (leftover) return lost("version", path, path, "contains " + was, "still contains " + was + ", not " + now);
        unknown("the new program does not contain " + now);
    }

    void gone() {
        // Who loads each old library at start, before and now.
        std::set<size_t> was_loaded;
        std::map<size_t, std::string> still_loaded;
        std::map<std::string, std::string> refers;  // name -> file of the new release
        std::set<std::string> referred, shipped;
        std::set<Format> kinds;
        bool known = true;
        for (const File& f : old_.files) {
            for (const std::string& name : f.binary.libraries)
                if (const auto i = old_.library(f, name)) was_loaded.insert(*i);
            referred.insert(f.binary.references.begin(), f.binary.references.end());
        }
        for (const File& f : new_.files)
            for (const std::string& name : f.binary.references) refers.emplace(name, f.path);
        for (const File& f : new_.files) {
            for (const std::string& name : f.binary.libraries)
                if (const auto i = old_.library(f, name)) {
                    const auto now = new_.library(f, name);
                    // Windows looks next to the program and not in other folders.
                    const bool too_far = now && f.binary.format == Format::pe && folder(old_.files[*i].path) == folder(f.path) &&
                                         folder(new_.files[*now].path) != folder(f.path);
                    if (!now || too_far) still_loaded.emplace(*i, f.path);
                }
            known = known && f.binary.references_known;
            if (f.is_binary()) shipped.insert(plain_library(f.path)), kinds.insert(f.binary.format);
        }

        std::set<size_t> taken;
        for (const auto& [a, b] : pairs_) taken.insert(b);

        std::vector<std::string> files, unused, runtime;
        std::map<Format, std::vector<std::string>> systems;  // nothing left for these
        bool runtime_loaded = false;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (pairs_.contains(i)) continue;
            const std::string &path = f.path, plain = plain_library(path);
            const auto user_at_start = still_loaded.find(i);
            if (!f.is_binary() || (user_at_start == still_loaded.end() && moved(f, taken)))
                files.push_back(path);
            else if (!kinds.empty() && !kinds.contains(f.binary.format) &&
                     (old_.has_program(f.binary.format) || std::none_of(old_.files.begin(), old_.files.end(), [](const File& x) { return x.binary.program; })))
                systems[f.binary.format].push_back(path);
            else if (part_of_windows_10(lower(base_name(path))))
                runtime.push_back(path), runtime_loaded |= still_loaded.contains(i);
            else if (user_at_start != still_loaded.end())
                lost("gone", path, path, "library", "not in the new release, but " + user_at_start->second + " loads it at start");
            else if (!f.binary.program && was_loaded.contains(i))
                unused.push_back(path);
            else if (shipped.contains(plain))  // the same name for another system or processor
                lost("gone", path, path, f.binary.program ? "program" : "library", "not in the new release");
            else if (const auto user = refers.find(plain); user != refers.end())
                lost("gone", path, path, "library", "not in the new release, but " + user->second + " refers to it");
            else if (!f.binary.program && known && referred.contains(plain))
                unused.push_back(path);
            else
                lost("gone", path, path, f.binary.program ? "program" : "library", "not in the new release");
        }
        for (const auto& [format, list] : systems) {
            const std::string system = system_name(format);
            lost("system", list[0], system, std::to_string(list.size()) + " for " + system, "none for " + system);
            out_.back().also.assign(list.begin() + 1, list.end());
        }
        shorten_gone();
        if (!runtime_loaded) {
            unused.insert(unused.end(), runtime.begin(), runtime.end());
        } else {
            const std::string now = "not in the new release, only Windows 10 and newer always have it";
            lost("gone", runtime[0], "ucrt", "C runtime of Windows", now);
            out_.back().also.assign(runtime.begin() + 1, runtime.end());
        }
        list("files", files, "not at the same place in the new release");
        list("unused", unused, "no longer in the release, and nothing there loads or mentions it");
    }

    // When a whole folder of programs goes away, one finding says it better than fifty.
    void shorten_gone() {
        const auto group = [](const Finding& f) { return folder(f.path) + '\n' + std::to_string(static_cast<int>(f.level)) + f.before + f.now; };
        std::map<std::string, std::vector<size_t>> by_folder;
        for (size_t i = 0; i < out_.size(); ++i)
            if (out_[i].check == "gone") by_folder[group(out_[i])].push_back(i);
        std::set<size_t> merged;
        for (const auto& [key, list] : by_folder) {
            if (list.size() <= 5) continue;
            for (size_t i = 1; i < list.size(); ++i) out_[list[0]].also.push_back(out_[list[i]].path), merged.insert(list[i]);
        }
        size_t at = 0;
        std::erase_if(out_, [&](const Finding&) { return merged.contains(at++); });
    }

    // The same name in another folder or with another number, as libdemo.so.2 for
    // libdemo.so.1, and not the counterpart of another old file. Settings and copies for other processors often share the name.
    bool moved(const File& old, const std::set<size_t>& taken) const {
        for (size_t i = 0; i < new_.files.size(); ++i) {
            const Binary& b = new_.files[i].binary;
            if (!taken.contains(i) && b.format == old.binary.format &&
                plain_library(new_.files[i].path) == plain_library(old.path) &&
                (b.arch.contains("any") || std::ranges::includes(b.arch, old.binary.arch)))
                return true;
        }
        return false;
    }

    void list(const std::string& check, const std::vector<std::string>& files, const std::string& text) {
        if (files.empty()) return;
        out_.push_back({Level::note, check, files[0], "", text, {files.begin() + 1, files.end()}, {}, {}});
    }

    static std::string bytes(uint64_t count) {
        char text[32];
        const bool small = count < 1'000'000;
        std::snprintf(text, sizeof text, small ? "%.1f kB" : "%.1f MB", static_cast<double>(count) / (small ? 1e3 : 1e6));
        return text;
    }

    void size() {
        if (!old_.total) return;
        const double ratio = static_cast<double>(new_.total) / static_cast<double>(old_.total);
        if (ratio <= 1.25 && ratio >= 0.8) return;
        char text[64];
        std::snprintf(text, sizeof text, "%s, %.2f times the old size", bytes(new_.total).c_str(), ratio);
        add(Level::note, "size", "(release)", bytes(old_.total), text);
    }

    Side old_, new_;
    Options& options_;
    std::map<size_t, size_t> pairs_;
    std::vector<Finding> out_;
};

}  // namespace

std::string without_versions(const std::string& path) {
    const auto digit = [&](size_t i) { return i < path.size() && path[i] >= '0' && path[i] <= '9'; };
    std::string out;
    for (size_t i = 0; i < path.size();) {
        if (!digit(i)) {
            out += path[i++];
            continue;
        }
        size_t end = i;
        int parts = 0;
        for (;;) {
            while (digit(end)) ++end;
            ++parts;
            if (end >= path.size() || path[end] != '.' || !digit(end + 1)) break;
            ++end;
        }
        out += parts > 1 ? "#" : path.substr(i, end - i);
        i = end;
    }
    return out;
}

std::string version_in(const std::string& name) {
    std::string found;
    for (size_t i = 0; i < name.size();) {
        size_t end = i;
        while (end < name.size() && (std::isdigit(static_cast<unsigned char>(name[end])) || name[end] == '.')) ++end;
        std::string piece = name.substr(i, end - i);
        while (!piece.empty() && piece.back() == '.') piece.pop_back();
        if (piece.find('.') != std::string::npos && parse_version(piece)) {
            if (!found.empty() && found != piece) return {};
            found = piece;
        }
        i = end == i ? i + 1 : end;
    }
    return found;
}

std::vector<size_t> find_version(const std::string& text, const std::string& version) {
    const auto digit = [&](size_t i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
    std::vector<size_t> out;
    if (version.empty()) return out;
    for (size_t at = text.find(version); at != std::string::npos; at = text.find(version, at + 1)) {
        const size_t end = at + version.size();
        if (digit(end) || (end < text.size() && text[end] == '.' && digit(end + 1))) continue;
        if (at && (digit(at - 1) || (text[at - 1] == '.' && at > 1 && digit(at - 2)))) continue;
        out.push_back(at);
        if (out.size() == 1000) break;
    }
    return out;
}

std::optional<Version> plist_number(const std::string& text, const std::string& key) {
    const size_t at = text.find("<key>" + key + "</key>");
    if (at == std::string::npos) return std::nullopt;
    const size_t from = text.find("<string>", at), to = text.find("</string>", at);
    if (from == std::string::npos || to == std::string::npos || to < from || from - at > key.size() + 64)
        return std::nullopt;
    const std::string found = text.substr(from + 8, to - from - 8);
    std::string number = found.substr(0, found.find_first_not_of("0123456789."));
    if (number.ends_with('.')) number.pop_back();
    return parse_version(number);
}

std::optional<std::pair<Version, Version>> plist_version(const std::string& text) {
    const auto shown = plist_number(text, "CFBundleShortVersionString");
    if (!shown) return std::nullopt;
    return std::pair(*shown, plist_number(text, "CFBundleVersion").value_or(Version{}));
}

WindowsTable::WindowsTable(std::istream& in) {
    int number = 0;
    for (std::string line; std::getline(in, line);) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        const auto version = b == std::string::npos ? std::nullopt : parse_version(line.substr(b + 1));
        if (!version) throw Damaged("line " + std::to_string(number) + " is not function, library, version");
        const std::string library = lower(line.substr(a + 1, b - a - 1));
        libraries_.insert(library);
        versions_[line.substr(0, a) + '\t' + library] = *version;
    }
}

std::optional<Version> WindowsTable::find(const Import& f) const {
    const auto it = versions_.find(f.name + '\t' + f.library);
    return it == versions_.end() ? std::nullopt : std::optional(it->second);
}

Accepted::Accepted(std::istream& in) {
    static const std::set<std::string> versions{"windows", "glibc", "glibcxx", "cxxabi", "macos"};
    static const std::set<std::string> names{"arch", "signature", "signer", "system", "permission", "empty", "gone", "library", "version", "damaged"};
    int number = 0;
    for (std::string text; std::getline(in, text);) {
        ++number;
        while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t')) text.pop_back();
        if (text.empty() || text[0] == '#') continue;
        const size_t space = text.find(' ');
        Line line{lower(text.substr(0, space)), space == std::string::npos ? "" : text.substr(space + 1)};
        const bool good = versions.contains(line.check) ? parse_version(line.value).has_value()
                                                        : names.contains(line.check) && !line.value.empty();
        if (!good) throw Damaged("line " + std::to_string(number) + ": \"" + text + "\" is not understood");
        lines_.push_back(std::move(line));
    }
}

bool Accepted::version(const std::string& check, const Version& now) {
    bool found = false;
    for (Line& l : lines_)
        if (l.check == check && now <= *parse_version(l.value)) l.used = found = true;
    return found;
}

bool Accepted::name(const std::string& check, const std::string& value) {
    bool found = false;
    for (Line& l : lines_)
        // "gone bin/" stands for everything in that folder.
        if (l.check == check && (without_versions(l.value) == without_versions(value) ||
                                 (l.value.ends_with('/') && without_versions(value).starts_with(without_versions(l.value)))))
            l.used = found = true;
    return found;
}

std::vector<std::string> Accepted::unused() const {
    std::vector<std::string> out;
    for (const Line& l : lines_)
        if (!l.used) out.push_back(l.check + " " + l.value);
    return out;
}

void mention(std::vector<Finding>& findings, std::istream& notes) {
    std::vector<std::pair<std::string, std::string>> lines;  // as written, and in lower case
    for (std::string line; std::getline(notes, line);) {
        const size_t from = line.find_first_not_of(" \t#*-"), to = line.find_last_not_of(" \t\r");
        if (from != std::string::npos && to >= from) lines.emplace_back(line.substr(from, to - from + 1), lower(line));
    }
    const auto find = [&](const std::string& word, bool leaving) -> const std::string* {
        const auto part = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        for (const auto& [line, small] : lines) {
            // Most lines about a file are about work on it, not about its end.
            static const char* const ends[] = {"remov", "renam", "drop", "delet", "replac", "embed", "static", "unused", "no longer", "move"};
            if (leaving && std::none_of(std::begin(ends), std::end(ends), [&](const char* e) { return small.find(e) != std::string::npos; }))
                continue;
            for (size_t at = small.find(word); at != std::string::npos; at = small.find(word, at + 1))
                if ((at == 0 || !part(small[at - 1])) && (at + word.size() == small.size() || !part(small[at + word.size()])))
                    return &line;
        }
        return nullptr;
    };
    for (Finding& f : findings) {
        if (f.level != Level::lost && f.level != Level::accepted) continue;
        std::vector<std::string> words;
        const bool file = f.check == "gone" || f.check == "empty";
        if (file) {
            for (size_t i = 0; i <= f.also.size(); ++i) {
                const std::string name = lower(base_name(i ? f.also[i - 1] : f.path));
                words.push_back(name);
                // Short names without an ending are too often ordinary words.
                if (const std::string stem = name.substr(0, name.rfind('.')); stem.size() > 5) words.push_back(stem);
            }
        } else if (f.check == "windows" || f.check == "macos") {
            for (const char* number : {"7", "8", "8.1", "10", "11", "12", "13", "14", "15", "26"}) words.push_back(f.check + " " + number);
        } else if (f.check == "glibc" || f.check == "glibcxx" || f.check == "cxxabi") {
            words = {"glibc", "libstdc++", "glibcxx"};
        } else if (f.check == "signature" || f.check == "signer") {
            words = {"code signing", "code signature", "authenticode", "signed", "unsigned", "certificate"};
            if (f.check == "signer") words.push_back(lower(f.now));
        } else if (f.check == "library") {
            words = {lower(base_name(f.path))};
        } else if (f.check == "arch") {
            words = {lower(f.before), "universal", "32-bit", "intel"};
        } else if (f.check == "system") {
            words = {lower(f.now.substr(f.now.rfind(' ') + 1))};
        }
        for (const std::string& word : words)
            if (const std::string* line = word.empty() ? nullptr : find(word, file)) {
                f.mentioned = *line;
                break;
            }
    }
}

std::vector<Finding> compare(const Release& before, const Release& now, Options& options) {
    return Comparison(before, now, options).run();
}

}  // namespace rsb
