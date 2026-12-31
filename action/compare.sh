#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Second half of action.yml: finds the old release, compares, writes the summary.
set -uo pipefail

work="$RUNNER_TEMP/rsstepback"

# Names and inputs can hold anything. Without this, one with a line break would start a command of its own.
say() {  # error or notice, text
    local text=${2//\%/%25}
    text=${text//$'\r'/%0D}
    text=${text//$'\n'/%0A}
    printf '%s\n' "::$1 title=rsStepBack::$text"
}
stop() {
    say error "$1"
    exit 2
}
# gh keeps its files in the home folder otherwise, and reports to GitHub how it is used.
hub() {
    (cd "$work" && XDG_CACHE_HOME="$work/gh" XDG_STATE_HOME="$work/gh" GH_TELEMETRY=false DO_NOT_TRACK=true GH_NO_UPDATE_NOTIFIER=1 gh "$@")
}

case ${PACKAGES:-} in
    true) OLD_ASSET=${OLD_ASSET:-*} ;;
    '' | false) PACKAGES= ;;
    *) stop "packages is \"$PACKAGES\", it must be true or false." ;;
esac

alone=  # only the promise is checked
if [ -z "$OLD" ] && [ -z "$OLD_ASSET" ]; then
    [ -n "${PROMISE:-}" ] || stop "Set old or old-asset."
    alone=1
fi
if [ -z "$OLD$alone" ]; then
    if [ -z "$OLD_TAG" ]; then
        # When a release starts this run, the newest one is the new release itself.
        OLD_TAG=$(hub release list --exclude-drafts --exclude-pre-releases --limit 50 --json tagName \
            --jq '[.[].tagName | select(. != env.GITHUB_REF_NAME)][0] // ""') || stop "The releases could not be listed."
        if [ -z "$OLD_TAG" ] && [ -n "${PROMISE:-}" ]; then
            say notice "There is no earlier release, so only the promise was checked."
            alone=1
        elif [ -z "$OLD_TAG" ]; then
            say notice "There is no earlier release, so nothing was compared."
            echo "There is no earlier release, so nothing was compared." >> "$GITHUB_STEP_SUMMARY"
            exit 0
        fi
    fi
fi
if [ -z "$OLD$alone" ]; then
    rm -rf "$work/last"
    mkdir -p "$work/last"
    hub release download --pattern "$OLD_ASSET" --dir "$work/last" -- "$OLD_TAG" ||
        stop "$OLD_ASSET could not be downloaded from $OLD_TAG."
    files=("$work/last"/*)
    last="$OLD_TAG, ${files[0]##*/}"
    if [ -n "$PACKAGES" ]; then
        OLD=$work/last
        last="$OLD_TAG, ${#files[@]} files"
    else
        [ "${#files[@]}" = 1 ] || stop "$OLD_ASSET matches ${#files[@]} files in $OLD_TAG, it must match one."
        OLD="${files[0]}"
    fi
    printf '%s\n' "Last release: ${last//[[:cntrl:]]/?}"
fi
# A folder can be called like an option.
case $OLD in -*) OLD=./$OLD ;; esac
case $NEW in -*) NEW=./$NEW ;; esac

number='^v?[0-9]+(\.[0-9]+)+$'
if [ -z "$OLD_VERSION" ] && [[ $OLD_TAG =~ $number ]]; then OLD_VERSION=$OLD_TAG; fi
if [ -z "$NEW_VERSION" ] && [ "${GITHUB_REF_TYPE:-}" = tag ] && [[ $GITHUB_REF_NAME =~ $number ]]; then
    NEW_VERSION=$GITHUB_REF_NAME
fi

options=()
[ -z "$PACKAGES" ] || options+=(--packages)
[ -z "$OLD_VERSION" ] || options+=(--old-version "$OLD_VERSION")
[ -z "$NEW_VERSION" ] || options+=(--new-version "$NEW_VERSION")
[ -z "$MAIN" ] || options+=(--main "$MAIN")
[ -z "$ACCEPT" ] || options+=(--accept "$ACCEPT")
[ -z "${PROMISE:-}" ] || options+=(--promise "$PROMISE")
[ -z "$CHANGES" ] || options+=(--changes "$CHANGES")
case $STRICT in
    true) options+=(--strict) ;;
    '' | false) ;;
    *) stop "strict is \"$STRICT\", it must be true or false." ;;
esac
[ -z "$WINDOWS_TABLE" ] || options+=(--windows-table "$WINDOWS_TABLE")

# A job can use the action several times, and each result keeps its own files.
run=1
while [ -e "$work/result-$run.txt" ]; do run=$((run + 1)); done
result="$work/result-$run"

echo "json=$result.json" >> "$GITHUB_OUTPUT"
releases=("$OLD" "$NEW")
[ -z "$alone" ] || releases=("$NEW")
"$work/bin/rsstepback" "${releases[@]}" --json "$result.json" ${options[@]+"${options[@]}"} 2>&1 | tee "$result.txt"
code=${PIPESTATUS[0]}

{
    echo "### rsStepBack"
    echo
    sed 's/^/    /' "$result.txt" | head -c 1000000
} >> "$GITHUB_STEP_SUMMARY"

case $code in
    0) ;;
    1) say error "$(sed -n '/^Lost: [0-9]/p' "$result.txt" | tail -n 1)" ;;
    *) stop "The comparison did not finish. $(tail -n 1 "$result.txt")" ;;
esac
exit "$code"
