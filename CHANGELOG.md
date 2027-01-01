# Changes

The versions up to 0.4.6 came out before the repository became public on 31 December 2026. Dates are in UTC.

## 3.2.0, 1 January 2027

One repair, found by a second check of 3.1.0:

- A program or library for Linux that was cut off behind the part that is loaded passed without a word. It is `damaged` now, when the last release had the whole file.

With this release the project is finished.

## 3.1.0, 1 January 2027

Repairs only. We read all of the source again, and each fault got a test that failed before.

With `--packages`:

- A package for FreeBSD, NetBSD, OpenBSD or Solaris was called one for "BSD" when only the program inside says it. A new name without the system then counted as a loss.
- The same happened with programs for PowerPC, s390x, MIPS and LoongArch, which were called by a number, such as `machine 21`.
- In a list of checksums made with PowerShell, the first line or all lines were skipped without a word.
- A link in the folder of the old release was passed over silently. It is `NOT CHECKED` now, like one in the new release.

With `--promise`:

- A link to a library that leads nowhere counted as the library, so a broken promise could seem to hold.
- A name with `xenial` or `stretch` was checked against every Linux system, and so was one with `trusty`, `jessie` or `.fc28`.

For packages for Linux:

- When an AppImage inside one of the two packages could not be opened, lost services, scripts and the like were not reported.
- A program with capabilities that moved from `/bin` to `/usr/bin` was called a loss, although it still has them.
- The last line of a script was skipped when it ends with a backslash.

And for all releases:

- A link that led to a program and now leads out of the release is `NOT CHECKED`. Before, nothing was said.
- A menu entry of an AppImage that is a link to nowhere could take its version from another file.
- `libmvec`, `libanl` and `libBrokenLocale` are parts of glibc and no longer listed as newly needed.
- When `--main` fits several programs, the output asks for a path and no longer for `--main`.

## 3.0.0, 31 December 2026

rsStepBack no longer needs an old release. Write the systems on which your programs must start into a file, such as `ubuntu 22.04`, `enterprise linux 9`, `windows 10` or `macos 12`, and `--promise systems.txt` checks a release against it. That works for the first release, and it notices a need that grew slowly over many.

- What breaks a promise is a loss with the name `promise`. README.md lists the rules under "The systems you promise".
- With an old release the comparison runs as before, and the promise is checked next to it. With `--packages` every package is checked, and a promised system without a package is a loss.
- The action has the input `promise`. With it, `old` and `old-asset` are not needed, and the first release of a project is checked too.
- `--accept` knows the name `promise`.
- `.deb` and `.rpm` packages whose version names Ubuntu 26.04 are compared by the glibc and libstdc++ of that system.

Without `--promise` this changed too:

- When a loss is accepted, the last lines say `Nothing that fails the run` and no longer `Nothing lost in what was checked`. The exit code is the same.
- With `--packages`, a word such as `ios`, `android` or `wasm` in the name of a project hid the system of its packages. A missing `demo-wasm-x86_64-macos.tar.gz` was only a warning and is a loss now. An application for a phone no longer takes the place of a missing package for macOS or Linux.
- It reads a `.tar.zst` that begins with a note, as tools that pack with several processors at once write it.

This is not the 3.0.0 that was out for a few hours. That one, 3.0.1 and 3.0.2 held only repairs and are withdrawn, see 0.4.10. If you have one of them, fetch this release.

## 2.0.0, 31 December 2026

rsStepBack opens packages for Linux. A `.deb` or `.rpm` that comes out without its service, or asks for a library that older systems do not have, breaks the next update for everybody. Until now rsStepBack listed such a file as `NOT CHECKED`.

