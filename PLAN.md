# rsStepBack plan

Your new release against your last one: what did it silently lose?

Written 25 December 2026, before any product code. The numbers come from a
throwaway C++ prototype that is not in this repository.

## The gap

Tests run on the build machine. They cannot see that a compiler, runner image
or engine update made the program need a newer Windows or glibc. rsStepBack
compares the files of the last release with the files about to ship and exits
with code 1 when something was lost.

The closest maintained tool we found is abicheck (Apache-2.0, Python). It compares
library ABIs and already notices a raised PE, macOS or glibc requirement. From
its source and documentation:

- its folder search skips Linux executables, so the main program is not compared
- a raised operating system floor does not fail the run by default
- we found no mapping from a newly imported Windows function to the Windows
  version that has it
- we found no check for a lost signature

We read abicheck but have not run it. rpminspect covers more of our checks but
works on RPM builds. If abicheck starts comparing whole applications, this
project should be reconsidered.

## Prototype results

475 consecutive release pairs from 28 open source projects, 52 packages, Windows, Linux
and macOS.

| Result | Release pairs |
| --- | ---: |
| Nothing to report | 362 |
| Raised system requirement, lost signature or version going backwards | 25 |
| Program or library file gone by name | 38 |
| Total size changed by more than 25% up or 20% down | 21 |

Rows overlap. Four projects were added, or sampled further back, because we expected
a loss there, so 25 in 475 is not a general rate. Of the 25, 24 were repeated with
pefile or readelf and agreed. The macOS one was not repeated. This confirms what is in the files. Nobody started the
programs on an old system, and we do not know which changes were intended.

Twelve of the 25 raise the Windows requirement. Ten of those keep the same version in the
PE header, so a header check alone misses them; only the imported functions show it.

False alarms the prototype hit, and the rule each one gave us:

- Weak glibc references raise the listed version but do not stop the program.
  Read the weak flag.
- An optional plugin needing a newer system is different from the program needing it. Follow
  what the program links to at start and report plugins separately.
- All 22 "version not increased" results were bundled helper programs that keep
  their own version. Check only the program the user names.
- `librt.so.1`, `libdl.so.2` and `libm.so.6` belong to glibc. Four of the five
  "new dependency" results were these.
- File removals are often clean-up. Group them and let the project accept them.

## First version (0.1, by 10 January)

    rsstepback old.zip new.zip
    rsstepback old-folder new-folder --main app.exe

Input: folders and zip files. C++20 and CMake, no Python.

Fails the run:

- higher Windows requirement, from the PE header of programs and from imports
- higher GLIBC, GLIBCXX or CXXABI requirement, ignoring weak references
- processor architecture dropped
- signature present before and absent now
- program or library file gone
- version of the `--main` program unchanged or lower

Shown without failing: other missing files, size jumps, plugins with a higher
requirement, a higher declared macOS minimum.

Every finding prints the file, the old value, the new value and the function or
symbol behind it. A file that cannot be read is listed as "not checked", and
the result is then never "passed". Exit codes: 0 nothing lost, 1 something lost, 2 could
not finish the comparison.

An intended change is accepted in a small text file kept with the project, for
example `windows 10.0` or `gone old-plugin.dll`.

The Windows function table will be generated from the published sdk-api
documentation (CC BY 4.0) with attribution. Its licence compatibility must be confirmed
before the table is committed. An undocumented function is reported as unknown.

## What it will not claim

- It does not run the program, so it cannot promise that it starts.
- It does not see functions looked up at run time or files downloaded later.
- It says a signature is present or absent, not that it is valid.
- Processor instruction requirements such as AVX2 are left out.

## Schedule

| Until | Work |
| --- | --- |
| 28 December | Research, prototype and this plan |
| 3 January | File readers with damaged-file tests, folder and zip input |
| 10 January | 0.1 with all checks above, accept file, GitHub Action |
| 20 January | Signer comparison, tar.gz input, JSON output (done, 0.2), field test on new projects |
| 23 January | Audit and bug fixes only, final release ready |
| 25 January | Deadline |

Tests run locally first. Actions gets one short Linux job per push; Windows and macOS
run by hand before a release.

Stop rule: if more than 1 in 20 failing results in the field test turn out to
be wrong about the files, the check responsible moves to "shown without failing".

## Decisions

25 December 2026, while building the readers:

- Zip files are read in memory and never unpacked to disk, so names inside an
  archive cannot write anywhere.
- Deflate and the PE, ELF and Mach-O readers are our own code. There is no
  third-party code in the repository.
- The Windows table stays out until its licence is confirmed. The program reads
  one from outside and calls new functions "not checked" without it.
- A signature that turns ad hoc on macOS counts as lost.
- A program or library that was readable and now is not counts as lost. If the
  old copy was already unreadable it is "not checked".
- When a release ships its own libstdc++, a newer version of it is not a loss.
- A single top folder such as tool-1.4/ is ignored when the two releases name it
  differently or only one of them has it.
- The version check fails on "unchanged" only for the main program.
- The action builds from source instead of downloading a program. It then works
  for any commit and needs no second release step.
- Packages are made by a workflow that is started by hand, before a release. A package is added to a release only after it was
  tested and started from its zip file.
- The Linux program is linked statically, so it does not have the problem it
  looks for.
- Linux programs have no standard place for a version. Most contain it as text,
  so we look for the number the release name promises. The text in front of it
  must match too, because libraries inside a program have versions of their own.
- Our own packages are compared with the last release before they are published.

25 December 2026, for 0.2:

- A tar.gz file is unpacked in memory, up to 2 GB, because it has no list of its
  files.
- A tar archive without its closing zeros is accepted. The gzip checksum already
  shows that nothing was cut off.
- A changed signer fails the run for programs and is a note for libraries. The
  name in the certificate decides, not the certificate, because those are renewed
  every few years.
- One certificate issuer writes "Open Source Developer" as the organisation of
  every single developer. There the personal name is compared.
- A signature that points outside the file is reported as a lost signature. The
  program is still read, because it can still start.
- A missing library that nothing loads at start any more is a note. In the first
  153 pairs of the field test this cut the failing `gone` results from 89 to 17.
- .NET files that run on every processor have the type "any". They say x86 in the
  header, and the first field test reported two of them wrongly.
- The JSON file is also written when the comparison did not finish. Otherwise the
  file of an earlier run could pass for the new result.

25 December 2026, after the field test (see below):

- When the release has several programs, the one called like the release is the
  main program.
- A version field that stays the same and never matched the release is ignored.
  One project had 0.1.0.0 in every release.
- .NET files name the assemblies and native libraries they use. These lists
  count like the import table when a missing library is judged.
- All files for one system gone is one finding, `system`. The C runtime files of
  Windows are one finding, `gone ucrt`.
- A universal macOS program with an ad hoc signature in its arm64 part counts as
  ad hoc signed. Linkers sign only that part.
- An encrypted file or an unknown packing method is "not checked" and no loss.
- Files with holes in a tar archive are read. One project packed its programs
  that way.

## Field test, 25 December 2026

Projects of the prototype were left out. All releases came from GitHub.

| | First round | Second round |
| --- | ---: | ---: |
| Steps between releases | 574 | 752 |
| Steps that failed | 37 | 35 |
| Failing results | 76 | 105 |
| Results that were wrong about the files | 3 | 1 |

The first round ran with 0.2.0, for which 153 of its steps had already been
used, and led to the decisions above. The second round
used the rules made after it, with 26 new projects and older releases of the
others. Every failing result was repeated with pefile, osslsigncode, readelf,
llvm-objdump or the list of files in the archive. Both rounds stay below the stop rule of 1 in 20.

The three wrong results of the first round were a version such as 11.3b read as
none and two universal macOS programs called unsigned. The one of the second
round was the sparse file.

Not measured: losses that rsStepBack did not see, and whether a loss was
intended. In the second round 154 steps had no version check, mostly because the
release had several programs, and 102 listed Windows functions as not checked.

## What it misses, 25 December 2026

README.md has the table. The first run of the same damages, before the changes
below, missed 42 of 237 programs cut in half, all 196 emptied data files, 9 of 183
missing programs and 15 of 97 missing libraries. The reasons and what changed:

- Program headers were read, but not whether the file is long enough for them.
- A file that became empty was never looked at. None of 1306 real steps had one.
- A missing program was only a note when any other file had its name, such as a
  settings file or the copy for another processor. Now only a program or library
  for the same processor counts, and only if it is new at its place.
- Windows loads a library from the folder of the program. A copy in another
  folder no longer counts as shipped.
- Nothing looked at the permission to start a program. The new check found one
  real case in the 1306 steps. The project repaired it in its next release.
- `LSMinimumSystemVersion` is what the Finder enforces, so a rise fails the run.
  It did in 3 steps. The number inside a program file stayed a note until the
  known losses below.
- A library signed by someone else, a missing data file and a raised need in a
  library that nothing loads at start stay notes.

## Meant or not, 25 December 2026

A random sample of 30 of the 54 failing steps, judged from commits and change logs:
1 announced, 7 deliberate by commit, 2 repaired later, 10 side effects of a new toolchain or build image, 10
without evidence. Release pages were not read for all of them.

`--changes` came out of this. The tool shows a matching line and does not judge
it. File names only match in lines about removing, renaming, embedding or the
like. Without that rule 8 of 19 lines had nothing to do with the loss, with it
all 11 did. The rule was made on the same 102 losses, so expect less elsewhere.

## The action, 25 December 2026

`.github/workflows/action.yml` builds a small C++ program, publishes its earlier
version as a draft release and uses the action three times: nothing lost, two
losses with a change log, the same losses accepted. It passed at the first try
in 31 seconds and deletes the draft at the end. It is started by hand before a
release.

- The trial stays in this repository. The repository was private then, and since 31 December it is public, so any other one can use the action. Nobody has
  tried that yet, and README.md says so.
- The second use of the action in one job overwrote the JSON file of the first.
  Each use has its own files now.

## Known losses, 25 December 2026

README.md has the table: 26 losses in 23 projects, found in the commit messages
of 686 projects and with a few web searches. Issue pages were not readable from
here. Where a commit said what was lost but not since when, readelf, pefile or
the file list of the releases showed the step. More than 20 further reports were
left out: the step could not be found, the loss never reached a release, the
files did not show what the report said, or the packages are in a format we
cannot read.

The version before the changes below failed 14 of the 26, showed 9 and said
nothing about 3. Now it is 18, 6 and 2. What changed:

- `library`: a newly needed library was always a note. Some names are never part
  of the system, and then the program does not start.
- A program outside an application that declares a newer macOS fails the run.
  Both known losses of this kind did not start on the older system, and the nine
  rises in 844 steps look like a new build image, not like a decision.
- PyInstaller programs for Linux: the libraries inside are read for the glibc
  they need. Other packed programs are named as not checked instead of passing
  in silence.
- clang-14 becoming clang-15 is no missing program. For libraries the number
  still counts, because other files ask for it.

Tried and dropped: calling the version "not checked" when a program contains the
old and the new number in different places. It hit 15 of 507 good steps and
did not find the one known case.

Five of the six known Windows losses are new functions. A table would name them,
so its licence stays the largest open question.

## Inside AppImages and PyInstaller, 26 December 2026

We looked at 178 AppImages of 40 projects first: 143 are packed with gzip, 24 with zstd and
11 with xz. So xz and zstd needed readers of their own. The xz reader also opens
tar.xz files.

- The files of an AppImage become entries of the release. All checks then work on
  them without rules of their own. We listed ten real images with unsquashfs too, and every
  name, link, permission and checksum was the same.
- An AppImage or a program can be given without an archive around it, because many
  projects publish it that way.
- For PyInstaller only the needs of the files inside are compared. The bootloader
  for macOS declares 10.13 for every project. The Python library says which system
  the build image had, so its number counts, and the other modules are notes.
- PyInstaller programs with a signature for macOS passed without a word before,
  because the signature is longer than the 64 KB we searched.
- A library that can also be started, such as the one of Qt, is no program.
- A program or library that now belongs to another system is `damaged`. One
  project shipped modules for Windows inside its Linux AppImage. The way back
  is a note.
- An AppImage whose `X-AppImage-Version` never was the number of the release is
  searched for the number like other programs. One project had 23.11.4 there in every release.
- Python modules have the Python version in their name, and some have a name that
  changes with every build. They are paired without it.
- One AppImage dropped 90 programs at once. More than five from one folder are one
  finding now, and `gone tools/` accepts a folder.

The field test is in README.md. Not verified: nobody started any of the programs
on an older system.

## 0.3.0, 26 December 2026

Released with packages for the three systems. All tests passed on them at the first try,
and compared with 0.2.0 nothing was lost.

- Start the packages workflow from the tag, not from main. The comparison leaves
  out the release with the name of the tag it runs on. From main it would take
  the new and still empty release for the last one.
- Before a merge, run the comparison of ci.yml by hand too: a folder with one
  program against a folder with one text file. The tests in the repository
  missed a mistake there, and the workflow found it after the merge.

## A test on unused releases, 26 December 2026

This part was written before the first comparison. README.md says that the last
field test shared releases with the rules, so 0.3.0 gets a set that no rule has seen.

The set: 1516 steps between releases of 330 projects. They come from four public
lists of downloadable programs: command line tools for all systems, programs for Windows,
applications for macOS, and AppImages. We removed every project whose name occurs anywhere
in our earlier work, including the 686 whose commits we searched. Then a script
shuffled each list with a fixed seed and took the first projects that had at least two of
the newest releases for download, with files up to 120 MB. Per file it takes the newest five plain version numbers.

| List | Projects | Steps |
| --- | ---: | ---: |
| Command line tools | 60 | 556 |
| Windows | 160 | 580 |
| macOS | 80 | 277 |
| AppImage | 30 | 103 |

We do not name projects here. The list of all download addresses has the SHA-256
`8a6877c0111593aa2033e2e1d803ed8785c28b1ca00133cb4ba40982bb3dd64f`.

How it is measured:

- The program is the Linux package of 0.3.0. It gets the two files and the two
  version numbers from the tags, as in the action, and nothing else.
- A result is wrong when other tools read something else in the files.
- A failing step is a false alarm when the files are as we say, but everyone who
  could use the old release can use the new one in the same way. Examples are a
  program that only moved or has a new name. A newer system, a missing processor
  or a missing signature is never a false alarm, even if it was meant.
- A loss is missed when the second program, the one of the 1306 steps, sees it
  and our output does not.

Limits: at most 1 in 20 results wrong and at most 1 in 10 failing steps a false
alarm. The numbers of the first run go into README.md. Repairs come after it,
each one with a test that fails first, and do not change those numbers.

### Result of 0.3.0

126 of the 1516 steps failed, in 95 projects, with 214 results. 8 steps did not
finish. pefile, pyelftools, llvm-objdump, a Mach-O reader of our own in Python
and the file lists were the other tools.

| | Found | Limit |
| --- | ---: | ---: |
| Wrong results | 15 of 214 (7%) | 5% |
| Failing steps that are a false alarm | 25 of 126 (20%) | 10% |

Both limits are broken. One more step stayed undecided: a .NET library is gone
that another one still names. We found five losses that 0.3.0 did not report as
one, two of them in steps that passed.

Wrong were:

