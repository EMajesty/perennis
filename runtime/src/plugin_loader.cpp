#include <perennis/runtime/plugin_loader.hpp>
#include <perennis/runtime/crc32.h>

#include <cstring>

namespace perennis::runtime {

namespace {

size_t AlignUp32(size_t v) {
    return (v + (PERENNIS_CACHE_LINE_SIZE - 1u)) & ~(static_cast<size_t>(PERENNIS_CACHE_LINE_SIZE) - 1u);
}

using InitFiniFn = void (*)(void);

} // namespace

void PluginLoader::Init(const Config& cfg) {
    Unload();
    cfg_ = cfg;
    fast_arena_.Init(cfg_.fast_ram_base, cfg_.fast_ram_size);
    sdram_arena_.Init(cfg_.sdram_base, cfg_.sdram_size);

    host_api_.abi_version        = PERENNIS_ABI_VERSION;
    host_api_.struct_size        = sizeof(PerennisHostApi);
    host_api_.host_context       = this;
    host_api_.alloc_fast         = &PluginLoader::HostAllocFast;
    host_api_.alloc_sdram        = &PluginLoader::HostAllocSdram;
    host_api_.fast_ram_available = &PluginLoader::HostFastAvailable;
    host_api_.sdram_available    = &PluginLoader::HostSdramAvailable;
    host_api_.log                = &PluginLoader::HostLog;
    host_api_.get_time_us        = &PluginLoader::HostGetTimeUs;
    host_api_.random_u32         = &PluginLoader::HostRandomU32;
}

void* PluginLoader::HostAllocFast(void* ctx, size_t bytes, size_t alignment) {
    auto* self = static_cast<PluginLoader*>(ctx);
    return self ? self->fast_arena_.Allocate(bytes, alignment) : nullptr;
}

void* PluginLoader::HostAllocSdram(void* ctx, size_t bytes, size_t alignment) {
    auto* self = static_cast<PluginLoader*>(ctx);
    return self ? self->sdram_arena_.Allocate(bytes, alignment) : nullptr;
}

size_t PluginLoader::HostFastAvailable(void* ctx) {
    auto* self = static_cast<PluginLoader*>(ctx);
    return self ? self->fast_arena_.Available() : 0u;
}

size_t PluginLoader::HostSdramAvailable(void* ctx) {
    auto* self = static_cast<PluginLoader*>(ctx);
    return self ? self->sdram_arena_.Available() : 0u;
}

void PluginLoader::HostLog(void* ctx, uint32_t level, const char* msg) {
    auto* self = static_cast<PluginLoader*>(ctx);
    if (self && self->cfg_.platform.log && msg) {
        self->cfg_.platform.log(self->cfg_.platform.user_ctx, level, msg);
    }
}

uint32_t PluginLoader::HostGetTimeUs(void* ctx) {
    auto* self = static_cast<PluginLoader*>(ctx);
    if (self && self->cfg_.platform.get_time_us) {
        return self->cfg_.platform.get_time_us(self->cfg_.platform.user_ctx);
    }
    return 0u;
}

uint32_t PluginLoader::HostRandomU32(void* ctx) {
    auto* self = static_cast<PluginLoader*>(ctx);
    if (self && self->cfg_.platform.random_u32) {
        return self->cfg_.platform.random_u32(self->cfg_.platform.user_ctx);
    }
    return 0x12345678u;
}

void PluginLoader::RunInitArray(uint32_t start, uint32_t end) {
    if (end <= start) {
        return;
    }
    const auto* table = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(start));
    const size_t n    = (end - start) / sizeof(uint32_t);
    for (size_t i = 0; i < n; ++i) {
        if (table[i] != 0u && table[i] != 0xFFFFFFFFu) {
            auto fn = reinterpret_cast<InitFiniFn>(static_cast<uintptr_t>(table[i]));
            fn();
        }
    }
}

void PluginLoader::RunFiniArray(uint32_t start, uint32_t end) {
    if (end <= start) {
        return;
    }
    const auto* table = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(start));
    const size_t n    = (end - start) / sizeof(uint32_t);
    for (size_t i = n; i > 0u; --i) {
        const uint32_t addr = table[i - 1u];
        if (addr != 0u && addr != 0xFFFFFFFFu) {
            auto fn = reinterpret_cast<InitFiniFn>(static_cast<uintptr_t>(addr));
            fn();
        }
    }
}

