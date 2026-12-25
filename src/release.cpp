// SPDX-License-Identifier: GPL-3.0-or-later
#include "release.hpp"

#include <algorithm>
#include <fstream>

namespace fs = std::filesystem;

namespace rsb {
namespace {

std::string utf8(const fs::path& p) {
    const std::u8string s = p.generic_u8string();
    return {s.begin(), s.end()};
}

std::vector<uint8_t> read_file(const fs::path& path, uint64_t limit) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Damaged("cannot be opened");
    const uint64_t size = std::min<uint64_t>(fs::file_size(path), limit);
    std::vector<uint8_t> out(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (static_cast<uint64_t>(in.gcount()) != size) throw Damaged("cannot be read to the end");
    return out;
}

class Folder : public Release {
public:
    explicit Folder(const fs::path& root) {
        for (const auto& item : fs::recursive_directory_iterator(root)) {
            Entry e{utf8(item.path().lexically_relative(root)), 0, {}, false};
            if (item.is_symlink()) {
                e.link = utf8(fs::read_symlink(item.path()));
            } else if (item.is_regular_file()) {
                e.size = item.file_size();
                e.executable = (item.status().permissions() & fs::perms::owner_exec) != fs::perms::none;
            } else {
                continue;
            }
            entries_.push_back(std::move(e));
            files_.push_back(item.path());
        }
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        return read_file(files_.at(index), limit);
    }

#ifdef _WIN32
    bool knows_executable() const override { return false; }
#endif

private:
    std::vector<fs::path> files_;
};

}  // namespace

std::unique_ptr<Release> open_release(const fs::path& path) {
    if (fs::is_directory(path)) return std::make_unique<Folder>(path);
    if (!fs::exists(path)) throw Damaged("does not exist");
    auto data = read_file(path, UINT64_MAX);
    if (data.size() > 1 && data[0] == 0x1f && data[1] == 0x8b) return open_tar_gz(data);
    return open_zip(std::move(data));
}

}  // namespace rsb