- 9 Swift libraries of macOS, "gone, but the program loads it". The program had
  changed to the copy of the system.
- 2 results that gave a program the library of another program in the release.
- 2 runtime libraries that had moved up to the program, where Windows finds them.
- 2 version numbers. A Go function is called `func1.2.6`, and an Electron program
  contains many numbers of other projects.

What changed after it. `tests/test_unused.cpp` has every case, 31 checks failed
before the repair, and each block also holds a real loss that must still fail:

- A Swift library is part of macOS from 10.14.4 on.
- A library next to another program belongs to that program, unless the folder
  is called lib. Windows also finds one next to the program that was started.
- Compiler runtimes that nothing loads, helpers of a framework that was itself
  updated, and one of two equal copies of a library are notes.
- On Windows a program for x86 replaces one for x64 or for every processor. A file
  that is named for a processor and was built for another one was a mistake.
- An application inside another one needs no older macOS than the outer one. An
  application that names no macOS in its Info.plist is judged by its main program,
  which was only a note before.
- Apple renamed its certificates for developers in 2019. The step from one of
  them to the certificate for everyone is a note.
- When the only program has a new name, it is compared with the old one.
- Python modules are paired without the whole Python part of their name, and in
  any folder. A PyInstaller program that is not one file loads the Python library next to it.
- Three files could not be read: programs packed with UPX, Windows programs of
  Godot with the game inside, and zip files with the block list of electron-builder.
- A library that macOS looks for by a search path and that is not in the release is a note.
  Before nothing was said.

With these changes 111 steps of the same set fail with 164 results. 16 false alarms
of the 25 are gone, one step fails that only had a note, and the 8 steps finish. That says nothing about other releases, because
the repairs were made on this set.

The other results of the 1516 steps are the same as before, apart from the reasons above.
The second program sees nothing more that is a loss. libFuzzer with the
sanitizers found nothing in the readers in 100 seconds each.

We also damaged 220 of these releases in the old ways, with 0.3.0 and with the
repaired rules. The first form of the framework rule hid 9 of 134 missing programs, so
now it asks for another build of the framework. After that the one step back
is two Swift libraries that are a note now.

False alarms that stayed in 0.3.1: a program or library that was replaced by one with another
name (5 steps), test programs, updater parts that moved into a framework, and
libraries that only their own project can judge.

## 0.3.1 and the nine false alarms that stayed, 26 December 2026

0.3.1 is out with packages for the three systems. The comparison with the last release
through `old-asset` took 0.3.0 on all three, although 0.3.1 was already the newest release.
The Windows program ran under Wine on 23 steps between real releases, 3 of them unpacked too, and wrote the same as the Linux
program each time. Names with letters outside ASCII and paths with backslashes work.
The Intel half of the macOS program starts under Rosetta on the runner and compares two releases. The packages
workflow does that each time now.

The list of the nine steps is not here, so the new rules come from the reasons noted above and from
other releases. `tests/test_unused.cpp` has them. 12 checks failed before.

- New names. Programs of one project share libraries and runtime, so two
  different ones can have 99% of their texts in common. Only the texts that no other program
  of the release has say which is which. We compared 16,244 pairs of different
  programs from 13 projects this way. With a limit of 9 in 10 none was taken for the other, with 8 in
  10 it was three pairs. Two versions of the same program often stay below it when the
  compiler or a library changed too, and then the old program is reported as before.
- Among 588,134 pairs of libraries the limit let four through. They were copies or other builds
  of the same library.
- A library with a new name only counts when nothing loads the old name and the
  release has a program.
- Test programs are found by their name. A lone `test` stays a loss, because shells have a program
  called so, and so does `speed-test`.
- Sparkle 2 moved its services into its framework and renamed them in 2.2. The rule asks for the
  same makers in both `Info.plist` files and for more programs in the framework than
  before. One real step of this kind failed with 8 results and passes now.

0.3.2 has these rules. All tests passed on the three systems and nothing was lost against 0.3.1. The Windows
program again wrote the same as the Linux program, this time on 22 of the steps.

Not solved: a replacement that is a different program, and libraries that nothing in the release mentions.
README.md says so under "Limits".

## Audit of 0.3.2, 26 December 2026

We read all code and every sentence of README.md, and damaged real packages: zip, tar.gz, tar.xz,
AppImages with three kinds of compression, a PyInstaller program and a macOS application.
Each file was cut at about 40 places, and about 180 times a bit or a piece in it was changed.
`tests/test_quiet.cpp` has what came out, and 22 of its checks failed before the repair.

Passed without a word in 0.3.2:

- a data file with a wrong checksum in a zip file or AppImage
- a program that became a link to nothing, or a link to a program with higher needs
- a PyInstaller program without the files behind it, or with broken ones. 35 of 43 cut copies passed
- a file that is new in the release and cannot be read
- a release without any program or library. It said "nothing lost", now it adds that nothing was compared

Reported wrongly: a program as gone when `tool -> tool-1.0` became a plain `tool`.

Kept it busy or could fill the memory, each with a small file made for it: empty deflate blocks (2 MB took
three minutes), many signature commands in a macOS program, one long name for a whole tar
archive, and folders or files of an AppImage that share one list.

On the command line a folder given as `--accept` was read as an empty file, an accept file with a UTF-8 mark was
refused, one in UTF-16 was not understood, and the second of two `--accept` won in silence.
The run summary of the action could get larger than GitHub accepts.

- `tests/action/local.sh` tries the action script without GitHub, with a stand-in for `gh`.
- The version check, the needs and the results on 42 of 43 real steps are the same as in 0.3.2. One release
  of Java files has the new line about nothing to compare.
- libFuzzer ran 3.1 million inputs through readers and comparison and found nothing.
- A changed byte in a program on its own stays unnoticed, and so does one in the parts of a PyInstaller
  program that have no checksum. README.md says the first.

## Audit of 0.3.3, 26 December 2026

We read all code again and gave the program packages made for this: with wrong counts, shared names and
contents, encrypted and broken links, more than 2 GB in one file, and every command and action input in README.md.
Every repair has a check in the tests that failed before, except the one for control characters.

Passed without a word in 0.3.3:

- a zip file whose list has more files than its end record says. The others were left out
- a data file or script that became a link to nothing. It is a note now, like a missing one
- a program that became a link to a folder

Reported wrongly or not at all:

- One encrypted or broken link in a zip file ended the whole comparison.
- `macos 13` in the accept file did not accept 13.0.
- A mistake on the command line in front of `--json`, or a missing release, left the JSON file of an earlier run in place.
- Control characters from U+0080 to U+009F in a file name reached the terminal.
- A plain tar file was refused with the words "not a tar file".

A tar.gz of 114 KB with hard links to one large file did not finish in two minutes, and one of 427 KB with a
long link target for all files needed 6 GB of memory. Names are limited to 256 MB per archive now, contents
that files share to 16 GB. Just below that limit the comparison takes about 25 seconds.

- The results on 14 steps between public packages for the three systems are the same as in 0.3.3.
- More than 25,000 changed copies of small zip, tar.gz and tar.xz files went through a build with the sanitizers, and
  nothing was found.
- Not done: the published packages were not unpacked again by hand. The packages workflow does that before each release.

## Audit of 0.3.4, 26 December 2026

This time the limits, the accept file and the JSON file. We made archives just below and above every limit,
and 1500 pairs of small zip files with odd names, accept files and change logs. `tests/test_limits.cpp` and
`tests/cli.cmake` have what came out. Every check for something that was repaired failed before.

`rsstepback old.zip --json new.zip` wrote the error message into `new.zip`. It probably
came with the repair in 0.3.4 that always writes the JSON file. We did not run 0.3.3 again.

Small files that cost too much, on a machine with two cores and 7 GB of memory. The first six are tar.gz files:

| File | 0.3.4 | 0.3.5 |
| --- | --- | --- |
| 26 KB, a list of a million holes and 3000 hard links | more than 6 GB of memory | 43 MB |
| 18 KB, one list of holes for all files | out of memory at 6 GB | 0.1 s |
| 0.8 MB, a header of 800 MB | out of memory at 6 GB | refused |
| 0.2 MB, 71 names for one AppImage of 200 MB | more than 6 GB of memory | 1.4 s |
| 1 MB, 100,000 links that lead nowhere | 35 s | 1.2 s |
| 115 KB, 163 names for one program, just below 16 GB | 9 s | 0.6 s |
| AppImage of 164 KB, 163 names for one program, just below 16 GB | not done after 100 s | 1.2 s |
| AppImage of 19 MB with 300,000 pieces in its table | 4.4 GB of memory | 0.3 GB |

In 0.3.5 memory had no check in the tests, only by hand. The checks for control characters that 0.3.4 lacked are there now, and
they fail without its repair.

The comparison got faster because files with the same content in an archive are known as such and read once. That
is safe where the archive itself says so: hard links in a tar archive, and files of an AppImage with the same
blocks. A small archive with 16 GB of files that all differ was not measured.

- 89 comparisons of public packages from PyPI, as zip and as tar.gz with added links, gave the same text and
  the same JSON as 0.3.4.
- libFuzzer ran 1.9 million inputs with the sanitizers and found nothing.
- README.md was compared with the code line by line. It lacked the limit of 1 GB for PyInstaller, the names
  an accept file can have, and the folder inside an archive as a source for the version.
- Not done: the packages of 0.3.4 were not unpacked by hand, and there was no test on a second set of unused releases.
  The files for both were not at hand. The packages workflow unpacks each package before a release.

## Tests for memory and time, 26 December 2026

`tests/test_memory.cpp` reads six small archives with little memory to spare. The test program counts what it
holds, and `new` fails above the limit. All six fail with 0.3.4:

| Archive | Size | Memory in 0.3.5 | Limit |
| --- | ---: | ---: | ---: |
| list of 100,000 holes, 1000 hard links | 259 KB | 4 MB | 64 MB |
| one such list for 300 files | 81 KB | 1 MB | 64 MB |
| header of 17 MB | 161 KB | 30 MB | 64 MB |
| 200 names for an AppImage of 1 MB | 62 KB | 4 MB | 64 MB |
| AppImage with 16,000 pieces in its table | 808 KB | 94 MB | 128 MB |
| 1000 names for a program with 5000 functions | 435 KB | 4 MB | 64 MB |

`tests/test_limits.cpp` also counts how often the program inside an image with 163 names is read, and measures
100,000 links that lead nowhere. 0.3.4 fails both. It found one more: 10,000 names for a program with 5000
functions took 17 seconds in 0.3.5, because every name was judged anew. Now it is one.

## A second set of unused releases, 26 December 2026

This part was written before the first comparison. It asks how often 0.3.5 is wrong, on kinds of releases that
no earlier test had: packages of registries, which are zip or tar.gz files with programs or libraries in them.

The set: 780 steps between releases of 225 projects, from six public places.

| Place | Projects | Steps |
| --- | ---: | ---: |
| npm, packages for one system and processor | 60 | 209 |
| NuGet, tools for .NET | 40 | 155 |
| Open VSX, extensions for one system | 40 | 153 |
| PyPI, wheels for one system | 40 | 116 |
| GitLab, files at the releases of a project | 30 | 89 |
| one vendor with many products | 15 | 58 |

A script lists the candidates, shuffles them with a fixed seed and takes the first ones with at least two plain version
numbers. Where a project has files for several systems, the lot decides on one. It takes the newest five versions, with files
up to 120 MB. The SHA-256 of the list of versions and addresses is
`b222a98d5915e69d324102ec1f18bc96842c970d8a6f058e9de44c153c1a22fa`.

Two things are weaker than in the first test. The names of earlier projects are no longer at hand, so a project may
have been used before in another form. And there is no macOS application and hardly an AppImage in it, because
no list of these with older versions was in reach.

How it is measured: as in the first test, with the Linux program of 0.3.5, the two files and the two version
numbers. Every result that fails a step is checked with other tools. A result is wrong when they
read something else. A failing step is a false alarm when the files are as we say, but
everyone who could use the old release can use the new one in the same way.

Limits, as before: at most 1 in 20 results wrong and at most 1 in 10 failing steps a false alarm. The numbers of the
first run go into README.md, and repairs do not change them.

### Result of 0.3.5

At 9 steps of three projects the address led to a web page instead of an archive. That leaves 771 steps of 222 projects.
39 failed, with 154 results. All were checked with pefile, dnfile, lief, readers for zip, tar and squashfs in Python and
by looking at the bytes.

| | Found | Limit |
| --- | ---: | ---: |
| Wrong results | 35 of 154 (23%) | 5% |
| Failing steps that are a false alarm | 18 of 39 (46%) | 10% |

One more step stayed undecided: a plugin for printing is gone, and the newer library may have it inside.

Wrong were:

- 27 results that called a .NET library missing because something refers to it. The new release runs on a newer
  .NET, and that has the library. The reference packages of .NET 3 to 10 show it.
- 7 version numbers. They belonged to libraries in Rust and Go programs, and once to a licence. The other way round, a
  library with the new number could hide an old build.
- 1 source file in Rust, taken for a script because it starts with `#![`.

The other false alarms:

- 3 packages for one system without a program for another one, which had been left in them.
- 3 .NET tools without libraries they no longer need.
- 3 programs in Python or with a plugin, without libraries they no longer need or now get another way.
- 1 tool with a new name, once for each of six versions of .NET.

What changed after it. `tests/test_registry.cpp` has the cases, 24 checks failed before the repair, and each block
also holds a real loss that must still fail:

- Numbers in the path of a library, in the module list of Go and behind a licence are left out, unless the
  name in front is the one of the program or the release.
- The build tools of .NET write a list of all files from packages, `.deps.json`, and leave out what .NET has itself. A
  library that was on it and is on none now is a note. Still listed and not there is a loss.
- A program for another system than the one the release names is a note, when both releases have a program for that
  system. The first form asked only the new one. Then a package for Linux compared with one for Windows passed, which
  should fail. The 89 comparisons of the last audit showed it, and now they are all as in 0.3.4 again.

On the same steps 21 fail now, with 94 results. None is wrong. Four steps are a false alarm: the three
programs that need fewer libraries and the tool with a new name. The one about printing stays undecided. Four other steps no longer fail although old
versions of .NET are not enough any more. 0.3.5 had failed them for a wrong reason. README.md says that rsStepBack does not see this.

The version check was also tried on each old build under the new number. 0.3.5 reported 289 of the 556 steps with
a program and said "not checked" for 267. Now it is 296 and 260: 16 old builds are new on the list, and 9 are off it that
only the number of a library had given away.

Not measured: what 0.3.5 and the repaired version both miss. The second program of the first test is not at hand.

## Shorter tests on GitHub, 26 December 2026

The tests with the sanitizers took 4 minutes 39 seconds on the runner, close to the limit of 5. Now:

- `ctest` runs two tests at a time, and `damage` is two tests of the same length.
- The library is built with `-O1` there. The compiler may then drop a read nobody uses, so
  the assertions of the C++ library are on too, and they check every index of a span or vector.
- The action builds with four compilers at a time.

Here that is 103 seconds instead of 189, and on the runner 2 minutes 36 seconds. No round of `damage` was left out. To see that nothing gets past the
faster build, we switched off 14 checks of the readers, one at a time, and ran `damage` in both builds. Both
noticed the same 5, and the other 9 got past both.

