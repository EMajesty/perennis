#pragma once

#include <perennis/abi.h>
#include <perennis/format.h>
#include <perennis/runtime/audio_engine.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t   kMaxPhysicalKnobs    = 8u;
constexpr size_t   kMaxPhysicalToggles  = 8u;
constexpr size_t   kMaxPhysicalSwitches = 4u;
constexpr uint32_t kUnboundParamId      = 0xFFFFFFFFu;

enum class HardwareProfileId : uint8_t {
    GenericSeed = 0, /* Minimal Daisy Seed: 2 knobs, 1 toggle, 2 footswitches, 1 LED */
    Terrarium   = 1, /* PedalPCB Terrarium: 6 knobs, 4 toggles, 2 footswitches, 2 LEDs */
    FunBox      = 2, /* GuitarML FunBox: 6 knobs, 6 toggle positions, 2 footswitches, 2 LEDs */
    Virtual     = 3, /* Desktop / MIDI-first profile: 8 knobs, 8 toggles, 4 footswitches, 4 LEDs */
};

struct HardwareCapabilities {
    HardwareProfileId profile_id;
    const char*       name;
    uint8_t           knob_count;
    uint8_t           toggle_count;
    uint8_t           footswitch_count;
    uint8_t           led_count;
    uint32_t          knob_preferred_roles[kMaxPhysicalKnobs];
};

HardwareCapabilities GetHardwareProfile(HardwareProfileId id);

float MapNormalizedToParam(const PerennisParamDesc& desc, float normalized);
float MapParamToNormalized(const PerennisParamDesc& desc, float value);

struct ControlBinding {
    bool     bound         = false;
    uint32_t param_index   = 0u;
    uint32_t param_id      = kUnboundParamId;
    bool     pickup_locked = false;
    float    stored_norm   = 0.0f;
    float    last_physical = -1.0f;
};

struct ControlEvent {
    uint32_t param_id;
    float    value;
};

/**
 * Persistent per-effect custom control mapping override stored on SD
 * (/MAPPINGS/<plugin_id>.map). Allows users to remap knobs/toggles on any page
 * for any effect without modifying the plugin.
 */
struct ControlMappingOverride {
    char     plugin_id[PERENNIS_PRX_ID_MAX]{};
    uint32_t knob_param_ids[PERENNIS_MAX_PARAM_PAGES][kMaxPhysicalKnobs]{};
    uint32_t toggle_param_ids[kMaxPhysicalToggles]{};
    bool     has_overrides = false;

    void Clear();
};

enum class MappingStoreStatus : uint8_t {
    Ok = 0,
    InvalidArg,
    NotMounted,
    NotFound,
    IoError,
    Corrupted,
};

class ControlMappingStore {
  public:
    static MappingStoreStatus Save(IStorage& storage,
                                   const char* mappings_root,
                                   const ControlMappingOverride& map);

    static MappingStoreStatus Load(IStorage& storage,
                                   const char* mappings_root,
                                   const char* plugin_id,
                                   ControlMappingOverride& out_map);

    static MappingStoreStatus Delete(IStorage& storage,
                                     const char* mappings_root,
                                     const char* plugin_id);
};

/**
 * Hardware-independent control mapper supporting:
 *   - Semantic role-based default bindings
 *   - Multi-page parameter pagination (explicit PERENNIS_PARAM_PAGE(n) + auto-overflow)
 *   - Soft-takeover (pickup mode) across effect & page switches
 *   - Latching toggles, momentary actions, and discrete enum switches
 *   - Persistent per-effect custom control mapping overrides
 */
class ControlMapper {
  public:
    void ConfigureHardware(const HardwareCapabilities& caps);
    void BindPlugin(const PerennisPluginDescriptor* desc,
                    bool enable_pickup = true,
                    const ControlMappingOverride* custom_override = nullptr);
    void ClearBindings();

    /** Parameter page navigation */
    uint8_t PageCount() const { return page_count_; }
    uint8_t ActivePage() const { return active_page_; }
    bool    SetPage(uint8_t page, bool enable_pickup = true);
    uint8_t NextPage(bool enable_pickup = true);
    uint8_t PrevPage(bool enable_pickup = true);

    /** Remap a physical knob on the active page or a toggle to a specific param_id */
    bool RemapKnob(uint8_t knob_index, uint32_t param_id, bool enable_pickup = true);
    bool RemapToggle(uint8_t toggle_index, uint32_t param_id);
    bool ExportOverride(ControlMappingOverride& out_override) const;

    /** Update normalized knob [0..1] on the active page */
    bool UpdateKnob(uint8_t knob_index, float normalized, ControlEvent& out_event);

    /** Update discrete toggle switch state (0..N) */
    bool UpdateToggle(uint8_t toggle_index, uint32_t state, ControlEvent& out_event);

    /**
     * Update a momentary/latching button bound to a toggle slot:
     * - For PERENNIS_PARAM_FLAG_MOMENTARY: emits 1.0 on press, 0.0 on release.
     * - For latching BOOL/ENUM/TRIGGER: toggles/cycles on rising edge (press).
     */
    bool UpdateSwitchButton(uint8_t toggle_index, bool pressed, ControlEvent& out_event);

    /** Momentary rising-edge trigger (legacy convenience helper) */
    bool TriggerSwitch(uint8_t switch_index, ControlEvent& out_event);

    /** Direct value update (MIDI / preset / CLI); engages knob pickup cleanly */
    bool SetParameterValueDirect(uint32_t param_id, float value);

    const ControlBinding* KnobBinding(uint8_t knob_index) const;
    const ControlBinding* ToggleBinding(uint8_t toggle_index) const;
    size_t                BoundKnobCount() const;
    size_t                BoundToggleCount() const;
    float                 CurrentValue(uint32_t param_id) const;

    const HardwareCapabilities& Hardware() const { return hw_; }

  private:
    const PerennisParamDesc* FindParamById(uint32_t param_id, uint32_t* out_idx = nullptr) const;
    void                     BindPageSlot(uint8_t page, uint8_t knob, uint32_t param_idx, bool enable_pickup);

    HardwareCapabilities            hw_{};
    const PerennisPluginDescriptor* desc_        = nullptr;
    uint8_t                         page_count_  = 1u;
    uint8_t                         active_page_ = 0u;

    ControlBinding knob_pages_[PERENNIS_MAX_PARAM_PAGES][kMaxPhysicalKnobs]{};
    ControlBinding toggle_bindings_[kMaxPhysicalToggles]{};
    bool           switch_prev_pressed_[kMaxPhysicalToggles]{};
    float          param_values_[PERENNIS_MAX_PARAMS]{};
    float          pickup_threshold_ = 0.03f;
};

/**
 * Dual-footswitch gesture detector emitting clean press, release, short-tap,
 * long-hold, and dual-footswitch combo (FS1+FS2) action events without misfiring
 * single taps when releasing a combo.
 */
class FootswitchTracker {
  public:
    void Init(uint32_t hold_threshold_ms = 250u);
    void Reset();

    /**
     * Poll physical footswitch states (fs1_pressed, fs2_pressed) with monotonic
     * time_ms. Appends up to max_events ActionUpdate events and returns count.
     */
    uint32_t Update(bool fs1_pressed,
                    bool fs2_pressed,
                    uint32_t now_ms,
                    ActionUpdate* out_events,
                    uint32_t max_events);

  private:
    uint32_t hold_ms_      = 250u;
    bool     prev_fs_[2]{};
    bool     hold_fired_[2]{};
    uint32_t press_ms_[2]{};
    bool     combo_active_ = false;
    bool     combo_seen_   = false;
};

} // namespace perennis::runtime
