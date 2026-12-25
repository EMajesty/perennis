#pragma once

#include <perennis/abi.h>
#include <perennis/dsp_plugin.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

/*
 * Perennis Terrarium / DaisyDuino Compatibility Layer
 *
 * Enables porting PedalPCB Terrarium & DaisyDuino sketches (such as
 * VeePedalDude/CompletedFX) into independently compiled, hardware-independent
 * Perennis native plugins (.prx) without rewriting their DSP algorithms or
 * linking libDaisy / Arduino HAL.
 *
 * Host retains exclusive ownership of audio DMA, ADC, GPIO, LEDs, and SDRAM;
 * VirtualTerrarium maps Perennis ABI parameters, ABI v1.1 footswitch actions,
 * background processing, and status LEDs onto the familiar Terrarium API.
 */

#ifndef PI_F
#define PI_F 3.14159265358979323846f
#endif

#ifndef TWOPI_F
#define TWOPI_F 6.28318530717958647692f
#endif

#ifndef DSY_SDRAM_BSS
#if defined(PERENNIS_PLUGIN_ARM_TARGET)
#define DSY_SDRAM_BSS __attribute__((section(".sdram_bss")))
#else
#define DSY_SDRAM_BSS
#endif
#endif

#ifndef COMPILER_FENCE
#define COMPILER_FENCE() __asm__ volatile("" ::: "memory")
#endif

namespace perennis::compat {

inline float fclamp(float in, float min_v, float max_v) {
    return in < min_v ? min_v : (in > max_v ? max_v : in);
}

inline void fonepole(float& out, float in, float coeff) {
    out += coeff * (in - out);
}

enum TerrariumControl {
    KNOB_1       = 0,
    KNOB_2       = 1,
    KNOB_3       = 2,
    KNOB_4       = 3,
    KNOB_5       = 4,
    KNOB_6       = 5,
    SWITCH_1     = 0,
    SWITCH_2     = 1,
    SWITCH_3     = 2,
    SWITCH_4     = 3,
    FOOTSWITCH_1 = 0,
    FOOTSWITCH_2 = 1,
    LED_1        = 0,
    LED_2        = 1,
};

/**
 * Drop-in virtual replacement for PedalPCB Terrarium / TerrariumDuino hardware
 * helper. Driven strictly by Perennis ABI parameter & action callbacks.
 */
class VirtualTerrarium {
  public:
    void Init(float sample_rate, uint32_t block_size) {
        sample_rate_ = sample_rate > 0.0f ? sample_rate : 48000.0f;
        block_size_  = block_size > 0u ? block_size : 48u;
        xfade_step_  = 1.0f / (0.010f * sample_rate_); // 10 ms bypass crossfade
        mix_         = effect_on_ ? 1.0f : 0.0f;
        sim_time_us_ = 0u;
        for (int i = 0; i < 6; ++i) {
            smooth_[i] = raw_[i];
        }
        for (int i = 0; i < 4; ++i) {
            sw_prev_[i] = sw_state_[i];
        }
        for (int i = 0; i < 2; ++i) {
            fs_prev_[i]   = fs_state_[i];
            fs_rising_[i] = false;
        }
    }

    void SetDefaultKnobs(const float defaults[6]) {
        for (int i = 0; i < 6; ++i) {
            raw_[i] = smooth_[i] = fclamp(defaults[i], 0.0f, 1.0f);
        }
    }

    void SetDefaultSwitches(const bool defaults[4]) {
        for (int i = 0; i < 4; ++i) {
            sw_state_[i] = sw_prev_[i] = defaults[i];
        }
    }

    /** Called by sketch loop() — host owns ADC/LED hardware */
    void Poll() {}

    /** Called once at top of sketch AudioCallback */
    void Process() {
        for (int i = 0; i < 6; ++i) {
            smooth_[i] += 0.1f * (raw_[i] - smooth_[i]);
        }
        for (int i = 0; i < 4; ++i) {
            sw_prev_[i] = sw_state_[i];
        }
        for (int i = 0; i < 2; ++i) {
            fs_rising_[i] = (fs_state_[i] && !fs_prev_[i]) || fs_tap_latched_[i];
            fs_tap_latched_[i] = false;
            fs_prev_[i]   = fs_state_[i];
        }
        if (use_bypass_ && fs_rising_[FOOTSWITCH_1]) {
            effect_on_ = !effect_on_;
        }
    }

    /** Called once per audio sample for FS1 bypass crossfade */
    float Output(float dry, float wet) {
        const float target = effect_on_ ? 1.0f : 0.0f;
        if (mix_ < target) {
            mix_ = fminf(target, mix_ + xfade_step_);
        } else if (mix_ > target) {
            mix_ = fmaxf(target, mix_ - xfade_step_);
        }
        return dry + mix_ * (wet - dry);
    }

