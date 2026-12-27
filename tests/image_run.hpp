// SPDX-License-Identifier: GPL-3.0-or-later
// Releases with AppImages, made from lists of files.
#pragma once

#include "compare_run.hpp"

inline Data text(const std::string& s) { return {s.begin(), s.end()}; }
inline Options numbers(const std::string& a, const std::string& b, const std::string& name = {}) {
    Options o;
    o.old_version = a, o.new_version = b, o.name = name, o.main = name.empty() ? "none" : "";
    return o;
}

// The files of an AppImage. The first entry is the program in front of it.
struct Image : Release {
    explicit Image(std::vector<ZipItem> items) {
        items.insert(items.begin(), {"AppImage runtime", elf("GLIBC_2.4")});
        inner = open_zip(make_zip(items));
        entries_ = inner->entries();
        entries_[0].opened = true;
        // squashfs stores equal files once.
        for (size_t i = 0; i < items.size(); ++i)
            for (size_t k = 0; k < i && entries_[i].same == no_entry; ++k)
                if (items[k].data == items[i].data && entries_[k].same == no_entry) entries_[i].same = k;
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override { return inner->read(index, limit); }
    std::unique_ptr<Release> inner;
};
inline std::vector<Finding> images(std::vector<ZipItem> a, std::vector<ZipItem> b, const std::string& name = "Tool-1.5.AppImage") {
    Options o = numbers("", "");
    o.name = name;
    return compare(Image(std::move(a)), Image(std::move(b)), o);
}

// Several AppImages in one archive, each with files of its own.
struct Several : Release {
    explicit Several(const std::vector<std::pair<std::string, std::vector<ZipItem>>>& all) {
        std::vector<ZipItem> items;
        for (const auto& [name, files] : all) {
            items.push_back({name, elf("GLIBC_2.4")});
            for (ZipItem f : files) f.name = name + '/' + f.name, items.push_back(f);
        }
        inner = open_zip(make_zip(items));
        entries_ = inner->entries();
        for (Entry& e : entries_)
            for (const auto& [name, files] : all) e.opened |= e.path == name;
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override { return inner->read(index, limit); }
    std::unique_ptr<Release> inner;
};

inline ZipItem linked(const std::string& name, const std::string& to) { return {name, text(to), 0120777}; }
inline std::vector<Finding> archives(const std::vector<std::pair<std::string, std::vector<ZipItem>>>& a, const std::vector<std::pair<std::string, std::vector<ZipItem>>>& b) {
    Options o = numbers("", "");
    return compare(Several(a), Several(b), o);
}
