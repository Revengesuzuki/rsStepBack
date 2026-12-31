// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <set>
#include <string>
#include <vector>

#include "release.hpp"

namespace rsb {

struct SystemLoss {
    enum Kind { lost, warning, note } kind;
    std::string check, path, accept, before, now;
};

// What a .deb or .rpm lost apart from its files. Empty unless both releases are packages of the same kind.
// `loaded` are the libraries that programs in the new one need from the system, by the names they load them with.
// `numbers_differ` says that the two releases have different numbers.
std::vector<SystemLoss> compare_packaging(const Release& before, const Release& now, const std::set<std::string>& loaded, bool numbers_differ);

// The order of versions for dpkg and for rpm: below, equal to or above zero.
int compare_deb_versions(const std::string& a, const std::string& b);
int compare_rpm_versions(const std::string& a, const std::string& b);

}  // namespace rsb
