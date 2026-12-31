// SPDX-License-Identifier: GPL-3.0-or-later
#include "json.hpp"

#include <algorithm>
#include <array>

namespace rsb {
namespace {

// Bytes that belong to one UTF-8 letter, 0 when it is not valid.
size_t letter(const std::string& s, size_t at) {
    const auto byte = [&](size_t i) { return i < s.size() ? static_cast<uint8_t>(s[i]) : uint8_t{0}; };
    const uint8_t first = byte(at);
    if (first < 0x80) return 1;
    const size_t count = first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : 2;
    if (first < 0xc2 || first > 0xf4) return 0;
    for (size_t i = 1; i < count; ++i)
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
    const uint8_t second = byte(at + 1);
    if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second > 0x9f) || (first == 0xf0 && second < 0x90) ||
        (first == 0xf4 && second > 0x8f))
        return 0;
    return count;
}

// File names in a release can hold any byte, a JSON text cannot.
std::string quoted(const std::string& s) {
    static const char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        const size_t count = letter(s, i);
        if (count == 0) {
            out += "\\ufffd";
        } else if (c == '"' || c == '\\') {
            out += '\\', out += c;
        } else if (static_cast<uint8_t>(c) < 32 || c == 127) {
            out += "\\u00", out += digits[c >> 4], out += digits[c & 15];
        } else {
            out.append(s, i, count);
        }
        i += std::max<size_t>(count, 1);
    }
    return out + '"';
}

}  // namespace

std::string to_json(const Report& r) {
    static constexpr std::array<const char*, 5> levels{"lost", "warning", "accepted", "note", "not checked"};
    std::array<size_t, levels.size()> count{};
    for (const Finding& f : r.findings) ++count[static_cast<size_t>(f.level)];
    const bool finished = r.error.empty();

    std::string out = "{\n  \"format\": 1,\n  \"rsstepback\": " + quoted(r.version);
    out += ",\n  \"result\": " + quoted(!finished ? "not finished" : count[0] ? "lost" : count[1] ? "warning" : "nothing lost");
    if (!finished) out += ",\n  \"error\": " + quoted(r.error);
    out += ",\n  \"old\": " + quoted(r.before) + ",\n  \"new\": " + quoted(r.now);
    if (finished) {
        out += ",\n  \"count\": {";
        for (size_t i = 0; i < count.size(); ++i) out += (i ? ", " : "") + quoted(levels[i]) + ": " + std::to_string(count[i]);
        out += "}";
        if (r.packages)
            out += ",\n  \"packages\": {\"compared\": " + std::to_string(r.packages->compared) + ", \"missing\": " + std::to_string(r.packages->missing) +
                   ", \"added\": " + std::to_string(r.packages->added) + "}";
        out += ",\n  \"findings\": [";
        const char* comma = "\n";
        for (const Finding& f : r.findings) {
            out += std::string(comma) + "    {\"level\": " + quoted(levels[static_cast<size_t>(f.level)]);
            out += ", \"check\": " + quoted(f.check);
            if (!f.package.empty()) out += ", \"package\": " + quoted(f.package);
            out += ", \"files\": [" + quoted(f.path);
            for (const std::string& path : f.also) out += ", " + quoted(path);
            out += "], \"old\": " + quoted(f.before) + ", \"new\": " + quoted(f.now);
            if (!f.mentioned.empty()) out += ", \"mentioned\": " + quoted(f.mentioned);
            out += "}";
            comma = ",\n";
        }
        out += r.findings.empty() ? "]" : "\n  ]";
    }
    return out + "\n}\n";
}

}  // namespace rsb
