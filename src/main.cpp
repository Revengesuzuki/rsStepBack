// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <new>
#include <set>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

#include "json.hpp"

namespace {

const char usage[] =
    "rsstepback <old> <new> [options]\n"
    "rsstepback --promise <file> <new> [options]\n"
    "\n"
    "Compares two releases, each a folder, a zip or tar file, a .deb or .rpm\n"
    "package, an AppImage or a single program, and reports what the new one lost.\n"
    "With --promise it also checks the new one against the systems you name, and\n"
    "then needs no old one.\n"
    "\n"
    "  --packages              both are folders with all files of a release page, each file\n"
    "                          a package. Compares them one by one and lists what is missing\n"
    "  --promise <file>        systems on which the programs must start, one per line, as in\n"
    "                          ubuntu 22.04, debian 12, enterprise linux 9, glibc 2.31,\n"
    "                          windows 10, macos 12\n"
    "  --main <file>           program whose version number must rise, when it is not the\n"
    "                          only one and is not called like the release\n"
    "  --old-version <number>  version of the old release, read from its name when left out\n"
    "  --new-version <number>  version of the new release, likewise\n"
    "  --accept <file>         changes that are intended, one per line\n"
    "  --strict                warnings fail the run too\n"
    "  --windows-table <file>  functions and the first Windows version with them\n"
    "  --changes <file>        release notes or commit subjects, searched for every loss\n"
    "  --json <file>           also write the result to this file as JSON\n"
    "  --version               print the version of rsStepBack\n"
    "\n"
    "Exit code: 0 nothing lost or only warnings, 1 something lost, 2 the comparison did not finish.\n";

std::filesystem::path as_path(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// UTF-8 on every system. Windows would otherwise pass its own code page.
std::vector<std::string> arguments([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; wide && i < count; ++i) {
        const std::u8string text = std::filesystem::path(wide[i]).u8string();
        out.emplace_back(text.begin(), text.end());
    }
    LocalFree(wide);
#else
    out.assign(argv + (argc > 0), argv + argc);
#endif
    return out;
}

// File names come from the release, so keep control characters off the terminal.
std::string clean(const std::string& text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        // U+0080 to U+009F are control characters too, and have two bytes in UTF-8.
        const bool second = byte >= 0x80 && byte < 0xa0 && out.ends_with('\xc2');
        if (second) out.pop_back();
        // GitHub and Azure run "##[" and "##vso[" as a command, wherever they are in a line of the log.
        const bool command = c == '[' && (out.ends_with("##") || out.ends_with("##vso"));
        out += second || command || byte < 32 || byte == 127 ? '?' : c;
    }
    return out;
}

void print(const rsb::Finding& f) {
    static const char* const names[] = {"LOST", "WARNING", "ACCEPTED", "NOTE", "NOT CHECKED"};
    std::cout << names[static_cast<int>(f.level)] << "  " << f.check << "  ";
    if (!f.package.empty()) std::cout << clean(f.package) << ": ";
    std::cout << clean(f.path) << '\n';
    if (!f.before.empty()) std::cout << (f.check == "promise" ? "    for  " : "    old  ") << clean(f.before) << '\n';
    if (!f.now.empty()) std::cout << "    new  " << clean(f.now) << '\n';
    if (!f.mentioned.empty()) std::cout << "    said " << clean(f.mentioned) << '\n';
    if (f.also.empty()) return;
    std::cout << "    also " << clean(f.also[0]);
    for (size_t i = 1; i < f.also.size() && i < 4; ++i) std::cout << ", " << clean(f.also[i]);
    if (f.also.size() > 4) std::cout << " and " << f.also.size() - 4 << " more";
    std::cout << '\n';
}

std::istringstream open_text(const std::string& path) {
    std::ifstream in(as_path(path), std::ios::binary);
    if (!in || std::filesystem::is_directory(as_path(path))) throw rsb::Damaged(path + ": cannot be opened");
    // It may be a pipe, so its size is not known. A link can also lead to one without an end.
    std::string text;
    for (char part[65536]; in.read(part, sizeof part), in.gcount() > 0;) {
        text.append(part, static_cast<size_t>(in.gcount()));
        if (text.size() > size_t{64} << 20) throw rsb::Damaged(path + ": has more than 64 MB");
    }
    if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff")) throw rsb::Damaged(path + ": is UTF-16, save it as UTF-8");
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    return std::istringstream(std::move(text));
}

// "tool-1.5" for "tool-1.5/" too, and for "." in that folder.
std::string name_of(const std::string& path) {
    std::filesystem::path name = std::filesystem::absolute(as_path(path)).lexically_normal();
    if (!name.has_filename()) name = name.parent_path();
    const std::u8string text = name.filename().u8string();
    return {text.begin(), text.end()};
}

// From "tool-1.2.3.zip", or else from a single folder "tool-1.2.3" inside.
std::string version_of(const std::string& path, const rsb::Release& release) {
    if (const std::string found = rsb::version_in(name_of(path)); !found.empty()) return found;
    if (release.entries().empty()) return {};  // a package that only asks for others
    const std::string& first = release.entries()[0].path;
    const std::string top = first.substr(0, first.find('/') + 1);
    for (const rsb::Entry& e : release.entries())
        if (top.empty() || !e.path.starts_with(top)) return {};
    return rsb::version_in(top);
}

// A file with content that is not the result of an earlier run, by its first lines in to_json().
bool other_file(const std::string& path) {
    if (path.empty()) return false;
    const auto type = std::filesystem::status(as_path(path)).type();
    // Writing to a link that leads nowhere would make a file in a place nobody named.
    if (type == std::filesystem::file_type::not_found) return std::filesystem::is_symlink(as_path(path));
    if (type != std::filesystem::file_type::regular) return false;
    std::ifstream in(as_path(path), std::ios::binary);
    if (!in) return true;  // nobody can tell what it is
    std::string start(64, '\0');
    in.read(start.data(), static_cast<std::streamsize>(start.size()));
    start.resize(static_cast<size_t>(in.gcount()));
    return !start.empty() && !(start.starts_with('{') && start.find("\"format\": ") != std::string::npos && start.find("\"rsstepback\": ") != std::string::npos);
}

void write_json(const std::string& path, const rsb::Report& report) {
    if (path.empty()) return;
    std::ofstream out(as_path(path), std::ios::binary);
    out << rsb::to_json(report);
    if (!out.flush()) throw std::runtime_error(path + ": cannot be written");
}

// The last path is the new release. Without another one only the promise is checked.
std::vector<rsb::Finding> compare_two(const std::vector<std::string>& paths, rsb::Options& options) {
    std::unique_ptr<rsb::Release> releases[2];
    for (size_t i = 0; i < paths.size(); ++i) {
        try {
            releases[i] = rsb::open_release(as_path(paths[i]));
        } catch (const rsb::Damaged& e) {
            throw rsb::Damaged(paths[i] + ": " + e.what());
        }
        // An empty side would make everything or nothing look lost.
        if (releases[i]->entries().empty() && !releases[i]->package()) throw rsb::Damaged(paths[i] + ": has no files");
    }

    options.name = name_of(paths.back());
    if (paths.size() == 1) return rsb::check(*releases[0], options);
    for (size_t i = 0; i < 2; ++i) {
        std::string& version = i ? options.new_version : options.old_version;
        if (version.empty()) version = version_of(paths[i], *releases[i]);
    }
    return rsb::compare(*releases[0], *releases[1], options);
}

int run(const std::vector<std::string>& args, std::string& json, rsb::Report& report) {
    std::vector<std::string> paths;
    std::string changes;
    std::set<std::string> given;
    rsb::Options options;
    bool packages = false;
    // Known before anything can go wrong, so that this file always tells about this run.
    for (size_t i = 0; i + 1 < args.size(); ++i)
        if (args[i].starts_with("--") && args[i] != "--strict" && args[i] != "--packages" && args[i++] == "--json") json = args[i];
    // With the name left out, as in "old.zip --json new.zip", it would be a release.
    if (other_file(json)) throw rsb::Damaged(std::exchange(json, {}) + ": exists and is not the result of an earlier run, so --json does not replace it");
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << usage;
            return 0;
        }
        if (arg == "--version") {
            std::cout << "rsStepBack " RSB_VERSION "\n";
            return 0;
        }
        if (!arg.starts_with("--")) {
            paths.push_back(arg);
            continue;
        }
        if (arg == "--strict") {
            if (options.strict) throw rsb::Damaged(arg + ": given twice");
            options.strict = true;
            continue;
        }
        if (arg == "--packages") {
            if (packages) throw rsb::Damaged(arg + ": given twice");
            packages = true;
            continue;
        }
        if (i + 1 == args.size()) throw rsb::Damaged(arg + ": unknown option or missing value");
        const std::string& value = args[++i];
        if (!given.insert(arg).second) throw rsb::Damaged(arg + ": given twice");
        if (arg == "--main") {
            options.main = value;
        } else if (arg == "--json") {
            // done above
        } else if (arg == "--changes") {
            changes = value;
        } else if (arg == "--old-version" || arg == "--new-version") {
            // Tags are often written v1.2.3.
            const std::string number = value.starts_with('v') ? value.substr(1) : value;
            if (!rsb::parse_version(number)) throw rsb::Damaged(arg + ": \"" + value + "\" is not a version number");
            (arg == "--old-version" ? options.old_version : options.new_version) = number;
        } else if (arg == "--accept" || arg == "--windows-table" || arg == "--promise") {
            auto in = open_text(value);
            try {
                if (arg == "--accept")
                    options.accepted = rsb::Accepted(in);
                else if (arg == "--promise")
                    options.promise = rsb::Promise(in);
                else
                    options.windows = rsb::WindowsTable(in);
            } catch (const rsb::Damaged& e) {
                throw rsb::Damaged(value + ": " + e.what());
            }
        } else {
            throw rsb::Damaged(arg + ": unknown option");
        }
    }
    const bool alone = paths.size() == 1 && !options.promise.lines.empty();
    if (paths.size() != 2 && !alone) {
        std::cerr << usage;
        report.error = "needs two releases, got " + std::to_string(paths.size());
        write_json(json, report);
        return 2;
    }
    report.before = alone ? "" : paths[0], report.now = paths.back();

    size_t count[5]{};
    if (packages) {
        for (const std::string& path : paths)
            if (!std::filesystem::is_directory(as_path(path))) throw rsb::Damaged(path + (alone ? ": is not a folder, and --packages needs one" : ": is not a folder, and --packages needs two"));
        report.packages.emplace();
        report.findings = alone ? rsb::check_packages(as_path(paths[0]), options, *report.packages)
                                : rsb::compare_packages(as_path(paths[0]), as_path(paths[1]), options, *report.packages);
    } else {
        report.findings = compare_two(paths, options);
    }
    if (!changes.empty()) {
        auto in = open_text(changes);
        rsb::mention(report.findings, in);
    }
    write_json(json, report);
    for (const rsb::Finding& f : report.findings) {
        print(f);
        ++count[static_cast<int>(f.level)];
    }
    if (count[0])
        std::cout << "\nLost: " << count[0];
    else if (count[1] || count[2])
        std::cout << "\nNothing that fails the run";
    else if (alone && std::none_of(options.promise.lines.begin(), options.promise.lines.end(), [](const auto& line) { return line.checked; }))
        std::cout << "\nNo promise could be checked";
    else if (alone)
        std::cout << "\nEvery promise holds in what was checked";
    else
        std::cout << "\nNothing lost in what was checked";
    std::cout << ". Warnings: " << count[1] << ", accepted: " << count[2] << ", notes: " << count[3] << ", not checked: " << count[4] << ".\n";
    if (report.packages && alone)
        std::cout << "Packages checked: " << report.packages->compared << ".\n";
    else if (report.packages)
        std::cout << "Packages compared: " << report.packages->compared << ", missing: " << report.packages->missing << ", new: " << report.packages->added << ".\n";
    return count[0] ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string json;
    rsb::Report report;
    report.version = RSB_VERSION;
    try {
        return run(arguments(argc, argv), json, report);
    } catch (const std::exception& e) {
        report.error = dynamic_cast<const std::bad_alloc*>(&e) ? "not enough memory" : e.what();
        std::cerr << "rsstepback: " << clean(report.error) << '\n';
        // Otherwise the file of an earlier run could pass for this one.
        try {
            write_json(json, report);
        } catch (const std::exception& again) {
            std::cerr << "rsstepback: " << clean(again.what()) << '\n';
        }
        return 2;
    }
}