void PluginLoader::Unload() {
    if (current_.loaded) {
        if (current_.descriptor && current_.instance) {
            if (current_.descriptor->vtable.deactivate) {
                current_.descriptor->vtable.deactivate(current_.instance);
            }
            if (current_.descriptor->vtable.destroy) {
                current_.descriptor->vtable.destroy(current_.instance);
            }
        }
        if (current_.is_native && current_.fini_end > current_.fini_start) {
            RunFiniArray(current_.fini_start, current_.fini_end);
        }
        if (current_.is_native && cfg_.overlay_base && cfg_.overlay_size >= sizeof(PerennisImageHeader)) {
            std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        }
    }
    current_ = LoadedPlugin{};
    fast_arena_.Reset(0u);
    sdram_arena_.Reset(0u);
}

LoadError PluginLoader::LoadFromStorage(IStorage& storage,
                                        const char* path,
                                        float sample_rate,
                                        uint32_t max_block_size,
                                        uint32_t num_channels,
                                        ValidationError* out_validation_err) {
    if (out_validation_err) {
        *out_validation_err = ValidationError::Ok;
    }
    if (!cfg_.overlay_base || cfg_.overlay_size < sizeof(PerennisImageHeader) ||
        !cfg_.io_staging_buf || cfg_.io_staging_len < sizeof(PerennisPrxHeader)) {
        return LoadError::OverlayNotConfigured;
    }

    // Ensure previous plugin is fully torn down before modifying the fixed overlay
    Unload();

    uint32_t file_size = 0u;
    if (storage.OpenFileRead(path, file_size) != StorageStatus::Ok) {
        return LoadError::StorageError;
    }

    // Read 256-byte PRX header via 32B-aligned AXI SRAM staging buffer
    size_t hdr_read = 0u;
    if (storage.ReadFile(cfg_.io_staging_buf, sizeof(PerennisPrxHeader), hdr_read) != StorageStatus::Ok ||
        hdr_read != sizeof(PerennisPrxHeader)) {
        storage.CloseFile();
        if (out_validation_err) {
            *out_validation_err = ValidationError::TooSmall;
        }
        return LoadError::ValidationFailed;
    }

    PerennisPrxHeader hdr{};
    std::memcpy(&hdr, cfg_.io_staging_buf, sizeof(hdr));

    ValidationError verr = ValidatePrxHeader(hdr, file_size, cfg_.limits);
    if (verr != ValidationError::Ok) {
        storage.CloseFile();
        if (out_validation_err) {
            *out_validation_err = verr;
        }
        return LoadError::ValidationFailed;
    }

    // Stream payload into fixed overlay while computing streaming CRC32
    uint32_t crc       = perennis_crc32_init();
    uint32_t remaining = hdr.payload_size;
    uint32_t written   = 0u;

    while (remaining > 0u) {
        const size_t chunk = remaining < cfg_.io_staging_len ? remaining : cfg_.io_staging_len;
        size_t       got   = 0u;
        if (storage.ReadFile(cfg_.io_staging_buf, chunk, got) != StorageStatus::Ok || got == 0u) {
            storage.CloseFile();
            std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
            return LoadError::StorageError;
        }
        std::memcpy(cfg_.overlay_base + written, cfg_.io_staging_buf, got);
        crc = perennis_crc32_update(crc, cfg_.io_staging_buf, got);
        written += static_cast<uint32_t>(got);
        remaining -= static_cast<uint32_t>(got);
    }
    storage.CloseFile();

    const uint32_t final_crc = perennis_crc32_final(crc);
    if (final_crc != hdr.payload_crc32) {
        std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        if (out_validation_err) {
            *out_validation_err = ValidationError::PayloadCrcMismatch;
        }
        return LoadError::ValidationFailed;
    }

    // Cross-check embedded PerennisImageHeader at overlay offset 0
    PerennisImageHeader img_hdr{};
    std::memcpy(&img_hdr, cfg_.overlay_base, sizeof(img_hdr));
    verr = ValidateEmbeddedImageHeader(hdr, img_hdr);
    if (verr != ValidationError::Ok) {
        std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        if (out_validation_err) {
            *out_validation_err = verr;
        }
        return LoadError::ValidationFailed;
    }

    // Zero plugin .bss inside overlay
    if (hdr.bss_size > 0u) {
        const uint32_t bss_offset = hdr.bss_address - hdr.load_address;
        std::memset(cfg_.overlay_base + bss_offset, 0, hdr.bss_size);
    }

    // Zero optional static .sdram_bss and reserve prefix of SDRAM arena
    size_t sdram_prefix = 0u;
    if (hdr.sdram_bss_size > 0u && cfg_.sdram_base) {
        const uint32_t sdram_off = hdr.sdram_bss_address - cfg_.limits.sdram_base;
        std::memset(cfg_.sdram_base + sdram_off, 0, hdr.sdram_bss_size);
        sdram_prefix = AlignUp32(sdram_off + hdr.sdram_bss_size);
    }

    // Critical Cortex-M7 cache coherency: clean D-Cache over loaded image + BSS,
    // then invalidate I-Cache + DSB/ISB before executing any plugin instructions!
    const size_t total_overlay_touched = AlignUp32(hdr.payload_size + hdr.bss_size);
    if (cfg_.platform.sync_instruction_cache) {
        cfg_.platform.sync_instruction_cache(
            cfg_.platform.user_ctx,
            reinterpret_cast<uintptr_t>(cfg_.overlay_base),
            total_overlay_touched);
    }

    // Execute static C++ constructors in .init_array (if any)
    RunInitArray(hdr.init_array_start, hdr.init_array_end);

    // Invoke native plugin entry point
    auto entry_fn = reinterpret_cast<PerennisEntryFn>(static_cast<uintptr_t>(hdr.entry_address));
    const PerennisPluginDescriptor* desc = entry_fn();
    verr                                 = ValidatePluginDescriptor(desc);
    if (verr != ValidationError::Ok) {
        RunFiniArray(hdr.fini_array_start, hdr.fini_array_end);
        std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        if (out_validation_err) {
            *out_validation_err = verr;
        }
        return LoadError::ValidationFailed;
    }

    // Reset arenas and instantiate plugin
    fast_arena_.Reset(0u);
    sdram_arena_.Reset(sdram_prefix);

    PerennisCreateArgs cargs{};
    cargs.struct_size    = sizeof(PerennisCreateArgs);
    cargs.sample_rate    = sample_rate;
    cargs.max_block_size = max_block_size;
    cargs.num_channels   = num_channels;

    void* instance = nullptr;
    if (desc->vtable.create(&host_api_, &cargs, &instance) != PERENNIS_OK || !instance) {
        RunFiniArray(hdr.fini_array_start, hdr.fini_array_end);
        fast_arena_.Reset(0u);
        sdram_arena_.Reset(0u);
        std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        return LoadError::CreateFailed;
    }

    if (desc->vtable.activate(instance, sample_rate, max_block_size) != PERENNIS_OK) {
        desc->vtable.destroy(instance);
        RunFiniArray(hdr.fini_array_start, hdr.fini_array_end);
        fast_arena_.Reset(0u);
        sdram_arena_.Reset(0u);
        std::memset(cfg_.overlay_base, 0, sizeof(PerennisImageHeader));
        return LoadError::ActivateFailed;
    }

    // Apply default parameter values cleanly
    for (uint32_t i = 0; i < desc->param_count; ++i) {
        desc->vtable.set_parameter(instance, desc->params[i].id, desc->params[i].default_value);
    }

    current_.loaded     = true;
    current_.prx_header = hdr;
    current_.descriptor = desc;
    current_.instance   = instance;
    current_.fini_start = hdr.fini_array_start;
    current_.fini_end   = hdr.fini_array_end;
    current_.is_native  = true;
    return LoadError::Ok;
}

LoadError PluginLoader::LoadDirectDescriptor(const PerennisPluginDescriptor* desc,
                                             float sample_rate,
                                             uint32_t max_block_size,
                                             uint32_t num_channels,
                                             ValidationError* out_validation_err) {
    if (out_validation_err) {
        *out_validation_err = ValidationError::Ok;
    }
    Unload();

    ValidationError verr = ValidatePluginDescriptor(desc);
    if (verr != ValidationError::Ok) {
        if (out_validation_err) {
            *out_validation_err = verr;
        }
        return LoadError::ValidationFailed;
    }

    fast_arena_.Reset(0u);
    sdram_arena_.Reset(0u);

    PerennisCreateArgs cargs{};
    cargs.struct_size    = sizeof(PerennisCreateArgs);
    cargs.sample_rate    = sample_rate;
    cargs.max_block_size = max_block_size;
    cargs.num_channels   = num_channels;

    void* instance = nullptr;
    if (desc->vtable.create(&host_api_, &cargs, &instance) != PERENNIS_OK || !instance) {
        fast_arena_.Reset(0u);
        sdram_arena_.Reset(0u);
        return LoadError::CreateFailed;
    }

    if (desc->vtable.activate(instance, sample_rate, max_block_size) != PERENNIS_OK) {
        desc->vtable.destroy(instance);
        fast_arena_.Reset(0u);
        sdram_arena_.Reset(0u);
        return LoadError::ActivateFailed;
    }

    for (uint32_t i = 0; i < desc->param_count; ++i) {
        desc->vtable.set_parameter(instance, desc->params[i].id, desc->params[i].default_value);
    }

    current_.loaded     = true;
    current_.descriptor = desc;
    current_.instance   = instance;
    current_.is_native  = false;
    return LoadError::Ok;
}

} // namespace perennis::runtime
