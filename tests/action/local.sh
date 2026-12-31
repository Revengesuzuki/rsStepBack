#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs action/compare.sh without GitHub: local.sh <rsstepback> <new folder>.
# A small script stands in for gh and finds its releases in folders.
set -euo pipefail
tool=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
script=$(cd "$(dirname "$0")/../.." && pwd)/action/compare.sh
mkdir -p "$2"
cd "$2"
mkdir -p bin temp/rsstepback/bin old/bin new/bin bad ./--help gh/v1.4.0 gh/v1.5.0
cp "$tool" temp/rsstepback/bin/rsstepback
cp "$tool" old/bin/tool
cp "$tool" new/bin/tool
echo text > bad/readme.txt
echo text > ./--help/readme.txt
cmake -E tar cf gh/v1.4.0/tool-1.4.0-linux.zip --format=zip old
cp gh/v1.4.0/tool-1.4.0-linux.zip gh/v1.4.0/tool-1.4.0-debug.zip
cat > bin/gh <<'END'
#!/usr/bin/env bash
if [ "$2" = list ]; then  # the newest first, like the filter in compare.sh
    for tag in $RELEASES; do [ "$tag" = "$GITHUB_REF_NAME" ] || { echo "$tag"; exit; }; done
    exit
fi
found=1
[ "$PWD" = "$RUNNER_TEMP/rsstepback" ] || { echo "gh started in $PWD"; exit 1; }
# It keeps answers and a number for this device in the home folder otherwise, and reports its use.
[ "$XDG_CACHE_HOME|$XDG_STATE_HOME|$GH_TELEMETRY" = "$PWD/gh|$PWD/gh|false" ] || { echo "gh may write to the home folder"; exit 1; }
for file in "$RUNNER_TEMP"/../gh/"$8"/$4; do [ -e "$file" ] && cp "$file" "$6" && found=0; done
exit $found
END
chmod +x bin/gh

try() {  # exit code, text in the output, variables...
    local code=0 want=$1 text=$2
    shift 2
    : > output
    : > summary
    env PATH="$PWD/bin:$PATH" RUNNER_TEMP="$PWD/temp" GITHUB_OUTPUT=output GITHUB_STEP_SUMMARY=summary \
        GITHUB_REF_NAME=v1.5.0 GITHUB_REF_TYPE=tag RELEASES="v1.5.0 v1.4.0" OLD= NEW=new OLD_ASSET= OLD_TAG= PACKAGES= MAIN=none \
        OLD_VERSION= NEW_VERSION= ACCEPT= CHANGES= STRICT= WINDOWS_TABLE= "$@" bash "$script" > log 2>&1 || code=$?
    if [ "$code" != "$want" ] || ! grep -qF -- "$text" log; then
        echo "$*: exit code $code, expected $want and \"$text\""
        head -n 20 log
        exit 1
    fi
}

try 0 "Last release: v1.4.0, tool-1.4.0-linux.zip" OLD_ASSET='tool-*-linux.zip'
grep -q "^json=.*/result-[0-9]*.json$" output
grep -q "Nothing lost" summary
try 1 "::error title=rsStepBack::Lost: 1." OLD_ASSET='tool-*-linux.zip' NEW=bad MAIN=tool
try 1 "LOST  gone  tool" OLD=old NEW=bad MAIN=tool
try 2 "matches 2 files" OLD_ASSET='tool-*.zip'
try 2 "could not be downloaded from v1.4.0" OLD_ASSET='nothing-*'
try 2 "could not be downloaded from v1.5.0" OLD_ASSET='tool-*-linux.zip' OLD_TAG=v1.5.0
try 0 "no earlier release" OLD_ASSET='tool-*-linux.zip' RELEASES=v1.5.0
try 2 "Set old or old-asset" MAIN=

# The systems of a promise, without a last release and next to one. The program is one for the system of this test.
case $(uname -s) in Linux) other="windows 10" ;; *) other="glibc 2.17" ;; esac
echo "$other" > systems.txt
try 0 "NOT CHECKED  promise" PROMISE=systems.txt
grep -q "No promise could be checked" summary
try 0 "only the promise was checked" OLD_ASSET='tool-*-linux.zip' RELEASES=v1.5.0 PROMISE=systems.txt
try 0 "Last release: v1.4.0" OLD_ASSET='tool-*-linux.zip' PROMISE=systems.txt
grep -q "NOT CHECKED  promise" summary
grep -q "Nothing lost" summary
# The same for a whole release. Without a package for the system it is a loss.
mkdir -p page
cp gh/v1.4.0/tool-1.4.0-linux.zip page/tool-1.5.0-linux.zip
try 1 "only the promise was checked" PACKAGES=true NEW=page RELEASES=v1.5.0 PROMISE=systems.txt
grep -q "LOST  promise  (release)" summary
grep -q "Packages checked: 1" summary
try 1 "Last release: v1.4.0" PACKAGES=true NEW=page OLD_ASSET='tool-*-linux.zip' PROMISE=systems.txt
grep -q "Packages compared: 1, missing: 0, new: 0" summary
echo "promise $other" > accept.txt
try 0 "ACCEPTED  promise  (release)" PACKAGES=true NEW=page RELEASES=v1.5.0 PROMISE=systems.txt ACCEPT=accept.txt
grep -q "Nothing that fails the run" summary
echo "ubuntu 1.04" > systems.txt
try 2 "is no system that rsStepBack knows" PROMISE=systems.txt
echo "$other" > systems.txt
try 2 "did not finish" OLD=old NEW=missing

