#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Looks into the three JSON files of the workflow: good, bad, accepted.
set -euo pipefail

expect() {  # file, jq expression, expected text
    local found
    found=$(jq -r "$2" "$1")
    if [ "$found" != "$3" ]; then
        echo "$1: $2"
        echo "expected: $3"
        echo "found:    $found"
        exit 1
    fi
}

lost='[.findings[] | select(.level == "lost") | .check] | sort | join(" ")'
expect "$1" .result "nothing lost"
expect "$1" '.count.lost + .count.accepted' 0
expect "$1" '.count["not checked"]' 0
expect "$2" .result lost
expect "$2" "$lost" glibc
expect "$2" .count.warning 1
expect "$2" '.findings[] | select(.check == "gone") | .mentioned' "Remove tool-helper, tool does its work"
expect "$3" .result "nothing lost"
expect "$3" .count.accepted 2
expect "$3" .count.warning 0
echo "All three results are right."
