// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <iostream>
#include <string>

#include "bytes.hpp"

inline int failures = 0;

#define CHECK(what)                                                              \
    do {                                                                         \
        if (!(what)) {                                                           \
            ++failures;                                                          \
            std::cerr << __FILE__ << ':' << __LINE__ << ": " << #what << '\n';   \
        }                                                                        \
    } while (0)

// The call must refuse the file, and say why.
template <class F>
void check_damaged(int line, const std::string& reason, F&& call) {
    try {
        call();
    } catch (const rsb::Damaged& e) {
        if (std::string(e.what()).find(reason) != std::string::npos) return;
        std::cerr << "line " << line << ": wrong reason: " << e.what() << '\n';
        ++failures;
        return;
    }
    std::cerr << "line " << line << ": accepted, expected: " << reason << '\n';
    ++failures;
}
#define DAMAGED(reason, call) check_damaged(__LINE__, reason, [&] { (void)(call); })

inline int result() {
    if (failures) std::cerr << failures << " failed\n";
    return failures ? 1 : 0;
}