## A third set of unused releases, 26 December 2026

This part was written before the first comparison. It asks how often 0.3.6 is wrong. The rules of 0.3.6 came from the second set,
which had no macOS application and hardly an AppImage.

The set: 621 steps between releases of 216 projects, from three public catalogues.

| List | Taken from | Projects | Steps |
| --- | --- | ---: | ---: |
| macOS applications | Homebrew casks with a Sparkle feed | 70 | 212 |
| AppImages | Arch User Repository | 26 | 84 |
| Linux archives | Arch User Repository, packages ending in `-bin` | 60 | 164 |
| Windows zip files and single programs | winget | 60 | 161 |

A script shuffles each catalogue with a fixed seed and takes the first projects that have at least two of their newest five plain
version numbers for download, as a zip, tar.gz or tar.xz file, an AppImage or a single program of up to 120 MB. It takes at
most three projects per list from one address. Older versions come from the feed, the history
of the package, or the older entries of the catalogue. The AppImages are all there were among 308 packages that name one, and three more that
the search for Linux archives met.

Files on GitHub are not in it, because GitHub does not answer from where this runs. So the set leans towards
vendors with a server of their own. The names of the projects in the first two sets are not at hand, so a few may be in it again.
The SHA-256 of the list of versions and addresses is
`c281b9829c66bcf4f92dbf4b074a0cbc330403e6b89442642569271d0ec341f7`.

How it is measured: as before, with the Linux program of 0.3.6, the two files and the two version
numbers. Every result that fails a step is checked with other tools. A result is wrong when they
read something else. A failing step is a false alarm when the files are as we say, but
everyone who could use the old release can use the new one in the same way. A newer system, a missing
processor or a missing signature is never a false alarm, even if it was meant. New this time: a small second program looks for
losses that rsStepBack did not report.

Limits, as before: at most 1 in 20 results wrong and at most 1 in 10 failing steps a false alarm. The numbers of the
first run go into README.md, and repairs do not change them.

### Result of 0.3.6

92 of the 621 steps failed, in 68 projects, with 216 results. One step did not finish, because 0.3.6 took a version with
a date and a time for no version. All 216 results were checked with pefile, pyelftools, a reader for Mach-O in Python,
`osslsigncode`, `openssl` and `unsquashfs`.

| | Found | Limit |
| --- | ---: | ---: |
| Wrong results | 1 of 216 (0.5%) | 5% |
| Failing steps that are a false alarm | 21 of 92 (23%) | 10% |

One more step stayed undecided: a program for a network tunnel is gone, and the application may have it inside now.

| List | Steps that failed | False alarms |
| --- | ---: | ---: |
| macOS applications | 49 | 3 |
| AppImages | 21 | 10 |
| Linux archives | 8 | 2 |
| Windows zip files and single programs | 14 | 6 |

Wrong was a Visual Studio runtime that the last release did "not need". Other programs in it did.

The false alarms:

- 10 steps with libraries or helpers that the application no longer needs or replaced by others.
- 3 steps with libraries in an AppImage that nothing in there used, or a program for another system.
- 2 signers that are the same company under a changed name. We had not written down before how to count signers. Another
  company counts as a real change here, even when both belong together, as at one more step.
- 1 step each: a library that two .NET applications in one folder share, a codec that was loaded only if present,
  empty `__init__.pyi` files, modules of PyPy with the next number, the version of the tool that made a setup program,
  and the wrong result above.

The second program compared processors, needs from the system, signatures, permissions and missing files in all steps. It saw
no loss that rsStepBack had not reported at least as a note, apart from Windows XP: a program that now needs
Windows Vista is not reported. README.md says so now.

What changed after it. `tests/test_catalogue.cpp` has the cases, 16 checks failed before the repair, and each block
also holds a real loss that must still fail. CHANGELOG.md lists the rules.

The rule for libraries that nothing in an AppImage names could hide a real loss. So we looked at the newest
AppImage of each of the 26 projects. Of their 1971 libraries with a number in the name, 109 are neither loaded nor named. One of
these, in two of the packages, belongs to a database layer that puts the name together while running. It lies there
without a number too, and a name without a number is still reported.

On the same steps 81 fail now, with 195 results, none of them wrong. 10 are a false alarm. 605 of the steps say exactly the same as before.

0.3.7 has these rules. All tests passed on the three systems, and nothing was lost against 0.3.6. Visual Studio refused
the new test at first, so the Windows package was built one commit later than the other two. Only that test differs.

The version check was also tried on each old build under the new number. 395 of the 621 were reported, 191 were
`NOT CHECKED`, and the others have no program to check.

## A fourth set of unused releases, 26 December 2026

This part was written before the first comparison. 0.3.7 still had a false alarm in 10 of 81 failing steps (12%), but its rules
came from the same steps. This set asks for the number on others.

The set: 567 steps between releases of 195 projects.

| List | Taken from | Projects | Steps |
| --- | --- | ---: | ---: |
| macOS applications | Homebrew casks with a Sparkle feed | 60 | 185 |
| AppImages | Arch User Repository, releases of projects on GitLab | 55 | 171 |
| Linux archives | Arch User Repository, packages ending in `-bin` | 40 | 97 |
| Windows zip files and single programs | winget | 40 | 114 |

The script is the one of the third set with another seed. It leaves out every project of the third set, and for the lists of Linux
also every name that starts with the same word. AppImages were the weakest there, with 10 false alarms in 21 failing steps, so
there are twice as many now. The script took all that could be found, looked through all 4960 packages instead of 308, and allowed
250 MB per file. The other limits are the same, and nothing from GitHub is in it again.
The SHA-256 of the list of versions and addresses is
`ed4a2f9c09ba7f52ddd635484be487c991738fb235e52ff5cd58bb418cadd603`.

How it is measured: as in the third set, with the Linux program of 0.3.7. A signer that is the same company or person under
another form of its name is a false alarm, any other new signer is not. Each list gets a line of its own.

Limits, as before: at most 1 in 20 results wrong and at most 1 in 10 failing steps a false alarm. The numbers of the
first run go into README.md, and repairs do not change them.

A second question: most false alarms that stayed are libraries that nothing loads at start and the application no longer needs.
Could these be notes? Two rules will be compared on this set:

- wide: every missing library that nothing loads at start is a note.
- narrow: only one that a program or script named before, when that file is still there and nothing in the new
  release names the library any more.

For both we count the false alarms that go away and the real losses that would pass. Then we take libraries out of
releases that name them, one at a time. A rule comes in only when it hides no real loss of this set and
at most 1 in 20 of the libraries taken out.

### Result of 0.3.7

102 of the 567 steps failed, with 194 results. All were checked with the tools of the third set.

| | Found | Limit |
| --- | ---: | ---: |
| Wrong results | 0 of 194 | 5% |
| Failing steps that are a false alarm | 18 of 102 (18%) | 10% |

| List | Steps that failed | False alarms | Undecided |
| --- | ---: | ---: | ---: |
| macOS applications | 56 | 4 | |
| AppImages | 24 | 12 | 5 |
| Linux archives | 15 | 2 | |
| Windows zip files and single programs | 7 | | |

The limit for false alarms is broken again. If all undecided steps count as false alarms too, it is 23 of 102.

- 4 applications with a newer Electron, which has two of its libraries inside the program now.
- 12 steps with libraries or helpers that were replaced or are not needed any more, one of them a rewrite of the whole application.
- 1 updater whose helper went away with the old framework, and 1 script of the makers that lost its permission.
- Undecided are plugins of large programs for pictures, film and music. The files are gone, but we cannot tell whether anyone used them.

The server refused some downloads because there were too many, and wrote that into the first bytes of the file. 7 steps did
not finish and 1 failed because of it. We fetched these files again and repeated all steps of their projects.

### Notes instead of losses

| | 0.3.7 | narrow | wide |
| --- | ---: | ---: | ---: |
| False alarms of the 18 that go away | | 0 | 12 |
| Undecided steps that would pass | | 0 | 3 |
| Libraries taken out that are still reported | 43 of 43 | 43 of 43 | 0 of 43 |

The 43 libraries came from 18 releases of this set, at most three from each. A program or library there names them, and
nothing loads them at start. The wide rule hides every one, so it is out. The narrow rule hides none but does not turn a
single step, so it is not worth its code. Libraries that nobody loads at start stay losses.

What came in is a rule for a library that moved into a program next to it. `tests/test_catalogue.cpp` has the case, which
failed before, and the real losses beside it. With it 98 of the steps fail, 14 of them false alarms, and all 43 libraries are still reported.

## What tells a dropped library from a forgotten one, 26 December 2026

We collected AppImages of the kind the third and fourth set had, 182 steps of 59 packages in the Arch User Repository and on
one server of a desktop project. 0.3.8 fails 42 of them. We looked at what the files say about each missing library.

Four things were certain enough to write down as a rule:

| What the files say | Steps that pass with it |
| --- | ---: |
| Another file of the new AppImage has two in five of the texts that only the missing one had | 0 |
| The archive of an Electron application no longer lists the package of a native module, and no code asks for it | 1 |
| The framework of a plugin is gone too, and no newer one took its place | 0 |
| The module of Python belonged to an older Python, and no script names it any more | 0 |

The first rule finds loaders for pictures that became part of their library, modules of Python that moved into the interpreter, and
plugins that were merged. It explains 20 missing files in 8 steps, but never all that one step has lost. In a large
AppImage plugins of many makers go at the same time, and for most of them nothing in the files says why.

Then we took 296 libraries out of the newest AppImage of 28 projects, up to 12 from each, all of them libraries that
nothing loads at start. 0.3.8 reported 251 of them, and with the two rules it is the same 251. The first version of the first
rule hid 27 of the first 88, copies of a library that stays under another name. A copy counts now. From
5 Electron applications we also took 12 native modules out without touching the archive, and all 12 are reported.

The first two rules are in. The other two are not worth their code. The third could hide a loss too: when an application moves
from Qt 5 to Qt 6 and its maker forgets the plugin for a kind of picture, that plugin looks the same as one that Qt 6 does not have.

## A fifth set of unused releases, 26 December 2026

This part was written before the first comparison. It asks how often the two new rules help on AppImages they
have not seen, and whether a loss in an AppImage should fail the run at all.

The set: 175 steps between AppImages of 60 projects on SourceForge. Many of these are copies that SourceForge keeps of releases
published elsewhere, so projects from GitHub are in it for the first time since 0.3.0.

A script takes every name in the public catalogue of AppImages and asks SourceForge for the newest 100 files of that project. It keeps
projects with at least two plain version numbers as an AppImage for x64 of up to 120 MB, and takes at most the newest five versions.
A fixed seed cuts the projects into two halves. One half was meant for looking for rules, and the other one is the
set: its first 60 projects by lot. Projects that start with the same word as an AppImage in the Arch User
Repository are left out, because the third and fourth set came from there. Each file is compared with the size and MD5 that SourceForge names.
The SHA-256 of the list of projects, versions, paths and sizes is
`d40f69134996d1c818e5f8d83b0d6dca66d99abc8655262bee94e5e96713d0d2`.

How it is measured: as in the fourth set, with the Linux program built from this branch, and with 0.3.8 for comparison.
Limits as before: at most 1 in 20 results wrong and at most 1 in 10 failing steps a false alarm. Undecided steps get a
number of their own. The numbers of the first run go into README.md, and repairs do not change them.

If the limit for false alarms is broken again, two ways to warn instead will be compared on the same results. A warning is
shown like a loss but does not fail the run.

- all: nothing inside an AppImage fails the run.
- unloaded: a missing program or library inside an AppImage that nothing there loads at start is a warning. Everything else fails as before.

A way comes in only when at most 1 in 10 of the steps that still fail is a false alarm, and when at least 19 in 20 of the steps
with a real loss still fail. If neither does, a loss in an AppImage stays a loss.

### Result of the fifth set

43 of the 175 steps failed with the two rules, and the same 43 with 0.3.8. They had 108 results. `readelf` and `unsquashfs` agreed with 105,
and we looked at the other 3 by hand.

| | Found | Limit |
| --- | ---: | ---: |
| Wrong results | 4 of 108 (4%) | 5% |
| Failing steps that are a false alarm | 12 of 43 (28%) | 10% |

No step stayed undecided. The limit for false alarms is broken again. The rules explain 8 files in 4 steps and let no step pass.

- 6 steps with plugins or libraries of a framework that was changed or that the application no longer uses.
- 2 steps where a library is gone that AppImages should not bring, because every desktop has it. The list for that is the
  one of the AppImage project. Something still loads both at start.
- 3 steps with a file that only another system or a developer uses, or that the runtime of Java dropped itself.
- 1 step that is a wrong result: the last release has a DwarFS image and the new one a squashfs with nothing but a message
  in front of its DwarFS image.
- The other 3 wrong results are one step. The last release is an AppImage with an ISO image. The step is a real loss, but
  the old numbers belong to the program in front.

The first of these two was worse than a wrong result. Between two such releases 0.3.8 said that nothing was lost and that
nothing was left unchecked, although it had only seen the message. No earlier set had such a file.

Warnings, on the same results:

| | Now | unloaded | all |
| --- | ---: | ---: | ---: |
| Steps that fail | 43 | 32 | 0 |
| False alarms among them | 12 (28%) | 2 (6%) | |
| Steps with a real loss that still fail | 31 of 31 | 30 of 31 | 0 of 31 |

"unloaded" keeps both limits, "all" does not, so "unloaded" is in. The real loss it no longer fails is a plugin of the
project itself. We narrowed it before release: a program that the menu entry or the `AppRun` script names stays a loss.
That changes no step of this set. The 251 libraries of the trial above are all still shown.

With the two formats repaired 31 steps fail, 2 of them false alarms. The step with the ISO image is `NOT CHECKED`.
The margin is small, one more real loss below the limit would have kept it out, and the numbers come from the steps
that led to the decision. A plugin forgotten in an AppImage no longer stops a release. README.md says so under "Limits".

## Audit of 0.4.0, 26 December 2026

The code that came with 0.4.0: the rules for missing files in AppImages, the archive of Electron, the DwarFS
images and the comparison of programs in front. Every fault has a test that failed before the repair, in `tests/test_image.cpp`,
`tests/test_catalogue.cpp` and `tests/test_limits.cpp`.

- 0.4.0 compares only the programs in front when one of two AppImages cannot be read. That worked for a single AppImage,
  not for one in a zip file or a folder. There every file inside was called missing, or the run said nothing
  about the last release, which nobody could read.
- An AppImage in an archive that is cut off was `NOT CHECKED`. It is `damaged` when the last one could be read.
- Some makers clear the three bytes that mark an AppImage. When its image could not be read either, nothing said so.
- An `AppRun` that is a link to the program did not count as starting it, and a link such as
  `./usr/share/applications/tool.desktop` was not followed. The loss of such a program was only a warning.
- An impossible size in the image made rsStepBack look for the mark of DwarFS in the program in front.
- Two rules took far too long. On a machine with two cores 500 missing plugins and 500 new ones needed 20 seconds, 40 missing packages with an
  `.asar` archive of 20 MB needed 27. Together they need less than 4 now. Half of the first time was in the older
  rule for new names.

