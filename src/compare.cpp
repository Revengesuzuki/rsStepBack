// SPDX-License-Identifier: GPL-3.0-or-later
#include "compare.hpp"
#include "linux_rules.hpp"
#include "packages.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <deque>
#include <regex>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace rsb {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string folder(const std::string& path) { return path.substr(0, path.rfind('/') + 1); }
std::string base_name(const std::string& path) { return path.substr(path.rfind('/') + 1); }

// How open_release() calls the program in front of an AppImage.
constexpr const char* image_front = "AppImage runtime";

struct File {
    const Entry* entry;
    std::string path;
    const Binary& binary;  // one for all files with this content
    std::string error;
    bool unsupported;  // what the error is about
    std::string script;  // the first line when it names an interpreter
    size_t first;  // of the files with this content
    const std::string* image = nullptr;  // one of Side::images, for a file inside an AppImage
    bool is_binary() const { return binary.format != Format::none; }
};

struct Side {
    const Release& source;
    std::deque<Binary> binaries = std::deque<Binary>(1);  // the first is for everything that is no program or library
    std::vector<File> files;
    std::multimap<std::string, size_t> by_name;  // lower case file name
    std::map<std::string, size_t> by_path;  // known after align()
    std::set<std::string> program_folders;
    std::vector<std::pair<std::string, std::string>> packages;  // folder of a .deps.json and its text
    std::deque<std::string> images;  // folders that are the inside of an AppImage, "" for all files
    std::map<size_t, const std::string*> opened;  // AppImage -> its inside
    uint64_t total = 0;

