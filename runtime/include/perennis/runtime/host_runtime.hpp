#pragma once

#include <perennis/runtime/audio_engine.hpp>
#include <perennis/runtime/control_mapper.hpp>
#include <perennis/runtime/effect_index.hpp>
#include <perennis/runtime/plugin_loader.hpp>
#include <perennis/runtime/storage_interface.hpp>

#include <cstdint>

namespace perennis::runtime {

/**
 * High-level host runtime controller coordinating SD indexing, clickless
 * effect switching, control mapping, and recovery from invalid plugins.
 *
 * Non-RT methods are called from the main loop; AudioEngine::ProcessBlock()
 * is called from the real-time audio ISR.
 */
class HostRuntime {
  public:
    struct Config {
        float               sample_rate    = 48000.0f;
        uint32_t            block_size     = 48u;
        uint32_t            num_channels   = 2u;
        HardwareProfileId   hw_profile     = HardwareProfileId::GenericSeed;
        const char*         effects_dir    = "/EFFECTS";
        PluginLoader::Config loader_cfg{};
    };

    using QuiesceWaitFn = void (*)(void* ctx);

    void Init(const Config& cfg, IStorage* storage);

    /** Scan/rescan effects directory on storage */
    StorageStatus RescanEffects();

    /** Switch to effect by index in EffectIndex (safe clickless fade-out -> load -> fade-in) */
    LoadError SwitchToIndex(size_t index,
                            QuiesceWaitFn wait_fn = nullptr,
                            void* wait_ctx = nullptr,
                            ValidationError* out_verr = nullptr);

    /** Switch to next / previous indexed effect (wraps around) */
    LoadError SwitchNext(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);
    LoadError SwitchPrev(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);

    /** Load a descriptor directly (desktop tests / built-in fallback) */
    LoadError SwitchToDirectDescriptor(const PerennisPluginDescriptor* desc,
                                       QuiesceWaitFn wait_fn = nullptr,
                                       void* wait_ctx = nullptr,
                                       ValidationError* out_verr = nullptr);

    /** Safely unload active plugin and enter clean dry bypass */
    void UnloadCurrent(QuiesceWaitFn wait_fn = nullptr, void* wait_ctx = nullptr);

    /** Control inputs from host hardware (main loop) */
    void OnKnobChanged(uint8_t knob_index, float normalized);
    void OnToggleChanged(uint8_t toggle_index, uint32_t state);
    void OnBypassToggled();
    void SetBypass(bool bypassed);
    bool SetParameterDirect(uint32_t param_id, float value);

    /** Main-loop periodic tick (runs optional plugin background processing) */
    void ProcessBackground();

    /** Audio callback entry point */
    void ProcessAudio(const float* const* in, float* const* out, uint32_t num_channels, uint32_t num_frames) {
        engine_.ProcessBlock(in, out, num_channels, num_frames);
    }

    const EffectIndex&   Index() const { return index_; }
    const PluginLoader&  Loader() const { return loader_; }
    const ControlMapper& Controls() const { return controls_; }
    const AudioEngine&   Engine() const { return engine_; }
    int32_t              ActiveIndex() const { return active_index_; }
    LoadError            LastLoadError() const { return last_load_error_; }
    ValidationError      LastValidationError() const { return last_validation_error_; }

  private:
    void WaitUntilQuiesced(QuiesceWaitFn wait_fn, void* wait_ctx);

    Config          cfg_{};
    IStorage*       storage_               = nullptr;
    EffectIndex     index_{};
    PluginLoader    loader_{};
    ControlMapper   controls_{};
    AudioEngine     engine_{};
    int32_t         active_index_          = -1;
    LoadError       last_load_error_       = LoadError::Ok;
    ValidationError last_validation_error_ = ValidationError::Ok;
};

} // namespace perennis::runtime
