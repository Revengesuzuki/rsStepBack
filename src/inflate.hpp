// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "bytes.hpp"

namespace rsb {

// Unpacks deflate data and stops once `limit` bytes are out.
std::vector<uint8_t> inflate(Bytes packed, uint64_t limit);

uint32_t crc32(std::span<const uint8_t> data);

}  // namespace rsb