120,000 pairs of damaged AppImages, archives of Electron, links and menu entries went through the sanitizers without a crash.

## A sixth set of unused releases, 26 December 2026

This part was written before the first comparison. It asks whether the warnings of 0.4.0 keep on AppImages that
had no part in the decision what they promised on the fifth set.

The set: 224 steps between AppImages of 69 projects on SourceForge, chosen by the same script as the fifth set. It takes
every name in the public catalogue, the newest 100 files of that project, and projects with at least two plain version
numbers as an AppImage for x64 of up to 120 MB. Of these it takes the newest five versions. 242 projects were left after that.

We kept only the hash of the list of the fifth set, not the list. So the lot of that set was drawn again under four spellings of
every name, and the first 90 of each drawing are out, where the set had 60. That took 167 projects, among them many that were never used.
Projects that start with the same word as an AppImage in the Arch User Repository are out as before. All 69 others are the set.
The SHA-256 of the list of projects, versions, paths and sizes is
`6e3e8b21387c9a1ee529a168acb92cec8d2c8d2db3b67a5000787cc1be74ed5a`. Each file is compared with the size and MD5 that SourceForge names.

How it is measured: with the Linux program built from this branch, and with 0.4.0 for comparison. Every step with a loss or a warning is
judged, and every result is checked with `unsquashfs` and `readelf`. These are the words for it, as in the sets before:

- A real loss is a step in which somebody can do less than before or needs a newer system.
- In a false alarm nobody loses anything: another file does the job now, nothing in the new release can use the
  file, every desktop has it, or only developers and other systems need it.
- A step is undecided when the files do not say which of the two it is.

Limits:

- at most 1 in 10 of the steps that fail is a false alarm,
- at least 19 in 20 of the steps with a real loss fail, and do not only warn,
- at most 1 in 20 results is wrong.

Undecided steps count for neither of the first two. If they would change the answer, README.md says so.

What follows from it:

- When too few real losses fail, a narrower rule for warnings comes in if it keeps both limits on this set and the fifth one. If
  there is none, a missing file in an AppImage fails the run again.
- When too many failing steps are false alarms, giving up the warnings cannot repair that, because every step that fails now would still fail. Then
  README.md gets the number and says that this limit is broken.
- The numbers of the first run go into README.md, and repairs do not change them.

### Result of the sixth set

26 of the 224 steps failed and 10 only warned, with 78 results. 0.4.0 said the same in every step. `unsquashfs` and `readelf` agreed
with 77 of the results. One step did not finish: SourceForge has an error page in the first bytes of that file, with the MD5
it names for it.

| | Found | Limit |
| --- | ---: | ---: |
| Failing steps that are a false alarm | 7 of 26 (27%) | 10% |
| Steps with a real loss that fail | 19 of 20 (95%) | 95% |
| Wrong results | 1 of 78 (1%) | 5% |

No step stayed undecided. Where a library was gone that something still loads, the list of the AppImage project decided: on the
list it is a false alarm, otherwise a real loss, because the system has to bring it now. 3 of the 19 are of that
kind, with GLib, D-Bus or parts of X11 and Wayland. Most desktops have these too.

The false alarms:

- 4 steps in which a second program needs a newer glibc, but not more than the program that the AppImage starts did
  before. In 2 of them it is the small program in front of the files.
- 2 steps with libraries on that list.
- 1 step that is the wrong result. The number in the program was the one of a library, `.so.3.1.2`.

The 10 steps that only warn: 9 are modules that were replaced, moved into another file or never used. In the 10th an
application no longer brings OpenSSL, while its plugin for encrypted connections still opens it by name. That is the one real loss that passes.

What follows, as written before: 19 in 20 real losses fail, so the warnings stay. The margin is zero, one more would have been too few. The limit for false alarms
is broken, and taking the warnings back would make it 16 of 36.

0.4.1 has rules for the 7. All 19 steps with a real loss still fail with them, and no other step does. A rule that keeps a numbered library a loss when
another file still names it would catch the 20th. It is not in, because the files of the fifth set are gone and we cannot tell how many false alarms it brings back there.

One step took 31 seconds, most of it for unpacking a program of 130 MB with xz. All others took less than 20.

## Audit of 0.4.1, 26 December 2026

The code that came with 0.4.1: the pairs of AppImages of which only one can be read, the list of libraries that every desktop has, the
first program of an AppImage, code in `.asar` archives and the numbers behind `.so.`. CHANGELOG.md has the faults under 0.4.2.
Their tests are in `tests/test_catalogue.cpp`, `tests/test_image.cpp` and `tests/test_limits.cpp`, and each one failed before the repair.

The worst one is older than 0.4.1. A release with two AppImages was read as one pile of files. When one of the two forgot a library that it loads at
start and the other one still had it, the result was that nothing was lost. No set had such a release, because all of
them compared single files.

80,000 pairs of damaged AppImages, links, menu entries and `.asar` archives went through the sanitizers without a crash. None of
40,000 releases of this kind lost something against itself.

## A seventh set of unused releases, 26 December 2026

This part was written before the first comparison. It asks whether a numbered library that is gone should fail the run
again when something in the new AppImage still has its name. In the sixth set such a rule would have caught the one
real loss that only warned.

The rule in two forms:

- A: a program or library of the new AppImage contains the name up to `.so`, such as `libssl`, and no letter or digit follows it.
- B: it contains the name with the first number, such as `libssl.so.3`.

Files that are another version of the same library do not count, and neither do texts such as licences.

The set: AppImages between 120 and 250 MB, which no set had, because the last two ended at 120 MB. A script takes
every name in the public catalogue of AppImages and asks SourceForge for the newest 100 files of the project of that name and of its mirror. It keeps
projects with at least two plain version numbers as an AppImage for x64 of that size, and takes the newest five versions. Projects with
two such versions of up to 120 MB are out, and so are those that start with the same word as an AppImage in the Arch User
Repository. That leaves 140 projects. We read the lists of files in their AppImages, which worked for 424 steps, and the set is every step in which a
numbered library of the last release is in no folder of the new one. These are 26 steps of 21 projects. A few of the projects may have been in the
tests before 0.3.1, whose list we did not keep.
The SHA-256 of the list of projects, versions, paths and sizes is
`a287831dbdf5b3e231fd81480b858e2b54dcce2014a105e1e97f3705bc1446f7`.

How it is measured: with the Linux program built from this branch, without the rule and with each form of it. Each file is compared with the
size and MD5 that SourceForge names. Every step with a loss or a warning is judged, with the words of the sixth set.

Limits, on the steps of this set:

- at most 1 in 10 of the steps that fail is a false alarm,
- at least 19 in 20 of the steps with a real loss fail. With fewer than 20 of them that means all.

A comes in when it keeps both. If it does not, B comes in when it keeps both. Otherwise everything stays as it is. A form that changes no step does not come in either.

### Result of the seventh set

| | Without the rule | A | B | Limit |
| --- | ---: | ---: | ---: | ---: |
| Steps that fail | 11 of 26 | 11 | 11 | |
| False alarms among them | 1 (9%) | 1 | 1 | 10% |
| Steps with a real loss that fail | 10 of 10 | 10 | 10 | 95% |

Both forms change one line in one step, which fails anyway: a game without its `libX11-xcb.so.1`, a library that every desktop has. So neither
form comes in, as written before. 0.4.1 says the same as this branch in all 26 steps.

6 steps only warn, and none of them has a real loss. Their files were replaced, belong to a package that is gone as a whole, or are a
module that nothing there imports. One looked like a loss at first: a program for JavaScript was gone. The new code uses the one inside Electron.

The false alarm is a rise of CXXABI from 1.3.11 to 1.3.13. The last release already needed GLIBCXX 3.4.29, and both came with GCC 11.
One of the 10 real losses is close: a module of Python still loads `libtbb.so.12`, but its package can do without that module. By the
words of the sixth set it counts, because the library is not on the list. Without it there would be 2 false alarms in 11, above the limit.

There were 79 results. `unsquashfs` and `readelf` agreed with 74, and we looked at the other 5 by hand. One was wrong: a program that says 1.9.7 was called old, because
the release is 1.9.7.0. In 4 steps Python modules or examples had lost their mark as executable, which is true and does not matter.

0.4.2 has repairs for these three things. On the same steps 10 fail then, all with a real loss.

The set is small, and it says nothing about AppImages in general, because only steps with a missing library are in it.

### The packages of 0.4.2

The release was published before its packages were built. So the workflow wanted to compare them with the release itself, which had none yet. That
failed as it should, but the workflow went on and added them. The Linux package was compared with 0.4.1 afterwards. The workflow stops now when the
comparison fails, and the next release has to be a draft until its packages are there. That has not been tried yet.

## Audit of 0.4.2, 27 December 2026

The code that came with 0.4.2: which AppImages of two releases belong together, what a program in one of them can load, what an AppImage
starts, the versions with a zero at the end, the packages in `.asar` archives and the mark of an AppImage. CHANGELOG.md has the
faults under 0.4.3. Their tests are in `tests/test_catalogue.cpp`, and each one failed before the repair.

The worst one is older again. rsStepBack looked for the old copy of a library from the place where the program is now. When a
folder between the top of the release and the program had the version in its name, it took the library for the one of
another program, and the loss was only a note. No set showed that. A zip file with one folder is compared without that
folder, and the AppImages were compared as single files.

We tried two properties on random releases. An AppImage must lose the same alone, under a new name and next to another one.
In 5 of 40,000 it did not, all with two programs of one name or with a new name. rsStepBack compares the texts of such a program with all others in the
release, and the second AppImage has some of them too. That stays as it is. And a release must lose the same whether the folder in it is called `tool-1.4`, `tool-1.5` or nothing. That held for all 40,000.

Then we compared 0.4.2 with this version on 493 steps between releases of 232 projects on SourceForge, 71 of them AppImages. The findings are the same in
every step, and 29 steps fail. The rule for two programs with one name was in for the last 231 of them. So the repairs brought no new false alarm there, and none of these releases
shows one of the faults. We did not judge the findings again.

The pictures in the README came on the same day. The README has no section about use, so that picture is not in the repository, and neither is the drawing without words.

### The packages of 0.4.3

This time the release was a draft until its packages were there. The workflow compared each package with the last release, 0.4.2, and lost nothing on any of the three
systems. Then it added them, and after that the draft was published. The step that stops the workflow was skipped, because no comparison failed. So
nobody has seen it stop one yet. (Now it has been tried, see below.)

## What the tests do not notice, 27 December 2026

The step that stops the workflow was tried outside of GitHub. A script took the last three steps of `package.yml` with their order, conditions and commands,
and ran them with a stand-in for `gh`. When the new package lacks its program, the comparison ends with 1, the step ends with 1 and nothing is added to the
release. A package that is cut off gives 2, then 1, and nothing is added either. Without a loss the step is skipped and the package is added. GitHub itself
has still not run into it.

Then we changed `src/compare.cpp` and `src/squashfs.cpp` in 2032 places, one at a time: another comparison, "or" for "and", a number one higher, a line less. The
quick tests noticed 1545 of these changes. We wrote tests for the rules that nothing watched, and now they notice 1664. We read through the other 368. Many of them change nothing that a
release could show, or move a limit by one. A few rules for frameworks of macOS and for PyInstaller programs still have no test that notices every change. None of the new tests found a fault in the two files.

`tests/test_rules.cpp` has most of the new tests. The others are in `tests/test_image.cpp`: an image that mksquashfs made with extended attributes, one with
600 fragments, files that just fill a block, and the place of the image behind a program for x86.

38 archives made by tar, xz, gzip, zip and mksquashfs in different ways served for the next trial. Read back, the files of the 36 that we can read were the
same as before packing. We damaged copies of all of them in 201,519 ways, with checksums that fit again where the format has them, and read and compared them with
the address and undefined behaviour checks. Nothing crashed and nothing took more than 2.3 GB at once.

We also cut 23 of them, most at 4000 to 5700 places each. The packed ones are refused at every place but one, which is the seam between two xz streams. The plain
tar archives, packed again after the cut, showed a fault: one that ends behind the long name of the next file was read without a word. 0.4.4 refuses it. One that ends
between two files still looks complete, as it does for GNU tar.

Last we followed README.md in an empty folder. The first example and the one for `--json` no longer matched the output, and nothing said where the program
is after building it. The commands all worked. The packages and the action from another repository could not be tried here.

### The files that read archives, 27 December 2026

The same trial for `src/tar.cpp`, `src/zip.cpp`, `src/xz.cpp` and `src/packed.cpp` of 0.4.4: 1033 changes, and the quick tests noticed 713. The rules
for frameworks, services and the `Info.plist` of macOS and for PyInstaller programs in `src/compare.cpp` had 23 of 145 that went unnoticed. 17 of
these are noticed now, and the other 6 make no difference to these rules.

Writing the missing tests showed three faults, which CHANGELOG.md has under 0.4.5. Two of them came up because nothing noticed a change in the lines for
zip64 and for the kinds of checksums in xz files. The third was in the rule for an `Info.plist` that names no macOS.

With the repairs and the new tests, 983 of 1199 changes to the four files are noticed. We read through the other 216. Most of them change a start value
that is always replaced, move a limit by one, or lead to the same refusal by another way. Some are for kinds of xz checksums that nobody has defined
yet. The line that tells tar.gz and tar.xz from other files is not in the quick tests. The test of the command line opens one of each.

`tests/test_xz.cpp` is new. It puts xz files together piece by piece, and xz itself unpacks the LZMA2 data in there to the same text. We also damaged
zip64 files in 400,000 ways and read them with the address and undefined behaviour checks. Nothing crashed. No real releases were compared for this version.

## An eighth set, for 0.4.5, 27 December 2026

This part was written before the first comparison. No real releases were compared for 0.4.5, and this set makes up for that.

The set: 430 steps between releases of 120 projects on SourceForge. A script takes every project there that a source package in the universe section of Ubuntu
24.04 names, in an order by lot, and the newest 100 files of each. It keeps zip, tar.gz, tar.xz and AppImage files from 20 kB to 60 MB whose name has the
name of a system or processor, `bin` or `portable`, and leaves out names with words for source code, tests or versions before a release. Files whose names differ only in
the version belong together. Of these it takes the newest four versions, and at most two kinds of files for each project. The first 120 projects with
at least two versions are the set, 616 files in all. The lists of the earlier sets were not kept, so some projects can have been in one of them.
The SHA-256 of the list of projects, versions, paths, sizes and MD5 is
`5eb0d273c99a65f705df94bba417c9e50c5e87c319fd38ee3f2bbf939d33d534`. Each file is compared with the size and MD5 that SourceForge names.

How it is measured: with the program built from this branch, with 0.4.5 and with 0.4.4. A step counts when both files are there and the older one has a program or
library. Every step whose findings differ between the versions is explained. Every step that fails is judged, with the words of the sixth set, and each
of its losses is checked with other tools or by looking into the files.

Limits: at most 1 in 10 of the steps that fail is a false alarm, and at most 1 in 20 results is wrong. The numbers of the first run go into README.md, and repairs do not change
them. A new rule against false alarms would be a new feature, so only a wrong result leads to a repair.

### Result of the eighth set