- It reads `.deb` and `.rpm` files packed with gzip, xz, zstd or bzip2, alone, in a folder for `--packages` and in the action. The files inside are compared like those of an archive.
- On top of that it compares services, configuration files, the scripts that run while installing, needed packages, the version by the rules of dpkg or rpm, special rights and the signature. README.md lists what is a loss under "Packages for Linux". The scripts are only read. Nothing is installed or started.
- `--accept` knows the names `service`, `config`, `script`, `depends`, `name` and `system-file`.
- It reads `.tar`, `.tar.zst` and `.tar.bz2` files, and checks the checksums inside zstd and bzip2.

Changed for other releases:

- A new need for glibc up to 2.17 is a warning. CentOS 7 has that one, and was the oldest system in wide use when its updates ended in 2024. Up to 2.5 it is a note, and so it is up to 2.17 in a `.node` file, because Node.js needs that itself since version 12.
- A new need for libstdc++ is a note when systems with the glibc that the last release needed have it.
- README.md has the numbers of six trials with real packages. In five of them more than 1 in 10 failures were false alarms, so the results behind that are only warnings.
- With `--packages`, a `.deb` or `.rpm` that is damaged now fails the run when the last one could be read.

## 1.0.1, 31 December 2026

Repairs for `--packages`, each with a test that failed before. If you use it, please update. Without `--packages` nothing changed.

- A package for a processor that rsStepBack did not know, such as `tool-linux-mips.zip`, `ppc64el` or `x32`, counted as one for any processor. Next to it, the missing package for ARM was only a warning. It knows 25 more names of processors now, and AIX, DragonFly BSD, Haiku, illumos, OpenHarmony, Plan 9 and SunOS.
- `tool-darwin64.zip` counted as a package for Windows too, and an `.apk` for Alpine Linux had no system.
- Packages with a whole number or a date in place of a version, such as `tool-v131-linux.zip`, were all listed under new names.
- Lists called `SHASUMS256.txt`, `tool-SHA-256.txt` or `tool.zip.sha256.txt` were not compared.
- A checksum was looked for under the wrong name when two folders have files with one name, when the file has only the hash, and when GitHub had put dots in the place of spaces.
- The signature of a package with a new name was called missing.
- More than five new names are one note.
- In the action the message of a failed run had the number of packages in place of the number of losses.

## 1.0.0, 31 December 2026

rsStepBack compares whole releases. Until now it saw one package at a time, so a release that came out without its package for macOS passed.

- `--packages` takes two folders with all files of a release page, matches the packages by their names without the version, and compares each pair. A system or processor that has no package any more is a loss. README.md describes the rest under "A whole release".
- It checks the files against the SHA-256 lists of the new release.
- The action has the input `packages: true`. It fetches all files of the last release.
- `--accept` knows the names `package` and `checksum`.
- The JSON file has the fields `package` and `packages` then. Nothing else in it changed, so `format` stays 1.

Without `--packages` the results are those of 0.4.10.

## 0.4.10, 31 December 2026

Only repairs, each with a test. If you use the action, please update. There is no blind number for this version.

These repairs were out for a few hours as 3.0.0, 3.0.1 and 3.0.2. Those releases are withdrawn, because repairs do not make a new main version. Use 0.4.10 in their place.

In what is compared:

- A program that needed a part of Windows by a name such as `api-ms-win-core-synch-l1-2-0.dll` before, and uses a function of Windows 8 from there now, such as `WaitOnAddress`, passed. It is a loss, also when only another program of the last release needed that name.
- When the last release brought its own copy of such a part, needing another one from Windows was not reported.
- `--main` was ignored for a missing program in an AppImage that nothing there starts.
- `tool-1.4.exe` did not count as the main program of `tool-1.5.zip`, so a release without it only got a warning.
- A missing library for Windows was a note that said "nothing there loads" it, although a file in another folder still does, as in many packages for Python. It is a warning now and names the file.
- The same note appeared when the program no longer loads a library, but .NET code still refers to it. That is a loss.
- A folder with a link to another folder in it, as in the frameworks of macOS, could not be compared: "cannot get file size: Is a directory". A link that led to a pipe made rsStepBack wait forever. Links in a folder are not opened any more. Archives were not affected.
- `--json` replaced a file that it may write but not read.
- The size of a zip file with links counted the names that they lead to, so the note about the size differed a little from the one for a folder.

