// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "bytes.hpp"

namespace rsb {

struct Entry {
    std::string path;  // forward slashes
    uint64_t size = 0;
    std::string link;  // where a symbolic link points, empty for a file
    bool executable = false;  // may be started on Linux and macOS
};

// One release: a folder, a zip file or a tar.gz file. Nothing is written to disk.
class Release {
public:
    virtual ~Release() = default;
    const std::vector<Entry>& entries() const { return entries_; }
    // False for a folder on Windows, which has no such permission.
    virtual bool knows_executable() const { return true; }
    // Up to `limit` bytes from the start of an entry.
    virtual std::vector<uint8_t> read(size_t index, uint64_t limit = UINT64_MAX) const = 0;

protected:
    std::vector<Entry> entries_;
};

std::unique_ptr<Release> open_release(const std::filesystem::path& path);
std::unique_ptr<Release> open_zip(std::vector<uint8_t> data);
// A tar.gz has no list of its files, so all of it is unpacked in memory.
std::unique_ptr<Release> open_tar_gz(const std::vector<uint8_t>& data, uint64_t limit = uint64_t{2} << 30);

}  // namespace rsb
