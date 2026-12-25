#pragma once

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

/**
 * Deterministic, allocation-free bump arena for embedded Fast RAM and SDRAM pools.
 * Memory is zeroed on allocation and reclaimed atomically via Reset() when a
 * plugin is unloaded. Never fragments and never calls heap malloc/free.
 */
class LinearArena {
  public:
    LinearArena() = default;
    LinearArena(uint8_t* base, size_t capacity) { Init(base, capacity); }

    void Init(uint8_t* base, size_t capacity);
    void Reset(size_t reserved_prefix = 0u);

    void* Allocate(size_t bytes, size_t alignment);

    uint8_t* Base() const { return base_; }
    size_t   Capacity() const { return capacity_; }
    size_t   Used() const { return offset_; }
    size_t   Available() const { return capacity_ > offset_ ? (capacity_ - offset_) : 0u; }
    size_t   HighWaterMark() const { return high_water_; }

  private:
    uint8_t* base_       = nullptr;
    size_t   capacity_   = 0u;
    size_t   offset_     = 0u;
    size_t   high_water_ = 0u;
};

} // namespace perennis::runtime