In the action and the program:

- The action builds rsStepBack and looks for releases in a folder of its own, not in the folder of your project. A file called `cmake` there made the build fail. Paths in `old`, `new`, `accept`, `changes` and `windows-table` still start in your project.
- Line breaks and percent signs in inputs and file names stay part of the message in the log of a workflow. The program shows `##[` in a name as `##?`.
- A folder called like an option, such as `--help`, can be given as `old` or `new` in the action.
- On Windows the action builds the program with its runtime inside, and the program loads parts of Windows only from Windows.
- A file in a folder with more than 2 GB is `NOT CHECKED`, as it was in a zip file already. An archive or program with more than 4 GB, and a text file for an option with more than 64 MB, end the comparison with code 2. They could use up the memory before.
- `--json` does not write through a link that leads nowhere.
- With `old-asset` the action started `gh`, which left a cache and a number for the device in the home folder of the runner, and could report its use to GitHub. Its files go to the temporary folder of the runner now, and the report is off.

README.md said that a library for .NET that is only left for another system fails the run. It is a warning, and the page says so now. It also names one more limit: libraries that a Windows program loads only when it needs them.

## 0.4.9, 31 December 2026

This version fails the run only for losses that the files prove. A last blind trial on 179 steps between old and small programs broke two of our three limits: 3 of 10 failing steps were false alarms (30%, the limit was 10%), and 7 of 11 steps with a real loss failed (64%, the limit was 95%). 1 of 39 results was wrong. The checks behind the false
alarms are warnings now. There is no blind number for this version.

Changed. All of this still fails the run with `--strict`:

- A missing program or library is a warning, unless it is the main program or a file of the new release still loads or refers to it. That another file has its name inside no longer counts.
- It is a warning when no program or library is left for a system.
- It is a warning when a script can no longer be started without `chmod`. For programs it stays a loss.

Repaired, each with a test that failed before:

- A program that could not be read, for example because its zip file uses LZMA, was said to have no version field any more.
- `libpart.dll` counted as another build of a missing `part.dll`, and `demo.dll` as one of `demo.exe`.
- Seven parts of Windows, such as `api-ms-win-core-file-l1-2-0.dll`, come to version 7 with the update that brings the C runtime. Needing one is a note now, unless the program uses a function of Windows 8 from there.
- Needing a part of Windows that version 7 does not have is a note when another program of the last release needed such a part.
- 1.4 and 1.4.0 count as one number for macOS and AppImages.
- `--json` replaces only the result of an earlier run and no other JSON file.
- A Windows program with tens of thousands of sections is refused. One of 6 MB took 22 seconds, and an archive can hold many.

## 0.4.8, 31 December 2026

This version fails the run less often. Up to 0.4.7 about every third failing step was a false alarm. Two new trials with releases that no version had seen broke the limit of 1 in 10 as well: 6 of 24 failing steps (25%) with the first draft of this version, and 1 of 7 (14%) after repairs. 7 steps are too few to rely on. README.md has all numbers.

Changed, each with a test that failed before:

- A missing program or library that nothing in the new release loads or names is a warning and does not fail the run. It is still a loss when it is the main program, or when no program is left.
- A version number that did not rise is a loss only when it was the one of the last release and the program is the same or its number fell, or when `--main` names the program. Otherwise it is a warning.
- `--strict`, and `strict: true` in the action, make every warning a loss, as before.
- A program for Windows that needs a part of Windows by a name that version 7 does not have, such as `api-ms-win-core-synch-l1-2-0.dll`, fails the run. It was `NOT CHECKED` before.

Repaired:

- `msvcrt.dll` and four more libraries that every Windows has were a loss when the release no longer brought them.
- `System.*` libraries of an application that moved to .NET were a loss, although .NET has most of them itself. They are a warning.
- A `.lib` or `.a` file was called "neither a program nor a library" when it had been a copy of the `.dll` before.
- "SMITH Ann" and "Ann Smith" counted as two signers in certificates for an "Open Source Developer".

