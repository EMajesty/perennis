#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace perennis::dsp {

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float Clamp(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

inline float DbToLinear(float db) {
    return std::pow(10.0f, db * 0.05f);
}

inline float SoftClipTanh(float x) {
    // Fast rational tanh approximation for deterministic, low-CPU saturation
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float FlushDenormal(float x) {
    return (std::fabs(x) < 1e-20f) ? 0.0f : x;
}

/** One-pole parameter smoother to prevent zipper noise on knob changes */
class OnePoleSmoother {
  public:
    void Init(float sample_rate, float time_ms, float initial_value) {
        value_  = initial_value;
        target_ = initial_value;
        SetTimeMs(sample_rate, time_ms);
    }

    void SetTimeMs(float sample_rate, float time_ms) {
        if (sample_rate <= 0.0f || time_ms <= 0.0f) {
            coeff_ = 1.0f;
            return;
        }
        const float samples = sample_rate * (time_ms * 0.001f);
        coeff_              = 1.0f - std::exp(-1.0f / (samples > 1.0f ? samples : 1.0f));
    }

    void SetTarget(float target) { target_ = target; }
    void Snap(float v) { value_ = target_ = v; }
    float Target() const { return target_; }
    float Current() const { return value_; }

    float Process() {
        value_ += coeff_ * (target_ - value_);
        return value_;
    }

  private:
    float value_  = 0.0f;
    float target_ = 0.0f;
    float coeff_  = 1.0f;
};

/** Simple 1-pole DC blocking filter */
class DcBlocker {
  public:
    void Init(float sample_rate, float cutoff_hz = 10.0f) {
        const float w = kTwoPi * cutoff_hz / (sample_rate > 1.0f ? sample_rate : 48000.0f);
        r_            = Clamp(1.0f - w, 0.9f, 0.9999f);
        Reset();
    }

    void Reset() {
        x1_ = 0.0f;
        y1_ = 0.0f;
    }

    float Process(float x) {
        const float y = x - x1_ + r_ * y1_;
        x1_           = x;
        y1_           = FlushDenormal(y);
        return y1_;
    }

  private:
    float r_  = 0.995f;
    float x1_ = 0.0f;
    float y1_ = 0.0f;
};

/** One-pole lowpass damping filter */
class OnePoleLowpass {
  public:
    void SetCutoff(float sample_rate, float cutoff_hz) {
        const float fc = Clamp(cutoff_hz, 20.0f, sample_rate * 0.45f);
        const float x  = std::exp(-kTwoPi * fc / sample_rate);
        a0_            = 1.0f - x;
        b1_            = x;
    }

    void Reset() { z1_ = 0.0f; }

    float Process(float in) {
        z1_ = FlushDenormal(in * a0_ + z1_ * b1_);
        return z1_;
    }

  private:
    float a0_ = 1.0f;
    float b1_ = 0.0f;
    float z1_ = 0.0f;
};

/**
 * External-buffer circular delay line with linear interpolation.
 * Caller provides storage (typically from host SDRAM arena).
 */
class DelayLine {
  public:
    void Init(float* buffer, uint32_t capacity_samples) {
        buffer_   = buffer;
        capacity_ = capacity_samples;
        write_    = 0u;
        Reset();
    }

    void Reset() {
        if (!buffer_) {
            return;
        }
        for (uint32_t i = 0; i < capacity_; ++i) {
            buffer_[i] = 0.0f;
        }
        write_ = 0u;
    }

    uint32_t Capacity() const { return capacity_; }

    void Write(float sample) {
        if (!buffer_ || capacity_ == 0u) {
            return;
        }
        buffer_[write_] = sample;
        if (++write_ >= capacity_) {
            write_ = 0u;
        }
    }

    float Read(float delay_samples) const {
        if (!buffer_ || capacity_ < 2u) {
            return 0.0f;
        }
        const float d     = Clamp(delay_samples, 1.0f, static_cast<float>(capacity_ - 2u));
        const uint32_t d0 = static_cast<uint32_t>(d);
        const float frac  = d - static_cast<float>(d0);

        uint32_t idx0 = (write_ + capacity_ - 1u - d0) % capacity_;
        uint32_t idx1 = (idx0 == 0u) ? (capacity_ - 1u) : (idx0 - 1u);
        return buffer_[idx0] + frac * (buffer_[idx1] - buffer_[idx0]);
    }

  private:
    float*   buffer_   = nullptr;
    uint32_t capacity_ = 0u;
    uint32_t write_    = 0u;
};

} // namespace perennis::dsp
