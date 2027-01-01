<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/banner-light.webp"><img width="100%" src="docs/images/art/banner-dark.webp" alt="rsStepBack. A ladder with a broken rung."></picture>

Your new release against your last one: what did it silently lose?

A new build image or compiler can make a program need a newer Windows or
Linux while every test on the build machine still passes. rsStepBack opens the
release people already have and the one you are about to publish, and lists what
went missing in between.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/how-light.webp"><img width="100%" src="docs/images/art/how-dark.webp" alt="Three steps. Take your last release and the new one. rsStepBack opens both and compares them. It lists what went missing."></picture>

Output for two small test archives:

    $ rsstepback tool-1.4.zip tool-1.5.zip
    LOST  glibc  bin/tool
        old  2.34  GLIBC_2.34 from libc.so.6 (__libc_start_main)
        new  2.38  GLIBC_2.38 from libc.so.6 (__isoc23_strtol)
        also bin/tool-helper
    NOT CHECKED  version  bin/tool
        new  no version field inside, and 1.5 is too short to search for

    Lost: 1. Warnings: 0, accepted: 0, notes: 0, not checked: 1.

## Get it

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/install-light.webp"><img align="right" width="110" src="docs/images/art/install-dark.webp" alt=""></picture>

Each release has a zip file for Linux, Windows and macOS. The program inside
needs no installation, and on Linux it needs no particular glibc. Any of the
three can read releases for all three systems.

The packages are built, tested and started on Ubuntu 24.04, on the Windows runner of
GitHub and on an Apple silicon Mac. The Intel half of the macOS program was started
there too, through Rosetta, but never on an Intel Mac. None of the packages is signed, so Windows and macOS may
warn before the first start. The SHA-256 of each package is in the notes of its release.

To build it, you need a C++20 compiler and CMake 3.20 or newer:

    cmake -S . -B build
    cmake --build build --config Release
    ctest --test-dir build -C Release
    cmake --install build --config Release --prefix here

The program is then `here/bin/rsstepback`, and `--help` lists its options.

## In a GitHub workflow

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/action-light.webp"><img align="right" width="110" src="docs/images/art/action-dark.webp" alt=""></picture>

Run it after your build and before you publish:

    - uses: Revengesuzuki/rsStepBack@v3.1.0
      with:
        old: downloads/tool-1.4.zip
        new: dist/tool-1.5.zip