    // With `whole` the content of every file is checked, not only of programs and libraries.
    Side(const Release& release, bool whole) : source(release) {
        for (size_t i = 0; i < release.entries().size(); ++i) {
            const Entry& e = release.entries()[i];
            total += e.size;
            by_name.emplace(lower(base_name(e.path)), i);
            if (e.same != no_entry) {
                const File& first = files[e.same];
                files.push_back({&e, e.path, first.binary, first.error, first.unsupported, first.script, e.same});
                continue;
            }
            size_t binary = 0;
            std::string error, script;
            bool unsupported = false;
            if (e.link.empty()) try {
                    const auto start = release.read(i, 4);
                    if (start.size() > 2 && start[0] == '#' && start[1] == '!' && start[2] != '[') {  // that is Rust
                        const auto line = release.read(i, 128);
                        script.assign(line.begin(), std::find(line.begin(), line.end(), '\n'));
                    }
                    if (looks_like_binary(Bytes(start))) {
                        const auto data = release.read(i);
                        binaries.push_back(read_binary(Bytes(data)));
                        binary = binaries.size() - 1;
                        if (e.opened) binaries.back().packed.clear();
                        if (!e.problem.empty() || e.closed) binaries.back().packed = "AppImage";
                        if (e.broken) binaries.back().packed_problem = e.problem;
                    } else if (whole) {
                        release.check(i);
                    }
                } catch (const Unsupported& problem) {
                    error = problem.what(), unsupported = true;
                } catch (const Damaged& problem) {
                    error = problem.what();
                }
            files.push_back({&e, e.path, binaries[binary], std::move(error), unsupported, std::move(script), i});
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
        return text_of(program.path.substr(0, at) + "Info.plist");
    }

    std::string text_of(const std::string& path) const {
        const auto it = by_path.find(path);
        return it == by_path.end() ? std::string{} : text(it->second);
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
            size_t entry = i;
            if (!files[i].entry->link.empty()) {
                const auto [end, target] = follow(i);
                if (end != End::file) continue;
                entry = target;
            }
            const std::string all = text(entry), key = "\nX-AppImage-Version=";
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

    // What is known after align().
    void find_places() {
        const std::string* image = nullptr;  // its files come right behind it
        for (size_t i = 0; i < files.size(); ++i) {
            if (files[i].entry->opened) image = opened[i] = &images.emplace_back(files[i].path == image_front ? "" : files[i].path + '/');
            if (image && files[i].path.starts_with(*image)) files[i].image = image;
            by_path[files[i].path] = i;
            if (files[i].binary.program) program_folders.insert(folder(files[i].path));
            if (files[i].path.ends_with(".deps.json")) packages.emplace_back(folder(files[i].path), lower(text(i)));
        }
    }

    // The build tools for .NET list there which files come from the packages an
    // application needs, as "lib/net8.0/Name.dll".
    const std::string* packages_for(const std::string& path) const {
        const std::pair<std::string, std::string>* best = nullptr;
        for (const auto& p : packages)
            if (path.starts_with(p.first) && (!best || p.first.size() > best->first.size())) best = &p;
        return best ? &best->second : nullptr;
    }

    // Several applications can share a folder. This asks all their lists.
    bool lists(const std::string& path, const std::string& name) const {
        const std::string* const best = packages_for(path);
        if (!best) return false;
        const auto at = std::find_if(packages.begin(), packages.end(), [&](const auto& p) { return &p.second == best; });
        return std::any_of(packages.begin(), packages.end(), [&](const auto& p) { return p.first == at->first && p.second.find(name) != std::string::npos; });
    }

    enum class End { file, folder, nowhere, outside };
    // Where a link leads. Folders on the way can be links too, as in the frameworks of macOS.
    std::pair<End, size_t> follow(size_t index) const {
        std::string at = files[index].path, rest;
        for (int links = 0; links < 40; ++links) {
            const std::string& link = files[index].entry->link;
            if (link.starts_with('/')) return {End::outside, 0};
            rest = link + '/' + rest;
            at = folder(at);
            bool again = false;
            while (!rest.empty()) {
                const size_t cut = rest.find('/');
                const std::string piece = rest.substr(0, cut);
                rest.erase(0, cut + 1);
                if (piece.empty() || piece == ".") continue;
                if (piece == "..") {
                    if (at.empty()) return {End::outside, 0};
                    at = folder(at.substr(0, at.size() - 1));
                    continue;
                }
                at += piece;
                const auto known = by_path.find(at);
                if (known != by_path.end() && !files[known->second].entry->link.empty()) {
                    index = known->second, again = true;
                    break;
                }
                at += '/';
            }
            if (again) continue;
            if (at.empty()) return {End::folder, 0};
            const auto known = by_path.find(at.substr(0, at.size() - 1));
            if (known != by_path.end()) return {End::file, known->second};
            const auto inside = by_path.lower_bound(at);
            return {inside != by_path.end() && inside->first.starts_with(at) ? End::folder : End::nowhere, 0};
        }
        return {End::nowhere, 0};  // in a circle
    }

    // The library lies next to another program, as libexpat next to a Python that
    // was packed with the application. This one does not find it there.
    bool someone_elses(const File& library, const std::string& user) const {
        const std::string place = folder(library.path);
        if (library.binary.format == Format::macho || user.starts_with(place) || !program_folders.contains(place)) return false;
        const std::string name = lower(base_name(place.substr(0, place.size() - 1)));
        return !name.starts_with("lib");
    }

    // Windows looks next to the library and next to the program that was started.
    bool windows_finds(const File& library, const std::string& user) const {
        const std::string place = folder(library.path);
        return place == folder(user) || (user.starts_with(place) && program_folders.contains(place));
    }

    // The oldest macOS a file is meant for. The Info.plist of the application it is in
    // comes first, then its own header.
    std::optional<Version> oldest_macos(const File& program) const {
        if (const size_t app = program.path.find(".app/Contents/"); app != std::string::npos)
            if (const auto named = plist_number(text_of(program.path.substr(0, app + 14) + "Info.plist"), "LSMinimumSystemVersion")) return named;
        std::optional<Version> out;
        for (const auto& [group, need] : program.binary.needs)
            if (group.starts_with("macOS") && !group.ends_with(packed_later) && (!out || need.version < *out)) out = need.version;
        return out;
    }

    // Whether the release has a library of this name that the file can load. One in another AppImage is out of reach,
    // and one for another processor is no use.
    bool ships(const std::string& library, const File& user) const {
        const auto [from, to] = by_name.equal_range(lower(base_name(library)));
        return std::any_of(from, to, [&](const auto& item) {
            if (files[item.second].image != user.image) return false;
            const auto [end, place] = files[item.second].entry->link.empty() ? std::pair(End::file, item.second) : follow(item.second);
            if (end == End::nowhere || end == End::folder) return false;
            const Binary& b = files[end == End::file ? place : item.second].binary;
            const auto shared = [&](const std::string& a) { return a == "any" || user.binary.arch.contains(a); };
            return b.format != user.binary.format || user.binary.arch.contains("any") || std::any_of(b.arch.begin(), b.arch.end(), shared);
        });
    }

    // The shipped copy the loader would most likely take.
    std::optional<size_t> library(const File& user, const std::string& name) const { return library(user, name, user.path, user.image); }
    // The same for a file of the other release. `place` is the path it had here, because folders can have the number of
    // the release in their names. `image` is the AppImage here that it belongs to, or nothing for all files.
    std::optional<size_t> library(const File& user, const std::string& name, const std::string& place, std::optional<const std::string*> image) const {
        std::optional<size_t> best;
        size_t best_shared = 0;
        if (user.binary.format == Format::macho && (name.starts_with("/usr/lib/") || name.starts_with("/System/"))) return best;
        const auto [from, to] = by_name.equal_range(lower(base_name(name)));
        for (auto it = from; it != to; ++it) {
            size_t i = it->second;
            if (image && files[i].image != *image) continue;
            // A release for two processors has links and files with the same names in two folders.
            if (!files[i].entry->link.empty())
                if (const auto [end, target] = follow(i); end == End::file) i = target;
            for (int hops = 0; hops < 8 && !files[i].entry->link.empty(); ++hops) {
                const auto [first, last] = by_name.equal_range(lower(base_name(files[i].entry->link)));
                const auto next = std::find_if(first, last, [&](const auto& item) { return !image || files[item.second].image == *image; });
                if (next == last) break;
                i = next->second;
            }
            const File& f = files[i];
            if (f.binary.format != user.binary.format) continue;
            if (std::none_of(f.binary.arch.begin(), f.binary.arch.end(),
                             [&](const std::string& a) { return user.binary.arch.contains(a); }))
                continue;
            if (someone_elses(f, place)) continue;
            const std::string &a = f.path, &b = place;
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
        // An application keeps its folder. Its rules depend on the name.
        if (x.ends_with(".app/") && without_versions(x) == without_versions(y)) return;
        const bool cut_a = !x.empty() && !b.has_folder(x), cut_b = !y.empty() && !a.has_folder(y);
        if (cut_a) a.drop(x.size());
        if (cut_b) b.drop(y.size());
        if (!cut_a && !cut_b) return;
    }
}

// 11.0 is not newer than 11.
bool newer(Version a, Version b) {
    a.resize(std::max(a.size(), b.size())), b.resize(a.size());
    return a > b;
}

const Version vista{6, 0};
const char* const groups[] = {"GLIBC", "GLIBCXX", "CXXABI"};

// Which libstdc++.so.6.0.x a version needs. GLIBCXX_3.4.x is in the one with the same number, and this is the
// first one with CXXABI_1.3.y, from the manual of GCC: "GCC 11.1.0: GLIBCXX_3.4.29, CXXABI_1.3.13".
std::optional<uint64_t> cpp_library(const std::string& group, const Version& v) {
    static constexpr std::array<uint64_t, 16> first{0, 4, 10, 11, 14, 15, 17, 18, 20, 21, 22, 23, 26, 29, 31, 33};
    const uint64_t last = v.size() > 2 ? v[2] : 0;
    if (v.size() < 2 || v.size() > 3) return std::nullopt;
    if (group == "GLIBCXX" && v[0] == 3 && v[1] == 4) return last;
    if (group == "CXXABI" && v[0] == 1 && v[1] == 3 && last < first.size()) return first[last];
    return std::nullopt;
}

bool c_runtime(const std::string& library) {
    return library.starts_with("api-ms-win-crt-") || library.starts_with("vcruntime") ||
           library.starts_with("msvcp") || library == "ucrtbase.dll" || library == "msvcrt.dll";
}

bool part_of_windows_10(const std::string& library) {
    return library.starts_with("api-ms-win-") || library == "ucrtbase.dll";
}

// Every Windows has these, also without a runtime of Visual Studio.
bool in_every_windows(const std::string& library) {
    return library == "msvcrt.dll" || library == "msvcirt.dll" || library == "msvcp60.dll" || library == "mfc42.dll" || library == "mfc42u.dll";
}

bool part_of_glibc(const std::string& library) {
    for (const char* name : {"libc.so", "libm.so", "libdl.so", "librt.so", "libpthread.so", "libutil.so",
                             "libresolv.so", "libnsl.so", "libmvec.so", "libanl.so", "libbrokenlocale.so", "ld-linux", "ld64.so", "ld.so"})
        if (library.starts_with(name)) return true;
    return false;
}

// The number in msvcp140.dll or vcruntime140_1.dll, 0 for every other library.
// Older ones, such as msvcp60.dll and mfc42.dll, are part of Windows.
int visual_studio(const std::string& library) {
    for (const std::string name : {"vcruntime", "msvcp", "msvcr", "concrt", "vcomp", "vccorlib", "mfc"}) {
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

// The C runtime that is part of Windows since version 10. Older ones have it after an update, or with the runtime of Visual Studio 2015 and later.
bool universal_runtime(const std::string& library) { return library.starts_with("api-ms-win-crt-") || library == "ucrtbase.dll"; }
bool later_than_windows_7(const std::string& library);
bool later_part(const std::string& library) { return !universal_runtime(library) && later_than_windows_7(library); }
const char* const c_runtime_of_windows = "C runtime of Windows";

// Names for parts of Windows, such as api-ms-win-core-synch-l1-2-0.dll. They exist since version 7, and that one has only these 35.
// True for all others. The names of the C runtime are not asked here.
bool later_than_windows_7(const std::string& library) {
    const std::string first = "api-ms-win-";
    if (library.starts_with("ext-ms-")) return true;
    if (!library.starts_with(first)) return false;
    for (const char* name : {"service-core-l1-1-0.dll", "service-management-l1-1-0.dll", "service-management-l2-1-0.dll", "service-winsvc-l1-1-0.dll",
                             "security-base-l1-1-0.dll", "security-lsalookup-l1-1-0.dll", "security-sddl-l1-1-0.dll"})
        if (library == first + name) return false;
    for (const char* name : {"console", "datetime", "debug", "delayload", "errorhandling", "fibers", "file", "handle", "heap", "interlocked",
                             "io", "libraryloader", "localization", "localregistry", "memory", "misc", "namedpipe", "processenvironment",
                             "processthreads", "profile", "rtlsupport", "string", "synch", "sysinfo", "threadpool", "ums", "util", "xstate"})
        if (library == first + "core-" + name + "-l1-1-0.dll") return false;
    return true;
}

// Version 7 has these too after the update that brings the C runtime, KB2999226. It cannot bring functions of Windows 8.
bool in_runtime_update(const std::string& library, const Binary& user) {
    for (const char* name : {"file-l1-2-0", "file-l2-1-0", "localization-l1-2-0", "processthreads-l1-1-1", "synch-l1-2-0", "timezone-l1-1-0", "xstate-l2-1-0"})
        if (library == std::string("api-ms-win-core-") + name + ".dll")
            return std::none_of(user.imports.begin(), user.imports.end(), [&](const Import& f) {
                if (f.library != library) return false;
                for (const char* late : {"WaitOnAddress", "WakeByAddress", "InitializeSynchronizationBarrier", "EnterSynchronizationBarrier", "DeleteSynchronizationBarrier",
                                         "CreateFile2", "GetProcessMitigationPolicy", "SetProcessMitigationPolicy", "GetCurrentThreadStackLimits"})
                    if (f.name.starts_with(late)) return true;
                return false;
            });
    return false;
}

// Libraries that come with a compiler. They are loaded at start or not at all, never
// by name like a plugin.
bool compiler_runtime(const std::string& library) {
    for (const char* name : {"libgcc_s", "libstdc++", "libwinpthread", "libssp", "libswift", "mingwm10.dll", "pthreadgc2.dll"})
        if (library.starts_with(name)) return true;
    return visual_studio(library);
}

// The libraries an AppImage should not bring, because every desktop has them. This is the list
// "excludelist" of the AppImage project, as of December 2026.
constexpr std::array<const char*, 52> of_every_desktop{
    "ld-linux.so.2", "ld-linux-x86-64.so.2", "libanl.so.1", "libBrokenLocale.so.1", "libcidn.so.1", "libc.so.6",
    "libdl.so.2", "libm.so.6", "libmvec.so.1", "libnss_compat.so.2", "libnss_dns.so.2", "libnss_files.so.2",
    "libnss_hesiod.so.2", "libnss_nisplus.so.2", "libnss_nis.so.2", "libpthread.so.0", "libresolv.so.2", "librt.so.1",
    "libthread_db.so.1", "libutil.so.1", "libstdc++.so.6", "libGL.so.1", "libEGL.so.1", "libGLdispatch.so.0",
    "libGLX.so.0", "libOpenGL.so.0", "libdrm.so.2", "libglapi.so.0", "libgbm.so.1", "libxcb.so.1", "libX11.so.6",
    "libX11-xcb.so.1", "libwayland-client.so.0", "libasound.so.2", "libfontconfig.so.1", "libfreetype.so.6",
    "libharfbuzz.so.0", "libcom_err.so.2", "libexpat.so.1", "libgcc_s.so.1", "libgpg-error.so.0", "libICE.so.6",
    "libSM.so.6", "libusb-1.0.so.0", "libuuid.so.1", "libz.so.1", "libjack.so.0", "libpipewire-0.3.so.0",
    "libxcb-dri3.so.0", "libxcb-dri2.so.0", "libfribidi.so.0", "libgmp.so.10"};

// macOS has the Swift libraries since 10.14.4. The ones for compatibility are not among them.
const Version first_swift{10, 14, 4};
bool swift_of_system(const std::string& path) {
    const std::string name = base_name(path);
    return name.starts_with("libswift") && !name.starts_with("libswiftCompatibility") && name.ends_with(".dylib");
}

// Whether a file name says that the file is for this processor.
bool names_processor(std::string name, const std::string& arch) {
    name = lower(std::move(name));
    const auto has = [&](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(), [&](const char* w) { return name.find(w) != std::string::npos; });
    };
    if (arch == "x86_64" || arch == "x64") return has({"x86_64", "x86-64", "x64", "amd64"});
    if (arch == "arm64" || arch == "aarch64") return has({"arm64", "aarch64"});
    for (const std::string wide : {"x86_64", "x86-64"})
        for (size_t at; (at = name.find(wide)) != std::string::npos;) name.erase(at, wide.size());
    return arch == "x86" && has({"x86", "i386", "i686", "ia32", "32bit", "32-bit"});
}

const char* system_name(Format f) { return f == Format::pe ? "Windows" : f == Format::elf ? "Linux" : "macOS"; }

std::string without_numbers(const std::string& path) {
    std::string out;
    for (const char c : path)
        if (!std::isdigit(static_cast<unsigned char>(c))) out += c;
        else if (!out.ends_with('#')) out += '#';
    return out;
}

// Python modules carry the Python version, as in _yaml.cp310-win_amd64.pyd or
// _bz2.cpython-36m-x86_64-linux-gnu.so, which later lost its m, or a
// name that differs with every build, as in 30fcd23745efe32ce681__mypyc.so.
std::string without_python(const std::string& path) {
    std::string out = path;
    for (const std::string tag : {".cpython-", ".cp", ".pypy-", ".pypy"}) {
        const size_t at = out.find(tag, out.rfind('/') + 1);
        const size_t start = at + tag.size(), end = out.rfind('.');
        if (at == std::string::npos || start >= out.size() || !std::isdigit(static_cast<unsigned char>(out[start])) || end < start) continue;
        out.erase(start, end - start);
    }
    if (const size_t at = out.find("__mypyc."); at != std::string::npos)
        if (const size_t start = out.rfind('/') + 1; at == start + 20 && out.find_first_not_of("0123456789abcdef", start) == at)
            out.erase(start, 20);
    return out;
}

// Programs that only test the others, by the names test tools and projects give them.
// A lone "test" can be the one of a shell, and speed-test is a tool.
bool for_tests(const std::string& path) {
    const std::string small = '/' + lower(path);
    if (small.find("/test/") != std::string::npos || small.find("/tests/") != std::string::npos) return true;
    std::string name = base_name(small);
    if (name.ends_with(".exe")) name.resize(name.size() - 4);
    if (name.starts_with("test-") || name.starts_with("test_") || name == "tests") return true;
    for (const char* end : {"_test", "_tests", "-tests", "unittest", "unittests"})
        if (name.ends_with(end)) return true;
    return false;
}

// Folders with licences and the like, which name libraries without using them.
constexpr std::array<const char*, 3> papers{"/share/doc/", "/share/licenses/", "/share/lintian/"};

// The texts in a file, one number for each, sorted.
std::vector<size_t> texts(const std::vector<uint8_t>& data) {
    std::vector<size_t> out;
    const char* const start = reinterpret_cast<const char*>(data.data());
    for (size_t i = 0, from = 0; i <= data.size(); ++i) {
        if (i < data.size() && data[i] >= 0x20 && data[i] < 0x7f) continue;
        if (i - from >= 6) out.push_back(std::hash<std::string_view>{}({start + from, i - from}));
        from = i + 1;
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// The words that a file contains, in small or large letters and with one or two bytes for each. A word can be a piece of
// a longer one.
std::set<std::string> words_in(std::vector<uint8_t> data, const std::multimap<uint32_t, std::string>& words) {
    std::erase(data, uint8_t{0});
    for (uint8_t& c : data)
        if (c >= 'A' && c <= 'Z') c = static_cast<uint8_t>(c - 'A' + 'a');
    std::vector<bool> starts(size_t{1} << 16);
    const auto slot = [](uint32_t four) { return (four * 0x9e3779b1u) >> 16; };
    for (const auto& [four, word] : words) starts[slot(four)] = true;
    std::set<std::string> out;
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    uint32_t four = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        four = four << 8 | data[i];
        if (i < 3 || !starts[slot(four)]) continue;
        const auto [from, to] = words.equal_range(four);
        for (auto it = from; it != to; ++it)
            if (text.substr(i - 3).starts_with(it->second)) out.insert(it->second);
    }
    return out;
}

// The AppImages of two releases that belong together, in the order of Comparison::pair_files().
std::vector<std::pair<size_t, size_t>> pair_images(std::map<size_t, std::string> a, std::map<size_t, std::string> b) {
    std::vector<std::pair<size_t, size_t>> out;
    const auto match = [&](auto key) {
        std::map<std::string, std::array<std::vector<size_t>, 2>> names;
        for (const auto& [i, path] : a) names[key(path)][0].push_back(i);
        for (const auto& [i, path] : b) names[key(path)][1].push_back(i);
        for (const auto& [name, both] : names)
            if (both[0].size() == 1 && both[1].size() == 1) {
                out.emplace_back(both[0][0], both[1][0]);
                a.erase(both[0][0]), b.erase(both[1][0]);
            }
    };
    match([](const std::string& p) { return p; });
    match(without_versions);
    match([](const std::string& p) { return without_versions(base_name(p)); });
    match(without_numbers);
    // The last one on both sides, under any name.
    if (a.size() == 1 && b.size() == 1) out.emplace_back(a.begin()->first, b.begin()->first);
    return out;
}

class Comparison {
public:
    Comparison(const Release& before, const Release& now, Options& options)
        : old_(before, false), new_(now, true), options_(options), system_(named_system(options.name)), distribution_(made_for(before, now)) {}

    std::vector<Finding> run() {
        align(old_, new_);
        old_.find_places(), new_.find_places();
        if (std::none_of(old_.files.begin(), old_.files.end(), [](const File& f) { return f.is_binary(); }))
            add(Level::unknown, "release", "(release)", "", "the old one has no program or library that could be read, so only file names were compared");
        for (const auto& [a, b] : pair_images(images(old_), images(new_))) {
            const std::string *const x = old_.opened.at(a), *const y = new_.opened.at(b);
            twins_[x] = y, twins_[y] = x;
        }
        pair_files();
        for (const auto& [a, b] : pairs_) same_file(a, b);
        new_files();
        requirements();
        applications();
        version();
        packaging();
        gone();
        size();
        for (const std::string& line : options_.accepted.unused())
            add(Level::note, "accept", line, "", "this line matched nothing and can go");
        if (options_.strict)
            for (Finding& f : out_)
                if (f.level == Level::warning) f.level = Level::lost;
        std::stable_sort(out_.begin(), out_.end(), [](const Finding& a, const Finding& b) { return a.level < b.level; });
        return std::move(out_);
    }

private:
    void add(Level level, std::string check, std::string path, std::string before, std::string now,
             std::string same = {}) {
        // A program and a link to it are one file.
        if (!seen_.insert(std::to_string(static_cast<int>(level)) + '\n' + check + '\n' + path + '\n' + before + '\n' + now).second) return;
        if (same.empty()) same = before + '\n' + now;
        if (check != "gone") {
            const auto [known, added] = places_.emplace(std::to_string(static_cast<int>(level)) + '\n' + check + '\n' + same, out_.size());
            if (!added) return out_[known->second].also.push_back(std::move(path));
        }
        out_.push_back({level, std::move(check), std::move(path), std::move(before), std::move(now), {}, std::move(same), {}});
    }

    void lost(const std::string& check, const std::string& path, const std::string& accept_value,
              const std::string& before, const std::string& now) {
        add(options_.accepted.name(check, accept_value) ? Level::accepted : Level::lost, check, path, before, now);
    }

    // The files do not say whether anyone misses this, and often nobody does.
    void doubt(const std::string& check, const std::string& path, const std::string& accept_value,
               const std::string& before, const std::string& now) {
        const bool accepted = options_.accepted.name(check, accept_value);
        add(accepted ? Level::accepted : Level::warning, check, path, before, now);
    }

    // Where a file would be in the other release. Its AppImage may have another name there.
    std::string other_path(const File& f) const {
        const std::string* const image = twin(f.image);
        return image ? *image + f.path.substr(f.image->size()) : f.path;
    }

    // Same path first, then the same path with other version numbers in it,
    // then programs and libraries that moved to another folder.
    void pair_files() {
        std::map<size_t, size_t> to_new;
        std::set<size_t> taken;
        const auto match = [&](auto key, bool binaries_only, bool programs_only = false) {
            const auto wanted = [&](const File& f) { return (!binaries_only || f.is_binary()) && (!programs_only || f.binary.program); };
            std::map<std::string, std::vector<size_t>> a, b;
            // The files of an AppImage only go with those of its counterpart.
            const auto inside = [](const std::string* image) { return image ? *image + '\n' : ""; };
            for (size_t i = 0; i < old_.files.size(); ++i)
                if (const File& f = old_.files[i]; !to_new.contains(i) && wanted(f))
                    a[inside(twin(f.image)) + key(other_path(f))].push_back(i);
            for (size_t i = 0; i < new_.files.size(); ++i)
                if (const File& f = new_.files[i]; !taken.contains(i) && wanted(f))
                    b[inside(twin(f.image) ? f.image : nullptr) + key(f.path)].push_back(i);
            for (const auto& [name, list] : a)
                if (const auto it = b.find(name); list.size() == 1 && it != b.end() && it->second.size() == 1)
                    to_new[list[0]] = it->second[0], taken.insert(it->second[0]);
        };
        match([](const std::string& p) { return p; }, false);
        match(without_versions, false);
        match([](const std::string& p) { return without_versions(base_name(p)); }, true);
        match(without_python, true);
        match([](const std::string& p) { return without_python(base_name(p)); }, true);
        // clang-14 became clang-15. A library with another number is another library.
        match([](const std::string& p) { return without_numbers(p); }, true, true);
        // Two programs given on their own belong together under any name.
        if (old_.files.size() == 1 && new_.files.size() == 1 && old_.files[0].is_binary() && new_.files[0].is_binary()) to_new[0] = 0;
        links(to_new);
        renamed(to_new, taken);
        changed_ = same_change(to_new);
        for (const auto& [a, b] : changed_)
            if (old_.files[a].binary.program) {
                to_new[a] = b;
                add(Level::note, "renamed", new_.files[b].path, old_.files[a].path, new_.files[b].path);
            }
        for (const auto& [a, b] : other_names(to_new, true)) {
            to_new[a] = b;
            add(Level::note, "renamed", new_.files[b].path, old_.files[a].path, new_.files[b].path);
        }
        pairs_ = std::move(to_new);
    }

    static std::map<size_t, std::string> images(const Side& side) {
        std::map<size_t, std::string> out;
        for (const auto& [i, inside] : side.opened) out[i] = side.files[i].path;
        return out;
    }

    // The AppImage of the other release that belongs to this one.
    const std::string* twin(const std::string* image) const {
        const auto it = twins_.find(image);
        return it == twins_.end() ? nullptr : it->second;
    }
    // Whether files of these two can stand for each other. One AppImage has no use for what another one brings.
    bool same_image(const File& a, const File& b) const { return a.entry->opened || !twin(a.image) || twin(a.image) == b.image; }

    // A program that is a link now is compared with the file the link leads to, and the other way round.
    void links(std::map<size_t, size_t>& to_new) {
        const auto pairs = to_new;
        for (const auto& [a, b] : pairs) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (x.is_binary() && !y.entry->link.empty()) {
                if (const auto [end, place] = new_.follow(b); end == Side::End::file) to_new[a] = place;
            } else if (!x.entry->link.empty() && y.is_binary()) {
                const auto [end, place] = old_.follow(a);
                if (end != Side::End::file || to_new.contains(place) || old_.files[place].binary.format != y.binary.format) continue;
                to_new[place] = b;
                add(Level::note, "renamed", y.path, old_.files[place].path, y.path);
            }
        }
    }

    // The only program of the release has a new name. Its needs are compared as before.
    void renamed(std::map<size_t, size_t>& to_new, const std::set<size_t>& taken) {
        const auto programs = [](const Side& side) {
            std::vector<size_t> out;
            for (size_t i = 0; i < side.files.size(); ++i) {
                const std::string name = base_name(side.files[i].path);
                // Electron added these two over the years.
                if (side.files[i].binary.program && !side.files[i].entry->opened && name != "chrome-sandbox" && name != "chrome_crashpad_handler") out.push_back(i);
            }
            return out;
        };
        const auto a = programs(old_), b = programs(new_);
        if (a.size() != 1 || b.size() != 1 || to_new.contains(a[0]) || taken.contains(b[0])) return;
        const File &x = old_.files[a[0]], &y = new_.files[b[0]];
        if (x.binary.format != y.binary.format || !same_image(x, y)) return;
        to_new[a[0]] = b[0];
        add(Level::note, "renamed", y.path, x.path, y.path);
    }

    // Programs and libraries of one folder whose names got or lost the same letters in front, as tool-send.exe for
    // send.exe. One such pair can be an accident, three are none.
    std::map<size_t, size_t> same_change(const std::map<size_t, size_t>& pairs) const {
        std::set<size_t> taken;
        for (const auto& [a, b] : pairs) taken.insert(b);
        const auto alone = [](const Side& side, auto known) {
            std::map<std::string, std::vector<size_t>> out;
            for (size_t i = 0; i < side.files.size(); ++i)
                if (const File& f = side.files[i]; f.is_binary() && !f.image && !f.entry->opened && !known(i)) out[without_versions(folder(f.path))].push_back(i);
            return out;
        };
        const auto a = alone(old_, [&](size_t i) { return pairs.contains(i); }), b = alone(new_, [&](size_t i) { return taken.contains(i); });
        std::map<size_t, size_t> out;
        for (const auto& [place, before] : a) {
            const auto now = b.find(place);
            if (before.size() < 3 || now == b.end() || now->second.size() < 3) continue;
            std::map<std::string, std::vector<std::pair<size_t, size_t>>> changes;
            for (const size_t i : before)
                for (const size_t k : now->second) {
                    const Binary &was = old_.files[i].binary, &is = new_.files[k].binary;
                    if (was.format != is.format || was.program != is.program || !(is.arch.contains("any") || std::ranges::includes(is.arch, was.arch))) continue;
                    const std::string x = lower(base_name(old_.files[i].path)), y = lower(base_name(new_.files[k].path));
                    if (y.size() > x.size() && y.ends_with(x)) changes['+' + y.substr(0, y.size() - x.size())].emplace_back(i, k);
                    if (x.size() > y.size() && x.ends_with(y)) changes['-' + x.substr(0, x.size() - y.size())].emplace_back(i, k);
                }
            std::vector<const std::vector<std::pair<size_t, size_t>>*> order;
            for (const auto& [letters, list] : changes)
                if (list.size() >= 3) order.push_back(&list);
            std::stable_sort(order.begin(), order.end(), [](const auto* x, const auto* y) { return x->size() > y->size(); });
            std::set<size_t> used;
            for (const auto* list : order) {
                // Folders for several versions count as one place, so a file can have several partners. It gets one, if
                // possible from its own folder.
                std::map<size_t, size_t> free, back;
                for (const bool same_folder : {true, false})
                    for (const auto& [i, k] : *list)
                        if ((!same_folder || folder(old_.files[i].path) == folder(new_.files[k].path)) && !out.contains(i) && !used.contains(k) && !free.contains(i) && !back.contains(k))
                            free[i] = k, back[k] = i;
                if (free.size() < 3) continue;
                for (const auto& [i, k] : free) out[i] = k, used.insert(k);
            }
        }
        return out;
    }

    // The ones whose old name with its ending is still in another file of the new release, such as a program that
    // loads it later. In libdemo.dll there is no demo.dll.
    std::set<size_t> still_named(const std::map<size_t, size_t>& changed) const {
        std::multimap<uint32_t, std::string> words;
        std::map<size_t, std::string> left;
        for (const auto& [i, k] : changed) {
            const std::string name = lower(base_name(old_.files[i].path));
            if (name.size() < 4) continue;
            uint32_t four = 0;
            for (size_t at = 0; at < 4; ++at) four = four << 8 | static_cast<uint8_t>(name[at]);
            words.emplace(four, left[i] = name);
        }
        std::set<size_t> out;
        for (size_t n = 0; n < new_.files.size() && !left.empty(); ++n) {
            const File& f = new_.files[n];
            if (!f.entry->link.empty() || f.entry->same != no_entry || f.entry->opened) continue;
            std::string text;
            std::set<std::string> found;
            try {
                auto data = new_.source.read(n);
                text.assign(data.begin(), data.end());
                found = words_in(std::move(data), words);
            } catch (const Damaged&) {  // it could name all of them
                for (const auto& [i, name] : left) out.insert(i);
                break;
            }
            if (found.empty()) continue;
            std::erase(text, '\0');
            text = lower(std::move(text));
            for (const auto& [i, name] : left) {
                if (!found.contains(name) || changed.at(i) == n) continue;
                const std::string now = lower(base_name(new_.files[changed.at(i)].path));
                const size_t front = now.ends_with(name) ? now.size() - name.size() : 0;
                for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
                    if (!front || at < front || text.compare(at - front, now.size(), now) != 0) {
                        out.insert(i);
                        break;
                    }
            }
        }
        return out;
    }

    // Programs or libraries that go on under another name. What counts are the texts that
    // no other one in the same release has, because programs of one project share
    // libraries and runtime. Nine in ten of these must be in the other file, both ways.
    std::map<size_t, size_t> other_names(const std::map<size_t, size_t>& pairs, bool programs) const {
        std::set<size_t> taken;
        for (const auto& [a, b] : pairs) taken.insert(b);
        std::map<size_t, size_t> out;
        for (const Format format : {Format::pe, Format::elf, Format::macho}) {
            const auto alone = [&](const Side& side, auto known) {
                std::vector<size_t> list;
                for (size_t i = 0; i < side.files.size(); ++i)
                    if (side.files[i].binary.format == format && side.files[i].binary.program == programs && !known(i)) list.push_back(i);
                return list;
            };
            const auto a = alone(old_, [&](size_t i) { return pairs.contains(i); }), b = alone(new_, [&](size_t i) { return taken.contains(i); });
            if (a.empty() || b.empty()) continue;

            struct Texts {
                std::map<size_t, std::vector<size_t>> all, own;
            };
            const auto read = [&](const Side& side, const std::vector<size_t>& wanted) {
                Texts found;
                std::unordered_map<size_t, uint32_t> files;  // how many have the text
                std::set<size_t> copied;
                for (const size_t i : alone(side, [](size_t) { return false; }))
                    if (const size_t same = side.files[i].entry->same; same != no_entry) copied.insert(same);
                for (const size_t i : alone(side, [](size_t) { return false; })) {
                    // Then another file has all its texts too.
                    const bool twice = copied.contains(i);
                    if (side.files[i].entry->same != no_entry) continue;
                    auto list = texts(side.source.read(i));
                    for (const size_t text : list) files[text] += twice ? 2 : 1;
                    if (!twice && std::binary_search(wanted.begin(), wanted.end(), i)) found.all[i] = std::move(list);
                }
                for (const auto& [i, list] : found.all)
                    std::copy_if(list.begin(), list.end(), std::back_inserter(found.own[i]), [&](size_t text) { return files[text] == 1; });
                std::erase_if(found.own, [](const auto& item) { return item.second.size() < 5; });
                return found;
            };
            const Texts x = read(old_, a), y = read(new_, b);
            const auto within = [](const std::vector<size_t>& own, const std::vector<size_t>& all) {
                size_t absent = 0;  // most pairs have nothing in common, and that shows early
                for (const size_t text : own)
                    if (!std::binary_search(all.begin(), all.end(), text) && ++absent * 10 > own.size()) return false;
                return true;
            };
            for (const auto& [i, from] : x.own)
                for (const auto& [k, to] : y.own)
                    if (same_image(old_.files[i], new_.files[k]) && within(from, y.all.at(k)) && within(to, x.all.at(i))) {
                        out[i] = k;
                        break;
                    }
        }
        return out;
    }

    // Losing a processor in name only.
    bool still_runs(const File& a, const File& b, const std::string& arch) const {
        if (b.binary.arch.size() != 1) return false;
        const std::string now = *b.binary.arch.begin();
        // The file was for the wrong processor, and its name says so.
        const std::string name = options_.name + '/' + b.path;
        if (!a.binary.arch.contains(now) && names_processor(name, now) && !names_processor(name, arch)) return true;
        // Every Windows on x64 and arm64 starts programs for x86. A library must fit to its program.
        if (b.binary.format != Format::pe || now != "x86" || (arch != "x64" && arch != "any")) return false;
        if (b.binary.program) return true;
        return new_.has_program(Format::pe) && std::none_of(new_.files.begin(), new_.files.end(), [](const File& f) {
            return f.binary.program && f.binary.format == Format::pe && !f.binary.arch.contains("x86");
        });
    }

    // The one system a release names, as in tool-1.5-win32-x64.zip.
    static std::optional<Format> named_system(std::string name) {
        name = lower(std::move(name));
        if (name.ends_with(".appimage")) return Format::elf;
        const auto has = [&](std::initializer_list<const char*> words) {
            return std::any_of(words.begin(), words.end(), [&](const char* w) { return name.find(w) != std::string::npos; });
        };
        const bool macos = has({"darwin", "macos", "osx"}), linux_ = has({"linux", "alpine", "musl"});
        for (size_t at; (at = name.find("darwin")) != std::string::npos;) name.erase(at, 6);
        const bool windows = has({"windows", "win32", "win64", "winx", "win-x", "win_x", "win-a", "win_a"});
        if (macos + linux_ + windows != 1) return std::nullopt;
        return macos ? Format::macho : linux_ ? Format::elf : Format::pe;
    }

    // A program for another system than the one the release names cannot be started
    // there. On Linux that is also true for the other kind of processor. When the last release
    // had nothing for the named one, somebody compares the wrong files.
    bool foreign(const File& f) const {
        if (!system_ || !new_.has_program(*system_) || !old_.has_program(*system_)) return false;
        if (f.binary.format != *system_) return true;
        if (*system_ != Format::elf) return false;
        const bool arm = names_processor(options_.name, "aarch64"), intel = names_processor(options_.name, "x86_64");
        if (arm == intel) return false;
        const char* const own = arm ? "aarch64" : "x86_64";
        if (std::none_of(old_.files.begin(), old_.files.end(), [&](const File& x) { return x.binary.program && x.binary.arch.contains(own); })) return false;
        const auto& arch = f.binary.arch;
        return arm ? arch.contains("x86_64") || arch.contains("x86") : arch.contains("aarch64") || arch.contains("arm");
    }

    // A library from a package of .NET that the application needed. The build tools list all
    // of them, and leave out what .NET has itself. Now it is not on any list.
    bool dropped_package(const File& f, const std::set<std::string>& unlisted) const {
        const std::string name = '/' + lower(base_name(f.path)) + '"';
        if (f.binary.program || !old_.lists(f.path, name) || new_.packages.empty()) return false;
        if (unlisted.contains(plain_library(f.path))) return false;
        return std::none_of(new_.packages.begin(), new_.packages.end(), [&](const auto& p) { return p.second.find(name) != std::string::npos; });
    }

    // The link leads nowhere now, or to a folder, and a file was there before.
    bool dead_link(size_t a, size_t b) {
        const File &x = old_.files[a], &y = new_.files[b];
        if (y.entry->link.empty()) return false;
        const File* was = &x;
        if (!x.entry->link.empty()) {
            const auto [end, place] = old_.follow(a);
            if (end != Side::End::file) return false;
            was = &old_.files[place];
        }
        const auto end = new_.follow(b).first;
        const std::string now = "link to " + y.entry->link;
        if (!was->is_binary()) {
            if (end != Side::End::nowhere) return false;
            return add(Level::note, "files", y.path, "", now + ", which is not in the new release"), true;
        }
        const std::string kind = was->binary.program ? "program" : "library";
        if (end == Side::End::folder) return lost("gone", y.path, y.path, kind, now + ", a folder"), true;
        if (end == Side::End::nowhere) return lost("gone", y.path, y.path, kind, now + ", which is not in the new release"), true;
        if (end == Side::End::outside) return add(Level::unknown, "file", y.path, kind, now + ", outside the release"), true;
        return false;
    }

    // Files without a counterpart in the last release, when something is wrong with them.
    void new_files() {
        std::set<size_t> taken;
        for (const auto& [a, b] : pairs_) taken.insert(b);
        for (size_t i = 0; i < new_.files.size(); ++i)
            if (const File& f = new_.files[i]; !taken.contains(i) && !(f.error + f.binary.packed_problem).empty())
                add(Level::unknown, "file", f.path, "", "could not be read: " + f.error + f.binary.packed_problem);
    }

    // The data file was fine before. Its content is only read when the new one is broken.
    bool was_whole(size_t a) {
        const auto [known, added] = whole_.emplace(old_.files[a].first, true);
        if (added) try {
                old_.source.check(a);
            } catch (const Damaged&) {
                known->second = false;
            }
        return known->second;
    }

    // Modules of Python and examples in an AppImage. Only its own files can start something there, and
    // they load the one and ignore the other, whatever the mark says.
    bool never_started(size_t old_index, const File& f) {
        if (old_.files[old_index].image && starts_link(old_index)) return false;
        if (std::any_of(papers.begin(), papers.end(), [&](const char* p) { return f.path.find(p) != std::string::npos; })) return true;
        if (!f.path.ends_with(".py")) return false;
        const size_t python = f.path.find("lib/python");
        return (python != std::string::npos && python + 10 < f.path.size() && std::isdigit(static_cast<unsigned char>(f.path[python + 10]))) ||
               new_.by_path.contains(folder(f.path) + "__init__.py");
    }

    void same_file(size_t old_index, size_t new_index) {
        if (dead_link(old_index, new_index)) return;
        const File &a = old_.files[old_index], &b = new_.files[new_index];
        const std::string& path = b.path;
        const bool started = (a.binary.program && a.binary.format != Format::pe) || !a.script.empty();
        if (started && a.entry->executable && !b.entry->executable && b.entry->link.empty() &&
            old_.source.knows_executable() && new_.source.knows_executable()) {
            const char* const was = "can be started", *const now = "not marked as executable";
            if (b.image && !a.is_binary() && never_started(old_index, b))
                add(Level::note, "permission", path, was, now);
            else if (a.is_binary() || (b.image && a.image && this->started(old_index)))
                lost("permission", path, path, was, now);
            else
                doubt("permission", path, path, was, now);
        }
        if (!a.error.empty()) {
            add(Level::unknown, "file", path, "the old copy could not be read: " + a.error, "");
            return;
        }
        if (a.entry->size && !b.entry->size && a.entry->link.empty() && b.entry->link.empty() && !a.is_binary()) {
            const std::string was = std::to_string(a.entry->size) + " bytes", name = base_name(path);
            // These mark a folder as a Python package and are often empty.
            if (name == "__init__.py" || name == "__init__.pyi") return add(Level::note, "empty", path, was, "empty");
            return lost("empty", path, path, was, "empty");
        }
        if (!a.is_binary()) {
            if (b.error.empty()) return;
            if (!b.unsupported && was_whole(old_index)) return lost("damaged", path, path, "readable", b.error);
            return add(Level::unknown, "file", path, "", "could not be read: " + b.error);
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
            if (!b.is_binary() && (path.ends_with(".lib") || path.ends_with(".a")) && new_.text(new_index).starts_with("!<arch>\n"))
                return add(Level::note, "damaged", path, was, "static or import library");
            if (!b.is_binary()) return lost("damaged", path, path, was, "neither a program nor a library");
            const std::string now = (b.binary.program ? "program for " : "library for ") + std::string(system_name(b.binary.format));
            // The last release had one for the wrong system between its programs.
            const bool repaired = !old_.has_program(a.binary.format) && new_.has_program(b.binary.format);
            if (repaired) return add(Level::note, "damaged", path, was, now);
            return lost("damaged", path, path, was, now);
        }
        // Some tools leave a wrong place for the table behind, so it only counts when the old file was complete.
        if (b.binary.cut && !a.binary.cut) return lost("damaged", path, path, "complete", "cut short, the table of its sections is missing");
        // PyInstaller packs everything behind this small program.
        if (a.binary.packed == "PyInstaller" && b.binary.packed.empty() && starts_archive(new_.text(new_index)))
            return lost("damaged", path, path, "program with other files inside", "the files inside are missing");
        if ((a.binary.packed_read || a.entry->closed) && !b.binary.packed_problem.empty())
            return lost("damaged", path, path, "the files inside can be read", b.binary.packed_problem);
        if (unread_before(a, b))
            add(Level::unknown, "packed", path, a.binary.packed + " put other files inside, which could not be read", "");
        if (!b.binary.packed.empty())
            add(Level::unknown, "packed", path, "",
                b.binary.packed + (b.binary.packed_read ? " put other files inside, only what they need from the system was compared"
                                                        : " put other files inside, which were not read"));
        for (const std::string& arch : a.binary.arch)
            if (!b.binary.arch.contains(arch) && !b.binary.arch.contains("any") && (arch != "any" || b.binary.program)) {
                std::string now;
                for (const std::string& n : b.binary.arch) now += (now.empty() ? "" : ", ") + n;
                if (still_runs(a, b, arch))
                    add(Level::note, "arch", path, arch, now);
                else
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

    // Every need of the files inside would look new.
    static bool unread_before(const File& a, const File& b) { return !a.binary.packed.empty() && !a.binary.packed_read && b.binary.packed_read; }

    // What the program of PyInstaller says without its archive, in versions 3 to 6.
    static bool starts_archive(const std::string& program) {
        for (const char* words : {"PyInstaller's embedded PKG archive", "Cannot open PyInstaller archive", "Cannot open self %s or archive"})
            if (program.find(words) != std::string::npos) return true;
        return false;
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
        // From a certificate for the developer's own machines to the one for everyone, same team.
        std::set<std::string> better;
        const std::string own = "appledevelopment", everyone = "developeridapplication";
        for (const auto& [id, name] : a.signers) {
            better.insert(id.starts_with(own) ? everyone + id.substr(own.size()) : id);
            // A company that changed or shortened its name keeps its number in the register.
            const auto number = a.registered.find(id);
            if (number == a.registered.end() || number->second.empty()) continue;
            for (const auto& [now_id, now_number] : b.registered)
                if (now_number == number->second) better.erase(id), better.insert(now_id);
        }
        const bool repaired = std::ranges::equal(better, b.signers, {}, {}, &std::pair<const std::string, std::string>::first);
        const Level level = !b.program || repaired                  ? Level::note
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
                    if (const auto v = options_.windows.find(f); v && *v > vista && !side.ships(f.library, side.files[i]))
                        raise("Windows", {*v, f.name + " from " + f.library, {}}, i);
            }
            for (const auto& [group, need] : b.needs) {
                const bool known = std::find(std::begin(groups), std::end(groups), group) != std::end(groups);
                if (!known && !group.starts_with("macOS")) continue;
                if (!need.library.empty() && side.ships(need.library, side.files[i])) continue;  // brings its own
                raise(group, need, i);
            }
        }
        return out;
    }

    // The Finder goes by the Info.plist of an application, see applications(). When
    // that names no macOS, the number in the main program is all there is.
    bool plist_decides(const File& f) const {
        const size_t app = f.path.find(".app/Contents/");
        if (app == std::string::npos) return false;
        const std::string main = f.path.substr(0, app) + ".app/Contents/MacOS/";
        return folder(f.path) != main || plist_number(new_.plist(f), "LSMinimumSystemVersion");
    }

    void compare_needs(const File& file, const std::map<std::string, Need>& a,
                       const std::map<std::string, Need>& b, bool at_start) {
        const std::string& path = file.path;
        const std::map<std::string, Need>& first = first_program(file);
        const auto covers = [](const std::map<std::string, Need>& all, const std::string& group, const Version& version) {
            if (const auto same = all.find(group); same != all.end() && version <= same->second.version) return true;
            const auto wanted = cpp_library(group, version);
            return wanted && std::any_of(all.begin(), all.end(), [&](const auto& item) { return cpp_library(item.first, item.second.version) >= wanted; });
        };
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
            if (macos && (!at_start || group.ends_with(packed_later) || plist_decides(file))) {
                add(Level::note, "macos", path, before, after);
            } else if (!at_start) {
                add(Level::note, "plugin", path, group + " " + before, group + " " + after);
            } else if (covers(a, group, now.version)) {
                add(Level::note, check, path, before, after + ", but the libstdc++ that the last one needed has it", same);
            } else if (covers(first, group, now.version)) {
                add(Level::note, check, path, before, after + ", but the program that the AppImage starts needed as much before");
            } else if (distribution_ && (group == "GLIBC" ? now.version <= Version{2, distribution_->glibc} : cpp_library(group, now.version).value_or(UINT64_MAX) <= distribution_->cpp)) {
                add(Level::note, check, path, before, after + ", but the package is for " + distribution_->name + ", which has it", same);
            } else if (group == "GLIBC" && now.version <= Version{2, 5}) {
                add(Level::note, check, path, before, after + ", but every Linux since 2007 has that", same);
            } else if (group != "GLIBC" && in_system_with(a, cpp_library(group, now.version))) {
                add(Level::note, check, path, before, after + ", but systems with the glibc that the last one needed have it", same);
            } else if ((group == "GLIBC" && now.version <= Version{2, 17} && !path.ends_with(".node")) || (new_.source.package() && file.binary.format != Format::elf)) {
                // See absent(). CentOS 7 has this one, and was the oldest system in wide use when its updates ended in 2024.
                add(options_.accepted.version(check, now.version) ? Level::accepted : Level::warning, check, path, before, after, same);
            } else if (group == "GLIBC" && path.ends_with(".node") && now.version <= Version{2, 17}) {
                add(Level::note, check, path, before, after + ", but Node.js needs 2.17 itself since version 12", same);
            } else {
                add(options_.accepted.version(check, now.version) ? Level::accepted : Level::lost, check, path, before,
                    after, same);
            }
        }
    }

    // Distributions update glibc and libstdc++ together. These are the lowest pairs of Ubuntu, Debian, Fedora and Enterprise Linux.
    static bool in_system_with(const std::map<std::string, Need>& needs, std::optional<uint64_t> cpp) {
        static const std::pair<Version, uint64_t> pairs[] = {{{2, 23}, 21}, {{2, 27}, 24}, {{2, 31}, 28}, {{2, 34}, 29}, {{2, 35}, 30}};
        const auto it = needs.find("GLIBC");
        return cpp && it != needs.end() && std::any_of(std::begin(pairs), std::end(pairs), [&](const auto& p) { return *cpp <= p.second && it->second.version >= p.first; });
    }

    // What the program that the last AppImage starts needed from the system. Where that one does not start,
    // nobody could use the other programs in there. Of several it is the one that needs the least.
    const std::map<std::string, Need>& first_program(const File& file) {
        static const std::map<std::string, Need> none;
        const std::string* const same = twin(file.entry->opened ? new_.opened.at(static_cast<size_t>(&file - new_.files.data())) : file.image);
        if (!same) return none;
        const auto [known, added] = first_.emplace(same, none);
        if (!added) return known->second;
        std::optional<std::map<std::string, Need>> least;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            // One called AppRun only starts another.
            if (!f.binary.program || f.entry->opened || f.image != same || base_name(f.path) == "AppRun" || !started(i)) continue;
            auto all = needs(old_, old_.loaded_with(i));
            if (!least) {
                least = std::move(all);
                continue;
            }
            std::erase_if(*least, [&](const auto& item) { return !all.contains(item.first); });
            for (auto& [group, need] : *least)
                if (all[group].version < need.version) need = all[group];
        }
        if (least) known->second = std::move(*least);
        return known->second;
    }

    void requirements() {
        const bool programs = std::any_of(old_.files.begin(), old_.files.end(),
                                          [](const File& f) { return f.binary.program; });
        std::set<size_t> started;
        using Needs = std::map<std::string, Need>;
        std::map<std::pair<size_t, size_t>, std::pair<Needs, Needs>> judged;  // by the content of both files
        std::set<std::string> new_functions, new_libraries;
        std::map<std::string, std::string> absent_libraries, absent_from_plugins;  // library -> file that loads it
        for (const auto& [a, b] : pairs_) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (!x.is_binary() || x.binary.format != y.binary.format) continue;
            if ((programs && !x.binary.program) || unread_before(x, y)) continue;
            const auto before = old_.loaded_with(a), now = new_.loaded_with(b);
            started.insert(now.begin(), now.end());
            // Hard links to a program that loads nothing from the release need all the same.
            const bool alone = before.size() == 1 && now.size() == 1;
            const auto known = alone ? judged.find({x.first, y.first}) : judged.end();
            if (known != judged.end()) {
                compare_needs(y, known->second.first, known->second.second, true);
                continue;
            }
            auto was = needs(old_, before), is = needs(new_, now);
            compare_needs(y, was, is, true);
            new_names(before, now, new_functions, new_libraries, absent_libraries);
            if (alone) judged.emplace(std::pair(x.first, y.first), std::pair(std::move(was), std::move(is)));
        }
        for (const auto& [a, b] : pairs_) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (started.contains(b) || !x.is_binary() || x.binary.format != y.binary.format) continue;
            auto known = judged.find({x.first, y.first});
            if (known == judged.end())
                known = judged.emplace(std::pair(x.first, y.first), std::pair(needs(old_, {a}), needs(new_, {b}))).first;
            compare_needs(y, known->second.first, known->second.second, false);
            for (const std::string& name : y.binary.libraries)
                if (never_in_system(y.binary.format, name) && !new_.ships(name, y) && !needed_before(name)) absent_from_plugins.emplace(name, y.path);
        }
        const auto absence = [&](const std::string& name) {
            return new_.by_name.contains(lower(base_name(name))) ? "no library with this name here fits" : "it is neither here nor part of the system";
        };
        for (const auto& [name, user] : absent_from_plugins)
            if (!absent_libraries.contains(name)) add(Level::note, "library", name, "not needed", user + " loads it, and " + absence(name));
        for (const auto& [name, user] : absent_libraries) {
            if (later_than_windows_7(name)) {
                const std::string late = user + " loads it at start, and Windows 7 does not have it";
                if (const File* before = needed_before(name))
                    add(Level::note, "library", name, "needed by " + before->path, late);
                else
                    absent(name, late);
                continue;
            }
            const std::string now = user + " loads it at start, and " + absence(name);
            if (const File* before = needed_before(name))
                add(Level::note, "library", name, "needed by " + before->path, now);
            else
                absent(name, now);
        }
        for (const std::string& name : new_libraries)
            add(Level::note, "library", name, "",
                name == c_runtime_of_windows ? "newly needed, only Windows 10 and newer always have it"
                                             : "newly needed, not in the release");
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

    // A program for Windows in a .deb or .rpm often lies there unused.
    void absent(const std::string& library, const std::string& now) {
        if (new_.source.package() && library.find(".so") == std::string::npos)
            doubt("library", library, library, "not needed", now);
        else
            lost("library", library, library, "not needed", now);
    }

    // A file of the last release that already needed this library from outside, or another one of the same runtime.
    const File* needed_before(const std::string& name) const {
        const std::string wanted = lower(base_name(name));
        const int studio = visual_studio(wanted);
        const bool late = later_part(wanted);  // one is as bad as another for version 7
        for (const File& f : old_.files)
            for (const std::string& l : f.binary.libraries)
                if (const std::string had = lower(base_name(l)); (late ? later_part(had) && !in_runtime_update(had, f.binary) : had == wanted || (studio && visual_studio(had) == studio)) && !old_.ships(l, f)) return &f;
        return nullptr;
    }

    // The oldest macOS for the main program of an application. When its Info.plist does not
    // say which one that is, the one for the oldest macOS counts.
    std::optional<Version> main_program_macos(const std::string& plist) const {
        const auto main = plist_text(old_.text_of(plist), "CFBundleExecutable");
        std::optional<Version> out;
        for (const File& f : old_.files) {
            if (!f.binary.program || folder(f.path) != folder(plist) + "MacOS/") continue;
            const auto oldest = old_.oldest_macos(f);
            if (main && base_name(f.path) == *main) return oldest;
            if (oldest && (!out || newer(*out, *oldest))) out = oldest;
        }
        return out;
    }

    // The Finder refuses to open an application on an older macOS than this.
    void applications() {
        for (const auto& [a, b] : pairs_) {
            const std::string& path = new_.files[b].path;
            if (!path.ends_with(".app/Contents/Info.plist")) continue;
            const char* const key = "LSMinimumSystemVersion";
            auto before = plist_number(old_.text(a), key);
            const auto now = plist_number(new_.text(b), key);
            const bool named = before.has_value();
            if (!named) before = main_program_macos(old_.files[a].path);
            if (!now || (before && !newer(*now, *before))) continue;
            if (const size_t outer = path.find(".app/Contents/"); outer + 24 != path.size()) {
                // An application inside another one is not started where the outer one is refused.
                const auto limit = plist_number(old_.text_of(path.substr(0, outer) + ".app/Contents/Info.plist"), key);
                if (limit && !newer(*now, *limit)) continue;
            }
            const Level level = !before                                   ? Level::note  // the limit may be old and only new here
                                : options_.accepted.version("macos", *now) ? Level::accepted
                                                                           : Level::lost;
            add(level, "macos", path, before ? to_string(*before) + "  " + (named ? key : "declared in the program") : "not named",
                to_string(*now) + "  " + key);
        }
    }

    // Functions and libraries from outside the release that the old one did not use.
    void new_names(const std::vector<size_t>& before, const std::vector<size_t>& now, std::set<std::string>& functions,
                   std::set<std::string>& libraries, std::map<std::string, std::string>& absent) const {
        std::set<std::string> known_functions, known_libraries;
        std::set<int> studios;  // Visual Studio runtimes the user had to have already
        bool runtime_before = false, late_before = false;  // the C runtime of Windows, and parts that version 7 never has
        for (const size_t i : before) {
            const Binary& b = old_.files[i].binary;
            for (const Import& f : b.imports) known_functions.insert(f.name);
            for (const std::string& l : b.libraries) {
                const std::string name = lower(base_name(l));
                known_libraries.insert(name);
                if (old_.ships(l, old_.files[i])) continue;
                const bool updated = universal_runtime(name) || in_runtime_update(name, b);
                runtime_before |= updated, late_before |= !updated && later_part(name);
                studios.insert(visual_studio(name));
            }
        }
        const auto& oldest = new_.files[now[0]].binary.subsystem;  // reported as "windows"
        const bool for_windows_10 = oldest && *oldest >= Version{10, 0}, for_windows_8 = oldest && *oldest >= Version{6, 2};
        for (const size_t i : now) {
            const Binary& b = new_.files[i].binary;
            for (const Import& f : b.imports)
                if (!known_functions.contains(f.name) && !new_.ships(f.library, new_.files[i]) && !c_runtime(f.library) &&
                    !options_.windows.find(f))
                    functions.insert(f.name + " (" + f.library + ")");
            for (const std::string& l : b.libraries) {
                const std::string name = lower(base_name(l));
                // The same name can stand for more than before, a function of Windows 8.
                const bool late = later_part(name) && !in_runtime_update(name, b) && !old_.by_name.contains(name);
                if ((known_libraries.contains(name) && !late) || new_.ships(name, new_.files[i]) || part_of_glibc(name)) continue;
                if (never_in_system(b.format, l) && !studios.contains(visual_studio(name) ? visual_studio(name) : -1)) {
                    absent.emplace(l, new_.files[i].path);
                    continue;
                }
                // Any other path of macOS is part of the system.
                if (b.format == Format::macho && (!l.starts_with("@rpath/") || swift_of_system(l))) continue;
                if (universal_runtime(name) || in_runtime_update(name, b)) {
                    if (!for_windows_10 && !studios.contains(140) && !runtime_before) libraries.insert(c_runtime_of_windows);
                    continue;
                }
                if (later_part(name)) {
                    if (!for_windows_8 && !late_before) absent.emplace(name, new_.files[i].path);
                    continue;
                }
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
                if (!newer(*now, *was))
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
                found.empty() ? "not a program in both releases" : options_.main.empty() ? "several programs, name one with --main" : "several programs have this name, give the path of one with --main");
            return;
        }
        const File &a = old_.files[found[0].first], &b = new_.files[found[0].second];
        if (!b.error.empty()) return;  // same_file() has said why
        const Version none{0, 0, 0, 0};
        const auto &was_field = a.binary.file_version, &now_field = b.binary.file_version;
        // Some projects never touch the field. It stays the same and differs
        // from the number of the release, so it says nothing.
        const auto unused = [&](const Version& was, const Version& now) {
            return was == now && !options_.old_version.empty() && !build_of(was, *parse_version(options_.old_version));
        };
        if (was_field && *was_field != none && !(now_field && unused(*was_field, *now_field))) {
            const auto& now = now_field;
            if (!now) return add(Level::warning, "version", b.path, to_string(*was_field), "no version field any more");
            // The number of the tool that made a setup program, for example.
            if (!options_.old_version.empty() && !options_.new_version.empty() && *now < *was_field &&
                !build_of(*was_field, *parse_version(options_.old_version)) && !build_of(*now, *parse_version(options_.new_version)))
                return add(Level::note, "version", b.path, to_string(*was_field), to_string(*now) + ", and neither is the number of the release");
            if (*now <= *was_field) not_risen(a, b, *was_field, *was_field == *now, to_string(*was_field), to_string(*now));
            return;
        }
        const std::string plist_a = old_.plist(a), plist_b = new_.plist(b);
        auto was = plist_version(plist_a), now = plist_version(plist_b);
        const bool equal = was && now && !newer(was->first, now->first) && !newer(now->first, was->first);
        if (equal) now->first = was->first;  // 1.4 and 1.4.0
        // Some tools for applications write 0.0.0 there.
        const auto zero = [](const Version& v) { return std::all_of(v.begin(), v.end(), [](uint64_t part) { return part == 0; }); };
        if (was && now && zero(was->first) && zero(was->second) && *was == *now) was.reset();
        if (was && !(now && was->second == now->second && unused(was->first, now->first))) {
            if (!now && plist_b.find("CFBundleShortVersionString") != std::string::npos)
                add(Level::unknown, "version", b.path, "Info.plist " + shown(*was), "Info.plist without a number");
            else if (!now || *now <= *was)
                not_risen(a, b, was->first, now && *was == *now, "Info.plist " + shown(*was), now ? "Info.plist " + shown(*now) : "none");
            return;
        }
        if (new_.has_folder(folder(b.path) + "resources/app.asar"))
            return add(Level::unknown, "version", b.path, "", "an Electron application, its number is not in the program");
        version_text(b.path, old_.text(found[0].first) + '\n' + plist_a, new_.text(found[0].second) + '\n' + plist_b);
    }

    // Certain when the number was the one of the last release, and the program is the same or its number fell. Otherwise it
    // can be the number of something else, or nobody changed it in a new program.
    void not_risen(const File& a, const File& b, const Version& was, bool equal, const std::string& before, const std::string& now) {
        const bool follows = !options_.old_version.empty() && build_of(was, *parse_version(options_.old_version));
        const bool same = equal && old_.source.read(a.first) == new_.source.read(b.first);
        if (!options_.main.empty() || (follows && (same || !equal)))
            lost("version", b.path, b.path, before, now);
        else
            doubt("version", b.path, b.path, before, now + (follows ? ", but it is another program" : ", which may not be the number of the release"));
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
        const std::vector<std::string> own{lower(base_name(path)), lower(options_.name)};
        // The files of 1.9.7.0 often say 1.9.7.
        const auto look = [&](const std::string& text, std::string number, const std::string& other) {
            auto found = find_version(text, number, own);
            while (found.empty() && number.ends_with(".0") && std::count(number.begin(), number.end(), '.') > 2) {
                number.resize(number.size() - 2);
                if (number == other || other.starts_with(number + '.')) break;  // then it says nothing
                found = find_version(text, number, own);
            }
            return found;
        };
        const auto places = look(a, was, now);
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
        const auto risen = look(b, now, was);
        const bool leftover = same_place(look(b, was, now));
        if (!risen.empty() && (!leftover || same_place(risen))) return;
        if (!risen.empty()) return unknown("contains both " + was + " and " + now);
        if (leftover) return lost("version", path, path, "contains " + was, "still contains " + was + ", not " + now);
        unknown("the new program does not contain " + now);
    }

    // Libraries that no other file in their AppImage loads or names. Nobody outside can
    // load them. A name without a number may be a plugin, which programs find by its folder.
    std::set<size_t> never_named(const std::set<size_t>& loaded) const {
        std::map<size_t, std::string> left;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            const std::string name = base_name(f.path);
            const size_t end = name.find(".so.");
            if (f.binary.format != Format::elf || f.binary.program || pairs_.contains(i) || loaded.contains(i) || !name.starts_with("lib") ||
                name.starts_with("libnss_") ||  // glibc puts these names together itself
                end == std::string::npos || end < 4 || !f.image) continue;
            left[i] = name.substr(3, end - 3);
        }
        for (size_t i = 0; i < old_.files.size() && !left.empty(); ++i) {
            const File& f = old_.files[i];
            if (!f.image || f.entry->opened || f.entry->same != no_entry) continue;
            if (std::any_of(papers.begin(), papers.end(), [&](const char* p) { return f.path.find(p) != std::string::npos; })) continue;
            const std::string all = f.entry->link.empty() ? old_.text(i) : f.entry->link;
            // Scripts can leave out the "lib". In a program the bare word may mean anything.
            const std::string front = f.is_binary() ? "lib" : "";
            std::erase_if(left, [&](const auto& item) {
                return f.image == old_.files[item.first].image && plain_library(f.path) != plain_library(old_.files[item.first].path) && all.find(front + item.second) != std::string::npos;
            });
        }
        std::set<size_t> out;
        for (const auto& [i, name] : left) out.insert(i);
        return out;
    }

