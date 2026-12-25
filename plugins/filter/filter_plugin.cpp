#include <perennis/dsp_helpers.hpp>
#include <perennis/dsp_plugin.hpp>

#include <cmath>

using namespace perennis;
using namespace perennis::dsp;

namespace {

enum FilterParamId : uint32_t {
    kParamCutoffHz  = 0,
    kParamResonance = 1,
    kParamDriveDb   = 2,
    kParamMix       = 3,
    kParamMode      = 4,
};

const char* const kFilterModeLabels[] = {"Lowpass", "Bandpass", "Highpass"};

const PerennisParamDesc kFilterParams[] = {
    {kParamCutoffHz,  "Cutoff",    "CUT", "Hz", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_TONE,      PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED, 40.0f, 16000.0f, 1800.0f, 0.0f, 0u, nullptr},
    {kParamResonance, "Resonance", "RES", "",   PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_RESONANCE, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,  0.0f,     0.95f,   0.25f, 0.0f, 0u, nullptr},
    {kParamDriveDb,   "Drive",     "DRV", "dB", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DRIVE,     PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,  0.0f,    18.0f,    0.0f, 0.0f, 0u, nullptr},
    {kParamMix,       "Mix",       "MIX", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,       PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,  0.0f,     1.0f,    1.0f, 0.0f, 0u, nullptr},
    {kParamMode,      "Mode",      "MOD", "",   PERENNIS_PARAM_ENUM,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,      PERENNIS_PARAM_FLAG_AUTOMATABLE,                                 0.0f,     2.0f,    0.0f, 1.0f, 3u, kFilterModeLabels},
};

struct ZdfSvfChannel {
    float ic1eq = 0.0f;
    float ic2eq = 0.0f;

    void Reset() {
        ic1eq = 0.0f;
        ic2eq = 0.0f;
    }

    float Process(float v0, float a1, float a2, float a3, float k, uint32_t mode) {
        const float v3 = v0 - ic2eq;
        const float v1 = a1 * ic1eq + a2 * v3;
        const float v2 = ic2eq + a2 * ic1eq + a3 * v3;
        ic1eq          = FlushDenormal(2.0f * v1 - ic1eq);
        ic2eq          = FlushDenormal(2.0f * v2 - ic2eq);

        switch (mode) {
            case 1u: return v1;                           // Bandpass
            case 2u: return v0 - k * v1 - v2;             // Highpass
            default: return v2;                           // Lowpass
        }
    }
};

class FilterPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& /*host*/, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size;
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        cutoff_smooth_.Init(sample_rate_, 12.0f, cutoff_hz_);
        res_smooth_.Init(sample_rate_, 12.0f, resonance_);
        drive_smooth_.Init(sample_rate_, 12.0f, DbToLinear(drive_db_));
        mix_smooth_.Init(sample_rate_, 10.0f, mix_);
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        ch_[0].Reset();
        ch_[1].Reset();
        cutoff_smooth_.Snap(cutoff_hz_);
        res_smooth_.Snap(resonance_);
        drive_smooth_.Snap(DbToLinear(drive_db_));
        mix_smooth_.Snap(mix_);
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        switch (param_id) {
            case kParamCutoffHz:
                cutoff_hz_ = Clamp(value, 40.0f, 16000.0f);
                cutoff_smooth_.SetTarget(cutoff_hz_);
                return PERENNIS_OK;
            case kParamResonance:
                resonance_ = Clamp(value, 0.0f, 0.95f);
                res_smooth_.SetTarget(resonance_);
                return PERENNIS_OK;
            case kParamDriveDb:
                drive_db_ = Clamp(value, 0.0f, 18.0f);
                drive_smooth_.SetTarget(DbToLinear(drive_db_));
                return PERENNIS_OK;
            case kParamMix:
                mix_ = Clamp(value, 0.0f, 1.0f);
                mix_smooth_.SetTarget(mix_);
                return PERENNIS_OK;
            case kParamMode:
                mode_ = static_cast<uint32_t>(Clamp(std::floor(value + 0.5f), 0.0f, 2.0f));
                return PERENNIS_OK;
            default:
                return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        switch (param_id) {
            case kParamCutoffHz:  out_value = cutoff_hz_; return PERENNIS_OK;
            case kParamResonance: out_value = resonance_; return PERENNIS_OK;
            case kParamDriveDb:   out_value = drive_db_; return PERENNIS_OK;
            case kParamMix:       out_value = mix_; return PERENNIS_OK;
            case kParamMode:      out_value = static_cast<float>(mode_); return PERENNIS_OK;
            default:              return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    void Process(const PerennisAudioBuffer& audio) {
        const uint32_t n     = audio.num_frames;
        const uint32_t chans = audio.num_channels > 2u ? 2u : audio.num_channels;
        const float    inv_sr = 1.0f / (sample_rate_ > 1.0f ? sample_rate_ : 48000.0f);

        for (uint32_t i = 0; i < n; ++i) {
            const float fc  = Clamp(cutoff_smooth_.Process(), 30.0f, sample_rate_ * 0.45f);
            const float res = res_smooth_.Process();
            const float drv = drive_smooth_.Process();
            const float mix = mix_smooth_.Process();

            // Cytomic trapezoidal ZDF SVF coefficients
            const float g  = std::tan(kPi * fc * inv_sr);
            const float k  = 2.0f - 1.92f * res;
            const float a1 = 1.0f / (1.0f + g * (g + k));
            const float a2 = g * a1;
            const float a3 = g * a2;

            for (uint32_t c = 0; c < chans; ++c) {
                const float dry = audio.inputs[c][i];
                const float in  = (drv > 1.001f) ? SoftClipTanh(dry * drv) : dry;
                const float wet = ch_[c].Process(in, a1, a2, a3, k, mode_);
                audio.outputs[c][i] = dry * (1.0f - mix) + wet * mix;
            }
        }
    }

  private:
    float           cutoff_hz_ = 1800.0f;
    float           resonance_ = 0.25f;
    float           drive_db_  = 0.0f;
    float           mix_       = 1.0f;
    uint32_t        mode_      = 0u;
    ZdfSvfChannel   ch_[2]{};
    OnePoleSmoother cutoff_smooth_{};
    OnePoleSmoother res_smooth_{};
    OnePoleSmoother drive_smooth_{};
    OnePoleSmoother mix_smooth_{};
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    FilterPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "perennis.filter",
        "Resonant SVF",
        "Perennis",
        "0.1.0",
        PERENNIS_CAT_FILTER,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO,
        PERENNIS_PLUGIN_FLAG_NONE,
        sizeof(FilterPlugin),
        0u,
        static_cast<uint32_t>(sizeof(kFilterParams) / sizeof(kFilterParams[0])),
        kFilterParams,
        PluginAdapter<FilterPlugin>::MakeVTable(),
    }))
