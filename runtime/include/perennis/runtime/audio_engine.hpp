#pragma once

#include <perennis/abi.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kParamQueueCapacity  = 128u; /* Must be power of two */
constexpr size_t kActionQueueCapacity = 32u;  /* Must be power of two */

struct ParamUpdate {
    uint32_t param_id;
    float    value;
};

struct ActionUpdate {
    uint32_t action_id;
    uint32_t event_type;
    float    value;
};

/**
 * Lock-free Single-Producer Single-Consumer parameter update ring buffer
 * with drop telemetry (main/control thread -> real-time audio callback).
 */
class ParamQueue {
  public:
    bool     Push(uint32_t param_id, float value);
    bool     Pop(ParamUpdate& out);
    void     Clear();
    uint32_t DroppedCount() const { return drops_.load(std::memory_order_relaxed); }
    void     ResetStats() { drops_.store(0u, std::memory_order_relaxed); }

  private:
    ParamUpdate           ring_[kParamQueueCapacity]{};
    std::atomic<uint32_t> head_{0u};
    std::atomic<uint32_t> tail_{0u};
    std::atomic<uint32_t> drops_{0u};
};

/**
 * Lock-free SPSC queue for effect-specific footswitch/action events.
 */
class ActionQueue {
  public:
    bool     Push(uint32_t action_id, uint32_t event_type, float value);
    bool     Pop(ActionUpdate& out);
    void     Clear();
    uint32_t DroppedCount() const { return drops_.load(std::memory_order_relaxed); }
    void     ResetStats() { drops_.store(0u, std::memory_order_relaxed); }

  private:
    ActionUpdate          ring_[kActionQueueCapacity]{};
    std::atomic<uint32_t> head_{0u};
    std::atomic<uint32_t> tail_{0u};
    std::atomic<uint32_t> drops_{0u};
};

enum class AudioEngineState : uint8_t {
    BypassNoPlugin = 0,
    FadingIn,
    Active,
    FadingOutForSwap,
    QuiescedForSwap,
};

struct AudioEngineStats {
    uint32_t blocks_processed   = 0u;
    uint32_t nan_inf_clamps     = 0u;
    uint32_t peak_clamps        = 0u;
    uint32_t switch_count       = 0u;
    uint32_t param_queue_drops  = 0u;
    uint32_t action_queue_drops = 0u;
    uint32_t audio_overruns     = 0u;
    uint32_t last_callback_us   = 0u;
    uint32_t peak_callback_us   = 0u;
    uint32_t avg_callback_us    = 0u;
    uint32_t block_budget_us    = 1000u;
    float    cpu_load_avg_pct   = 0.0f;
    float    cpu_load_peak_pct  = 0.0f;
};

using TimeUsFn = uint32_t (*)(void* ctx);

/**
 * Deterministic real-time audio coordinator with clickless plugin switching,
 * atomic quiesce handshaking, lock-free parameter/action delivery, output
 * safety sanitization, and microsecond CPU/overrun telemetry.
 */
class AudioEngine {
  public:
    void Init(float sample_rate,
              uint32_t max_block_size,
              float xfade_ms = 8.0f,
              TimeUsFn time_fn = nullptr,
              void* time_ctx = nullptr);

    /** Main thread: atomically request audio callback to fade out and quiesce active plugin */
    void RequestQuiesce();

    /** Main thread: cancel a quiesce request if swap was aborted after timeout */
    void CancelQuiesce();

    /** Main thread: poll until audio callback acknowledges quiesced state */
    bool IsQuiesced() const;

    /** Main thread: true if audio callback is actively executing right now */
    bool IsInCallback() const { return in_callback_.load(std::memory_order_acquire); }

    /** Main thread (while quiesced): attach a newly loaded & activated plugin and begin fade-in */
    void AttachPlugin(const PerennisPluginDescriptor* desc, void* instance);

    /** Main thread (while quiesced): detach plugin and remain in clean dry bypass */
    void DetachPlugin();

    /** Main thread: toggle soft bypass */
    void SetBypass(bool bypassed);
    bool IsBypassed() const { return bypass_requested_.load(std::memory_order_acquire); }

    /** Main thread: enqueue parameter or footswitch/action updates for audio thread */
    bool EnqueueParameter(uint32_t param_id, float value);
    bool EnqueueAction(uint32_t action_id, uint32_t event_type, float value = 0.0f);

    /** Main thread: run optional plugin background processing safely when active */
    void RunBackgroundIfSafe();

    /** Main thread: query plugin semantic status LEDs safely when active */
    uint32_t QueryStatusLeds(float* out_leds, uint32_t max_leds) const;

    /** Audio IRQ: process one planar stereo/mono block deterministically */
    void ProcessBlock(const float* const* in,
                      float* const* out,
                      uint32_t num_channels,
                      uint32_t num_frames);

    AudioEngineState State() const { return state_.load(std::memory_order_acquire); }
    AudioEngineStats Stats() const;
    void             ResetPeakTelemetry();

  private:
    float    sample_rate_     = 48000.0f;
    uint32_t max_block_size_  = 48u;
    uint32_t block_budget_us_ = 1000u;
    float    xfade_step_      = 0.0025f;
    float    wet_gain_        = 0.0f;
    float    bypass_mix_      = 1.0f;

    TimeUsFn time_fn_         = nullptr;
    void*    time_ctx_        = nullptr;

    std::atomic<AudioEngineState> state_{AudioEngineState::BypassNoPlugin};
    std::atomic<bool>             quiesce_requested_{false};
    std::atomic<bool>             bypass_requested_{false};
    std::atomic<bool>             in_callback_{false};

    const PerennisPluginDescriptor* plugin_desc_     = nullptr;
    void*                           plugin_instance_ = nullptr;

    ParamQueue  param_queue_{};
    ActionQueue action_queue_{};

    float scratch_l_[PERENNIS_MAX_BLOCK_SIZE]{};
    float scratch_r_[PERENNIS_MAX_BLOCK_SIZE]{};

    std::atomic<uint32_t> blocks_processed_{0u};
    std::atomic<uint32_t> nan_inf_clamps_{0u};
    std::atomic<uint32_t> peak_clamps_{0u};
    std::atomic<uint32_t> switch_count_{0u};
    std::atomic<uint32_t> audio_overruns_{0u};
    std::atomic<uint32_t> last_callback_us_{0u};
    std::atomic<uint32_t> peak_callback_us_{0u};
    std::atomic<uint32_t> avg_callback_us_{0u};
};

} // namespace perennis::runtime
