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

// A file without content can claim any size, and all of `most` would go into memory.
std::vector<uint8_t> read_file(const fs::path& path, uint64_t limit, uint64_t most) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Damaged("cannot be opened");
    const uint64_t size = std::min<uint64_t>(fs::file_size(path), limit);
    if (size > most) throw Unsupported("larger than " + std::to_string(most >> 20) + " MB");
    std::vector<uint8_t> out(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (static_cast<uint64_t>(in.gcount()) != size) throw Damaged("cannot be read to the end");
    return out;
}

class Folder : public Release {
public:
    explicit Folder(const fs::path& root) {
        // Every file system lists them in another order, and the output should not depend on that.
        std::map<std::string, fs::directory_entry> items;
        for (const auto& item : fs::recursive_directory_iterator(root)) items.emplace(utf8(item.path().lexically_relative(root)), item);
        for (const auto& [name, item] : items) {
            Entry e{name, 0, {}, false};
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
        // A link holds its target, as in an archive. It can lead to a folder, out of the release or to a pipe.
        if (const std::string& link = entries_.at(index).link; !link.empty())
            return {link.begin(), link.begin() + static_cast<std::ptrdiff_t>(std::min<uint64_t>(limit, link.size()))};
        return read_file(files_.at(index), limit, uint64_t{2} << 30);  // as in a zip file
    }

#ifdef _WIN32
    bool knows_executable() const override { return false; }
#endif

private:
    std::vector<fs::path> files_;
};

class Single : public Release {
public:
    Single(const std::string& name, std::vector<uint8_t> data, const std::string& problem = {}) : data_(std::move(data)) {
        entries_.push_back({name, data_.size(), {}, true});  // a download has no permissions yet
        entries_[0].problem = problem;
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
                if (auto image = inside(i, entries_.back())) {
                    images_.push_back(std::move(image));
                    opened[at] = images_.back().get();
                    add(*images_.back(), e.path + '/', at + 1);
                }
            } else if (const auto first = opened.find(e.same); first != opened.end()) {
                add(*first->second, e.path + '/', e.same + 1);
            } else {
                entries_[at].problem = entries_[e.same].problem, entries_[at].broken = entries_[e.same].broken;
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
    const PackageInfo* package() const override { return outer_->package(); }

private:
    std::unique_ptr<Release> inside(size_t index, Entry& e) const {
        std::vector<uint8_t> data;
        std::optional<uint64_t> at;
        try {
            const auto start = outer_->read(index, 64);
            if (start.size() < 64 || Bytes(start).u32(0) != 0x464c457f) return nullptr;
            data = outer_->read(index);
            at = find_image(Bytes(data));
            if (!at && is_appimage(Bytes(data))) e.problem = "not a squashfs image";
        } catch (const Damaged&) {  // the file itself is listed as not checked
        }
        if (at) try {
                return open_squashfs(std::move(data), *at);
            } catch (const Unsupported& problem) {
                e.problem = problem.what();
            } catch (const Damaged& problem) {
                e.problem = problem.what(), e.broken = true;
            }
        return nullptr;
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
    constexpr uint64_t most = uint64_t{4} << 30;
    auto data = read_file(path, UINT64_MAX, most);
    std::string problem = is_appimage(Bytes(data)) ? "not a squashfs image" : "";
    if (const auto at = find_image(Bytes(data))) {
        std::vector<uint8_t> start(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(*at));
        try {
            return std::make_unique<Images>(std::make_unique<Single>("AppImage runtime", std::move(start)),
                                            open_squashfs(std::move(data), *at));
        } catch (const Unsupported& unsupported) {
            data = read_file(path, UINT64_MAX, most), problem = unsupported.what();  // only the program in front can be compared
        }
    }
    if (looks_like_binary(Bytes(data))) {
        return std::make_unique<Single>(problem.empty() ? utf8(path.filename()) : "AppImage runtime", std::move(data), problem);
    }
    if (linux_package(Bytes(data))) return open_images(open_linux_package(Bytes(data)));
    return open_images(packed_tar(Bytes(data)) ? open_tar(Bytes(data)) : open_zip(std::move(data)));
}

}  // namespace rsb
