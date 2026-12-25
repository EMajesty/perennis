#include <perennis/abi.h>
#include <perennis/runtime/host_runtime.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace perennis::runtime;

extern "C" {
const PerennisPluginDescriptor* perennis_desktop_entry_gain(void);
const PerennisPluginDescriptor* perennis_desktop_entry_filter(void);
const PerennisPluginDescriptor* perennis_desktop_entry_delay(void);
const PerennisPluginDescriptor* perennis_desktop_entry_reverb(void);
}

namespace {

constexpr float    kSampleRate = 48000.0f;
constexpr uint32_t kBlockSize  = 48u;
constexpr float    kTwoPi      = 6.28318530717958647692f;

void PumpSilence(void* ctx) {
    auto* rt = static_cast<HostRuntime*>(ctx);
    float z[kBlockSize]{};
    float ol[kBlockSize]{};
    float orr[kBlockSize]{};
    const float* in[2]  = {z, z};
    float*       out[2] = {ol, orr};
    rt->ProcessAudio(in, out, 2u, kBlockSize);
}

float MeasureSineRms(HostRuntime& rt, float freq_hz, uint32_t total_blocks, uint32_t measure_from_block) {
    float in_l[kBlockSize], in_r[kBlockSize], out_l[kBlockSize], out_r[kBlockSize];
    const float* in_p[2]  = {in_l, in_r};
    float*       out_p[2] = {out_l, out_r};

    double sum_sq = 0.0;
    size_t count  = 0u;
    float  phase  = 0.0f;
    const float inc = kTwoPi * freq_hz / kSampleRate;

    for (uint32_t b = 0; b < total_blocks; ++b) {
        for (uint32_t i = 0; i < kBlockSize; ++i) {
            const float s = 0.5f * std::sin(phase);
            phase += inc;
            if (phase >= kTwoPi) {
                phase -= kTwoPi;
            }
            in_l[i] = s;
            in_r[i] = s;
        }
        rt.ProcessAudio(in_p, out_p, 2u, kBlockSize);
        if (b >= measure_from_block) {
            for (uint32_t i = 0; i < kBlockSize; ++i) {
                assert(std::isfinite(out_l[i]) && std::isfinite(out_r[i]));
                sum_sq += static_cast<double>(out_l[i]) * static_cast<double>(out_l[i]);
                ++count;
            }
        }
    }
    return static_cast<float>(std::sqrt(sum_sq / static_cast<double>(count)));
}

} // namespace

