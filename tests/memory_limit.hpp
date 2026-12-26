// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

// Counts what the program holds. `new` fails above the limit, as if the machine had no more.
extern size_t memory_in_use, memory_highest, memory_limit;
