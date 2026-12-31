// SPDX-License-Identifier: GPL-3.0-or-later
#include "packages.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <optional>
#include <regex>

namespace fs = std::filesystem;

namespace rsb {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

std::string utf8(const fs::path& p) {
    const std::u8string s = p.generic_u8string();
    return {s.begin(), s.end()};
}

bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool digit(char c) { return c >= '0' && c <= '9'; }

bool ends(const std::string& name, std::initializer_list<const char*> all) {
    return std::any_of(all.begin(), all.end(), [&](const char* end) { return name.ends_with(end); });
}

// Whether one of the words is in the name with no letter next to it, as "win" in "tool-win.zip" but not in "darwin".
bool word(const std::string& name, std::initializer_list<const char*> words, bool digits_too = false) {
    return std::any_of(words.begin(), words.end(), [&](const std::string w) {
        for (size_t at = name.find(w); at != std::string::npos; at = name.find(w, at + 1)) {
            const size_t end = at + w.size();
            const auto free = [&](char c) { return !letter(c) && !(digits_too && digit(c)); };
            if ((at == 0 || free(name[at - 1])) && (end == name.size() || free(name[end]))) return true;
        }
        return false;
    });
}

bool has(const std::string& name, std::initializer_list<const char*> parts) {
    return std::any_of(parts.begin(), parts.end(), [&](const char* part) { return name.find(part) != std::string::npos; });
}

struct File {
    std::string name;  // unique in its release
    fs::path path;
    Kind kind = Kind::other;
    std::set<std::string> targets{};
};

// All files, also in the folders right inside, which is how the runners of GitHub hand over the results of several jobs.
std::vector<File> list(const fs::path& root, std::vector<std::string>& links) {
    std::map<std::string, std::vector<fs::path>> found;
    size_t count = 0;
    const auto look = [&](const auto& self, const fs::path& folder, bool deeper) -> void {
        for (const auto& item : fs::directory_iterator(folder)) {
            if (++count > 10'000) throw Damaged("has more than 10000 files, which is no folder with the packages of a release");
            if (item.is_symlink())
                links.push_back(utf8(item.path().lexically_relative(root)));
            else if (item.is_directory() && deeper)
                self(self, item.path(), false);
            else if (item.is_directory())
                throw Damaged(utf8(item.path().lexically_relative(root)) + " is a folder. With --packages every file is one package, so do not unpack them");
            else if (item.is_regular_file())
                found[utf8(item.path().filename())].push_back(item.path());
        }
    };
    look(look, root, true);
    std::vector<File> out;
    for (const auto& [name, paths] : found)
        for (const fs::path& path : paths) out.push_back({paths.size() == 1 ? name : utf8(path.lexically_relative(root)), path, kind_of(name)});
    std::sort(out.begin(), out.end(), [](const File& a, const File& b) { return a.name < b.name; });
    std::sort(links.begin(), links.end());
    return out;
}

std::string show(const std::set<std::string>& targets) {
    std::string out;
    for (const std::string& t : targets) out += (out.empty() ? "" : ", ") + t;
    return out;
}

std::string system_of(const std::string& target) { return target.substr(0, target.find(' ')); }

// A package for a system without a processor in its name could be for any of them.
bool covers(const std::string& a, const std::string& b) {
    return a == b || (system_of(a) == system_of(b) && (a.find(' ') == std::string::npos || b.find(' ') == std::string::npos));
}

// What the programs inside are for, when the name does not say all of it.
std::set<std::string> look_inside(const Release& release, const std::set<std::string>& named) {
    if (!named.empty() && std::all_of(named.begin(), named.end(), [](const std::string& t) { return t.find(' ') != std::string::npos; })) return named;
    std::set<std::string> out;
    for (size_t i = 0; i < release.entries().size(); ++i) {
        const Entry& e = release.entries()[i];
        if (!e.link.empty() || e.same != no_entry) continue;
        try {
            if (!looks_like_binary(Bytes(release.read(i, 4)))) continue;
            const auto data = release.read(i);
            const Binary b = read_binary(Bytes(data), false);
            if (b.format == Format::none) continue;
            const std::string system = b.format == Format::pe ? "Windows" : b.format == Format::macho ? "macOS" : "Linux";
            for (std::string arch : b.arch) {
                if (arch == "any") continue;
                if (arch == "x64") arch = "x86_64";
                if (arch == "arm64") arch = "aarch64";
                out.insert(system + ' ' + arch);
            }
        } catch (const Damaged&) {  // the comparison says so
        }
    }
    if (named.empty()) return out;
    // A package can bring files for other systems. The name says which one it is for.
    std::erase_if(out, [&](const std::string& t) { return std::none_of(named.begin(), named.end(), [&](const std::string& n) { return system_of(n) == system_of(t); }); });
    return out.empty() ? named : out;
}

// name -> hash, from a file in one of the usual forms.
std::map<std::string, std::string> read_sums(const File& file) {
    std::ifstream in(file.path, std::ios::binary);
    std::map<std::string, std::string> out;
    std::string text(4 << 20, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(in.gcount()));
    const auto hash_at = [&](const std::string& line, size_t at) {
        return at + 64 <= line.size() && std::all_of(line.begin() + static_cast<std::ptrdiff_t>(at), line.begin() + static_cast<std::ptrdiff_t>(at + 64), [](unsigned char c) { return std::isxdigit(c); }) &&
               (at + 64 == line.size() || !std::isxdigit(static_cast<unsigned char>(line[at + 64])));
    };
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        std::string name, hash;
        if (hash_at(line, 0)) {  // "hash  name" or "hash *name", or only the hash
            hash = line.substr(0, 64);
            const size_t from = line.find_first_not_of(" \t*", 64);
            if (from != std::string::npos) name = line.substr(from);
        } else if (line.starts_with("SHA256 (") && line.rfind(") = ") != std::string::npos && hash_at(line, line.rfind(") = ") + 4)) {
            const size_t close = line.rfind(") = ");
            hash = line.substr(close + 4, 64), name = line.substr(8, close - 8);
        } else {
            continue;
        }
        name = name.substr(name.find_last_of("/\\") + 1);
        if (name.empty()) name = file.name.substr(0, file.name.rfind('.'));
        out[name] = lower(hash);
    }
    return out;
}

class Packages {
public:
    Packages(const fs::path& before, const fs::path& now, Options& options, PackageCount& count) : options_(options), count_(count) {
        roots_[0] = before, roots_[1] = now;
        const bool given = !options_.old_version.empty() || !options_.new_version.empty();
        for (size_t side = 0; side < 2; ++side) {
            try {
                files_[side] = list(roots_[side], links_[side]);
            } catch (const Damaged& e) {
                throw Damaged(utf8(roots_[side]) + ": " + e.what());
            }
            if (std::none_of(files_[side].begin(), files_[side].end(), [](const File& f) { return f.kind == Kind::package; }))
                throw Damaged(utf8(roots_[side]) + ": has no packages");
            std::vector<std::string> names;
            for (File& f : files_[side])
                if (f.kind == Kind::package) names.push_back(f.name), f.targets = targets_of(f.name);
            std::string& version = side ? options_.new_version : options_.old_version;
            if (version.empty()) version = common_version(names);
        }
        // A number that stays is the one of a system, as in "tool-glibc2.17.zip".
        if (!given && options_.old_version == options_.new_version) options_.old_version.clear(), options_.new_version.clear();
    }

