// SPDX-License-Identifier: GPL-3.0-or-later
#include <fstream>
#include <iostream>

#include "compare.hpp"

namespace {

const char usage[] =
    "rsstepback <old> <new> [options]\n"
    "\n"
    "Compares two releases, each a folder or a zip file, and reports what the\n"
    "new one lost.\n"
    "\n"
    "  --main <file>           program whose version number must rise\n"
    "  --accept <file>         changes that are intended, one per line\n"
    "  --windows-table <file>  functions and the first Windows version with them\n"
    "  --version               print the version of rsStepBack\n"
    "\n"
    "Exit code: 0 nothing lost, 1 something lost, 2 the comparison did not finish.\n";

// File names come from the release, so keep control characters off the terminal.
std::string clean(const std::string& text) {
    std::string out;
    for (const char c : text) out += static_cast<unsigned char>(c) < 32 || c == 127 ? '?' : c;
    return out;
}

void print(const rsb::Finding& f) {
    static const char* const names[] = {"LOST", "ACCEPTED", "NOTE", "NOT CHECKED"};
    std::cout << names[static_cast<int>(f.level)] << "  " << f.check << "  " << clean(f.path) << '\n';
    if (!f.before.empty()) std::cout << "    old  " << clean(f.before) << '\n';
    if (!f.now.empty()) std::cout << "    new  " << clean(f.now) << '\n';
    if (f.also.empty()) return;
    std::cout << "    also " << clean(f.also[0]);
    for (size_t i = 1; i < f.also.size() && i < 4; ++i) std::cout << ", " << clean(f.also[i]);
    if (f.also.size() > 4) std::cout << " and " << f.also.size() - 4 << " more";
    std::cout << '\n';
}

int run(int argc, char** argv) {
    std::vector<std::string> paths;
    rsb::Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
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
        if (i + 1 == argc) throw rsb::Damaged(arg + ": unknown option or missing value");
        const std::string value = argv[++i];
        if (arg == "--main") {
            options.main = value;
        } else if (arg == "--accept" || arg == "--windows-table") {
            std::ifstream in(value);
            if (!in) throw rsb::Damaged(value + ": cannot be opened");
            try {
                if (arg == "--accept")
                    options.accepted = rsb::Accepted(in);
                else
                    options.windows = rsb::WindowsTable(in);
            } catch (const rsb::Damaged& e) {
                throw rsb::Damaged(value + ": " + e.what());
            }
        } else {
            throw rsb::Damaged(arg + ": unknown option");
        }
    }
    if (paths.size() != 2) {
        std::cerr << usage;
        return 2;
    }

    std::unique_ptr<rsb::Release> releases[2];
    for (int i = 0; i < 2; ++i) {
        try {
            releases[i] = rsb::open_release(paths[static_cast<size_t>(i)]);
        } catch (const rsb::Damaged& e) {
            throw rsb::Damaged(paths[static_cast<size_t>(i)] + ": " + e.what());
        }
        // An empty side would make everything or nothing look lost.
        if (releases[i]->entries().empty()) throw rsb::Damaged(paths[static_cast<size_t>(i)] + ": has no files");
    }

    size_t count[4]{};
    for (const rsb::Finding& f : rsb::compare(*releases[0], *releases[1], options)) {
        print(f);
        ++count[static_cast<int>(f.level)];
    }
    if (count[0])
        std::cout << "\nLost: " << count[0];
    else
        std::cout << "\nNothing lost in what was checked";
    std::cout << ". Accepted: " << count[1] << ", notes: " << count[2] << ", not checked: " << count[3] << ".\n";
    return count[0] ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "rsstepback: " << clean(e.what()) << '\n';
        return 2;
    }
}
