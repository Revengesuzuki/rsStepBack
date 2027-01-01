// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "bytes.hpp"

namespace rsb {

using Version = std::vector<uint64_t>;

std::string to_string(const Version& v);
std::optional<Version> parse_version(const std::string& text);

// The highest version asked for, and what asks for it.
struct Need {
    Version version;
    std::string why;
    std::string library;  // the one that must provide it
};

struct Import {
    std::string library;  // lower case
    std::string name;
};

enum class Format { none, pe, elf, macho };
// `broken` is a signature that points outside the file. Systems treat it as none.
enum class Signature { absent, broken, ad_hoc, present };

// Ends the names of `needs` that only concern packed files not loaded at start.
inline const std::string packed_later = " (packed)";

struct Binary {
    Format format = Format::none;
    bool program = false;  // can be started, as opposed to a library
    bool cut = false;  // ends before the table of its sections, which a system does not need to start it
    bool elsewhere = false;  // for a system that shares the format, such as iOS or FreeBSD
    std::string system;      // its name, for a program in the format of Linux that is marked as one for another system
    std::set<std::string> arch;  // "any" for .NET code without a fixed processor
    std::set<std::string> libraries;  // loaded at start
    std::vector<Import> imports;      // PE only, resolved at start
    // Files that .NET code refers to, see plain_library, and the libraries a program for
    // macOS can do without. Loaded when first used.
    std::set<std::string> references;
    bool references_known = true;
    std::map<std::string, Need> needs;  // "GLIBC", "GLIBCXX", "CXXABI", "macOS x86_64"...
    std::optional<Version> subsystem;
    std::optional<Version> file_version;
    Signature signature = Signature::absent;
    // Who signed it: a plain form to compare and the name to show. An empty
    // plain form stands for a signature whose certificate could not be read.
    std::map<std::string, std::string> signers;
    // The plain form and the number of the company in the public register of its country.
    std::map<std::string, std::string> registered;
    std::string packed;        // what packed other files into this program, empty for most
    bool packed_read = false;  // `needs`, `imports` and `libraries` cover those files
    std::string packed_problem;  // when those files are broken
};

// True when the first four bytes could start a program or library.
bool looks_like_binary(Bytes start);

// Format::none for anything that is not a program or library, Damaged when it
// is one but cannot be read to the end.
Binary read_binary(Bytes file, bool look_inside = true);

// Both are empty when the certificate cannot be found.
std::pair<std::string, std::string> read_signer(Bytes cms, bool apple);
// "gb 8319162", empty when the certificate has none.
std::string read_register(Bytes cms);

// "Demo.Core.dll", "libdemo.so.1" -> "demo.core", "demo". .NET code leaves such parts out.
std::string plain_library(const std::string& name);
void read_net(Bytes metadata, std::set<std::string>& references);

void read_pe(Bytes file, uint32_t header, Binary& out);
void read_elf(Bytes file, Binary& out);
void read_macho(Bytes file, Binary& out);
void read_packed(Bytes file, Binary& out);

}  // namespace rsb
