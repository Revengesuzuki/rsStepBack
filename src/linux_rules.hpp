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

// A system that a package can be made for, and what every installation of it has.
struct System {
    std::string name;
    uint64_t glibc;  // 39 for 2.39
    uint64_t cpp;    // 33 for libstdc++.so.6.0.33
    std::string gcc;  // the version of the package with that
};
// "enterprise linux 9" in small letters, nothing when it is not in the table.
const System* system_called(const std::string& name);
// The one that a version such as "1.4.0-1.el9", or a file name, stands for.
const System* named_in(const std::string& text);
// What a .deb or .rpm asks for that this system is too old for, as "libc6 (>= 2.38)". Empty when there is nothing.
std::string too_new_for(const PackageInfo& info, const System& system);
// The one that the versions of both packages name, as "1.4.0-1.el9" or "1.4.0-1~noble" do.
const System* made_for(const Release& before, const Release& now);

// What the comparison of the files knows already.
struct Known {
    std::set<std::string> loaded;  // libraries that programs in the new release need from the system, by the names they load them with
    std::string glibc;             // the newest one that a file of the old release needs
    std::string number;            // the one of the old release, when the new one has another
    bool older = false;            // the number of the new release is lower
};

// What a .deb or .rpm lost apart from its files. Empty unless both releases are packages of the same kind.
std::vector<SystemLoss> compare_packaging(const Release& before, const Release& now, const Known& known);

// The order of versions for dpkg and for rpm: below, equal to or above zero.
int compare_deb_versions(const std::string& a, const std::string& b);
int compare_rpm_versions(const std::string& a, const std::string& b);

}  // namespace rsb
