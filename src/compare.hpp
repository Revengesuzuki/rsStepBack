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
    std::vector<std::string> unused() const;

private:
    struct Line {
        std::string check, value;
        bool used = false;
    };
    std::vector<Line> lines_;
};

enum class Level { lost, accepted, note, unknown };

struct Finding {
    Level level;
    std::string check;
    std::string path;
    std::string before, now;
    std::vector<std::string> also;  // other files with the same change
    std::string same;               // findings with equal text here are one change
};

struct Options {
    std::string main;  // program whose version must rise
    WindowsTable windows;
    Accepted accepted;
};

std::vector<Finding> compare(const Release& before, const Release& now, Options& options);

// "tool-1.2.3/lib.so.4.5" -> "tool-#/lib.so.#"
std::string without_versions(const std::string& path);

}  // namespace rsb