## 0.4.7, 31 December 2026

Seven faults, each with a test that failed before, clearer messages, and one more rule against false alarms.

We tried this version on 222 steps between releases of 70 projects that no version had seen, and it broke all three limits that we had written down before:

- 23 of 28 steps with a real loss failed the run. That is 82%, and the limit was 95%.
- 4 of 64 results were wrong. That is 6%, and the limit was 5%.
- 11 of the 34 failing steps were false alarms. That is 32%, and the limit was 10%.

The first three points below repair what this test showed. We have not repeated it with new projects, so there is no blind number for the repaired version. README.md has the details.

- In a release with programs for two processors, rsStepBack could follow a link to the library for the other one. Then it said that a library is missing, although it lies next to the program.
- A program that needs the C runtime of Windows 10 now, and did not before, passed without a word. That is a note.
- A plugin that needs the runtime of Visual Studio now, and nothing brings it, is a note too.
- When a release cannot be read, the message says what it is: "is a bzip2 file, which rsStepBack cannot read. Unpack it first and compare the folder". A bzip2 file that is called `.tgz` got the same
  message as a text file before. A zip file that was cut off is named as well.
- A missing plugin whose name starts with `lib` and ends with a number, such as `encoders/libencode264.dll`, was only a note when nothing named it. Now only libraries next to a program are.
- In a release without any program, a missing library of MinGW with a number was only a note, even if it was the only library.
- rsStepBack read `tool_1_3_1_64.zip` as version 1.3.1.64. An old build in such a package was `NOT CHECKED` instead of a loss. The 32 or 64 at the end no longer counts. In `tool-v1_3_1.zip` it finds 1.3.1 now.
- When three or more programs or libraries of a folder got or lost the same letters in front of their names, they are notes. A new file stands for one old file only, also when the release has folders for several versions. This turns 1 of the 17 false alarms of 0.4.6. On 287 other steps it changed
  nothing. The limit of 1 in 10 stays out of reach, and README.md says why.

## 0.4.6, 27 December 2026

Two faults, each with a test that failed before, and rules against false alarms. On 344 steps between releases that these rules had
not seen, 17 of 52 failing steps are still false alarms (33%), see README.md. With 0.4.5 it was 22 of 57.

- When the new release was given as a folder with a slash at the end, as in `tool-1.5/`, or as `.`, rsStepBack did not know its name. With several programs in it an
  old build under the new number was `NOT CHECKED` and did not fail the run.
- The files of a folder are read in the order of their names. Before, the order of the findings depended on the file system.
- A library for Windows or macOS with another number in its name, as `demo14.dll` for `demo13.dll`, is a note when neither release has a third one of
  the kind and nothing names the old one any more. So is a Python module that was a `.dll` and is a `.pyd` now.
- `mingwm10.dll` and `pthreadgc2.dll` count as parts of a compiler. A numbered library of MinGW that nothing in either release loads or names is a note.
- When a Windows program has no version field any more, that is a warning instead of a loss.
- An `Info.plist` with the version 0.0.0 says nothing about the version. In names such as `tool-1_3_1.zip` rsStepBack finds the number 1.3.1.
- More tests for the command line, the JSON file, folders and AppImages with two names.

## 0.4.5, 27 December 2026

Three faults, each with a test that failed before.

- A changed byte in a tar.xz file made with `xz --check=sha256` could go unnoticed, because rsStepBack did not check that checksum. Data
  that xz stored without packing it, such as pictures, has nothing else that shows a change. The two usual checksums were always checked.
- A zip file with more than 65,535 files or other long numbers (zip64) and a script in front of it was refused with code 2.
- When the last `Info.plist` named no macOS, rsStepBack took the number from any program next to the main one. If that one needed a newer
  macOS than the main program, a rise in the new `Info.plist` was not reported.
