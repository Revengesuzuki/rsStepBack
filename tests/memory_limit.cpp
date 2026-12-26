// SPDX-License-Identifier: GPL-3.0-or-later
// A file of its own: a compiler that sees both sides may assume that nobody looks at
// the bytes in front of a piece.
#include <cstdint>
#include <cstdlib>
#include <new>

#include "memory_limit.hpp"

size_t memory_in_use = 0, memory_highest = 0, memory_limit = SIZE_MAX;
static constexpr size_t head = 16;  // in front of every piece, for its size

void* operator new(size_t size) {
    if (size > memory_limit || memory_in_use > memory_limit - size) throw std::bad_alloc();
    void* const piece = std::malloc(size + head);
    if (!piece) throw std::bad_alloc();
    *static_cast<size_t*>(piece) = size;
    memory_in_use += size;
    if (memory_in_use > memory_highest) memory_highest = memory_in_use;
    return static_cast<char*>(piece) + head;
}
void operator delete(void* p) noexcept {
    if (!p) return;
    void* const piece = static_cast<char*>(p) - head;
    memory_in_use -= *static_cast<size_t*>(piece);
    std::free(piece);
}
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void* operator new(size_t size, const std::nothrow_t&) noexcept {
    try {
        return operator new(size);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
void operator delete(void* p, const std::nothrow_t&) noexcept { operator delete(p); }
void* operator new[](size_t size) { return operator new(size); }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }
