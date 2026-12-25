#pragma once

#include <perennis/format.h>
#include <perennis/runtime/container.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kMaxIndexedEffects   = 128u;
constexpr size_t kMaxQuarantinedFiles = 32u;

/** Compact metadata summary extracted from PerennisPrxHeader for fast indexing */
struct EffectSummary {
    char     plugin_id[PERENNIS_PRX_ID_MAX];
    char     name[PERENNIS_PRX_NAME_MAX];
    char     author[PERENNIS_PRX_AUTHOR_MAX];
    char     version_str[PERENNIS_PRX_VERSION_MAX];
    uint32_t abi_version;
    uint32_t category;
    uint32_t audio_io_caps;
    uint32_t plugin_flags;
    uint32_t param_count;
    uint32_t payload_size;
    uint32_t bss_size;
    uint32_t sdram_bss_size;
    uint32_t required_fast_ram;
    uint32_t required_sdram;
    uint32_t payload_crc32;
};

struct EffectIndexEntry {
    char          path[kMaxFilePathLen];
    char          filename[kMaxFileNameLen];
    uint32_t      file_size;
    EffectSummary header;
};

struct QuarantinedFile {
    char            filename[kMaxFileNameLen];
    ValidationError reason;
};

struct EffectScanStats {
    uint32_t prx_files_seen        = 0u;
    uint32_t valid_count           = 0u;
    uint32_t quarantined_count     = 0u;
    uint32_t duplicate_count       = 0u;
    bool     truncated_by_capacity = false;
};

/**
 * Scans an effects directory (e.g. "/EFFECTS") for .prx plugins, validates each
 * 256-byte header using a caller-provided AXI-SRAM-safe staging buffer, resolves
 * duplicate plugin_ids deterministically (keeping highest semantic version),
 * supports category filtering, and records quarantined files cleanly.
 */
class EffectIndex {
  public:
    void Clear();

    StorageStatus Scan(IStorage& storage,
                       const char* effects_dir,
                       const OverlayLimits& limits = OverlayLimits{},
                       uint8_t* io_buf = nullptr,
                       size_t io_buf_len = 0u);

    size_t                  Count() const { return count_; }
    const EffectIndexEntry* At(size_t index) const;
    int32_t                 FindById(const char* plugin_id) const;

    /** Category filtering helpers */
    size_t                  CountByCategory(uint32_t category) const;
    int32_t                 IndexOfNthInCategory(uint32_t category, size_t n) const;
    const EffectIndexEntry* AtCategory(uint32_t category, size_t n) const;

    size_t                 QuarantinedCount() const { return quarantined_count_; }
    const QuarantinedFile* QuarantinedAt(size_t index) const;
    const EffectScanStats& Stats() const { return stats_; }

  private:
    static bool HasPrxExtension(const char* filename);
    static int  CompareSemVer(const char* a, const char* b);
    void        AddQuarantined(const char* filename, ValidationError reason);
    void        SortEntries();

    EffectIndexEntry entries_[kMaxIndexedEffects]{};
    size_t           count_ = 0u;

    QuarantinedFile quarantined_[kMaxQuarantinedFiles]{};
    size_t          quarantined_count_ = 0u;

    EffectScanStats stats_{};
};

} // namespace perennis::runtime