- More tests for zip, tar and xz files, for frameworks and services of macOS, and for PyInstaller programs.

## 0.4.4, 27 December 2026

- A tar archive that ends behind the header with a long name or other details of the next file is refused with code 2. That happens when
  the program that writes it is stopped, and the packed file around it is whole. Before, the files that never came were only listed as missing.
- README.md shows what the program prints today for its first example and for `--json`, and says where the program is after building it.
- More tests for rules in `src/compare.cpp` and for AppImages.

## 0.4.3, 27 December 2026

An audit of the code that came with 0.4.2. Every fault has a test that failed before. Some are older and
do not need an AppImage.

- A lost library was only a note when it lay next to its program in a folder with the number of the release in its name,
  such as `app-1.4.0/`. That includes an AppImage in a zip file or folder. The folder that holds the whole
  release was never affected. Now the loss fails the run when the new program still loads the library.
- When one AppImage lost a program or library and another one in the same release got one with that name, nothing was reported.
- When all AppImages of a release put the same program into another folder, its needs were not compared.
- When one of several AppImages got a new name, a library that it lost was only a note.
- When two programs had one name and only one of that name was left in a new folder, both counted as moved. Now one of them is missing.
- A library for another processor counted as shipped. So a higher need for libstdc++ was not reported when only a copy for x86 was left.
- A Python script in an AppImage that lost its mark as executable fails the run again when the AppImage starts a link to it.
- From 1.9.7.0 to 1.9.7.1 a program that only says 1.9.7 was called the old version. Now that is `NOT CHECKED`.

## 0.4.2, 26 December 2026

An audit of 0.4.1, and a test on 26 steps between AppImages that lost a numbered library. Every fault has a test that failed before.

- When a release has several AppImages, a library that one of them lost was not missed as long as another one
  had it. The same went for the C++ library, so a higher need for libstdc++ was not noticed either.
- When one of several AppImages could not be read and the name of its file was in two folders or had a date in it, all files inside the
  other one were called missing.
- The data files in an AppImage with a date in its name were not compared.
- A program that the menu entry or `AppRun` starts through a link counts as started. Its loss was only a warning.
- Libraries that every desktop has often lie behind a link, such as `libz.so.1` for `libz.so.1.3`. Their loss failed the run.
- The version in a menu entry is found through links with `./` or `..` too.
- A plugin for one processor was called part of a library for another one.
- In an `.asar` archive `require.resolve("name")` and code inside a text count as asking for a package.
- An AppImage with a DwarFS image and without its mark is `NOT CHECKED`. The small program in front of an AppImage, shipped on its own, is not.
- A rise of `CXXABI` is a note when the last release needed a `GLIBCXX` of the same or a newer libstdc++, and the other way round.
- The version 1.9.7.0 is found in a program that says 1.9.7. It was called the old version.
- In an AppImage a module of Python or an example under `share/doc` that is no longer marked as executable is a note.
- An AppImage with 10,000 programs and many links took 16 seconds, now it is about one.

## 0.4.1, 26 December 2026

0.4.0 was tested on 224 steps between AppImages of 69 projects that no rule had seen. 7 of its 26 failing steps were
false alarms, and 1 of the 78 results was wrong. 19 of the 20 steps with a real loss failed, the other one only
warned. This version knows the 7 false alarms.

- A program in an AppImage that needs a newer glibc or libstdc++ is a note when the program that the AppImage starts
  needed as much in the last release.
- A library that something still loads is a warning when the AppImage project lists it among those every desktop has.
- A number behind `.so.` is the version of a library. 0.4.0 took one for the version of the program.
- When only one of two AppImages in a zip file or folder can be read, the files inside the other one are left out, as
  they were for a single AppImage. 0.4.0 called them missing, or said nothing about an old one it could not read.