    // Libraries that a program next to them contains now. It has two in five of the texts that
    // only the library had before. A smaller library that names such a one goes with it, as
    // libEGL with libGLESv2 in applications with a browser inside.
    std::set<size_t> linked_in(const std::set<size_t>& loaded) const {
        std::map<size_t, std::vector<size_t>> left;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (f.is_binary() && !f.binary.program && !pairs_.contains(i) && !loaded.contains(i) && f.entry->link.empty()) left[i] = texts(old_.source.read(i));
        }
        std::set<size_t> out;
        for (const auto& [a, b] : pairs_) {
            const File &x = old_.files[a], &y = new_.files[b];
            if (!x.binary.program || !y.is_binary()) continue;
            std::vector<size_t> before, now;  // read when needed
            for (const auto& [i, all] : left) {
                if (out.contains(i) || old_.files[i].binary.format != y.binary.format || folder(old_.files[i].path) != folder(x.path)) continue;
                if (now.empty()) before = texts(old_.source.read(a)), now = texts(new_.source.read(b));
                std::vector<size_t> own, moved;
                std::set_difference(all.begin(), all.end(), before.begin(), before.end(), std::back_inserter(own));
                std::set_intersection(own.begin(), own.end(), now.begin(), now.end(), std::back_inserter(moved));
                if (own.size() >= 100 && moved.size() * 5 >= own.size() * 2) out.insert(i);
            }
        }
        const std::set<size_t> large = out;
        for (const auto& [i, all] : left)
            for (const size_t k : large)
                if (folder(old_.files[i].path) == folder(old_.files[k].path) && all.size() < left.at(k).size() &&
                    old_.text(i).find(base_name(old_.files[k].path).substr(0, base_name(old_.files[k].path).find('.', 1))) != std::string::npos)
                    out.insert(i);
        return out;
    }

    // `name` is what the file asks for. The library itself can have a longer number, as libz.so.1.3 for libz.so.1.
    struct User {
        std::string path, name;
    };

    // Libraries for Windows and macOS without a counterpart that nothing in the new release names, when the files explain it.
    struct Unnamed {
        std::map<size_t, size_t> renamed;  // the one with another number or ending in its place
        std::set<size_t> strays;  // that nothing in the last release loaded or named either
    };
    Unnamed unnamed_now(const std::set<size_t>& was_loaded, const std::map<size_t, User>& still_loaded) const {
        Unnamed out;
        std::map<size_t, std::string> left, modules;  // without the ending, and a .dll with it
        std::multimap<uint32_t, std::string> words;
        const auto look_for = [&](const std::string& word) {
            uint32_t four = 0;
            for (size_t k = 0; k < 4; ++k) four = four << 8 | static_cast<uint8_t>(word[k]);
            if (const auto [from, to] = words.equal_range(four); std::none_of(from, to, [&](const auto& w) { return w.second == word; })) words.emplace(four, word);
        };
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (!f.is_binary() || f.binary.program || f.binary.format == Format::elf || f.image || pairs_.contains(i) || was_loaded.contains(i) || still_loaded.contains(i)) continue;
            const std::string plain = plain_library(f.path), word = plain.substr(0, plain.find('.')), name = lower(base_name(f.path));
            if (word.size() < 4) continue;  // turns up anywhere
            look_for(left[i] = word);
            if (name.ends_with(".dll")) look_for(modules[i] = name);
        }
        const auto whole = [](const File& f) { return f.entry->link.empty() && f.entry->same == no_entry && !f.entry->opened && f.entry->size; };
        const auto read = [&](const Side& side, size_t i) {
            try {
                return words_in(side.source.read(i), words);
            } catch (const Damaged&) {  // it could name all of them
                std::set<std::string> all;
                for (const auto& [four, word] : words) all.insert(word);
                return all;
            }
        };
        for (size_t k = 0; k < new_.files.size() && !(left.empty() && modules.empty()); ++k)
            if (whole(new_.files[k])) {
                const std::set<std::string> now = read(new_, k);
                const auto named = [&](const auto& item) { return now.contains(item.second); };
                std::erase_if(left, named), std::erase_if(modules, named);
            }

        std::set<size_t> taken;
        for (const auto& [a, b] : pairs_) taken.insert(b);
        const auto fits = [&](size_t i, size_t k) {
            const Binary &a = old_.files[i].binary, &b = new_.files[k].binary;
            return !taken.contains(k) && a.format == b.format && !b.program && (b.arch.contains("any") || std::ranges::includes(b.arch, a.arch));
        };
        // demo13.dll and demo14.dll, when neither release has another one. With more of them the numbers can stand for
        // languages or kinds, and a program puts the name together.
        std::map<std::string, std::array<std::vector<size_t>, 2>> numbered;
        for (size_t i = 0; i < old_.files.size() && !left.empty(); ++i)
            if (old_.files[i].is_binary()) numbered[lower(without_numbers(old_.files[i].path))][0].push_back(i);
        for (size_t k = 0; k < new_.files.size() && !left.empty(); ++k)
            if (new_.files[k].is_binary()) numbered[lower(without_numbers(new_.files[k].path))][1].push_back(k);
        for (const auto& [name, both] : numbered)
            if (base_name(name).find('#') != std::string::npos && both[0].size() == 1 && both[1].size() == 1 && left.contains(both[0][0]) && fits(both[0][0], both[1][0]))
                out.renamed.insert({both[0][0], both[1][0]});
        // demo.dll and demo.pyd. Python code names both without the ending.
        for (const auto& [i, name] : modules)
            if (const auto other = new_.by_path.find(old_.files[i].path.substr(0, old_.files[i].path.size() - 3) + "pyd"); other != new_.by_path.end() && fits(i, other->second))
                out.renamed.insert({i, other->second});

        // The linker names a numbered library of MinGW, such as libhistory8.dll, in every file that uses it, and Windows looks
        // for it next to the program. Elsewhere it can be a plugin whose name ends with a number.
        std::erase_if(left, [&](const auto& item) {
            const std::string &path = old_.files[item.first].path, name = lower(base_name(path));
            return !old_.program_folders.contains(folder(path)) || !name.starts_with("lib") || !name.ends_with(".dll") || !std::isdigit(static_cast<unsigned char>(name[name.size() - 5]));
        });
        for (size_t i = 0; i < old_.files.size() && !left.empty(); ++i)
            if (whole(old_.files[i])) {
                const std::set<std::string> before = read(old_, i);
                std::erase_if(left, [&](const auto& item) { return before.contains(item.second) && plain_library(old_.files[item.first].path) != plain_library(old_.files[i].path); });
            }
        for (const auto& [i, word] : left) out.strays.insert(i);
        return out;
    }

    // A file with the same name for the same system and processor. Translations for .NET have one name for every language.
    bool copy_left(const File& f) const {
        const auto [from, to] = new_.by_name.equal_range(lower(base_name(f.path)));
        return std::any_of(from, to, [&](const auto& other) {
            const Binary& b = new_.files[other.second].binary;
            return b.format == f.binary.format && (b.arch.contains("any") || std::ranges::includes(b.arch, f.binary.arch));
        });
    }

    // tool-1.4.exe is called like tool-1.5.zip.
    bool named_like(const std::string& path) const {
        return called_like(path, options_.name) || called_like(without_versions(path), without_versions(options_.name));
    }

    bool main_program(const File& f) const {
        if (!f.binary.program) return false;
        if (options_.main.empty())
            return named_like(f.path) && std::none_of(new_.files.begin(), new_.files.end(), [&](const File& other) { return other.binary.program && named_like(other.path); });
        return without_versions(f.path) == without_versions(options_.main) || without_versions(base_name(f.path)) == without_versions(options_.main);
    }

    // A program or library that nothing loads at start. In an AppImage most of these are plugins of
    // others that came and went with the build image, and the files do not say who needed them. Only
    // a program that the AppImage starts itself is certain to be missed.
    // Elsewhere only the main program is, and everywhere the one that --main names.
    void missing(size_t index) {
        const File& f = old_.files[index];
        const char* const kind = f.binary.program ? "program" : "library";
        if ((f.image && f.binary.program && started(index)) || ((!f.image || !options_.main.empty()) && main_program(f)))
            lost("gone", f.path, f.path, kind, "not in the new release");
        else
            doubt("gone", f.path, f.path, kind, "not in the new release");
    }

    void still_needed(const File& f, const User& user) {
        const std::string now = "not in the new release, but " + user.path + " loads it at start";
        const bool everywhere = f.image && std::find(of_every_desktop.begin(), of_every_desktop.end(), base_name(user.name)) != of_every_desktop.end();
        if (everywhere && !options_.accepted.name("gone", f.path))
            add(Level::warning, "gone", f.path, "library", now + ". Every desktop should have it");
        else
            lost("gone", f.path, f.path, "library", now);
    }

    // What the menu entries and the first script of an old AppImage say.
    struct Start {
        std::set<std::string> programs;  // that AppRun is, or is a link to
        std::string text;
        std::set<std::string> words;  // of the text
    };
    static bool in_word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.'; }

    void read_starts() {
        for (const std::string& image : old_.images) starts_[&image];
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (!f.image) continue;
            size_t from = i;
            if (!f.entry->link.empty()) {
                const auto [end, place] = old_.follow(i);
                if (end != Side::End::file) continue;
                from = place;
                if (const File& to = old_.files[from]; to.binary.program || !to.script.empty()) aliases_[from].push_back(base_name(f.path));
            }
            if (folder(f.path) != *f.image || !(f.path.ends_with(".desktop") || base_name(f.path) == "AppRun")) continue;
            Start& start = starts_[f.image];
            start.programs.insert(old_.files[from].path);
            if (!old_.files[from].is_binary()) start.text += old_.text(from) + '\n';
        }
        for (auto& [image, start] : starts_)
            for (size_t i = 0, from = 0; i < start.text.size(); ++i)
                if (!in_word(start.text[i])) {
                    if (i > from) start.words.insert(start.text.substr(from, i - from));
                    from = i + 1;
                }
    }

    static bool names(const Start& start, const std::string& name) {
        if (std::all_of(name.begin(), name.end(), in_word)) return start.words.contains(name);
        for (size_t at = start.text.find(name); at != std::string::npos; at = start.text.find(name, at + 1))
            if ((at == 0 || !in_word(start.text[at - 1])) && !in_word(start.text[at + name.size()])) return true;
        return false;
    }
    // Whether the menu entry or the first script of its AppImage names a link to the file, or is one.
    bool starts_link(size_t index) {
        if (starts_.empty()) read_starts();
        const Start& start = starts_.at(old_.files[index].image);
        if (start.programs.contains(old_.files[index].path)) return true;
        const auto links = aliases_.find(index);
        return links != aliases_.end() && std::any_of(links->second.begin(), links->second.end(), [&](const std::string& name) { return names(start, name); });
    }
    // The same, or it names the program itself.
    bool started(size_t index) { return starts_link(index) || names(starts_.at(old_.files[index].image), base_name(old_.files[index].path)); }

    // Files of an AppImage whose content another file of the new one has now, such as the loaders
    // for pictures that became part of their library. It has two in five of the texts that no
    // other file had before.
    std::set<size_t> joined(const std::map<size_t, User>& still_loaded) const {
        struct Text {
            uint32_t files = 0;  // how many old files have it
            size_t missing = 0;  // the last one of them that has no counterpart
        };
        std::unordered_map<size_t, Text> all;
        std::vector<size_t> left;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (!f.is_binary() || pairs_.contains(i) || still_loaded.contains(i) || f.entry->opened || !f.entry->link.empty() || !f.image) continue;
            left.push_back(i);
            for (const size_t text : texts(old_.source.read(i))) all[text].missing = i;
        }
        if (left.empty()) return {};
        const auto whole = [](const File& f) { return f.is_binary() && f.entry->link.empty() && f.entry->same == no_entry && !f.entry->opened; };
        std::set<size_t> copied;
        for (const File& f : old_.files) copied.insert(f.entry->same);
        for (size_t i = 0; i < old_.files.size(); ++i)
            if (whole(old_.files[i]))
                for (const size_t text : texts(old_.source.read(i)))
                    if (const auto it = all.find(text); it != all.end()) it->second.files += copied.contains(i) ? 2 : 1;
        std::map<size_t, size_t> own;  // how many texts only this file had
        for (const auto& [text, t] : all)
            if (t.files == 1) ++own[t.missing];
        std::set<size_t> out;
        for (size_t k = 0; k < new_.files.size() && out.size() < left.size(); ++k) {
            const File& f = new_.files[k];
            if (!whole(f) || !f.image) continue;
            std::map<size_t, size_t> both;
            for (const size_t text : texts(new_.source.read(k)))
                if (const auto it = all.find(text); it != all.end() && it->second.files == 1) ++both[it->second.missing];
            for (const auto& [i, count] : both)
                if (own[i] >= 5 && old_.files[i].binary.format == f.binary.format && std::ranges::includes(f.binary.arch, old_.files[i].binary.arch) &&
                    same_image(old_.files[i], f) && count * 5 >= own[i] * 2) out.insert(i);
        }
        return out;
    }

    // The list of files in an .asar archive, the format of Electron: sizes, then JSON.
    // Empty when it is cut off.
    static std::string asar_list(const std::string& archive) {
        if (archive.size() < 16) return {};
        uint32_t size = 0;
        for (int i = 3; i >= 0; --i) size = size << 8 | static_cast<uint8_t>(archive[12 + static_cast<size_t>(i)]);
        if (size > archive.size() - 16) return {};
        const std::string list = archive.substr(16, size);
        size_t depth = 0;
        for (size_t at = 0; at < list.size(); ++at) {
            if (list[at] == '"')
                for (++at; at < list.size() && list[at] != '"'; ++at) at += list[at] == '\\';
            else if (list[at] == '{')
                ++depth;
            else if (list[at] == '}' && depth-- == 0)
                return {};
        }
        return depth ? std::string{} : list;
    }

    // Whether the list has this folder. Nothing when the list cannot be read.
    static std::optional<bool> asar_has(const std::string& list, const std::string& folder) {
        const std::string open = "{\"files\":{";
        const auto text_end = [&](size_t at) {  // behind the closing quote
            for (++at; at < list.size() && list[at] != '"'; ++at)
                if (list[at] == '\\') ++at;
            return at + 1;
        };
        size_t at = 0;
        for (size_t from = 0; from < folder.size();) {
            if (list.compare(at, open.size(), open) != 0) return from ? std::optional(false) : std::nullopt;
            at += open.size();
            const size_t slash = std::min(folder.find('/', from), folder.size());
            const std::string wanted = '"' + folder.substr(from, slash - from) + '"';
            from = slash + 1;
            for (bool found = false; !found;) {
                if (at < list.size() && list[at] == '}') return false;
                if (at >= list.size() || list[at] != '"') return std::nullopt;
                const size_t name = at;
                at = text_end(at);
                found = list.compare(name, at - name, wanted) == 0;
                if (at >= list.size() || list[at++] != ':') return std::nullopt;
                if (found) break;
                size_t depth = 0;
                do {
                    if (at >= list.size()) return std::nullopt;
                    if (list[at] == '"') {
                        at = text_end(at);
                        continue;
                    }
                    depth += list[at] == '{', depth -= list[at] == '}' && depth;
                    ++at;
                } while (depth);
                if (at < list.size() && list[at] == ',') ++at;
            }
        }
        return true;
    }

    // The packages that code in the archive asks for, as in require("name") or import a from "name/part".
    static std::set<std::string> asked(const std::string& code) {
        std::set<std::string> out;
        for (size_t at = code.find_first_of("\"'`"); at != std::string::npos; at = code.find_first_of("\"'`", at + 1)) {
            size_t start = at;
            const auto skip_spaces = [&] { while (start && code[start - 1] == ' ') --start; };
            if (start && code[start - 1] == '\\') --start;  // code in a text
            skip_spaces();
            const bool call = start && code[start - 1] == '(';
            if (call) --start, skip_spaces();
            const std::string_view before = std::string_view(code).substr(start < 7 ? 0 : start - 7, std::min<size_t>(start, 7));
            if (!before.ends_with("import") && !(call ? before.ends_with("require") || before.ends_with("resolve") : before.ends_with("from"))) continue;
            size_t end = at + 1;
            const bool scoped = end < code.size() && code[end] == '@';
            for (int parts = 0; end < code.size() && end - at < 300 && std::string_view("\"'`\\").find(code[end]) == std::string_view::npos; ++end)
                if (code[end] == '/' && ++parts > scoped) break;
            out.insert(code.substr(at + 1, end - at - 1));
        }
        return out;
    }

    // Native parts of a package that an application with Electron no longer has. They lie next to
    // its archive, and the archive lists them, so a forgotten one is still in the list.
    std::set<size_t> dropped_from_asar() const {
        std::map<std::string, std::vector<std::pair<size_t, std::string>>> left;  // archive -> files and their packages
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const std::string &path = old_.files[i].path, next = ".asar.unpacked/", modules = "node_modules/";
            const size_t at = path.find(next), last = path.rfind(modules);
            if (pairs_.contains(i) || !old_.files[i].is_binary() || at == std::string::npos || last == std::string::npos || last < at) continue;
            size_t end = path.find('/', last + modules.size());
            if (end != std::string::npos && path[last + modules.size()] == '@') end = path.find('/', end + 1);
            if (end == std::string::npos) continue;
            left[path.substr(0, at) + ".asar"].emplace_back(i, path.substr(at + next.size(), end - at - next.size()));
        }
        std::set<size_t> out;
        for (const auto& [archive, all] : left) {
            const auto place = old_.by_path.find(archive);
            const auto same = place == old_.by_path.end() ? pairs_.end() : pairs_.find(place->second);
            if (same == pairs_.end()) continue;
            const std::string before = asar_list(old_.text(same->first)), now = new_.text(same->second), list = asar_list(now);
            const std::set<std::string> wanted = asked(now);
            for (const auto& [i, package] : all) {
                if (asar_has(before, package) != std::optional(true) || asar_has(list, package) != std::optional(false)) continue;
                if (!wanted.contains(package.substr(package.rfind("node_modules/") + 13))) out.insert(i);
            }
        }
        return out;
    }

    void gone() {
        // Who loads each old library at start, before and now.
        std::set<size_t> was_loaded;
        std::map<size_t, User> still_loaded;
        std::map<size_t, std::string> out_of_place;  // the same, from a folder where Windows does not look
        std::map<std::string, std::string> refers;  // name -> file of the new release
        std::set<std::string> referred;
        std::map<std::string, std::vector<const File*>> shipped;  // by plain name
        std::set<std::string> unlisted;  // what files refer to that belong to no .deps.json
        std::set<Format> kinds;
        bool known = true;
        for (const File& f : old_.files) {
            for (const std::string& name : f.binary.libraries)
                if (const auto i = old_.library(f, name)) was_loaded.insert(*i);
            referred.insert(f.binary.references.begin(), f.binary.references.end());
        }
        for (const File& f : new_.files)
            for (const std::string& name : f.binary.references) {
                refers.emplace(name, f.path);
                if (!new_.packages_for(f.path)) unlisted.insert(name);
            }
        std::map<size_t, size_t> to_old;
        for (const auto& [a, b] : pairs_) to_old.emplace(b, a);
        for (size_t k = 0; k < new_.files.size(); ++k) {
            const File& f = new_.files[k];
            const auto before = to_old.find(k);
            const std::string place = before == to_old.end() ? other_path(f) : old_.files[before->second].path;
            for (const std::string& name : f.binary.libraries)
                if (const auto i = old_.library(f, name, place, twins_.empty() ? std::nullopt : std::optional(twin(f.image)))) {
                    const auto now = new_.library(f, name);
                    const bool on_windows = f.binary.format == Format::pe;
                    const bool found = now && (!on_windows || new_.windows_finds(new_.files[*now], f.path));
                    if (found) continue;
                    if (on_windows && !old_.windows_finds(old_.files[*i], place)) {
                        if (!now) out_of_place.emplace(*i, f.path);
                        continue;
                    }
                    if (swift_of_system(name))
                        if (const auto least = new_.oldest_macos(f); least && !newer(first_swift, *least)) continue;
                    still_loaded.emplace(*i, User{f.path, name});
                }
            known = known && f.binary.references_known;
            if (f.is_binary()) shipped[plain_library(f.path)].push_back(&f), kinds.insert(f.binary.format);
        }
        for (size_t i = 0; i < new_.files.size(); ++i) namesakes_[plain_library(new_.files[i].path)].push_back(i);

        // demo.dll for libdemo.so of another system, or for another processor. For one system demo.exe, demo.dll and
        // libdemo.dll are three files.
        const auto of_another_kind = [&](const File& f, const std::string& plain) {
            const auto prefix = [](const File& x) { return lower(base_name(x.path)).starts_with("lib"); };
            const auto same = shipped.find(plain);
            return same != shipped.end() && std::any_of(same->second.begin(), same->second.end(), [&](const File* x) {
                return x->binary.program == f.binary.program && (x->binary.format != f.binary.format || prefix(*x) == prefix(f));
            });
        };

        std::set<size_t> taken;
        for (const auto& [a, b] : pairs_) taken.insert(b);
        // Without a program people link to the library, and then its name matters.
        const bool has_program = std::any_of(new_.files.begin(), new_.files.end(), [](const File& f) { return f.binary.program; });
        const bool tests_only = std::none_of(new_.files.begin(), new_.files.end(), [](const File& f) { return f.binary.program && !for_tests(f.path); });
        const auto libraries = has_program ? other_names(pairs_, false) : std::map<size_t, size_t>{};

        const std::set<size_t> unnamed = never_named(was_loaded);
        const std::set<size_t> inside = linked_in(was_loaded);
        const Unnamed now_unnamed = known ? unnamed_now(was_loaded, still_loaded) : Unnamed{};
        const std::set<size_t> named = still_named(changed_);
        const std::set<size_t> elsewhere = joined(still_loaded), unpacked = dropped_from_asar();
        std::vector<std::string> files, unused, runtime, dropped, linked, packages, own;
        std::map<Format, std::vector<std::string>> systems;  // nothing left for these
        // An application for .NET names the version it needs in this file. One for the older .NET Framework has none.
        const bool of_net = std::any_of(new_.files.begin(), new_.files.end(), [](const File& f) { return f.path.ends_with(".runtimeconfig.json"); });
        bool runtime_loaded = false;
        for (size_t i = 0; i < old_.files.size(); ++i) {
            const File& f = old_.files[i];
            if (pairs_.contains(i)) continue;
            const std::string &path = f.path, plain = plain_library(path);
            const auto user_at_start = still_loaded.find(i);
            if (!f.is_binary() || foreign(f) || (user_at_start == still_loaded.end() && moved(f, taken)))
                files.push_back(path);
            else if (!kinds.empty() && !kinds.contains(f.binary.format) &&
                     (old_.has_program(f.binary.format) || std::none_of(old_.files.begin(), old_.files.end(), [](const File& x) { return x.binary.program; })))
                systems[f.binary.format].push_back(path);
            else if (user_at_start == still_loaded.end() &&
                     (updated_framework(f) || taken_over(f) || (for_tests(path) && !tests_only)))
                files.push_back(path);
            else if (part_of_windows_10(lower(base_name(path))))
                runtime.push_back(path), runtime_loaded |= still_loaded.contains(i);
            else if (f.binary.format == Format::pe && in_every_windows(lower(base_name(path))) && (user_at_start != still_loaded.end() || out_of_place.contains(i)))
                own.push_back(path);
            else if (user_at_start != still_loaded.end())
                still_needed(f, user_at_start->second);
            else if (const auto loader = out_of_place.find(i); loader != out_of_place.end() && !refers.contains(plain))
                doubt("gone", path, path, "library", "not in the new release, but " + loader->second + " loads it at start, from a folder where Windows does not look");
            else if (inside.contains(i) || elsewhere.contains(i))
                linked.push_back(path);
            else if (unpacked.contains(i))
                packages.push_back(path);
            else if (!f.binary.program && !refers.contains(plain) && (was_loaded.contains(i) || unnamed.contains(i) || compiler_runtime(lower(base_name(path)))))
                unused.push_back(path);
            else if (dropped_package(f, unlisted))
                dropped.push_back(path);
            else if (of_another_kind(f, plain) && (!has_program || f.image || !copy_left(f)))  // the same name for another system or processor
                missing(i);
            else if (const auto user = refers.find(plain); user != refers.end() && of_net && (plain.starts_with("system.") || plain.starts_with("microsoft.win32.")))
                doubt("gone", path, path, "library", "not in the new release. " + user->second + " refers to it, and .NET may have it itself");
            else if (user != refers.end())
                lost("gone", path, path, "library", "not in the new release, but " + user->second + " refers to it");
            else if (!f.binary.program && known && referred.contains(plain))
                unused.push_back(path);
            else if (const auto other = libraries.find(i); other != libraries.end())
                add(Level::note, "renamed", new_.files[other->second].path, path, new_.files[other->second].path);
            else if (const auto same = changed_.find(i); same != changed_.end() && !named.contains(i))
                add(Level::note, "renamed", new_.files[same->second].path, path, new_.files[same->second].path);
            else if (const auto next = now_unnamed.renamed.find(i); next != now_unnamed.renamed.end())
                add(Level::note, "renamed", new_.files[next->second].path, path, new_.files[next->second].path);
            else if (now_unnamed.strays.contains(i))
                unused.push_back(path);
            else
                missing(i);
        }
        for (const auto& [format, list] : systems) {
            const std::string system = system_name(format);
            doubt("system", list[0], system, std::to_string(list.size()) + " for " + system, "none for " + system);
            out_.back().also.assign(list.begin() + 1, list.end());
        }
        shorten_gone();
        if (!runtime_loaded) {
            unused.insert(unused.end(), runtime.begin(), runtime.end());
        } else {
            const std::string now = "not in the new release, only Windows 10 and newer always have it";
            lost("gone", runtime[0], "ucrt", c_runtime_of_windows, now);
            out_.back().also.assign(runtime.begin() + 1, runtime.end());
        }
        std::erase_if(files, [&](const std::string& path) { return told_.contains(path); });
        list("files", files, "not at the same place in the new release");
        list("unused", unused, "no longer in the release, and nothing there loads it at start");
        list("unused", own, "no longer in the release, but every Windows has it");
        list("unused", linked, "no longer in the release, another file there contains it now");
        list("unused", packages, "no longer in the release, nor is the package it belonged to in the .asar archive");
        list("unused", dropped, "no longer in the release, nor in the list of packages the application needs (.deps.json)");
    }

    // "T.app/Contents/Frameworks/S.framework/", or something no path starts with.
    static std::string framework(const std::string& path) {
        const size_t at = path.rfind(".framework/");
        return at == std::string::npos ? "\n" : path.substr(0, at + 11);
    }

    // A framework brings its own helpers. Another build of it may do without one, the
    // same build may not. Some archives hold a file twice, because they cannot store links.
    bool updated_framework(const File& gone) const {
        const std::string place = framework(gone.path), name = base_name(gone.path);
        if (place == "\n") return false;
        const std::string main = base_name(place.substr(0, place.size() - 11));
        const auto size = [&](const Side& side) {
            uint64_t out = 0;
            for (const File& f : side.files)
                if (f.path.starts_with(place) && base_name(f.path) == main && f.is_binary()) out = f.entry->size;
            return out;
        };
        if (gone.binary.program && size(new_) && size(new_) != size(old_)) return true;
        return std::any_of(new_.files.begin(), new_.files.end(), [&](const File& f) {
            return f.path.starts_with(place) && base_name(f.path) == name && f.entry->size == gone.entry->size && f.is_binary();
        });
    }

    // A service that lay next to a framework of the same makers and is now a part of it,
    // as in applications with Sparkle 2. Both name the makers in their Info.plist.
    bool taken_over(const File& gone) const {
        const size_t bundle = gone.path.rfind("/Contents/MacOS/"), app = gone.path.find(".app/Contents/");
        if (!gone.binary.program || bundle == std::string::npos || app == std::string::npos || framework(gone.path) != "\n") return false;
        // "org.makers." from org.makers.Service
        const auto makers = [](const Side& side, const std::string& path) -> std::string {
            const std::string id = plist_text(side.text_of(path), "CFBundleIdentifier").value_or("");
            const size_t dot = id.find('.', id.find('.') + 1);
            return dot == std::string::npos ? "" : id.substr(0, dot + 1);
        };
        const std::string who = makers(old_, gone.path.substr(0, bundle) + "/Contents/Info.plist");
        if (who.empty() || who == makers(old_, gone.path.substr(0, app) + ".app/Contents/Info.plist")) return false;
        const auto programs = [&](const Side& side) {
            std::map<std::string, int> out;  // frameworks of these makers
            for (const File& f : side.files)
                if (f.path.ends_with("/Info.plist") && framework(f.path) != "\n" && makers(side, f.path) == who) out[framework(f.path)] = 0;
            for (const File& f : side.files)
                if (const auto at = out.find(framework(f.path)); at != out.end()) at->second += f.binary.program;
            return out;
        };
        const auto before = programs(old_), now = programs(new_);
        return std::any_of(now.begin(), now.end(), [&](const auto& kit) {
            const auto was = before.find(kit.first);
            return was != before.end() && kit.second > was->second;
        });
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
        const std::vector<size_t> removed(merged.begin(), merged.end());
        for (auto& [key, place] : places_)
            place -= static_cast<size_t>(std::lower_bound(removed.begin(), removed.end(), place) - removed.begin());
        size_t at = 0;
        std::erase_if(out_, [&](const Finding&) { return merged.contains(at++); });
    }

    // The same name in another folder or with another number, as libdemo.so.2 for
    // libdemo.so.1, and not the counterpart of another old file. Settings and copies
    // for other processors often share the name. Of a library one of two copies is enough, and a program
    // takes the place of only one.
    bool moved(const File& old, std::set<size_t>& taken) const {
        const auto same = namesakes_.find(plain_library(old.path));
        if (same == namesakes_.end()) return false;
        for (const size_t i : same->second) {
            const Binary& b = new_.files[i].binary;
            // Translations for .NET have one name in every language folder.
            const bool copy = !old.binary.program && !old.path.ends_with(".resources.dll") && lower(base_name(new_.files[i].path)) == lower(base_name(old.path));
            if ((!taken.contains(i) || copy) && same_image(old, new_.files[i]) && b.format == old.binary.format &&
                (b.arch.contains("any") || std::ranges::includes(b.arch, old.binary.arch))) {
                if (old.binary.program) taken.insert(i);
                return true;
            }
        }
        return false;
    }

    // A .deb or .rpm has more to lose than files.
    void packaging() {
        Known known;
        for (const File& f : new_.files)
            for (const std::string& library : f.binary.libraries)
                if (f.binary.format == Format::elf && !new_.ships(library, f)) known.loaded.insert(library);
        Version glibc;
        for (const File& f : old_.files)
            if (const auto it = f.binary.needs.find("GLIBC"); it != f.binary.needs.end() && newer(it->second.version, glibc)) glibc = it->second.version;
        if (!glibc.empty()) known.glibc = to_string(glibc);
        if (!options_.new_version.empty() && options_.old_version != options_.new_version) known.number = options_.old_version;
        const auto before = parse_version(options_.old_version), after = parse_version(options_.new_version);
        known.older = before && after && newer(*before, *after);
        for (const SystemLoss& l : compare_packaging(old_.source, new_.source, known)) {
            if (l.kind == SystemLoss::lost)
                lost(l.check, l.path, l.accept, l.before, l.now);
            else if (l.kind == SystemLoss::warning)
                doubt(l.check, l.path, l.accept, l.before, l.now);
            else
                add(Level::note, l.check, l.path, l.before, l.now);
            told_.insert(l.path);
        }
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
    const std::optional<Format> system_;
    const System* const distribution_;  // of a .deb or .rpm that names one
    std::map<size_t, size_t> pairs_;
    std::map<size_t, size_t> changed_;  // see same_change()
    std::set<std::string> told_;  // files that packaging() has already named
    std::vector<Finding> out_;
    std::set<std::string> seen_;
    std::unordered_map<std::string, size_t> places_;  // of the findings in out_ that others can join
    std::map<std::string, std::vector<size_t>> namesakes_;  // plain_library -> files of the new release
    std::map<size_t, bool> whole_;
    std::map<const std::string*, std::map<std::string, Need>> first_;  // see first_program()
    std::map<const std::string*, const std::string*> twins_;  // see twin()
    std::map<const std::string*, Start> starts_;  // see started()
    std::map<size_t, std::vector<std::string>> aliases_;  // old program or script -> the names of links to it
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

// "tool-1_3_1.zip" -> "tool-1.3.1.zip". Two numbers are not enough, as in x86_64, and in tool_1_3_1_64.zip the last one
// is the kind of processor.
static std::string dotted(std::string name) {
    const auto digit = [&](size_t i) { return i < name.size() && name[i] >= '0' && name[i] <= '9'; };
    const auto letter = [&](size_t i) { return i < name.size() && std::isalpha(static_cast<unsigned char>(name[i])); };
    for (size_t i = 0; i < name.size(); ++i) {
        if (!digit(i)) continue;
        const size_t start = i;
        while (digit(i) || (name[i] == '_' && digit(i + 1))) ++i;
        const bool version = start && (name[start - 1] == 'v' || name[start - 1] == 'V') && !letter(start - 2);
        if (letter(i) || (start && letter(start - 1) && !version)) continue;
        std::string number = name.substr(start, i - start);
        if (number.ends_with("_32") || number.ends_with("_64")) number.resize(number.size() - 3);
        if (std::count(number.begin(), number.end(), '_') < 2) continue;
        std::replace(number.begin(), number.end(), '_', '.');
        name.replace(start, number.size(), number);
    }
    return name;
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
    if (!found.empty()) return found;
    const std::string other = dotted(name);
    return other == name ? found : version_in(other);
}

// Whether the number at this place is the one of a library or a licence.
static bool of_another(const std::string& text, size_t at, size_t end, const std::vector<std::string>& own) {
    if (at < 2) return false;
    // "tool" and "tool-kit" are about tool-kit.exe, "some-lib" is not.
    const auto mine = [&](const std::string& word) {
        return word.size() > 1 && std::any_of(own.begin(), own.end(), [&](const std::string& name) { return name.starts_with(lower(word)); });
    };
    const auto word_before = [&](size_t stop) {
        const size_t start = text.find_last_of(std::string_view("/\\\0", 3), stop - 1);
        return start == std::string::npos ? text.substr(0, stop) : start < stop ? text.substr(start + 1, stop - start - 1) : "";
    };
    const std::string before = text.substr(at < 24 ? 0 : at - 24, std::min<size_t>(at, 24));
    if (before.ends_with("PL-") || before.find("icense") != std::string::npos) return true;
    // Go: "github.com/some/lib@v1.4.0/a.go", and /v2 in front of the @ for a second version.
    if (before.ends_with("@v")) {
        std::string word = word_before(at - 2);
        if (word.size() > 1 && word[0] == 'v' && word.find_first_not_of("0123456789", 1) == std::string::npos && at > word.size() + 3)
            word = word_before(at - 3 - word.size());
        return !mine(word);
    }
    // Go: lines such as "dep\tgithub.com/some/lib\tv1.4.0\th1:...". The one with "mod" is the program.
    if (before.ends_with("\tv") && end < text.size() && text[end] == '\t') {
        const size_t line = text.rfind('\n', at);
        return line == std::string::npos || text.compare(line + 1, 4, "mod\t") != 0;
    }
    // "libpart.so.1.4.0"
    if (before.ends_with(".so.")) {
        const std::string word = word_before(at - 4);
        return !mine(word.starts_with("lib") ? word.substr(3) : word);
    }
    // Rust and others: ".../some-lib-1.4.0/src/lib.rs".
    if (before.ends_with('-') && end < text.size() && (text[end] == '/' || text[end] == '\\')) return !mine(word_before(at - 1));
    return false;
}

std::vector<size_t> find_version(const std::string& text, const std::string& version, const std::vector<std::string>& own) {
    const auto digit = [&](size_t i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
    std::vector<size_t> out;
    if (version.empty()) return out;
    for (size_t at = text.find(version); at != std::string::npos; at = text.find(version, at + 1)) {
        const size_t end = at + version.size();
        if (digit(end) || (end < text.size() && text[end] == '.' && digit(end + 1))) continue;
        if (at && (digit(at - 1) || (text[at - 1] == '.' && at > 1 && digit(at - 2)))) continue;
        // Go has functions called marshal.func1.2.6. Any other letter may stand here,
        // because Rust stores its texts without anything in between.
        if (at >= 4 && text.compare(at - 4, 4, "func") == 0) continue;
        if (!own.empty() && of_another(text, at, end, own)) continue;
        out.push_back(at);
        if (out.size() == 1000) break;
    }
    return out;
}

std::optional<std::string> plist_text(const std::string& text, const std::string& key) {
    const size_t at = text.find("<key>" + key + "</key>");
    if (at == std::string::npos) return std::nullopt;
    const size_t from = text.find("<string>", at), to = text.find("</string>", at);
    if (from == std::string::npos || to == std::string::npos || to < from || from - at > key.size() + 64)
        return std::nullopt;
    return text.substr(from + 8, to - from - 8);
}

std::optional<Version> plist_number(const std::string& text, const std::string& key) {
    const auto found = plist_text(text, key);
    if (!found) return std::nullopt;
    std::string number = found->substr(0, found->find_first_not_of("0123456789."));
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
    static const std::set<std::string> names{"arch", "signature", "signer", "system", "permission", "empty", "gone", "library", "version", "damaged", "package", "checksum", "service", "config", "script", "depends", "name", "system-file", "promise"};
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
        if (l.check == check && !newer(now, *parse_version(l.value))) l.used = found = true;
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

bool Accepted::promise(const std::string& system, const std::string& path, const std::string& package) {
    bool found = false;
    for (Line& l : lines_) {
        const std::string value = lower(l.value);
        if (l.check != "promise" || !value.starts_with(system)) continue;
        const std::string file = value.size() > system.size() + 1 && value[system.size()] == ' ' ? without_versions(value.substr(system.size() + 1)) : "";
        if (value == system || (!file.empty() && (file == without_versions(lower(path)) || file == without_versions(lower(package))))) l.used = found = true;
    }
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
        if (f.level != Level::lost && f.level != Level::warning && f.level != Level::accepted) continue;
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

namespace {

// A release in which some AppImages are closed, as if nothing had been found inside.
class Closed : public Release {
public:
    Closed(const Release& all, const std::set<size_t>& images) : all_(all) {
        std::map<size_t, size_t> here;  // where the entries of `all` are now
        std::string hidden;  // no path starts with this one
        for (size_t i = 0; i < all.entries().size(); ++i) {
            Entry e = all.entries()[i];
            const bool image = images.contains(i), front = image && e.path == image_front;
            if (!hidden.empty() && !image && (hidden == "/" || e.path.starts_with(hidden))) continue;
            hidden = front ? "/" : image ? e.path + '/' : "";
            if (image) e.opened = false, e.closed = true;
            if (e.path == image_front) e.size = 0;  // says nothing about the release
            const auto first = here.find(e.same);
            e.same = image || first == here.end() ? no_entry : first->second;
            if (!image) here[i] = entries_.size();  // a copy of it can be open
            entries_.push_back(std::move(e)), places_.push_back(i);
        }
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override { return all_.read(places_.at(index), limit); }
    void check(size_t index) const override { all_.check(places_.at(index)); }
    bool knows_executable() const override { return all_.knows_executable(); }
    const PackageInfo* package() const override { return all_.package(); }

private:
    const Release& all_;
    std::vector<size_t> places_;
};

// The AppImages of each release whose counterpart in the other one cannot be opened.
std::array<std::set<size_t>, 2> to_close(const Release& before, const Release& now) {
    const auto images = [](const Release& r) {
        std::map<size_t, std::string> out;
        for (size_t i = 0; i < r.entries().size(); ++i)
            if (const Entry& e = r.entries()[i]; e.opened || !e.problem.empty()) out[i] = e.path;
        return out;
    };
    std::array<std::set<size_t>, 2> out;
    for (const auto& [a, b] : pair_images(images(before), images(now))) {
        const bool first = before.entries()[a].opened, second = now.entries()[b].opened;
        if (first && !second) out[0].insert(a);
        if (second && !first) out[1].insert(b);
    }
    return out;
}

// Checks one release against the systems its project names.
class Promised {
public:
    Promised(const Release& now, Options& options, const std::string& package) : now_(now, false), options_(options), package_(package), name_(lower(options.name)) {
        now_.find_places();
        for (const std::string& target : targets_of(options.name)) systems_.insert(target.substr(0, target.find(' ')));
        // "app-release.apk" does not say that its libraries are for Android.
        if (for_android(now)) systems_ = {"Android"};
        // Nor does "demo-wasm-x86_64.zip" say for which system the tools are.
        systems_.erase("WebAssembly");
    }

    std::vector<Finding> run() {
        for (Promise::Line& line : options_.promise.lines) {
            if (!meant_for(line)) continue;
            if (line.kind == Promise::Line::windows)
                windows(line);
            else if (line.kind == Promise::Line::macos)
                macos(line);
            else
                linux_line(line);
        }
        // Otherwise the promise would seem to hold for them.
        for (const File& f : now_.files)
            if (!f.error.empty()) add(Level::unknown, f.path, "", "could not be read: " + f.error);
        if (!functions_.empty())
            add(Level::unknown, functions_, "Windows",
                options_.windows.empty() ? "the functions it uses were not looked up without --windows-table" : "uses functions that are not in the Windows table");
        return std::move(out_);
    }

private:
    using Line = Promise::Line;

    void add(Level level, const std::string& path, const std::string& promised, const std::string& now) {
        const auto same = std::find_if(out_.begin(), out_.end(), [&](const Finding& f) { return f.level == level && f.before == promised && f.now == now; });
        if (same == out_.end())
            out_.push_back({level, "promise", path, promised, now, {}, promised + '\n' + now, {}, package_});
        else if (same->path != path && std::find(same->also.begin(), same->also.end(), path) == same->also.end())
            same->also.push_back(path);
    }
    void broken(const Line& line, const std::string& path, const std::string& has, const std::string& needs) {
        const bool accepted = options_.accepted.promise(line.text, path, package_.empty() ? options_.name : package_);
        add(accepted ? Level::accepted : Level::lost, path, line.text + has, needs);
    }

    // A name such as tool-ubuntu-24.04.zip or tool-1.5.fc40.rpm says which system the package is for. The others get another one.
    bool meant_for(const Line& line) const {
        const char* const family = line.kind == Line::windows ? "Windows" : line.kind == Line::macos ? "macOS" : "Linux";
        if (!systems_.empty() && !systems_.contains(family)) return false;
        const PackageInfo* const info = now_.source.package();
        if (line.kind == Line::windows || line.kind == Line::macos) return !info;
        const std::string text = name_ + ' ' + (info ? lower(info->version) : "");
        if (const System* const own = named_in(text)) return line.system == own;
        // Versions that are not in the table, and other ways to write the ones that are.
        static const std::regex numbered("(^|[^a-z])(?:(ubuntu)[-_.]?([0-9]{2}[.](?:04|10))|(debian|deb)[-_.]?([0-9]{1,2})(?![0-9]|[.][0-9])|(?:rhel|centos|rocky|rockylinux|almalinux|alma|el)[-_.]?([0-9]{1,2})(?![0-9]))");
        if (std::smatch found; std::regex_search(text, found, numbered))
            return line.text == (found[2].matched ? "ubuntu " + found[3].str() : found[4].matched ? "debian " + found[5].str() : "enterprise linux " + found[6].str());
        // The tables of linux_rules.cpp have these two, but do not take them for the system a package is made for.
        for (const auto& [word, system] : {std::pair{"xenial", "ubuntu 16.04"}, {"stretch", "debian 9"}})
            if (text.find(word) != std::string::npos) return line.text == system;
        for (const char* later : {"trusty", "jessie", "mantic", "oracular", "plucky", "questing", "stonking", "forky"})
            if (text.find(later) != std::string::npos) return false;
        for (const char* other : {"fedora", ".fc2", ".fc3", ".fc4", ".fc5", "suse", ".amzn", "amazonlinux", "alpine", "archlinux", ".mga", "openwrt"})
            if (text.find(other) != std::string::npos) return false;
        if (!line.system) return true;
        const bool enterprise = line.text.starts_with("enterprise");
        if (info) return info->rpm == enterprise;
        const bool ubuntu = text.find("ubuntu") != std::string::npos, debian = text.find("debian") != std::string::npos;
        const bool red = text.find("rhel") != std::string::npos || text.find("centos") != std::string::npos;
        return (!ubuntu && !debian && !red) || (line.text.starts_with("ubuntu") ? ubuntu : enterprise ? red : debian);
    }

    // What has to start. A release without a program is one of libraries.
    std::vector<size_t> files(Format format) const {
        std::vector<size_t> programs, libraries;
        for (size_t i = 0; i < now_.files.size(); ++i) {
            const File& f = now_.files[i];
            if (f.binary.format != format || f.binary.elsewhere || !f.entry->link.empty()) continue;
            if (!f.binary.program)
                libraries.push_back(i);
            else if (!for_tests(f.path))
                programs.push_back(i);
        }
        return programs.empty() ? libraries : programs;
    }

    // Files in it that nobody looked at.
    void unread(Line& line, const File& f) {
        const Binary& b = f.binary;
        if (!b.packed.empty() && !b.packed_read) add(Level::unknown, f.path, line.text, b.packed + " put other files inside, which could not be read");
    }
    // The first file that could not be read is the reason when nothing else is there.
    void nothing(Line& line) const {
        for (const File& f : now_.files)
            if (!f.error.empty() && line.reason.empty()) line.reason = f.path + " could not be read: " + f.error;
    }

    void linux_line(Line& line) {
        const std::vector<size_t> all = files(Format::elf);
        if (all.empty()) nothing(line);
        const uint64_t cpp = line.system ? line.system->cpp : UINT64_MAX;
        const Version glibc = line.system ? Version{2, line.system->glibc} : line.version;
        const std::string has = line.system ? ", which has glibc " + to_string(glibc) : "";
        // A package may have no program at all, but not only ones for another system. iPhones have .deb packages too.
        bool meant = all.empty() && std::none_of(now_.files.begin(), now_.files.end(), [](const File& f) { return f.binary.elsewhere || lower(f.path).ends_with(".ipa"); });
        for (const size_t i : all) {
            const File& f = now_.files[i];
            // The C library tells the systems apart that have programs in the same format. It is libc.so.7 for FreeBSD and libc.so.1 for Solaris.
            const std::set<std::string>& loads = f.binary.libraries;
            const bool shared = loads.contains("libc.so");
            if (loads.contains("libc.so.7") || loads.contains("libc.so.1") || (shared && loads.contains("liblog.so"))) continue;
            if (shared || std::any_of(loads.begin(), loads.end(), [](const std::string& l) { return l.starts_with("libc.musl-"); })) {
                if (line.reason.empty()) line.reason = f.path + (shared ? " needs libc.so, the C library of musl, Android or Solaris" : " is built for musl") + ", and this system has glibc";
                continue;
            }
            line.checked = meant = true;
            unread(line, f);
            std::pair<Version, std::string> c;
            std::pair<uint64_t, std::string> plus;
            for (const size_t k : now_.loaded_with(i))
                for (const auto& [group, need] : now_.files[k].binary.needs) {
                    if (!need.library.empty() && now_.ships(need.library, now_.files[k])) continue;  // brings its own
                    const std::string why = need.why + (k == i ? "" : " in " + now_.files[k].path);
                    if (group == "GLIBC" && newer(need.version, c.first)) c = {need.version, why};
                    if (const auto number = cpp_library(group, need.version); number && *number > plus.first) plus = {*number, why};
                }
            if (newer(c.first, glibc)) {
                // Red Hat has added these to 2.34 after the first release, some only in later ones.
                if (line.text == "enterprise linux 9" && c.first == Version{2, 35})
                    add(Level::unknown, f.path, line.text + has, "needs " + c.second + ". Updates of this system have a part of 2.35");
                else
                    broken(line, f.path, has, "needs " + c.second);
            }
            if (plus.first > cpp) broken(line, f.path, ", which has libstdc++.so.6.0." + std::to_string(cpp), "needs " + plus.second);
        }
        if (const PackageInfo* const info = now_.source.package(); info && line.system) {
            const std::string need = too_new_for(*info, *line.system);
            line.checked |= meant || !need.empty();
            if (!need.empty())
                broken(line, options_.name, ", which has glibc " + to_string(glibc) + " and libstdc++ of GCC " + line.system->gcc, "asks for " + need);
        }
    }

    void windows(Line& line) {
        const std::vector<size_t> all = files(Format::pe);
        if (all.empty()) nothing(line);
        const bool seven = line.version == Version{6, 1}, before_10 = line.version < Version{10, 0};
        // The number in a header has no build. Functions do, and the first Windows 10 was build 10240.
        const Version header{line.version[0], line.version[1]}, functions = line.version == Version{10, 0} ? Version{10, 0, 10240} : line.version;
        for (const size_t i : all) {
            const File& f = now_.files[i];
            // Windows for this processor begins with version 10.
            if (before_10 && std::none_of(f.binary.arch.begin(), f.binary.arch.end(), [](const std::string& a) { return a == "x86" || a == "x64" || a == "x86_64" || a == "any"; })) continue;
            line.checked = true;
            unread(line, f);
            if (f.binary.program && f.binary.subsystem && newer(*f.binary.subsystem, header))
                broken(line, f.path, "", "is for Windows " + to_string(*f.binary.subsystem) + " and newer, by the subsystem version in its header");
            for (const size_t k : now_.loaded_with(i)) {
                const Binary& b = now_.files[k].binary;
                const std::string in = k == i ? "" : " in " + now_.files[k].path;
                for (const std::string& l : b.libraries) {
                    const std::string name = lower(base_name(l));
                    if (now_.ships(l, now_.files[k])) continue;
                    if (seven && later_part(name) && !in_runtime_update(name, b)) broken(line, f.path, "", "loads " + name + in + " at start, which this one does not have");
                    if (before_10 && universal_runtime(name)) add(Level::note, f.path, line.text, "needs the C runtime of Windows 10, which this one has after an update");
                }
                for (const Import& used : b.imports) {
                    if (now_.ships(used.library, now_.files[k]) || c_runtime(used.library)) continue;
                    const auto first = options_.windows.find(used);
                    if (!first) {
                        if (functions_.empty()) functions_ = f.path;
                    } else if (newer(*first, functions)) {
                        const std::string needs = "uses " + used.name + " from " + used.library + in + ", which is there since " + to_string(*first);
                        // Later versions of Windows 10 can have it.
                        if (line.version == Version{10, 0} && newer(Version{10, 0, 22000}, *first))
                            add(Level::unknown, f.path, line.text, needs);
                        else
                            broken(line, f.path, "", needs);
                    }
                }
            }
        }
    }

    void macos(Line& line) {
        const std::vector<size_t> all = files(Format::macho);
        if (all.empty()) nothing(line);
        for (const size_t i : all) {
            const File& f = now_.files[i];
            line.checked = true;
            unread(line, f);
            // The Finder goes by the Info.plist of the application, for everything in it.
            if (const size_t app = f.path.find(".app/Contents/"); app != std::string::npos) {
                const std::string plist = f.path.substr(0, app + 14) + "Info.plist";
                if (const auto named = plist_number(now_.text_of(plist), "LSMinimumSystemVersion")) {
                    if (newer(*named, line.version)) broken(line, plist, "", "is for macOS " + to_string(*named) + " and newer");
                    continue;
                }
            }
            for (const auto& [group, need] : f.binary.needs) {
                if (!group.starts_with("macOS") || group.ends_with(packed_later)) continue;
                // The first one for these processors is 11.
                const Version oldest = group.find("arm64") != std::string::npos && newer(Version{11}, line.version) ? Version{11} : line.version;
                if (newer(need.version, oldest)) broken(line, f.path, "", "is for macOS " + to_string(need.version) + " and newer, by the header for " + group.substr(6));
            }
        }
    }

    Side now_;
    Options& options_;
    const std::string package_, name_;
    std::set<std::string> systems_;  // that the name of the release names
    std::string functions_;          // a program for Windows with functions that were not looked up
    std::vector<Finding> out_;
};

}  // namespace

Promise::Promise(std::istream& in) {
    static const std::map<std::string, Version> windows{{"7", {6, 1}}, {"8", {6, 2}}, {"8.1", {6, 3}}, {"10", {10, 0}}, {"11", {10, 0, 22000}}};
    int number = 0;
    for (std::string text; std::getline(in, text);) {
        ++number;
        // Any number of spaces, and small or large letters.
        std::istringstream words(lower(text));
        std::string name, last;
        for (std::string word; words >> word;) {
            if (!last.empty()) name += (name.empty() ? "" : " ") + last;
            last = word;
        }
        if (last.empty() || (name.empty() ? last : name)[0] == '#') continue;
        const auto version = parse_version(last);
        Line line{name + ' ' + last, Line::linux_system, version.value_or(Version{}), system_called(name + ' ' + last)};
        bool good = line.system != nullptr;
        if (name == "glibc") {
            line.kind = Line::glibc, good = version && version->size() > 1;
        } else if (name == "macos") {
            line.kind = Line::macos, good = version.has_value();
        } else if (const auto it = windows.find(last); name == "windows" && it != windows.end()) {
            line.kind = Line::windows, line.version = it->second, good = true;
        }
        if (!good) throw Damaged("line " + std::to_string(number) + ": \"" + text + "\" is no system that rsStepBack knows");
        if (std::any_of(lines.begin(), lines.end(), [&](const Line& l) { return l.text == line.text; })) throw Damaged("line " + std::to_string(number) + ": \"" + line.text + "\" is there twice");
        lines.push_back(std::move(line));
    }
    // Such a file would promise nothing and look as if everything held.
    if (lines.empty()) throw Damaged("names no system");
}

std::vector<Finding> check_promise(const Release& now, Options& options, const std::string& package) {
    return options.promise.lines.empty() ? std::vector<Finding>{} : Promised(now, options, package).run();
}

std::vector<Finding> not_covered(Options& options, bool whole) {
    std::vector<Finding> out;
    for (const Promise::Line& line : options.promise.lines) {
        if (line.checked) continue;
        const bool gone = whole && line.reason.empty();
        const Level level = !gone ? Level::unknown : options.accepted.promise(line.text, "(release)", "") ? Level::accepted : Level::lost;
        out.push_back({level, "promise", "(release)", line.text, line.reason.empty() ? "has no program for it" : line.reason, {}, {}, {}});
    }
    return out;
}

std::vector<Finding> check(const Release& now, Options& options) {
    std::vector<Finding> out = check_promise(now, options);
    for (Finding& f : not_covered(options, false)) out.push_back(std::move(f));
    for (const std::string& line : options.accepted.unused()) out.push_back({Level::note, "accept", line, "", "this line matched nothing and can go", {}, {}, {}});
    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) { return a.level < b.level; });
    return out;
}

static std::vector<Finding> compare_files(const Release& before, const Release& now, Options& options) {
    // When only one of two AppImages can be read, the programs in front are all there is to compare.
    if (const auto [a, b] = to_close(before, now); !a.empty() || !b.empty())
        return Comparison(Closed(before, a), Closed(now, b), options).run();
    return Comparison(before, now, options).run();
}

std::vector<Finding> compare(const Release& before, const Release& now, Options& options) {
    if (options.promise.lines.empty()) return compare_files(before, now, options);
    // First, so that the lines for it in --accept count as used.
    std::vector<Finding> out = check_promise(now, options);
    for (Finding& f : not_covered(options, false)) out.push_back(std::move(f));
    for (Finding& f : compare_files(before, now, options)) out.push_back(std::move(f));
    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) { return a.level < b.level; });
    return out;
}

}  // namespace rsb
