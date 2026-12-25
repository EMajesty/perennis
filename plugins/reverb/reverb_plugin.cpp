#include <perennis/dsp_helpers.hpp>
#include <perennis/dsp_plugin.hpp>

#include <cmath>

using namespace perennis;
using namespace perennis::dsp;

namespace {

constexpr uint32_t kNumFdnLines         = 8u;
constexpr uint32_t kMaxFdnLineSamples   = 12000u; // Up to 250 ms per line
constexpr uint32_t kMaxPredelaySamples  = 12000u; // Up to 250 ms stereo predelay

// Mutually prime base delay lengths (at 48 kHz) for smooth, metallic-free diffusion
constexpr float kBaseLineLengths[kNumFdnLines] = {
    1499.0f, 1847.0f, 2213.0f, 2657.0f,
    3083.0f, 3541.0f, 4057.0f, 4639.0f,
};

enum ReverbParamId : uint32_t {
    kParamDecaySec    = 0,
    kParamDampingHz   = 1,
    kParamSize        = 2,
    kParamPredelayMs  = 3,
    kParamMix         = 4,
    kParamFreeze      = 5,
};

const PerennisParamDesc kReverbParams[] = {
    {kParamDecaySec,   "Decay",    "DCY", "s",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_DECAY,  PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.3f,    12.0f,    2.5f, 0.0f, 0u, nullptr},
    {kParamDampingHz,  "Damping",  "DMP", "Hz", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_TONE,   PERENNIS_PARAM_FLAG_AUTOMATABLE,                                800.0f, 14000.0f, 5500.0f, 0.0f, 0u, nullptr},
    {kParamSize,       "Size",     "SIZ", "x",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_TIME,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.5f,     1.5f,    1.0f, 0.0f, 0u, nullptr},
    {kParamPredelayMs, "Predelay", "PRE", "ms", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DEPTH,  PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,   200.0f,   20.0f, 0.0f, 0u, nullptr},
    {kParamMix,        "Mix",      "MIX", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,     1.0f,    0.35f, 0.0f, 0u, nullptr},
    {kParamFreeze,     "Freeze",   "FRZ", "",   PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE, PERENNIS_PARAM_FLAG_AUTOMATABLE,                                  0.0f,     1.0f,    0.0f, 1.0f, 0u, nullptr},
};

// Orthogonal 8x8 Walsh-Hadamard mixing transform (energy-preserving, 1/sqrt(8) scaling)
inline void Hadamard8(float x[kNumFdnLines]) {
    constexpr float kNorm = 0.35355339059f; // 1 / sqrt(8)
    for (uint32_t i = 0; i < 8u; i += 2u) {
        const float a = x[i];
        const float b = x[i + 1u];
        x[i]          = a + b;
        x[i + 1u]     = a - b;
    }
    for (uint32_t i = 0; i < 8u; i += 4u) {
        for (uint32_t j = 0; j < 2u; ++j) {
            const float a = x[i + j];
            const float b = x[i + j + 2u];
            x[i + j]      = a + b;
            x[i + j + 2u] = a - b;
        }
    }
    for (uint32_t j = 0; j < 4u; ++j) {
        const float a = x[j];
        const float b = x[j + 4u];
        x[j]          = (a + b) * kNorm;
        x[j + 4u]     = (a - b) * kNorm;
    }
}

class ReverbPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& host, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size;

        // Allocate all predelay and FDN delay buffers in host-managed SDRAM arena
        float* pre_l = AllocSdram<float>(host, kMaxPredelaySamples);
        float* pre_r = AllocSdram<float>(host, kMaxPredelaySamples);
        if (!pre_l || !pre_r) {
            return PERENNIS_ERR_OUT_OF_SDRAM;
        }
        predelay_l_.Init(pre_l, kMaxPredelaySamples);
        predelay_r_.Init(pre_r, kMaxPredelaySamples);