    float Knob(int k) const { return (k >= 0 && k < 6) ? smooth_[k] : 0.0f; }
    float KnobRaw(int k) const { return (k >= 0 && k < 6) ? raw_[k] : 0.0f; }
    bool  Switch(int s) const { return (s >= 0 && s < 4) ? sw_state_[s] : false; }
    bool  FootswitchPressed(int f) const { return (f >= 0 && f < 2) ? fs_state_[f] : false; }
    bool  FootswitchTapped(int f) const { return (f >= 0 && f < 2) ? fs_rising_[f] : false; }
    bool  EffectOn() const { return effect_on_; }
    void  SetEffectOn(bool on) { effect_on_ = on; }
    void  SetLed(int l, bool on) {
        if (l >= 0 && l < 2) {
            led_[l] = on;
        }
    }
    void UseFootswitch1ForBypass(bool use) { use_bypass_ = use; }

    /* ---- Host ABI bridge methods ---- */
    void SetKnobTarget(int k, float norm_0_1) {
        if (k >= 0 && k < 6) {
            raw_[k] = fclamp(norm_0_1, 0.0f, 1.0f);
        }
    }

    void SnapKnobs() {
        for (int i = 0; i < 6; ++i) {
            smooth_[i] = raw_[i];
        }
    }

    void SetSwitchState(int s, bool on) {
        if (s >= 0 && s < 4) {
            sw_state_[s] = on;
        }
    }

    void HandleAction(uint32_t action_id, uint32_t event_type, float value) {
        if (action_id == PERENNIS_ACTION_BYPASS_FS) {
            if (event_type == PERENNIS_ACTION_PRESS) {
                fs_state_[FOOTSWITCH_1] = true;
            } else if (event_type == PERENNIS_ACTION_RELEASE) {
                fs_state_[FOOTSWITCH_1] = false;
            } else if (event_type == PERENNIS_ACTION_TAP) {
                fs_tap_latched_[FOOTSWITCH_1] = true;
            } else if (event_type == PERENNIS_ACTION_TOGGLE) {
                effect_on_ = (value >= 0.5f);
            }
        } else if (action_id == PERENNIS_ACTION_AUX_1) {
            if (event_type == PERENNIS_ACTION_PRESS) {
                fs_state_[FOOTSWITCH_2] = true;
            } else if (event_type == PERENNIS_ACTION_RELEASE) {
                fs_state_[FOOTSWITCH_2] = false;
            } else if (event_type == PERENNIS_ACTION_TAP) {
                fs_tap_latched_[FOOTSWITCH_2] = true;
            } else if (event_type == PERENNIS_ACTION_TOGGLE) {
                fs_state_[FOOTSWITCH_2] = (value >= 0.5f);
            }
        } else if (action_id == PERENNIS_ACTION_COMBO_1_2) {
            const bool pressed      = (event_type == PERENNIS_ACTION_PRESS) || (value >= 0.5f);
            fs_state_[FOOTSWITCH_1] = pressed;
            fs_state_[FOOTSWITCH_2] = pressed;
        }
    }

    uint32_t ExportLeds(float* out_leds, uint32_t max_leds) const {
        if (!out_leds || max_leds == 0u) {
            return 0u;
        }
        out_leds[0] = (effect_on_ || led_[LED_1]) ? 1.0f : 0.0f;
        if (max_leds >= 2u) {
            out_leds[1] = led_[LED_2] ? 1.0f : 0.0f;
            return 2u;
        }
        return 1u;
    }

    void AdvanceBlockTime(uint32_t num_frames) {
        const uint64_t delta =
            (static_cast<uint64_t>(num_frames) * 1000000ull) / static_cast<uint64_t>(sample_rate_ > 1.0f ? sample_rate_ : 48000.0f);
        sim_time_us_ += delta;
    }

    uint32_t Micros() const { return static_cast<uint32_t>(sim_time_us_); }
    uint32_t Millis() const { return static_cast<uint32_t>(sim_time_us_ / 1000ull); }
    float    SampleRate() const { return sample_rate_; }
    uint32_t BlockSize() const { return block_size_; }

  private:
    float    sample_rate_     = 48000.0f;
    uint32_t block_size_      = 48u;
    float    raw_[6]{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    float    smooth_[6]{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    bool     sw_state_[4]{};
    bool     sw_prev_[4]{};
    bool     fs_state_[2]{};
    bool     fs_prev_[2]{};
    bool     fs_tap_latched_[2]{};
    bool     fs_rising_[2]{};
    bool     led_[2]{};
    bool     effect_on_       = true;
    bool     use_bypass_      = true;
    float    mix_             = 1.0f;
    float    xfade_step_      = 0.0020833f;
    uint64_t sim_time_us_     = 0u;
};

} // namespace perennis::compat
