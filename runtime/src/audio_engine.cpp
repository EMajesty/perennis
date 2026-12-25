#include <perennis/runtime/audio_engine.hpp>
#include <perennis/runtime/container.hpp>

#include <cmath>
#include <cstring>

namespace perennis::runtime {

namespace {

constexpr float kOutputSafetyLimit = 4.0f;

static_assert((kParamQueueCapacity & (kParamQueueCapacity - 1u)) == 0u, "kParamQueueCapacity must be power of two");
static_assert((kActionQueueCapacity & (kActionQueueCapacity - 1u)) == 0u, "kActionQueueCapacity must be power of two");

inline float SanitizeSample(float s, uint32_t& nan_cnt, uint32_t& peak_cnt) {
    if (!std::isfinite(s)) {
        ++nan_cnt;
        return 0.0f;
    }
    if (s > kOutputSafetyLimit) {
        ++peak_cnt;
        return kOutputSafetyLimit;
    }
    if (s < -kOutputSafetyLimit) {
        ++peak_cnt;
        return -kOutputSafetyLimit;
    }
    return s;
}

} // namespace

bool ParamQueue::Push(uint32_t param_id, float value) {
    if (!std::isfinite(value)) {
        drops_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    const uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t next = (head + 1u) & (static_cast<uint32_t>(kParamQueueCapacity) - 1u);
    if (next == tail_.load(std::memory_order_acquire)) {
        drops_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    ring_[head].param_id = param_id;
    ring_[head].value    = value;
    head_.store(next, std::memory_order_release);
    return true;
}

bool ParamQueue::Pop(ParamUpdate& out) {
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) {
        return false;
    }
    out = ring_[tail];
    tail_.store((tail + 1u) & (static_cast<uint32_t>(kParamQueueCapacity) - 1u), std::memory_order_release);
    return true;
}

void ParamQueue::Clear() {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
}

bool ActionQueue::Push(uint32_t action_id, uint32_t event_type, float value) {
    const uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t next = (head + 1u) & (static_cast<uint32_t>(kActionQueueCapacity) - 1u);
    if (next == tail_.load(std::memory_order_acquire)) {
        drops_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    ring_[head].action_id  = action_id;
    ring_[head].event_type = event_type;
    ring_[head].value      = std::isfinite(value) ? value : 0.0f;
    head_.store(next, std::memory_order_release);
    return true;
}

bool ActionQueue::Pop(ActionUpdate& out) {
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) {
        return false;
    }
    out = ring_[tail];
    tail_.store((tail + 1u) & (static_cast<uint32_t>(kActionQueueCapacity) - 1u), std::memory_order_release);
    return true;
}

void ActionQueue::Clear() {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
}

void AudioEngine::Init(float sample_rate,
                       uint32_t max_block_size,
                       float xfade_ms,
                       TimeUsFn time_fn,
                       void* time_ctx) {
    sample_rate_     = sample_rate > 0.0f ? sample_rate : 48000.0f;
    max_block_size_  = (max_block_size > 0u && max_block_size <= PERENNIS_MAX_BLOCK_SIZE)
                           ? max_block_size
                           : 48u;
    block_budget_us_ = static_cast<uint32_t>((static_cast<float>(max_block_size_) * 1000000.0f) / sample_rate_);
    if (block_budget_us_ == 0u) {
        block_budget_us_ = 1u;
    }

    const float samples = sample_rate_ * (xfade_ms > 0.5f ? xfade_ms : 0.5f) * 0.001f;
    xfade_step_         = 1.0f / (samples > 1.0f ? samples : 1.0f);
    wet_gain_           = 0.0f;
    bypass_mix_         = 1.0f;
    time_fn_            = time_fn;
    time_ctx_           = time_ctx;

    plugin_desc_     = nullptr;
    plugin_instance_ = nullptr;
    quiesce_requested_.store(false, std::memory_order_release);
    bypass_requested_.store(false, std::memory_order_release);
    in_callback_.store(false, std::memory_order_release);
    state_.store(AudioEngineState::BypassNoPlugin, std::memory_order_release);
    param_queue_.Clear();
    param_queue_.ResetStats();
    action_queue_.Clear();
    action_queue_.ResetStats();
    blocks_processed_.store(0u, std::memory_order_relaxed);
    nan_inf_clamps_.store(0u, std::memory_order_relaxed);
    peak_clamps_.store(0u, std::memory_order_relaxed);
    switch_count_.store(0u, std::memory_order_relaxed);
    ResetPeakTelemetry();
}

void AudioEngine::RequestQuiesce() {
    quiesce_requested_.store(true, std::memory_order_release);
    AudioEngineState expected = AudioEngineState::BypassNoPlugin;
    state_.compare_exchange_strong(
        expected, AudioEngineState::QuiescedForSwap, std::memory_order_acq_rel, std::memory_order_acquire);
}

void AudioEngine::CancelQuiesce() {
    quiesce_requested_.store(false, std::memory_order_release);
    AudioEngineState st = state_.load(std::memory_order_acquire);
    if (st == AudioEngineState::FadingOutForSwap ||
        (st == AudioEngineState::QuiescedForSwap && plugin_desc_ && plugin_instance_)) {
        state_.compare_exchange_strong(
            st, AudioEngineState::FadingIn, std::memory_order_acq_rel, std::memory_order_acquire);
    } else if (st == AudioEngineState::QuiescedForSwap) {
        state_.compare_exchange_strong(
            st, AudioEngineState::BypassNoPlugin, std::memory_order_acq_rel, std::memory_order_acquire);
    }
}

bool AudioEngine::IsQuiesced() const {
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    return (st == AudioEngineState::QuiescedForSwap ||
            (st == AudioEngineState::BypassNoPlugin && quiesce_requested_.load(std::memory_order_acquire))) &&
           !in_callback_.load(std::memory_order_acquire);
}

void AudioEngine::AttachPlugin(const PerennisPluginDescriptor* desc, void* instance) {
    param_queue_.Clear();
    action_queue_.Clear();
    plugin_desc_     = desc;
    plugin_instance_ = instance;
    wet_gain_        = 0.0f;
    quiesce_requested_.store(false, std::memory_order_release);
    if (desc && instance) {
        switch_count_.fetch_add(1u, std::memory_order_relaxed);
        state_.store(AudioEngineState::FadingIn, std::memory_order_release);
    } else {
        state_.store(AudioEngineState::BypassNoPlugin, std::memory_order_release);
    }
}

void AudioEngine::DetachPlugin() {
    // Only clear pointers when audio ISR is quiesced or no plugin is active
    param_queue_.Clear();
    action_queue_.Clear();
    plugin_desc_     = nullptr;
    plugin_instance_ = nullptr;
    wet_gain_        = 0.0f;
    quiesce_requested_.store(false, std::memory_order_release);
    state_.store(AudioEngineState::BypassNoPlugin, std::memory_order_release);
}

void AudioEngine::SetBypass(bool bypassed) {
    bypass_requested_.store(bypassed, std::memory_order_release);
}

bool AudioEngine::EnqueueParameter(uint32_t param_id, float value) {
    return param_queue_.Push(param_id, value);
}

bool AudioEngine::EnqueueAction(uint32_t action_id, uint32_t event_type, float value) {
    return action_queue_.Push(action_id, event_type, value);
}

void AudioEngine::RunBackgroundIfSafe() {
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    if ((st == AudioEngineState::Active || st == AudioEngineState::FadingIn) &&
        !quiesce_requested_.load(std::memory_order_acquire) &&
        plugin_desc_ && plugin_instance_ && plugin_desc_->vtable.process_background) {
        plugin_desc_->vtable.process_background(plugin_instance_);
    }
}

uint32_t AudioEngine::QueryStatusLeds(float* out_leds, uint32_t max_leds) const {
    if (!out_leds || max_leds == 0u) {
        return 0u;
    }
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    if ((st == AudioEngineState::Active || st == AudioEngineState::FadingIn) &&
        !quiesce_requested_.load(std::memory_order_acquire) &&
        plugin_desc_ && plugin_instance_ && plugin_desc_->vtable.get_status_leds) {
        return plugin_desc_->vtable.get_status_leds(plugin_instance_, out_leds, max_leds);
    }
    return 0u;
}

void AudioEngine::ResetPeakTelemetry() {
    audio_overruns_.store(0u, std::memory_order_relaxed);
    last_callback_us_.store(0u, std::memory_order_relaxed);
    peak_callback_us_.store(0u, std::memory_order_relaxed);
    avg_callback_us_.store(0u, std::memory_order_relaxed);
}

AudioEngineStats AudioEngine::Stats() const {
    AudioEngineStats s{};
    s.blocks_processed   = blocks_processed_.load(std::memory_order_relaxed);
    s.nan_inf_clamps     = nan_inf_clamps_.load(std::memory_order_relaxed);
    s.peak_clamps        = peak_clamps_.load(std::memory_order_relaxed);
    s.switch_count       = switch_count_.load(std::memory_order_relaxed);
    s.param_queue_drops  = param_queue_.DroppedCount();
    s.action_queue_drops = action_queue_.DroppedCount();
    s.audio_overruns     = audio_overruns_.load(std::memory_order_relaxed);
    s.last_callback_us   = last_callback_us_.load(std::memory_order_relaxed);
    s.peak_callback_us   = peak_callback_us_.load(std::memory_order_relaxed);
    s.avg_callback_us    = avg_callback_us_.load(std::memory_order_relaxed);
    s.block_budget_us    = block_budget_us_;
    const float inv_budget = 100.0f / static_cast<float>(block_budget_us_ > 0u ? block_budget_us_ : 1u);
    s.cpu_load_avg_pct   = static_cast<float>(s.avg_callback_us) * inv_budget;
    s.cpu_load_peak_pct  = static_cast<float>(s.peak_callback_us) * inv_budget;
    return s;
}

void AudioEngine::ProcessBlock(const float* const* in,
                               float* const* out,
                               uint32_t num_channels,
                               uint32_t num_frames) {
    if (!in || !out || num_channels == 0u || num_frames == 0u) {
        return;
    }
    if (num_channels > PERENNIS_MAX_AUDIO_CHANNELS) {
        num_channels = PERENNIS_MAX_AUDIO_CHANNELS;
    }
    if (num_frames > PERENNIS_MAX_BLOCK_SIZE) {
        num_frames = PERENNIS_MAX_BLOCK_SIZE;
    }

    in_callback_.store(true, std::memory_order_release);
    const uint32_t t_start = time_fn_ ? time_fn_(time_ctx_) : 0u;

    blocks_processed_.fetch_add(1u, std::memory_order_relaxed);

    AudioEngineState st = state_.load(std::memory_order_acquire);

    // Handle quiesce request from main thread
    if (quiesce_requested_.load(std::memory_order_acquire)) {
        if (st == AudioEngineState::Active || st == AudioEngineState::FadingIn) {
            st = AudioEngineState::FadingOutForSwap;
            state_.store(st, std::memory_order_release);
        } else if (st == AudioEngineState::BypassNoPlugin) {
            st = AudioEngineState::QuiescedForSwap;
            state_.store(st, std::memory_order_release);
        }
    }

    if (st == AudioEngineState::BypassNoPlugin || st == AudioEngineState::QuiescedForSwap ||
        !plugin_desc_ || !plugin_instance_) {
        for (uint32_t ch = 0; ch < num_channels; ++ch) {
            std::memcpy(out[ch], in[ch], sizeof(float) * num_frames);
        }
    } else {
        // Drain lock-free parameter and action queues before DSP processing
        ParamUpdate upd{};
        while (param_queue_.Pop(upd)) {
            plugin_desc_->vtable.set_parameter(plugin_instance_, upd.param_id, upd.value);
        }
        ActionUpdate act{};
        while (action_queue_.Pop(act)) {
            if (DescriptorSupportsActions(plugin_desc_)) {
                plugin_desc_->vtable.on_action(plugin_instance_, act.action_id, act.event_type, act.value);
            }
        }

        float* scratch_ptrs[2] = {scratch_l_, scratch_r_};
        for (uint32_t ch = 0; ch < num_channels; ++ch) {
            std::memset(scratch_ptrs[ch], 0, sizeof(float) * num_frames);
        }

        const bool bypassed        = bypass_requested_.load(std::memory_order_acquire);
        const bool plugin_owns_byp = (plugin_desc_->flags & PERENNIS_PLUGIN_FLAG_OWNS_BYPASS) != 0u;

        PerennisAudioBuffer abuf{};
        abuf.inputs       = in;
        abuf.outputs      = scratch_ptrs;
        abuf.num_channels = num_channels;
        abuf.num_frames   = num_frames;
        abuf.flags        = bypassed ? PERENNIS_AUDIO_FLAG_BYPASSED : PERENNIS_AUDIO_FLAG_NONE;

        plugin_desc_->vtable.process(plugin_instance_, &abuf);

        // If the plugin handles its own internal bypass crossfade (e.g. Terrarium sketches
        // with combo bypass/hold gestures), keep host bypass_mix at 1.0 while still performing
        // host fade-in/fade-out on plugin swaps.
        const float target_bypass_mix = (bypassed && !plugin_owns_byp) ? 0.0f : 1.0f;
        uint32_t    local_nan_clamps  = 0u;
        uint32_t    local_peak_clamps = 0u;

        for (uint32_t i = 0; i < num_frames; ++i) {
            if (st == AudioEngineState::FadingIn) {
                wet_gain_ += xfade_step_;
                if (wet_gain_ >= 1.0f) {
                    wet_gain_ = 1.0f;
                    st        = AudioEngineState::Active;
                    state_.store(st, std::memory_order_release);
                }
            } else if (st == AudioEngineState::FadingOutForSwap) {
                wet_gain_ -= xfade_step_;
                if (wet_gain_ <= 0.0f) {
                    wet_gain_ = 0.0f;
                    st        = AudioEngineState::QuiescedForSwap;
                    state_.store(st, std::memory_order_release);
                }
            }

            if (bypass_mix_ < target_bypass_mix) {
                bypass_mix_ += xfade_step_;
                if (bypass_mix_ > target_bypass_mix) {
                    bypass_mix_ = target_bypass_mix;
                }
            } else if (bypass_mix_ > target_bypass_mix) {
                bypass_mix_ -= xfade_step_;
                if (bypass_mix_ < target_bypass_mix) {
                    bypass_mix_ = target_bypass_mix;
                }
            }

            const float eff_mix = wet_gain_ * bypass_mix_;
            const float dry_mix = 1.0f - eff_mix;

            for (uint32_t ch = 0; ch < num_channels; ++ch) {
                const float wet = SanitizeSample(scratch_ptrs[ch][i], local_nan_clamps, local_peak_clamps);
                const float dry = in[ch][i];
                out[ch][i]      = dry * dry_mix + wet * eff_mix;
            }
        }

        if (local_nan_clamps > 0u) {
            nan_inf_clamps_.fetch_add(local_nan_clamps, std::memory_order_relaxed);
        }
        if (local_peak_clamps > 0u) {
            peak_clamps_.fetch_add(local_peak_clamps, std::memory_order_relaxed);
        }
    }

    if (time_fn_) {
        const uint32_t elapsed = time_fn_(time_ctx_) - t_start; // wrap-safe unsigned delta
        last_callback_us_.store(elapsed, std::memory_order_relaxed);

        uint32_t prev_peak = peak_callback_us_.load(std::memory_order_relaxed);
        while (elapsed > prev_peak &&
               !peak_callback_us_.compare_exchange_weak(prev_peak, elapsed, std::memory_order_relaxed)) {
        }

        const uint32_t prev_avg = avg_callback_us_.load(std::memory_order_relaxed);
        const uint32_t next_avg = (prev_avg == 0u) ? elapsed : ((prev_avg * 15u + elapsed) >> 4u);
        avg_callback_us_.store(next_avg, std::memory_order_relaxed);

        if (elapsed > block_budget_us_) {
            audio_overruns_.fetch_add(1u, std::memory_order_relaxed);
        }
    }

    in_callback_.store(false, std::memory_order_release);
}

} // namespace perennis::runtime
