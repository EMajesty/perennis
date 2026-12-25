#pragma once

#include <perennis/abi.h>
#include <perennis/format.h>
#include <perennis/runtime/container.hpp>
#include <perennis/runtime/memory_arenas.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

/**
 * Platform hooks supplied by Daisy firmware (Cortex-M7 cache coherency,
 * microsecond timer, hardware RNG, logging) or desktop test harness.
 */
struct PlatformHooks {
    void*    user_ctx = nullptr;
    void     (*sync_instruction_cache)(void* ctx, uintptr_t base, size_t size) = nullptr;
    void     (*log)(void* ctx, uint32_t level, const char* msg)                = nullptr;
    uint32_t (*get_time_us)(void* ctx)                                         = nullptr;
    uint32_t (*random_u32)(void* ctx)                                          = nullptr;
};

enum class LoadError : uint8_t {
    Ok = 0,
    StorageError,
    ValidationFailed,
    CreateFailed,
    ActivateFailed,
    OverlayNotConfigured,
    QuiesceTimeout,
    NotFound,
};

const char* LoadErrorToString(LoadError err);

struct LoadedPlugin {
    bool                            loaded          = false;
    PerennisPrxHeader               prx_header{};
    const PerennisPluginDescriptor* descriptor      = nullptr;
    void*                           instance        = nullptr;
    uint32_t                        fini_start      = 0u;
    uint32_t                        fini_end        = 0u;
    uint32_t                        overlay_used    = 0u;
    uint32_t                        load_time_us    = 0u;
    bool                            is_native       = false;
};

struct LoaderMemoryTelemetry {
    uint32_t overlay_used_bytes     = 0u;
    uint32_t overlay_capacity_bytes = 0u;
    size_t   fast_ram_used_bytes    = 0u;
    size_t   fast_ram_peak_bytes    = 0u;
    size_t   fast_ram_capacity_bytes = 0u;
    size_t   sdram_used_bytes       = 0u;
    size_t   sdram_peak_bytes       = 0u;
    size_t   sdram_capacity_bytes   = 0u;
    uint32_t last_load_time_us      = 0u;
};

/**
 * Native fixed-address plugin loader + hardened lifecycle manager.
 */
class PluginLoader {
  public:
    struct Config {
        uint8_t*      overlay_base   = nullptr;
        uint32_t      overlay_size   = 0u;
        uint8_t*      fast_ram_base  = nullptr;
        size_t        fast_ram_size  = 0u;
        uint8_t*      sdram_base     = nullptr;
        size_t        sdram_size     = 0u;
        uint8_t*      io_staging_buf = nullptr; /* Must be 32B-aligned AXI SRAM on Daisy */
        size_t        io_staging_len = 0u;
        OverlayLimits limits{};
        PlatformHooks platform{};
    };

    void Init(const Config& cfg);

    /** Load a native .prx plugin from storage (e.g. SD card) into the fixed overlay */
    LoadError LoadFromStorage(IStorage& storage,
                              const char* path,
                              float sample_rate,
                              uint32_t max_block_size,
                              uint32_t num_channels,
                              ValidationError* out_validation_err = nullptr);

    /** Instantiate an already-linked descriptor (used in desktop tests & built-in fallback) */
    LoadError LoadDirectDescriptor(const PerennisPluginDescriptor* desc,
                                   float sample_rate,
                                   uint32_t max_block_size,
                                   uint32_t num_channels,
                                   ValidationError* out_validation_err = nullptr);

    /** Safely deactivate, destroy, run .fini_array, wipe overlay header, and reclaim arenas */
    void Unload();

    const LoadedPlugin&    Current() const { return current_; }
    bool                   IsLoaded() const { return current_.loaded; }
    const LinearArena&     FastRamArena() const { return fast_arena_; }
    const LinearArena&     SdramArena() const { return sdram_arena_; }
    const PerennisHostApi& HostApi() const { return host_api_; }
    LoaderMemoryTelemetry  MemoryTelemetry() const;

  private:
    static void*    HostAllocFast(void* ctx, size_t bytes, size_t alignment);
    static void*    HostAllocSdram(void* ctx, size_t bytes, size_t alignment);
    static size_t   HostFastAvailable(void* ctx);
    static size_t   HostSdramAvailable(void* ctx);
    static void     HostLog(void* ctx, uint32_t level, const char* msg);
    static uint32_t HostGetTimeUs(void* ctx);
    static uint32_t HostRandomU32(void* ctx);

    bool ValidateInitFiniEntries(uint32_t start, uint32_t end, uint32_t load_start, uint32_t load_end) const;
    void RunInitArray(uint32_t start, uint32_t end);
    void RunFiniArray(uint32_t start, uint32_t end);
    void ScrubOverlayHeader();

    Config          cfg_{};
    LinearArena     fast_arena_{};
    LinearArena     sdram_arena_{};
    PerennisHostApi host_api_{};
    LoadedPlugin    current_{};
    uint32_t        last_load_time_us_ = 0u;
};

} // namespace perennis::runtime
