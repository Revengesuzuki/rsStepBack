# rsStepBack

Your new release against your last one: what did it silently lose?

A new build image or compiler can make a program need a newer Windows or
Linux while every test on the build machine still passes. rsStepBack opens the
release people already have and the one you are about to publish, and lists what
went missing in between.

Output for two small test archives:

    $ rsstepback tool-1.4.zip tool-1.5.zip
    LOST  glibc  bin/tool
        old  2.34  GLIBC_2.34 from libc.so.6 (__libc_start_main)
        new  2.38  GLIBC_2.38 from libc.so.6 (__isoc23_strtol)
        also bin/tool-helper
    NOT CHECKED  version  (release)
        new  several programs, name one with --main

    Lost: 1. Accepted: 0, notes: 0, not checked: 1.

## Get it

Each release has a zip file for Linux, Windows and macOS. The program inside
needs no installation, and on Linux it needs no particular glibc. Any of the
three can read releases for all three systems.

The packages are built, tested and started on Ubuntu 24.04, on the Windows runner of
GitHub and on an Apple silicon Mac. The macOS program also has an Intel half,
which nobody has started yet. None of the packages is signed, so Windows and macOS may
warn before the first start.

To build it, you need a C++20 compiler and CMake 3.20 or newer:

    cmake -S . -B build
    cmake --build build --config Release
    ctest --test-dir build -C Release

## In a GitHub workflow

Run it after your build and before you publish:

    - uses: Revengesuzuki/rsStepBack@v0.1.0
      with:
        old: downloads/tool-1.4.zip
        new: dist/tool-1.5.zip

The step fails when something was lost and writes the full list to the run
summary. `main`, `accept` and `windows-table` are the options described below.
The action builds rsStepBack from source, which takes a few seconds.

If the last release is on GitHub, the action can fetch it. Give the name of one
zip file in it, with `*` for the parts that change:

    - uses: Revengesuzuki/rsStepBack@v0.1.0
      with:
        old-asset: tool-*-linux.zip
        new: dist/tool-1.5-linux.zip

It takes the newest full release whose tag is not the one being built, or the
one named in `old-tag`. When there is no earlier release, the step says so and passes.
Our own packages are compared this way.

## What counts as lost

These end with exit code 1:

| Name | Meaning |
| --- | --- |
| `windows` | a program needs a newer Windows |
| `glibc`, `glibcxx`, `cxxabi` | a Linux program needs a newer system library |
| `arch` | a processor type is no longer included |
| `signature` | a signed file is unsigned, or lost its certificate |
| `gone` | a program or library is missing |
| `damaged` | a file that could be read no longer can |
| `version` | the version number of the main program did not rise |

A program is judged together with the shipped libraries it loads at start. A
higher need in any other library is a note, and so are other missing files,
large size changes, a newly needed library and a higher declared macOS version.

Exit code 0 means nothing was lost in the checks that ran. Code 2 means the
comparison did not finish. Anything that could not be checked is listed as `NOT CHECKED`.

## The version check

It catches a release that was renamed but contains the old build. Use
`--main tool` when the release has several programs.

A Windows program has a version field and a macOS application has an
`Info.plist` in XML form; there the number must rise. Other programs are
searched for the number as text. The numbers to look for come from the names, such as
`tool-1.4.0.zip`, or from `--old-version` and `--new-version`. If the old
number is still in its old place and the new one is nowhere, that is a loss.

We tried this on 193 steps between real releases. It confirmed 161 and said
`NOT CHECKED` for 32, with no false loss. When the same old build was
compared under the new number, it reported 158 of 193 and said `NOT CHECKED`
for the other 35. Numbers with a single dot, such as 4.8, are too short to search for.

The text search and the macOS check are newer than 0.1.0.

## Intended changes

Write them in a file and pass it with `--accept`:

    # we dropped Windows 8 in 1.5
    windows 10.0
    gone old-plugin.dll

`windows 10.0` accepts a rise up to 10.0 and no further. A line that matches
nothing is reported, so the file does not fill up with old entries.

## Windows versions

Without help, rsStepBack compares the version in the header of a Windows
program and lists newly used Windows functions as not checked. With
`--windows-table` it can also say which Windows version a function needs. The
table is a text file with a function, a library and a version per line,
separated by tabs:

    WaitOnAddress	api-ms-win-core-synch-l1-2-0.dll	6.2

No table is included at the moment.

## Limits

- It reads files and never runs them, so it cannot promise that a program starts.
- Functions looked up while running and files downloaded later are invisible.
- A signature is reported as present or absent. It is not verified.
- Input is a folder or a zip file. Unpack `.tar.gz`, `.7z` and installers first.
- Zip files with encryption or a method other than deflate cannot be read.

## Licence

GPL-3.0-or-later. Copies must keep the [NOTICE](NOTICE) file.
