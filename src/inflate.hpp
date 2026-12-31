// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "bytes.hpp"

namespace rsb {

// Unpacks deflate data and stops once `limit` bytes are out. `used` gets the
// packed bytes read so far.
std::vector<uint8_t> inflate(Bytes packed, uint64_t limit, uint64_t* used = nullptr);

// Whole files, checked to the end. Damaged when they hold more than `limit` bytes.
std::vector<uint8_t> unxz(Bytes file, uint64_t limit);
std::vector<uint8_t> unzstd(Bytes file, uint64_t limit);
std::vector<uint8_t> bunzip2(Bytes file, uint64_t limit);
std::vector<uint8_t> unzlib(Bytes packed, uint64_t limit);  // what follows it is ignored

uint32_t crc32(std::span<const uint8_t> data);

}  // namespace rsb
