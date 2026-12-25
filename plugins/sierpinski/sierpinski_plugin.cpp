/*
 * SIERPINSKI - a fractal delay
 *
 * Original algorithm and DSP design:
 *   Copyright (c) 2026 VeePedalDude (veepedaldude@gmail.com)
 *   Source: https://github.com/VeePedalDude/CompletedFX (Delay/Sierpinski/Sierpinski.ino)
 *   License: MIT License
 *
 * Ported to Perennis native plugin ABI v1.1 using perennis::compat::VirtualTerrarium.
 * The 3-second delay line (576 KB) is allocated from the host SDRAM arena.
 */

#include <perennis/compat/terrarium_compat.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>

using namespace perennis;
using namespace perennis::compat;

namespace {

constexpr float INPUT_TRIM_DB      = 0.0f;
constexpr float INPUT_LOWCUT_HZ    = 25.0f;
constexpr float INPUT_HICUT_HZ     = 18000.0f;
constexpr float GATE_THRESHOLD_DB  = -65.0f;
constexpr float GATE_RATIO         = 2.0f;
constexpr float GATE_RANGE_DB      = 18.0f;
constexpr float GATE_DETECT_MS     = 30.0f;
constexpr float GATE_OPEN_MS       = 1.0f;
constexpr float GATE_CLOSE_MS      = 150.0f;

constexpr float FOLD_DRIVE_MAX     = 2.0f;
constexpr float FOLD_EXTRA_DRIVE   = 0.0f;
constexpr float FOLD_LEVEL_COMP    = 0.7f;
constexpr float FOLD_SMOOTH_MS     = 15.0f;

constexpr float TIME_MIN_MS        = 60.0f;
constexpr float TIME_MAX_MS        = 900.0f;
constexpr float TAP_B_RATIO        = 0.6667f;
constexpr float TAP_C_RATIO        = 1.3333f;
constexpr float DEEP_RATIO         = 2.2f;
constexpr float FB_MAX             = 2.2f;
constexpr float FB_PLAIN_SCALE     = 0.70f;
constexpr float FB_TONE_HZ         = 3500.0f;
constexpr float FB_LOWCUT_HZ       = 60.0f;
constexpr float FB_GLIDE_MS        = 4.0f;
constexpr float FB_CEILING         = 0.5f;

constexpr int   GEN_MIN            = 1;
constexpr int   GEN_MAX            = 4;
constexpr float SLICE_MIN_MS       = 3.0f;
constexpr float SLICE_MAX_MS       = 80.0f;
constexpr float PITCH_UP           = 1.5f;
constexpr float PITCH_DOWN         = 0.6667f;
constexpr float DOWNBEAT_ACCENT    = 1.6f;
constexpr float DEEP_LEVEL         = 0.35f;

constexpr float MIX_DRY_HOLD       = 0.60f;
constexpr float WET_MAKEUP_DB      = 1.5f;
constexpr float LEVEL_BOOST_DB     = 12.0f;
constexpr float POST_TRIM_DB       = 0.0f;
constexpr float OUTPUT_LOWCUT_HZ   = 25.0f;
constexpr float OUTPUT_HICUT_HZ    = 18000.0f;
constexpr float LIMIT_DBFS         = -0.5f;
constexpr float LIMIT_RELEASE_MS   = 150.0f;
constexpr float LIMIT_LOOKAHEAD_MS = 1.0f;
constexpr float FOOT_DEBOUNCE_MS   = 20.0f;
constexpr float FOOT_HOLD_MS       = 300.0f;

constexpr int   DELAY_LEN          = 144000; // 3 s @ 48 kHz (576 KB in SDRAM)
constexpr int   LSYS_LEN           = 512;
constexpr int   GRAINS_PER_TAP     = 8;
constexpr int   DEEP_GRAINS        = 10;

enum SierpinskiParamId : uint32_t {
    kParamTime     = 0,
    kParamFeedback = 1,
    kParamMix      = 2,
    kParamDepth    = 3,
    kParamMacro    = 4,
    kParamLevel    = 5,
    kParamQuantize = 6,
    kParamReflect  = 7,
    kParamDeep     = 8,
    kParamFractal  = 9,
    kParamHold     = 10,
};

const PerennisParamDesc kSierpinskiParams[] = {
    {kParamTime,     "Time",     "TIM", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_TIME,     PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.35f, 0.0f, 0u, nullptr},
    {kParamFeedback, "Feedback", "FBK", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FEEDBACK, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.40f, 0.0f, 0u, nullptr},
    {kParamMix,      "Mix",      "MIX", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,      PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamDepth,    "Depth",    "DPT", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DEPTH,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamMacro,    "Macro",    "MAC", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DRIVE,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.45f, 0.0f, 0u, nullptr},
    {kParamLevel,    "Level",    "LVL", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_LEVEL,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamQuantize, "Quantize", "QNT", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 1.0f, 1.0f, 0u, nullptr},
    {kParamReflect,  "Reflect",  "RFL", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamDeep,     "Deep",     "DEP", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamFractal,  "Fractal",  "FRC", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 1.0f, 1.0f, 0u, nullptr},
    {kParamHold,     "Hold",     "HLD", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE,   PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
};

inline float CoefFromMs(float ms, float rate) { return 1.0f - expf(-1.0f / (ms * 0.001f * rate)); }
inline float CoefFromHz(float hz, float rate) { return 1.0f - expf(-TWOPI_F * hz / rate); }
inline float DbToGain(float db) { return powf(10.0f, db * 0.05f); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float Smoothstep(float e0, float e1, float x) {
    x = fclamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
inline float Saturate(float x) { return x / (1.0f + fabsf(x)); }
inline float Quantize(float ratio) { return powf(2.0f, roundf(12.0f * log2f(ratio)) / 12.0f); }
inline float LevelTarget(float k) { return k < 0.5f ? 4.0f * k * k : DbToGain(LEVEL_BOOST_DB * (2.0f * k - 1.0f)); }

struct Biquad2 {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
    void Pass(bool high, float hz, float sr) {
        const float w0 = 2.0f * PI_F * hz / sr, c = cosf(w0), al = sinf(w0) * 0.70710678f, na0 = 1.0f + al;
        const float k  = high ? (1.0f + c) * 0.5f : (1.0f - c) * 0.5f;
        b0             = k / na0;
        b1             = (high ? -2.0f * k : 2.0f * k) / na0;
        b2             = k / na0;
        a1             = -2.0f * c / na0;
        a2             = (1.0f - al) / na0;
        z1 = z2 = 0.0f;
    }
    float Process(float x) {
        const float y = b0 * x + z1;
        z1            = b1 * x - a1 * y + z2;
        z2            = b2 * x - a2 * y;
        return y;
    }
};

struct Conditioner {
    Biquad2 low_cut, high_cut;
    float   gain = 1.0f;
    void Init(float boost_db, float low_hz, float high_hz, float sr) {
        gain = DbToGain(boost_db);
        low_cut.Pass(true, low_hz, sr);
        high_cut.Pass(false, high_hz, sr);
    }
    float Process(float x) { return high_cut.Process(low_cut.Process(x * gain)); }
};

struct SoftGate {
    float env = 0.0f, gain = 1.0f, target = 1.0f, env_att = 0.02f, env_rel = 0.001f, open_c = 0.02f, close_c = 0.0001f;
    void Init(float sr) {
        env = 0.0f; gain = target = 1.0f;
        env_att = 1.0f - expf(-1.0f / (0.001f * sr));
        env_rel = 1.0f - expf(-1.0f / (GATE_DETECT_MS * 0.001f * sr));
        open_c  = 1.0f - expf(-1.0f / (GATE_OPEN_MS * 0.001f * sr));
        close_c = 1.0f - expf(-1.0f / (GATE_CLOSE_MS * 0.001f * sr));
    }
    void Update() {
        const float level_db = 20.0f * log10f(env + 1e-9f);
        const float under    = GATE_THRESHOLD_DB - level_db;
        const float cut_db   = under > 0.0f ? fminf(GATE_RANGE_DB, under * (GATE_RATIO - 1.0f)) : 0.0f;
        target               = DbToGain(-cut_db);
    }
    float Process(float x) {
        const float ax = fabsf(x);
        env += (ax > env ? env_att : env_rel) * (ax - env);
        gain += (target > gain ? open_c : close_c) * (target - gain);
        return x * gain;
    }
};

struct HalfBand {
    float z[23]{};
    void Reset() { memset(z, 0, sizeof(z)); }
    float Run(float x) {
        static constexpr float c[6] = {-0.000171618f, 0.002421813f, -0.010517505f, 0.031470201f, -0.083021369f, 0.309848418f};
        for (int k = 22; k > 0; --k) z[k] = z[k - 1];
        z[0]    = x;
        float y = 0.5f * z[11];
        for (int j = 0; j < 6; ++j) y += c[j] * (z[2 * j] + z[22 - 2 * j]);
        return y;
    }
};

struct Folder {
    float    drive = 1.0f, asym = 0.0f, fold = 0.0f, bias = 0.0f, mod_depth = 0.0f, harm = 0.0f, bite = 0.0f, makeup = 1.0f, t_makeup = 1.0f;
    float    t_drive = 1.0f, t_asym = 0.0f, t_fold = 0.0f, t_bias = 0.0f, t_mod = 0.0f, t_harm = 0.0f, t_bite = 0.0f;
    HalfBand up, down;
    float    phase = 0.0f, phase_inc = 0.0f, glide = 0.001f, presence = 0.0f, dc_x = 0.0f, dc_y = 0.0f, dc_r = 0.999f;

    void Init(float sr) {
        up.Reset();
        down.Reset();
        phase = phase_inc = presence = dc_x = dc_y = 0.0f;
        glide = CoefFromMs(FOLD_SMOOTH_MS, sr);
        dc_r  = expf(-TWOPI_F * 15.0f / sr);
    }

    void Target(char symbol, int pos, float amt, bool active, float sr) {
        const float user = fclamp(FOLD_EXTRA_DRIVE, 0.0f, 1.0f);
        t_makeup         = 1.0f / (1.0f + FOLD_LEVEL_COMP * (active ? amt : 0.0f));
        if (!active || (amt < 0.001f && user < 0.001f)) {
            t_drive   = 1.0f + 1.6f * user;
            t_asym    = 0.0f;
            t_bias    = 0.0f;
            t_mod     = 0.0f;
            t_harm    = 0.10f * user;
            t_bite    = 0.08f * user;
            t_fold    = 0.10f * user;
            phase_inc = 0.0f;
            return;
        }
        const uint8_t code = static_cast<uint8_t>((pos * 7 + static_cast<int>(symbol)) & 7);
        const bool    turn = symbol == '+' || symbol == '-';
        t_drive = (1.0f + amt * (0.85f + 0.18f * static_cast<float>(code))) *
                  (1.0f + (FOLD_DRIVE_MAX - 1.0f) * amt * amt) * (1.0f + 1.6f * user);
        t_asym  = fclamp(amt * ((code & 1) ? 0.50f : 0.12f), 0.0f, 0.85f);
        t_fold  = fclamp(amt * ((code & 2) ? 0.85f : 0.30f) + 0.10f * user, 0.0f, 0.98f);
        t_bias  = amt * (code == 7 ? 0.07f : 0.02f);
        t_mod   = amt * (0.06f + 0.035f * static_cast<float>(code & 3));
        t_harm  = fclamp(amt * ((code & 4) ? 0.32f : 0.18f) + 0.10f * user, 0.0f, 0.45f);
        t_bite  = fclamp(amt * (turn ? 0.28f : 0.12f) + 0.08f * user, 0.0f, 0.40f);
        float rate = 0.25f + amt * (0.35f + 0.75f * static_cast<float>(code & 3));
        if (symbol == '+') rate *= 1.5f;
        if (symbol == '-') rate *= 0.75f;
        phase_inc = rate / sr;
    }

    float Shape(float x, float ax_gate, float d, float a, float thr, float h) const {
        x = x * d + bias * ax_gate;
        x = x > 0.0f ? x * (1.0f + a) : x * (1.0f - a);
        x = thr * sinf(x / thr);
        const float x2 = x * x, x3 = x2 * x;
        x = x + h * (0.85f * (x3 - x) + 0.15f * (x3 * x2 - x3));
        return Saturate(x);
    }

    float Process(float x) {
        drive += glide * (t_drive - drive);
        asym += glide * (t_asym - asym);
        fold += glide * (t_fold - fold);
        bias += glide * (t_bias - bias);
        mod_depth += glide * (t_mod - mod_depth);
        harm += glide * (t_harm - harm);
        bite += glide * (t_bite - bite);
        makeup += glide * (t_makeup - makeup);

        phase += phase_inc;
        if (phase >= 1.0f) phase -= 1.0f;
        const float lfo = (phase < 0.5f ? 4.0f * phase : 4.0f - 4.0f * phase) - 1.0f;
        const float ax  = fabsf(x);
        presence += (ax > presence ? 0.01f : 0.0002f) * (ax - presence);
        const float gate_b = fclamp(presence * 80.0f, 0.0f, 1.0f);
        const float d      = drive * (1.0f + mod_depth * lfo);
        const float a      = fclamp(asym + 0.35f * mod_depth * lfo, 0.0f, 0.85f);
        const float thr    = fclamp((0.65f - 0.45f * fold) * (1.0f - bite * 0.25f * lfo), 0.12f, 0.85f);
        const float u0     = up.Run(2.0f * x);
        const float u1     = up.Run(0.0f);
        down.Run(Shape(u0, gate_b, d, a, thr, harm));
        const float y = down.Run(Shape(u1, gate_b, d, a, thr, harm));
        const float o = dc_r * (dc_y + y - dc_x);
        dc_x          = y;
        dc_y          = o;
        return o * makeup;
    }
};

struct LoopTone {
    float lp = 0.0f, hp = 0.0f, a_lp = 0.3f, a_hp = 0.01f, env = 0.0f, gain = 1.0f, att = 0.1f, rel = 0.001f;
    void Init(float sr) {
        lp = hp = env = 0.0f;
        gain          = 1.0f;
        a_lp          = CoefFromHz(FB_TONE_HZ, sr);
        a_hp          = CoefFromHz(FB_LOWCUT_HZ, sr);
        att           = CoefFromMs(1.5f, sr);
        rel           = CoefFromMs(180.0f, sr);
    }
    float Process(float x) {
        lp += a_lp * (x - lp);
        hp += a_hp * (lp - hp);
        const float y      = lp - hp;
        const float ay     = fabsf(y);
        env += (ay > env ? att : rel) * (ay - env);
        const float target = env > FB_CEILING ? FB_CEILING / (env + 1e-9f) : 1.0f;
        gain += (target < gain ? att : rel) * (target - gain);
        return Saturate(y * gain);
    }
};

struct Step {
    bool    downbeat = true;
    uint8_t tap      = 0u;
    float   pitch    = 1.0f;
    int8_t  dir      = 1;
    char    symbol   = 'A';
};

struct Grain {
    bool  on  = false;
    float pos = 0.0f;
    float inc = 1.0f;
    int   age = 0;
    int   len = 1;
    float amp = 0.0f;
};

struct OutputLimiter {
    float look[64]{};
    int   w = 0, delay = 48;
    float ceiling = 1.0f, env = 0.0f, gain = 1.0f, rel = 0.0001f, att = 0.1f;
    void Init(float sr) {
        memset(look, 0, sizeof(look));
        w = 0; env = 0.0f; gain = 1.0f;
        ceiling = DbToGain(LIMIT_DBFS);
        delay   = static_cast<int>(LIMIT_LOOKAHEAD_MS * 0.001f * sr);
        if (delay > 63) delay = 63;
        if (delay < 1) delay = 1;
        rel = 1.0f - expf(-1.0f / (LIMIT_RELEASE_MS * 0.001f * sr));
        att = 1.0f - expf(-5.0f / static_cast<float>(delay));
    }
    float Process(float x) {
        look[w]             = x;
        const float delayed = look[(w - delay) & 63];
        w                   = (w + 1) & 63;
        const float ax      = fabsf(x);
        env                 = ax > env ? ax : env + rel * (ax - env);
        const float target  = env > ceiling ? ceiling / env : 1.0f;
        gain += (target < gain ? att : rel) * (target - gain);
        return fmaxf(-1.0f, fminf(1.0f, delayed * gain));
    }
};

struct TapHold {
    bool  stable = false, holding = false, tapped = false;
    float change_ms = 0.0f, held_ms = 0.0f;
    void Update(bool raw, float block_ms) {
        tapped = false;
        if (raw != stable) {
            change_ms += block_ms;
            if (change_ms >= FOOT_DEBOUNCE_MS) {
                stable    = raw;
                change_ms = 0.0f;
                if (stable) {
                    held_ms = 0.0f;
                } else {
                    if (!holding) tapped = true;
                    holding = false;
                }
            }
        } else {
            change_ms = 0.0f;
        }
        if (stable) {
            held_ms += block_ms;
            if (held_ms >= FOOT_HOLD_MS) holding = true;
        }
    }
};

struct LatchSwitch {
    TapHold sw{};
    bool    latched = true;
    bool Update(bool raw, float block_ms) {
        sw.Update(raw, block_ms);
        if (sw.tapped) latched = !latched;
        return sw.stable ? !latched : latched;
    }
};

class SierpinskiPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& host, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size > 0u ? args.max_block_size : 48u;

        delay_buf_ = AllocSdram<float>(host, DELAY_LEN);
        if (!delay_buf_) {
            return PERENNIS_ERR_OUT_OF_SDRAM;
        }

        const float def_k[6] = {0.35f, 0.40f, 0.50f, 0.50f, 0.45f, 0.50f};
        const bool  def_s[4] = {true, false, false, true};
        terrarium_.SetDefaultKnobs(def_k);
        terrarium_.SetDefaultSwitches(def_s);
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        terrarium_.Init(sample_rate_, max_block_size_);
        terrarium_.UseFootswitch1ForBypass(false);
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        block_ms_ = 1000.0f * static_cast<float>(max_block_size_) / sample_rate_;
        in_cond_.Init(INPUT_TRIM_DB, INPUT_LOWCUT_HZ, INPUT_HICUT_HZ, sample_rate_);
        out_cond_.Init(POST_TRIM_DB, OUTPUT_LOWCUT_HZ, OUTPUT_HICUT_HZ, sample_rate_);
        gate_.Init(sample_rate_);
        limiter_.Init(sample_rate_);
        bypass_fs_         = LatchSwitch{};
        bypass_fs_.latched = true;
        hold_fs_           = LatchSwitch{};
        hold_fs_.latched   = false;
        hold_param_        = false;
        folder_.Init(sample_rate_);
        loop_tone_.Init(sample_rate_);
        knob_a_     = 1.0f - expf(-block_ms_ / 20.0f);
        fb_glide_   = CoefFromMs(FB_GLIDE_MS, sample_rate_);
        wet_makeup_ = DbToGain(WET_MAKEUP_DB);
        memset(delay_buf_, 0, sizeof(float) * DELAY_LEN);
        for (int t = 0; t < 3; ++t) {
            for (int i = 0; i < GRAINS_PER_TAP; ++i) {
                grains_[t][i] = Grain{};
            }
        }
        for (int i = 0; i < DEEP_GRAINS; ++i) {
            deep_[i] = Grain{};
        }
        write_pos_   = 0;
        slice_count_ = 0;
        led2_left_   = 0;
        block_ticks_ = 0u;
        fb_w_[0]     = 1.0f;
        fb_w_[1]     = 0.0f;
        fb_w_[2]     = 0.0f;
        step_        = Step{};

        k_time_  = terrarium_.KnobRaw(KNOB_1);
        k_fb_    = terrarium_.KnobRaw(KNOB_2);
        k_mix_   = terrarium_.KnobRaw(KNOB_3);
        k_depth_ = terrarium_.KnobRaw(KNOB_4);
        k_macro_ = terrarium_.KnobRaw(KNOB_5);
        k_level_ = terrarium_.KnobRaw(KNOB_6);
        ReadControls();
        level_s_ = LevelTarget(k_level_);
        Grow(gen_want_);
        gen_now_ = gen_want_;
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        if (param_id <= kParamLevel) {
            terrarium_.SetKnobTarget(static_cast<int>(param_id), value);
            return PERENNIS_OK;
        }
        if (param_id >= kParamQuantize && param_id <= kParamFractal) {
            terrarium_.SetSwitchState(static_cast<int>(param_id - kParamQuantize), value >= 0.5f);
            return PERENNIS_OK;
        }
        if (param_id == kParamHold) {
            hold_param_      = value >= 0.5f;
            hold_fs_.latched = hold_param_;
            return PERENNIS_OK;
        }
        return PERENNIS_ERR_INVALID_PARAM;
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        if (param_id <= kParamLevel) {
            out_value = terrarium_.KnobRaw(static_cast<int>(param_id));
            return PERENNIS_OK;
        }
        if (param_id >= kParamQuantize && param_id <= kParamFractal) {
            out_value = terrarium_.Switch(static_cast<int>(param_id - kParamQuantize)) ? 1.0f : 0.0f;
            return PERENNIS_OK;
        }
        if (param_id == kParamHold) {
            out_value = held_ ? 1.0f : 0.0f;
            return PERENNIS_OK;
        }
        return PERENNIS_ERR_INVALID_PARAM;
    }

    PerennisStatus OnAction(uint32_t action_id, uint32_t event_type, float value) {
        terrarium_.HandleAction(action_id, event_type, value);
        if (action_id == PERENNIS_ACTION_AUX_1 && event_type == PERENNIS_ACTION_TAP) {
            hold_fs_.latched = !hold_fs_.latched;
        } else if (action_id == PERENNIS_ACTION_BYPASS_FS && event_type == PERENNIS_ACTION_TAP) {
            bypass_fs_.latched = !bypass_fs_.latched;
        }
        return PERENNIS_OK;
    }

    void Process(const PerennisAudioBuffer& audio) {
        terrarium_.Process();
        terrarium_.AdvanceBlockTime(audio.num_frames);
        terrarium_.SetEffectOn(bypass_fs_.Update(terrarium_.FootswitchPressed(FOOTSWITCH_1), block_ms_));
        held_ = hold_fs_.Update(terrarium_.FootswitchPressed(FOOTSWITCH_2), block_ms_);
        ReadControls();
        gate_.Update();

        const float time_ms = Lerp(TIME_MIN_MS, TIME_MAX_MS, fclamp(k_time_, 0.0f, 1.0f));
        const float lo      = static_cast<float>(DELAY_LEN / 64);
        const float hi      = static_cast<float>(DELAY_LEN - 9000);
        const int   d_a     = static_cast<int>(fclamp(time_ms * 0.001f * sample_rate_, lo, hi));
        const int   d_b     = static_cast<int>(fclamp(static_cast<float>(d_a) * TAP_B_RATIO, lo, hi));
        const int   d_c     = static_cast<int>(fclamp(static_cast<float>(d_a) * TAP_C_RATIO, lo, hi));
        const int   d_deep  = static_cast<int>(fclamp(static_cast<float>(d_a) * DEEP_RATIO, lo, hi));

        slice_len_ = static_cast<int>(fclamp(
            static_cast<float>(d_a) / static_cast<float>(sw_fractal_ && lsys_len_ > 0 ? lsys_len_ : 12),
            SLICE_MIN_MS * 0.001f * sample_rate_,
            SLICE_MAX_MS * 0.001f * sample_rate_));

        const float fb_gain = fclamp(k_fb_, 0.0f, 1.0f) * FB_MAX * (sw_fractal_ ? 1.0f : FB_PLAIN_SCALE);
        const float mix     = fclamp(k_mix_, 0.0f, 1.0f);
        const float dry_g   = 1.0f - Smoothstep(MIX_DRY_HOLD, 1.0f, mix);
        const float wet_g   = mix * wet_makeup_;
        const float level   = LevelTarget(fclamp(k_level_, 0.0f, 1.0f));

        for (uint32_t i = 0; i < audio.num_frames; ++i) {
            const float dry_in = audio.inputs[0][i];
            const float x      = gate_.Process(in_cond_.Process(dry_in));

            if (++slice_count_ >= slice_len_) {
                slice_count_ = 0;
                if (!held_) {
                    if (gen_want_ != gen_now_ && (lsys_pos_ == 0 || !sw_fractal_)) {
                        Grow(gen_want_);
                        gen_now_ = gen_want_;
                    }
                    step_ = NextStep(sw_fractal_, sw_reflect_, sw_quant_, pitch_amt_);
                    folder_.Target(step_.symbol, lsys_pos_, fold_amt_, sw_fractal_, sample_rate_);
                }
                const float wp        = static_cast<float>(write_pos_);
                const float anchor[3] = {wp - static_cast<float>(d_a), wp - static_cast<float>(d_b), wp - static_cast<float>(d_c)};
                const int   len       = 2 * slice_len_;
                if (step_.downbeat) {
                    for (int t = 0; t < 3; ++t) {
                        Spawn(grains_[t], GRAINS_PER_TAP, anchor[t], 1.0f, len, DOWNBEAT_ACCENT / 3.0f);
                    }
                    led2_left_ = 60;
                } else {
                    Spawn(grains_[step_.tap], GRAINS_PER_TAP, anchor[step_.tap], step_.pitch * static_cast<float>(step_.dir), len, 1.0f);
                }
                if (sw_deep_ && sw_fractal_ && lsys_pos_ > lsys_len_ / 2 && (step_.symbol == '+' || step_.symbol == '-')) {
                    const float r = (sw_reflect_ && step_.symbol == '-') ? -step_.pitch : step_.pitch;
                    Spawn(deep_, DEEP_GRAINS, wp - static_cast<float>(d_deep), r,
                          static_cast<int>(fclamp(6.0f * static_cast<float>(slice_len_), 800.0f, 8000.0f)), DEEP_LEVEL);
                }
            }

            const float tap0     = RunGrains(grains_[0], GRAINS_PER_TAP);
            const float tap1     = RunGrains(grains_[1], GRAINS_PER_TAP);
            const float tap2     = RunGrains(grains_[2], GRAINS_PER_TAP);
            const float deep_out = RunGrains(deep_, DEEP_GRAINS);
            const float taps[3]  = {tap0, tap1, tap2};

            const int focus = step_.tap % 3;
            float     fb_bus = sw_deep_ ? 0.25f * deep_out : 0.0f;
            for (int t = 0; t < 3; ++t) {
                fb_w_[t] += fb_glide_ * ((t == focus ? 1.0f - geometry_ : geometry_) - fb_w_[t]);
                fb_bus += fb_w_[t] * taps[t];
            }
            fb_bus *= fb_gain;
            const float fb_in    = loop_tone_.Process(fb_bus);
            delay_buf_[write_pos_] = folder_.Process(x) + fb_in;
            if (++write_pos_ >= DELAY_LEN) write_pos_ = 0;

            const float wet = tap0 + tap1 + tap2 + deep_out;
            level_s_ += 0.002f * (level - level_s_);
            const float safe  = limiter_.Process(level_s_ * out_cond_.Process(dry_g * x + wet_g * wet));
            const float out_s = terrarium_.Output(dry_in, safe);

            audio.outputs[0][i] = out_s;
            if (audio.num_channels >= 2u) {
                audio.outputs[1][i] = out_s;
            }
        }

        terrarium_.SetLed(LED_2, led2_left_ > 0 || (held_ && (block_ticks_ & 255u) < 32u));
        if (led2_left_ > 0) --led2_left_;
        ++block_ticks_;
    }

    uint32_t GetStatusLeds(float* out_led_values, uint32_t max_leds) const {
        return terrarium_.ExportLeds(out_led_values, max_leds);
    }

  private:
    float ReadDelay(float pos) const {
        while (pos < 0.0f) pos += static_cast<float>(DELAY_LEN);
        while (pos >= static_cast<float>(DELAY_LEN)) pos -= static_cast<float>(DELAY_LEN);
        const int   i0 = static_cast<int>(pos);
        const int   i1 = (i0 + 1 >= DELAY_LEN) ? 0 : (i0 + 1);
        const float fr = pos - static_cast<float>(i0);
        return delay_buf_[i0] + fr * (delay_buf_[i1] - delay_buf_[i0]);
    }

    void Grow(int generations) {
        char* cur = lsys_a_;
        char* nxt = lsys_b_;
        cur[0]    = 'A';
        cur[1]    = '\0';
        for (int g = 0; g < generations; ++g) {
            int r = 0, w = 0;
            while (cur[r] != '\0' && w < LSYS_LEN - 10) {
                const char c = cur[r++];
                if (c == 'A') {
                    nxt[w++] = 'B'; nxt[w++] = '-'; nxt[w++] = 'A'; nxt[w++] = '-'; nxt[w++] = 'B';
                } else if (c == 'B') {
                    nxt[w++] = 'A'; nxt[w++] = '+'; nxt[w++] = 'B'; nxt[w++] = '+'; nxt[w++] = 'A';
                } else {
                    nxt[w++] = c;
                }
            }
            nxt[w] = '\0';
            char* t = cur;
            cur     = nxt;
            nxt     = t;
        }
        lsys_     = cur;
        lsys_len_ = static_cast<int>(strlen(lsys_));
        lsys_pos_ = 0;
    }

    Step NextStep(bool fractal, bool reflect, bool quant, float pitch_amt) {
        Step s{false, 0u, 1.0f, 1, 'A'};
        if (!fractal) {
            s.tap      = static_cast<uint8_t>(lsys_pos_ % 3);
            s.symbol   = 'A';
            lsys_pos_  = (lsys_pos_ + 1) % 12;
            s.downbeat = (lsys_pos_ == 0);
            return s;
        }
        const char c = lsys_[lsys_pos_];
        s.symbol     = c;
        if (++lsys_pos_ >= lsys_len_) {
            lsys_pos_  = 0;
            s.downbeat = true;
        }
        if (c == 'B') {
            s.tap = 1u;
        } else if (c == '+' || c == '-') {
            s.tap   = 2u;
            s.pitch = Lerp(1.0f, c == '+' ? PITCH_UP : PITCH_DOWN, pitch_amt);
            if (quant) s.pitch = Quantize(s.pitch);
            s.dir = reflect ? -1 : 1;
        }
        return s;
    }

    void Spawn(Grain* pool, int n, float anchor, float rate, int len, float amp) {
        for (int i = 0; i < n; ++i) {
            if (!pool[i].on) {
                Grain& g = pool[i];
                g.on     = true;
                g.age    = 0;
                g.len    = len > 2 ? len : 2;
                g.amp    = amp;
                g.inc    = rate;
                g.pos    = rate >= 0.0f ? anchor - static_cast<float>(g.len) * rate : anchor;
                return;
            }
        }
    }

    float RunGrains(Grain* pool, int n) {
        float sum = 0.0f;
        for (int i = 0; i < n; ++i) {
            Grain& g = pool[i];
            if (!g.on) continue;
            const float ph = static_cast<float>(g.age) / static_cast<float>(g.len - 1);
            sum += ReadDelay(g.pos) * (1.0f - fabsf(2.0f * ph - 1.0f)) * g.amp;
            g.pos += g.inc;
            if (++g.age >= g.len) g.on = false;
        }
        return sum;
    }

    void ReadControls() {
        k_time_ += knob_a_ * (terrarium_.Knob(KNOB_1) - k_time_);
        k_fb_ += knob_a_ * (terrarium_.Knob(KNOB_2) - k_fb_);
        k_mix_ += knob_a_ * (terrarium_.Knob(KNOB_3) - k_mix_);
        k_depth_ += knob_a_ * (terrarium_.Knob(KNOB_4) - k_depth_);
        k_macro_ += knob_a_ * (terrarium_.Knob(KNOB_5) - k_macro_);
        k_level_ += knob_a_ * (terrarium_.Knob(KNOB_6) - k_level_);
        pitch_amt_  = Smoothstep(0.0f, 0.6f, k_macro_);
        geometry_   = Smoothstep(0.4f, 1.0f, k_macro_);
        fold_amt_   = k_macro_;
        gen_want_   = GEN_MIN + static_cast<int>(fclamp(k_depth_, 0.0f, 1.0f) * (static_cast<float>(GEN_MAX - GEN_MIN) + 0.99f));
        sw_quant_   = terrarium_.Switch(SWITCH_1);
        sw_reflect_ = terrarium_.Switch(SWITCH_2);
        sw_deep_    = terrarium_.Switch(SWITCH_3);
        sw_fractal_ = terrarium_.Switch(SWITCH_4);
    }

    VirtualTerrarium terrarium_{};
    float*           delay_buf_ = nullptr;
    int              write_pos_ = 0;

    char  lsys_a_[LSYS_LEN]{}, lsys_b_[LSYS_LEN]{};
    char* lsys_     = nullptr;
    int   lsys_len_ = 0, lsys_pos_ = 0;

    Grain         grains_[3][GRAINS_PER_TAP]{};
    Grain         deep_[DEEP_GRAINS]{};
    Conditioner   in_cond_{}, out_cond_{};
    SoftGate      gate_{};
    OutputLimiter limiter_{};
    LatchSwitch   bypass_fs_{}, hold_fs_{};
    Folder        folder_{};
    LoopTone      loop_tone_{};

    float    block_ms_ = 1.0f, knob_a_ = 0.05f, fb_glide_ = 0.01f, wet_makeup_ = 1.0f;
    float    k_time_ = 0.35f, k_fb_ = 0.40f, k_mix_ = 0.50f, k_depth_ = 0.50f, k_macro_ = 0.45f, k_level_ = 0.50f;
    float    level_s_ = 1.0f, fb_w_[3]{1.0f, 0.0f, 0.0f};
    float    pitch_amt_ = 0.0f, geometry_ = 0.0f, fold_amt_ = 0.0f;
    bool     sw_quant_ = true, sw_reflect_ = false, sw_deep_ = false, sw_fractal_ = true, held_ = false, hold_param_ = false;
    int      slice_len_ = 2400, slice_count_ = 0, gen_now_ = 3, gen_want_ = 3, led2_left_ = 0;
    uint32_t block_ticks_ = 0u;
    Step     step_{};
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    SierpinskiPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "completedfx.sierpinski",
        "Sierpinski Delay",
        "VeePedalDude (Perennis port)",
        "1.0.0",
        PERENNIS_CAT_DELAY,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO | PERENNIS_IO_MONO_TO_STEREO,
        PERENNIS_PLUGIN_FLAG_TAIL_ON_BYPASS | PERENNIS_PLUGIN_FLAG_HAS_FREEZE |
            PERENNIS_PLUGIN_FLAG_HAS_ACTIONS | PERENNIS_PLUGIN_FLAG_OWNS_BYPASS,
        sizeof(SierpinskiPlugin),
        DELAY_LEN * sizeof(float),
        static_cast<uint32_t>(sizeof(kSierpinskiParams) / sizeof(kSierpinskiParams[0])),
        kSierpinskiParams,
        PluginAdapter<SierpinskiPlugin>::MakeVTable(),
    }))
