#pragma once

#include <perennis/abi.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kParamQueueCapacity = 64u;

/**
 * Lock-free Single-Producer Single-Consumer parameter update queue
 * (main/control thread -> real-time audio callback).
 */
struct ParamUpdate {
    uint32_t param_id;
    float    value;
};

class ParamQueue {
  public:
    bool Push(uint32_t param_id, float value);
    bool Pop(ParamUpdate& out);
    void Clear();

  private:
    ParamUpdate           ring_[kParamQueueCapacity]{};
    std::atomic<uint32_t> head_{0u};
    std::atomic<uint32_t> tail_{0u};
};

enum class AudioEngineState : uint8_t {
    BypassNoPlugin = 0,
    FadingIn,
    Active,
    FadingOutForSwap,
    QuiescedForSwap,
};

struct AudioEngineStats {
    uint32_t blocks_processed = 0u;
    uint32_t nan_inf_clamps   = 0u;
    uint32_t peak_clamps      = 0u;
    uint32_t switch_count     = 0u;
};

/**
 * Deterministic real-time audio coordinator with clickless plugin switching,
 * smooth bypass crossfading, lock-free parameter delivery, and output safety.
 *
 * Threading model:
 *   - ProcessBlock(): runs in SAI DMA audio IRQ (strict RT, zero allocation, zero I/O).
 *   - RequestQuiesce() / IsQuiesced() / AttachPlugin() / DetachPlugin() / SetBypass():
 *     called from the main non-RT thread.
 */
class AudioEngine {
  public:
    void Init(float sample_rate, uint32_t max_block_size, float xfade_ms = 8.0f);

    /** Main thread: request audio callback to fade out and quiesce active plugin before unloading */
    void RequestQuiesce();

    /** Main thread: poll until audio callback acknowledges quiesced state */
    bool IsQuiesced() const;

    /** Main thread (while quiesced): attach a newly loaded & activated plugin and begin fade-in */
    void AttachPlugin(const PerennisPluginDescriptor* desc, void* instance);

    /** Main thread (while quiesced): detach plugin and remain in clean dry bypass */
    void DetachPlugin();

    /** Main thread: toggle soft bypass */
    void SetBypass(bool bypassed);
    bool IsBypassed() const { return bypass_requested_.load(std::memory_order_acquire); }

    /** Main thread: enqueue a parameter update for delivery on the next audio block */
    bool EnqueueParameter(uint32_t param_id, float value);

    /** Main thread: run optional plugin background processing safely when active */
    void RunBackgroundIfSafe();

    /** Audio IRQ: process one planar stereo/mono block deterministically */
    void ProcessBlock(const float* const* in,
                      float* const* out,
                      uint32_t num_channels,
                      uint32_t num_frames);

    AudioEngineState State() const { return state_.load(std::memory_order_acquire); }
    AudioEngineStats Stats() const;

  private:
    float    sample_rate_     = 48000.0f;
    uint32_t max_block_size_  = 48u;
    float    xfade_step_      = 0.0025f;
    float    wet_gain_        = 0.0f;
    float    bypass_mix_      = 1.0f; /* 1.0 = engaged, 0.0 = bypassed */

    std::atomic<AudioEngineState> state_{AudioEngineState::BypassNoPlugin};
    std::atomic<bool>             quiesce_requested_{false};
    std::atomic<bool>             bypass_requested_{false};

    const PerennisPluginDescriptor* plugin_desc_     = nullptr;
    void*                           plugin_instance_ = nullptr;

    ParamQueue param_queue_{};

    float scratch_l_[PERENNIS_MAX_BLOCK_SIZE]{};
    float scratch_r_[PERENNIS_MAX_BLOCK_SIZE]{};

    std::atomic<uint32_t> blocks_processed_{0u};
    std::atomic<uint32_t> nan_inf_clamps_{0u};
    std::atomic<uint32_t> peak_clamps_{0u};
    std::atomic<uint32_t> switch_count_{0u};
};

} // namespace perennis::runtime