The step fails when something was lost and writes the result to the run
summary, with up to five files per finding. The inputs `main`, `old-version`,
`new-version`, `accept`, `changes`, `strict` and `windows-table` are the options described below.
The output `json` holds the path of the [result as JSON](#json). The action
builds rsStepBack from source, which takes about half a minute on a runner with two
processors. A job can use it several times, once for each package, and builds it only once.

If the last release is on GitHub, the action can fetch it. Give the name of one
file in it, with `*` for the parts that change:

    - uses: Revengesuzuki/rsStepBack@v3.1.0
      with:
        old-asset: tool-*-linux.zip
        new: dist/tool-1.5-linux.zip

It takes the newest full release whose tag is not the one being built, or the
one named in `old-tag`. When there is no earlier release, the step says so and
passes, and the output `json` is empty.
Our own packages are compared this way.

The permission `contents: read` is enough. The action writes only to the temporary folders of the runner, the run summary and
its output. It starts CMake with your compiler, and `gh` when you use `old-asset`. Only `gh` connects to anything, which is GitHub, with its report about its own use turned off. The program itself starts no other program,
connects to nothing and writes only the file of `--json`.

To compare everything you publish, give the folder with all files of the new release:

    - uses: Revengesuzuki/rsStepBack@v3.1.0
      with:
        packages: true
        new: dist

The action then fetches all files of the last release, or those that `old-asset` names. [A whole release](#a-whole-release) says what it looks for.

A [workflow](.github/workflows/action.yml) here uses the action on a small C++ program, and [another repository](https://github.com/Revengesuzuki/rsStepBack-example) uses it from outside, with every input. That one also runs the commands of this page with the published packages, on Linux, Windows and macOS.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## A whole release

When one job of a build fails, the release can come out without its package for macOS or for ARM, and everybody else still finds theirs. With `--packages` the two arguments are folders with all files of a release page:

    $ rsstepback v1.4 v1.5 --packages
    LOST  glibc  tool-1.5.0-linux-x86_64.zip: bin/tool
        old  2.34  GLIBC_2.34 from libc.so.6 (__libc_start_main)
        new  2.38  GLIBC_2.38 from libc.so.6 (__isoc23_strtol)
    LOST  package  tool-1.4.0-linux-arm64.zip
        old  a package for Linux aarch64
        new  the new release has none for Linux aarch64

    Lost: 2. Warnings: 0, accepted: 0, notes: 0, not checked: 0.
    Packages compared: 1, missing: 1, new: 0.

rsStepBack finds the old and the new file of each package by the name without its version and compares the two as described below. It also looks at the release as a whole:

| Name | Result | Meaning |
| --- | --- | --- |
| `package` | lost | the new release has nothing any more for a system or processor |
| `package` | warning | a package is missing, but another one for the same system is there, or nothing says what it was for. So is a signature or checksum, or a file that programs read to update themselves, such as `latest.yml` |
| `checksum` | lost | a file is not the one that the SHA-256 list of the release describes |
| `checksum` | warning | the list names a file that is not there |
| `empty`, `damaged` | lost | a package has no content, or can no longer be read |
| `name` | note | the only package for a system has a new name, so old links to it no longer work |

System and processor come from the name of the file, and from the programs inside when the name does not say them. Every file is one package, so do not unpack them. Files may also lie in folders right inside, as `actions/download-artifact` makes them. An installer such as `.msi` or `.dmg` cannot be opened. It is `NOT CHECKED`, but its absence is noticed.
Only SHA-256 lists are compared. `package Linux aarch64` in the [file for `--accept`](#intended-changes) accepts that there is no package for it any more, and `package tool-linux-arm64.zip` accepts one file. When more than five packages have new names, that is one note.

We tried this on 48 steps between releases of 24 projects on PyPI that we had not looked at before. In 7 steps 12 systems or processors had lost their packages, counted by another script from the file names. rsStepBack reported these 12 and no other. All of these packages are wheels for Python, whose names follow a rule. Names on other release pages are less regular. We read the names of 205 steps from 70 projects on GitHub and wrote rules for what 1.0.0 got wrong there. Then we took 120 steps from 65 other projects: 4 steps failed, and in each of them the packages named were gone.

## The systems you promise

A first release has nothing to be compared with. And when each release needs a little more than the one before, no single step looks large. So write down once on which systems your programs must start:

    # systems.txt
    ubuntu 22.04
    enterprise linux 9
    windows 10
    macos 12

and check a release against that, with or without an old one:

    $ rsstepback --promise systems.txt tool-1.5.0.zip
    LOST  promise  bin/tool
        for  ubuntu 22.04, which has glibc 2.35
        new  needs GLIBC_2.38 from libc.so.6 (__isoc23_strtol)

    Lost: 1. Warnings: 0, accepted: 0, notes: 0, not checked: 0.

In the action it is the input `promise`, which also works for the first release:

    - uses: Revengesuzuki/rsStepBack@v3.1.0
      with:
        new: dist/tool.zip
        promise: systems.txt

| Line | Known versions | What breaks it |
| --- | --- | --- |
| `ubuntu` | 16.04, 18.04, 20.04, 22.04, 24.04, 26.04 | a program, or a library from the release that it loads at start, needs a newer glibc or libstdc++. For a `.deb`, also when it asks for a newer `libc6` or `libstdc++6` |
| `debian` | 9 to 13 | the same |
| `enterprise linux` | 7 to 10, for Red Hat, Rocky, Alma and others | the same, for an `.rpm` |
| `glibc` | any, such as 2.31 | a newer glibc. It says nothing about libstdc++ |
| `windows` | 7, 8, 8.1, 10, 11 | a higher version in the header of a program, or for Windows 7 a library it does not have. Functions only with [`--windows-table`](#windows-versions) |
| `macos` | any, such as 12 or 13.5 | a higher version in the Info.plist of the application, or else in the header of the program |

Any other line ends with exit code 2. A promise that holds is not printed. Without an old release the last lines say `Every promise holds in what was checked`, or `No promise could be checked` when nothing in the release was for any of the systems. The exit code is 0 in both cases, so read that line.

- A name such as `tool-ubuntu-24.04.zip` or `tool-1.5.el9.rpm` says which system a package is for, and it is only checked for that one. A `.deb` is never checked for Enterprise Linux, nor an `.rpm` for Ubuntu and Debian.
- When a release has no program for a promised system, that is `NOT CHECKED`. With `--packages` it is a loss, because then all packages are there, unless one that cannot be opened may be for that system. Links in the folder are not followed and count as such a package.
- Every package counts. When you offer one for new systems next to one for old systems and the names do not say so, accept it: `promise ubuntu 22.04 tool-linux.zip`. `promise ubuntu 22.04` accepts all of them.
- Applications for iOS and Android, and programs marked as built for a BSD or Solaris, do not count as programs for macOS or Linux.
- Programs built for musl are `NOT CHECKED`. So is a need for glibc 2.35 on Enterprise Linux 9, because its updates have added a part of 2.35 to 2.34.
- `macos 12` means 12.0. A program with 12.3 in its header breaks it. For Apple's own processors nothing below 11 is asked.

A promise that holds does not mean that the program works. rsStepBack starts nothing. It does not see other libraries that a system lacks, files that a program loads later by name, or what an installer brings with it. macOS starts some programs from a terminal although their header names a newer version.

We wrote down what 36 projects say about their oldest systems and took 123 packages from their newest releases before the program had seen one. It could open 119 of them. 142 times a package was for a promised system: 133 promises held and 9 were broken, in 6 packages. A script that only uses `readelf`, `objdump` and the headers of macOS programs came to the same result each time. Nine are few, so we also checked each package against all systems in the table above. Of 229 broken lines the script confirmed 226. The other 3 are one Windows program in three packages. We looked at it by hand: it brings a library that Windows 7 cannot load, but it loads that only after its own start, which the script does not follow. The script had two mistakes about Windows programs that we repaired after we had seen the first results. Afterwards we changed one rule, about names such as `ubuntu-25.04`. Nobody started the programs on the old systems.

## Packages for Linux

A `.deb` or `.rpm` file has more to lose than files. If it comes out without its service, the next update removes the service and nothing starts any more:

    $ rsstepback tool_1.4.0-1_amd64.deb tool_1.5.0-1_amd64.deb
    LOST  service  usr/lib/systemd/system/tool.service
        old  starts tool
        new  not in the new release, which still has tool
    NOT CHECKED  version  usr/bin/tool
        new  no version field inside, and the old program does not contain 1.4.0

    Lost: 1. Warnings: 0, accepted: 0, notes: 0, not checked: 1.

The files inside are compared like those of an archive, and these come on top. They end with exit code 1:

| Name | Meaning |
| --- | --- |
| `service` | a unit of systemd or a script in `/etc/init.d` is gone and its program is still there, or a timer is gone and nothing else starts its service |
| `config` | a configuration file in a `.deb` is no longer marked as one, so an update replaces what the user wrote |
| `script` | the scripts no longer make the user that a service runs as, or no longer give special rights to a program that is still there. The same goes for starting a service or making a link, when the new package has no script at all |
| `depends` | the package asks for a newer `libc6`, `glibc` or `libstdc++6`, and older systems refuse it then. Or it asks for no library any more, although its programs still load some |
| `version` | the version is lower for dpkg or rpm than the one before, or still the same, so systems do not update. When the number of the release is lower too, as for a repair of an older version, this is a note |
| `permission` | a program no longer runs with the rights of its owner or has lost its capabilities, and no script gives them back |
| `signature` | an `.rpm` was signed and is not |

These are warnings, because they are often meant: a service that is gone together with its program, a configuration file that is not brought any more, any other package that is not asked for any more, another number of a library, such as `libssl3` for `libssl1.1`, a program for Windows in the package that needs a new library, a glibc up to 2.17, another name of the package, a script that no longer does one of the things above or sets the owner of files, a `.deb` without its signature, and as `system-file` a missing menu entry or a missing file for udev, D-Bus, polkit, cron, tmpfiles or logrotate.

When the versions of both packages name the same system, as `1.5.0-1.el9` and `1.5.0-1~noble` do, needing a glibc or libstdc++ that this system has is a note. rsStepBack knows Ubuntu 18.04 to 24.04 and 26.04, Debian 10 to 13 and Enterprise Linux 7 to 10.

rsStepBack only reads the scripts, line by line, and looks for commands such as `useradd` or `systemctl enable`. It never runs one and never installs a package. It does not follow variables or functions, so a script that does the same in another way can look like a loss, and one that has the command but never gets there passes. A script that the program itself writes or a service that it installs when it first runs is invisible.

A `.deb` is only compared with a `.deb` in this way, and an `.rpm` with an `.rpm`.

We tried this on 2199 steps between releases of packages, from 151 repositories of vendors and 68 projects on GitHub, in six groups. Our limit was that at most 1 in 10 failing steps is a false alarm. The first five groups broke it:

| Group | Steps | Failed | False alarms among them |
| --- | ---: | ---: | ---: |
| A | 452 | 4 | 1 |
| B | 255 | 5 | 4 |
| C | 346 | 6 | 2 |
| D | 309 | 17 | 8 |
| E | 593 | 18 | 16 |
| F | 244 | 2 | 0 |

After A to D the rules changed. After E we changed no rule any more: the two results behind its 16 false alarms, another number of a library and Windows programs inside a package, are only warnings now. F was tried once with that. Two failed steps are few, so F says little about how often a failure is right. rsStepBack also crashed on two steps of F, with packages that have no files and no version in their names. That is repaired. If you want these warnings to fail the run, use `--strict`.

Few real packages lost a service or a script, so we also took one thing out of real packages, such as the service, and looked at what rsStepBack says. Packages for other processors than x86_64 were not tried.

## What counts as lost

These end with exit code 1:

| Name | Meaning |
| --- | --- |
| `windows` | a program needs a newer Windows |
| `glibc`, `glibcxx`, `cxxabi` | a Linux program needs a newer system library. Up to glibc 2.17 from 2012 this is a warning, up to 2.5 a note. It is a note too when systems with the glibc that the last release needed have the newer libstdc++ as well |
| `arch` | a processor type is no longer included |
| `signature` | a signed file is unsigned, or lost its certificate |
| `signer` | a program is signed by someone else |
| `gone` | the main program, or a library that something in the new release still loads or refers to, is missing. So is a link that led to a program or library and now leads nowhere or to a folder |
| `library` | a program now needs a library that is neither in the release nor part of the system, or a part of Windows that version 7 does not have |
| `empty` | a file had content and has none now |
| `permission` | a program for Linux or macOS can no longer be started without `chmod` |
| `macos` | an application names a newer macOS in its `Info.plist`, or any other program in its header |
| `damaged` | a file that could be read no longer can, or a program or library is now something else, such as one for another system |
| `version` | the main program is still the old one under a new number, or its number fell |

Some losses are often none, and the files do not say which. These are listed as `WARNING` and do not fail the run:

- a missing program or library, unless the release is called like the program, `--main` names it, or a file of the new release still loads or refers to the library. Often it only has a new name, or nobody needs it any more. It is a warning too when a file for .NET refers to a library by a name such as `demo`, and the one for another system or processor is still there, and when a library for Windows lay in a folder where Windows does not look for it, as in many packages for Python,
- no program or library is left for Windows, Linux or macOS,
- a script that can no longer be started without `chmod`,
- a version number that did not rise, when the program is another one or when nothing says that this is the number of the release. It can be the one of a script language, or nobody changed it,
- a missing `System.*` or `Microsoft.Win32.*` library in an application for .NET, which may have it itself.

Read the warnings before you publish, or let them fail the run with `--strict`. In the action the input is `strict: true`. Up to version 0.4.7 they always did, and missing files that another file still names did up to 0.4.8. If a build of yours may never lose its program, give its name with `--main`, or use `--strict`: a release without any program passes otherwise when it is not called like the program.

A program that is a link is compared by the file the link leads to. A program is
judged together with the shipped libraries it loads at start. A
higher need in any other library is a note, and so are other missing files and
large size changes.

A missing library is also a note when a program next to it contains it now. That takes two in five of
the texts that only the library had before. In an AppImage any other program or library can be the one that contains it.

Inside an AppImage a missing program or library is only a warning when nothing in the new release loads it at start. It is
listed as `WARNING` and does not fail the run. Most of these are plugins that came with the libraries of others, and the
files do not say whether anyone used them. A library that something still loads is a warning too when it is on the list of
those the AppImage project asks to leave out, because every desktop has them. A program that the menu entry or `AppRun` starts, or that `--main` names, still
fails the run, and so does everything else in the table. [How often it is wrong](#how-often-it-is-wrong) has the numbers behind this.

An AppImage starts one program, and that one starts the others. When another one needs a newer
glibc or libstdc++ now, but no newer one than the first program did in the last release, it is a note.
A module of Python or an example under `share/doc` that is no longer marked as executable is a note there too, unless the
AppImage starts a link that leads to it.

When a release has several AppImages, a program or library that only another one of them brings counts as missing.

`GLIBCXX` and `CXXABI` are both versions of libstdc++. When one of them rises, but the last release already needed a
libstdc++ that has it, that is a note.

An Electron application lists its packages in an `.asar` archive. A missing `.node` file is a note when the
new list does not have its package any more and no code in the archive asks for it.

A newly needed library fails the run only when the system certainly does not
have it: on Windows a name such as `libusb-1.0.dll` and the Visual Studio
runtime, on macOS a path of Homebrew or MacPorts, or one next to the program
where no file is. A library for another processor does not count as being there. Any other one is a note. If the last release already made
people install the Visual Studio runtime, more files of the same runtime are
fine. When it was another program that needed it, there is a note. The same goes for a
library that only a plugin needs, and for the C runtime that Windows has since version 10.
When a program for Windows needs a part of Windows by a name that version 7 does not have, such as `api-ms-win-core-synch-l1-2-0.dll`, it no longer starts there. That is a loss, unless its header asks for Windows 8 or newer already or the last release needed such a part too. Seven of these names, such as `api-ms-win-core-file-l1-2-0.dll`, come to version 7 with the update that brings the C runtime. They belong to the note about that runtime, unless the program uses a function of Windows 8 from there, such as `WaitOnAddress`.

A missing library is only a note when a file of the old release loaded it at
start and no file of the new one does. That is what linking it statically or
dropping it on purpose looks like. The same goes for the runtime of a compiler that nothing loads,
a second copy of a library, Swift libraries that macOS has itself, helpers of
a framework that was updated, and a numbered library in an AppImage, such as `libshape.so.3`,
that no other file in there loads or names. If something still loads it, the finding
says which file. The system may have its own copy, and rsStepBack cannot know that.
For .NET files the list of assemblies and native libraries they refer to counts
in the same way. A library from a package is a note when the old `.deps.json` lists it and no
new one does. Then .NET has it itself, or the application does not need it any more.

More than five programs or libraries missing from the same folder are one finding.

A program with a new name is compared with the old one, and the name is a note.
rsStepBack pairs the two when each is the only program of its release, or when
at least nine in ten of the texts that no other program there has are in
both files. The second way also finds plugins with a new name. A script that starts
the program by its old name still breaks.

When three or more programs or libraries of one folder got the same letters in front of their names, or lost them, each of them is a note too, as `tool-send.exe`, `tool-list.exe` and `tool-copy.exe`
for `send.exe`, `list.exe` and `copy.exe`. A library that something still loads by its old name stays a loss, and one whose old name another file still has inside is a warning. If you forgot one of the folder, that one is reported.

Some libraries for Windows and macOS have the version in their names, as `demo13.dll` and `demo14.dll`. The new one takes the place of the old one, and the name is a note, when neither release has a third
file of this kind in the folder and nothing in the new release loads or names the old one. A Python module that was a `.dll` and is a `.pyd` now is a note too.

A numbered library of MinGW next to a program, such as `libhistory8.dll`, is a note when nothing in either release loads or names it. rsStepBack looks for the
name in every file, but it cannot see into a packed one, such as a `.zip` in the release. None of these rules for names is used inside an AppImage.

An empty `__init__.py` or `__init__.pyi` is a note, because these files often are.

A missing test program is a note. That means a file in a folder called `test` or `tests`, or a name
such as `test-parser` or `parser_test`. A helper that lay next to a macOS
framework is a note when the framework now brings more programs than before and both name
the same makers in their `Info.plist`.

A Windows program for x86 can take the place of one for x64,
because every Windows for x64 starts it.

When the name of the new release names one system, as in `tool-1.5-win32-x64.zip`, a program for
another system in the last release was a left-over, and it is a note when it is gone. An AppImage
is always for Linux. On Linux the same goes for
a program for the other kind of processor. Both releases need a program for the named one.

An Intel program for macOS that loses a signature without a certificate is also
a note, because only Apple's own processors insist on one.

Exit code 0 means nothing was lost in the checks that ran, apart from warnings. Code 2 means the
comparison did not finish. What rsStepBack finds but cannot check is listed as
`NOT CHECKED`. That includes a broken file that is new in this release, and a last
release without any program or library.

Every file of the new release is unpacked once, so a data file that cannot be unpacked
or has a wrong checksum counts as `damaged` too.

## The version check

It catches a release that was renamed but contains the old build. When the
release has several programs, the one called like the release is checked, such as
`tool.exe` in `tool-1.5-windows.zip`. Use `--main tool` to name another one.

A Windows program has a version field and a macOS application has an
`Info.plist` in XML form; there the number must rise. It is a loss when the number was the one of the last release and the program is the same or its number fell, or when `--main` names the program. Otherwise it is a warning. A number that stays the same
and never matched the one of the release is ignored, and one that never matched and falls is a note,
because some setup programs have the number of the tool that made them. When a Windows program has no version field any more, that is a warning.
A version of only zeros in an `Info.plist` counts as none. Other programs are
searched for the number as text. The numbers to look for come from the names, such as
`tool-1.4.0.zip`, `tool-1_4_0.zip` or a single folder `tool-1.4.0` inside, or from `--old-version` and `--new-version`. If the old
number is still in its old place and the new one is nowhere, that is a loss. For 1.9.7.0 it also looks for 1.9.7.
An Electron application for Linux is listed as `NOT CHECKED`, because its number
is in another file. A number in the path of a library such as `some-lib-1.4.0/src`,
in the module list of a Go program, behind `.so.` or behind the name of a licence does not count.

We tried this on 193 steps between real releases. It confirmed 161 and said
`NOT CHECKED` for 32, with no false loss. When the same old build was
compared under the new number, it reported 158 of 193 and said `NOT CHECKED`
for the other 35. Numbers with a single dot, such as 4.8, are too short to search for.

On packages of registries it can check less. 556 steps of the second test below have a
program. 0.3.6 confirmed 306 of them, failed 2 rightly, and said `NOT CHECKED` for 248. The
same old build under the new number was reported in 296 and `NOT CHECKED` in 260. A release
without a program has no version check.

An AppImage often has its version in its menu entry as `X-AppImage-Version`. That
number is compared when the last release had the right one there.

## Programs with files inside

The files inside an AppImage are compared like those of a folder. An AppImage
brings most of its libraries but uses the glibc of the system, so a newer build
image shows here first.

PyInstaller packs Python and its modules behind a program. rsStepBack reads the
programs and libraries in there and adds what they need from the system to the
needs of the program: glibc on Linux, functions on Windows, and on macOS the
version that the Python library and the libraries it loads were built for. It
does not notice a module that is no longer in there, so such a program is still
listed as `NOT CHECKED`. When a file inside is broken or all of them are cut off, the program is
`damaged`.

## Who signed it

For Windows files rsStepBack compares the organisation in the certificate, or
the name when there is no organisation. Case and punctuation do not count, so a
renewed certificate for the same company passes. So does one with a new name when the
certificates have the same number from the company register in them. For macOS it compares the team
number and the kind of certificate, so a release signed with a development
certificate is noticed. A changed signer of a library is a note, because shipped
libraries often come from others.

We compared the names it reads with `osslsigncode` and `openssl` on 53 signed
files with 31 different names, and all agreed.

## Intended changes

Write them in a UTF-8 file and pass it with `--accept`:

    # we dropped Windows 8 in 1.5
    windows 10.0
    gone old-plugin.dll
    signer New Company Ltd
    system Linux
    macos 13.0
    library vcruntime140.dll

`windows 10.0` accepts a rise up to 10.0 and no further. A line that matches
nothing is reported, so the file does not fill up with old entries. `gone tools/`
stands for everything in that folder and `gone ucrt` for all files of the Windows
C runtime.

Every name in the tables above can start a line. After `windows`, `glibc`, `glibcxx`,
`cxxabi` and `macos` comes the highest version you accept, after `arch` the lost
processor type, after `system` the lost system, after `signer` the new name, after `promise` the line of the promise and, if you like, one file or package, and after the
others the file or library. For a `.deb` or `.rpm` write `service tool.service`, `config etc/tool.conf`, `depends libc6` with the name of the old package or library,
`script makes a link` with the words in brackets, `system-file` with the path, `name` with the new name, and `version (package)` or `signature (package)`. `version AppImage` stands for the number in the menu entry.

## Was it on purpose?

rsStepBack cannot know that, but the project often wrote it down. Give it the
release notes, or the subjects of the commits, and a loss they mention is shown
with that line. The result stays the same.

    git log --format=%s v1.4..v1.5 > changes.txt
    rsstepback tool-1.4.zip tool-1.5.zip --changes changes.txt

    WARNING  gone  bin/decompiler
        old  program
        new  not in the new release
        said Remove decompiler (#2769)

In the action the file is the input `changes`. For 102 losses in real releases
the commits and change logs had a line for 11. We read 30 of the steps
ourselves. In one the change log announced the loss, in 7 a commit showed that it was meant,
and in 2 a later release repaired it. In 10 the loss came with a new compiler,
runtime or build image, without a word about it. For the last 10 we found nothing.

## Windows versions

Without help, rsStepBack compares the version in the header of a Windows
program and lists newly used Windows functions as not checked. A rise up to Windows Vista
is not reported. With
`--windows-table` it can also say which Windows version a function needs. The
table is a text file with a function, a library and a version per line,
separated by tabs:

    WaitOnAddress	api-ms-win-core-synch-l1-2-0.dll	6.2

No table is included at the moment.

## JSON

`--json result.json` writes the result to a file as well. It replaces an earlier
result, and no other file with content. It does not write through a link that leads nowhere:

    {
      "format": 1,
      "rsstepback": "3.1.0",
      "result": "lost",
      "old": "tool-1.4.zip",
      "new": "tool-1.5.zip",
      "count": {"lost": 1, "warning": 0, "accepted": 0, "note": 1, "not checked": 1},
      "findings": [
        {"level": "lost", "check": "gone", "files": ["bin/helper"], "old": "program", "new": "not in the new release"},
        {"level": "note", "check": "size", "files": ["(release)"], "old": "31.9 kB", "new": "16.0 kB, 0.50 times the old size"},
        {"level": "not checked", "check": "version", "files": ["bin/tool"], "old": "", "new": "no version field inside, and 1.5 is too short to search for"}
      ]
    }

`result` is `lost`, `warning`, `nothing lost` or `not finished`. The last one comes with an
`error` and has no `count` and no `findings`. It is `warning` when there are warnings and no loss. `level` is one of the five names
in `count`. A finding has a field `mentioned` when `--changes` had a line for
it, and a field `package` with `--packages`. For `promise` the field `old` holds the promised system. When there was no old release, `old` at the top is empty. With `--packages` there is also `packages` with the numbers `compared`, `missing` and `added`. `format` goes up when a field changes its meaning or disappears.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## How often it is wrong

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/measured-light.webp"><img align="right" width="110" src="docs/images/art/measured-dark.webp" alt=""></picture>

That depends on the kind of release. Twelve times we took steps between releases by lot, and wrote down before that at most 1 in 20 results may be wrong and at most 1 in 10 failing steps a false alarm. The last four times we also wanted at least 19 in 20 of the steps with a real loss to fail.

The limit of 1 in 10 was broken every time. The last set has old and small programs from the archive of Google Code. 3 of its 10 failing steps were false alarms:

| | Last trial, before 0.4.9 | Limit |
| --- | ---: | ---: |
| Steps, projects | 179, 58 | |
| Steps that failed | 10 | |
| False alarms among them | 3 (30%) | at most 10% |
| Steps with a real loss that failed | 7 of 11 (64%) | at least 95% |
| Wrong results | 1 of 39 (2.6%) | at most 5% |

After that we wrote no more rules. Every check that had given false alarms became a warning, as we had decided before the trial: missing files and a system without programs, and scripts without the mark for starting, which gave seven false alarms in releases without any program. Two parts of `gone` stay losses, because neither was wrong in
the last three trials: the main program, and a library that something still loads or refers to. On the same steps 5 fail with 0.4.9. All 5 have a real loss, and 5 of the other 6 are warnings. That is no blind number, because the change came from these steps. There is no blind number for these checks since 0.4.9.

A run that passes says less than before. Read the warnings, or use `--strict`, where each of them fails the run.

These are the three sets before it:

| | 0.4.7 | trial for 0.4.8 | second trial |
| --- | ---: | ---: | ---: |
| Releases | many old and small programs | newer programs, mostly for Windows, on GitHub | the same kind, other projects |
| Projects | 70 | 348 | 330 |
| Steps | 222 | 578 | 570 |
| Steps that failed | 34 | 24 | 7 |
| False alarms among them | 11 (32%) | 6 (25%) | 1 (14%) |
| Steps with a real loss that failed | 23 of 28 (82%) | 17 of 30 (57%) | 6 of 6 |
| Wrong results | 4 of 64 (6%) | 3 of 59 (5.1%) | 0 of 30 |

After each set the rules changed, so each column is another version. 7 failing steps are too few to say that the share of false alarms is below 1 in 10, or that no real loss passes. The projects of the last two sets make other mistakes than those of the first one. Expect more false alarms with old and small programs.

What the first trial showed: 14 programs needed a part of Windows that version 7 does not have, all of them rightly, and 12 of these steps passed with a note. That is a loss now. Four of its false alarms were missing programs with a new name or a second copy. These are warnings now. On its steps 30 fail with these rules, 1 of them a false alarm, but the rules came from there.
The false alarm of the second trial was a library with a new name, whose old name was only in the change log. Files like that no longer count.

The nine sets before those:

| | 0.3.0 | 0.3.5 | 0.3.6 | 0.3.7 | before 0.4.0 | 0.4.0 | 0.4.5 | 0.4.6 | 0.4.7 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Releases | programs to download | mostly packages of registries | macOS applications, AppImages, Linux archives, Windows programs | the same kinds, twice as many AppImages | AppImages only | AppImages only | programs to download, many old and small | the same kind, other projects | the same kind, other projects |
| Projects | 330 | 222 | 216 | 195 | 60 | 69 | 103 | 99 | 70 |
| Steps | 1516 | 771 | 621 | 567 | 175 | 224 | 345 | 344 | 222 |
| Steps that failed | 126 | 39 | 92 | 102 | 43 | 26 | 61 | 52 | 34 |
| False alarms among them | 25 (20%) | 18 (46%) | 21 (23%) | 18 (18%) | 12 (28%) | 7 (27%) | 22 (36%) | 17 (33%) | 11 (32%) |
| Wrong results | 15 of 214 (7%) | 35 of 154 (23%) | 1 of 216 (0.5%) | 0 of 194 | 4 of 108 (4%) | 1 of 78 (1%) | 0 of 128 | 0 of 95 | 4 of 64 (6%) |

A false alarm is a step in which nobody loses anything, for example because a program only
got a new name or macOS now brings the library itself. A wrong result says
something that is not so.

The second set came from npm, NuGet, Open VSX, PyPI, GitLab and one vendor. 27 of its wrong
results were libraries that newer versions of .NET have themselves. Seven times
rsStepBack took the version of a library or a licence for the one of the program.
Most of the other false alarms were clean-ups: programs for
another system that had been left in a package, and libraries the application
no longer needed.

Version 0.3.6 got rules for these. On the same steps 21 fail then, four of them false alarms, and no
result is wrong.

The third set came from vendors with a server of their own. macOS applications did best, with 3 false alarms
in 49 failing steps, and AppImages worst, with 10 in 21. Most of the false alarms were
libraries that the application no longer needs. Version 0.3.7 has rules for 11 of the 21. On the
same steps 81 fail, 10 of them false alarms. The rules were made on these steps, so
expect more elsewhere.

The fourth set has the same kinds with other projects. AppImages were the weakest again: 12 of 24 failing
steps were false alarms and 5 more we could not decide. Of the 78 other failing steps 6 were false alarms. Version 0.3.8 has a rule for 4 of the 18.

Most of what is left are libraries that nothing loads at start and the application no longer needs.
We tried to make all of these notes. That removes 12 of the 18 false alarms. But when we took 43 such libraries out of 18 releases, one at a time,
while a program there still named them, not one was reported any more. So they stayed losses outside of AppImages up to 0.4.8. They are warnings now, and you can accept them with `--accept`.

The fifth set asked only about AppImages. In 11 of its 43 failing steps the only loss was a missing program or library
that nothing loads at start, and in 10 of these nobody loses anything. The 11th is a real loss: a drawing program without its plugin for
map files. Such files are warnings since 0.4.0. Then 32 of the 43 steps still fail, 2 of them false alarms, and 30 of the 31 steps
with a real loss are among them.

Those 4 wrong results came from two AppImages in formats that rsStepBack cannot read. It compared the small program in front
with the application of the next release. Since 0.4.0 both are `NOT CHECKED`, so 31 of the steps fail now. These numbers come
from the steps that led to the change.

The sixth set asked whether the warnings are right on other AppImages. 20 of its 224 steps have a real loss, and 19 of
them fail, just enough for the limit of 19 in 20 that we had set. The 20th only warns: its own OpenSSL is gone, and the plugin
that opens it later is still there. Of the 9 other steps that only warn, none has a real loss. But 7 of the 26 failing steps were false alarms, which breaks
the limit of 1 in 10. None of the 7 came from a missing file that nothing loads. In 4 a second program needed as much from the system
as the first one always had, in 2 a library was gone that every desktop has, and in 1 rsStepBack took the number of a library for the version.

Version 0.4.1 has rules for all 7. On the same steps 19 fail then, all of them with a real loss. The rules were made on these
steps, so expect less elsewhere.

A seventh test asked whether a missing library with a number, such as `libssl.so.3`, should fail the run when something in the new
AppImage still has its name. That would have caught the 20th loss of the sixth set. We looked for steps in which such a library is gone and found
26, between AppImages of 120 to 250 MB. With the rule the same 11 steps fail as without it, so it is not in. 10 of the 11 have a
real loss. One of these depends on a library that its program may be able to do without. The false alarm was a rise of `CXXABI` that
the last release needed already under another name. None of the 6 steps that only warn has a real loss. 1 of the 79 results was wrong: the release
was called 1.9.7.0 and its program 1.9.7. Version 0.4.2 has repairs for both.

The set of 0.4.5 gave the same findings as 0.4.4 on it. It has zip, tar.gz, tar.xz and AppImage files of projects on SourceForge, most of
them for Windows and many from small projects. More than a third of the failing steps were false alarms, the worst number for programs to download until then. In 10 of the 22 a library or program only has a new name,
often because the version is part of it. In 7 nothing in the new release uses the missing files any more, in 4 the program has a number of its own that never followed the
release, and in 1 scripts are no longer marked as executable that nobody starts. 38 steps have a real loss, and one we could not decide.

Version 0.4.6 has rules for some of these. When that set was compared again, two more of its files arrived and 63 steps failed. 50 of them fail with the rules, and 9 of these are false alarms instead of 22. All 40 steps with a
real loss still fail.

The set of 0.4.6 is of the same kind, with projects that the rules had not seen. **The limit of 1 in 10 is still broken by far: 17 of the 52 failing steps are false alarms.** With 0.4.5 it
was 22 of 57 on the same steps. 33 steps have a real loss and all of them fail. Two we could not decide. In 5 of the 17 a program or library has a new name that no rule
pairs, in 5 another file does its work now, in 6 nothing uses the missing files any more, and in 1 a script for installing the package is empty now.

The set of 0.4.7 also asked how many real losses pass. **It broke all three limits that we had written down before the first comparison:**

| | Result | Limit |
| --- | ---: | ---: |
| Steps with a real loss that fail | 23 of 28 (82%) | at least 95% |
| Wrong results | 4 of 64 (6%) | at most 5% |
| False alarms among the failing steps | 11 of 34 (32%) | at most 10% |

The other five steps with a real loss:

- In two, a kit for developers no longer has the static libraries for debugging. Static libraries are data files for rsStepBack, so that is a note.
- One program for Linux needs GTK 3 instead of GTK 2, which is a note as well.
- One Windows program needs libraries that Windows 7 does not have. That was `NOT CHECKED`. Since version 0.4.8 it is a loss.
- One Windows program needs the C runtime of Windows 10 now, and rsStepBack said nothing. Now that is a note.

All 4 wrong results came from one step. That release had programs for two processors, and rsStepBack followed a link to the library for the other one. This is repaired. On the same steps 33 fail now,
10 of them false alarms, with no wrong result. That is no blind test any more, because the repairs came from these steps, so both tables have the numbers from before. 5 of the 11 false alarms are one project whose program carries the version number of its script language. We could not decide two more steps that pass.
Four other steps that pass have Java programs for a newer Java. rsStepBack does not look at that.

Version 0.4.7 has the rule for whole folders. It turns one of the 17 into a note, so on these steps it would be 16 of 51. On 287 more steps between releases of 93 other projects it changed nothing, neither for the better nor for the worse.
We looked for a safe way to 1 in 10 and found none. In at least 12 of the 73 steps with a real loss in this set and the one before, that loss looks the same in the files as the ones that nobody misses. If a file is gone on purpose, say so with `--accept`.

There was one more rule at first. It made a missing library a note when a list of plugins had its name before and has it no longer. The set of 0.4.6 showed what is wrong with that: a program for pictures had lost all its loaders, and the
tool that writes the list had written an empty one. The next release brought them back. So that rule is not in, and the numbers here are without it.

After the first test 0.3.1 and 0.3.2 got rules for its false alarms in the same way.

We tried the rule for new names on a project that had renamed 35 programs at once.
It paired 27 of them on Linux, 34 on Windows and 2 on macOS, all correctly, and
the rest were reported as missing. In releases of 8 more projects we took a program out
and put another one of the same project in its place, 220 times. 206 were
reported as missing. Of the other 14, 8 were test programs, 4 were the only
program left in both releases, and 2 differed from the new one in a number at
the end of the name. The limit of nine in ten was chosen on these releases, so
expect less elsewhere.

An earlier test looked better: 752 steps that we had not used while writing
the rules. 35 of them failed. We repeated the 105 results behind those with other
tools. One was wrong: a tar.gz file stored its programs with holes, which
rsStepBack could not read then and can now. We do not know which of the other
losses the projects wanted.

`library` and the `macos` check of programs came after those 752 steps. We ran
them on 844 steps of 58 projects, mostly packages for Windows and macOS.
`library` failed two of them and `macos` nine, and pefile and llvm-objdump
agreed with all eleven.

Looking inside programs came last. We ran the finished rules on 156 steps between
AppImages of 46 projects and on 366 steps between PyInstaller programs of 14
projects. Some of these releases had also helped to write the rules. 54 steps failed with 172
results, and `unsquashfs`, `readelf`, `llvm-objdump` and the archive reader of
PyInstaller agreed with all of them. In 16 of the 156 AppImage steps the new one
needs a newer glibc or libstdc++. In 26 a program or library inside is gone,
which is often a clean-up.

## What it misses

We damaged 264 real releases in known ways with other tools and asked rsStepBack.

| Damage | Tried | Failed the run | Shown only | Nothing said |
| --- | ---: | ---: | ---: | ---: |
| newer Windows in the header | 106 | 106 | | |
| newer glibc in a program | 39 | 37 | | 2 |
| other processor | 113 | 113 | | |
| signature removed or cut off, Windows | 82 | 82 | | |
| signature removed, macOS | 49 | 45 | 1 | 3 |
| program signed by someone else | 29 | 29 | | |
| program missing, empty or cut in half | 657 | 654 | 3 | |
| library missing | 97 | 92 | 1 | |
| data file emptied | 197 | 196 | 1 | |
| data file missing | 197 | | 197 | |
| old build under a new number | 184 | 145 | 39 | |
| newly used Windows function | 105 | | 105 | |

These numbers are from before 0.4.8 and fit `--strict`. Since then a missing library, program or number can be a warning. We repeated that part with 81 releases: of 90 libraries taken out, one at a time, 61 failed the run, 21 were a warning and 8 a note. With `--strict` 82 failed. Of the missing programs only the main one fails the run now.

In 4 more cases the library was the only file, and the comparison stopped with
code 2. The two silent glibc cases changed a weak need, which does not stop a program.
The three silent macOS cases removed a signature from the Intel part only.

Real losses are the better test. We searched the commit messages of 686 public
projects and the web for releases that lost something, and kept those where the
release before and the release with the loss can both be downloaded as zip or
tar.gz. That left 26 losses in 23 projects. Issue pages could not be read, so
most of them come from the commit that repaired the loss.

| Reported loss | Cases | Failed the run | Shown only | Nothing said |
| --- | ---: | ---: | ---: | ---: |
| needs a newer glibc or libstdc++ | 12 | 12 | | |
| needs a newer Windows | 6 | 1 | 5 | |
| needs a newer macOS | 2 | 2 | | |
| program cannot be started without `chmod` | 2 | 2 | | |
| library not shipped | 1 | 1 | | |
| documentation missing | 1 | | 1 | |
| still says the old version | 1 | | | 1 |
| crashes on an older Windows, with no trace in the file | 1 | | | 1 |

Four of the 18 fail the run because of rules we added after seeing them, so
expect less elsewhere. The five for Windows are new functions, listed as
`NOT CHECKED` because no table is included.

A second program, written with other libraries, looked at 1306 steps between
real releases. Everything it found lost inside the files was also in the output
of rsStepBack, or did not matter because the program already needed as much.

Neither test covers what rsStepBack does not look for: processor instructions
such as AVX2, functions looked up while running, features left out of a build, and
newly used Windows functions, which are listed as `NOT CHECKED` without a table.

`NOT CHECKED` is common. In the 1516 steps mentioned above the version was
not checked in 244, and 220 listed new Windows functions.

## Limits

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/limits-light.webp"><img align="right" width="110" src="docs/images/art/limits-dark.webp" alt=""></picture>

- A program that was replaced by a different one with the same job counts as missing. So
  does one that changed too much along with its name, and a library that nothing
  loads or mentions but that nobody needs any more. Accept these in the file for `--accept`.
- It reads files and never runs them, so it cannot promise that a program starts.
- Functions looked up while running and files downloaded later are invisible.
- So is a library that a Windows program loads only when it needs it (delay load). When such a library is missing, that can be a note.
- It does not notice that a program needs a newer .NET or a newer Java.
- Static libraries and Java archives are data files. A missing one is only a note.
- AppImages of the first kind, with an ISO image inside, those with a DwarFS image and those with LZ4, LZO
  or LZMA1 compression are listed as `NOT CHECKED`.
- A forgotten plugin does not fail the run, only `--strict` does that. In an AppImage neither does a library that a program opens later, such as OpenSSL. Read the warnings before you publish.
- A signature is reported as present or absent. It is not verified.
- Input is a folder, a zip file, a tar file, plain or packed with gzip, xz, zstd or bzip2, a `.deb` or `.rpm` package, an AppImage or a single
  program. Unpack `.7z` and other installers first.
- A `.deb` or `.rpm` packed with lzma, as some before 2012, cannot be read, and the comparison stops with code 2.
- When a tar archive ends between two files because writing it was stopped, it looks complete. The files that never came are missing then,
  and missing data files are only notes.
- A tar.xz file that was packed with a filter such as `xz --x86` cannot be read, and the comparison stops with code 2.
- A packed tar file, `.deb` or `.rpm` is unpacked in memory and may hold up to 2 GB. In a zip file each
  file may have up to 2 GB, and so may each file in a folder. A larger one is `NOT CHECKED`. An archive or
  program itself may have 4 GB.
- The files for `--accept`, `--changes` and `--windows-table` may have 64 MB each.
- Hard links count with their full size. All files of a tar archive may have 16 GB
  together, and so may the files inside all AppImages of a release.
- A tar archive or AppImage may hold a million files, and a name in it 4096 bytes.
- The files behind a PyInstaller program are read up to 1 GB. Above that they are listed as
  `NOT CHECKED`.
- Files in a zip file that are encrypted, or packed with something other than deflate, are not checked.
- An archive or installer inside the release is one data file for rsStepBack.
- A program on its own has no checksum. A changed byte in it is only noticed
  where the file no longer makes sense.
- Whether a program can be started without `chmod` is only known on Linux and macOS, or from an archive.
- Whether a program runs with the rights of its owner (setuid) is only compared between two `.deb` or two `.rpm` packages, not in a
  folder, a zip file or a plain tar file.
- A promise can name Linux systems, Windows and macOS. There is no line for Android, iOS, a BSD or Solaris.

## Licence

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/license-light.webp"><img align="right" width="110" src="docs/images/art/license-dark.webp" alt=""></picture>

GPL-3.0-or-later. Copies must keep the [NOTICE](NOTICE) file.
