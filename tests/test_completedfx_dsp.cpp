#include <perennis/abi.h>
#include <perennis/runtime/host_runtime.hpp>
#include "wav_io.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace perennis::runtime;
using namespace perennis::test_harness;

extern "C" {
const PerennisPluginDescriptor* perennis_desktop_entry_gain(void);
const PerennisPluginDescriptor* perennis_desktop_entry_filter(void);
const PerennisPluginDescriptor* perennis_desktop_entry_delay(void);
const PerennisPluginDescriptor* perennis_desktop_entry_reverb(void);
const PerennisPluginDescriptor* perennis_desktop_entry_tesseract(void);
const PerennisPluginDescriptor* perennis_desktop_entry_mobius_phaser(void);
const PerennisPluginDescriptor* perennis_desktop_entry_sierpinski(void);
}

namespace {

constexpr float    kSampleRate = 48000.0f;
constexpr uint32_t kBlockSize  = 48u;

void PumpSilence(void* ctx) {
    auto* rt = static_cast<HostRuntime*>(ctx);
    float z[kBlockSize]{}, ol[kBlockSize]{}, orr[kBlockSize]{};
    const float* in[2]  = {z, z};
    float*       out[2] = {ol, orr};
    rt->ProcessAudio(in, out, 2u, kBlockSize);
}

} // namespace

