#include <perennis/runtime/memory_arenas.hpp>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace perennis::runtime;

int main() {
    alignas(64) uint8_t backing[1024];
    std::memset(backing, 0xAA, sizeof(backing));

    LinearArena arena(backing, sizeof(backing));
    assert(arena.Capacity() == 1024u);
    assert(arena.Used() == 0u);
    assert(arena.Available() == 1024u);

    // Allocation must be zero-initialized and aligned
    uint8_t* p1 = static_cast<uint8_t*>(arena.Allocate(13u, 4u));
    assert(p1 != nullptr);
    assert((reinterpret_cast<uintptr_t>(p1) & 3u) == 0u);
    for (size_t i = 0; i < 13u; ++i) {
        assert(p1[i] == 0u);
    }

    // 32-byte cache-line alignment check
    uint8_t* p2 = static_cast<uint8_t*>(arena.Allocate(64u, 32u));
    assert(p2 != nullptr);
    assert((reinterpret_cast<uintptr_t>(p2) & 31u) == 0u);

    // OOM protection (must return nullptr without corrupting offset)
    const size_t used_before = arena.Used();
    assert(arena.Allocate(2048u, 32u) == nullptr);
    assert(arena.Used() == used_before);

    // Reset with reserved prefix (simulating static .sdram_bss reservation)
    arena.Reset(128u);
    assert(arena.Used() == 128u);
    assert(arena.Available() == 896u);

    uint8_t* p3 = static_cast<uint8_t*>(arena.Allocate(64u, 32u));
    assert(p3 == backing + 128u);

    // Full reset reclaims everything
    arena.Reset(0u);
    assert(arena.Used() == 0u);
    assert(arena.Available() == 1024u);

    std::printf("test_memory_arenas: PASS\n");
    return 0;
}
