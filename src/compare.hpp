// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <istream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "binary.hpp"
#include "release.hpp"

namespace rsb {

// Windows functions and the first Windows version that has them.
// One per line: function, library, version, separated by tabs.
class WindowsTable {
public:
    WindowsTable() = default;
    explicit WindowsTable(std::istream& in);
    bool empty() const { return versions_.empty(); }
    std::optional<Version> find(const Import& function) const;
    bool has_library(const std::string& name) const { return libraries_.contains(name); }

private:
    std::map<std::string, Version> versions_;
    std::set<std::string> libraries_;
};

// Changes the project already knows about, one per line: "windows 10.0", "gone tool.exe".
class Accepted {
public:
    Accepted() = default;
    explicit Accepted(std::istream& in);
    bool version(const std::string& check, const Version& now);
    bool name(const std::string& check, const std::string& value);
    // "promise ubuntu 22.04" stands for every file, "promise ubuntu 22.04 tool.zip" for one, by its path or its package.
    bool promise(const std::string& system, const std::string& path, const std::string& package);
    std::vector<std::string> unused() const;

private:
    struct Line {
        std::string check, value;
        bool used = false;
    };
    std::vector<Line> lines_;
};

// A warning is a loss that often is none. It does not fail the run, unless Options::strict is set.
enum class Level { lost, warning, accepted, note, unknown };

struct Finding {
    Level level;
    std::string check;
    std::string path;
    std::string before, now;
    std::vector<std::string> also;  // other files with the same change
    std::string same;               // findings with equal text here are one change
    std::string mentioned;          // line of the project's own notes about it
    std::string package{};          // the file of the release it is in, only with --packages
};

struct System;

// The systems on which the programs must start, one per line: "ubuntu 22.04", "windows 10".
class Promise {
public:
    struct Line {
        std::string text;  // in small letters
        enum { linux_system, glibc, windows, macos } kind;
        Version version;                 // of glibc, Windows or macOS
        const System* system = nullptr;  // of the table in linux_rules.cpp
        bool checked = false;            // a program for it was found in what was looked at so far
        std::string reason{};            // why one was not checked
    };
    Promise() = default;
    explicit Promise(std::istream& in);
    std::vector<Line> lines;
};

struct Options {
    std::string main;  // program whose version must rise
    std::string name;  // file name of the new release, to guess the main program
    // What the two releases call themselves, "1.4.0" and "1.5.0". Looked for as
    // text inside programs that have no version field.
    std::string old_version, new_version;
    WindowsTable windows;
    Accepted accepted;
    bool strict = false;  // every warning is a loss
    Promise promise;
};

// Looks up every loss in the project's own words: release notes, or the subjects
// of the commits. The result stays the same, the line only helps to judge it.
void mention(std::vector<Finding>& findings, std::istream& notes);

// What the programs in one release need beyond the systems in Options::promise. Looks at no other release.
std::vector<Finding> check_promise(const Release& now, Options& options, const std::string& package = {});
// The promised systems that check_promise() found nothing for. With `whole` all packages of the release were there.
std::vector<Finding> not_covered(Options& options, bool whole);
// For one release without an older one.
std::vector<Finding> check(const Release& now, Options& options);

std::vector<Finding> compare(const Release& before, const Release& now, Options& options);

// "tool-1.2.3/lib.so.4.5" -> "tool-#/lib.so.#"
std::string without_versions(const std::string& path);

// The one version number in a name, "tool-1.2.3-x64.zip" -> "1.2.3". Empty when
// there is none or more than one.
std::string version_in(const std::string& name);

// Places where `version` stands alone, not as a piece of 11.2.3 or 1.2.34.
// With names of the program in `own`, numbers that belong to a library or a licence are left out.
std::vector<size_t> find_version(const std::string& text, const std::string& version, const std::vector<std::string>& own = {});

// What an Info.plist in XML form has under this key, as text or as a number.
std::optional<std::string> plist_text(const std::string& text, const std::string& key);
std::optional<Version> plist_number(const std::string& text, const std::string& key);

// CFBundleShortVersionString and CFBundleVersion from an Info.plist in XML form.
// Letters after the number, as in 11.3b, are left out.
std::optional<std::pair<Version, Version>> plist_version(const std::string& text);

}  // namespace rsb
