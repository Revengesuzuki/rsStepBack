// SPDX-License-Identifier: GPL-3.0-or-later
// Small .deb and .rpm files, as dpkg and rpm would write them.
#pragma once

#include <map>

#include "samples.hpp"

struct PackedFile {
    std::string path;  // without the first slash
    Data data;
    unsigned mode = 0644;
    std::string link = {};
    unsigned node = 0;  // the same for two names of one file
};

struct PackageOptions {
    std::string name = "tool", version = "1.4.0-1";
    std::vector<std::string> needs;  // "libssl3 (>= 3.0)" or for rpm "libssl.so.3()(64bit)"
    std::vector<std::string> replaces;
    std::map<std::string, std::string> scripts;  // postinst or %post
    std::vector<std::string> config;
    std::map<std::string, std::string> rights;  // rpm only
    std::vector<PackedFile> files;
    bool is_signed = false, packed = true;
};

inline Data bytes_of(const std::string& s) { return {s.begin(), s.end()}; }

inline Data make_ar(const std::vector<std::pair<std::string, Data>>& members) {
    Data out = bytes_of("!<arch>\n");
    for (const auto& [name, data] : members) {
        std::string head = name;
        head.resize(48, ' ');
        head += std::to_string(data.size());
        head.resize(58, ' ');
        head += "`\n";
        out.insert(out.end(), head.begin(), head.end());
        out.insert(out.end(), data.begin(), data.end());
        if (data.size() % 2) out.push_back('\n');
    }
    return out;
}

inline Data make_deb(const PackageOptions& o) {
    const auto join = [](const std::vector<std::string>& all, const char* between) {
        std::string out;
        for (const std::string& one : all) out += (out.empty() ? "" : between) + one;
        return out;
    };
    std::string control = "Package: " + o.name + "\nVersion: " + o.version + "\nArchitecture: amd64\n";
    if (!o.needs.empty()) control += "Depends: " + join(o.needs, ", ") + '\n';
    if (!o.replaces.empty()) control += "Replaces: " + join(o.replaces, ", ") + '\n';
    control += "Description: a tool\n Depends: is only a word here\n";
    std::vector<TarItem> info{{"./", {}, '5'}, {"./control", bytes_of(control)}}, files{{"./", {}, '5'}};
    for (const auto& [name, text] : o.scripts) info.push_back({"./" + name, bytes_of(text), '0', "", 0755});
    std::string config;
    for (const std::string& path : o.config) config += '/' + path + '\n';
    if (!config.empty()) info.push_back({"./conffiles", bytes_of(config)});
    for (const PackedFile& f : o.files) files.push_back({"./" + f.path, f.data, f.link.empty() ? '0' : '2', f.link, f.mode});
    std::vector<std::pair<std::string, Data>> members{{"debian-binary", bytes_of("2.0\n")}};
    for (const auto& [part, items] : {std::pair{"control.tar", &info}, {"data.tar", &files}})
        members.push_back(o.packed ? std::pair{part + std::string(".gz"), make_gz(make_tar(*items))} : std::pair{std::string(part), make_tar(*items)});
    if (o.is_signed) members.push_back({"_gpgorigin", bytes_of("signature")});
    return make_ar(members);
}

// One header of an .rpm. The kinds: 4 numbers with 32 bits, 6 a text, 8 a list of texts.
class RpmHeader {
public:
    void texts(uint32_t tag, const std::vector<std::string>& all, uint32_t kind = 8) {
        if (all.empty()) return;
        entry(tag, kind, all.size());
        for (const std::string& one : all) data_.insert(data_.end(), one.c_str(), one.c_str() + one.size() + 1);
    }
    void text(uint32_t tag, const std::string& one) { texts(tag, {one}, 6); }
    void numbers(uint32_t tag, const std::vector<uint32_t>& all) {
        if (all.empty()) return;
        data_.resize((data_.size() + 3) / 4 * 4);
        entry(tag, 4, all.size());
        for (const uint32_t v : all) big(data_, v);
    }
    Data done() const {
        Data out{0x8e, 0xad, 0xe8, 1, 0, 0, 0, 0};
        big(out, static_cast<uint32_t>(list_.size() / 16)), big(out, static_cast<uint32_t>(data_.size()));
        out.insert(out.end(), list_.begin(), list_.end());
        out.insert(out.end(), data_.begin(), data_.end());
        return out;
    }

private:
    static void big(Data& to, uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) to.push_back(static_cast<uint8_t>(v >> shift));
    }
    void entry(uint32_t tag, uint32_t kind, size_t count) {
        for (const uint32_t v : {tag, kind, static_cast<uint32_t>(data_.size()), static_cast<uint32_t>(count)}) big(list_, v);
    }
    Data list_, data_;
};

struct CpioItem {
    std::string name;
    Data data;
    unsigned mode = 0100644, node = 1, links = 1;
};

