#pragma once

#include <perennis/runtime/audio_engine.hpp>
#include <perennis/runtime/control_mapper.hpp>
#include <perennis/runtime/effect_index.hpp>
#include <perennis/runtime/plugin_loader.hpp>
#include <perennis/runtime/preset_store.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstdint>

namespace perennis::runtime {

/**
 * High-level host runtime controller coordinating SD indexing, stable plugin
 * identity across rescans, clickless effect switching with quiesce timeout
 * protection, parameter pages, footswitch actions, status LEDs, SD presets,
 * persistent per-effect control mappings, and runtime telemetry.
 */
class HostRuntime {
  public:
    struct Config {
        float                sample_rate           = 48000.0f;
        uint32_t             block_size            = 48u;
        uint32_t             num_channels          = 2u;
        HardwareProfileId    hw_profile            = HardwareProfileId::GenericSeed;
        const char*          effects_dir           = "/EFFECTS";
        const char*          presets_dir           = "/PRESETS";
        const char*          mappings_dir          = "/MAPPINGS";
        uint32_t             quiesce_max_polls     = 250u;
        uint32_t             footswitch_hold_ms    = 250u;
        PluginLoader::Config loader_cfg{};
    };

    using QuiesceWaitFn = void (*)(void* ctx);

    void Init(const Config& cfg, IStorage* storage);

    /** Scan/rescan effects directory and reconcile active_index_ via active_plugin_id_ */
    StorageStatus RescanEffects();

    /** Switch to effect by index in EffectIndex or by stable plugin_id */
    LoadError SwitchToIndex(size_t index,
                            QuiesceWaitFn wait_fn = nullptr,
                            void* wait_ctx = nullptr,
                            ValidationError* out_verr = nullptr);

    LoadError SwitchToId(const char* plugin_id,
                         QuiesceWaitFn wait_fn = nullptr,
                         void* wait_ctx = nullptr,
                         ValidationError* out_verr = nullptr);

    LoadError SwitchNext(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);
    LoadError SwitchPrev(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);

    /** Load a descriptor directly (desktop tests / built-in fallback) */
    LoadError SwitchToDirectDescriptor(const PerennisPluginDescriptor* desc,
                                       QuiesceWaitFn wait_fn = nullptr,
                                       void* wait_ctx = nullptr,
                                       ValidationError* out_verr = nullptr);

    /** Safely unload active plugin and enter clean dry bypass */
    LoadError UnloadCurrent(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);

    /** Control inputs from host hardware (main loop) */
    void OnKnobChanged(uint8_t knob_index, float normalized);
    void OnToggleChanged(uint8_t toggle_index, uint32_t state);
    void OnSwitchButtonChanged(uint8_t toggle_index, bool pressed);
    void OnFootswitches(bool fs1_pressed, bool fs2_pressed, uint32_t now_ms);
    void OnBypassToggled();
    void SetBypass(bool bypassed);
    bool SetParameterDirect(uint32_t param_id, float value);
    bool SendAction(uint32_t action_id, uint32_t event_type, float value = 0.0f);

    /** Parameter page navigation */
    uint8_t PageCount() const { return controls_.PageCount(); }
    uint8_t ActivePage() const { return controls_.ActivePage(); }
    bool    SetPage(uint8_t page);
    uint8_t NextPage();

    /** Per-effect persistent control mapping overrides */
    bool               RemapKnob(uint8_t knob_index, uint32_t param_id);
    bool               RemapToggle(uint8_t toggle_index, uint32_t param_id);
    MappingStoreStatus SaveControlMapping();
    MappingStoreStatus ResetControlMapping();

    /** SD-backed preset management for the active plugin */
    PresetStatus SavePreset(uint32_t slot, const char* name);
    PresetStatus LoadPreset(uint32_t slot);
    PresetStatus DeletePreset(uint32_t slot);
    PresetStatus ListPresets(PresetSlotInfo out_slots[kMaxPresetSlots]);

    /** Main-loop periodic tick (runs plugin background work + updates cached status LEDs) */
    void ProcessBackground();

    /** Cached semantic status LEDs reported by active plugin (0.0 .. 1.0) */
    uint32_t StatusLedCount() const { return status_led_count_; }
    float    StatusLed(uint32_t index) const { return index < PERENNIS_MAX_STATUS_LEDS ? status_leds_[index] : 0.0f; }

    /** Audio callback entry point */
    void ProcessAudio(const float* const* in, float* const* out, uint32_t num_channels, uint32_t num_frames) {
        engine_.ProcessBlock(in, out, num_channels, num_frames);
    }

    void ResetPeakTelemetry() { engine_.ResetPeakTelemetry(); }

    const EffectIndex&   Index() const { return index_; }
    const PluginLoader&  Loader() const { return loader_; }
    const ControlMapper& Controls() const { return controls_; }
    const AudioEngine&   Engine() const { return engine_; }
    int32_t              ActiveIndex() const { return active_index_; }
    const char*          ActivePluginId() const { return active_plugin_id_; }
    LoadError            LastLoadError() const { return last_load_error_; }
    ValidationError      LastValidationError() const { return last_validation_error_; }

  private:
    bool WaitUntilQuiesced(QuiesceWaitFn wait_fn, void* wait_ctx);
    void BindActiveControls(const PerennisPluginDescriptor* desc);

    Config            cfg_{};
    IStorage*         storage_               = nullptr;
    EffectIndex       index_{};
    PluginLoader      loader_{};
    ControlMapper     controls_{};
    FootswitchTracker footswitches_{};
    AudioEngine       engine_{};

    int32_t           active_index_                          = -1;
    char              active_plugin_id_[PERENNIS_PRX_ID_MAX] = {};
    LoadError         last_load_error_                       = LoadError::Ok;
    ValidationError   last_validation_error_                 = ValidationError::Ok;

    float             status_leds_[PERENNIS_MAX_STATUS_LEDS]{};
    uint32_t          status_led_count_ = 0u;
};

} // namespace perennis::runtime