    std::vector<Finding> run() {
        for (const std::string& name : links_[1]) add(Level::unknown, "package", name, "", "a link, which is not followed");
        match();
        const bool strict = options_.strict;
        const std::string old_version = options_.old_version, new_version = options_.new_version;
        for (const auto& [a, b] : pairs_) {
            if (files_[1][b].kind != Kind::package) continue;
            ++count_.compared;
            pair(files_[0][a], files_[1][b]);
            options_.old_version = old_version, options_.new_version = new_version;
        }
        missing();
        checksums();
        for (const std::string& line : options_.accepted.unused()) add(Level::note, "accept", line, "", "this line matched nothing and can go");
        if (strict)
            for (Finding& f : out_)
                if (f.level == Level::warning) f.level = Level::lost;
        std::stable_sort(out_.begin(), out_.end(), [](const Finding& a, const Finding& b) { return a.level < b.level; });
        return std::move(out_);
    }

private:
    void add(Level level, std::string check, std::string path, std::string before, std::string now) {
        out_.push_back({level, std::move(check), std::move(path), std::move(before), std::move(now), {}, {}, {}, {}});
    }
    void lost(Level level, const std::string& check, const std::string& path, const std::string& before, const std::string& now,
              const std::set<std::string>& also_accept = {}) {
        bool accepted = options_.accepted.name(check, path);
        // "package Linux aarch64" stands for all packages for that processor.
        if (!also_accept.empty() && std::all_of(also_accept.begin(), also_accept.end(), [&](const std::string& t) { return options_.accepted.name(check, t) || options_.accepted.name(check, system_of(t)); }))
            accepted = true;
        add(accepted ? Level::accepted : level, check, path, before, now);
    }

