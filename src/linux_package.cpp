// SPDX-License-Identifier: GPL-3.0-or-later
// Packages for Linux: .deb as described in deb(5), and .rpm of the versions 3, 4 and 6.
#include <algorithm>
#include <map>

#include "inflate.hpp"
#include "release.hpp"

namespace rsb {
namespace {

constexpr uint64_t most = uint64_t{2} << 30;

std::string text_of(std::span<const uint8_t> raw) { return {raw.begin(), raw.end()}; }

std::string trim(const std::string& s) {
    const size_t from = s.find_first_not_of(" \t\r\n");
    return from == std::string::npos ? "" : s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1);
}

std::vector<std::string> split(const std::string& text, char at) {
    std::vector<std::string> out;
    for (size_t from = 0; from <= text.size();) {
        const size_t end = std::min(text.find(at, from), text.size());
        if (const std::string piece = trim(text.substr(from, end - from)); !piece.empty()) out.push_back(piece);
        from = end + 1;
    }
    return out;
}

std::string without_slash(const std::string& path) {
    const size_t from = path.find_first_not_of("./");
    // "/.config" and "./.config" keep the dot of the name.
    if (from == std::string::npos) return "";
    return from && path[from - 1] == '.' ? path.substr(from - 1) : path.substr(from);
}

// Each need is compared with each of the other package, so a small file could ask for a lot of work.
void few(const std::vector<std::string>& needs) {
    if (needs.size() > 20'000) throw Unsupported("asks for more than 20000 other packages");
}

// A .deb is an ar archive with two tar archives, one for dpkg and one with the files.
class Deb : public Release {
public:
    explicit Deb(Bytes file) {
        std::map<std::string, Bytes> members;
        for (uint64_t at = 8; at < file.size();) {
            const std::string head = text_of(file.part(at, 60).raw());
            if (head.substr(58) != "`\n") throw Damaged("unreadable ar header");
            std::string name = trim(head.substr(0, 16));
            if (!name.empty() && name.back() == '/') name.pop_back();
            uint64_t size = 0;
            for (const char c : trim(head.substr(48, 10))) {
                if (c < '0' || c > '9') throw Damaged("impossible number in the ar header");
                size = size * 10 + static_cast<unsigned>(c - '0');
            }
            members.emplace(name, file.part(at + 60, size));
            at += 60 + size + size % 2;
        }
        const auto member = [&](const std::string& start) -> std::pair<std::string, Bytes> {
            for (const auto& [name, data] : members)
                if (name == start || name.starts_with(start + '.')) return {name, data};
            throw Damaged("has no " + start);
        };
        if (!members.contains("debian-binary") || !text_of(members["debian-binary"].raw()).starts_with("2.")) throw Damaged("is not a .deb file of version 2");
        const auto control = open_tar(member("control.tar").second, uint64_t{64} << 20);
        for (size_t i = 0; i < control->entries().size(); ++i) {
            const std::string& name = control->entries()[i].path;
            if (!control->entries()[i].link.empty()) continue;
            const std::string text = text_of(control->read(i));
            if (name == "control")
                fields(text);
            else if (name == "conffiles")
                for (const std::string& line : split(text, '\n')) info_.config.insert(without_slash(line.starts_with("remove-on-upgrade ") ? "" : line));
            else if (name == "preinst" || name == "postinst" || name == "prerm" || name == "postrm")
                info_.scripts[name] = text;
        }
        info_.config.erase("");
        if (info_.name.empty()) throw Damaged("has no name in its control file");
        info_.is_signed = std::any_of(members.begin(), members.end(), [](const auto& m) { return m.first.starts_with("_gpg"); });
        // One that only asks for other packages can have an archive of nothing but zeros.
        const Bytes data = member("data.tar").second;
        if (data.size() < 65536) {
            const auto raw = unpack(data, most);
            if (std::all_of(raw.begin(), raw.end(), [](uint8_t b) { return b == 0; })) return;
        }
        files_ = open_tar(data, most);
        entries_ = files_->entries();
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override { return files_->read(index, limit); }
    void check(size_t index) const override { files_->check(index); }
    const PackageInfo* package() const override { return &info_; }

private:
    void fields(const std::string& text) {
        std::map<std::string, std::string> all;
        std::string key;
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find('\n', at), text.size());
            const std::string line = text.substr(at, end - at);
            at = end + 1;
            if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
                if (!key.empty()) all[key] += line;
            } else if (const size_t colon = line.find(':'); colon != std::string::npos) {
                key = line.substr(0, colon);
                for (char& c : key)
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
                all[key] = line.substr(colon + 1);
            }
        }
        info_.name = trim(all["package"]), info_.version = trim(all["version"]);
        for (const char* field : {"depends", "pre-depends"})
            for (const std::string& one : split(all[field], ',')) info_.needs.push_back(one);
        few(info_.needs);
        for (const char* field : {"provides", "replaces"})
            for (const std::string& one : split(all[field], ',')) info_.replaces.insert(trim(one.substr(0, one.find_first_of(" (:"))));
    }

