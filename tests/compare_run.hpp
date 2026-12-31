// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <sstream>

#include "check.hpp"
#include "compare.hpp"
#include "samples.hpp"

using namespace rsb;

// With --strict, so that every rule shows. See test_doubt.cpp for the runs without it.
inline std::vector<Finding> run(const std::vector<ZipItem>& a, const std::vector<ZipItem>& b, Options o = {}) {
    o.strict = true;
    return compare(*release(a), *release(b), o);
}
inline const Finding* find(const std::vector<Finding>& all, Level level, const std::string& check) {
    const auto it = std::find_if(all.begin(), all.end(), [&](const Finding& f) { return f.level == level && f.check == check; });
    return it == all.end() ? nullptr : &*it;
}
inline int lost(const std::vector<Finding>& all) {
    return static_cast<int>(std::count_if(all.begin(), all.end(), [](const Finding& f) { return f.level == Level::lost; }));
}
inline Accepted accept(const std::string& text) {
    std::istringstream in(text);
    return Accepted(in);
}
inline Data exe(uint32_t build, std::vector<std::string> functions = {"ExitProcess"}, uint16_t major = 6) {
    PeOptions o;
    o.version = {1, 0, build, 0}, o.major = major;
    o.imports = {{"KERNEL32.dll", std::move(functions)}};
    return make_pe(o);
}
inline Data elf(const std::string& version, bool program = true, const std::string& needs = "libc.so.6",
                std::vector<std::string> more = {}) {
    ElfOptions o;
    o.program = program, o.library = needs, o.versions = {{version, false, "f"}}, o.more_libraries = std::move(more);
    return make_elf(o);
}
