// SPDX-License-Identifier: GPL-3.0-or-later
// Small program for .github/workflows/action.yml. With NEW_LIBC the compiler of
// Ubuntu 24.04 turns std::strtol into a function that glibc has since 2.38.
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
#ifdef NEW_LIBC
    const long number = std::strtol(argc > 1 ? argv[1] : "2", nullptr, 10);
#else
    const long number = argc > 1 ? argv[1][0] - '0' : 2;
#endif
    std::printf("tool " TOOL_VERSION ", %ld\n", number * 2);
}