inline Data make_cpio(std::vector<CpioItem> items) {
    items.push_back({"TRAILER!!!", {}, 0, 0, 1});
    Data out;
    for (const CpioItem& f : items) {
        std::string head = "070701";
        const size_t size = f.data.size(), letters = f.name.size() + 1;
        for (const size_t v : {size_t{f.node}, size_t{f.mode}, size_t{0}, size_t{0}, size_t{f.links}, size_t{0}, size, size_t{0}, size_t{0}, size_t{0}, size_t{0}, letters, size_t{0}})
            for (int shift = 28; shift >= 0; shift -= 4) head += "0123456789abcdef"[v >> shift & 15];
        head += f.name + '\0';
        out.insert(out.end(), head.begin(), head.end());
        out.resize((out.size() + 3) / 4 * 4);
        out.insert(out.end(), f.data.begin(), f.data.end());
        out.resize((out.size() + 3) / 4 * 4);
    }
    return out;
}

// An .rpm with any other content, which `files` only describes.
inline Data make_rpm(const PackageOptions& o, const Data& content, const std::string& format = "cpio") {
    static const std::map<std::string, uint32_t> scripts{{"%pre", 1023}, {"%post", 1024}, {"%preun", 1025}, {"%postun", 1026}, {"%pretrans", 1151}, {"%posttrans", 1152}};
    RpmHeader sums, h;
    sums.numbers(1000, {1});
    if (o.is_signed) sums.text(268, "signature");
    std::string version = o.version;
    if (const size_t colon = version.find(':'); colon != std::string::npos) h.numbers(1003, {static_cast<uint32_t>(std::stoul(version))}), version.erase(0, colon + 1);
    h.text(1000, o.name), h.text(1001, version.substr(0, version.rfind('-'))), h.text(1002, version.substr(version.rfind('-') + 1));
    h.text(1124, format);
    std::vector<std::string> needs, versions, folders, names, rights;
    std::vector<uint32_t> how, places, kinds;
    for (const std::string& need : o.needs) {
        const size_t from = need.find(" (>= ");
        needs.push_back(need.substr(0, from));
        versions.push_back(from == std::string::npos ? "" : need.substr(from + 5, need.size() - from - 6));
        how.push_back(from == std::string::npos ? 0 : 12);
    }
    h.numbers(1048, how), h.texts(1049, needs), h.texts(1050, versions), h.texts(1090, o.replaces);
    for (const auto& [name, text] : o.scripts) h.text(scripts.at(name), text);
    for (const PackedFile& f : o.files) {
        const std::string path = '/' + f.path;
        folders.push_back(path.substr(0, path.rfind('/') + 1)), names.push_back(path.substr(path.rfind('/') + 1));
        places.push_back(static_cast<uint32_t>(places.size()));
        kinds.push_back(std::find(o.config.begin(), o.config.end(), f.path) != o.config.end());
        const auto it = o.rights.find(f.path);
        rights.push_back(it == o.rights.end() ? "" : it->second);
    }
    h.texts(1118, folders), h.texts(1117, names), h.numbers(1116, places), h.numbers(1037, kinds);
    if (!o.rights.empty()) h.texts(5010, rights);
    std::vector<uint32_t> modes, sizes, nodes;
    for (const PackedFile& f : o.files) {
        modes.push_back((f.link.empty() ? 0100000u : 0120000u) | f.mode), sizes.push_back(static_cast<uint32_t>(f.link.empty() ? f.data.size() : f.link.size()));
        nodes.push_back(f.node ? f.node : 1000 + static_cast<uint32_t>(nodes.size()));
    }
    h.numbers(1028, sizes), h.numbers(1030, modes), h.numbers(1096, nodes);
    Data out{0xed, 0xab, 0xee, 0xdb, 3, 0};
    out.resize(96);
    const auto add = [&](const Data& part) { out.insert(out.end(), part.begin(), part.end()); };
    add(sums.done());
    out.resize((out.size() + 7) / 8 * 8);
    add(h.done()), add(content);
    return out;
}

inline Data make_rpm(const PackageOptions& o) {
    std::vector<CpioItem> items;
    unsigned node = 0;
    for (const PackedFile& f : o.files) items.push_back({"./" + f.path, f.link.empty() ? f.data : bytes_of(f.link), (f.link.empty() ? 0100000u : 0120000u) | f.mode, ++node});
    return make_rpm(o, o.packed ? make_gz(make_cpio(items)) : make_cpio(items));
}

// As rpm 6 writes it: only the number of each file in front of its content.
inline Data make_brief_rpm(const PackageOptions& o) {
    Data out;
    for (size_t i = 0; i < o.files.size(); ++i) {
        const PackedFile& f = o.files[i];
        std::string head = "07070X";
        for (int shift = 28; shift >= 0; shift -= 4) head += "0123456789abcdef"[i >> shift & 15];
        head.resize(16);
        const Data content = f.link.empty() ? f.data : bytes_of(f.link);
        const bool last = !f.node || std::none_of(o.files.begin() + static_cast<std::ptrdiff_t>(i) + 1, o.files.end(), [&](const PackedFile& g) { return g.node == f.node; });
        out.insert(out.end(), head.begin(), head.end());
        if (last) out.insert(out.end(), content.begin(), content.end());
        out.resize((out.size() + 3) / 4 * 4);
    }
    const Data end = make_cpio({});
    out.insert(out.end(), end.begin(), end.end());
    return make_rpm(o, make_gz(out));
}
