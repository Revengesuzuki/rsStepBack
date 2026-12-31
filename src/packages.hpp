// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "compare.hpp"

namespace rsb {

// What a file of a release page is for, by its name.
enum class Kind { package, checksum, update, other };
Kind kind_of(const std::string& name);

// "Linux aarch64", "macOS" for every system and processor a package is named for. Without a processor in the
// name there is only the system. A name without a system has the one given, or none.
std::set<std::string> targets_of(const std::string& name, const std::string& system = {});

// Whether it is an application for Android, .apk or .aab. Its libraries have the same format as the ones for Linux.
bool for_android(const Release& release);
// The number that most of the names share, empty when there is none.
std::string common_version(const std::vector<std::string>& names);
// The whole numbers, as 131 in "tool-v131.zip", that most of the names share.
std::set<std::string> plain_numbers(const std::vector<std::string>& names);
// The name without the version of its release, so that the packages of two releases can be matched.
std::string package_key(const std::string& name, const std::string& version);

struct PackageCount {
    size_t compared = 0, missing = 0, added = 0;
};

// Two folders with all files of a release, as they are on its download page. Every file is one package.
std::vector<Finding> compare_packages(const std::filesystem::path& before, const std::filesystem::path& now, Options& options, PackageCount& count);

// One folder, for the systems in Options::promise alone.
std::vector<Finding> check_packages(const std::filesystem::path& now, Options& options, PackageCount& count);

std::string sha256(const std::filesystem::path& file);

}  // namespace rsb
