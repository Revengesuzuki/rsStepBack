// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bytes.hpp"

namespace rsb {

inline constexpr size_t no_entry = SIZE_MAX;

struct Entry {
    std::string path;  // forward slashes
    uint64_t size = 0;
    std::string link;  // where a symbolic link points, empty for a file
    bool executable = false;  // may be started on Linux and macOS
    bool opened = false;      // an AppImage whose files are entries too
    bool closed = false;      // one that could be opened, but its files are left out
    bool broken = false;      // whether `problem` is damage
    std::string problem{};    // why the files of an AppImage cannot be listed
    // An earlier entry with the same content, as for a hard link. Programs are read once for all of them.
    size_t same = no_entry;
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
    // For archives in which many files can share one name or one content, so that a
    // small one could claim any amount.
    void count(const Entry& e, uint64_t content) {
        // No system can unpack longer ones.
        if (e.path.size() > 4096 || e.link.size() > 4096) throw Damaged("name far too long");
        if (++files_ > 1'000'000) throw Damaged("far too many files");
        names_ += e.path.size() + e.link.size(), content_ += content;
        if (names_ > uint64_t{256} << 20) throw Damaged("the names of the files are far too long");
        if (content_ > uint64_t{16} << 30) throw Unsupported("the files have more than 16 GB together");
    }

    std::vector<Entry> entries_;

private:
    uint64_t files_ = 0, names_ = 0, content_ = 0;
};

std::unique_ptr<Release> open_release(const std::filesystem::path& path);
std::unique_ptr<Release> open_zip(std::vector<uint8_t> data);
// A tar.gz or tar.xz has no list of its files, so all of it is unpacked in memory.
bool packed_tar(Bytes start);
std::unique_ptr<Release> open_tar(const std::vector<uint8_t>& data, uint64_t limit = uint64_t{2} << 30);

// Where the file system image of an AppImage starts.
std::optional<uint64_t> find_image(Bytes program);
// Whether there are files behind the program, also when they are in a format that cannot be read.
bool is_appimage(Bytes program);
std::unique_ptr<Release> open_squashfs(std::vector<uint8_t> data, uint64_t offset);
// Adds the files inside every AppImage, as "tool.AppImage/usr/bin/tool".
std::unique_ptr<Release> open_images(std::unique_ptr<Release> release);

}  // namespace rsb