422 steps could be compared. For the other 8 one of 7 files did not arrive with the right MD5. Two steps did not finish, because one release of a project ends too early to be a zip file.
In 75 the last release has no program or library. That leaves 345 steps between releases of 103 projects.

0.4.4 and 0.4.5 give the same findings in all 422 steps, and so does the program built from this branch, which only has more tests.

61 steps fail, with 128 results. None of them is wrong: every file that is called missing is missing, and what the programs need was read by other tools
too, see below. 38 of the steps have a real loss and 22 are false alarms. One is undecided, because some libraries for pictures and sound are gone and nothing says whether anyone used them.
So the limit for wrong results holds, and the one for false alarms is broken by far, with 22 of 60.

- In 7 the libraries have the version in their names, as in `part412.dll` and `part413.dll`. In 3 more a program or library has another new name.
- In 7 the missing files are left-overs that nothing in the new release loads or names, such as image loaders that the toolkit has inside now.
- In 4 the number inside the program has nothing to do with the release. It stayed the same or its field is gone.
- In 1 four scripts are no longer marked as executable, but another script reads them.

These releases are older and smaller than those of the first set, which had 25 false alarms in 126 failing steps with 0.3.0. No rule comes from this, as said above.

### The files that read programs, and other tools, 27 December 2026

The trial with changes in the code went on with `elf.cpp`, `pe.cpp`, `macho.cpp`, `signer.cpp`, `net.cpp`, `inflate.cpp` and `zstd.cpp`. The quick tests noticed 1222 of 1916 changes. Now they
notice 1608. No fault came out. Most of the others change a start value that is always replaced or move a limit by one. In `zstd.cpp`
some are left in the tables for blocks that do not bring their own.

`tests/test_codes.cpp` is new. It tries every length and distance that deflate and zstd have a code for, with tables computed from the rules in the RFCs.
`tests/test_readers.cpp` has more kinds of programs, and every width that a column in the tables of .NET can have.

Then we compared with other tools. 6000 random texts packed by zlib, zstd and xz with all kinds of settings came out the same. From the eighth set we took 4106 different programs and
libraries. On 1086 for Linux pyelftools agreed about the libraries and versions they need, and on 483 for macOS macholib about the libraries and the oldest macOS. On 2537 for Windows pefile agreed about processor, Windows version and
file version. For 162 of them it listed other functions, mostly because it gives names to functions that a program asks for by number. llvm-objdump gave our list for 154 of these, and none for the
other 8. dnfile agreed on the 11 with .NET code.

### The command line, the JSON file and the folders, 27 December 2026

The last four files, `main.cpp`, `json.cpp`, `binary.cpp` and `release.cpp`: 655 changes, and the quick tests with the one of the command line noticed 473. Now they notice 606 of 656.
14 of the other 50 are in lines that only Windows runs or only a warning reaches. Most of the rest change a limit that never matters or one of two checks for the same thing.

Two faults came out:

- `rsstepback tool-1.4/ tool-1.5/`, with the slash that a shell adds at the end, did not know the name of the new release. With several programs in it the version was `NOT CHECKED` instead of a loss, and a program for
  another system was not seen as a left-over. The same went for `.` as the new release. The test that failed is in `tests/cli.cmake`.
- The files of a folder were read in the order in which the file system lists them, so the same two folders could give their findings in another order on another computer.

`tests/test_compare.cpp` compares the check for UTF-8 with one that computes the number of each letter.

## Fewer false alarms, for 0.4.6, 27 December 2026

This part was written before any of the rules below existed. Development goes on until 20 January, so new rules are allowed again. The 22 false alarms
of the eighth set are the reason for them, and we looked at the files of 15 of these steps before writing this down.

The rules to try. Each turns a loss into a note or a warning, so the file is still listed:

- number: a library for Windows or macOS that lies in the same folder under the same name with other numbers, when no other file fits and nothing in the new release
  loads or names the old one. `libdemo.so.2` for `libdemo.so.1` is a note already.
- ending: the same for a Python module that was a `.dll` and is a `.pyd` now.
- unnamed: a library that a file of the last release named, when that file is still there and nothing in the new release names the library any more. The fourth
  set had this rule under the name "narrow". It hid nothing there, but it turned no step either.
- runtime: `mingwm10.dll` and `pthreadgc2.dll` belong to a compiler, as `libgcc_s` does. And a numbered library of MinGW, such as `libreadline8.dll`, that no file of the last release loaded or named.
- field: a version of only zeros is none. When the version field of a Windows program is gone, that is a warning. A release called `tool-1_3_1.zip` has the version 1.3.1.

How they are measured, on the 430 steps of the eighth set with the judgements from there:

- All 38 steps with a real loss must still fail. Every finding that is no loss any more is looked at, and a rule that lowers a real one is out.
- From each new release of the set we take libraries out that lie in the last release too, one at a time and at most three from each step. The same libraries must be reported as a loss as without the rules,
  and at most 1 in 20 may become less.
- A rule that turns no failing step stays out.

What is left is then compared once on projects that no rule has seen, a ninth set. Its number goes into README.md as it is.

### What the rules do on the eighth set

This time all 616 files arrived, so 353 steps count instead of 345. 63 of them fail with 0.4.5. The two new ones have a real loss, which makes 40.

| | 0.4.5 | All rules | Without "unnamed" | Limit |
| --- | ---: | ---: | ---: | ---: |
| Steps that fail | 63 | 48 | 50 | |
| False alarms among them | 22 | 7 | 9 | |
| Steps with a real loss that fail | 40 of 40 | 40 of 40 | 40 of 40 | all |
| Libraries taken out that are still a loss | 625 of 625 | 611 of 625 | 612 of 625 | 95% |

"unnamed" went out after the ninth set, see below. The numbered libraries of MinGW stayed.

Two forms of the rules were too wide, and the trial with the libraries showed it:

- "number" took `lang_18.dll` for the old name of `lang_13.dll`. These are languages. Now neither release may have a third file of the kind.
- "unnamed" was content with a text that had the word "java" to excuse `libJava.so`. Now the file of the last release has to name the library with its ending. Only a program that names a Python module may leave the ending out.

With all rules, each of the 14 libraries that became a note is one that no file of its release loads or names. 191 of the 205 that nothing loads at start are still a loss, and so are all 420 that something loads.

By rule: "number" turned 6 steps, "ending" 1, "unnamed" 2, "runtime" 2 and "field" 4. "unnamed" and the numbered libraries of MinGW needed each other in one of them.

Of the 7 false alarms that are left with all rules, 3 are programs that were dropped or replaced, in 2 the list that named the plugins is gone too or another file has the word, in 1 several numbers of one library lie side by
side, and 1 is the step with the four scripts.

## A ninth set, for 0.4.6, 27 December 2026

This part was written before the first comparison and before we looked at any of its files. It asks how many false alarms are left on projects that
the rules above have not seen.

The set: 412 steps between releases of 120 projects on SourceForge, 595 files in all. The script is the one of the eighth set. It goes on where that one stopped in the list of Ubuntu 24.04,
and then takes the projects that only the universe sections of 22.04, 20.04, 18.04, 16.04 and 14.04 name. No project of the eighth set is in it.
The SHA-256 of the list of projects, versions, paths, sizes and MD5 is
`0f3c78aae0915301e4bf69c412683940a94fea297664874ed3e1a8aa15013cbd`.

How it is measured: once, as the eighth set, with the Linux program built from this branch after the rules are finished, and with 0.4.5 for comparison. Every step that fails with either of them is judged with the
words of the sixth set. Every loss that became a note or a warning is judged too.

Limits: at most 1 in 10 of the steps that fail is a false alarm, at most 1 in 20 results is wrong, and at least 19 in 20 of the steps with a real loss that fail with 0.4.5 still fail. The numbers go into
README.md as they are, also when they break a limit. If the last limit breaks, the rule that hides the losses goes out again, and the README says what is left.

### Result of the ninth set

All 595 files arrived. 6 steps did not finish: five files are damaged and one has another format than its name says, and `gzip`, `xz` and Python refuse them too. In 60 the last release has no program or library. Two more
are no steps between releases, because the script took the 64 in `x86.64` for a part of the version and compared files for two processors. We leave them out, although both fail. That leaves 344 steps of 99 projects.

| | 0.4.5 | All rules | Without "unnamed" | Limit |
| --- | ---: | ---: | ---: | ---: |
| Steps that fail | 57 | 51 | 52 | |
| False alarms among them | 22 | 17 | 17 | |
| Undecided | 2 | 2 | 2 | |
| False alarms without the undecided steps | 40% | 35% | 34% | 10% |
| Steps with a real loss that fail | 33 of 33 | 32 of 33 | 33 of 33 | 95% |
| Wrong results | | | 0 of 95 | 5% |

The limit for false alarms is broken by far, and the rules do much less here than on the steps they were made from.

The rule "unnamed" hid a real loss. An application for macOS had lost all 15 loaders for pictures. Its list of loaders was there, with nothing in it, because the tool that writes the list
looks into the folder. The next release has them again. So a list that has forgotten a file does not show that somebody wanted that, and the same goes for the list of modules in a program made with PyInstaller. One hidden loss in 33 keeps the limit of 95%, but the rule is out: it turned
no false alarm of this set, and the plan was to take no rule that hides a real loss.

The other rules turned 5 steps, all of them false alarms. "number" turned 2, "field" 2 and the numbered libraries of MinGW 1. From the new releases we took libraries out as before: 635 of 638 are still a loss, and nothing names the other three.

The 17 false alarms:

- In 5 a program or library has a new name that no rule pairs. Three times a whole folder of them lost or got a few letters in front, such as `lib`.
- In 5 another file does the work now, for example one library instead of 27 small ones.
- In 6 nothing in the new release uses the missing files any more.
- In 1 a script for installing a package is empty now. It had only printed a text.

The results were checked with pefile, pyelftools, macholib and `unsquashfs`. Two steps lost a plugin that has another one for the same job next to it, and we could not decide whether anyone misses it.

The mark of 1 in 10 may be out of reach for releases like these. What is left needs knowledge that the files do not have. README.md says so with the number.

### The packages of 0.4.6

The workflow compared each package with 0.4.5 and lost nothing on any of the three systems. The step that stops it was skipped again. The tests on GitHub
took 4 minutes and 54 seconds of the 5 that they had, on a slow day with a long queue, so they have 8 now.

## Audit of 0.4.6, 27 December 2026

We read the code that came with 0.4.6 again. Three faults turned up, and for each there was a test that failed before the repair:

- The rule for numbered libraries of MinGW excused a plugin too, when its name ends with a number and it lies in a folder of its own, such as `encoders/libencode264.dll`. A program finds those by
  the folder, so nothing names them. Now the rule only takes libraries next to a program, which is where Windows looks for them.
- The same rule worked in a release without any program. There the libraries are the product, and a missing one was only a note. Even a release that had lost its only library passed.
- `tool_1_3_1_64.zip` had the version 1.3.1.64 for rsStepBack. So the 1.3.1.0 inside the program looked like a number that has nothing to do with the release, and an old build in the next
  package was `NOT CHECKED` instead of a loss. A `_32` or `_64` at the end is the kind of processor now. `tool-v1_3_1.zip` gave no version at all and gives 1.3.1 now.

Nothing was wrong in the search for words, in the name of a release given as a folder, and in the order of the files.

## New names for a whole folder, 27 December 2026

This part was written before the rule existed and before any release was compared with it. We know from the ninth set that in 3 of its 17 false alarms the libraries or programs of a whole folder lost or got a few letters in front.
We did not look at these files again before writing this down.

The rule: in one folder at least three programs or libraries of the last release have no counterpart, and each of them has a new file there whose name differs from its own by the same letters. The letters
can be in front ("front", as `demo.dll` and `libdemo.dll`) or in front of the ending ("back", as `demo.dll` and `demo-mt.dll`). Then each of these pairs is a note. A file of that folder without such a partner stays a loss. The new file must have no counterpart, the same format and kind, and
all processor types of the old one. A library that something still loads at start under the old name stays a loss as before, and so does one whose old name with the ending is still in another file of the new release. Programs that belong together this way are
compared like all others. The rule is not used inside an AppImage.

How it is measured, on the steps of the eighth and the ninth set:

- All 73 steps with a real loss must still fail. We look at every loss that becomes a note, and if one is real the rule is out.
- A trial with known answers: in new releases of both sets we put `wx` in front of (`lib` is a note already), or `-mt` behind, the names of all libraries of a folder with at least four of them that nothing loads at start, and take one out. The one taken out must be a loss every time.
- "front" and "back" are counted on their own, and one that turns no failing step stays out.

If something is left, it is compared once on projects that no rule has seen, and the numbers go into README.md as they are.

### What the rule does on the eighth and ninth set

All 1211 files arrived, and 0.4.6 fails the same 50 and 54 steps as before. The 54 include the two that are no steps between releases.

- "front" turns one failing step, one of the false alarms of the ninth set: 21 programs got the name of the project in front. In a second one it turns one library of seven, and the step still fails.
- "back" turns nothing and is out.
- No step with a real loss changes, and no other finding does.
- The trial had 36 folders in 29 steps. 33 of the 36 libraries that we took out are a loss. The other three are numbered libraries of MinGW that nothing names, and 0.4.6 calls them a note as well.
  142 of the renamed ones are a note now, and 94 stay a loss, mostly because another file has the old name.

The other two folders of the ninth set stay false alarms, and rightly so by the rule. In one the new libraries are for another processor, because the last release had libraries for x86 in a package for x64.
In the other, four libraries have other letters at the end too and two have no partner at all. The files cannot tell these from libraries that were forgotten.

The repairs from the audit change one of these steps. It has no program, and four of its libraries are a loss again. It failed before too.

## A tenth set, 27 December 2026

This part was written before the first comparison and before we looked at any of its files. It asks one question: does the rule for whole folders hide a real loss on projects that it has not seen?

The set: 287 steps between releases of 93 projects on SourceForge, 426 files in all. The script is the one of the ninth set and goes on where that one stopped. When the universe sections were used up, it took the projects that only the main and multiverse sections of
the same Ubuntu releases, older ones from 8.04, or Debian from 4.0 on name. No project of the eighth and ninth set is in it. The SHA-256 of the list of projects, versions, paths, sizes and MD5 is
`ec04c98b5ca73ff28cc2364de89d8a64c648930636e3facd76e403e0acaed6ab`.

How it is measured: once, with 0.4.6 and with the program built from this branch. Every finding that differs is judged. The other failing steps are not judged, because one step in a hundred does not move the rate of false alarms, so this set
gives no new number for it. If the rule hides a real loss, it goes out.

### Result of the tenth set

All 426 files arrived with the size and MD5 of the list. Two steps ended with code 2 in both versions, because one of the files is a bzip2 archive with the ending `.tgz` and the other is cut off in the middle. In 46 steps there was no program or library to compare. Of the other 239, 38 fail with 0.4.6 and the same
38 with this branch. No finding differs in any of the 287 steps.

So the rule hid nothing here, and it helped nobody either. It stays, as written before, but it is no answer to the number of false alarms: it turned one step in more than a thousand.

## Is there a safe way to 1 in 10? 27 December 2026

No, not with what the files say. This is the count for the 17 false alarms that 0.4.6 had left on the ninth set:

