// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bytes.hpp"

namespace rsb {

struct Entry {
    std::string path;  // forward slashes
    uint64_t size = 0;
    std::string link;  // where a symbolic link points, empty for a file
    bool executable = false;  // may be started on Linux and macOS
    bool opened = false;      // an AppImage whose files are entries too
};

// One release: a folder, an archive or a single program. Nothing is written to disk.
class Release {
public:
    virtual ~Release() = default;
    const std::vector<Entry>& entries() const { return entries_; }
    // False for a folder on Windows, which has no such permission.
    virtual bool knows_executable() const { return true; }
    // Up to `limit` bytes from the start of an entry.
    virtual std::vector<uint8_t> read(size_t index, uint64_t limit = UINT64_MAX) const = 0;

    // Throws when the archive says that the content of an entry is broken.
    virtual void check(size_t) const {}

protected:
    std::vector<Entry> entries_;
};

std::unique_ptr<Release> open_release(const std::filesystem::path& path);
std::unique_ptr<Release> open_zip(std::vector<uint8_t> data);
// A tar.gz or tar.xz has no list of its files, so all of it is unpacked in memory.
bool packed_tar(Bytes start);
std::unique_ptr<Release> open_tar(const std::vector<uint8_t>& data, uint64_t limit = uint64_t{2} << 30);

// Where the file system image of an AppImage starts.
std::optional<uint64_t> find_image(Bytes program);
std::unique_ptr<Release> open_squashfs(std::vector<uint8_t> data, uint64_t offset);
// Adds the files inside every AppImage, as "tool.AppImage/usr/bin/tool".
std::unique_ptr<Release> open_images(std::unique_ptr<Release> release);

}  // namespace rsb