# A whole release: the last one has a package more.
mkdir -p dist
cp gh/v1.4.0/tool-1.4.0-linux.zip dist/tool-1.5.0-linux.zip
# Its name has the system, because the program inside is one for the system of this test.
mv gh/v1.4.0/tool-1.4.0-debug.zip gh/v1.4.0/tool-1.4.0-linux-debug.zip
try 0 "Last release: v1.4.0, 2 files" PACKAGES=true NEW=dist
grep -q "Packages compared: 1, missing: 1, new: 0" summary
cp gh/v1.4.0/tool-1.4.0-linux.zip gh/v1.4.0/tool-1.4.0-windows-x86_64.zip
rm gh/v1.4.0/tool-1.4.0-linux-debug.zip
try 1 "LOST  package  tool-1.4.0-windows-x86_64.zip" PACKAGES=true NEW=dist
try 1 "::error title=rsStepBack::Lost: 1." PACKAGES=true NEW=dist
try 0 "Last release: v1.4.0, 1 files" PACKAGES=true NEW=dist OLD_ASSET='tool-*-linux.zip'
try 2 "packages is" OLD=old PACKAGES=yes
rm gh/v1.4.0/tool-1.4.0-windows-x86_64.zip

# Nothing in the inputs or names is a command for GitHub, for the shell or an option.
quiet() {  # nothing but our own commands, and no file from the shell
    if grep -E '^[[:space:]]*::|##\[' log | grep -vE '^::(error|notice) title=rsStepBack::' || [ -e ran ]; then
        echo "A text became a command."
        exit 1
    fi
}
evil=$'"; touch ran; $(touch ran) `touch ran` "\r\n::error::x\n::set-output name=json::x\n##[error]x 100%0A'
for input in OLD NEW OLD_ASSET MAIN OLD_VERSION NEW_VERSION ACCEPT CHANGES STRICT WINDOWS_TABLE PACKAGES PROMISE; do
    want=2 text="::error title=rsStepBack::"
    if [ $input = MAIN ]; then want=0 text="Nothing lost"; fi
    if [ $input = OLD_ASSET ]; then try $want "$text" "OLD_ASSET=$evil"; else try $want "$text" OLD=old "$input=$evil"; fi
    quiet
done
try 2 '"%0D%0A::error::x%0A::set-output name=json::x%0A##[error]x 100%250A", it must be' OLD=old "STRICT=$evil"
try 2 "could not be downloaded" OLD_ASSET='tool-*-linux.zip' "OLD_TAG=$evil"
quiet
mkdir -p odd
cp "$tool" $'odd/a\n::error::x\n##[error]x 100%0A::error::y'
try 1 "LOST  gone  a?::error::x?" OLD=odd NEW=bad STRICT=true
quiet
try 1 "LOST" OLD=old NEW=--help MAIN=tool
rm -rf odd

# Every other input reaches the program.
version=$("$tool" --version)
version=${version##* }
echo "gone tool" > accept.txt
echo "Remove tool" > changes.txt
printf 'WaitOnAddress\tapi-ms-win-core-synch-l1-2-0.dll\t6.2\n' > table.txt
try 0 "ACCEPTED  gone  tool" OLD=old NEW=bad ACCEPT=accept.txt WINDOWS_TABLE=table.txt
try 1 "said Remove tool" OLD=old NEW=bad MAIN=tool CHANGES=changes.txt
try 1 "still contains $version, not 9.9.9" OLD=old MAIN=tool OLD_VERSION="v$version" NEW_VERSION=9.9.9
try 2 "is not function, library, version" OLD=old WINDOWS_TABLE=accept.txt

# strict reaches the program too. What it does is tested in cli.cmake.
try 2 "it must be true or false" OLD=old STRICT=yes
try 0 "Nothing lost" OLD=old STRICT=false
try 0 "Nothing lost" OLD=old STRICT=true
try 0 "WARNING  gone  tool" OLD=old NEW=bad
try 1 "LOST  gone  tool" OLD=old NEW=bad STRICT=true

# GitHub drops a summary of more than 1 MiB. Many short lines are the worst case.
cat > temp/rsstepback/bin/rsstepback <<'END'
#!/usr/bin/env bash
yes "LOST  gone  a/b" | head -n 100000
exit 1
END
try 1 "LOST" OLD=old
size=$(wc -c < summary)
if [ "$size" -gt 1048576 ] || [ "$size" -lt 900000 ]; then
    echo "The summary has $size bytes."
    exit 1
fi
echo "All results are right."
