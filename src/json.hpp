// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "packages.hpp"

namespace rsb {

struct Report {
    std::string version;  // of rsStepBack
    std::string before, now;
    std::vector<Finding> findings;
    std::string error{};  // why the comparison did not finish, empty when it did
    std::optional<PackageCount> packages{};  // with --packages
};

// The result for other programs. README.md describes the fields.
std::string to_json(const Report& report);

}  // namespace rsb