| Reason | Steps | What a rule could go by |
| --- | ---: | --- |
| nothing in the new release uses the missing files | 6 | nothing: a forgotten plugin looks the same |
| another file does the work now | 5 | nothing: the new file has other names and other texts inside |
| a new name | 5 | the rule for whole folders finds 1, the others differ in more than that |
| an empty script for installing the package | 1 | that the old one only printed a text |

33 steps of that set have a real loss. So at most 3 of the 17 may be left for 1 in 10. Even if every new name and the script were found, 11 would be left, which is 1 in 4.

The other 11 need a rule for files that nothing loads and that have no partner. The simplest one makes all of them a warning, as inside an AppImage. In 39 of the 102 failing steps of the eighth and
the ninth set such files are the only loss. At most 24 of these steps are false alarms and at most 3 undecided, so at least 12 have a real loss. All 12 would pass, and the limit of 19 in 20 allows 3 of 73.
Two narrower rules failed as well: one that asked whether a list still has the name hid a real loss, and one that looked for libraries nobody loads at start missed 43 of 43 that we took out, see README.md.

So these stay losses, and people who drop a file on purpose write it into the file for `--accept`. README.md keeps the number. More rules against false alarms are not planned.

## The files of two sets, read again by other tools, 31 December 2026

A search for bugs in the readers. rsStepBack and other tools read every program and library of up to 30 MB in the releases of the ninth and the tenth set: 5,586 for Windows, 2,181 for Linux and 390 for macOS. The other tools are pefile, dnfile, pyelftools and macholib. We compared processor types,
libraries, functions, versions, and the oldest Windows, macOS and system libraries.

- Everything agrees for Linux and macOS, and so do the references of 71 .NET files.
- For Windows, pefile shortens names of functions with more than 512 letters and stops early in four files. There `objdump` lists the same libraries as rsStepBack.
- The checks for wrong memory access and undefined behaviour were on for both sets and found nothing.
- Of the 1,021 files, 9 were refused. `gzip` and `unzip` refuse 7 of them as well, and 2 are bzip2 archives under another ending.

No fault came out of this, so no code changed.

## An eleventh set, for 0.4.7, 31 December 2026

This part was written before the first comparison and before we looked into any of its files. It asks how often 0.4.7 is wrong on projects that no set had, and
this time also how many real losses it misses.

The set: 251 steps between releases of 80 projects on SourceForge, 365 files in all. The lists of Ubuntu and Debian are used up, so the names come from elsewhere: Wikidata, the ports of FreeBSD, nixpkgs, Homebrew and the Arch User Repository.
We removed every name that a source package of any Ubuntu since 8.04 or any Debian since 4.0 has or links to, and every name in the catalogue of AppImages, in winget, in Homebrew and among the
packages ending in `-bin` of the Arch User Repository. The earlier sets came from these lists, apart from the first one, whose lists we did not name. 1943 of 4043 names were left. The script is the one of the eighth set with a new lot: files from 20 kB to 60 MB as
zip, tar.gz, tar.xz or AppImage, the newest four versions, at most two kinds of files for each project. It stopped at 80 projects, after 577 names. The SHA-256 of the list of projects, versions, paths, sizes and MD5 is
`b0a7c7dd230e9907d0241efc2ecd9764127d1373c6f637c95d96de31477347b2`.

Four steps are out from the start, because the script put the versions in the wrong order: three of a project that writes its dates with the month first, and one from 1.3.5 to 1.1.10, which are called 135 and 1110. That leaves 247 steps of 79 projects.

How it is measured: once, with the Linux program built from the main branch at `63b5bc5`, and with 0.4.6 for comparison. While reading the code for this version we found one more fault, see below. The repaired program is run too, but does not
change the numbers. The words are those of the sixth set. Every step that fails is judged, and each of its losses is checked with other tools.

For the losses that rsStepBack misses, a second program reads both files of every step with the archive readers of Python, pefile, pyelftools and macholib. It lists programs and libraries that are gone, lost processors and signatures,
newer systems, new libraries that are not in the release, files that are empty or no longer executable, and versions that did not rise. We judge every step that passes although this list has something, and so every real loss that rsStepBack shows only as a note, a warning or
`NOT CHECKED`, or not at all. Data files, scripts and Java archives count too when the new release cannot work without them. What neither program looks for stays unknown.

Limits: at most 1 in 20 results is wrong, at least 19 in 20 of the steps with a real loss fail, and at most 1 in 10 of the failing steps is a false alarm. The last one is expected to break, see "Is there a safe way to 1 in 10?". The numbers go into README.md as they are.
No rule against false alarms comes from this set.

### Result of the eleventh set

All 365 files arrived. One step did not finish, because its first file ends in the middle. `unzip` refuses it as well. In 24 the last release has no program or library. That leaves 222 steps of 70 projects. 0.4.6 and 0.4.7 give the same findings in all
of them, so the rule for whole folders turned nothing here either.

| | 0.4.7 | Limit | With the repairs |
| --- | ---: | ---: | ---: |
| Steps that fail | 34 | | 33 |
| Wrong results | 4 of 64 (6%) | 5% | 0 of 59 |
| Steps with a real loss that fail | 23 of 28 (82%) | 95% | 23 of 28 |
| False alarms among the failing steps | 11 (32%) | 10% | 10 (30%) |

All three limits are broken.

The wrong results are four libraries of one release with programs for two processors, "not in the new release, but a program loads it at start". They lie next to that program under a new number. `readelf` shows the search path that leads there. The second program agrees with the other 60.

The 11 false alarms:

- 5 steps of one project whose program has the version number of its script language. The names of its releases have numbers such as 134, so nothing says that the field is about something else.
- 2 in which only a version of a library for debugging is gone.
- 1 with the wrong results.
- 1 in which another encoder does the work now, and the notes of the release say so.
- 1 in which `msvcrt.dll` is no longer shipped, which every Windows has.
- 1 with a version field that nobody changed. The program inside is the new one.

The five real losses that passed:

- 2 kits for developers lost their 14 static libraries for debugging. They are listed as files, which is a note.
- 1 program for Linux needs GTK 3 instead of GTK 2, also a note.
- 1 static program for Windows needs libraries such as `api-ms-win-core-synch-l1-2-1.dll`, which Windows 7 does not have. The functions were `NOT CHECKED`, without a word about the libraries.
- 1 program for Windows was built with another C runtime, `api-ms-win-crt-*.dll`. Windows has it since version 10, older ones only after an update. Nothing was said.

One of the 23 fails only because a plugin has a new name. Its real losses are another plugin that needs the runtime of Visual Studio 2010 and a library that needs Windows XP instead of an older one. Neither was said.
Two steps are undecided: the settings for a second game are gone, and nothing says whether it could still be played.

We looked at Java afterwards, because neither program does. In 41 steps both releases have Java classes, and in 5 of them the new ones need a newer Java. One of the 5 fails for another reason, 4 pass. They are not in the table. README.md names this limit.

What follows: the wrong results and the two silent cases are faults, see below. A missing static library stays a note, like every data file, and the README says so now. No rule comes from the false alarms.

## Audit of 0.4.7, 31 December 2026

We read the new code of 0.4.7 again, and looked for the reasons of what the eleventh set showed. For each fault there was a test that failed before:

- The rule for whole folders treats folders for several versions, such as `parts-1.0` and `parts-1.1`, as one place. So one new file could stand for three old ones, and two lost libraries were only notes. Now each file has one partner, if possible from
  its own folder.
- A link to a library was followed by its name alone. With two folders for two processors that could end at the wrong one. Now the path of the link counts, and the name only when the path leads nowhere.
- A new need for the C runtime of Windows 10 was left out of the list of newly needed libraries. It is a note now, unless the last release or the runtime of Visual Studio 2015 or later brought it.
- What a plugin needs was compared for glibc and Windows but not for libraries. Such a library that is not in the release is a note now.

The message for an archive that rsStepBack cannot read was the same for a tar.bz2 file, a text file and a zip file that was cut off. It names twelve kinds of files by their first or last bytes now, whatever the name says, and tells what to do. Reading these files is not planned.

On the 247 steps of the eleventh set the repairs change three: the one with the wrong results passes, and two have a new note. All 18 tests pass on our own Linux, also with the checks for memory and undefined behaviour, and these checks found nothing on the set either.

## 0.4.7, 31 December 2026

The runners of GitHub built 0.4.7 from the main branch at `5e44ca2`, on Ubuntu 24.04, Windows and macOS. All 18 tests passed on each of them, the packages started from their zip files, and the comparison with 0.4.6 found no loss. The repository is public, and the workflows only ask for
the standard runners `ubuntu-24.04`, `windows-latest` and `macos-latest`, which cost nothing there.

README.md and the notes of the release say that the eleventh set broke all three limits. The numbers after the repairs are named as what they are, a second run on the same steps.

## A twelfth set, for three things that pass, 31 December 2026

This part was written before any file of the set was opened. The eleventh set showed real losses that pass: static libraries that are gone, and Windows programs that need libraries which Windows 7 does not have. It also had programs for a newer Java, which
rsStepBack does not look at. This set asks whether it can say so without new false alarms.

The set: the projects that Wikidata lists with a name on SourceForge, 1661 of them, in a new lot. The script is the one of the eleventh set with other limits: the newest three versions, files up to 30 MB, and also kits for developers and zip files without a system in
the name. Some of these projects were in earlier sets. None of the earlier sets was used for a rule about these three things.

The site stopped answering after 458 of the 1661 projects, and we did not ask further. The set is what these give: 399 steps between releases of 154 projects, 635 files. The SHA-256 of the list of projects, versions, paths, sizes and MD5 is
`0995644513ec3117ffc4ac8d598e006f99d560b8c73f3d601955743205bf0327`. This paragraph was added after the lists arrived and before any file was opened.

A second program reads every file with the archive readers of Python and pefile and lists what the three rules would find. The rules are written after that list is judged, and then have to agree with it.

**Libraries of Windows.** A program that had no such need now loads an `api-ms-win-*.dll` or `ext-ms-*.dll` at start that is neither in the release nor among the 35 that Windows 7 has, and its header still names Windows 7 or older. The C runtime has its own note
and does not count. It becomes a loss when at least 10 steps have it and at least 9 in 10 of them are real, which means that nothing else in the last release needed a newer Windows. With fewer steps, or less than that, it becomes a note, if every finding agrees with pefile.

**Static libraries.** A `.lib` or `.a` file with the content of one is gone, and no file of the new release has its name without numbers. We judge every step that has one. It becomes a loss when at least 10 steps have it and at most 1 in 10 is a false alarm. It becomes a line
of its own among the notes when at least half of the steps are real losses. Otherwise it stays with the other files.

**Java.** The highest version of the classes in all `.jar` and `.class` files, without `module-info.class` and the folder `META-INF/versions`, which older versions of Java ignore. It becomes a note when it rises in at least 1 in 20 of the steps with Java classes, and when in at least 9 in 10 of these
steps the program itself needs the newer Java: its own classes have the higher number, or a library that it cannot start without. It stays out when it costs more than twice the time on the largest release of the set with Java classes.

### Result of the twelfth set

All 635 files arrived. One of them is no zip file although it is called one, so 398 steps are left. In 180 of them both releases have programs or libraries for Windows, in 24 the last release has static libraries, and in 41 both have Java classes. The second program does not open AppImages.

**Libraries of Windows: a note.** One step has it. A program with a header for Windows 5.2 loads a library at start that now asks `api-ms-win-core-synch-l1-2-0.dll` for `WaitOnAddress`, a function of Windows 8. The first run of the second program missed this step, because it also asked for the header of the library.
The rule above only speaks of the header of the program, so we corrected it before the rule was written. One step is too few for a loss. The test failed before, and on all 399 steps the new version changes nothing but this one, where the note agrees with pefile. The list of the 35 names that Windows 7 has comes from a published
study of that version.

**Static libraries: no change.** Four steps have one, in 3 projects. In one step the script had put the older release last. In one the library was left in the source folder by a build, and in one it belongs to the kit for a scripting language and an application had it by accident. In the last one a kit lost
3 of its 5 libraries, and we count that as a real loss. That is 1 of 3 and less than half, so they stay among the other files.

**Java: stays out.** The highest version rises in 5 of 41 steps, which is more than 1 in 20. In 3 of the 5 the classes of the program itself have the higher number. The other 2 are two packages of one program, where only 49 of 14,386 classes have it, all of them for one kind of server that
the program may never use. That is 60%, and the limit was 90%. A rule that asks for the main class might do better, but it would come from these five steps, and an older Java says itself which version it needs.

## Which checks are wrong, 31 December 2026

Before the next main version the false alarms have to go. The eleventh set had 11 in 34 failing steps, and 5 of its 28 steps with a real loss passed.

The 11 false alarms by check:

| Check | False alarms | Reason |
| --- | ---: | --- |
| `version` | 6 | in 5 the field has the number of a script language and not of the release, in 1 nobody changed it in a new program |
| `gone` | 5 | 2 libraries for debugging and 1 encoder that nobody needs any more, 1 library that every Windows has, 1 fault that is repaired |

The 5 real losses that passed: 2 kits without their static libraries, which are data files for rsStepBack, 1 program for Linux that needs GTK 3 instead of GTK 2, and 2 programs that need parts of Windows which version 7 does not have. The last three are shown as notes. None of the five has a repair that brings no false alarms.

The files of that set are gone, so the reasons were checked on new ones. Two of the Scoop catalogues and one for games name 385 projects with a zip or tar file whose names are in none of the lists that earlier sets came from (Ubuntu, Debian, AppImage, winget, Homebrew, the packages ending in `-bin` of the Arch User Repository).
For 176 of them an older version answers under the same address. Every second one, in an order made with SHA-256, was used here: 88 projects, 151 steps. The other half was not opened.

11 of the 151 steps failed. 7 of these were false alarms: 5 of `version`, for the same two reasons, 1 `gone` for translations, and 1 `damaged`, where a file called `.lib` had been a copy of the `.dll` and is a proper library now. The other 4 are real: 2 other signers, one of them with a newer Windows, a lost signature, and a newer Windows.

What changed, each with a test that failed before:

- `version` fails only when it is certain: the number was the one of the last release, and the program is the same or its number fell. When `--main` names the program, it fails as before. Otherwise it is a warning.
- A missing library that nothing in the new release loads or names is a warning, and so is a missing translation for .NET. No rule could tell the ones that are missed from the others, see "Is there a safe way to 1 in 10?". When the release has no program it stays a loss, and so does a missing program.
- `msvcrt.dll` and four more that every Windows has are a note, also when a program loads them.
- A `.lib` or `.a` file with the content of one is not called "neither a program nor a library" any more.
- `--strict` turns every warning into a loss, for those who want to look at each one.

On the same 151 steps 5 fail now, 1 of them a false alarm: only files with translations were new in that release, so its program was the same with the old number. The rules come from these steps, so this is no blind number.

## A thirteenth set, 31 December 2026

This part was written before any file of the set was opened. It asks the questions of the eleventh set again.

The set: the unopened half from above, 88 projects, and 260 more from the community catalogues of Scoop, found and filtered in the same way, with files up to 25 MB and one project for each site outside GitHub. Together these are 620 steps between releases of 348 projects. The SHA-256 of the list of projects, versions, addresses and sizes is
`0f4491535d311e6fd6749de5a87e23c4b8cb6f805e18a301d778b152c9491fb4`.

