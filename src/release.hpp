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
};

// One release: a folder or a zip file. Nothing is written to disk.
class Release {
public:
    virtual ~Release() = default;
    const std::vector<Entry>& entries() const { return entries_; }
    // Up to `limit` bytes from the start of an entry.
    virtual std::vector<uint8_t> read(size_t index, uint64_t limit = UINT64_MAX) const = 0;

protected:
    std::vector<Entry> entries_;
};

std::unique_ptr<Release> open_release(const std::filesystem::path& path);
std::unique_ptr<Release> open_zip(std::vector<uint8_t> data);

}  // namespace rsb