int main() {
    // Allocate desktop backing arenas simulating STM32H750 D2 Fast RAM (256 KB) & SDRAM (4 MB slice)
    std::vector<uint8_t> fast_ram(256u * 1024u, 0u);
    std::vector<uint8_t> sdram(4u * 1024u * 1024u, 0u);

    HostRuntime::Config cfg{};
    cfg.sample_rate               = kSampleRate;
    cfg.block_size                = kBlockSize;
    cfg.num_channels              = 2u;
    cfg.hw_profile                = HardwareProfileId::Terrarium;
    cfg.loader_cfg.fast_ram_base  = fast_ram.data();
    cfg.loader_cfg.fast_ram_size  = fast_ram.size();
    cfg.loader_cfg.sdram_base     = sdram.data();
    cfg.loader_cfg.sdram_size     = sdram.size();

    HostRuntime rt;
    rt.Init(cfg, nullptr);

    // -------------------------------------------------------------------------
    // 1. Gain Plugin DSP Verification
    // -------------------------------------------------------------------------
    assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_gain(), &PumpSilence, &rt) == LoadError::Ok);
    assert(rt.Loader().FastRamArena().Used() > 0u);
    assert(rt.Loader().SdramArena().Used() == 0u);

    // Default 0 dB -> RMS of 0.5*sin is ~0.3535
    const float rms_0db = MeasureSineRms(rt, 1000.0f, 30u, 15u);
    assert(std::fabs(rms_0db - 0.3535f) < 0.01f);

    // +6 dB drive -> ~2x RMS
    assert(rt.SetParameterDirect(0u, 6.0206f));
    const float rms_6db = MeasureSineRms(rt, 1000.0f, 40u, 25u);
    assert(std::fabs(rms_6db / rms_0db - 2.0f) < 0.05f);

    // Soft-clip bounds hot +24 dB signal cleanly below ~1.05
    assert(rt.SetParameterDirect(0u, 24.0f));
    assert(rt.SetParameterDirect(3u, 1.0f));
    const float rms_clip = MeasureSineRms(rt, 1000.0f, 40u, 25u);
    assert(rms_clip > 0.5f && rms_clip < 1.1f);

    // -------------------------------------------------------------------------
    // 2. Resonant SVF Filter Plugin DSP Verification
    // -------------------------------------------------------------------------
    assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_filter(), &PumpSilence, &rt) == LoadError::Ok);
    // Lowpass @ 600 Hz
    assert(rt.SetParameterDirect(0u, 600.0f));
    assert(rt.SetParameterDirect(1u, 0.2f));
    assert(rt.SetParameterDirect(4u, 0.0f)); // LP
    const float lp_low  = MeasureSineRms(rt, 150.0f, 40u, 20u);
    const float lp_high = MeasureSineRms(rt, 8000.0f, 40u, 20u);
    assert(lp_low > 0.25f && lp_high < 0.04f);

    // Highpass @ 2000 Hz
    assert(rt.SetParameterDirect(0u, 2000.0f));
    assert(rt.SetParameterDirect(4u, 2.0f)); // HP
    const float hp_low  = MeasureSineRms(rt, 150.0f, 40u, 20u);
    const float hp_high = MeasureSineRms(rt, 8000.0f, 40u, 20u);
    assert(hp_high > 0.25f && hp_low < 0.04f);

    // -------------------------------------------------------------------------
    // 3. SDRAM Stereo Delay Plugin DSP Verification
    // -------------------------------------------------------------------------
    assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_delay(), &PumpSilence, &rt) == LoadError::Ok);
    // Verify real SDRAM arena allocation (~1.54 MB for 2 x 4.0s stereo delay lines)
    assert(rt.Loader().SdramArena().Used() >= 1500000u);

    assert(rt.SetParameterDirect(0u, 100.0f));   // 100 ms = 4800 samples = 100 blocks
    assert(rt.SetParameterDirect(1u, 0.65f));    // feedback
    assert(rt.SetParameterDirect(2u, 10000.0f)); // bright tone for crisp echo test
    assert(rt.SetParameterDirect(3u, 0.0f));     // mod off for exact timing test
    assert(rt.SetParameterDirect(4u, 1.0f));     // 100% wet
    assert(rt.SetParameterDirect(5u, 1.0f));     // ping-pong ON

    // Settle fade-in & smoothers
    for (int b = 0; b < 250; ++b) {
        PumpSilence(&rt);
    }

    // Feed a short 8-sample burst on L+R and inspect echoes across 250 ms
    float peak_echo_l = 0.0f;
    float peak_echo_r = 0.0f;
    uint32_t peak_l_sample = 0u;
    uint32_t peak_r_sample = 0u;

    for (uint32_t b = 0; b < 260u; ++b) {
        float in_l[kBlockSize]{}, in_r[kBlockSize]{}, out_l[kBlockSize]{}, out_r[kBlockSize]{};
        if (b == 0u) {
            for (int k = 0; k < 8; ++k) {
                in_l[k] = 0.8f;
                in_r[k] = 0.8f;
            }
        }
        const float* in_p[2]  = {in_l, in_r};
        float*       out_p[2] = {out_l, out_r};
        rt.ProcessAudio(in_p, out_p, 2u, kBlockSize);

        for (uint32_t i = 0; i < kBlockSize; ++i) {
            assert(std::isfinite(out_l[i]) && std::isfinite(out_r[i]));
            const uint32_t sample_idx = b * kBlockSize + i;
            if (sample_idx > 1000u) {
                if (std::fabs(out_l[i]) > peak_echo_l) {
                    peak_echo_l   = std::fabs(out_l[i]);
                    peak_l_sample = sample_idx;
                }
                if (std::fabs(out_r[i]) > peak_echo_r) {
                    peak_echo_r   = std::fabs(out_r[i]);
                    peak_r_sample = sample_idx;
                }
            }
        }
    }
    // First echo on L near ~4800 samples (100 ms), ping-pong echo on R near ~9600 samples (200 ms)
    assert(peak_echo_l > 0.4f);
    assert(peak_echo_r > 0.2f);
    assert(peak_l_sample > 4500u && peak_l_sample < 5100u);
    assert(peak_r_sample > 9200u && peak_r_sample < 10000u);

    // Background processing hook updates tempo status LED
    rt.ProcessBackground();
    float leds[2]{};
    const uint32_t led_cnt = rt.Loader().Current().descriptor->vtable.get_status_leds(
        rt.Loader().Current().instance, leds, 2u);
    assert(led_cnt == 1u);

    // -------------------------------------------------------------------------
    // 4. SDRAM FDN Reverb Plugin DSP Verification
    // -------------------------------------------------------------------------
    assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_reverb(), &PumpSilence, &rt) == LoadError::Ok);
    assert(rt.Loader().SdramArena().Used() >= 450000u);

    assert(rt.SetParameterDirect(0u, 3.0f));  // 3s decay
    assert(rt.SetParameterDirect(3u, 10.0f)); // 10 ms predelay
    assert(rt.SetParameterDirect(4u, 1.0f));  // 100% wet

    for (int b = 0; b < 50; ++b) {
        PumpSilence(&rt);
    }

    // Feed burst then verify stereo decaying reverb tail
    double early_energy = 0.0;
    double late_energy  = 0.0;
    for (uint32_t b = 0; b < 600u; ++b) {
        float in_l[kBlockSize]{}, in_r[kBlockSize]{}, out_l[kBlockSize]{}, out_r[kBlockSize]{};
        if (b < 2u) {
            for (uint32_t i = 0; i < kBlockSize; ++i) {
                in_l[i] = 0.6f * std::sin(0.2f * static_cast<float>(b * kBlockSize + i));
                in_r[i] = in_l[i];
            }
        }
        const float* in_p[2]  = {in_l, in_r};
        float*       out_p[2] = {out_l, out_r};
        rt.ProcessAudio(in_p, out_p, 2u, kBlockSize);

        for (uint32_t i = 0; i < kBlockSize; ++i) {
            assert(std::isfinite(out_l[i]) && std::isfinite(out_r[i]));
            const double e = static_cast<double>(out_l[i]) * out_l[i] + static_cast<double>(out_r[i]) * out_r[i];
            if (b >= 60u && b < 160u) {
                early_energy += e;
            } else if (b >= 450u && b < 550u) {
                late_energy += e;
            }
        }
    }
    assert(early_energy > 0.1);
    assert(late_energy > 0.005 && late_energy < early_energy);

    // Engage Freeze mode and verify tail sustains energy cleanly
    assert(rt.SetParameterDirect(5u, 1.0f));
    double freeze_energy = 0.0;
    for (uint32_t b = 0; b < 400u; ++b) {
        float z[kBlockSize]{}, out_l[kBlockSize]{}, out_r[kBlockSize]{};
        const float* in_p[2]  = {z, z};
        float*       out_p[2] = {out_l, out_r};
        rt.ProcessAudio(in_p, out_p, 2u, kBlockSize);
        if (b >= 300u) {
            for (uint32_t i = 0; i < kBlockSize; ++i) {
                assert(std::isfinite(out_l[i]) && std::isfinite(out_r[i]));
                freeze_energy += static_cast<double>(out_l[i]) * out_l[i];
            }
        }
    }
    assert(freeze_energy > 0.001);

    // Clean unload reclaims all Fast RAM & SDRAM arenas
    rt.UnloadCurrent(&PumpSilence, &rt);
    assert(!rt.Loader().IsLoaded());
    assert(rt.Loader().FastRamArena().Used() == 0u);
    assert(rt.Loader().SdramArena().Used() == 0u);
    assert(rt.Engine().Stats().nan_inf_clamps == 0u);

    std::printf("test_plugins_dsp: PASS\n");
    return 0;
}