- An AppImage in an archive that is cut off is `damaged` when the last one could be read. It was `NOT CHECKED`.
- An AppImage without its mark is `NOT CHECKED` too when its image cannot be read.
- `AppRun` can be a link to the program, and links with `./` or `..` in them are followed. Without that the loss of
  such a program was only a warning.
- Many missing plugins, or many missing packages of an Electron application, could take more than a minute. Now it
  is seconds.

## 0.4.0, 26 December 2026

This version was tested on 175 steps between AppImages of 60 projects that no rule had seen. 43 failed, 12 of them
false alarms. 4 of the 108 results were wrong.

- New level `WARNING`, which does not fail the run. A program or library missing in an AppImage gets it
  when nothing in the new release loads it at start and the AppImage does not start it itself.
- The JSON result has `warning` in `count`, and as `level` and `result`. The last line of the output counts warnings too.
- An AppImage with a DwarFS image is `NOT CHECKED`. Some of them have a second, almost empty image in front, and 0.3.8
  read that one and said that nothing was lost.
- When only one of two AppImages can be read, the files inside the other one are no longer compared with
  the small program in front.
- A library that is part of another file of the same AppImage now is a note.
- A native module of an Electron application is a note when the `.asar` archive no longer has its package.

## 0.3.8, 26 December 2026

0.3.7 was tested on 567 steps between releases that no rule had seen. 18 of its 102 failing
steps were false alarms, and none of the 194 results was wrong. This version knows 4 of the 18.

- A library that a program next to it contains now is a note. Newer versions of Electron have
  `libGLESv2` and `libEGL` inside, and four applications had lost both files that way.

## 0.3.7, 26 December 2026

0.3.6 was tested on 621 steps between macOS applications, AppImages, Linux archives and
Windows programs that no rule had seen. 21 of its 92 failing steps were false alarms. This
version knows 11 of them.

- A Windows program that needs the Visual Studio runtime is a note when another program of the
  last release already needed it. 0.3.6 said "not needed" there, which was wrong.
- A version with a date and a time, such as 2.3.202505282324, is a version now. Before, the
  comparison stopped with exit code 2.
- A numbered library in an AppImage that no other file in there loads or names is a note.
- An AppImage is for Linux, so programs for other systems in it were left-overs.
- A library a macOS program can do without counts as used by it. When both changed, it is a note.
- Several .NET applications in one folder: all their `.deps.json` files are read, not only the first.
- A company that changed its name but has the same number in its certificate is the same signer.
- A version field that was never the one of the release and falls is a note.
- Modules of PyPy are found again under the number of the next PyPy.
- An `__init__.py` that is empty now is a note.
- The action builds with four compilers at a time.

## 0.3.6, 26 December 2026

0.3.5 was tested on 771 steps between releases that no rule had seen, mostly packages
of registries. 18 of its 39 failing steps were false alarms. This version knows 14 of them.

- The version of a library or a licence inside a program is no longer taken for the one of
  the program. That also hid old builds under a new number.
- A .NET library that no `.deps.json` lists any more is a note. .NET has it itself
  or the application no longer needs it.
- A program for another system than the one in the name of the release was a left-over. It
  is a note when it is gone.
- A source file in Rust that starts with `#![` is no script.
- 10,000 hard links to a program with 5000 functions take a second instead of 17.
- New tests for the memory and time that small archives may cost.

## 0.3.5, 26 December 2026

`--json` could overwrite a release. In `rsstepback old.zip --json new.zip` the
name of the JSON file is missing, and 0.3.4 wrote its error message into
`new.zip`. An existing file that does not look like JSON is left alone now, and
the program ends with exit code 2.

Small archives that filled the memory or ran for minutes:

- Tar archives with more than a million holes or an extended header above 16 MB are refused,
  and a list of holes meant for all files is ignored.
- Hard links to an AppImage in a tar archive no longer unpack it again for each link.
- Hard links and equal files in an AppImage are read once. The two we
  tried just below the limit of 16 GB take about a second.
