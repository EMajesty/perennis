/*
 * Tesseract - a reverb built on a turning 4D hypercube
 *
 * Original algorithm and DSP design:
 *   Copyright (c) 2026 VeePedalDude (veepedaldude@gmail.com)
 *   Source: https://github.com/VeePedalDude/CompletedFX (Reverb/Tesseract/Tesseract.ino)
 *   License: MIT License
 *
 * Ported to Perennis native plugin ABI v1.1 using perennis::compat::VirtualTerrarium.
 * Original DSP behavior and geometry math are preserved verbatim; large buffers are
 * allocated from the host-managed Fast RAM (hist_mem + grain_mem = 192 KB) and
 * SDRAM (echo_mem + 16-line FDN tail = ~655 KB) arenas for clean portability between
 * STM32H750 Daisy Seed/Seed3 hardware and desktop offline testing.
 */

#include <perennis/compat/terrarium_compat.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>

using namespace perennis;
using namespace perennis::compat;

namespace {

// --- TWEAK ZONE (preserved from upstream Tesseract.ino) ---
constexpr float PRE_BOOST_DB       = 0.0f;
constexpr float INPUT_LOWCUT_HZ    = 25.0f;
constexpr float INPUT_HICUT_HZ     = 18000.0f;
constexpr float GATE_THRESHOLD_DB  = -60.0f;
constexpr float GATE_RATIO         = 2.0f;
constexpr float GATE_RANGE_DB      = 18.0f;
constexpr float GATE_DETECT_MS     = 30.0f;
constexpr float GATE_OPEN_MS       = 1.0f;
constexpr float GATE_CLOSE_MS      = 150.0f;

constexpr float PRE_COMP_THRESH_DB  = -20.0f;
constexpr float PRE_COMP_RATIO      = 2.5f;
constexpr float PRE_COMP_ATTACK_MS  = 6.0f;
constexpr float PRE_COMP_RELEASE_MS = 150.0f;
constexpr float PRE_COMP_MAKEUP_DB  = 4.0f;
constexpr float PRE_DRIVE_MIN_DB    = 2.0f;
constexpr float PRE_DRIVE_MAX_DB    = 9.0f;
constexpr float PRE_ASYM            = 0.25f;

constexpr float POST_PEAK_LO_HZ     = 350.0f;
constexpr float POST_PEAK_HI_HZ     = 2400.0f;
constexpr float POST_PEAK_MIN_DB    = 1.5f;
constexpr float POST_PEAK_MAX_DB    = 5.0f;
constexpr float POST_PEAK_Q         = 0.9f;
constexpr float GLUE_THRESH_DB      = -24.0f;
constexpr float GLUE_RATIO          = 1.6f;
constexpr float GLUE_ATTACK_MS      = 20.0f;
constexpr float GLUE_RELEASE_MS     = 250.0f;
constexpr float GLUE_MAKEUP_DB      = 3.0f;
constexpr float DUCK_DB             = 3.0f;
constexpr float DUCK_THRESH_DB      = -18.0f;
constexpr float DUCK_RELEASE_MS     = 400.0f;

constexpr float ECHO_MS             = 375.0f;
constexpr float ECHO_FEEDBACK       = 0.35f;
constexpr float ECHO_LEVEL_DB       = -5.0f;
constexpr float ECHO_LOWCUT_HZ      = 150.0f;
constexpr float ECHO_HICUT_HZ       = 3500.0f;
constexpr float ECHO_FADE_MS        = 1500.0f;
constexpr float INFINITE_FADE_MS    = 20.0f;

constexpr float EYE_DISTANCE        = 4.0f;
constexpr float REST_TILT_XY_DEG    = 18.0f;
constexpr float REST_TILT_ZW_DEG    = 48.1f;
constexpr float REST_TILT_XZ_DEG    = 37.2f;
constexpr float REST_TILT_YW_DEG    = 41.6f;

constexpr float RATE_MIN_HZ         = 0.01f;
constexpr float RATE_MAX_HZ         = 0.5f;
constexpr float RATE_GLIDE_MS       = 300.0f;
constexpr float ER_MAX_CENTS        = 12.0f;
constexpr float LATE_MAX_CENTS      = 4.0f;
constexpr int   FRAME_BLOCKS        = 4;

constexpr float ER_MIN_MS           = 4.0f;
constexpr float ER_SPAN_MS          = 90.0f;
constexpr float ER_LEVEL_CORNER     = 1.0f;
constexpr float ER_LEVEL_EDGE       = 0.75f;
constexpr float ER_LEVEL_FACE       = 0.55f;
constexpr float ER_LEVEL_CUBE       = 0.45f;
constexpr float ER_PERSPECTIVE      = 1.5f;
constexpr float ER_LEVEL_DB         = -3.0f;
constexpr float ER_TO_TAIL          = 1.0f;
constexpr float WET_LOWCUT_HZ       = 60.0f;

constexpr float LATE_MIN_MS         = 29.0f;
constexpr float LATE_MAX_MS         = 89.0f;
constexpr float LATE_WARP           = 0.02f;
constexpr float LATE_SWELL          = 0.35f;
constexpr float LATE_LEVEL_DB       = -6.0f;
constexpr float DECAY_MIN_S         = 0.6f;
constexpr float DECAY_MAX_S         = 25.0f;
constexpr float DECAY_HI_RATIO      = 0.55f;
constexpr float SIZE_MIN_X          = 0.5f;
constexpr float SIZE_MAX_X          = 1.5f;
constexpr float SIZE_GLIDE_MS       = 400.0f;
constexpr float FREEZE_GAIN         = 0.99999f;
constexpr float FREEZE_FADE_MS      = 150.0f;

constexpr float GRAIN_MS            = 110.0f;
constexpr float GRAIN_OVERLAP       = 3.0f;
constexpr int   GRAIN_STRIDE        = 37;
constexpr float GRAIN_DIRECT        = 0.7f;
constexpr float GRAIN_SEND          = 0.8f;
constexpr float GRAIN_CURVE         = 2.0f;
constexpr float GRAIN_LOWPASS_HZ    = 6000.0f;
constexpr float SHIMMER_FB_MAX      = 0.9f;

constexpr float TONE_SHELF_HZ       = 2500.0f;
constexpr float TONE_RANGE_DB       = 9.0f;
constexpr float POST_BOOST_DB       = 0.0f;
constexpr float OUTPUT_LOWCUT_HZ    = 20.0f;
constexpr float OUTPUT_HICUT_HZ     = 18000.0f;
constexpr float LIMIT_DBFS          = -0.5f;
constexpr float LIMIT_RELEASE_MS    = 150.0f;
constexpr float LIMIT_LOOKAHEAD_MS  = 1.0f;
constexpr float FB_LOWCUT_HZ        = 180.0f;
constexpr float FB_HICUT_HZ         = 7000.0f;
constexpr float FB_CEILING_DB       = -22.0f;
constexpr float FB_RELEASE_MS       = 400.0f;
constexpr float KNOB_GLIDE_MS       = 20.0f;

constexpr int   PARTS        = 80;
constexpr int   CORNERS      = 16;
constexpr int   HIST_LEN     = 16384;
constexpr int   GRAIN_LEN    = 32768;
constexpr int   GRAIN_VOICES = 8;
constexpr int   LINE_LEN     = 8192;
constexpr int   LINE_PAD     = 40;
constexpr int   LINE_STRIDE  = LINE_LEN + LINE_PAD;
constexpr int   ECHO_LEN     = 32768;
constexpr float AP_C0        = 0.982104f;
constexpr float AP_C1        = -1.78806864f;
constexpr float AP_C2        = 1.14840994f;
constexpr float AP_C3        = -0.34188208f;

enum TesseractParamId : uint32_t {
    kParamMix      = 0,
    kParamDecay    = 1,
    kParamSize     = 2,
    kParamTone     = 3,
    kParamRate     = 4,
    kParamGrains   = 5,
    kParamOctUp    = 6,
    kParamReverse  = 7,
    kParamDouble   = 8,
    kParamShimmer  = 9,
    kParamFreeze   = 10,
};

const PerennisParamDesc kTesseractParams[] = {
    {kParamMix,     "Mix",     "MIX", "%", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,    PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamDecay,   "Decay",   "DCY", "",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DECAY,  PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamSize,    "Size",    "SIZ", "",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_TIME,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamTone,    "Tone",    "TON", "",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_TONE,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(0), 0.0f, 1.0f, 0.50f, 0.0f, 0u, nullptr},
    {kParamRate,    "Rate",    "RAT", "",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_RATE,   PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.35f, 0.0f, 0u, nullptr},
    {kParamGrains,  "Grains",  "GRN", "",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_DEPTH,  PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_SMOOTHED | PERENNIS_PARAM_PAGE(1), 0.0f, 1.0f, 0.35f, 0.0f, 0u, nullptr},
    {kParamOctUp,   "Oct Up",  "OCT", "",  PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,   PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamReverse, "Reverse", "REV", "",  PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,   PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamDouble,  "Clifford","DBL", "",  PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,   PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamShimmer, "Shimmer", "SHM", "",  PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,   PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
    {kParamFreeze,  "Freeze",  "FRZ", "",  PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE, PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
};

inline float CoefFromMs(float ms, float rate) { return 1.0f / (ms * 0.001f * rate); }
inline float DbToGain(float db) { return powf(10.0f, db * 0.05f); }
inline float CentsToBend(float cents) { return powf(2.0f, cents / 1200.0f) - 1.0f; }
inline float Clip(float x) {
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
inline float ClipSlope(float x) {
    constexpr float h = 1e-3f;
    return (Clip(x + h) - Clip(x - h)) / (2.0f * h);
}
inline float Around1(float k, float lo_x, float hi_x) {
    return k < 0.5f ? powf(lo_x, 1.0f - 2.0f * k) : powf(hi_x, 2.0f * k - 1.0f);
}
inline float DryTarget(float k)    { return k < 0.5f ? 1.0f : 2.0f * (1.0f - k); }
inline float WetTarget(float k)    { return k < 0.5f ? 2.0f * k : 1.0f; }
inline float DecayTarget(float k)  { return DECAY_MIN_S * powf(DECAY_MAX_S / DECAY_MIN_S, k); }
inline float SizeTarget(float k)   { return Around1(k, SIZE_MIN_X, SIZE_MAX_X); }
inline float ToneTargetDb(float k) { return (2.0f * k - 1.0f) * TONE_RANGE_DB; }
inline float RateTarget(float k)   { return RATE_MIN_HZ * powf(RATE_MAX_HZ / RATE_MIN_HZ, k); }
inline float GrainTarget(float k)  { return powf(k, GRAIN_CURVE); }

inline void Rotate4D(const float* p, float a, float b, float* o) {
    const float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
    o[0] = p[0] * ca - p[3] * sa;
    o[3] = p[0] * sa + p[3] * ca;
    o[1] = p[1] * cb - p[2] * sb;
    o[2] = p[1] * sb + p[2] * cb;
}

inline void Project4D(const float* o, float& s, float& r) {
    s = EYE_DISTANCE / (EYE_DISTANCE - o[3]);
    r = s * sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
}

inline void TurnPlane(float* p, int i, int j, float deg) {
    const float a = deg * PI_F / 180.0f, c = cosf(a), s = sinf(a), x = p[i], y = p[j];
    p[i] = x * c - y * s;
    p[j] = x * s + y * c;
}

inline bool IsPrime(int n) {
    if (n < 2) return false;
    for (int k = 2; k * k <= n; ++k) {
        if (n % k == 0) return false;
    }
    return true;
}

struct Ring {
    float* buf  = nullptr;
    int    mask = 0;
    int    w    = 0;
    void Init(float* mem, int len) {
        buf  = mem;
        mask = len - 1;
        w    = 0;
        memset(buf, 0, sizeof(float) * static_cast<size_t>(len));
    }
    void Write(float x) {
        buf[w] = x;
        w      = (w + 1) & mask;
    }
    float Read(float d) const {
        const int   i = static_cast<int>(d);
        const float f = d - static_cast<float>(i);
        const float a = buf[(w - 1 - i) & mask];
        const float b = buf[(w - 2 - i) & mask];
        return a + f * (b - a);
    }
};

struct Biquad2 {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
    void Reset() { z1 = z2 = 0.0f; }
    void Pass(bool high, float hz, float sr) {
        const float w0 = 2.0f * PI_F * hz / sr, c = cosf(w0), al = sinf(w0) * 0.70710678f, na0 = 1.0f + al;
        const float k = high ? (1.0f + c) * 0.5f : (1.0f - c) * 0.5f;
        b0 = k / na0;
        b1 = (high ? -2.0f * k : 2.0f * k) / na0;
        b2 = k / na0;
        a1 = -2.0f * c / na0;
        a2 = (1.0f - al) / na0;
    }
    float Process(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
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
        low_cut.Reset();
        high_cut.Reset();
    }
    float Process(float x) { return high_cut.Process(low_cut.Process(x * gain)); }
};

struct SoftGate {
    float env = 0.0f, gain = 1.0f, target = 1.0f, env_att = 0.02f, env_rel = 0.001f, open_c = 0.02f, close_c = 0.0001f;
    void Init(float sr) {
        env     = 0.0f;
        gain    = 1.0f;
        target  = 1.0f;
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

struct Frame {
    float   er_d[PARTS], er_g[PARTS];
    float   late_d[CORNERS], late_g[CORNERS];
    float   fa[CORNERS], fb[CORNERS];
    uint8_t inner[PARTS];
    bool    led;
    float   sat_k, sat_kb, sat_off, sat_norm;
    float   pk_b0, pk_b1, pk_b2, pk_a1, pk_a2;
};

struct Reflections {
    float d[PARTS], dd[PARTS], g[PARTS], dg[PARTS];
    void ProcessBlock(const Ring& h, int w0, float* out, int n_smp) {
        const float* buf  = h.buf;
        const int    mask = h.mask;
        for (int n = 0; n < n_smp; ++n) out[n] = 0.0f;
        for (int t = 0; t < PARTS; ++t) {
            float       dt  = d[t];
            float       gt  = g[t];
            const float ddt = dd[t];
            const float dgt = dg[t];
            for (int n = 0; n < n_smp; ++n) {
                const int   i  = static_cast<int>(dt);
                const float fr = dt - static_cast<float>(i);
                const int   r  = w0 + n - i;
                const float x0 = buf[r & mask];
                const float x1 = buf[(r - 1) & mask];
                out[n] += gt * (x0 + fr * (x1 - x0));
                dt += ddt;
                gt += dgt;
            }
            d[t] = dt;
            g[t] = gt;
        }
    }
};

struct Tail {
    float* buf[CORNERS]{};
    int    w = 0;
    float  dcur[CORNERS], dd[CORNERS], gcur[CORNERS], dg[CORNERS];
    float  fa[CORNERS], fb[CORNERS], dfa[CORNERS], dfb[CORNERS], lp[CORNERS], ap[CORNERS];
    float  in_sign[CORNERS], out_sign[CORNERS];

    void Init(float* sdram_lines) {
        w = 0;
        for (int c = 0; c < CORNERS; ++c) {
            buf[c] = sdram_lines + c * LINE_STRIDE;
            memset(buf[c], 0, sizeof(float) * static_cast<size_t>(LINE_STRIDE));
            lp[c] = ap[c] = 0.0f;
            dd[c] = dg[c] = dfa[c] = dfb[c] = 0.0f;
            gcur[c] = 1.0f;
            fa[c]   = 0.0f;
            fb[c]   = 0.5f;
            const int par = (c & 1) ^ ((c >> 1) & 1) ^ ((c >> 2) & 1) ^ ((c >> 3) & 1);
            in_sign[c]    = par ? -1.0f : 1.0f;
            out_sign[c]   = (c & 1) ? -1.0f : 1.0f;
        }
    }

    float Process(float x, float freeze) {
        const int mask = LINE_LEN - 1;
        float     o[CORNERS];
        float     y = 0.0f;
        for (int c = 0; c < CORNERS; ++c) {
            dcur[c] += dd[c];
            gcur[c] += dg[c];
            fa[c] += dfa[c];
            fb[c] += dfb[c];
            int   n  = static_cast<int>(dcur[c]);
            float fr = dcur[c] - static_cast<float>(n);
            if (fr < 0.1f) {
                fr += 1.0f;
                n -= 1;
            }
            const float  a = AP_C0 + fr * (AP_C1 + fr * (AP_C2 + fr * AP_C3));
            const float* q = buf[c] + ((w - 2 - n) & mask);
            const float  v = a * q[1] + q[0] - a * ap[c];
            ap[c]          = v;
            if (freeze == 0.0f) {
                lp[c] = fb[c] * v + fa[c] * lp[c];
            } else {
                const float a_eff = fa[c] * (1.0f - freeze);
                const float b_eff = fb[c] + (FREEZE_GAIN - fb[c]) * freeze;
                lp[c]             = b_eff * v + a_eff * lp[c];
            }
            o[c] = lp[c];
            y += out_sign[c] * gcur[c] * o[c];
        }
        for (int k = 0; k < 4; ++k) {
            const int bit = 1 << k;
            for (int c = 0; c < CORNERS; ++c) {
                if (c & bit) continue;
                const float p = o[c], q = o[c | bit];
                o[c]       = p + q;
                o[c | bit] = p - q;
            }
        }
        for (int c = 0; c < CORNERS; ++c) {
            const float v = o[c] * 0.25f + in_sign[c] * gcur[c] * x;
            buf[c][w]     = v;
            if (w < 3) buf[c][w + LINE_LEN] = v;
        }
        w = (w + 1) & mask;
        return y * 0.25f;
    }
};

struct Grain {
    bool  on   = false;
    float d    = 0.0f;
    float rate = 1.0f;
    float pos  = 0.0f;
    float len  = 1.0f;
    float gain = 1.0f;
};

struct Grains {
    Ring    ring;
    Grain   g[GRAIN_VOICES];
    Biquad2 lowpass1, lowpass2;
    float   timer = 0.0f, norm = 1.0f;
    int     part = 0;

    void Init(float* grain_mem, float sr) {
        ring.Init(grain_mem, GRAIN_LEN);
        norm  = 1.0f / sqrtf(GRAIN_OVERLAP * 0.533f);
        timer = 0.0f;
        part  = 0;
        for (int k = 0; k < GRAIN_VOICES; ++k) g[k] = Grain{};
        lowpass1.Pass(false, GRAIN_LOWPASS_HZ, sr);
        lowpass2.Pass(false, GRAIN_LOWPASS_HZ, sr);
        lowpass1.Reset();
        lowpass2.Reset();
    }

    void Spawn(bool up, bool rev, const float* part_d, const float* part_g, const uint8_t* inner, float len) {
        int v = -1;
        for (int k = 0; k < GRAIN_VOICES; ++k) {
            if (!g[k].on) {
                v = k;
                break;
            }
        }
        if (v < 0) return;
        part = (part + GRAIN_STRIDE) % PARTS;
        const float rate = (up && rev) ? (inner[part] ? -1.0f : 2.0f) : (up ? 2.0f : -1.0f);
        float       d0   = part_d[part];
        if (rate > 1.0f) d0 = fmaxf(d0, (rate - 1.0f) * len + 4.0f);
        const float d_max = static_cast<float>(GRAIN_LEN - 8);
        if (rate < 0.0f && d0 + (1.0f - rate) * len > d_max) d0 = d_max - (1.0f - rate) * len;
        g[v].on   = true;
        g[v].d    = d0;
        g[v].rate = rate;
        g[v].pos  = 0.0f;
        g[v].len  = len;
        g[v].gain = fminf(2.0f, fabsf(part_g[part]) * static_cast<float>(PARTS) * 0.1f);
    }

    float Process(float x, bool up, bool rev, bool run, const float* part_d, const float* part_g, const uint8_t* inner, float sr) {
        ring.Write(x);
        if (!run || !(up || rev)) return 0.0f;
        const float len = GRAIN_MS * 0.001f * sr;
        timer -= 1.0f;
        if (timer <= 0.0f) {
            timer += len / GRAIN_OVERLAP;
            Spawn(up, rev, part_d, part_g, inner, len);
        }
        float y = 0.0f;
        for (int k = 0; k < GRAIN_VOICES; ++k) {
            Grain& gr = g[k];
            if (!gr.on) continue;
            const float p = gr.pos / gr.len;
            y += gr.gain * 4.0f * p * (1.0f - p) * ring.Read(gr.d);
            gr.d += 1.0f - gr.rate;
            gr.pos += 1.0f;
            if (gr.pos >= gr.len) gr.on = false;
        }
        return lowpass2.Process(lowpass1.Process(y * norm));
    }
};

struct ToneTilt {
    float split = 0.3f, lp = 0.0f, gain = 1.0f, target = 1.0f, glide = 0.002f;
    void Init(float sr) {
        split  = 1.0f - expf(-2.0f * PI_F * TONE_SHELF_HZ / sr);
        glide  = CoefFromMs(KNOB_GLIDE_MS, sr);
        lp     = 0.0f;
        gain   = 1.0f;
        target = 1.0f;
    }
    void SetDb(float db) { target = DbToGain(db); }
    float Process(float x) {
        fonepole(gain, target, glide);
        lp += split * (x - lp);
        return lp + gain * (x - lp);
    }
};

struct OutputLimiter {
    float look[64]{};
    int   w = 0, delay = 48;
    float ceiling = 1.0f, env = 0.0f, gain = 1.0f, rel = 0.0001f, att = 0.1f;
    void Init(float sr) {
        memset(look, 0, sizeof(look));
        w       = 0;
        env     = 0.0f;
        gain    = 1.0f;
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

struct FeedbackBus {
    float a_hp = 0.98f, c_lp = 0.5f, x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f, lp = 0.0f;
    float ceiling = 0.2f, env = 0.0f, gain = 1.0f, rel = 0.0001f, att = 0.02f;
    void Init(float sr) {
        x1 = y1 = x2 = y2 = lp = env = 0.0f;
        gain    = 1.0f;
        a_hp    = 1.0f / (1.0f + 2.0f * PI_F * FB_LOWCUT_HZ / sr);
        c_lp    = 1.0f - expf(-2.0f * PI_F * FB_HICUT_HZ / sr);
        ceiling = DbToGain(FB_CEILING_DB);
        rel     = 1.0f - expf(-1.0f / (FB_RELEASE_MS * 0.001f * sr));
        att     = 1.0f - expf(-1.0f / (0.001f * sr));
    }
    float Process(float x) {
        y1 = a_hp * (y1 + x - x1);
        x1 = x;
        y2 = a_hp * (y2 + y1 - x2);
        x2 = y1;
        lp += c_lp * (y2 - lp);
        const float ax     = fabsf(lp);
        env                = ax > env ? ax : env + rel * (ax - env);
        const float target = env > ceiling ? ceiling / env : 1.0f;
        gain += (target < gain ? att : rel) * (target - gain);
        return lp * gain;
    }
};

struct PreColour {
    float k = 1.0f, kb = 0.0f, off = 0.0f, norm = 1.0f, dc_x = 0.0f, dc_y = 0.0f, dc_a = 0.999f;
    void Init(float sr) {
        dc_x = dc_y = 0.0f;
        dc_a        = 1.0f - 2.0f * PI_F * 8.0f / sr;
    }
    void Set(const Frame& f) {
        k    = f.sat_k;
        kb   = f.sat_kb;
        off  = f.sat_off;
        norm = f.sat_norm;
    }
    float Process(float x) {
        const float y = (Clip(k * x + kb) - off) * norm;
        dc_y          = y - dc_x + dc_a * dc_y;
        dc_x          = y;
        return dc_y;
    }
};

struct PostColour {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
    void Reset() { z1 = z2 = 0.0f; }
    void Set(const Frame& f) {
        b0 = f.pk_b0;
        b1 = f.pk_b1;
        b2 = f.pk_b2;
        a1 = f.pk_a1;
        a2 = f.pk_a2;
    }
    float Process(float x) {
        const float y = b0 * x + z1;
        z1            = b1 * x - a1 * y + z2;
        z2            = b2 * x - a2 * y;
        return y;
    }
};

struct Dynamics {
    float thresh_db = -24.0f, ratio = 2.0f, makeup = 1.0f, env = 0.0f, gain = 1.0f, target = 1.0f;
    float c_att = 0.01f, c_rel = 0.001f, det_rel = 0.001f;
    float duck_env = 0.0f, duck_rel = 0.001f, duck_db = 0.0f;
    void Init(float th, float ra, float att_ms, float rel_ms, float makeup_db, float sr) {
        thresh_db = th;
        ratio     = ra;
        makeup    = DbToGain(makeup_db);
        env = duck_env = 0.0f;
        gain = target = makeup;
        c_att         = 1.0f - expf(-1.0f / (att_ms * 0.001f * sr));
        c_rel         = 1.0f - expf(-1.0f / (rel_ms * 0.001f * sr));
        det_rel       = 1.0f - expf(-1.0f / (0.5f * rel_ms * 0.001f * sr));
        duck_rel      = 1.0f - expf(-1.0f / (DUCK_RELEASE_MS * 0.001f * sr));
    }
    void Detect(float x) {
        const float ax = fabsf(x);
        env            = ax > env ? ax : env + det_rel * (ax - env);
    }
    void DetectDuck(float x) {
        const float ax = fabsf(x);
        duck_env       = ax > duck_env ? ax : duck_env + duck_rel * (ax - duck_env);
    }
    void Update() {
        const float lvl  = 20.0f * log10f(env + 1e-9f);
        const float over = lvl - thresh_db;
        float       cut  = 0.0f;
        if (over > 3.0f) {
            cut = over * (1.0f - 1.0f / ratio);
        } else if (over > -3.0f) {
            cut = (over + 3.0f) * (over + 3.0f) / 12.0f * (1.0f - 1.0f / ratio);
        }
        if (duck_db > 0.0f) {
            const float d = 20.0f * log10f(duck_env + 1e-9f);
            cut += duck_db * fclamp((d - (DUCK_THRESH_DB - 12.0f)) / 12.0f, 0.0f, 1.0f);
        }
        target = makeup * DbToGain(-cut);
    }
    float Apply(float x) {
        gain += (target < gain ? c_att : c_rel) * (target - gain);
        return x * gain;
    }
};

struct Echo {
    Ring    ring;
    Biquad2 lc, hc;
    int     d = 1000;
    void Init(float* echo_mem, float sr) {
        ring.Init(echo_mem, ECHO_LEN);
        lc.Pass(true, ECHO_LOWCUT_HZ, sr);
        hc.Pass(false, ECHO_HICUT_HZ, sr);
        lc.Reset();
        hc.Reset();
        d = static_cast<int>(fminf(ECHO_MS, 650.0f) * 0.001f * sr);
    }
    float Process(float x, float inf) {
        const float y    = ring.buf[(ring.w - d) & ring.mask];
        const float yf   = hc.Process(lc.Process(y));
        const float loop = yf + inf * (y - yf);
        const float fb   = ECHO_FEEDBACK + inf * (1.0f - ECHO_FEEDBACK);
        ring.Write((1.0f - inf) * x + fb * loop);
        return y;
    }
};

class TesseractPlugin final : public DspPluginBase {
  public:
    PerennisStatus Init(const PerennisHostApi& host, const PerennisCreateArgs& args) {
        sample_rate_    = args.sample_rate > 0.0f ? args.sample_rate : 48000.0f;
        max_block_size_ = args.max_block_size > 0u ? args.max_block_size : 48u;

        // Hot reflection history + grain source in Fast RAM (192 KB)
        hist_mem_  = AllocFast<float>(host, HIST_LEN);
        grain_mem_ = AllocFast<float>(host, GRAIN_LEN);
        if (!hist_mem_ || !grain_mem_) {
            return PERENNIS_ERR_OUT_OF_FAST_RAM;
        }

        // Freeze echo + 16-line FDN tail in 64 MB SDRAM (~655 KB)
        echo_mem_ = AllocSdram<float>(host, ECHO_LEN);
        line_mem_ = AllocSdram<float>(host, CORNERS * LINE_STRIDE);
        if (!echo_mem_ || !line_mem_) {
            return PERENNIS_ERR_OUT_OF_SDRAM;
        }

        const float def_knobs[6] = {0.50f, 0.50f, 0.50f, 0.50f, 0.35f, 0.35f};
        const bool  def_sw[4]    = {false, false, false, false};
        terrarium_.SetDefaultKnobs(def_knobs);
        terrarium_.SetDefaultSwitches(def_sw);
        return PERENNIS_OK;
    }

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        DspPluginBase::Activate(sample_rate, max_block_size);
        terrarium_.Init(sample_rate_, max_block_size_);
        terrarium_.UseFootswitch1ForBypass(false);

        c_knob_     = CoefFromMs(KNOB_GLIDE_MS, sample_rate_);
        c_freeze_   = CoefFromMs(FREEZE_FADE_MS, sample_rate_);
        er_level_   = DbToGain(ER_LEVEL_DB);
        late_level_ = DbToGain(LATE_LEVEL_DB);
        echo_level_ = DbToGain(ECHO_LEVEL_DB);
        c_echo_     = CoefFromMs(ECHO_FADE_MS, sample_rate_);
        c_inf_      = CoefFromMs(INFINITE_FADE_MS, sample_rate_);

        BuildTesseract();
        Reset();
        return PERENNIS_OK;
    }

    void Reset() {
        in_cond_.Init(PRE_BOOST_DB, INPUT_LOWCUT_HZ, INPUT_HICUT_HZ, sample_rate_);
        out_cond_.Init(POST_BOOST_DB, OUTPUT_LOWCUT_HZ, OUTPUT_HICUT_HZ, sample_rate_);
        gate_.Init(sample_rate_);
        pre_comp_.Init(PRE_COMP_THRESH_DB, PRE_COMP_RATIO, PRE_COMP_ATTACK_MS, PRE_COMP_RELEASE_MS, PRE_COMP_MAKEUP_DB, sample_rate_);
        glue_.Init(GLUE_THRESH_DB, GLUE_RATIO, GLUE_ATTACK_MS, GLUE_RELEASE_MS, GLUE_MAKEUP_DB, sample_rate_);
        glue_.duck_db = DUCK_DB;
        pre_colour_.Init(sample_rate_);
        post_colour_.Reset();
        echo_post_.Reset();
        echo_.Init(echo_mem_, sample_rate_);
        history_.Init(hist_mem_, HIST_LEN);
        tail_.Init(line_mem_);
        grains_.Init(grain_mem_, sample_rate_);
        tone_tilt_.Init(sample_rate_);
        tail_lowcut_.Pass(true, WET_LOWCUT_HZ, sample_rate_);
        wet_lowcut_.Pass(true, WET_LOWCUT_HZ, sample_rate_);
        tail_lowcut_.Reset();
        wet_lowcut_.Reset();
        limiter_.Init(sample_rate_);
        fb_bus_.Init(sample_rate_);

        dry_g_ = 1.0f;
        wet_g_ = 1.0f;
        grain_g_ = shimmer_g_ = late_prev_ = frz_g_ = echo_g_ = inf_g_ = 0.0f;
        fdn_in_      = 1.0f;
        infinite_    = false;
        frozen_      = false;
        combo_       = false;
        fs1_was_     = false;
        fs2_was_     = false;
        block_count_ = 0;

        const float frame_rate = sample_rate_ / static_cast<float>(max_block_size_ * FRAME_BLOCKS);
        comp_a_                = 0.0f;
        comp_b_                = 0.0f;
        comp_c_rate_           = CoefFromMs(RATE_GLIDE_MS, frame_rate);
        comp_c_size_           = CoefFromMs(SIZE_GLIDE_MS, frame_rate);
        comp_frame_s_          = 1.0f / frame_rate;
        comp_set_decay_        = -1.0f;
        comp_set_size_         = -1.0f;
        comp_rate_             = RateTarget(terrarium_.KnobRaw(KNOB_5));
        comp_size_             = SizeTarget(terrarium_.KnobRaw(KNOB_3));

        BuildFrame();
        for (int i = 0; i < PARTS; ++i) {
            reflections_.d[i] = frame_next_.er_d[i];
            reflections_.g[i] = frame_next_.er_g[i];
            part_inner_[i]    = frame_next_.inner[i];
        }
        for (int c = 0; c < CORNERS; ++c) {
            tail_.dcur[c] = frame_next_.late_d[c];
            tail_.gcur[c] = frame_next_.late_g[c];
            tail_.fa[c]   = frame_next_.fa[c];
            tail_.fb[c]   = frame_next_.fb[c];
        }
        pre_colour_.Set(frame_next_);
        post_colour_.Set(frame_next_);
        echo_post_.Set(frame_next_);
        BuildFrame();
        frame_ready_ = true;
    }

    PerennisStatus SetParameter(uint32_t param_id, float value) {
        if (param_id <= kParamGrains) {
            terrarium_.SetKnobTarget(static_cast<int>(param_id), value);
            return PERENNIS_OK;
        }
        if (param_id >= kParamOctUp && param_id <= kParamShimmer) {
            terrarium_.SetSwitchState(static_cast<int>(param_id - kParamOctUp), value >= 0.5f);
            return PERENNIS_OK;
        }
        if (param_id == kParamFreeze) {
            frozen_ = value >= 0.5f;
            return PERENNIS_OK;
        }
        return PERENNIS_ERR_INVALID_PARAM;
    }

    PerennisStatus GetParameter(uint32_t param_id, float& out_value) const {
        if (param_id <= kParamGrains) {
            out_value = terrarium_.KnobRaw(static_cast<int>(param_id));
            return PERENNIS_OK;
        }
        if (param_id >= kParamOctUp && param_id <= kParamShimmer) {
            out_value = terrarium_.Switch(static_cast<int>(param_id - kParamOctUp)) ? 1.0f : 0.0f;
            return PERENNIS_OK;
        }
        if (param_id == kParamFreeze) {
            out_value = frozen_ ? 1.0f : 0.0f;
            return PERENNIS_OK;
        }
        return PERENNIS_ERR_INVALID_PARAM;
    }

    PerennisStatus OnAction(uint32_t action_id, uint32_t event_type, float value) {
        terrarium_.HandleAction(action_id, event_type, value);
        if (action_id == PERENNIS_ACTION_AUX_1 && event_type == PERENNIS_ACTION_TAP) {
            frozen_ = !frozen_;
        } else if (action_id == PERENNIS_ACTION_BYPASS_FS && event_type == PERENNIS_ACTION_TAP) {
            terrarium_.SetEffectOn(!terrarium_.EffectOn());
        } else if (action_id == PERENNIS_ACTION_COMBO_1_2) {
            infinite_ = (event_type == PERENNIS_ACTION_PRESS) || (value >= 0.5f);
        }
        return PERENNIS_OK;
    }

    void Process(const PerennisAudioBuffer& audio) {
        terrarium_.Process();
        terrarium_.AdvanceBlockTime(audio.num_frames);

        const int n_blk = static_cast<int>(audio.num_frames > 64u ? 64u : audio.num_frames);
        if ((block_count_++ % FRAME_BLOCKS) == 0) {
            TakeFrame(n_blk * FRAME_BLOCKS);
        }

        const bool fs1 = terrarium_.FootswitchPressed(FOOTSWITCH_1);
        const bool fs2 = terrarium_.FootswitchPressed(FOOTSWITCH_2);
        if (fs1 && fs2) combo_ = true;
        if (fs1 && fs2) {
            infinite_ = true;
        } else if (combo_) {
            infinite_ = false;
        }
        if (!combo_) {
            if (fs1_was_ && !fs1) terrarium_.SetEffectOn(!terrarium_.EffectOn());
            if (fs2_was_ && !fs2) frozen_ = !frozen_;
        }
        if (!fs1 && !fs2) combo_ = false;
        fs1_was_ = fs1;
        fs2_was_ = fs2;

        const bool  up        = terrarium_.Switch(SWITCH_1);
        const bool  rev       = terrarium_.Switch(SWITCH_2);
        const bool  shimmer   = terrarium_.Switch(SWITCH_4) && (up || rev);
        const float k_mix     = terrarium_.Knob(KNOB_1);
        const float k_grain   = GrainTarget(terrarium_.Knob(KNOB_6));
        const float dry_t     = DryTarget(k_mix);
        const float wet_t     = WetTarget(k_mix);
        const float grain_t   = (up || rev) ? k_grain : 0.0f;
        const float shimmer_t = shimmer ? k_grain * SHIMMER_FB_MAX : 0.0f;

        tone_tilt_.SetDb(ToneTargetDb(terrarium_.Knob(KNOB_4)));
        gate_.Update();
        pre_comp_.Update();
        glue_.Update();

        const int w0 = history_.w;
        for (int i = 0; i < n_blk; ++i) {
            const float in_s = audio.inputs[0][i];
            blk_dry_[i]      = gate_.Process(in_cond_.Process(in_s));
            pre_comp_.Detect(blk_dry_[i]);
            glue_.DetectDuck(blk_dry_[i]);
            blk_feed_[i] = pre_colour_.Process(pre_comp_.Apply(blk_dry_[i]));
            history_.Write(blk_feed_[i]);
        }
        reflections_.ProcessBlock(history_, w0, blk_er_, n_blk);

        for (int i = 0; i < n_blk; ++i) {
            fonepole(dry_g_, dry_t, c_knob_);
            fonepole(wet_g_, wet_t, c_knob_);
            fonepole(grain_g_, grain_t, c_knob_);
            fonepole(shimmer_g_, shimmer_t, c_knob_);
            fonepole(fdn_in_, frozen_ ? 0.0f : 1.0f, c_freeze_);
            fonepole(frz_g_, frozen_ ? 1.0f : 0.0f, c_freeze_);
            fonepole(inf_g_, infinite_ ? 1.0f : 0.0f, c_inf_);
            fonepole(echo_g_, (frozen_ || infinite_) ? echo_level_ : 0.0f, (frozen_ || infinite_) ? c_freeze_ : c_echo_);

            const float dry       = blk_dry_[i];
            const float er        = blk_er_[i];
            const float feed      = blk_feed_[i];
            const float fb        = fb_bus_.Process(late_prev_);
            const bool  grain_run = grain_g_ > 1e-6f || shimmer_g_ > 1e-6f;
            const float gr        = grains_.Process(shimmer ? fb : feed, up, rev, grain_run,
                                                    reflections_.d, reflections_.g, part_inner_, sample_rate_);
            const float send      = gr * (shimmer ? shimmer_g_ : grain_g_ * GRAIN_SEND);
            const float late      = tail_.Process(tail_lowcut_.Process((er * ER_TO_TAIL + send) * fdn_in_), 1.0f - fdn_in_);
            late_prev_            = late;

            const float wet0   = wet_lowcut_.Process(tone_tilt_.Process(er_level_ * er + late_level_ * late + grain_g_ * GRAIN_DIRECT * gr));
            const float wet1   = post_colour_.Process(wet0);
            glue_.Detect(wet1);
            const float wet    = glue_.Apply(wet1);
            const float ech    = echo_.Process(feed, inf_g_);
            const float guitar = dry + frz_g_ * (feed - dry) + echo_g_ * echo_post_.Process(ech);
            const float mixed  = dry_g_ * guitar + wet_g_ * wet;
            const float safe   = limiter_.Process(out_cond_.Process(mixed));
            const float out_s  = terrarium_.Output(audio.inputs[0][i], safe);

            audio.outputs[0][i] = out_s;
            if (audio.num_channels >= 2u) {
                audio.outputs[1][i] = out_s;
            }
        }
    }

    void ProcessBackground() {
        if (!frame_ready_) {
            BuildFrame();
            COMPILER_FENCE();
            frame_ready_ = true;
        }
        const bool blink = ((terrarium_.Millis() / 60u) & 1u) != 0u;
        terrarium_.SetLed(LED_2, infinite_ ? blink : (frozen_ || (terrarium_.EffectOn() && led_outer_)));
    }

    uint32_t GetStatusLeds(float* out_led_values, uint32_t max_leds) const {
        return terrarium_.ExportLeds(out_led_values, max_leds);
    }

  private:
    void BuildTesseract() {
        int n = 0;
        for (int code = 0; code < 81; ++code) {
            float p[4];
            int   zeros = 0, bits = 0, c = code;
            for (int k = 0; k < 4; ++k) {
                const int v = c % 3 - 1;
                c /= 3;
                p[k] = static_cast<float>(v);
                if (v == 0) ++zeros;
                if (v > 0) bits |= 1 << k;
            }
            if (zeros == 4) continue;
            const float lev[4] = {ER_LEVEL_CORNER, ER_LEVEL_EDGE, ER_LEVEL_FACE, ER_LEVEL_CUBE};
            part_dim_[n]       = zeros;
            part_level_[n]     = ((zeros & 1) ? -1.0f : 1.0f) * lev[zeros];
            if (zeros == 0) corner_part_[bits] = n;
            if (zeros == 3 && p[3] > 0.0f) cell_w_ = n;
            if (zeros == 3 && p[0] > 0.0f) cell_x_ = n;
            TurnPlane(p, 0, 1, REST_TILT_XY_DEG);
            TurnPlane(p, 2, 3, REST_TILT_ZW_DEG);
            TurnPlane(p, 0, 2, REST_TILT_XZ_DEG);
            TurnPlane(p, 1, 3, REST_TILT_YW_DEG);
            for (int k = 0; k < 4; ++k) part_p_[n][k] = p[k];
            ++n;
        }

        constexpr int   STEPS = 360;
        const float     da    = 2.0f * PI_F / static_cast<float>(STEPS);
        float           s_sum[CORNERS]{};
        float           r_prev[2][PARTS]{};
        float           s_prev[2][CORNERS]{};
        float           ds_max[CORNERS]{};
        float           energy = 0.0f;
        r_ref_                 = 0.0f;
        max_dr_                = 0.0f;

        for (int st = 0; st <= STEPS; ++st) {
            const float a = da * static_cast<float>(st);
            for (int mode = 0; mode < 2; ++mode) {
                float e = 0.0f;
                for (int i = 0; i < PARTS; ++i) {
                    float o[4], s, r;
                    Rotate4D(part_p_[i], a, mode ? a : 0.0f, o);
                    Project4D(o, s, r);
                    if (st > 0) max_dr_ = fmaxf(max_dr_, fabsf(r - r_prev[mode][i]) / da);
                    r_prev[mode][i] = r;
                    r_ref_          = fmaxf(r_ref_, r);
                    if (st == 0) part_r_rest_[i] = r;
                    if (mode == 0 && st < STEPS) {
                        const float g = part_level_[i] * powf(s, ER_PERSPECTIVE);
                        e += g * g;
                    }
                }
                for (int b = 0; b < CORNERS; ++b) {
                    float o[4], s, r;
                    Rotate4D(part_p_[corner_part_[b]], a, mode ? a : 0.0f, o);
                    Project4D(o, s, r);
                    if (st > 0) ds_max[b] = fmaxf(ds_max[b], fabsf(s - s_prev[mode][b]) / da);
                    s_prev[mode][b] = s;
                    if (mode == 0 && st < STEPS) s_sum[b] += s;
                }
                if (mode == 0 && st < STEPS) energy += e;
                {
                    float o[4], s, r;
                    Rotate4D(part_p_[cell_w_], a, mode ? a : 0.0f, o);
                    Project4D(o, s, r);
                    if (st == 0 && mode == 0) {
                        swell_lo_ = s;
                        swell_hi_ = s;
                    }
                    swell_lo_ = fminf(swell_lo_, s);
                    swell_hi_ = fmaxf(swell_hi_, s);
                }
            }
        }
        er_norm_    = 1.0f / sqrtf(energy / static_cast<float>(STEPS));
        max_ds_rel_ = 0.0f;
        for (int b = 0; b < CORNERS; ++b) {
            corner_s_mean_[b] = s_sum[b] / static_cast<float>(STEPS);
            max_ds_rel_       = fmaxf(max_ds_rel_, ds_max[b] / corner_s_mean_[b]);
        }

        float lo = 1e9f, hi = 0.0f;
        for (int b = 0; b < CORNERS; ++b) {
            lo = fminf(lo, part_r_rest_[corner_part_[b]]);
            hi = fmaxf(hi, part_r_rest_[corner_part_[b]]);
        }
        for (int b = 0; b < CORNERS; ++b) {
            const float t = (part_r_rest_[corner_part_[b]] - lo) / fmaxf(hi - lo, 1e-6f);
            int         len = static_cast<int>((LATE_MIN_MS + (LATE_MAX_MS - LATE_MIN_MS) * t) * 0.001f * sample_rate_);
            for (;; ++len) {
                if (!IsPrime(len)) continue;
                bool used = false;
                for (int q = 0; q < b; ++q) used = used || (corner_line_[q] == len);
                if (!used) break;
            }
            corner_line_[b] = len;
        }
    }

    void BuildFrame() {
        const float rate_t  = RateTarget(terrarium_.Knob(KNOB_5));
        const float size_t  = SizeTarget(terrarium_.Knob(KNOB_3));
        const float decay_s = DecayTarget(terrarium_.Knob(KNOB_2));
        const bool  dbl     = terrarium_.Switch(SWITCH_3);

        fonepole(comp_rate_, rate_t, comp_c_rate_);
        fonepole(comp_size_, size_t, comp_c_size_);
        const float w = 2.0f * PI_F * comp_rate_;
        comp_a_ += w * comp_frame_s_;
        if (comp_a_ > 2.0f * PI_F) comp_a_ -= 2.0f * PI_F;
        if (dbl) {
            comp_b_ += w * comp_frame_s_;
            if (comp_b_ > 2.0f * PI_F) comp_b_ -= 2.0f * PI_F;
        }

        const float w_smp    = w / sample_rate_;
        const float span     = ER_SPAN_MS * 0.001f * sample_rate_ * comp_size_ / r_ref_;
        const float er_bend  = w_smp * span * max_dr_;
        const float er_swing = fminf(1.0f, CentsToBend(ER_MAX_CENTS) / fmaxf(er_bend, 1e-9f));
        const float er_min   = ER_MIN_MS * 0.001f * sample_rate_;

        for (int i = 0; i < PARTS; ++i) {
            float o[4], s, r;
            Rotate4D(part_p_[i], comp_a_, comp_b_, o);
            Project4D(o, s, r);
            frame_next_.er_d[i]  = er_min + span * (part_r_rest_[i] + er_swing * (r - part_r_rest_[i]));
            frame_next_.er_g[i]  = part_level_[i] * powf(s, ER_PERSPECTIVE) * er_norm_;
            frame_next_.inner[i] = o[3] < 0.0f ? 1u : 0u;
        }

        const float late_bend  = w_smp * (LATE_MAX_MS * 0.001f * sample_rate_ * comp_size_) * LATE_WARP * max_ds_rel_;
        const float late_swing = fminf(1.0f, CentsToBend(LATE_MAX_CENTS) / fmaxf(late_bend, 1e-9f));
        for (int c = 0; c < CORNERS; ++c) {
            float o[4], s, r;
            Rotate4D(part_p_[corner_part_[c]], comp_a_, comp_b_, o);
            Project4D(o, s, r);
            const float rel        = s / corner_s_mean_[c] - 1.0f;
            frame_next_.late_d[c]  = static_cast<float>(corner_line_[c]) * comp_size_ * (1.0f + LATE_WARP * late_swing * rel) - 2.0f;
            frame_next_.late_g[c]  = fclamp(1.0f + LATE_SWELL * rel, 0.3f, 2.0f);
            if (c == 0) frame_next_.led = o[3] > 0.0f;
        }

        {
            float o[4], s, r;
            Rotate4D(part_p_[cell_w_], comp_a_, comp_b_, o);
            Project4D(o, s, r);
            const float swell = fclamp((s - swell_lo_) / fmaxf(swell_hi_ - swell_lo_, 1e-6f), 0.0f, 1.0f);
            Rotate4D(part_p_[cell_x_], comp_a_, comp_b_, o);
            const float twist = fclamp(0.5f * (o[3] + 1.0f), 0.0f, 1.0f);

            frame_next_.sat_k    = DbToGain(PRE_DRIVE_MIN_DB + (PRE_DRIVE_MAX_DB - PRE_DRIVE_MIN_DB) * swell);
            frame_next_.sat_kb   = frame_next_.sat_k * PRE_ASYM * (2.0f * twist - 1.0f);
            frame_next_.sat_off  = Clip(frame_next_.sat_kb);
            frame_next_.sat_norm = 1.0f / (frame_next_.sat_k * ClipSlope(frame_next_.sat_kb));

            const float hz = POST_PEAK_LO_HZ * powf(POST_PEAK_HI_HZ / POST_PEAK_LO_HZ, swell);
            const float A  = powf(10.0f, (POST_PEAK_MIN_DB + (POST_PEAK_MAX_DB - POST_PEAK_MIN_DB) * twist) / 40.0f);
            const float w0 = 2.0f * PI_F * hz / sample_rate_;
            const float al = sinf(w0) / (2.0f * POST_PEAK_Q);
            const float cw = cosf(w0);
            const float a0 = 1.0f + al / A;
            frame_next_.pk_b0 = (1.0f + al * A) / a0;
            frame_next_.pk_b1 = -2.0f * cw / a0;
            frame_next_.pk_b2 = (1.0f - al * A) / a0;
            frame_next_.pk_a1 = -2.0f * cw / a0;
            frame_next_.pk_a2 = (1.0f - al / A) / a0;
        }

        if (fabsf(decay_s - comp_set_decay_) > 1e-3f * fabsf(comp_set_decay_) ||
            fabsf(comp_size_ - comp_set_size_) > 1e-4f) {
            comp_set_decay_ = decay_s;
            comp_set_size_  = comp_size_;
            for (int c = 0; c < CORNERS; ++c) {
                const float len  = static_cast<float>(corner_line_[c]) * comp_size_;
                const float g_lo = powf(10.0f, -3.0f * len / (sample_rate_ * decay_s));
                const float g_hi = powf(10.0f, -3.0f * len / (sample_rate_ * decay_s * DECAY_HI_RATIO));
                frame_next_.fa[c] = (g_lo - g_hi) / (g_lo + g_hi);
                frame_next_.fb[c] = g_lo * (1.0f - frame_next_.fa[c]);
            }
        }
    }

    void TakeFrame(int ramp) {
        if (!frame_ready_) {
            for (int i = 0; i < PARTS; ++i) {
                reflections_.dd[i] = 0.0f;
                reflections_.dg[i] = 0.0f;
            }
            for (int c = 0; c < CORNERS; ++c) {
                tail_.dd[c]  = 0.0f;
                tail_.dg[c]  = 0.0f;
                tail_.dfa[c] = 0.0f;
                tail_.dfb[c] = 0.0f;
            }
            return;
        }
        COMPILER_FENCE();
        const float inv = 1.0f / static_cast<float>(ramp > 1 ? ramp : 1);
        for (int i = 0; i < PARTS; ++i) {
            reflections_.dd[i] = (frame_next_.er_d[i] - reflections_.d[i]) * inv;
            reflections_.dg[i] = (frame_next_.er_g[i] - reflections_.g[i]) * inv;
            part_inner_[i]     = frame_next_.inner[i];
        }
        for (int c = 0; c < CORNERS; ++c) {
            tail_.dd[c]  = (frame_next_.late_d[c] - tail_.dcur[c]) * inv;
            tail_.dg[c]  = (frame_next_.late_g[c] - tail_.gcur[c]) * inv;
            tail_.dfa[c] = (frame_next_.fa[c] - tail_.fa[c]) * inv;
            tail_.dfb[c] = (frame_next_.fb[c] - tail_.fb[c]) * inv;
        }
        led_outer_ = frame_next_.led;
        pre_colour_.Set(frame_next_);
        post_colour_.Set(frame_next_);
        echo_post_.Set(frame_next_);
        COMPILER_FENCE();
        frame_ready_ = false;
    }

    VirtualTerrarium terrarium_{};

    float* hist_mem_  = nullptr;
    float* grain_mem_ = nullptr;
    float* echo_mem_  = nullptr;
    float* line_mem_  = nullptr;

    // Geometry state
    float part_p_[PARTS][4]{};
    int   part_dim_[PARTS]{};
    float part_level_[PARTS]{};
    float part_r_rest_[PARTS]{};
    float corner_s_mean_[CORNERS]{};
    int   corner_part_[CORNERS]{};
    int   corner_line_[CORNERS]{};
    float r_ref_      = 1.0f;
    float max_dr_     = 1.0f;
    float max_ds_rel_ = 1.0f;
    float er_norm_    = 1.0f;
    int   cell_w_     = 0;
    int   cell_x_     = 0;
    float swell_lo_   = 0.5f;
    float swell_hi_   = 2.0f;

    // Compiler state
    Frame         frame_next_{};
    volatile bool frame_ready_   = false;
    float         comp_a_        = 0.0f;
    float         comp_b_        = 0.0f;
    float         comp_rate_     = 0.1f;
    float         comp_size_     = 1.0f;
    float         comp_set_decay_ = -1.0f;
    float         comp_set_size_  = -1.0f;
    float         comp_c_rate_   = 0.01f;
    float         comp_c_size_   = 0.01f;
    float         comp_frame_s_  = 0.004f;

    // DSP modules
    Conditioner   in_cond_{}, out_cond_{};
    Dynamics      pre_comp_{}, glue_{};
    PreColour     pre_colour_{};
    PostColour    post_colour_{}, echo_post_{};
    Echo          echo_{};
    SoftGate      gate_{};
    Ring          history_{};
    Reflections   reflections_{};
    Tail          tail_{};
    Grains        grains_{};
    ToneTilt      tone_tilt_{};
    Biquad2       tail_lowcut_{}, wet_lowcut_{};
    OutputLimiter limiter_{};
    FeedbackBus   fb_bus_{};

    // Player state
    float         dry_g_ = 1.0f, wet_g_ = 1.0f, grain_g_ = 0.0f, shimmer_g_ = 0.0f, fdn_in_ = 1.0f, late_prev_ = 0.0f;
    float         c_knob_ = 0.01f, c_freeze_ = 0.001f, er_level_ = 1.0f, late_level_ = 1.0f;
    float         blk_dry_[64]{}, blk_er_[64]{}, blk_feed_[64]{};
    float         frz_g_ = 0.0f, echo_g_ = 0.0f, inf_g_ = 0.0f, c_echo_ = 0.0001f, c_inf_ = 0.01f, echo_level_ = 0.5f;
    volatile bool infinite_    = false;
    volatile bool frozen_      = false;
    volatile bool led_outer_   = false;
    bool          combo_       = false;
    bool          fs1_was_     = false;
    bool          fs2_was_     = false;
    uint8_t       part_inner_[PARTS]{};
    int           block_count_ = 0;
};

} // namespace

PERENNIS_EXPORT_PLUGIN(
    TesseractPlugin,
    (PerennisPluginDescriptor{
        PERENNIS_ABI_VERSION,
        sizeof(PerennisPluginDescriptor),
        "completedfx.tesseract",
        "Tesseract Reverb",
        "VeePedalDude (Perennis port)",
        "1.0.0",
        PERENNIS_CAT_REVERB,
        PERENNIS_IO_MONO | PERENNIS_IO_STEREO | PERENNIS_IO_MONO_TO_STEREO,
        PERENNIS_PLUGIN_FLAG_HAS_BACKGROUND | PERENNIS_PLUGIN_FLAG_TAIL_ON_BYPASS |
            PERENNIS_PLUGIN_FLAG_HAS_FREEZE | PERENNIS_PLUGIN_FLAG_HAS_ACTIONS |
            PERENNIS_PLUGIN_FLAG_OWNS_BYPASS,
        sizeof(TesseractPlugin) + (HIST_LEN + GRAIN_LEN) * sizeof(float),
        (ECHO_LEN + CORNERS * LINE_STRIDE) * sizeof(float),
        static_cast<uint32_t>(sizeof(kTesseractParams) / sizeof(kTesseractParams[0])),
        kTesseractParams,
        PluginAdapter<TesseractPlugin>::MakeVTable(),
    }))
