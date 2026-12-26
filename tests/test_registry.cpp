// SPDX-License-Identifier: GPL-3.0-or-later
// What 0.3.5 got wrong on packages of registries, see PLAN.md. Every block also
// holds the real loss that must still fail.
#include "compare_run.hpp"

static Data text(const std::string& s) { return {s.begin(), s.end()}; }

static Data with(Data program, const std::string& more) {
    program.insert(program.end(), more.begin(), more.end());
    return program;
}

// The old program has `before` in it and the new one `after`.
static std::vector<Finding> numbers(const std::string& before, const std::string& after, const std::string& a = "1.4.0",
                                    const std::string& b = "1.5.0", const std::string& name = "tool.exe") {
    Options o;
    o.old_version = a, o.new_version = b, o.name = "tool-kit-linux.zip";
    return run({{name, with(elf("GLIBC_2.17"), before)}}, {{name, with(elf("GLIBC_2.17"), after)}}, o);
}

static void other_numbers() {
    const std::string own = std::string(1, '\0') + "prints the version 1.4.0" + '\0';
    CHECK(find(numbers(own, own), Level::lost, "version"));
    // Rust programs name the files of their libraries, Go programs the modules too.
    for (const std::string other : {"/index-19/some-lib-1.4.0/src/lib.rs", "C:\\index-19\\some-lib-1.4.0\\src\\lib.rs",
                                    "github.com/some/lib@v1.4.0/a.go", "github.com/some/lib/v2@v1.4.0/a.go",
                                    "\ndep\tgithub.com/some/lib\tv1.4.0\th1:abc", "\n=>\tgithub.com/some/lib\tv1.4.0\th1:abc",
                                    "Some Public License v1.4.0MPEG", "GMPL-1.4.0GPL"}) {
        const std::string all = std::string(1, '\0') + "0123456789ab" + other + '\0';
        const auto r = numbers(all, all);
        if (lost(r) || !find(r, Level::unknown, "version")) std::cerr << "counted: " << other << '\n', ++failures;
        // The program can still tell its own number next to it.
        CHECK(find(numbers(all + own, all + own), Level::lost, "version"));
        // And the new number of a library does not show that the program is new.
        std::string newer = all;
        newer.replace(newer.find("1.4.0"), 5, "1.5.0");
        CHECK(find(numbers(all + own, newer + own), Level::lost, "version"));
    }
    // Here the same words are about the program itself.
    for (const std::string mine : {"/build/tool-1.4.0/src/main.c", "/build/tool-kit-1.4.0/src/main.c", "github.com/me/tool@v1.4.0/main.go",
                                   "github.com/me/tool/v2@v1.4.0/main.go", "\nmod\tgithub.com/me/tool\tv1.4.0\th1:abc"}) {
        const std::string all = std::string(1, '\0') + "0123456789ab" + mine + '\0';
        if (!find(numbers(all, all), Level::lost, "version")) std::cerr << "not counted: " << mine << '\n', ++failures;
    }
}

static void attributes() {
    // A source file in Rust can start like a script.
    const auto file = [](const std::string& s, uint32_t mode) { return ZipItem{"lib.rs", text(s), mode}; };
    const ZipItem tool{"t", elf("GLIBC_2.17")};
    CHECK(lost(run({tool, file("#![no_std]\n", 0100755)}, {tool, file("#![no_std]\n", 0100644)})) == 0);
    for (const std::string line : {"#!/bin/sh\n", "#! /usr/bin/env python3\n", "#!python\n"})
        CHECK(find(run({tool, file(line, 0100755)}, {tool, file(line, 0100644)}), Level::lost, "permission"));
}

