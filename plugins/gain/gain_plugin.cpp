#include <perennis/dsp_helpers.hpp>
#include <perennis/dsp_plugin.hpp>

using namespace perennis;
using namespace perennis::dsp;

namespace {

enum GainParamId : uint32_t {
    kParamDriveDb   = 0,
    kParamOutputDb  = 1,
    kParamMix       = 2,
    kParamSoftClip  = 3,
};

const PerennisParamDesc kGainParams[] = {
    {kParamDriveDb,  "Drive",     "DRV", "dB", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_BIPOLAR, PERENNIS_ROLE_DRIVE, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED, -24.0f, 24.0f, 0.0f, 0.0f, 0u, nullptr},
    {kParamOutputDb, "Output",    "OUT", "dB", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_BIPOLAR, PERENNIS_ROLE_LEVEL, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED, -24.0f, 12.0f, 0.0f, 0.0f, 0u, nullptr},
    {kParamMix,      "Mix",       "MIX", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR,  PERENNIS_ROLE_MIX,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED,   0.0f,  1.0f, 1.0f, 0.0f, 0u, nullptr},
    {kParamSoftClip, "Soft Clip", "CLP", "",   PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR,  PERENNIS_ROLE_MODE,  PERENNIS_PARAM_FLAG_AUTOMATABLE,                                 0.0f,  1.0f, 0.0f, 1.0f, 0u, nullptr},
};

class GainPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& /*host*/, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size;
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        drive_smooth_.Init(sample_rate_, 10.0f, DbToLinear(drive_db_));
        output_smooth_.Init(sample_rate_, 10.0f, DbToLinear(output_db_));
        mix_smooth_.Init(sample_rate_, 10.0f, mix_);
        dc_l_.Init(sample_rate_, 10.0f);
        dc_r_.Init(sample_rate_, 10.0f);
        return PERENNIS_OK;
    }

    void Reset() {
        drive_smooth_.Snap(DbToLinear(drive_db_));
        output_smooth_.Snap(DbToLinear(output_db_));
        mix_smooth_.Snap(mix_);
        dc_l_.Reset();
        dc_r_.Reset();
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        switch (param_id) {
            case kParamDriveDb:
                drive_db_ = Clamp(value, -24.0f, 24.0f);
                drive_smooth_.SetTarget(DbToLinear(drive_db_));
                return PERENNIS_OK;
            case kParamOutputDb:
                output_db_ = Clamp(value, -24.0f, 12.0f);
                output_smooth_.SetTarget(DbToLinear(output_db_));
                return PERENNIS_OK;
            case kParamMix:
                mix_ = Clamp(value, 0.0f, 1.0f);
                mix_smooth_.SetTarget(mix_);
                return PERENNIS_OK;
            case kParamSoftClip:
                soft_clip_ = value >= 0.5f;
                return PERENNIS_OK;
            default:
                return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        switch (param_id) {
            case kParamDriveDb:  out_value = drive_db_; return PERENNIS_OK;
            case kParamOutputDb: out_value = output_db_; return PERENNIS_OK;
            case kParamMix:      out_value = mix_; return PERENNIS_OK;
            case kParamSoftClip: out_value = soft_clip_ ? 1.0f : 0.0f; return PERENNIS_OK;
            default:             return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    void Process(const PerennisAudioBuffer& audio) {
        const uint32_t n  = audio.num_frames;
        const uint32_t ch = audio.num_channels;
        for (uint32_t i = 0; i < n; ++i) {
            const float drv = drive_smooth_.Process();
            const float out = output_smooth_.Process();
            const float mix = mix_smooth_.Process();

            for (uint32_t c = 0; c < ch; ++c) {
                const float dry = audio.inputs[c][i];
                float       wet = dry * drv;
                if (soft_clip_) {
                    wet = SoftClipTanh(wet);
                    wet = (c == 0u) ? dc_l_.Process(wet) : dc_r_.Process(wet);
                }
                wet *= out;
                audio.outputs[c][i] = dry * (1.0f - mix) + wet * mix;
            }
        }
    }

  private:
    float           drive_db_  = 0.0f;
    float           output_db_ = 0.0f;
    float           mix_       = 1.0f;
    bool            soft_clip_ = false;
    OnePoleSmoother drive_smooth_{};
    OnePoleSmoother output_smooth_{};
    OnePoleSmoother mix_smooth_{};
    DcBlocker       dc_l_{};
    DcBlocker       dc_r_{};
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    GainPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "perennis.gain",
        "Clean Gain",
        "Perennis",
        "0.1.0",
        PERENNIS_CAT_UTILITY,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO,
        PERENNIS_PLUGIN_FLAG_NONE,
        sizeof(GainPlugin),
        0u,
        static_cast<uint32_t>(sizeof(kGainParams) / sizeof(kGainParams[0])),
        kGainParams,
        PluginAdapter<GainPlugin>::MakeVTable(),
    }))