How it is measured: once, with the Linux program built from this commit. Every step with a loss or a warning is judged, with the words of the sixth set. A second program reads both files of every step and lists programs and libraries that are gone, lost processors and signatures, newer systems, new libraries that are not in the release,
files that are empty now, and versions that did not rise. Every step that passes although this list has something is judged too. A step with a real loss that only warns counts as one that passes.

Limits, the same three as before: at least 19 in 20 of the steps with a real loss fail, at most 1 in 20 results is wrong, at most 1 in 10 of the failing steps is a false alarm. We expect the first one to break, because missing libraries only warn now. We also count how many of the real losses are at least a warning.
With fewer than 20 failing steps the share of false alarms says little, and README.md says so then.

The releases differ from those of the eleventh set: they are newer, mostly for Windows, and nearly all on GitHub. Older versions were found by counting the number in the address down, so projects that change the address are missing. A better number than 32% can come from that too.

### Result of the thirteenth set

963 of 968 files arrived. That leaves 616 steps. One did not finish, because its new file is no zip file, and in 37 one of the releases has no program or library that the second program can read. 578 steps are left.

| | Result | Limit |
| --- | ---: | ---: |
| Steps with a real loss that fail | 17 of 30 (57%) | at least 95% |
| Wrong results | 3 of 59 (5.1%) | at most 5% |
| False alarms among the failing steps | 6 of 24 (25%) | at most 10% |

All three limits are broken again. One failing step is undecided.

- False alarms: 4 missing programs, which have a new name, were a second copy or were built twice. 2 signers whose names are only in another order.
- Wrong: 3 libraries of one application that moved to .NET, which has them itself.
- Real losses that passed: 12 programs need a part of Windows now that version 7 does not have, all of them shown as a note. 1 release has no plugins any more, a warning.

What changed after that, each with a test that failed before:

- The name of a part of Windows that version 7 does not have is a loss now. The twelfth set asked for 10 steps of which 9 in 10 are real. There are 14 in this set, and all are.
- A missing program is a warning too, like a library. It stays a loss when it is the main one and no other program is called like the release, when `--main` names it, when a file of the new release still has its name inside and no copy of it is left, and when no program is left.
- `System.*` and `Microsoft.Win32.*` libraries that are missing in a release with a `.runtimeconfig.json` are a warning.
- The order of the words in the name of an "Open Source Developer" does not count.

On the same steps 30 fail now, 1 of them a false alarm, and 29 of the 30 steps with a real loss are among them. That is no blind number.

## A fourteenth set, 31 December 2026

This part was written before any file of the set was opened. The rules changed after the thirteenth set, so the question is asked again, in the same way and with the same three limits.

The set: the next projects from the same list, 601 steps between releases of 330 projects. No project is in one of the other sets. The SHA-256 of the list is
`fb319e8a2517d721a5c471dc1a0701e392404e222a937f4da07d5e08ff8f5f01`.

### Result of the fourteenth set

All 931 files arrived. One step did not finish, because its new file is a bzip2 file under another name. In 30 one release has no program or library, and 2 of the projects use a compression that the second program cannot read, so their 3 steps count only for the first one. That leaves 570 steps.

| | Result | Limit |
| --- | ---: | ---: |
| Steps with a real loss that fail | 6 of 6 | at least 95% |
| Wrong results | 0 of 30 | at most 5% |
| False alarms among the failing steps | 1 of 7 (14%) | at most 10% |

The third limit is broken, and 7 failing steps are fewer than the 20 that we wanted. One step with a warning is undecided: a native module is gone, and nobody can tell whether the program has it inside now.
The false alarm is a library with a new name. The change log named the old one, and that counted as "still named". Change logs, manuals and licences are not searched any more. The test failed before.

## Audit of 0.4.8, first round, 31 December 2026

We read the code that 0.4.8 added, the command line and the readers of zip, tar and Windows programs. Eight faults, each with a test that failed before:

- A missing program counted as "still named" when its letters were part of another word, such as `converted` or `convert.c` for `convert`, or when the text named another file of the release, such as `libpart.dll` for `part.dll`. That made a warning a loss.
- `demo.dll` in the new release counted as another build of a missing `demo.exe`, and `libpart.dll` as one of `part.dll`. That was a loss too.
- Manuals, a `whatsnew.txt`, `COPYING` and files such as `.pdf` and `.rtf` were searched for names, although README.md says that papers are not.
- For macOS, 1.4.0 after 1.4 counted as risen, and 1.4 after 1.4.0 as fallen.
- Seven names for parts of Windows, such as `api-ms-win-core-file-l1-2-0.dll`, were a loss because version 7 does not have them. It gets them with the update that brings the C runtime, as Microsoft's list of files for KB2999226 shows. They belong to that note now, unless
  the program uses a function of Windows 8 from there, such as `WaitOnAddress`.
- README.md said that a part of Windows is no loss when the last release needed such a part too. The code only asked the same program and not the others.
- `--json` replaced any JSON file, also one of another tool, such as a `package.json`. Now it replaces only the result of an earlier run.
- A program of 6 MB with 65,000 sections kept rsStepBack busy for 22 seconds, and an archive can hold many of these. It is refused now.

So the count of audits without a finding starts again.

## A fifteenth set, old and small programs, 31 December 2026

This part was written before any file of the set was opened. The last two sets had newer programs, and the first limit of 1 in 10 false alarms never held on old and small ones. A source for them turned up: the archive of Google Code, which closed in 2016.
It keeps the downloads of its projects with dates, sizes and SHA-1, and it answers every request.

The set: names of projects from links in several editions of Wikipedia, Wikidata, the ports of FreeBSD and nixpkgs, 1910 in all. 1507 of them have downloads. Names that Debian (5, 7, 8 and 13), Homebrew or two catalogues of Scoop have are out, which leaves 1185. The rest is the
script of the earlier sets: zip, tar.gz, tar.xz and AppImage files from 20 kB to 30 MB with one version number in the name, no source or documentation by its name, no alpha, beta or release candidate, the newest four versions, at most two kinds of files for each project,
and only steps where the later version was uploaded later. The projects come in an order made with SHA-256, up to the first 500 steps: 502 steps of 156 projects, 714 files. The SHA-256 of the list of projects, versions, sizes and SHA-1 is
`84b3611ccd9aee4a01b2ad1712d73b114f3174dcdd0e4a7f948b4b2cdecb2ea6`. Many of these will have no program or library in them, and those steps are out.

How it is measured: once, with the Linux program built from the source of this commit. The words, the second program and the three limits are those of the thirteenth set: at least 19 in 20 of the steps with a real loss fail, at most 1 in 20 results is wrong, and at most 1 in 10 of the
failing steps is a false alarm. Steps that only warn although they have a real loss count as ones that pass.

What follows, decided now: when the third limit breaks, no new rule is written for the steps of this set. Every check that gave false alarms, and was wrong in more than 1 in 10 of the steps that it failed, becomes a warning unless `--strict` is given, and README.md says so.
No sixteenth set follows for these rules.

### Result of the fifteenth set

All 714 files arrived with the right SHA-1, and every step finished. In 321 steps one of the releases has no program or library that the second program can read. 2 more are out because the script took a 32 or 64 in the name for a part of the version and compared the 32-bit with the 64-bit package; both fail.
That leaves 179 steps of 58 projects.

| | Result | Limit |
| --- | ---: | ---: |
| Steps with a real loss that fail | 7 of 11 (64%) | at least 95% |
| Wrong results | 1 of 39 (2.6%) | at most 5% |
| False alarms among the failing steps | 3 of 10 (30%) | at most 10% |

Two limits are broken, and 10 failing steps are again fewer than 20.

- False alarms: 2 `gone` in releases that have only libraries, one that nothing used and one with a new number in its name. 1 `system`, four test programs that CMake had left in a source archive.
- Real losses that passed: 3 missing files that were warnings (a plugin for reading lines, the module for one version of Python, two tools whose settings are still there) and a static library for iOS without one processor, which is a data file for rsStepBack.
- Undecided: 1 step that passes, where images for a circuit board are gone that a build may have left behind.
- Wrong: a program packed with LZMA in a zip file cannot be read, and rsStepBack said that it has no version field any more. The test failed before the repair.

10 of the 321 other steps fail as well, and none of them looks like a real loss: 7 `permission` for modules and examples in script languages, 2 `gone` for test programs and for a setup program that is an .msi file now, and 1 `empty` for a placeholder. They do not count above.

What follows, by the rule from above: `gone` (wrong in 2 of 5 steps) and `system` (1 of 2) are warnings now. We depart from its words in two points. Two parts of `gone` stay losses, because neither gave a false alarm in this set or the two before it: the main program, by the name of the release or by `--main`,
and a library that a file of the new release still loads or refers to. And `permission` for scripts is a warning too, because of the 7 steps that do not count. For programs it stays a loss. `empty` stays as it is, with one case.

On the same steps 5 fail now, all with a real loss, and no step fails that passed before. That is no blind number. The search for the old name in other files is gone from the code, because it no longer decides anything there.

## Audits of 0.4.9, 31 December 2026

First round, on the code that changed: three faults, all from the repairs above and none of them published. A program that already needed one of the seven names hid a real need for a newer Windows. The same program got a note about the C runtime although it had needed the update before. And a script whose old release
was no AppImage and whose new one is stopped the comparison with an internal error. On Windows a test showed a fourth: `--json` did not know the result of an earlier run with Windows line ends. Each has a test that failed before.

We also ran 1800 damaged archives through the program with the sanitizers: none crashed it, none took more than a minute, and no input changed. An empty file, an archive without files, an empty folder, 3 GB of zeros in a small tar.gz, a file of 5 GB, a cut archive, names that lead out of the archive, links in a circle and a pipe
all ended with code 0 or 2, and nothing was written.

The count of audits without a finding is 0.

## Audits before 0.4.10, 31 December 2026

The job of the example repository failed on Windows because the runner has no `unzip`, and `&&` hid the error. The package was fine. The job unpacks it with PowerShell now and passes on all three systems.

These rounds did more than read. A script took about 220 libraries and programs out of real packages from PyPI in each run, one at a time, and asked another program, lief, who still loads them. Others compared the highest glibc and macOS version, and gave rsStepBack the same release as a folder, zip, tar.gz and tar.xz file.

- First round, the new code of 0.4.9 and the rest of the source: six faults in the program and two sentences in README.md that did not fit it.
- Second round: two faults. A library in a folder where Windows does not look was called unused, and so was one that .NET code still refers to.
- Third round: two faults in the repairs of the second one, never published.
- Fourth round: a folder with a link to a folder could not be compared, and a link to a pipe made the program wait. Both were in 0.4.9. The size of a zip file counted its links.
- Fifth round: nothing. 198 comparisons of folders with archives, 218 libraries and programs taken out, 2500 damaged files and 1500 damaged text inputs with the sanitizers, and the statements of README.md with programs built for this.
- Sixth round: nothing. glibc, macOS and Windows needs against lief, 2500 more damaged files, empty, very large and hostile input, programs of PyInstaller and an application for macOS with a framework.

Each fault in the program has a test. One thing lief sees and rsStepBack does not is a library for Windows that is loaded on demand. README.md names it as a limit.

The count of audits without a finding is 2.

## The harmless test for 0.4.10, 31 December 2026

The question was whether rsStepBack or its action can change, break or leak anything of a project. It ran on Linux in a workspace of our own and on the free runners of GitHub.

Faults it found, all repaired with tests: the action built in the folder of the project, where a file called `cmake` stopped it. A line break in an input ended the message in the log. `##[` in a file name stayed as it was. Files of any size in a folder went into memory, and so did a text file without an end. `--json` made a new file behind a link that led nowhere.

The run of the example repository found one more: `gh` left two files in the home folder. That is repaired too.

What was tried:

- The list, content, rights and times of all files of a project, a home folder and a temporary folder, before and after the action. Nothing changed in the project, and `git status` was the same. The project had files called like 13 programs the action or a build uses, and none was started. The example repository repeats this on Linux, Windows and macOS.
- A project that is read-only, links to the outside, to `/dev/zero` and to nowhere, a pipe, results in place of files that exist, a full disk, and stopping the program in the middle.
- The program under `strace`: it starts no other program and opens no connection. The action starts CMake with the compiler, small tools of the system, and `gh` for `old-asset`.
- 700 damaged, cut and empty releases and text files with the sanitizers: no crash, none took a minute, at most 40 MB of memory.
- Files of 6.5 and 200 GB without content. Two folders with a program of exactly 2 GB each still need more than 6 GB of memory.
- On Windows, a path with spaces and files called like 18 parts of Windows next to the program and in the folder where it starts.

Not tried: runners of one's own, an Intel Mac, a real Windows 7, and a disk that fails while reading.

## How versions are numbered, 31 December 2026

A main version (1.0.0, then 2.0.0, then 3.0.0) brings one large thing that people who use the program notice. Repairs, audits and documents get a small number. 3.0.0, 3.0.1 and 3.0.2 held only repairs after 0.4.9, so they were withdrawn on the day they came out, and 0.4.10 has their content.

Before each main version: the new thing is tried on real releases, one audit of the new code finds nothing, the tests and packages pass on Linux, Windows and macOS, the example repository uses it, and the harmless test above is repeated with the new code. The end of the work is midnight before 7 January 2027. The date loosens none of this.

## 1.0.0: a whole release at once, 31 December 2026

Why this one: the question of the project is what a release silently lost, and the largest thing it can lose is a package. rsStepBack was given one package at a time, so nobody told it about the one that was not there. Users report this again and again: the package for ARM or macOS is missing from one release, the installer gets a 404, and the
cause is one failed job of the build. The old release says which packages belong there, so no list has to be kept.

Rules: a system or processor without any package is a loss, because the files prove it. A missing package next to another one for the same system is a warning, because formats are dropped on purpose. A new name is a note.

First set, from which the rules came: 20 steps of 10 projects on PyPI. It showed two faults, both repaired with tests: a wheel for a new Python was taken for the renamed one of an old Python, and names of processors from the file name and from the program were mixed.

Second set, chosen before the program ran on it, no rule changed afterwards: 48 steps of 24 other projects. A script without code of rsStepBack counted 12 lost systems or processors in 7 steps from the tags of the wheels. rsStepBack reported the same 12. 11 steps failed in all. The 6 other losses in them are needs for a newer glibc or macOS, which were not judged one by one.

Harmless test with the new code: 500 pairs of folders with damaged packages, hostile names, links and broken lists of checksums, with the sanitizers. No crash, no command in the output, no file changed, at most 40 MB of memory. The program starts nothing and opens no connection. A folder that is read-only works. 9000 packages take less than a second.

Not tried: release pages with other names than wheels in numbers, and packages of more than 150 MB together.

## Audit of 1.0.0, 31 December 2026

1.0.0 came out before its new code was read again from start to end. This was done now, and its names were tried on release pages of GitHub, which 1.0.0 had not seen.

