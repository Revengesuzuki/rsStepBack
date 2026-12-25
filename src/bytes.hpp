// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>

namespace rsb {

// Thrown when a file says it is something and then does not hold together.
struct Damaged : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Nothing wrong with the file, but this program cannot read it.
struct Unsupported : Damaged {
    using Damaged::Damaged;
};

// Read-only view of a file. Every read is checked against the end.
class Bytes {
public:
    Bytes() = default;
    explicit Bytes(std::span<const uint8_t> data) : data_(data) {}

    uint64_t size() const { return data_.size(); }
    bool has(uint64_t at, uint64_t count) const { return at <= size() && count <= size() - at; }

    Bytes part(uint64_t at, uint64_t count) const {
        need(at, count);
        return Bytes(data_.subspan(static_cast<size_t>(at), static_cast<size_t>(count)));
    }

    uint8_t u8(uint64_t at) const { return static_cast<uint8_t>(number(at, 1, false)); }
    uint16_t u16(uint64_t at, bool big = false) const { return static_cast<uint16_t>(number(at, 2, big)); }
    uint32_t u32(uint64_t at, bool big = false) const { return static_cast<uint32_t>(number(at, 4, big)); }
    uint64_t u64(uint64_t at, bool big = false) const { return number(at, 8, big); }

    // Zero-terminated text. Names in real files are far below the limit.
    std::string text(uint64_t at, size_t limit = 4096) const {
        std::string out;
        for (;; ++at) {
            const uint8_t c = u8(at);
            if (c == 0) return out;
            if (out.size() == limit) throw Damaged("name without an end");
            out += static_cast<char>(c);
        }
    }

    std::span<const uint8_t> raw() const { return data_; }

private:
    void need(uint64_t at, uint64_t count) const {
        if (!has(at, count)) throw Damaged("ends too early");
    }
    uint64_t number(uint64_t at, unsigned count, bool big) const {
        need(at, count);
        uint64_t v = 0;
        for (unsigned i = 0; i < count; ++i) {
            const uint64_t b = data_[static_cast<size_t>(at + i)];
            v |= b << (8 * (big ? count - 1 - i : i));
        }
        return v;
    }

    std::span<const uint8_t> data_;
};

}  // namespace rsb
