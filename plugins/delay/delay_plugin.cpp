#include <perennis/dsp_helpers.hpp>
#include <perennis/dsp_plugin.hpp>

#include <cmath>

using namespace perennis;
using namespace perennis::dsp;

namespace {

constexpr uint32_t kMaxDelaySamples = 192000u; // 4.0 seconds @ 48 kHz per channel (~1.54 MB total in SDRAM)

enum DelayParamId : uint32_t {
    kParamTimeMs    = 0,
    kParamFeedback  = 1,
    kParamToneHz    = 2,
    kParamModDepth  = 3,
    kParamMix       = 4,
    kParamPingPong  = 5,
};

const PerennisParamDesc kDelayParams[] = {
    {kParamTimeMs,   "Time",      "TIM", "ms", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_TIME,     PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,  20.0f,  3500.0f,  380.0f, 0.0f, 0u, nullptr},
    {kParamFeedback, "Feedback",  "FBK", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FEEDBACK, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,     0.95f,   0.45f, 0.0f, 0u, nullptr},
    {kParamToneHz,   "Tone",      "TON", "Hz", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_TONE,     PERENNIS_PARAM_FLAG_AUTOMATABLE,                                400.0f, 12000.0f, 4500.0f, 0.0f, 0u, nullptr},
    {kParamModDepth, "Mod Depth", "MOD", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DEPTH,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,     1.0f,    0.15f, 0.0f, 0u, nullptr},
    {kParamMix,      "Mix",       "MIX", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,      PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,     1.0f,    0.35f, 0.0f, 0u, nullptr},
    {kParamPingPong, "Ping-Pong", "PNG", "",   PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE,                                  0.0f,     1.0f,    1.0f, 1.0f, 0u, nullptr},
};

class DelayPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& host, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size;