The 6 needs for a newer glibc or macOS in the second set of 1.0.0 cannot be judged one by one any more, because that list of projects was not kept. In their place: 45 projects on PyPI, up to three releases each. rsStepBack reported 142 needs for a newer glibc, libstdc++ or macOS. A script with another reader for ELF files and one of its own for macOS looked at both releases for each. 140 agreed. In the other 2 the functions are weak but the version is not marked as weak in the file, and the loader of glibc refuses such a file, so rsStepBack is right there as well.

54 steps between releases of 27 projects on GitHub, with all files downloaded: 8 failed. The needs for glibc and the signature in them were read again with `readelf` and a script. No list of checksums was called wrong.

Names only: 205 steps of 70 projects. A package for a rare processor counted as one for any processor, and that hid a real loss: the packages for Windows on ARM of one project. Seven more faults came from reading the code and these names. CHANGELOG.md lists them.

Then 70 other projects, chosen before the repaired program ran on them. 65 have packages, 120 steps, 4 failed. The packages named were gone in all 4, once for macOS altogether. The rules changed a little afterwards, for names of signatures and for dates with a time, so 1.0.1 has no blind number of its own.

Not tried: pages of other hosts than PyPI and GitHub.

## 2.0.0: Linux packages, 31 December 2026

Written before the code. A `.deb` or `.rpm` file holds more than files: what the system runs when it is installed, which other packages it asks for, which files belong to the user, which services it brings. rsStepBack opens both formats, compares the files inside like those of an archive, and compares this part too.

Why this one: users report it in this form. A package came out without its service file, unattended updates installed it overnight, and nothing started any more. Two such reports were found with one search.

Other tools: `debdiff` lists every difference between two .deb files and ends with 1 for any of them. `diffoscope` does the same for both formats in more depth. `rpminspect` has rules for what may change, for builds of a distribution of RPM packages. We found none that reads both formats, tells a loss from a difference, and is made for a project that publishes its own packages.

What is a loss, because the files prove it:

- `service`: a unit of systemd or a script in `/etc/init.d` is gone and the program that it starts is still there.
- `config`: a file under `/etc` that the package still brings is no longer marked as a configuration file, so an update replaces what the user wrote (.deb).
- `script`: a script of the package that made a user, enabled or restarted a service, set rights or made a link is gone, and nothing else in the package does that now.
- `depends`: a library that a program inside still loads was in the list of needed packages, or a package with it was, and is not any more. Also when the package now asks for a newer version of the C or C++ library, or for the package of another version of a library, because older systems do not have it and refuse to install the package. Changed after group E: another number of a library is a warning.
- `version`: the version of the package is lower than before by the rules of dpkg or rpm, so no system updates to it.
- `permission`: a program that ran with the rights of root or had special rights of its own is an ordinary one now, and no script of the package gives them back.
- `signature`: an .rpm was signed and is not.

What is a warning, because it is often meant: a service that is gone together with its program, a configuration file that is not brought any more, another needed package that is gone, one action of a script that is gone, a menu entry, a rule for udev, D-Bus, polkit, cron or tmpfiles, and another name of the package.

Scripts are only read. rsStepBack never runs one, and never installs a package.

Before the release: real packages from repositories of vendors, one group for writing the rules and another one, chosen now, that is not looked at before the code is finished. In the second group at most 1 in 10 failing steps may be a false alarm, and at most 1 in 20 results may be wrong. A result that breaks this becomes a warning, or the check goes. Names, versions, needed packages and scripts are compared with what `dpkg-deb` and `rpm` print.

State on 31 December 2026. The code, the tests for each rule, README.md and CHANGELOG.md are written. The release is 2.0.0.

- Read: .deb and .rpm with gzip, xz, zstd and bzip2, also the short form of rpm 6. On 101 .rpm files the name, version, needed packages, scripts, configuration files, rights and the count and size of files were the same as with `rpm`. The files of one package in the short form had the checksums of its header.
- 20,000 pairs of made-up versions had the same order as in rpm, and 887 the same as in dpkg.
- First group, 182 steps: 3 failed. `dpkg-deb`, `rpm` and `readelf` confirm all three and the two with warnings: a package with a zip file in place of its program, a program that is not marked for starting, a program that needs glibc now.
- One thing was taken out of 60 real .deb files, such as the service, a script or the mark of the configuration files. The findings led to better rules for scripts that call others or keep the service elsewhere.

Four groups that were not looked at before the program ran on them. After each one the rules changed, so each is a trial of other rules:

| | A | B | C | D |
| --- | ---: | ---: | ---: | ---: |
| From | 17 repositories | 29 repositories | 41 repositories | 68 projects on GitHub |
| Steps | 452 | 255 | 346 | 309 |
| Could not be read | 7 | 0 | 0 | 1 |
| Failed | 4 | 5 | 6 | 17 |
| False alarms among them | 1 | 4 | 2 | 8 |

In B 26 steps are left out: 6 downloads failed, and 20 were pairs of packages for two processors, which was a fault of our script.

- A: a module for Node.js needs glibc 2.17, which Node.js needs itself. Unreadable were packages without files. The three others are real: a package for x86_64 with a library for ARM in it.
- B: three times a library whose number is the one of the package, once a package for Ubuntu 24.04 that needs the libstdc++ of Ubuntu 24.04.
- C: needs for glibc 2.1 and 2.3.
- D: four times a repair for an older line after a newer release, twice a libstdc++ that comes with the glibc needed before, twice glibc 2.17 in place of 2.16. The unreadable one is from rpm 6.

A script with only `dpkg-deb` and `rpm` listed what is missing in the steps of A, B and C. rsStepBack had said all of it. The limit of 1 in 10 was broken in every group, so all these causes got other rules, and the rules as they are now need another group. On the steps of D 9 fail with them, all with a real loss.

Harmless test with the new code: 500 pairs of folders with damaged packages, hostile names and scripts, with the sanitizers. No crash, no command in the output, no file changed, at most 34 MB. The program starts nothing and opens no connection. This was before the short form of rpm 6 and has to be repeated.

Read again from start to end after D. Six faults, each with a test that failed before: a comment that ends with a backslash hid the next line of a script, a script whose last line ends with one lost that line, `/etc/default/tool` was not missed when `/etc/init.d/tool` was there, `libc6 (>=2.17)` without spaces was not understood, the limits for old versions of glibc and libstdc++ were used for programs and not for the list of needed packages, and a header with a very long list could take gigabytes of memory.

Then the code was frozen and two groups were made from 64 repositories that were not used before. A script chose the packages and steps by chance, and divided the repositories so that no project is in both.

| | E | F |
| --- | ---: | ---: |
| From | 43 repositories | 21 repositories |
| Steps | 593 | 244 |
| Could not be read | 0 | 2, crashed |
| Failed | 18 | 2 |
| False alarms among them | 16 | 0 |

- E: 14 times another number of a library. 13 of them come from the same project in the same release, and one is in the system that the package is for. Twice a small program for Windows that comes with a tool for Python. The limit was broken for the fifth time. As written above, both results became warnings, and no other rule was changed. The two that are left are real: glibc 2.34 in place of 2.3.2, and two configuration files that lost their mark.
- F, once, with that: a file with a license that is empty now, and a version that is lower for dpkg. `dpkg-deb` and `dpkg` confirm both. In the second one our script had put the releases in the wrong order, but what rsStepBack says about them is right. 14 packages of E and 23 of F could not be downloaded.
- The crash: a package without files whose name has no version. It ended before any result was written. Repaired, with a test. The harmless test had not seen it, because all its packages had a version in the name.
- The script with only `dpkg-deb` and `rpm` found nothing in E and F that rsStepBack had not said, apart from units that moved from `/etc` to `/lib`, which is no loss.

Harmless test with the last code: 2800 runs over 700 pairs of damaged packages with hostile names and scripts, now also the short form of rpm 6, packages without files, names without a version, and each package on its own. No crash, no command in the output, no file changed, at most 34 MB.

Not tried: packages for other processors than x86_64, and formats of other distributions.

## 3.0.0: a promise instead of the last release, 31 December 2026

Written before the code.

Until now rsStepBack needs an old release to compare with. The first release of a project has none, and a need that grows a little with each release never looks large. A project often says in its README on which systems its program runs. With `--promise FILE` it writes that down once, and each release is checked against it, with or without an old one:

    # the systems on which the program must start
    ubuntu 22.04
    enterprise linux 9
    windows 10
    macos 11

    rsstepback --promise systems.txt tool-1.5.0.zip

A line is `ubuntu`, `debian` or `enterprise linux` with a version that rsStepBack knows, `glibc` with a number for any other Linux, `windows` with 7, 8, 8.1, 10 or 11, or `macos` with a number. Anything else ends with exit code 2, because a line that nobody understands would be a promise that nobody checks.

What breaks a promise, because the files prove it, is a loss with the name `promise`:

- Linux: a program, or a library from the release that it loads at start, needs a newer glibc or libstdc++ than the system has. A copy of libstdc++ in the release counts as there. `glibc` lines say nothing about libstdc++.
- `.deb` and `.rpm`: the package asks for a newer `libc6`, `glibc` or `libstdc++6` than the system has. A .deb is checked for Ubuntu and Debian, an .rpm for Enterprise Linux, and a package whose version names one system only for that one.
- Windows: the number in the header of a program is higher, or it loads a library at start that this Windows does not have. Functions only with `--windows-table`, and without it the output says so.
- macOS: the lowest version in the Info.plist or in the program is higher.

A promised system for which the release has no program is `NOT CHECKED` with one package. With `--packages` it is a loss, because then all packages are there. A program for musl on a system with glibc is `NOT CHECKED` too.

`--accept` and the action get `promise`. Without `--promise` nothing changes.

Not promised by this: that the program works. rsStepBack reads the files and starts nothing.

Before the release: real releases of projects that name their oldest systems, chosen before the program runs on them, at least 100 packages. A script with `readelf`, `objdump` and the headers of macOS files decides for each whether the promise holds. At most 1 in 20 broken promises may be wrong. Where that is not reached, the result becomes a warning or the check goes, as in 2.0.0. Two audits of the new code in a row find nothing, and the harmless test runs again.

3.0.0 was the number of a withdrawn release with only repairs. CHANGELOG.md has to say that this is another one.

### What was built and tried

Written after the code, 31 December 2026.

- A release without any program, only libraries, is checked by its libraries. The plan had called that no program.
- Enterprise Linux 9 has glibc 2.34 with a part of 2.35, added by updates. A need for 2.35 there is `NOT CHECKED`.
- A function that came with a later Windows 10 is `NOT CHECKED` for `windows 10`, because later versions of it have the function.
- `ubuntu 16.04`, `ubuntu 26.04` and `debian 9` are in the table as well.
- A package whose name says another system is not checked.

The trial: 123 packages of 36 projects, chosen with their promises at 18:19 UTC, before the program ran on any of them. 4 are a single program in a .gz file, which rsStepBack does not open. Of the promises of the projects 133 held and 9 were broken. The script agreed on all. Against every system of the table: 229 broken, 226 of them confirmed, none missed. The limit was 1 wrong in 20, so the result stays a loss.

The script was wrong twice, and we saw that only after the first results. It cut the output of objdump at a line that also stands near its start, so it saw no library names of Windows programs, and it took a driver for a program. The first count was 17 not confirmed and 3 missed. After the repair it was 3 and none. The 3 are a program that unpacks or loads Python 3.14 after its own start, and that one needs a library Windows 7 does not have.

The projects had 9 broken promises among 142, which is few to judge a rule by. No promise about Enterprise Linux and none about libstdc++ alone was broken in that part. The names with a version between the ones of the table, such as `ubuntu-25.04`, were added after the trial and have tests, but no blind number.

The first audit of all code after the trial found four faults, each shown by a test first:

- After a broken promise that `--accept` allows, the output said that every promise holds. It said "Nothing lost" after any other accepted loss, too.
- It said the same when no promised system could be checked at all.
- With an old release and `--packages`, a new package that cannot be opened and had no counterpart in the old release was not mentioned.
- A link in the folder for `--packages` could be the package for a promised system, and the promise was a loss.

README.md did not name Ubuntu 26.04 for `.deb` packages. The action was tried with `packages` and `promise` together, with and without an earlier release.

The second audit of all code found one more fault in three places, again shown by tests first. Programs for other systems in the same formats kept a promise that nobody had checked: an application for iOS the one for macOS, and an application for Android whose name does not say so, or a static program for FreeBSD, the one for Linux. With `--packages` a release without any package for the promised system passed that way. Such programs are left out now. A program for a command line on Android has no mark that we look for. It links its own C library and counts as built for musl, which is `NOT CHECKED`.

The third audit began with real packages for iOS, Android, FreeBSD, NetBSD, OpenBSD and Solaris, which were only read. It found three faults, each shown by a test first:

- A word in the name of a project hid the system. `demo-ios-linux.zip` counted as a package for iOS and `demo-wasm-x86_64-linux.tar.gz` as one for WebAssembly, so with `--packages` a promise for Linux was a loss although it held. Without a promise, a missing package for macOS was only a warning, because the ones for Linux seemed to be for the same system. 2.0.0 has this fault too.
- An application for iOS or Android whose name says no system took the place of a missing package for macOS or Linux.
- A .deb counted as checked when all programs in it were for iOS or for musl.

The fourth reading covered the code for archives, compression, signatures and packages. The rest was not read again. It found four faults, each shown by a test first:

- A program for Linux that brings its own `liblog.so` was taken for one for Android, and its needs were not looked at.
- A program for Solaris without a mark kept a promise for Linux when it loads `libc.so.1`.
- With `libc.so` the reason was musl, also for Solaris and Android. All three have a library with that name, and the output says so now.
- A `.tar.zst` that begins with a note, as tools that pack with several processors at once write it, was refused.

Main versions no longer wait for two clean audits in a row, by a decision of 1 January 2027. What can stop one is harm to somebody's files or computer, a security hole, or a wrong result of its main feature.

## 3.1.0: repairs only

All of `src`, `action.yml` and `action/compare.sh` were read once from start to end, on 1 January 2027. That found 13 faults. CHANGELOG.md lists them, and `tests/test_repairs.cpp` has a test for each that failed with 3.0.0.

The numbers in README.md come from older versions and were not measured again. Instead we ran 3.0.0 and this version on 288 wheels of 26 projects on PyPI, on packages of Ubuntu and on our own releases, 113 runs in all. Every output was the same. strace saw no write, no connection and no other program, and the files were the same afterwards.

Two entries of the old list stay limits, because they would be new features: special rights in a folder or a zip file, and promises about Android or a BSD. README.md names both.

## 3.2.0: the second check

The source was not read a second time. We measured 3.1.0 in ways that do not depend on reading it:

- 6000 random pairs of versions had the same order as in dpkg and rpm.
- The needs for glibc of 340 files from PyPI were the ones that readelf shows, counted with the libraries each one loads.
- 1500 damaged files and 250 pairs of unrelated packages caused no crash and no report of the sanitizer.
- We took a file out of real packages, emptied one or cut one in half, 488 cases in all. 9 cuts passed silently. All were libraries for Linux whose loaded part ends before the middle of the file. That is the repair in 3.2.0, and all 122 cuts are reported now. Without `--strict` a missing library can still be a warning.

## What comes after

- 3.0.0: a promise instead of an old release, see above.
- Nothing. 3.2.0 is the last release, by a decision of 1 January 2027.