    std::unique_ptr<Release> files_;
    PackageInfo info_;
};

// The part of an .rpm in front of its files: numbered values, all in one place.
class Header {
public:
    explicit Header(Bytes file, uint64_t at) {
        if (file.u32(at, true) != 0x8eade801) throw Damaged("has no rpm header where one should be");
        const uint64_t count = file.u32(at + 8, true), size = file.u32(at + 12, true);
        if (count > 65536 || size > uint64_t{256} << 20) throw Damaged("rpm header far too long");
        const Bytes list = file.part(at + 16, 16 * count);
        data_ = file.part(at + 16 + 16 * count, size);
        // Each value takes far more memory here than in the file. The largest real lists have some 100000 names.
        for (uint64_t i = 0; i < count; ++i)
            if (const uint32_t type = list.u32(16 * i + 4, true); type != 7 && list.u32(16 * i + 12, true) > 4'000'000) throw Unsupported("has more than 4 million values in one list of its header");
        for (uint64_t i = 0; i < count; ++i) places_[list.u32(16 * i, true)] = {list.u32(16 * i + 4, true), list.u32(16 * i + 8, true), list.u32(16 * i + 12, true)};
        end_ = at + 16 + 16 * count + size;
    }
    uint64_t end() const { return end_; }
    bool has(uint32_t tag) const { return places_.contains(tag); }

    std::vector<std::string> texts(uint32_t tag) const {
        const auto it = places_.find(tag);
        std::vector<std::string> out;
        if (it == places_.end()) return out;
        if (it->second.type != 6 && it->second.type != 8 && it->second.type != 9) throw Damaged("impossible value in the rpm header");
        uint64_t at = it->second.at;
        for (uint32_t i = 0; i < it->second.count; ++i) {
            out.push_back(data_.text(at, size_t{16} << 20));
            at += out.back().size() + 1;
        }
        return out;
    }
    std::string text(uint32_t tag) const {
        const auto all = texts(tag);
        return all.empty() ? "" : all[0];
    }
    std::vector<uint64_t> numbers(uint32_t tag) const {
        const auto it = places_.find(tag);
        std::vector<uint64_t> out;
        if (it == places_.end()) return out;
        const unsigned size = it->second.type == 3 ? 2 : it->second.type == 4 ? 4 : it->second.type == 5 ? 8 : 0;
        if (!size) throw Damaged("impossible value in the rpm header");
        const Bytes all = data_.part(it->second.at, uint64_t{size} * it->second.count);
        for (uint64_t at = 0; at < all.size(); at += size) out.push_back(size == 2 ? all.u16(at, true) : size == 4 ? all.u32(at, true) : all.u64(at, true));
        return out;
    }

private:
    struct Place {
        uint32_t type, at, count;
    };
    uint64_t end_ = 0;
    Bytes data_;
    std::map<uint32_t, Place> places_;
};

