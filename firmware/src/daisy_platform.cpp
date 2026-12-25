#include "daisy_platform.hpp"

#include <daisy_seed.h>
#include <perennis/memory_map.h>
#include <stm32h7xx.h>

namespace perennis::firmware {

void SyncInstructionCacheCM7(void* /*ctx*/, uintptr_t base, size_t size) {
    if (size == 0u) {
        return;
    }
    const uintptr_t aligned_start = base & ~(static_cast<uintptr_t>(PERENNIS_CACHE_LINE_SIZE) - 1u);
    const uintptr_t end           = base + size;
    const uintptr_t aligned_end   =
        (end + (PERENNIS_CACHE_LINE_SIZE - 1u)) & ~(static_cast<uintptr_t>(PERENNIS_CACHE_LINE_SIZE) - 1u);
    const int32_t dcache_bytes    = static_cast<int32_t>(aligned_end - aligned_start);

    SCB_CleanDCache_by_Addr(reinterpret_cast<uint32_t*>(aligned_start), dcache_bytes);
    __DSB();
    SCB_InvalidateICache();
    __DSB();
    __ISB();
}

namespace {

void DaisyLogHook(void* /*ctx*/, uint32_t level, const char* msg) {
    if (!msg) {
        return;
    }
    const char* tag = "INFO";
    switch (level) {
        case PERENNIS_LOG_ERROR: tag = "ERR "; break;
        case PERENNIS_LOG_WARN:  tag = "WARN"; break;
        case PERENNIS_LOG_DEBUG: tag = "DBG "; break;
        default: break;
    }
    daisy::DaisySeed::PrintLine("[plugin:%s] %s", tag, msg);
}

uint32_t DaisyGetTimeUs(void* /*ctx*/) {
    return daisy::System::GetUs();
}

uint32_t DaisyRandomU32(void* /*ctx*/) {
    return daisy::Random::GetValue();
}

} // namespace

runtime::PlatformHooks MakeDaisyPlatformHooks(void* log_ctx) {
    runtime::PlatformHooks hooks{};
    hooks.user_ctx               = log_ctx;
    hooks.sync_instruction_cache = &SyncInstructionCacheCM7;
    hooks.log                    = &DaisyLogHook;
    hooks.get_time_us            = &DaisyGetTimeUs;
    hooks.random_u32             = &DaisyRandomU32;
    return hooks;
}

} // namespace perennis::firmware