        // Allocate large stereo delay buffers from host-managed 64 MB SDRAM arena
        float* buf_l = AllocSdram<float>(host, kMaxDelaySamples);
        float* buf_r = AllocSdram<float>(host, kMaxDelaySamples);
        if (!buf_l || !buf_r) {
            return PERENNIS_ERR_OUT_OF_SDRAM;
        }
        line_l_.Init(buf_l, kMaxDelaySamples);
        line_r_.Init(buf_r, kMaxDelaySamples);
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        time_smooth_.Init(sample_rate_, 60.0f, MsToSamples(time_ms_));
        fb_smooth_.Init(sample_rate_, 15.0f, feedback_);
        mix_smooth_.Init(sample_rate_, 15.0f, mix_);
        mod_smooth_.Init(sample_rate_, 20.0f, mod_depth_);
        lp_l_.SetCutoff(sample_rate_, tone_hz_);
        lp_r_.SetCutoff(sample_rate_, tone_hz_);
        dc_l_.Init(sample_rate_, 12.0f);
        dc_r_.Init(sample_rate_, 12.0f);
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        line_l_.Reset();
        line_r_.Reset();
        lp_l_.Reset();
        lp_r_.Reset();
        dc_l_.Reset();
        dc_r_.Reset();
        lfo_phase_   = 0.0f;
        tempo_phase_ = 0.0f;
        time_smooth_.Snap(MsToSamples(time_ms_));
        fb_smooth_.Snap(feedback_);
        mix_smooth_.Snap(mix_);
        mod_smooth_.Snap(mod_depth_);
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        switch (param_id) {
            case kParamTimeMs:
                time_ms_ = Clamp(value, 20.0f, 3500.0f);
                time_smooth_.SetTarget(MsToSamples(time_ms_));
                return PERENNIS_OK;
            case kParamFeedback:
                feedback_ = Clamp(value, 0.0f, 0.95f);
                fb_smooth_.SetTarget(feedback_);
                return PERENNIS_OK;
            case kParamToneHz:
                tone_hz_ = Clamp(value, 400.0f, 12000.0f);
                lp_l_.SetCutoff(sample_rate_, tone_hz_);
                lp_r_.SetCutoff(sample_rate_, tone_hz_);
                return PERENNIS_OK;
            case kParamModDepth:
                mod_depth_ = Clamp(value, 0.0f, 1.0f);
                mod_smooth_.SetTarget(mod_depth_);
                return PERENNIS_OK;
            case kParamMix:
                mix_ = Clamp(value, 0.0f, 1.0f);
                mix_smooth_.SetTarget(mix_);
                return PERENNIS_OK;
            case kParamPingPong:
                ping_pong_ = value >= 0.5f;
                return PERENNIS_OK;
            default:
                return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        switch (param_id) {
            case kParamTimeMs:   out_value = time_ms_; return PERENNIS_OK;
            case kParamFeedback: out_value = feedback_; return PERENNIS_OK;
            case kParamToneHz:   out_value = tone_hz_; return PERENNIS_OK;
            case kParamModDepth: out_value = mod_depth_; return PERENNIS_OK;
            case kParamMix:      out_value = mix_; return PERENNIS_OK;
            case kParamPingPong: out_value = ping_pong_ ? 1.0f : 0.0f; return PERENNIS_OK;
            default:             return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    void Process(const PerennisAudioBuffer& audio) {
        const uint32_t n        = audio.num_frames;
        const bool     stereo   = audio.num_channels >= 2u;
        const bool     bypassed = (audio.flags & PERENNIS_AUDIO_FLAG_BYPASSED) != 0u;
        const float    lfo_inc  = kTwoPi * 0.45f / (sample_rate_ > 1.0f ? sample_rate_ : 48000.0f);
        const float    max_mod  = 0.0025f * sample_rate_; // +/- 2.5 ms chorus shimmer

        for (uint32_t i = 0; i < n; ++i) {
            const float delay_samps = time_smooth_.Process();
            const float fb          = fb_smooth_.Process();
            const float mix         = mix_smooth_.Process();
            const float mod         = mod_smooth_.Process();

            lfo_phase_ += lfo_inc;
            if (lfo_phase_ >= kTwoPi) {
                lfo_phase_ -= kTwoPi;
            }
            const float mod_l = std::sin(lfo_phase_) * mod * max_mod;
            const float mod_r = std::cos(lfo_phase_) * mod * max_mod;

            const float in_l = audio.inputs[0][i];
            const float in_r = stereo ? audio.inputs[1][i] : in_l;

            const float feed_l = bypassed ? 0.0f : in_l;
            const float feed_r = bypassed ? 0.0f : in_r;

            const float tap_l = line_l_.Read(delay_samps + mod_l);
            const float tap_r = line_r_.Read(delay_samps + mod_r);

            const float filt_l = dc_l_.Process(lp_l_.Process(tap_l));
            const float filt_r = dc_r_.Process(lp_r_.Process(tap_r));

            float next_l = 0.0f;
            float next_r = 0.0f;
            if (ping_pong_) {
                const float mono_feed = 0.5f * (feed_l + feed_r);
                next_l                = SoftClipTanh(mono_feed + filt_r * fb);
                next_r                = SoftClipTanh(filt_l * fb);
            } else {
                next_l = SoftClipTanh(feed_l + filt_l * fb);
                next_r = SoftClipTanh(feed_r + filt_r * fb);
            }

            line_l_.Write(next_l);
            line_r_.Write(next_r);

            audio.outputs[0][i] = in_l * (1.0f - mix) + tap_l * mix;
            if (stereo) {
                audio.outputs[1][i] = in_r * (1.0f - mix) + tap_r * mix;
            }
        }
    }

    void ProcessBackground() {
        // Non-RT tempo LED pulse update (~200 Hz background tick)
        const float period_ticks = (time_ms_ * 0.2f) > 1.0f ? (time_ms_ * 0.2f) : 1.0f;
        tempo_phase_ += 1.0f / period_ticks;
        if (tempo_phase_ >= 1.0f) {
            tempo_phase_ -= 1.0f;
        }
        led_pulse_ = tempo_phase_ < 0.25f ? 1.0f : 0.0f;
        ++background_ticks_;
    }

    uint32_t GetStatusLeds(float* out_led_values, uint32_t max_leds) const {
        if (max_leds == 0u || !out_led_values) {
            return 0u;
        }
        out_led_values[0] = led_pulse_;
        return 1u;
    }

  private:
    float MsToSamples(float ms) const {
        const float s = ms * 0.001f * (sample_rate_ > 1.0f ? sample_rate_ : 48000.0f);
        return Clamp(s, 16.0f, static_cast<float>(kMaxDelaySamples - 64u));
    }

    float           time_ms_   = 380.0f;
    float           feedback_  = 0.45f;
    float           tone_hz_   = 4500.0f;
    float           mod_depth_ = 0.15f;
    float           mix_       = 0.35f;
    bool            ping_pong_ = true;

    DelayLine       line_l_{};
    DelayLine       line_r_{};
    OnePoleLowpass  lp_l_{};
    OnePoleLowpass  lp_r_{};
    DcBlocker       dc_l_{};
    DcBlocker       dc_r_{};
    OnePoleSmoother time_smooth_{};
    OnePoleSmoother fb_smooth_{};
    OnePoleSmoother mix_smooth_{};
    OnePoleSmoother mod_smooth_{};

    float           lfo_phase_        = 0.0f;
    float           tempo_phase_      = 0.0f;
    float           led_pulse_        = 0.0f;
    uint32_t        background_ticks_ = 0u;
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    DelayPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "perennis.delay",
        "SDRAM Stereo Delay",
        "Perennis",
        "0.1.0",
        PERENNIS_CAT_DELAY,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO | PERENNIS_IO_MONO_TO_STEREO,
        PERENNIS_PLUGIN_FLAG_HAS_BACKGROUND | PERENNIS_PLUGIN_FLAG_TAIL_ON_BYPASS,
        sizeof(DelayPlugin),
        2u * kMaxDelaySamples * sizeof(float),
        static_cast<uint32_t>(sizeof(kDelayParams) / sizeof(kDelayParams[0])),
        kDelayParams,
        PluginAdapter<DelayPlugin>::MakeVTable(),
    }))