int main() {
    std::vector<uint8_t> fast_ram(PERENNIS_PLUGIN_FAST_RAM_SIZE, 0u);
    std::vector<uint8_t> sdram(8u * 1024u * 1024u, 0u);

    HostRuntime::Config cfg{};
    cfg.sample_rate              = kSampleRate;
    cfg.block_size               = kBlockSize;
    cfg.num_channels             = 2u;
    cfg.hw_profile               = HardwareProfileId::Terrarium;
    cfg.loader_cfg.fast_ram_base = fast_ram.data();
    cfg.loader_cfg.fast_ram_size = fast_ram.size();
    cfg.loader_cfg.sdram_base    = sdram.data();
    cfg.loader_cfg.sdram_size    = sdram.size();

    HostRuntime rt;
    rt.Init(cfg, nullptr);

    // =========================================================================
    // 1. Tesseract (CompletedFX 4D Hypercube Reverb)
    // =========================================================================
    {
        const PerennisPluginDescriptor* desc = perennis_desktop_entry_tesseract();
        assert(std::strcmp(desc->plugin_id, "completedfx.tesseract") == 0);
        assert((desc->flags & PERENNIS_PLUGIN_FLAG_HAS_ACTIONS) != 0u);

        assert(rt.SwitchToDirectDescriptor(desc, &PumpSilence, &rt) == LoadError::Ok);

        // Verify Fast RAM (hist_mem + grain_mem + state <= 256 KB) and SDRAM (~655 KB)
        const LoaderMemoryTelemetry mem = rt.Loader().MemoryTelemetry();
        assert(mem.fast_ram_used_bytes >= 196608u && mem.fast_ram_used_bytes <= PERENNIS_PLUGIN_FAST_RAM_SIZE);
        assert(mem.sdram_used_bytes >= 600000u && mem.sdram_used_bytes < 1024u * 1024u);

        // Configure 100% wet, generous decay, grains + shimmer enabled
        assert(rt.SetParameterDirect(0u, 1.0f));  // Mix
        assert(rt.SetParameterDirect(1u, 0.70f)); // Decay
        assert(rt.SetParameterDirect(2u, 0.55f)); // Size
        assert(rt.SetParameterDirect(3u, 0.65f)); // Tone
        assert(rt.SetParameterDirect(4u, 0.45f)); // Rate
        assert(rt.SetParameterDirect(5u, 0.40f)); // Grains
        assert(rt.SetParameterDirect(6u, 1.0f));  // Oct Up
        assert(rt.SetParameterDirect(9u, 1.0f));  // Shimmer

        // Settle fade-in & background geometry frame compiler
        for (int b = 0; b < 40; ++b) {
            PumpSilence(&rt);
            rt.ProcessBackground();
        }

        // Process 1.5s guitar chord burst -> dense evolving tail
        const WavAudio chord  = GenerateGuitarChordBurst(72000u, 48000u, 0.30f);
        const WavAudio wet    = RenderOffline(rt, chord, kBlockSize, 4u);
        const SignalMetrics early = ComputeMetrics(wet, 4800u, 24000u);
        const SignalMetrics late  = ComputeMetrics(wet, 48000u, 72000u);

        assert(early.nan_inf_count == 0u && late.nan_inf_count == 0u);
        assert(early.rms_l > 0.02f && early.peak_l < 4.0f);
        assert(late.rms_l > 0.005f); // rich lingering 4D FDN tail

        // Trigger Freeze via AUX_1 tap action -> LED_2 lights up and tail sustains cleanly
        assert(rt.SendAction(PERENNIS_ACTION_AUX_1, PERENNIS_ACTION_TAP, 1.0f));
        const WavAudio silence = GenerateSine(48000u, 440.0f, 0.0f, 48000u);
        const WavAudio frozen  = RenderOffline(rt, silence, kBlockSize, 4u);
        const SignalMetrics fm = ComputeMetrics(frozen, 24000u, 48000u);
        assert(fm.nan_inf_count == 0u);
        assert(fm.rms_l > 0.004f);
        rt.ProcessBackground();
        assert(rt.StatusLedCount() >= 2u);
        assert(rt.StatusLed(1u) > 0.5f); // LED_2 solid on in Freeze

        // Trigger Infinite echo mode via FS1+FS2 combo
        assert(rt.SendAction(PERENNIS_ACTION_COMBO_1_2, PERENNIS_ACTION_PRESS, 1.0f));
        const WavAudio inf_out = RenderOffline(rt, GenerateGuitarChordBurst(24000u, 48000u, 0.20f), kBlockSize, 4u);
        const SignalMetrics im = ComputeMetrics(inf_out);
        assert(im.nan_inf_count == 0u && im.rms_l > 0.01f);

        assert(rt.Engine().Stats().nan_inf_clamps == 0u);
        std::printf("  Tesseract OK: Fast=%zu B SDRAM=%zu B early_rms=%.4f late_rms=%.4f freeze_rms=%.4f\n",
                    mem.fast_ram_used_bytes, mem.sdram_used_bytes, early.rms_l, late.rms_l, fm.rms_l);
    }

    // =========================================================================
    // 2. MobiusPhaser (CompletedFX Barber-Pole Mobius Phaser)
    // =========================================================================
    {
        const PerennisPluginDescriptor* desc = perennis_desktop_entry_mobius_phaser();
        assert(std::strcmp(desc->plugin_id, "completedfx.mobius_phaser") == 0);
        assert(rt.SwitchToDirectDescriptor(desc, &PumpSilence, &rt) == LoadError::Ok);

        const LoaderMemoryTelemetry mem = rt.Loader().MemoryTelemetry();
        assert(mem.fast_ram_used_bytes > 0u && mem.fast_ram_used_bytes < 64u * 1024u);
        assert(mem.sdram_used_bytes == 0u);

        assert(rt.SetParameterDirect(0u, 0.65f)); // Rate
        assert(rt.SetParameterDirect(1u, 0.70f)); // Span
        assert(rt.SetParameterDirect(3u, 0.75f)); // Feedback
        assert(rt.SetParameterDirect(4u, 0.75f)); // Mix
        assert(rt.SetParameterDirect(5u, 0.50f)); // Drive
        assert(rt.SetParameterDirect(6u, 1.0f));  // Mobius ON
        assert(rt.SetParameterDirect(7u, 1.0f));  // Cut Band ON
        assert(rt.SetParameterDirect(9u, 3.0f));  // 8 stages

        for (int b = 0; b < 30; ++b) {
            PumpSilence(&rt);
        }

        // Chirp + momentary Ramp action via AUX_1 press/release
        const WavAudio chirp = GenerateLogChirp(48000u, 100.0f, 6000.0f, 0.4f, 48000u);
        assert(rt.SendAction(PERENNIS_ACTION_AUX_1, PERENNIS_ACTION_PRESS, 1.0f));
        const WavAudio out1 = RenderOffline(rt, chirp, kBlockSize, 8u);
        assert(rt.SendAction(PERENNIS_ACTION_AUX_1, PERENNIS_ACTION_RELEASE, 0.0f));
        const WavAudio out2 = RenderOffline(rt, chirp, kBlockSize, 8u);

        const SignalMetrics m1 = ComputeMetrics(out1);
        const SignalMetrics m2 = ComputeMetrics(out2);
        assert(m1.nan_inf_count == 0u && m2.nan_inf_count == 0u);
        assert(m1.rms_l > 0.05f && m2.rms_l > 0.05f);

        // Verify output differs meaningfully from dry chirp (active notch phasing)
        double diff_sq = 0.0;
        for (size_t i = 4800u; i < chirp.NumFrames(); ++i) {
            const double d = static_cast<double>(out1.left[i]) - static_cast<double>(chirp.left[i]);
            diff_sq += d * d;
        }
        assert(std::sqrt(diff_sq / static_cast<double>(chirp.NumFrames() - 4800u)) > 0.05);
        assert(rt.Engine().Stats().nan_inf_clamps == 0u);
        std::printf("  MobiusPhaser OK: Fast=%zu B rms1=%.4f rms2=%.4f\n",
                    mem.fast_ram_used_bytes, m1.rms_l, m2.rms_l);
    }

    // =========================================================================
    // 3. Sierpinski (CompletedFX Fractal Delay + Wavefolder)
    // =========================================================================
    {
        const PerennisPluginDescriptor* desc = perennis_desktop_entry_sierpinski();
        assert(std::strcmp(desc->plugin_id, "completedfx.sierpinski") == 0);
        assert(rt.SwitchToDirectDescriptor(desc, &PumpSilence, &rt) == LoadError::Ok);

        const LoaderMemoryTelemetry mem = rt.Loader().MemoryTelemetry();
        assert(mem.fast_ram_used_bytes > 0u && mem.fast_ram_used_bytes < 64u * 1024u);
        assert(mem.sdram_used_bytes >= 576000u && mem.sdram_used_bytes < 700000u);

        assert(rt.SetParameterDirect(0u, 0.25f)); // Time (~270 ms)
        assert(rt.SetParameterDirect(1u, 0.55f)); // Feedback
        assert(rt.SetParameterDirect(2u, 0.85f)); // Mix
        assert(rt.SetParameterDirect(3u, 0.65f)); // Depth
        assert(rt.SetParameterDirect(4u, 0.60f)); // Macro (wavefolder + L-system)
        assert(rt.SetParameterDirect(5u, 0.55f)); // Level
        assert(rt.SetParameterDirect(8u, 1.0f));  // Deep ON
        assert(rt.SetParameterDirect(9u, 1.0f));  // Fractal ON

        for (int b = 0; b < 30; ++b) {
            PumpSilence(&rt);
        }

        const WavAudio burst = GenerateGuitarChordBurst(96000u, 48000u, 0.20f);
        const WavAudio out   = RenderOffline(rt, burst, kBlockSize, 8u);
        const SignalMetrics early = ComputeMetrics(out, 0u, 12000u);
        const SignalMetrics echo  = ComputeMetrics(out, 14000u, 60000u);

        assert(early.nan_inf_count == 0u && echo.nan_inf_count == 0u);
        assert(echo.rms_l > 0.015f); // Clear fractal delay repeats after dry burst ends

        // Trigger Hold via AUX_1 tap and verify stable infinite/frozen fractal output
        assert(rt.SendAction(PERENNIS_ACTION_AUX_1, PERENNIS_ACTION_TAP, 1.0f));
        const WavAudio hold_out = RenderOffline(rt, GenerateSine(24000u, 440.0f, 0.0f, 48000u), kBlockSize, 8u);
        const SignalMetrics hm  = ComputeMetrics(hold_out);
        assert(hm.nan_inf_count == 0u);
        assert(rt.Engine().Stats().nan_inf_clamps == 0u);
        std::printf("  Sierpinski OK: Fast=%zu B SDRAM=%zu B echo_rms=%.4f\n",
                    mem.fast_ram_used_bytes, mem.sdram_used_bytes, echo.rms_l);
    }

    // =========================================================================
    // 4. Exhaustive Parameter-Sweep Stability Regression Across ALL 7 Plugins
    // =========================================================================
    {
        const PerennisPluginDescriptor* (*all_plugins[])(void) = {
            &perennis_desktop_entry_gain,
            &perennis_desktop_entry_filter,
            &perennis_desktop_entry_delay,
            &perennis_desktop_entry_reverb,
            &perennis_desktop_entry_tesseract,
            &perennis_desktop_entry_mobius_phaser,
            &perennis_desktop_entry_sierpinski,
        };

        const WavAudio test_in = GenerateLogChirp(9600u, 120.0f, 4000.0f, 0.35f, 48000u); // 200 ms

        for (auto fn : all_plugins) {
            const PerennisPluginDescriptor* d = fn();
            assert(rt.SwitchToDirectDescriptor(d, &PumpSilence, &rt) == LoadError::Ok);

            const uint32_t clamps_before = rt.Engine().Stats().nan_inf_clamps;

            // Sweep every parameter across min -> mid -> max -> default while processing audio
            for (uint32_t p = 0; p < d->param_count; ++p) {
                const auto& pd = d->params[p];
                const float vals[4] = {
                    pd.min_value,
                    0.5f * (pd.min_value + pd.max_value),
                    pd.max_value,
                    pd.default_value,
                };
                for (float v : vals) {
                    if (pd.type == PERENNIS_PARAM_BOOL || pd.type == PERENNIS_PARAM_ENUM) {
                        v = std::round(v);
                    }
                    assert(rt.SetParameterDirect(pd.id, v));
                    const WavAudio out = RenderOffline(rt, test_in, kBlockSize, 8u);
                    const SignalMetrics m = ComputeMetrics(out);
                    assert(m.nan_inf_count == 0u);
                    assert(m.peak_l <= 4.01f && m.peak_r <= 4.01f);
                }
            }

            assert(rt.Engine().Stats().nan_inf_clamps == clamps_before);
        }

        rt.UnloadCurrent(&PumpSilence, &rt);
        assert(rt.Loader().FastRamArena().Used() == 0u);
        assert(rt.Loader().SdramArena().Used() == 0u);
        std::printf("  Parameter sweep regression across all 7 plugins: OK\n");
    }

    std::printf("test_completedfx_dsp: PASS\n");
    return 0;
}
