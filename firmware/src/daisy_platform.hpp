#pragma once

#include <perennis/runtime/plugin_loader.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::firmware {

/**
 * Cortex-M7 instruction/data cache coherency barrier after writing native
 * executable plugin code into the fixed AXI SRAM overlay.
 *
 * Aligns address down to 32-byte cache line boundary, cleans D-Cache over the
 * modified range, executes DSB, invalidates I-Cache, and executes DSB + ISB.
 */
void SyncInstructionCacheCM7(void* ctx, uintptr_t base, size_t size);

/** Platform hooks wiring libDaisy System timers, hardware RNG, and USB serial logging */
runtime::PlatformHooks MakeDaisyPlatformHooks(void* log_ctx = nullptr);

} // namespace perennis::firmware