    // Each step only takes what fits exactly one file on both sides.
    template <class Key>
    void match_by(Key key) {
        std::map<std::string, std::vector<size_t>> found[2];
        for (size_t side = 0; side < 2; ++side)
            for (size_t i = 0; i < files_[side].size(); ++i)
                if (!(side ? taken_new_ : taken_old_).contains(i))
                    if (const std::string k = key(files_[side][i], side); !k.empty()) found[side][std::to_string(static_cast<int>(files_[side][i].kind)) + k].push_back(i);
        for (const auto& [k, a] : found[0]) {
            const auto b = found[1].find(k);
            if (b == found[1].end() || a.size() != 1 || b->second.size() != 1) continue;
            pairs_.emplace_back(a[0], b->second[0]);
            taken_old_.insert(a[0]), taken_new_.insert(b->second[0]);
        }
    }

    static std::string ending(const std::string& name) {
        static const char* const doubles[] = {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tar.lz", ".tar.br"};
        const std::string small = lower(name);
        for (const char* d : doubles)
            if (small.ends_with(d)) return d;
        const size_t dot = small.rfind('.');
        return dot == std::string::npos || small.size() - dot > 10 || !std::any_of(small.begin() + static_cast<std::ptrdiff_t>(dot), small.end(), letter) ? "" : small.substr(dot);
    }

    // Programs built with musl run where glibc is too old or missing, so the two are different packages.
    static std::string libc(const std::string& small) { return small.find("musl") != std::string::npos ? "musl" : ""; }

    void match() {
        match_by([&](const File& f, size_t side) { return package_key(f.name, side ? options_.new_version : options_.old_version); });
        match_by([](const File& f, size_t) { return without_versions(lower(f.name)); });
        // Build numbers, dates and the like.
        match_by([](const File& f, size_t) {
            std::string out;
            const std::string small = without_versions(lower(f.name));
            for (size_t i = 0; i < small.size();) {
                size_t end = i;
                while (end < small.size() && digit(small[end])) ++end;
                if (end - i >= 4)
                    out += '#', i = end;
                else
                    out += small[i++];
            }
            return out;
        });
        // Wheels for Python say in their names which systems they fit, often several and in any order.
        const size_t wheels = pairs_.size();
        match_by([](const File& f, size_t) {
            std::vector<std::string> parts;
            const std::string small = lower(f.name);
            for (size_t at = 0; at <= small.size();) {
                const size_t end = std::min(small.find('-', at), small.size());
                parts.push_back(small.substr(at, end - at)), at = end + 1;
            }
            if (!small.ends_with(".whl") || parts.size() < 5 || f.targets.empty()) return std::string{};
            return parts[parts.size() - 3] + parts[parts.size() - 2] + libc(small) + show(f.targets);
        });
        const std::set<std::pair<size_t, size_t>> same_wheel(pairs_.begin() + static_cast<std::ptrdiff_t>(wheels), pairs_.end());
        // A new name for the only package of its kind.
        match_by([](const File& f, size_t) {
            return f.kind != Kind::package || f.targets.empty() || f.name.ends_with(".whl") ? "" : show(f.targets) + libc(lower(f.name)) + ending(f.name);
        });
        std::sort(pairs_.begin(), pairs_.end());
        for (const auto& [a, b] : pairs_) {
            if (same_wheel.contains({a, b})) continue;
            const File &x = files_[0][a], &y = files_[1][b];
            if (package_key(x.name, options_.old_version) != package_key(y.name, options_.new_version) && without_versions(lower(x.name)) != without_versions(lower(y.name)))
                add(Level::note, "name", y.name, x.name, "a new name. Links and scripts that use the old one no longer work");
        }
        for (size_t i = 0; i < files_[1].size(); ++i)
            if (!taken_new_.contains(i) && files_[1][i].kind == Kind::package) ++count_.added;
    }

    // Opens a package, or says why that is not possible.
    static std::unique_ptr<Release> open(const File& f, std::string& problem, bool& broken) {
        try {
            auto release = open_release(f.path);
            if (!release->entries().empty()) return release;
            problem = "has no files", broken = true;
        } catch (const Unsupported& e) {
            problem = e.what();
        } catch (const Damaged& e) {
            problem = e.what();
            broken = ends(lower(f.name), {".zip", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".whl", ".nupkg", ".vsix", ".jar", ".exe", ".dll", ".so", ".dylib"});
        }
        return nullptr;
    }

    void pair(File& x, File& y) {
        const uint64_t before = fs::file_size(x.path), now = fs::file_size(y.path);
        if (now == 0 && before != 0) return lost(Level::lost, "empty", y.name, std::to_string(before) + " bytes", "0 bytes");
        std::string problem[2];
        bool broken[2]{};
        const auto a = open(x, problem[0], broken[0]);
        const auto b = open(y, problem[1], broken[1]);
        if (a) x.targets = look_inside(*a, x.targets);
        if (b) y.targets = look_inside(*b, y.targets);
        if (!b && broken[1] && a) return lost(Level::lost, "damaged", y.name, "could be read", problem[1]);
        if (!a || !b) return add(Level::unknown, "package", b ? x.name : y.name, "", "could not be opened: " + problem[b ? 0 : 1]);
        // The number of the release is only right for packages that have it. A plugin can have its own.
        const std::string own[2] = {version_in(x.name), version_in(y.name)};
        if (!own[0].empty() && !own[1].empty() && own[0] != own[1]) options_.old_version = own[0], options_.new_version = own[1];
        options_.name = y.name;
        for (Finding& f : compare(*a, *b, options_)) {
            if (f.check == "accept") continue;  // another package can need the line
            f.package = y.name;
            out_.push_back(std::move(f));
        }
    }

    void missing() {
        std::set<std::string> there;
        std::map<std::string, std::string> example;
        for (File& f : files_[1]) {
            if (f.kind != Kind::package) continue;
            if (f.targets.empty()) inside(f);
            for (const std::string& t : f.targets) there.insert(t), example.emplace(t, f.name);
        }
        std::map<std::string, size_t> known;  // the same reason is one finding
        for (size_t i = 0; i < files_[0].size(); ++i) {
            if (taken_old_.contains(i)) continue;
            File& f = files_[0][i];
            if (f.kind != Kind::package) {
                const bool sum = f.kind == Kind::checksum, update = f.kind == Kind::update;
                // The checksum of a package that is gone is no news.
                const bool alone = sum && std::none_of(files_[0].begin(), files_[0].end(), [&](const File& g) {
                    const size_t at = static_cast<size_t>(&g - files_[0].data());
                    return &g != &f && f.name.starts_with(g.name + '.') && !taken_old_.contains(at);
                });
                if (sum && !alone) continue;
                once(known, sum || update ? Level::warning : Level::note, f, sum ? "a checksum or signature" : update ? "read by programs that update themselves" : "a file",
                     "not in the new release", {});
                continue;
            }
            ++count_.missing;
            if (f.targets.empty() || std::any_of(f.targets.begin(), f.targets.end(), [](const std::string& t) { return t.find(' ') == std::string::npos; })) inside(f);
            std::set<std::string> gone;
            std::string other;
            for (const std::string& t : f.targets) {
                const auto by = std::find_if(there.begin(), there.end(), [&](const std::string& n) { return covers(n, t); });
                if (by == there.end())
                    gone.insert(t);
                else
                    other = example.at(*by);
            }
            if (!gone.empty())
                once(known, Level::lost, f, "a package for " + show(f.targets), "the new release has none for " + show(gone), gone);
            else if (!other.empty())
                once(known, Level::warning, f, "a package for " + show(f.targets), "not in the new release. Another one for it is there, such as " + other, {});
            else
                once(known, Level::warning, f, "a package", "not in the new release", {});
        }
    }

    void inside(File& f) {
        std::string problem;
        bool broken = false;
        if (const auto release = open(f, problem, broken)) f.targets = look_inside(*release, f.targets);
    }

    void once(std::map<std::string, size_t>& known, Level level, const File& f, const std::string& before, const std::string& now, const std::set<std::string>& gone) {
        const size_t size = out_.size();
        lost(level, "package", f.name, before, now, gone);
        const auto [at, added] = known.emplace(std::to_string(static_cast<int>(out_[size].level)) + before + '\n' + now, size);
        if (added) return;
        out_[at->second].also.push_back(f.name);
        out_.pop_back();
    }

    // A list of checksums that was made before the last change of a package makes every download fail its check.
    void checksums() {
        std::map<std::string, const File*> names;
        for (const File& f : files_[1]) names.emplace(utf8(f.path.filename()), &f);
        std::map<std::string, std::string> hashes;
        for (const File& f : files_[1]) {
            if (f.kind != Kind::checksum) continue;
            for (const auto& [name, hash] : read_sums(f)) {
                const auto it = names.find(name);
                if (it == names.end()) {
                    lost(Level::warning, "checksum", f.name, "", "names " + name + ", which is not in the new release");
                    continue;
                }
                std::string& real = hashes[name];
                if (real.empty()) real = sha256(it->second->path);
                if (real != hash) lost(Level::lost, "checksum", it->second->name, f.name + " says " + hash.substr(0, 16) + "...", "is " + real.substr(0, 16) + "...");
            }
        }
    }

    Options& options_;
    PackageCount& count_;
    fs::path roots_[2];
    std::vector<File> files_[2];
    std::vector<std::string> links_[2];
    std::vector<std::pair<size_t, size_t>> pairs_;
    std::set<size_t> taken_old_, taken_new_;
    std::vector<Finding> out_;
};

}  // namespace

Kind kind_of(const std::string& name) {
    const std::string n = lower(name);
    if (ends(n, {".sha256", ".sha256sum", ".sha512", ".sha512sum", ".sha1", ".md5", ".sig", ".asc", ".minisig", ".sigstore", ".sigstore.json", ".pem", ".crt", ".cert", ".cer", ".intoto.jsonl", ".att", ".p7s", ".digest", ".sign", ".sha", ".bundle"}) ||
        n.find("sha256sum") != std::string::npos || n.find("sha512sum") != std::string::npos || n.find("checksum") != std::string::npos || n == "sha256.txt" || n == "md5sums")
        return Kind::checksum;
    if (ends(n, {".blockmap", ".zsync", ".appinstaller"}) || n == "releases" || n == "latest.json" || (n.find("appcast") != std::string::npos && n.ends_with(".xml")) ||
        (ends(n, {".yml", ".yaml"}) && has(n, {"latest", "beta", "alpha", "stable", "nightly"})) || (n.starts_with("releases.") && n.ends_with(".json")))
        return Kind::update;
    if (ends(n, {".txt", ".md", ".json", ".xml", ".yml", ".yaml", ".html", ".pdf", ".spdx", ".cdx", ".jsonl", ".toml", ".csv", ".png", ".jpg", ".svg", ".gif", ".webp", ".pdb", ".map", ".log", ".sh", ".ps1", ".rb", ".nix", ".proto", ".py", ".diff", ".patch", ".metadata"}))
        return Kind::other;
    return Kind::package;
}

std::set<std::string> targets_of(const std::string& name) {
    const std::string n = lower(name);
    std::set<std::string> systems, archs;
    if (n.find("windows") != std::string::npos || word(n, {"win", "msvc", "mingw"}) || has(n, {"win32", "win64", "win-", "win_"}) || ends(n, {".exe", ".msi", ".msix", ".appx", ".msixbundle"})) systems.insert("Windows");
    // "win" inside "darwin" is none.
    if (systems.contains("Windows") && has(n, {"darwin"}) && !has(n, {"windows", "win32", "win64"}) && !ends(n, {".exe", ".msi"})) systems.erase("Windows");
    if (has(n, {"darwin", "macos", "osx"}) || word(n, {"mac", "apple"}) || n.ends_with(".dmg")) systems.insert("macOS");
    if (n.find("linux") != std::string::npos || word(n, {"ubuntu", "debian", "fedora", "centos", "alpine", "rhel"}) || ends(n, {".deb", ".rpm", ".appimage", ".snap", ".flatpak"})) systems.insert("Linux");
    for (const char* other : {"FreeBSD", "OpenBSD", "NetBSD", "Android", "Solaris"})
        if (n.find(lower(other)) != std::string::npos) systems.erase("Linux"), systems.insert(other);
    if (word(n, {"wasm", "wasi", "wasm32", "emscripten", "pyodide"})) systems.clear(), systems.insert("WebAssembly");
    if (word(n, {"ios", "iphoneos", "iphonesimulator"})) systems.clear(), systems.insert("iOS");
    if (systems.empty()) return {};

    if (has(n, {"x86_64", "x86-64", "amd64", "win64"}) || word(n, {"x64", "64bit", "linux64", "x8664"}, true) || has(n, {"-64bit", "linux64", "macos64", "mac64", "osx64"})) archs.insert("x86_64");
    if (has(n, {"aarch64", "arm64"})) archs.insert("aarch64");
    if (has(n, {"armv7", "armv6", "armhf", "armv5", "armel", "arm32"}) || word(n, {"arm"}, true)) archs.insert("arm");
    if (word(n, {"i386", "i486", "i586", "i686", "386", "ia32", "32bit", "linux32"}, true)) archs.insert("x86");
    for (size_t at = n.find("x86"); at != std::string::npos; at = n.find("x86", at + 1))
        if (n.compare(at, 6, "x86_64") != 0 && n.compare(at, 6, "x86-64") != 0) archs.insert("x86");
    if (archs.empty() && n.find("win32") != std::string::npos) archs.insert("x86");
    for (const char* arch : {"riscv64", "ppc64le", "s390x", "loongarch64", "loong64", "mips64", "mipsel", "powerpc64le"})
        if (n.find(arch) != std::string::npos) archs.insert(arch);
    if (archs.empty() && word(n, {"ppc64"}, true)) archs.insert("ppc64");
    if (systems.contains("macOS") && word(n, {"universal", "universal2", "all"})) archs.insert({"x86_64", "aarch64"});

    std::set<std::string> out;
    for (const std::string& system : systems) {
        if (archs.empty()) out.insert(system);
        for (const std::string& arch : archs) out.insert(system + ' ' + arch);
    }
    return out;
}

std::string common_version(const std::vector<std::string>& names) {
    std::map<std::string, size_t> count;
    std::vector<std::string> order;
    for (const std::string& name : names) {
        std::set<std::string> here;
        if (const std::string one = version_in(name); !one.empty()) here.insert(one);
        for (size_t i = 0; i < name.size();) {
            size_t end = i;
            while (end < name.size() && (digit(name[end]) || name[end] == '.')) ++end;
            std::string piece = name.substr(i, end - i);
            while (!piece.empty() && piece.back() == '.') piece.pop_back();
            if (piece.find('.') != std::string::npos && parse_version(piece)) here.insert(piece), order.push_back(piece);
            i = end == i ? i + 1 : end;
        }
        for (const std::string& v : here) ++count[v];
    }
    std::string best;
    for (const std::string& v : order)
        if (best.empty() || count[v] > count[best]) best = v;
    // Two packages with other numbers do not name the release.
    return best.empty() || count[best] * 2 <= names.size() ? "" : best;
}

std::string package_key(const std::string& name, const std::string& version) {
    std::string out = lower(name);
    if (version.empty()) return out;
    std::string other = version;
    std::replace(other.begin(), other.end(), '.', '_');
    for (const std::string& v : {version, other}) {
        for (size_t at = out.find(v); at != std::string::npos; at = out.find(v, at + 1)) {
            const size_t end = at + v.size();
            if ((at && (digit(out[at - 1]) || (out[at - 1] == '.' && at > 1 && digit(out[at - 2])))) || (end < out.size() && digit(out[end])) ||
                (end + 1 < out.size() && out[end] == '.' && digit(out[end + 1])))
                continue;
            out.replace(at, v.size(), "#");
        }
    }
    // "#-rc1", "#b2" and "#.post1" are the same place as "#".
    static const std::regex stage("#[-._+~]?(alpha|beta|preview|pre|post|rc|dev|nightly|a|b)[-._]?[0-9]*(?![a-z0-9])");
    return std::regex_replace(out, stage, "#");
}

std::vector<Finding> compare_packages(const fs::path& before, const fs::path& now, Options& options, PackageCount& count) {
    return Packages(before, now, options, count).run();
}

}  // namespace rsb