        for (uint32_t k = 0; k < kNumFdnLines; ++k) {
            float* line_buf = AllocSdram<float>(host, kMaxFdnLineSamples);
            if (!line_buf) {
                return PERENNIS_ERR_OUT_OF_SDRAM;
            }
            fdn_[k].Init(line_buf, kMaxFdnLineSamples);
        }
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        decay_smooth_.Init(sample_rate_, 25.0f, decay_sec_);
        size_smooth_.Init(sample_rate_, 40.0f, size_);
        predelay_smooth_.Init(sample_rate_, 25.0f, MsToPredelay(predelay_ms_));
        mix_smooth_.Init(sample_rate_, 15.0f, mix_);
        for (uint32_t k = 0; k < kNumFdnLines; ++k) {
            damp_[k].SetCutoff(sample_rate_, damping_hz_);
        }
        dc_l_.Init(sample_rate_, 15.0f);
        dc_r_.Init(sample_rate_, 15.0f);
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        predelay_l_.Reset();
        predelay_r_.Reset();
        for (uint32_t k = 0; k < kNumFdnLines; ++k) {
            fdn_[k].Reset();
            damp_[k].Reset();
        }
        dc_l_.Reset();
        dc_r_.Reset();
        lfo_phase_ = 0.0f;
        decay_smooth_.Snap(decay_sec_);
        size_smooth_.Snap(size_);
        predelay_smooth_.Snap(MsToPredelay(predelay_ms_));
        mix_smooth_.Snap(mix_);
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        switch (param_id) {
            case kParamDecaySec:
                decay_sec_ = Clamp(value, 0.3f, 12.0f);
                decay_smooth_.SetTarget(decay_sec_);
                return PERENNIS_OK;
            case kParamDampingHz:
                damping_hz_ = Clamp(value, 800.0f, 14000.0f);
                for (uint32_t k = 0; k < kNumFdnLines; ++k) {
                    damp_[k].SetCutoff(sample_rate_, damping_hz_);
                }
                return PERENNIS_OK;
            case kParamSize:
                size_ = Clamp(value, 0.5f, 1.5f);
                size_smooth_.SetTarget(size_);
                return PERENNIS_OK;
            case kParamPredelayMs:
                predelay_ms_ = Clamp(value, 0.0f, 200.0f);
                predelay_smooth_.SetTarget(MsToPredelay(predelay_ms_));
                return PERENNIS_OK;
            case kParamMix:
                mix_ = Clamp(value, 0.0f, 1.0f);
                mix_smooth_.SetTarget(mix_);
                return PERENNIS_OK;
            case kParamFreeze:
                freeze_ = value >= 0.5f;
                return PERENNIS_OK;
            default:
                return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        switch (param_id) {
            case kParamDecaySec:   out_value = decay_sec_; return PERENNIS_OK;
            case kParamDampingHz:  out_value = damping_hz_; return PERENNIS_OK;
            case kParamSize:       out_value = size_; return PERENNIS_OK;
            case kParamPredelayMs: out_value = predelay_ms_; return PERENNIS_OK;
            case kParamMix:        out_value = mix_; return PERENNIS_OK;
            case kParamFreeze:     out_value = freeze_ ? 1.0f : 0.0f; return PERENNIS_OK;
            default:               return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    void Process(const PerennisAudioBuffer& audio) {
        const uint32_t n        = audio.num_frames;
        const bool     stereo   = audio.num_channels >= 2u;
        const bool     bypassed = (audio.flags & PERENNIS_AUDIO_FLAG_BYPASSED) != 0u;
        const float    sr       = sample_rate_ > 1.0f ? sample_rate_ : 48000.0f;
        const float    sr_scale = sr / 48000.0f;
        const float    lfo_inc  = kTwoPi * 0.31f / sr;

        for (uint32_t i = 0; i < n; ++i) {
            const float decay  = decay_smooth_.Process();
            const float sz     = size_smooth_.Process();
            const float pre_s  = predelay_smooth_.Process();
            const float mix    = mix_smooth_.Process();

            lfo_phase_ += lfo_inc;
            if (lfo_phase_ >= kTwoPi) {
                lfo_phase_ -= kTwoPi;
            }
            const float mod_sin = std::sin(lfo_phase_) * 7.0f;
            const float mod_cos = std::cos(lfo_phase_) * 7.0f;

            const float dry_l = audio.inputs[0][i];
            const float dry_r = stereo ? audio.inputs[1][i] : dry_l;

            predelay_l_.Write(dry_l);
            predelay_r_.Write(dry_r);

            const float in_l = (bypassed || freeze_) ? 0.0f : predelay_l_.Read(pre_s);
            const float in_r = (bypassed || freeze_) ? 0.0f : predelay_r_.Read(pre_s);

            float taps[kNumFdnLines];
            float line_len[kNumFdnLines];
            for (uint32_t k = 0; k < kNumFdnLines; ++k) {
                const float m = ((k & 1u) == 0u) ? mod_sin : mod_cos;
                const float d = Clamp(kBaseLineLengths[k] * sz * sr_scale + m,
                                      32.0f,
                                      static_cast<float>(kMaxFdnLineSamples - 16u));
                line_len[k]   = d;
                taps[k]       = fdn_[k].Read(d);
            }

            // Stereo output tap sum (decorrelated signs)
            const float wet_l = dc_l_.Process(0.35f * (taps[0] + taps[2] - taps[4] + taps[6]));
            const float wet_r = dc_r_.Process(0.35f * (taps[1] - taps[3] + taps[5] + taps[7]));

            // Orthogonal Hadamard feedback mixing
            Hadamard8(taps);

            // Compute RT60 per-line gain: g_k = 10^(-3 * L_k / (sr * decay))
            for (uint32_t k = 0; k < kNumFdnLines; ++k) {
                float fb_sample = taps[k];
                if (!freeze_) {
                    fb_sample      = damp_[k].Process(fb_sample);
                    const float g  = std::exp(-6.90775528f * line_len[k] / (sr * decay));
                    fb_sample     *= Clamp(g, 0.0f, 0.995f);
                } else {
                    fb_sample = SoftClipTanh(fb_sample * 0.9995f);
                }
                const float inject = ((k & 1u) == 0u ? in_l : in_r) * 0.35f;
                fdn_[k].Write(SoftClipTanh(fb_sample + inject));
            }

            audio.outputs[0][i] = dry_l * (1.0f - mix) + wet_l * mix;
            if (stereo) {
                audio.outputs[1][i] = dry_r * (1.0f - mix) + wet_r * mix;
            }
        }
    }

  private:
    float MsToPredelay(float ms) const {
        const float s = ms * 0.001f * (sample_rate_ > 1.0f ? sample_rate_ : 48000.0f);
        return Clamp(s, 1.0f, static_cast<float>(kMaxPredelaySamples - 16u));
    }

    float           decay_sec_   = 2.5f;
    float           damping_hz_  = 5500.0f;
    float           size_        = 1.0f;
    float           predelay_ms_ = 20.0f;
    float           mix_         = 0.35f;
    bool            freeze_      = false;

    DelayLine       predelay_l_{};
    DelayLine       predelay_r_{};
    DelayLine       fdn_[kNumFdnLines]{};
    OnePoleLowpass  damp_[kNumFdnLines]{};
    DcBlocker       dc_l_{};
    DcBlocker       dc_r_{};
    OnePoleSmoother decay_smooth_{};
    OnePoleSmoother size_smooth_{};
    OnePoleSmoother predelay_smooth_{};
    OnePoleSmoother mix_smooth_{};
    float           lfo_phase_ = 0.0f;
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    ReverbPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "perennis.reverb",
        "SDRAM FDN Reverb",
        "Perennis",
        "0.1.0",
        PERENNIS_CAT_REVERB,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO | PERENNIS_IO_MONO_TO_STEREO,
        PERENNIS_PLUGIN_FLAG_TAIL_ON_BYPASS | PERENNIS_PLUGIN_FLAG_HAS_FREEZE,
        sizeof(ReverbPlugin),
        (2u * kMaxPredelaySamples + kNumFdnLines * kMaxFdnLineSamples) * sizeof(float),
        static_cast<uint32_t>(sizeof(kReverbParams) / sizeof(kReverbParams[0])),
        kReverbParams,
        PluginAdapter<ReverbPlugin>::MakeVTable(),
    }))
