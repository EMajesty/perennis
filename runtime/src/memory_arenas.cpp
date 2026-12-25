#include <perennis/runtime/memory_arenas.hpp>

#include <cstring>

namespace perennis::runtime {

namespace {

size_t AlignUp(size_t value, size_t alignment) {
    if (alignment <= 1u) {
        return value;
    }
    const size_t mask = alignment - 1u;
    if ((alignment & mask) == 0u) {
        return (value + mask) & ~mask;
    }
    const size_t rem = value % alignment;
    return rem == 0u ? value : (value + (alignment - rem));
}

} // namespace

void LinearArena::Init(uint8_t* base, size_t capacity) {
    base_       = base;
    capacity_   = base ? capacity : 0u;
    offset_     = 0u;
    high_water_ = 0u;
}

void LinearArena::Reset(size_t reserved_prefix) {
    offset_     = reserved_prefix <= capacity_ ? reserved_prefix : capacity_;
    high_water_ = offset_;
}

void* LinearArena::Allocate(size_t bytes, size_t alignment) {
    if (!base_ || bytes == 0u) {
        return nullptr;
    }
    const size_t align = alignment < 4u ? 4u : alignment;

    const uintptr_t base_addr    = reinterpret_cast<uintptr_t>(base_);
    const uintptr_t current_addr = base_addr + offset_;
    const uintptr_t aligned_addr = static_cast<uintptr_t>(AlignUp(static_cast<size_t>(current_addr), align));
    const size_t    new_start    = static_cast<size_t>(aligned_addr - base_addr);

    if (new_start > capacity_ || bytes > (capacity_ - new_start)) {
        return nullptr;
    }

    uint8_t* ptr = base_ + new_start;
    std::memset(ptr, 0, bytes);

    offset_ = new_start + bytes;
    if (offset_ > high_water_) {
        high_water_ = offset_;
    }
    return ptr;
}

} // namespace perennis::runtime