- 100,000 links that lead nowhere take about a second.
- A name in a tar archive or AppImage may have 4096 bytes, and one archive
  a million files.

`CHANGELOG.md` is new and part of the packages.

## 0.3.4, 26 December 2026

These passed without a word before:

- A zip file with more files than its end record says. The others were left out.
  It is refused now.
- A program that became a link to a folder. It is a loss.
- A data file or script that became a link to nothing. It is a note, like a missing one.

Also changed:

- One encrypted or broken link in a zip file no longer ends the comparison.
- `macos 13` in the accept file also accepts 13.0.
- The JSON file always tells about this run, also after a mistake in front of
  `--json` or with a missing release.
- Small tar archives and AppImages whose files share long names or large contents
  are refused. The limits are 256 MB for names and 16 GB for contents.

## 0.3.3, 26 December 2026

These passed without a word before:

- A data file with a wrong checksum in a zip file or AppImage.
- A program that is now a link to nothing. A link is compared by the file it leads to.
- A PyInstaller program whose files are cut off or broken.
- A new file that cannot be read, and a release without any program or library.
  Both are listed as not checked.

Also changed:

- `tool -> tool-1.0` that became a plain `tool` is no longer reported as a missing program.
- Small files made to cost hours or all memory are refused.
- `--accept`, `--changes` and `--windows-table` take files with a UTF-8 mark and
  say so when they get UTF-16 or a folder. An option given twice is an error.
- The run summary of the action stays below the limit of GitHub.

## 0.3.2, 26 December 2026

- A program that goes on under another name is compared with the old one, also
  when the release has several programs. Its own texts must be in both files.
- The same goes for a plugin with a new name, as a note.
- A missing test program is a note.
- A helper that moved into an updated macOS framework of the same makers is a note.

## 0.3.1, 25 December 2026

0.3.0 was tested on 1516 steps between releases that no rule had seen. 25 of its
126 failing steps were false alarms. This version knows 16 of them.

- A program with a new name is compared with the old one when it is the only
  program in the release.
- Swift libraries that macOS has itself, compiler runtimes that nothing loads,
  helpers of an updated framework and second copies of a library are notes.
- On Windows a program for x86 can replace one for x64.
- A library next to another program belongs to that program.
- A macOS application that names no macOS version in its `Info.plist` is judged by
  its main program.
- A library that macOS looks for by a search path and that is not in the release is a note.
- Reads programs packed with UPX, Windows programs of Godot with the game inside,
  and zip files with the block list of electron-builder.

## 0.3.0, 25 December 2026

- Reads the files inside an AppImage, and what the files inside a PyInstaller
  program need from the system.
- Accepts tar.xz files, an AppImage or a single program.
- New checks: `system`, `library`, `empty`, `permission` and `macos`.
- `--changes` looks for every loss in the release notes or commit subjects.
- The program called like the release is the main program when there are several.
- The files that .NET programs refer to count when a library is missing.
- Tar archives with holes in their files are read.
- More than five programs or libraries missing from one folder are one finding,
  and `gone tools/` accepts a folder.

## 0.2.0, 25 December 2026

- Reads tar.gz files as well as folders and zip files.
- Compares who signed a file. A program with a new signer fails the run, a library gets a note.
- `--json` writes the result to a file, and the action has it as the output `json`.
- Finds the version number inside Linux programs and in the `Info.plist` of macOS applications.
- A missing library that nothing loads at start any more is a note and no longer a failure.
- .NET files that run on every processor are no longer reported as a lost x86 version.
- A signature that points outside the file counts as a lost signature, and the
  rest of the file is still compared.

## 0.1.0, 25 December 2026

First version. Compares two releases, each a folder or a zip file, and reports
what the new one lost: a program that needs a newer Windows, glibc, GLIBCXX or
CXXABI, a processor type, signature, program or library that is gone, a file that
can no longer be read, and a Windows program whose version number did not rise.
It runs on Linux, Windows and macOS and can be used as a GitHub Action.
