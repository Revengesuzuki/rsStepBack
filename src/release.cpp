// SPDX-License-Identifier: GPL-3.0-or-later
#include "release.hpp"

#include <algorithm>
#include <fstream>
#include <map>

#include "binary.hpp"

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

class Single : public Release {
public:
    Single(const std::string& name, std::vector<uint8_t> data) : data_(std::move(data)) {
        entries_.push_back({name, data_.size(), {}, true});  // a download has no permissions yet
    }
    std::vector<uint8_t> read(size_t, uint64_t limit) const override {
        return {data_.begin(), data_.begin() + static_cast<std::ptrdiff_t>(std::min<uint64_t>(limit, data_.size()))};
    }

private:
    std::vector<uint8_t> data_;
};

class Images : public Release {
public:
    explicit Images(std::unique_ptr<Release> outer) : outer_(std::move(outer)) {
        std::vector<size_t> here;  // where each entry of `outer` is now
        std::map<size_t, const Release*> opened;
        for (size_t i = 0; i < outer_->entries().size(); ++i) {
            Entry e = outer_->entries()[i];
            const bool copy = e.same != no_entry;
            if (copy) e.same = here[e.same];
            const size_t at = entries_.size();
            here.push_back(at);
            entries_.push_back(e);
            places_.emplace_back(outer_.get(), i);
            if (!copy) {
                if (auto image = inside(i)) {
                    images_.push_back(std::move(image));
                    opened[at] = images_.back().get();
                    add(*images_.back(), e.path + '/', at + 1);
                }
            } else if (const auto first = opened.find(e.same); first != opened.end()) {
                add(*first->second, e.path + '/', e.same + 1);
            }
        }
    }
    // An AppImage on its own. What comes before the image starts the program.
    Images(std::unique_ptr<Release> start, std::unique_ptr<Release> image) : outer_(std::move(start)) {
        entries_ = outer_->entries();
        places_.emplace_back(outer_.get(), 0);
        images_.push_back(std::move(image));
        add(*images_.back(), "", 1);
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        const auto& [release, place] = places_.at(index);
        return release->read(place, limit);
    }
    void check(size_t index) const override {
        const auto& [release, place] = places_.at(index);
        release->check(place);
    }
    bool knows_executable() const override { return outer_->knows_executable(); }

private:
    std::unique_ptr<Release> inside(size_t index) const {
        try {
            const auto start = outer_->read(index, 64);
            if (start.size() < 64 || Bytes(start).u32(0) != 0x464c457f) return nullptr;
            auto data = outer_->read(index);
            const auto at = find_image(Bytes(data));
            return at ? open_squashfs(std::move(data), *at) : nullptr;
        } catch (const Damaged&) {
            return nullptr;  // the file itself is listed as not checked
        }
    }
    // The files of the image that `first` and the following entries stand for, which are these
    // or the ones of an AppImage with the same content.
    void add(const Release& image, const std::string& folder, size_t first) {
        entries_.back().opened = true;
        const bool copy = first != entries_.size();
        for (size_t i = 0; i < image.entries().size(); ++i) {
            Entry e = image.entries()[i];
            e.path.insert(0, folder);
            if (e.same != no_entry)
                e.same += first;
            else if (copy)
                e.same = first + i;
            count(e, e.link.empty() ? e.size : 0);
            entries_.push_back(std::move(e));
            places_.emplace_back(&image, i);
        }
    }

    std::unique_ptr<Release> outer_;
    std::vector<std::unique_ptr<Release>> images_;
    std::vector<std::pair<const Release*, size_t>> places_;
};

}  // namespace

std::unique_ptr<Release> open_images(std::unique_ptr<Release> release) {
    return std::make_unique<Images>(std::move(release));
}

std::unique_ptr<Release> open_release(const fs::path& path) {
    if (fs::is_directory(path)) return open_images(std::make_unique<Folder>(path));
    if (!fs::exists(path)) throw Damaged("does not exist");
    if (!fs::is_regular_file(path)) throw Damaged("neither a folder nor a regular file");
    auto data = read_file(path, UINT64_MAX);
    if (const auto at = find_image(Bytes(data))) {
        std::vector<uint8_t> start(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(*at));
        try {
            return std::make_unique<Images>(std::make_unique<Single>("AppImage runtime", std::move(start)),
                                            open_squashfs(std::move(data), *at));
        } catch (const Unsupported&) {
            data = read_file(path, UINT64_MAX);  // only the program in front can be compared
        }
    }
    if (looks_like_binary(Bytes(data))) {
        const bool image = data.size() > 10 && data[8] == 'A' && data[9] == 'I';
        return std::make_unique<Single>(image ? "AppImage runtime" : utf8(path.filename()), std::move(data));
    }
    return open_images(packed_tar(Bytes(data)) ? open_tar(data) : open_zip(std::move(data)));
}

}  // namespace rsb