class Rpm : public Release {
public:
    explicit Rpm(Bytes file) {
        const Header signature(file, 96);
        const Header h(file, (signature.end() + 7) / 8 * 8);
        info_.rpm = true;
        // DSA, RSA, PGP, GPG and the list that rpm 6 writes.
        for (const uint32_t tag : {267u, 268u, 1002u, 1005u, 278u}) info_.is_signed |= signature.has(tag);
        info_.name = h.text(1000);
        info_.version = h.text(1001) + '-' + h.text(1002);
        if (const auto epoch = h.numbers(1003); !epoch.empty() && epoch[0]) info_.version = std::to_string(epoch[0]) + ':' + info_.version;
        if (info_.name.empty()) throw Damaged("has no name in its header");
        const auto needs = h.texts(1049), versions = h.texts(1050);
        const auto flags = h.numbers(1048);
        std::set<std::string> seen;
        for (size_t i = 0; i < needs.size(); ++i) {
            if (needs[i].starts_with("rpmlib(") || needs[i].starts_with("config(")) continue;
            const uint64_t how = i < flags.size() ? flags[i] : 0;
            std::string one = needs[i];
            if (i < versions.size() && !versions[i].empty()) one += std::string(" (") + (how & 2 ? "<" : "") + (how & 4 ? ">" : "") + (how & 8 ? "=" : "") + ' ' + versions[i] + ')';
            if (seen.insert(one).second) info_.needs.push_back(one);
        }
        few(info_.needs);
        for (const uint32_t tag : {1047u, 1090u})  // provides and obsoletes
            for (const std::string& name : h.texts(tag)) info_.replaces.insert(name);
        for (const auto& [tag, name] : {std::pair{1023u, "%pre"}, {1024u, "%post"}, {1025u, "%preun"}, {1026u, "%postun"}, {1151u, "%pretrans"}, {1152u, "%posttrans"}})
            if (const std::string script = h.text(tag); !script.empty()) info_.scripts[name] = script;
        const auto folders = h.texts(1118), names = h.texts(1117), rights = h.texts(5010);
        const auto places = h.numbers(1116), kinds = h.numbers(1037);
        for (size_t i = 0; i < names.size(); ++i) {
            if (i >= places.size() || places[i] >= folders.size()) throw Damaged("impossible list of files in the rpm header");
            const std::string path = without_slash(folders[places[i]] + names[i]);
            if (i < kinds.size() && kinds[i] & 1) info_.config.insert(path);
            if (i < rights.size() && !rights[i].empty()) info_.rights[path] = rights[i];
            listed_.push_back(path);
        }
        data_ = unpack(file.part(h.end(), file.size() - h.end()), most);
        files(h);
    }
    std::vector<uint8_t> read(size_t index, uint64_t limit) const override {
        const auto& [at, size] = places_.at(index);
        const auto raw = Bytes(data_).part(at, std::min(limit, size)).raw();
        return {raw.begin(), raw.end()};
    }
    const PackageInfo* package() const override { return &info_; }

private:
    // The files are a cpio archive in the form "newc".
    void files(const Header& h) {
        const Bytes d(data_);
        if (h.text(1124) != "cpio" && !h.text(1124).empty()) throw Unsupported("is an .rpm with files in the format " + h.text(1124).substr(0, 20));
        std::map<uint64_t, std::vector<size_t>> empty;  // hard links: only the last name has the content
        // rpm 6 leaves out what its header has already, and only writes the number of the file.
        const auto modes = h.numbers(1030), sizes = h.numbers(h.has(5008) ? 5008 : 1028), nodes = h.numbers(1096);
        std::map<uint64_t, uint64_t> names;  // of one file, that are still to come
        for (size_t i = 0; i < nodes.size() && i < modes.size(); ++i)
            if ((modes[i] >> 12 & 15) == 8) ++names[nodes[i]];
        std::map<uint64_t, uint64_t> linked = names;
        for (uint64_t at = 0;;) {
            const std::string magic = text_of(d.part(at, 6).raw());
            const bool brief = magic == "07070X";
            if (!brief && magic != "070701" && magic != "070702") throw Damaged("unreadable list of files in the .rpm");
            const auto number = [&](unsigned i) {
                uint64_t v = 0;
                for (const char c : text_of(d.part(at + 6 + 8 * i, 8).raw())) {
                    const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (digit < 0) throw Damaged("impossible number in the .rpm");
                    v = v << 4 | static_cast<unsigned>(digit);
                }
                return v;
            };
            uint64_t node = number(0), mode, links, size, start;
            std::string name;
            if (brief) {
                const uint64_t i = node;
                if (i >= listed_.size() || i >= modes.size() || i >= sizes.size() || i >= nodes.size()) throw Damaged("impossible number in the .rpm");
                node = nodes[i], mode = modes[i] & 0xffff, name = listed_[i], start = at + 16;
                links = mode >> 12 == 8 ? linked[node] : 1;
                const bool last = mode >> 12 != 8 || !names[node] || --names[node] == 0;
                size = last && (mode >> 12 == 8 || mode >> 12 == 10) ? sizes[i] : 0;
            } else {
                mode = number(1), links = number(4), size = number(6);
                const uint64_t letters = number(11);
                if (!letters || letters > 4097) throw Damaged("name far too long");
                name = d.text(at + 110), start = (at + 110 + letters + 3) / 4 * 4;
            }
            if (name == "TRAILER!!!") break;
            if (!d.has(start, size)) throw Damaged("ends too early");
            at = (start + size + 3) / 4 * 4;
            const uint64_t kind = mode >> 12;
            if (kind != 8 && kind != 10) continue;  // folders and devices
            Entry e{without_slash(name), size, {}, (mode & 0111) != 0};
            e.raised = (mode & 06000) != 0;
            if (kind == 10) {
                e.link = text_of(d.part(start, size).raw()), e.size = 0;
                if (e.link.empty()) throw Damaged("link without a target");
            }
            count(e, e.size);
            entries_.push_back(e), places_.emplace_back(start, e.size);
            if (kind != 8 || links < 2) continue;
            empty[node].push_back(entries_.size() - 1);
            if (!size) continue;
            const size_t first = empty[node][0];
            for (const size_t i : empty[node]) {
                entries_[i].size = size, places_[i] = {start, size};
                if (i != first) entries_[i].same = first;
            }
            empty.erase(node);
        }
    }

    std::vector<uint8_t> data_;
    std::vector<std::pair<uint64_t, uint64_t>> places_;
    PackageInfo info_;
    std::vector<std::string> listed_;  // the names in the header
};

}  // namespace

bool linux_package(Bytes start) {
    if (start.has(0, 8) && text_of(start.part(0, 8).raw()) == "!<arch>\n") return start.has(8, 13) && text_of(start.part(8, 13).raw()) == "debian-binary";
    return start.has(0, 4) && start.u32(0, true) == 0xedabeedb;
}

std::unique_ptr<Release> open_linux_package(Bytes file) {
    if (file.u8(0) == '!') return std::make_unique<Deb>(file);
    return std::make_unique<Rpm>(file);
}

}  // namespace rsb
