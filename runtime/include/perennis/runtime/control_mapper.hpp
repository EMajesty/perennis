#pragma once

#include <perennis/abi.h>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kMaxPhysicalKnobs    = 8u;
constexpr size_t kMaxPhysicalToggles  = 8u;
constexpr size_t kMaxPhysicalSwitches = 4u;

enum class HardwareProfileId : uint8_t {
    GenericSeed = 0, /* Minimal Daisy Seed: 2 knobs, 1 toggle, 2 buttons/footswitches */
    Terrarium   = 1, /* PedalPCB Terrarium: 6 knobs, 4 toggles, 2 footswitches, 2 LEDs */
    FunBox      = 2, /* GuitarML FunBox: 6 knobs, 6 toggle positions, 2 footswitches, 2 LEDs */
    Virtual     = 3, /* Desktop / MIDI-first profile: 8 knobs, 8 toggles */
};

struct HardwareCapabilities {
    HardwareProfileId profile_id;
    const char*       name;
    uint8_t           knob_count;
    uint8_t           toggle_count;
    uint8_t           footswitch_count;
    uint8_t           led_count;
    /* Preferred role ordering for physical knobs (0 = generic fallback) */
    uint32_t          knob_preferred_roles[kMaxPhysicalKnobs];
};

HardwareCapabilities GetHardwareProfile(HardwareProfileId id);

/** Convert normalized [0, 1] control position into parameter physical value */
float MapNormalizedToParam(const PerennisParamDesc& desc, float normalized);

/** Convert parameter physical value into normalized [0, 1] control position */
float MapParamToNormalized(const PerennisParamDesc& desc, float value);

struct ControlBinding {
    bool     bound            = false;
    uint32_t param_index      = 0u;
    uint32_t param_id         = 0u;
    bool     pickup_locked    = false; /* Soft-takeover active until physical control crosses stored value */
    float    stored_norm      = 0.0f;
    float    last_physical    = -1.0f;
};

struct ControlEvent {
    uint32_t param_id;
    float    value;
};

/**
 * Hardware-independent control mapper.
 *
 * Dynamically binds the active plugin's declared parameters to whatever physical
 * knobs and switches the current host hardware exposes, using semantic role hints
 * first and deterministic parameter order second. Supports soft-takeover (pickup)
 * on effect switches so parameter values never jump discontinuously.
 */
class ControlMapper {
  public:
    void ConfigureHardware(const HardwareCapabilities& caps);
    void BindPlugin(const PerennisPluginDescriptor* desc, bool enable_pickup = true);
    void ClearBindings();

    /** Update normalized knob [0..1]; returns true and fills out_event if parameter should update */
    bool UpdateKnob(uint8_t knob_index, float normalized, ControlEvent& out_event);

    /** Update toggle/discrete switch (0..N or 0/1); returns true and fills out_event on change */
    bool UpdateToggle(uint8_t toggle_index, uint32_t state, ControlEvent& out_event);

    /** Update momentary trigger (rising edge fires trigger/toggle parameter) */
    bool TriggerSwitch(uint8_t switch_index, ControlEvent& out_event);

    /** Update parameter value from host/MIDI/preset directly (re-engages pickup if needed) */
    bool SetParameterValueDirect(uint32_t param_id, float value);

    const ControlBinding* KnobBinding(uint8_t knob_index) const;
    const ControlBinding* ToggleBinding(uint8_t toggle_index) const;
    size_t                BoundKnobCount() const;
    size_t                BoundToggleCount() const;
    float                 CurrentValue(uint32_t param_id) const;

    const HardwareCapabilities& Hardware() const { return hw_; }

  private:
    const PerennisParamDesc* FindParamById(uint32_t param_id, uint32_t* out_idx = nullptr) const;

    HardwareCapabilities            hw_{};
    const PerennisPluginDescriptor* desc_ = nullptr;

    ControlBinding knob_bindings_[kMaxPhysicalKnobs]{};
    ControlBinding toggle_bindings_[kMaxPhysicalToggles]{};
    float          param_values_[PERENNIS_MAX_PARAMS]{};
    float          pickup_threshold_ = 0.03f;
};

} // namespace perennis::runtime