static void packages_of_net() {
    const auto code = [](std::vector<std::string> references, bool library = true) {
        PeOptions o;
        o.net = 1, o.library = library, o.imports = {}, o.version = {}, o.references = std::move(references);
        return make_pe(o);
    };
    // What the build tools write next to an application: the files of each package it needs.
    const auto deps = [](const std::vector<std::string>& files) {
        std::string s = "{\"targets\": {\"app/1.0.0\": {\"runtime\": {\"app.dll\": {}, \"Own.dll\": {}}}";
        for (const std::string& f : files) s += ", \"P/8.0.0\": {\"runtime\": {\"lib/net8.0/" + f + "\": {\"assemblyVersion\": \"8.0.0.0\"}}}";
        return text(s + "}}");
    };
    const auto release = [&](const std::string& folder, const std::vector<std::string>& listed, const std::vector<std::string>& there,
                             const std::string& needs) {
        std::vector<ZipItem> all{{folder + "app.dll", code({needs}, false)}, {folder + "app.deps.json", deps(listed)}};
        for (const std::string& f : there) all.push_back({folder + f, code({"System.Runtime"})});
        return all;
    };
    const std::string json = "System.Text.Json";
    const auto before = release("net6.0/", {json + ".dll", "Extra.dll"}, {json + ".dll", "Extra.dll", "Own.dll"}, json);
    // .NET 8 has the library itself, and the other package is not needed any more.
    auto r = run(before, release("net8.0/", {}, {"Own.dll"}, json));
    CHECK(lost(r) == 0 && find(r, Level::note, "unused") && find(r, Level::note, "unused")->also.size() == 1);
    // It is still on the list, so the file was forgotten.
    r = run(before, release("net8.0/", {json + ".dll"}, {"Own.dll"}, json));
    CHECK(lost(r) == 1 && find(r, Level::lost, "gone")->path == json + ".dll");
    // A library of the application itself, which something still refers to.
    r = run(before, release("net8.0/", {json + ".dll", "Extra.dll"}, {json + ".dll", "Extra.dll"}, "Own"));
    CHECK(lost(r) == 1 && find(r, Level::lost, "gone")->path == "Own.dll");
    // Without a list nobody knows. The same when a file outside the application refers to it.
    auto other = release("net8.0/", {}, {"Own.dll"}, json);
    other[1].name = "net8.0/notes.json";
    CHECK(lost(run(before, other)) > 0);
    other = release("net8.0/", {}, {"Own.dll"}, "System.Runtime");
    other.push_back({"plugins/x.dll", code({json})});
    CHECK(find(run(before, other), Level::lost, "gone"));
}

static void other_systems() {
    // The package is for one system. A program for another one was left in it by mistake.
    PeOptions windows;
    windows.version = {};
    MachOptions apple;
    apple.signature = 0, apple.libraries = {};
    ElfOptions arm;
    arm.machine = 183;
    const Data pe = make_pe(windows), mac = make_macho(apple), x64 = elf("GLIBC_2.17"), arm64 = make_elf(arm);
    const auto without = [](const std::string& name, const Data& own, const Data& other) {
        Options o;
        o.name = name, o.main = "none";
        return run({{"bin/tool", own}, {"bin/other", other}}, {{"bin/tool", own}}, o);
    };
    CHECK(lost(without("tool-1.5@darwin-arm64.vsix", mac, pe)) == 0);
    CHECK(lost(without("tool-win32-arm64-1.5.tgz", pe, mac)) == 0);
    CHECK(lost(without("tool-1.5-win_amd64.whl", pe, x64)) == 0);
    CHECK(lost(without("tool-1.5@alpine-arm64.vsix", arm64, x64)) == 0);
    CHECK(find(without("tool-1.5@alpine-arm64.vsix", arm64, x64), Level::note, "files"));
    // Without a system in the name, or with two, it is a loss.
    for (const std::string name : {"tool-1.5.zip", "tool-windows-linux-1.5.zip", "twin-1.5.zip"}) CHECK(lost(without(name, mac, pe)) == 1);
    // So is a program for the system itself, or when nothing for the system is in the package.
    CHECK(lost(without("tool-1.5-darwin-arm64.zip", mac, mac)) == 1);
    CHECK(lost(without("tool-1.5-linux.zip", mac, pe)) == 1);
    CHECK(lost(without("tool-1.5-linux-x64.zip", x64, x64)) == 1);
    // The last release was for another system or processor. Then it is no left-over but the wrong file.
    const auto instead = [](const std::string& name, const Data& before, const Data& after) {
        Options o;
        o.name = name, o.main = "none";
        return run({{"bin/tool", before}, {"n", {}}}, {{"bin/tool.new", after}, {"n", {}}}, o);
    };
    CHECK(find(instead("tool-1.5-win_amd64.whl", x64, pe), Level::lost, "system"));
    CHECK(find(instead("tool-1.5@darwin-arm64.vsix", pe, mac), Level::lost, "system"));
    CHECK(lost(run({{"bin/tool", x64}, {"bin/b", x64}}, {{"bin/c", arm64}, {"bin/d", arm64}}, [] {
              Options o;
              o.name = "tool-linux-arm64.zip", o.main = "none";
              return o;
          }())) == 2);
    // macOS starts programs for Intel on its own processors.
    apple.cpu = 0x01000007;
    CHECK(lost(without("tool-1.5-macos-arm64.zip", mac, make_macho(apple))) == 1);
}

int main() {
    for (const auto block : {other_numbers, attributes, packages_of_net, other_systems})
        try {
            block();
        } catch (const std::exception& e) {
            std::cerr << "refused: " << e.what() << '\n';
            ++failures;
        }
    return result();
}
