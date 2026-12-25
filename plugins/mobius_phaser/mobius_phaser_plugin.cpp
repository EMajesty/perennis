/*
 * MobiusPhaser - barber pole phaser steered by a Mobius strip
 *
 * Original algorithm and DSP design:
 *   Copyright (c) 2026 VeePedalDude (veepedaldude@gmail.com)
 *   Source: https://github.com/VeePedalDude/CompletedFX (Modulation/MobiusPhaser/MobiusPhaser.ino)
 *   License: MIT License
 *
 * Ported to Perennis native plugin ABI v1.1 using perennis::compat::VirtualTerrarium.
 */

#include <perennis/compat/terrarium_compat.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>

using namespace perennis;
using namespace perennis::compat;

namespace {

constexpr float INPUT_LOWCUT_HZ    = 25.0f;
constexpr float INPUT_HICUT_HZ     = 18000.0f;
constexpr float GATE_THRESHOLD_DB  = -60.0f;
constexpr float GATE_RATIO         = 2.0f;
constexpr float GATE_RANGE_DB      = 18.0f;
constexpr float GATE_DETECT_MS     = 30.0f;
constexpr float GATE_OPEN_MS       = 1.0f;
constexpr float GATE_CLOSE_MS      = 150.0f;

constexpr float DRIVE_BOOST_DB     = 6.0f;
constexpr float LAP_RATE_MIN_HZ    = 0.03f;
constexpr float LAP_RATE_MAX_HZ    = 5.0f;
constexpr float RATE_GLIDE_MS      = 300.0f;
constexpr float RAMP_FAST_HZ       = 8.0f;
constexpr float RAMP_UP_MS         = 1200.0f;
constexpr float RAMP_DOWN_MS       = 2500.0f;
constexpr float GRAVITY            = 0.3f;
constexpr float FLING              = 0.8f;

constexpr float SWEEP_CENTER_HZ    = 650.0f;
constexpr float SPAN_MIN_OCT       = 1.5f;
constexpr float SPAN_MAX_OCT       = 6.0f;
constexpr float STAGE_LOW_HZ       = 20.0f;
constexpr float STAGE_HIGH_HZ      = 16000.0f;
constexpr float SIDE_FADE_MS       = 40.0f;

constexpr float WIDTH_MAX_OCT      = 1.5f;
constexpr float EDGE_Q             = 2.5f;
constexpr float PAIR_POS[6]        = {0.5f, 0.0f, 1.0f, 0.25f, 0.75f, 0.6f};
constexpr int   STAGE_COUNTS[5]    = {2, 4, 6, 8, 12};
constexpr int   STAGE_START        = 1;
constexpr float STAGE_FADE_MS      = 30.0f;

constexpr float FEEDBACK_MAX       = 0.9f;
constexpr float FEEDBACK_CURVE     = 2.0f;
constexpr float FEEDBACK_LOWCUT_HZ = 200.0f;

constexpr float DRIVE_MAX          = 20.0f;
constexpr float DRIVE_CURVE        = 2.0f;
constexpr float CONTOUR_HZ         = 300.0f;
constexpr float CONTOUR_CUT_DB     = 9.0f;
constexpr float FIZZ_CUT_HZ        = 6000.0f;
constexpr float DRIVE_MAKEUP_DB    = 10.0f;
constexpr float DRIVE_TWIST_DEPTH  = 0.5f;
constexpr float DRIVE_SIDE_DEPTH   = 0.4f;

constexpr float CUT_SPEED_RATIO    = 0.5f;
constexpr float CUT_FADE_MS        = 300.0f;
constexpr float TILT_MAX_DB        = 3.0f;
constexpr float TILT_PIVOT_HZ      = 900.0f;
constexpr float PHASER_LEVEL       = 0.71f;

constexpr float MOTION_EXPAND      = 0.75f;
constexpr float MOTION_RANGE_DB    = 9.0f;
constexpr float MOTION_DETECT_MS   = 15.0f;
constexpr float MOTION_CENTER_MS   = 1000.0f;
constexpr float MOTION_FLOOR_DB    = -70.0f;

constexpr float LIMIT_DBFS         = -0.5f;
constexpr float LIMIT_RELEASE_MS   = 150.0f;
constexpr float LIMIT_LOOKAHEAD_MS = 1.0f;
constexpr float PARAM_GLIDE_MS     = 40.0f;
constexpr float FLASH_MS           = 90.0f;
constexpr float FLASH_LEAD_MS      = 250.0f;

constexpr int   PAIRS     = 6;
constexpr float SAT_SCALE = 0.471f;
constexpr float SAT_FLAT  = 8.0f / 15.0f / SAT_SCALE;

enum MobiusParamId : uint32_t {
    kParamRate     = 0,
    kParamSpan     = 1,
    kParamWidth    = 2,
    kParamFeedback = 3,
    kParamMix      = 4,
    kParamDrive    = 5,
    kParamMobius   = 6,
    kParamCutBand  = 7,
    kParamFall     = 8,
    kParamStages   = 9,
    kParamRamp     = 10,
};

const char* const kStageLabels[] = {"2", "4", "6", "8", "12"};

const PerennisParamDesc kMobiusParams[] = {
    {kParamRate,     "Rate",     "RAT", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_RATE,     PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.40f, 0.0f, 0u, nullptr},
    {kParamSpan,     "Span",     "SPN", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DEPTH,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamWidth,    "Width",    "WDT", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_TONE,     PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.40f, 0.0f, 0u, nullptr},
    {kParamFeedback, "Feedback", "FBK", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FEEDBACK, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.55f, 0.0f, 0u, nullptr},
    {kParamMix,      "Mix",      "MIX", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,      PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamDrive,    "Drive",    "DRV", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DRIVE,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.35f, 0.0f, 0u, nullptr},
    {kParamMobius,   "Mobius",   "MOB", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 1.0f, 1.0f, 0u, nullptr},
    {kParamCutBand,  "Cut Band", "CUT", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamFall,     "Fall",     "FAL", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamStages,   "Stages",   "STG", "", PERENNIS_PARAM_ENUM,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 4.0f, 1.0f, 1.0f, 5u, kStageLabels},
    {kParamRamp,     "Ramp",     "RMP", "", PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_MOMENTARY, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
};

inline float CoefFromMs(float ms, float rate) { return fminf(1.0f, 1.0f / (ms * 0.001f * rate)); }
inline float DbToGain(float db) { return powf(10.0f, db / 20.0f); }
inline float RateTarget(float k)     { return LAP_RATE_MIN_HZ * powf(LAP_RATE_MAX_HZ / LAP_RATE_MIN_HZ, k); }
inline float SpanTarget(float k)     { return SPAN_MIN_OCT + (SPAN_MAX_OCT - SPAN_MIN_OCT) * k; }
inline float WidthTarget(float k)    { return WIDTH_MAX_OCT * k; }
inline float FeedbackTarget(float k) { return FEEDBACK_MAX * (1.0f - powf(1.0f - k, FEEDBACK_CURVE)); }
inline float BoostTarget(float k)    { return DbToGain(DRIVE_BOOST_DB * fminf(1.0f, 2.0f * k)); }
inline float SatTarget(float k)      { return k <= 0.5f ? 0.0f : powf(2.0f * k - 1.0f, DRIVE_CURVE); }
inline float MixDry(float k)         { return k < 0.5f ? 1.0f - 2.0f * k : 0.0f; }
inline float MixPhaser(float k)      { return PHASER_LEVEL * (k < 0.5f ? 2.0f * k : 2.0f - 2.0f * k); }
inline float MixAllpass(float k)     { return k < 0.5f ? 0.0f : 2.0f * k - 1.0f; }
inline float FlungWidth(float width_oct, float speed) {
    const float s = fminf(1.0f, fabsf(speed) / RAMP_FAST_HZ);
    return width_oct + (WIDTH_MAX_OCT - width_oct) * FLING * s * s;
}
inline float Saturate(float x, float g, float inv_g) {
    const float u = SAT_SCALE * g * x;
    if (u > 1.0f) return SAT_FLAT * inv_g;
    if (u < -1.0f) return -SAT_FLAT * inv_g;
    const float u2 = u * u;
    return x * (1.0f - u2 * (2.0f / 3.0f) + u2 * u2 * 0.2f);
}

struct Pass2 {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
    void Init(bool high, float hz, float sr) {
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
    Pass2 low_cut, high_cut;
    void Init(float sr) {
        low_cut.Init(true, INPUT_LOWCUT_HZ, sr);
        high_cut.Init(false, INPUT_HICUT_HZ, sr);
    }
    float Process(float x) { return high_cut.Process(low_cut.Process(x)); }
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

struct Ramp {
    float v = 0.0f, step = 0.0f;
    void  To(float target, float blk_sz) { step = (target - v) / blk_sz; }
    void  Jump(float target) { v = target; step = 0.0f; }
    float Next() { v += step; return v; }
};

struct Shelf {
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    void Init(float hz, float p, float q, float sr) {
        const float k = 1.0f / tanf(PI_F * hz / sr);
        b0            = (k + p) / (k + q);
        b1            = (p - k) / (k + q);
        a1            = (q - k) / (k + q);
        x1 = y1 = 0.0f;
    }
    float Process(float x) {
        const float y = b0 * x + b1 * x1 - a1 * y1;
        x1            = x;
        y1            = y;
        return y;
    }
};

struct Travel {
    float speed = 0.0f, q = 0.0f, q_band = 0.0f;
    static float Wrap(float x) {
        while (x >= 2.0f) x -= 2.0f;
        while (x < 0.0f) x += 2.0f;
        return x;
    }
    void Advance(float target, float coef, float blk_sz, float sr) {
        speed += coef * (target - speed);
        const float lean = 1.0f + GRAVITY * sinf(2.0f * PI_F * q);
        const float step = speed * lean * blk_sz / sr;
        q                = Wrap(q + step);
        q_band           = Wrap(q_band + CUT_SPEED_RATIO * step);
    }
};

struct Voice {
    float x1[PAIRS]{}, x2[PAIRS]{}, y1[PAIRS]{}, y2[PAIRS]{};
    float last = 0.0f, low = 0.0f, frac_prev = 0.0f, twist = 0.0f;
    Ramp  c1[PAIRS], c2[PAIRS], loud, side, drive, inv_drive;

    void Clear() {
        for (int i = 0; i < PAIRS; ++i) x1[i] = x2[i] = y1[i] = y2[i] = 0.0f;
        last = low = 0.0f;
    }

    void Place(float q, float log2_center, float span_oct, float width_oct, bool one_sided,
               float side_coef, float drive_amt, float blk_sz, float sr) {
        const bool  back        = q >= 1.0f;
        const float frac        = back ? q - 1.0f : q;
        const bool  seam        = fabsf(frac - frac_prev) > 0.5f;
        frac_prev               = frac;
        twist                   = sinf(PI_F * frac);
        const float side_target = (one_sided && back) ? -1.0f : 1.0f;
        if (seam) side.Jump(side_target);
        else side.To(side.v + side_coef * (side_target - side.v), blk_sz);
        loud.To(twist * twist, blk_sz);

        float g = drive_amt * (1.0f - DRIVE_TWIST_DEPTH * (1.0f - twist));
        if (one_sided) g *= 1.0f - DRIVE_SIDE_DEPTH * side.v;
        drive.To(g, blk_sz);
        inv_drive.To(g > 1e-4f ? 1.0f / g : 0.0f, blk_sz);

        const float height = twist * side.v;
        const float log2_f = log2_center + span_oct * (frac - 0.5f);
        const float spread = width_oct / WIDTH_MAX_OCT;
        for (int i = 0; i < PAIRS; ++i) {
            const float hz    = fminf(STAGE_HIGH_HZ, fmaxf(STAGE_LOW_HZ, exp2f(log2_f + width_oct * PAIR_POS[i] * height)));
            const float qf    = 0.5f * powf(EDGE_Q / 0.5f, PAIR_POS[i] * spread);
            const float w     = 2.0f * PI_F * hz / sr;
            const float alpha = sinf(w) / (2.0f * qf);
            const float a1    = -2.0f * cosf(w) / (1.0f + alpha);
            const float a2    = (1.0f - alpha) / (1.0f + alpha);
            if (seam) {
                c1[i].Jump(a1);
                c2[i].Jump(a2);
            } else {
                c1[i].To(a1, blk_sz);
                c2[i].To(a2, blk_sz);
            }
        }
    }

    float Process(float x, float x_low, float feedback, float lowcut, const float* tap, float& allpass) {
        low += lowcut * (last - low);
        const float fb = feedback * side.Next();
        const float g  = drive.Next();
        const float ig = inv_drive.Next();
        const float in = Saturate(x_low + sqrtf(fmaxf(0.01f, 1.0f - fb)) * (x - x_low) + fb * (last - low), g, ig);
        float       s  = in, out = 0.0f;
        for (int i = 0; i < PAIRS; ++i) {
            const float a1 = c1[i].Next(), a2 = c2[i].Next();
            if (i > 0) s = Saturate(s, g, ig);
            const float y = a2 * s + a1 * x1[i] + x2[i] - a1 * y1[i] - a2 * y2[i];
            x2[i]         = x1[i];
            x1[i]         = s;
            y2[i]         = y1[i];
            y1[i]         = y;
            s             = y;
            out += tap[i] * y;
        }
        last    = out;
        const float l = loud.Next();
        allpass = l * out;
        return l * (in + out);
    }
};

struct FizzCut {
    float lp = 0.0f, coef = 0.5f;
    void Init(float sr) { lp = 0.0f; coef = 1.0f - expf(-2.0f * PI_F * FIZZ_CUT_HZ / sr); }
    float Process(float x, float amount) { lp += coef * (x - lp); return x + amount * (lp - x); }
};

struct Tilt {
    float lp = 0.0f, coef = 0.1f;
    Ramp  lo, hi;
    void Init(float sr) { lp = 0.0f; coef = 1.0f - expf(-2.0f * PI_F * TILT_PIVOT_HZ / sr); lo.Jump(1.0f); hi.Jump(1.0f); }
    void Set(float db, float blk_sz) { lo.To(DbToGain(-0.5f * db), blk_sz); hi.To(DbToGain(0.5f * db), blk_sz); }
    float Process(float x) { lp += coef * (x - lp); return lo.Next() * lp + hi.Next() * (x - lp); }
};

struct MotionExpander {
    float pre_dry = 0.0f, pre_out = 0.0f, env_dry = 0.0f, env_out = 0.0f;
    float coef = 0.001f, floor_pow = 1e-7f, center_db = 0.0f, center_coef = 0.001f;
    Ramp  gain;
    void Init(float sr, float blk_sz) {
        pre_dry = pre_out = env_dry = env_out = center_db = 0.0f;
        coef        = 1.0f - expf(-2.0f / (MOTION_DETECT_MS * 0.001f * sr));
        center_coef = CoefFromMs(MOTION_CENTER_MS, sr / blk_sz);
        floor_pow   = powf(10.0f, MOTION_FLOOR_DB / 10.0f);
        gain.Jump(1.0f);
    }
    void Update(float blk_sz) {
        float g = 1.0f;
        if (env_dry > floor_pow && env_out > floor_pow) {
            const float ratio_db = 10.0f * log10f(env_out / env_dry);
            center_db += center_coef * (ratio_db - center_db);
            const float db = (ratio_db - center_db) * MOTION_EXPAND;
            g              = DbToGain(fmaxf(-MOTION_RANGE_DB, fminf(MOTION_RANGE_DB, db)));
        }
        gain.To(g, blk_sz);
    }
    float Process(float dry, float y) {
        pre_dry += coef * (dry * dry - pre_dry);
        env_dry += coef * (pre_dry - env_dry);
        pre_out += coef * (y * y - pre_out);
        env_out += coef * (pre_out - env_out);
        return y * gain.Next();
    }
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

struct Flasher {
    float t = 0.0f;
    int   n = 0;
    void Start(int count) { n = count; t = 0.0f; }
    bool Active() const { return n > 0; }
    bool Led(float block_ms) {
        t += block_ms;
        const float on_t = t - FLASH_LEAD_MS;
        if (on_t < 0.0f) return false;
        const int slot = static_cast<int>(on_t / FLASH_MS);
        if (slot >= 2 * n) {
            if (on_t >= 2.0f * static_cast<float>(n) * FLASH_MS + FLASH_LEAD_MS) n = 0;
            return false;
        }
        return (slot & 1) == 0;
    }
};

class MobiusPhaserPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& /*host*/, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size > 0u ? args.max_block_size : 48u;
        const float def_k[6] = {0.40f, 0.50f, 0.40f, 0.55f, 0.50f, 0.35f};
        const bool  def_s[4] = {true, false, false, false};
        terrarium_.SetDefaultKnobs(def_k);
        terrarium_.SetDefaultSwitches(def_s);
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        terrarium_.Init(sample_rate_, max_block_size_);
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        const float blk_sz     = static_cast<float>(max_block_size_);
        const float block_rate = sample_rate_ / blk_sz;
        block_ms_              = 1000.0f / block_rate;

        rate_coef_      = CoefFromMs(RATE_GLIDE_MS, block_rate);
        ramp_up_coef_   = CoefFromMs(RAMP_UP_MS, block_rate);
        ramp_down_coef_ = CoefFromMs(RAMP_DOWN_MS, block_rate);
        side_coef_      = CoefFromMs(SIDE_FADE_MS, block_rate);
        param_coef_     = CoefFromMs(PARAM_GLIDE_MS, block_rate);
        stage_coef_     = CoefFromMs(STAGE_FADE_MS, block_rate);
        cut_coef_       = CoefFromMs(CUT_FADE_MS, block_rate);
        lowcut_coef_    = 2.0f * PI_F * FEEDBACK_LOWCUT_HZ / sample_rate_;

        const float cut = DbToGain(-CONTOUR_CUT_DB);
        contour_in_.Init(CONTOUR_HZ, cut, 1.0f, sample_rate_);
        contour_out_p_.Init(CONTOUR_HZ, 1.0f, cut, sample_rate_);
        contour_out_a_.Init(CONTOUR_HZ, 1.0f, cut, sample_rate_);
        fizz_p_.Init(sample_rate_);
        fizz_a_.Init(sample_rate_);
        tilt_.Init(sample_rate_);
        in_cond_.Init(sample_rate_);
        out_cond_.Init(sample_rate_);
        gate_.Init(sample_rate_);
        limiter_.Init(sample_rate_);
        motion_.Init(sample_rate_, blk_sz);
        strip_a_.Clear();
        strip_b_.Clear();
        band_a_.Clear();
        band_b_.Clear();

        travel_       = Travel{};
        travel_.speed = RateTarget(terrarium_.KnobRaw(KNOB_1));
        span_         = SpanTarget(terrarium_.KnobRaw(KNOB_2));
        width_        = WidthTarget(terrarium_.KnobRaw(KNOB_3));
        fb_target_    = FeedbackTarget(terrarium_.KnobRaw(KNOB_4));
        mix_k_        = terrarium_.KnobRaw(KNOB_5);
        drive_k_      = terrarium_.KnobRaw(KNOB_6);
        band_target_  = 0.0f;
        band_running_ = false;
        xc_low_       = 0.0f;
        ramp_param_   = false;
        flasher_      = Flasher{};

        mix_x_.Jump(MixDry(mix_k_));
        mix_p_.Jump(MixPhaser(mix_k_));
        mix_a_.Jump(MixAllpass(mix_k_));
        boost_.Jump(BoostTarget(drive_k_));
        fb_.Jump(fb_target_);
        band_mix_.Jump(0.0f);
        for (int i = 0; i < PAIRS; ++i) {
            tap_target_[i] = (i == (STAGE_COUNTS[stage_index_] / 2 - 1)) ? 1.0f : 0.0f;
            tap_w_[i].Jump(tap_target_[i]);
        }
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        if (param_id <= kParamDrive) {
            terrarium_.SetKnobTarget(static_cast<int>(param_id), value);
            return PERENNIS_OK;
        }
        switch (param_id) {
            case kParamMobius:  terrarium_.SetSwitchState(SWITCH_1, value >= 0.5f); return PERENNIS_OK;
            case kParamCutBand: terrarium_.SetSwitchState(SWITCH_2, value >= 0.5f); return PERENNIS_OK;
            case kParamFall:    terrarium_.SetSwitchState(SWITCH_3, value >= 0.5f); return PERENNIS_OK;
            case kParamStages: {
                const int next_idx = static_cast<int>(fclamp(floorf(value + 0.5f), 0.0f, 4.0f));
                if (next_idx != stage_index_) {
                    stage_index_ = next_idx;
                    flasher_.Start(stage_index_ + 1);
                }
                return PERENNIS_OK;
            }
            case kParamRamp:
                ramp_param_ = value >= 0.5f;
                return PERENNIS_OK;
            default:
                return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        if (param_id <= kParamDrive) {
            out_value = terrarium_.KnobRaw(static_cast<int>(param_id));
            return PERENNIS_OK;
        }
        switch (param_id) {
            case kParamMobius:  out_value = terrarium_.Switch(SWITCH_1) ? 1.0f : 0.0f; return PERENNIS_OK;
            case kParamCutBand: out_value = terrarium_.Switch(SWITCH_2) ? 1.0f : 0.0f; return PERENNIS_OK;
            case kParamFall:    out_value = terrarium_.Switch(SWITCH_3) ? 1.0f : 0.0f; return PERENNIS_OK;
            case kParamStages:  out_value = static_cast<float>(stage_index_); return PERENNIS_OK;
            case kParamRamp:    out_value = ramp_param_ ? 1.0f : 0.0f; return PERENNIS_OK;
            default:            return PERENNIS_ERR_INVALID_PARAM;
        }
    }

    PerennisStatus OnAction(uint32_t action_id, uint32_t event_type, float value) {
        terrarium_.HandleAction(action_id, event_type, value);
        return PERENNIS_OK;
    }

    void Process(const PerennisAudioBuffer& audio) {
        const float blk_sz = static_cast<float>(audio.num_frames > 0u ? audio.num_frames : 1u);
        terrarium_.Process();
        terrarium_.AdvanceBlockTime(audio.num_frames);
        gate_.Update();
        motion_.Update(blk_sz);

        const bool  ramping     = terrarium_.FootswitchPressed(FOOTSWITCH_2) || ramp_param_;
        const float dir         = terrarium_.Switch(SWITCH_3) ? -1.0f : 1.0f;
        const float knob_rate   = RateTarget(terrarium_.Knob(KNOB_1));
        const float rate_target = ramping ? fmaxf(RAMP_FAST_HZ, knob_rate) : knob_rate;
        const float coef        = ramping ? ramp_up_coef_
                                          : (fabsf(travel_.speed) > rate_target * 1.05f ? ramp_down_coef_ : rate_coef_);

        fonepole(span_, SpanTarget(terrarium_.Knob(KNOB_2)), param_coef_);
        fonepole(width_, WidthTarget(terrarium_.Knob(KNOB_3)), param_coef_);
        fonepole(fb_target_, FeedbackTarget(terrarium_.Knob(KNOB_4)), param_coef_);
        fonepole(mix_k_, terrarium_.Knob(KNOB_5), param_coef_);
        fonepole(drive_k_, terrarium_.Knob(KNOB_6), param_coef_);
        fonepole(band_target_, terrarium_.Switch(SWITCH_2) ? 1.0f : 0.0f, cut_coef_);
        if (!terrarium_.Switch(SWITCH_2) && band_target_ < 0.001f) band_target_ = 0.0f;

        const int pairs_on = STAGE_COUNTS[stage_index_] / 2;
        for (int i = 0; i < PAIRS; ++i) {
            fonepole(tap_target_[i], i == (pairs_on - 1) ? 1.0f : 0.0f, stage_coef_);
            tap_w_[i].To(tap_target_[i], blk_sz);
        }

        const float sat = SatTarget(drive_k_);
        boost_.To(BoostTarget(drive_k_), blk_sz);
        fizz_amt_.To(sat, blk_sz);
        makeup_.To(DbToGain(DRIVE_MAKEUP_DB * sat), blk_sz);
        fb_.To(fb_target_, blk_sz);
        mix_x_.To(MixDry(mix_k_), blk_sz);
        mix_p_.To(MixPhaser(mix_k_), blk_sz);
        mix_a_.To(MixAllpass(mix_k_), blk_sz);
        band_mix_.To(band_target_, blk_sz);

        travel_.Advance(dir * rate_target, coef, blk_sz, sample_rate_);
        const bool  one_sided   = terrarium_.Switch(SWITCH_1);
        const float log2_center = log2f(SWEEP_CENTER_HZ);
        const float w           = FlungWidth(width_, travel_.speed);
        const float g           = DRIVE_MAX * sat;

        strip_a_.Place(travel_.q, log2_center, span_, w, one_sided, side_coef_, g, blk_sz, sample_rate_);
        strip_b_.Place(Travel::Wrap(travel_.q + 0.5f), log2_center, span_, w, one_sided, side_coef_, g, blk_sz, sample_rate_);

        const bool band_on = band_target_ > 0.0f || band_mix_.v > 0.0f;
        if (band_on && !band_running_) {
            band_a_.Clear();
            band_b_.Clear();
        }
        band_running_ = band_on;
        if (band_on) {
            band_a_.Place(travel_.q_band, log2_center, span_, w, false, side_coef_, g, blk_sz, sample_rate_);
            band_b_.Place(Travel::Wrap(travel_.q_band + 0.5f), log2_center, span_, w, false, side_coef_, g, blk_sz, sample_rate_);
        }

        const float facing = strip_a_.loud.v * strip_a_.twist * strip_a_.side.v +
                             strip_b_.loud.v * strip_b_.twist * strip_b_.side.v;
        tilt_.Set(one_sided ? TILT_MAX_DB * facing : 0.0f, blk_sz);

        const bool flashing  = flasher_.Active();
        const bool flash_led = flashing && flasher_.Led(block_ms_);
        terrarium_.SetLed(LED_2, flashing ? flash_led : (travel_.q < 1.0f));

        float tap[PAIRS];
        for (uint32_t i = 0; i < audio.num_frames; ++i) {
            const float dry = audio.inputs[0][i];
            const float x   = boost_.Next() * gate_.Process(in_cond_.Process(dry));
            const float xc  = contour_in_.Process(x);
            const float f   = fb_.Next();
            const float b   = band_mix_.Next();
            for (int k = 0; k < PAIRS; ++k) tap[k] = tap_w_[k].Next();

            float a1 = 0.0f, a2 = 0.0f;
            xc_low_ += lowcut_coef_ * (xc - xc_low_);
            float ph = strip_a_.Process(xc, xc_low_, f, lowcut_coef_, tap, a1) +
                       strip_b_.Process(xc, xc_low_, f, lowcut_coef_, tap, a2);
            float ap = a1 + a2;
            if (band_on) {
                const float band = band_a_.Process(xc, xc_low_, f, lowcut_coef_, tap, a1) +
                                   band_b_.Process(xc, xc_low_, f, lowcut_coef_, tap, a2);
                ph += 0.5f * b * (band - ph);
                ap += 0.5f * b * (a1 + a2 - ap);
            }

            const float mk = makeup_.Next();
            const float fz = fizz_amt_.Next();
            ph             = mk * fizz_p_.Process(contour_out_p_.Process(ph), fz);
            ap             = mk * fizz_a_.Process(contour_out_a_.Process(ap), fz);

            float y = mix_x_.Next() * x + mix_p_.Next() * ph + mix_a_.Next() * ap;
            y       = motion_.Process(x, y);
            y       = tilt_.Process(y);
            y       = limiter_.Process(out_cond_.Process(y));

            const float out_s   = terrarium_.Output(dry, y);
            audio.outputs[0][i] = out_s;
            if (audio.num_channels >= 2u) {
                audio.outputs[1][i] = out_s;
            }
        }
    }

    uint32_t GetStatusLeds(float* out_led_values, uint32_t max_leds) const {
        return terrarium_.ExportLeds(out_led_values, max_leds);
    }

  private:
    VirtualTerrarium terrarium_{};
    Travel           travel_{};
    Shelf            contour_in_{}, contour_out_p_{}, contour_out_a_{};
    Voice            strip_a_{}, strip_b_{}, band_a_{}, band_b_{};
    FizzCut          fizz_p_{}, fizz_a_{};
    Tilt             tilt_{};
    Conditioner      in_cond_{}, out_cond_{};
    SoftGate         gate_{};
    OutputLimiter    limiter_{};
    MotionExpander   motion_{};
    Flasher          flasher_{};

    Ramp  boost_{}, band_mix_{}, fb_{}, mix_x_{}, mix_p_{}, mix_a_{}, fizz_amt_{}, makeup_{}, tap_w_[PAIRS]{};
    bool  band_running_ = false;
    bool  ramp_param_   = false;
    float xc_low_       = 0.0f;
    int   stage_index_  = STAGE_START;
    float block_ms_     = 1.0f;

    float span_ = SPAN_MIN_OCT, width_ = 0.0f, fb_target_ = 0.0f, mix_k_ = 0.5f, drive_k_ = 0.0f;
    float band_target_ = 0.0f, tap_target_[PAIRS]{};
    float rate_coef_ = 0.01f, ramp_up_coef_ = 0.01f, ramp_down_coef_ = 0.01f;
    float side_coef_ = 0.05f, param_coef_ = 0.05f, stage_coef_ = 0.05f, cut_coef_ = 0.01f, lowcut_coef_ = 0.02f;
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    MobiusPhaserPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "completedfx.mobius_phaser",
        "Mobius Phaser",
        "VeePedalDude (Perennis port)",
        "1.0.0",
        PERENNIS_CAT_MODULATION,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO | PERENNIS_IO_MONO_TO_STEREO,
        PERENNIS_PLUGIN_FLAG_HAS_ACTIONS | PERENNIS_PLUGIN_FLAG_OWNS_BYPASS,
        sizeof(MobiusPhaserPlugin),
        0u,
        static_cast<uint32_t>(sizeof(kMobiusParams) / sizeof(kMobiusParams[0])),
        kMobiusParams,
        PluginAdapter<MobiusPhaserPlugin>::MakeVTable(),
    }))
