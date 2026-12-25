#pragma once

#include <perennis/abi.h>
#include <perennis/format.h>
#include <perennis/runtime/storage_interface.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr uint32_t kMaxPresetSlots = 16u;
constexpr size_t   kPresetNameMax  = 32u;

enum class PresetStatus : uint8_t {
    Ok = 0,
    InvalidArg,
    NotMounted,
    NotFound,
    IoError,
    Corrupted,
    PluginMismatch,
};

const char* PresetStatusToString(PresetStatus st);

struct PresetParamValue {
    uint32_t param_id = 0u;
    float    value    = 0.0f;
};

struct PresetData {
    char             plugin_id[PERENNIS_PRX_ID_MAX]{};
    char             name[kPresetNameMax]{};
    uint32_t         abi_version = PERENNIS_ABI_VERSION;
    uint32_t         param_count = 0u;
    PresetParamValue params[PERENNIS_MAX_PARAMS]{};
};

struct PresetSlotInfo {
    bool occupied = false;
    char name[kPresetNameMax]{};
};

/**
 * SD-backed per-effect preset persistence (/PRESETS/<plugin_id>/slot_XX.prs).
 * Uses a human-readable line-oriented format protected by an IEEE 802.3 CRC32
 * trailer so files can be inspected/shared on a computer while rejecting partial
 * writes or corruption on hardware.
 */
class PresetStore {
  public:
    static PresetStatus Save(IStorage& storage,
                             const char* presets_root,
                             uint32_t slot,
                             const PresetData& data);

    static PresetStatus Load(IStorage& storage,
                             const char* presets_root,
                             const char* expected_plugin_id,
                             uint32_t slot,
                             PresetData& out_data);

    static PresetStatus Delete(IStorage& storage,
                               const char* presets_root,
                               const char* plugin_id,
                               uint32_t slot);

    static PresetStatus ListSlots(IStorage& storage,
                                  const char* presets_root,
                                  const char* plugin_id,
                                  PresetSlotInfo out_slots[kMaxPresetSlots]);

  private:
    static bool BuildPaths(const char* presets_root,
                           const char* plugin_id,
                           uint32_t slot,
                           char* out_dir,
                           size_t dir_cap,
                           char* out_file,
                           size_t file_cap);
};

} // namespace perennis::runtime
