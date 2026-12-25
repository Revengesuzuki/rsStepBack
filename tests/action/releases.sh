#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes tool 1.4.0 and two versions of 1.5.0 in the folder $1: one that lost
# nothing, and one that needs a newer glibc and has no tool-helper.
set -euo pipefail
source=$(cd "$(dirname "$0")" && pwd)/tool.cpp
mkdir -p "$1"
cd "$1"

build() {  # folder, version, options
    mkdir -p "$1/bin"
    g++ -O2 "-DTOOL_VERSION=\"$2\"" "${@:3}" "$source" -o "$1/bin/tool"
    g++ -O2 "-DTOOL_VERSION=\"helper $2\"" "$source" -o "$1/bin/tool-helper"
    echo "tool $2" > "$1/README.txt"
}

build tool-1.4.0 1.4.0
cmake -E tar cf tool-1.4.0-linux.zip --format=zip tool-1.4.0

build good/tool-1.5.0 1.5.0
(cd good && cmake -E tar cf tool-1.5.0-linux.zip --format=zip tool-1.5.0)

build bad/tool-1.5.0 1.5.0 -DNEW_LIBC
rm bad/tool-1.5.0/bin/tool-helper
tar -C bad -czf bad/tool-1.5.0-linux.tar.gz tool-1.5.0

printf '%s\n' "Read numbers with more than one digit" "Remove tool-helper, tool does its work" > changes.txt
printf '%s\n' "# meant in 1.5.0" "glibc 2.38" "gone bin/tool-helper" > accept.txt
