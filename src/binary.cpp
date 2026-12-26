// SPDX-License-Identifier: GPL-3.0-or-later
#include "binary.hpp"

namespace rsb {

std::string to_string(const Version& v) {
    std::string out;
    for (const uint64_t part : v) out += (out.empty() ? "" : ".") + std::to_string(part);
    return out;
}

std::optional<Version> parse_version(const std::string& text) {
    Version v;
    uint64_t part = 0;
    bool digit = false;
    for (const char c : text) {
        if (c >= '0' && c <= '9') {
            // Some versions hold a date and a time, as in 2.3.202505282324.
            if (part > UINT64_MAX / 10 - 1) return std::nullopt;
            part = part * 10 + static_cast<unsigned>(c - '0');
            digit = true;
        } else if (c == '.' && digit) {
            v.push_back(part);
            part = 0;
            digit = false;
        } else {
            return std::nullopt;
        }
    }
    if (!digit) return std::nullopt;
    v.push_back(part);
    return v;
}

namespace {

bool is_fat(uint32_t big) { return big == 0xcafebabe || big == 0xcafebabf; }
bool is_macho(uint32_t little) {
    return little == 0xfeedface || little == 0xfeedfacf || little == 0xcefaedfe || little == 0xcffaedfe;
}

}  // namespace

bool looks_like_binary(Bytes b) {
    if (b.size() < 4) return false;
    const uint32_t magic = b.u32(0);
    return (magic & 0xffff) == 0x5a4d || magic == 0x464c457f || is_macho(magic) || is_fat(b.u32(0, true));
}

Binary read_binary(Bytes file, bool look_inside) {
    Binary out;
    if (!looks_like_binary(file)) return out;
    const uint32_t magic = file.u32(0);
    if ((magic & 0xffff) == 0x5a4d) {
        if (file.size() < 0x40) return out;
        const uint32_t header = file.u32(0x3c);
        // DOS programs also start with MZ and may keep other data at 0x3c. Their
        // relocations then start before 0x40.
        if (!file.has(header, 4)) {
            if (file.u16(0x18) < 0x40) return out;
            throw Damaged("MZ file without a readable PE header");
        }
        if (file.u32(header) == 0x4550) read_pe(file, header, out);
    } else if (magic == 0x464c457f) {
        read_elf(file, out);
    } else {
        read_macho(file, out);
    }
    if (look_inside && out.format != Format::none) read_packed(file, out);
    return out;
}

}  // namespace rsb
