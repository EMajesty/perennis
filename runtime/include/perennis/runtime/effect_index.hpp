#pragma once

#include <perennis/format.h>
#include <perennis/runtime/container.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kMaxIndexedEffects    = 64u;
constexpr size_t kMaxQuarantinedFiles  = 16u;

struct EffectIndexEntry {
    char            path[kMaxFilePathLen];
    char            filename[kMaxFileNameLen];
    uint32_t        file_size;
    PerennisPrxHeader header;
};

struct QuarantinedFile {
    char            filename[kMaxFileNameLen];
    ValidationError reason;
};

/**
 * Scans an effects directory (e.g. "/EFFECTS") for .prx plugins, validates each
 * 256-byte header without loading the binary payload, sorts valid plugins
 * deterministically by display name, and records invalid files cleanly.
 */
class EffectIndex {
  public:
    void Clear();

    StorageStatus Scan(IStorage& storage,
                       const char* effects_dir,
                       const OverlayLimits& limits = OverlayLimits{});

    size_t                  Count() const { return count_; }
    const EffectIndexEntry* At(size_t index) const;
    int32_t                 FindById(const char* plugin_id) const;

    size_t                 QuarantinedCount() const { return quarantined_count_; }
    const QuarantinedFile* QuarantinedAt(size_t index) const;

  private:
    static bool HasPrxExtension(const char* filename);
    void        SortEntries();

    EffectIndexEntry entries_[kMaxIndexedEffects]{};
    size_t           count_ = 0u;

    QuarantinedFile quarantined_[kMaxQuarantinedFiles]{};
    size_t          quarantined_count_ = 0u;
};

} // namespace perennis::runtime
