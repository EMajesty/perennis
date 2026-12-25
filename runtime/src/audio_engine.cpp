#include <perennis/runtime/audio_engine.hpp>

#include <cmath>
#include <cstring>

namespace perennis::runtime {

namespace {

constexpr float kOutputSafetyLimit = 4.0f;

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
    const uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t next = (head + 1u) % kParamQueueCapacity;
    if (next == tail_.load(std::memory_order_acquire)) {
        return false; // Queue full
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
    tail_.store((tail + 1u) % kParamQueueCapacity, std::memory_order_release);
    return true;
}

void ParamQueue::Clear() {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
}

void AudioEngine::Init(float sample_rate, uint32_t max_block_size, float xfade_ms) {
    sample_rate_    = sample_rate > 0.0f ? sample_rate : 48000.0f;
    max_block_size_ = (max_block_size > 0u && max_block_size <= PERENNIS_MAX_BLOCK_SIZE)
                          ? max_block_size
                          : 48u;
    const float samples = sample_rate_ * (xfade_ms > 0.5f ? xfade_ms : 0.5f) * 0.001f;
    xfade_step_         = 1.0f / (samples > 1.0f ? samples : 1.0f);
    wet_gain_           = 0.0f;
    bypass_mix_         = 1.0f;
    plugin_desc_        = nullptr;
    plugin_instance_    = nullptr;
    quiesce_requested_.store(false, std::memory_order_release);
    bypass_requested_.store(false, std::memory_order_release);
    state_.store(AudioEngineState::BypassNoPlugin, std::memory_order_release);
    param_queue_.Clear();
}

void AudioEngine::RequestQuiesce() {
    quiesce_requested_.store(true, std::memory_order_release);
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    if (st == AudioEngineState::BypassNoPlugin) {
        state_.store(AudioEngineState::QuiescedForSwap, std::memory_order_release);
    }
}

bool AudioEngine::IsQuiesced() const {
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    return st == AudioEngineState::QuiescedForSwap ||
           (st == AudioEngineState::BypassNoPlugin && quiesce_requested_.load(std::memory_order_acquire));
}

void AudioEngine::AttachPlugin(const PerennisPluginDescriptor* desc, void* instance) {
    param_queue_.Clear();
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
    param_queue_.Clear();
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

void AudioEngine::RunBackgroundIfSafe() {
    const AudioEngineState st = state_.load(std::memory_order_acquire);
    if ((st == AudioEngineState::Active || st == AudioEngineState::FadingIn) &&
        !quiesce_requested_.load(std::memory_order_acquire) &&
        plugin_desc_ && plugin_instance_ && plugin_desc_->vtable.process_background) {
        plugin_desc_->vtable.process_background(plugin_instance_);
    }
}

AudioEngineStats AudioEngine::Stats() const {
    AudioEngineStats s{};
    s.blocks_processed = blocks_processed_.load(std::memory_order_relaxed);
    s.nan_inf_clamps   = nan_inf_clamps_.load(std::memory_order_relaxed);
    s.peak_clamps      = peak_clamps_.load(std::memory_order_relaxed);
    s.switch_count     = switch_count_.load(std::memory_order_relaxed);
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

    // No plugin or quiesced: clean dry pass-through
    if (st == AudioEngineState::BypassNoPlugin || st == AudioEngineState::QuiescedForSwap ||
        !plugin_desc_ || !plugin_instance_) {
        for (uint32_t ch = 0; ch < num_channels; ++ch) {
            std::memcpy(out[ch], in[ch], sizeof(float) * num_frames);
        }
        return;
    }

    // Drain pending parameter updates on the audio thread (lock-free, deterministic)
    ParamUpdate upd{};
    while (param_queue_.Pop(upd)) {
        plugin_desc_->vtable.set_parameter(plugin_instance_, upd.param_id, upd.value);
    }

    // Run plugin into scratch buffers so crossfading & safety sanitization never corrupt in-place I/O
    float* scratch_ptrs[2] = {scratch_l_, scratch_r_};
    for (uint32_t ch = 0; ch < num_channels; ++ch) {
        std::memset(scratch_ptrs[ch], 0, sizeof(float) * num_frames);
    }

    const bool bypassed = bypass_requested_.load(std::memory_order_acquire);

    PerennisAudioBuffer abuf{};
    abuf.inputs       = in;
    abuf.outputs      = scratch_ptrs;
    abuf.num_channels = num_channels;
    abuf.num_frames   = num_frames;
    abuf.flags        = bypassed ? PERENNIS_AUDIO_FLAG_BYPASSED : PERENNIS_AUDIO_FLAG_NONE;

    plugin_desc_->vtable.process(plugin_instance_, &abuf);

    const float target_bypass_mix = bypassed ? 0.0f : 1.0f;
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

} // namespace perennis::runtime
