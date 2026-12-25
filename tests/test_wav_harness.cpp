#include <perennis/abi.h>
#include <perennis/runtime/host_runtime.hpp>
#include "wav_io.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace perennis::runtime;
using namespace perennis::test_harness;
namespace fs = std::filesystem;

extern "C" {
const PerennisPluginDescriptor* perennis_desktop_entry_filter(void);
const PerennisPluginDescriptor* perennis_desktop_entry_delay(void);
const PerennisPluginDescriptor* perennis_desktop_entry_tesseract(void);
}

namespace {

void PumpSilence(void* ctx) {
    auto* rt = static_cast<HostRuntime*>(ctx);
    float z[48]{}, ol[48]{}, orr[48]{};
    const float* in[2]  = {z, z};
    float*       out[2] = {ol, orr};
    rt->ProcessAudio(in, out, 2u, 48u);
}

} // namespace

int main() {
    const fs::path tmp = fs::temp_directory_path() / "perennis_test_wav_harness";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    // 1. Round-trip 16-bit PCM & 32-bit float WAV I/O
    {
        const WavAudio orig = GenerateSine(2400u, 1000.0f, 0.5f, 48000u);

        const std::string pcm_path = (tmp / "sine_pcm16.wav").string();
        const std::string f32_path = (tmp / "sine_f32.wav").string();
        assert(WriteWavFile(pcm_path, orig, false));
        assert(WriteWavFile(f32_path, orig, true));

        WavAudio read_pcm, read_f32;
        assert(ReadWavFile(pcm_path, read_pcm));
        assert(ReadWavFile(f32_path, read_f32));

        assert(read_pcm.sample_rate == 48000u && read_pcm.num_channels == 2u && read_pcm.NumFrames() == 2400u);
        assert(read_f32.sample_rate == 48000u && read_f32.num_channels == 2u && read_f32.NumFrames() == 2400u);

        for (size_t i = 0; i < orig.NumFrames(); ++i) {
            assert(std::fabs(read_pcm.left[i] - orig.left[i]) < 1e-3f);
            assert(std::fabs(read_f32.left[i] - orig.left[i]) < 1e-6f);
        }
    }

    // 2. Offline WAV -> Plugin -> WAV impulse-response & parameter-sweep test
    std::vector<uint8_t> fast_ram(PERENNIS_PLUGIN_FAST_RAM_SIZE, 0u);
    std::vector<uint8_t> sdram(8u * 1024u * 1024u, 0u);

    HostRuntime::Config cfg{};
    cfg.sample_rate              = 48000.0f;
    cfg.block_size               = 48u;
    cfg.num_channels             = 2u;
    cfg.loader_cfg.fast_ram_base = fast_ram.data();
    cfg.loader_cfg.fast_ram_size = fast_ram.size();
    cfg.loader_cfg.sdram_base    = sdram.data();
    cfg.loader_cfg.sdram_size    = sdram.size();

    HostRuntime rt;
    rt.Init(cfg, nullptr);

    // 2a. Write impulse WAV, read it back, render through Delay, write & verify output WAV
    {
        const std::string ir_in_path  = (tmp / "ir_in.wav").string();
        const std::string ir_out_path = (tmp / "delay_ir_out.wav").string();
        assert(WriteWavFile(ir_in_path, GenerateImpulse(24000u, 48000u, 0.9f, 96u), true));

        WavAudio ir_in;
        assert(ReadWavFile(ir_in_path, ir_in));

        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_delay(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.SetParameterDirect(0u, 80.0f));    // 80 ms = 3840 samples
        assert(rt.SetParameterDirect(1u, 0.55f));    // feedback
        assert(rt.SetParameterDirect(2u, 10000.0f)); // tone
        assert(rt.SetParameterDirect(3u, 0.0f));     // mod off
        assert(rt.SetParameterDirect(4u, 1.0f));     // 100% wet
        for (int i = 0; i < 120; ++i) PumpSilence(&rt);

        const WavAudio ir_out = RenderOffline(rt, ir_in, 48u, 8u);
        assert(WriteWavFile(ir_out_path, ir_out, false));

        WavAudio reread;
        assert(ReadWavFile(ir_out_path, reread));
        const SignalMetrics m = ComputeMetrics(reread, 2000u, 12000u);
        assert(m.nan_inf_count == 0u && m.peak_l > 0.25f);
    }

    // 2b. Offline chord WAV rendered through Tesseract -> verify rich decaying WAV output
    {
        const std::string chord_in_path = (tmp / "chord_in.wav").string();
        const std::string tess_out_path = (tmp / "tesseract_out.wav").string();
        assert(WriteWavFile(chord_in_path, GenerateGuitarChordBurst(48000u, 48000u, 0.25f), false));

        WavAudio chord_in;
        assert(ReadWavFile(chord_in_path, chord_in));

        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_tesseract(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.SetParameterDirect(0u, 0.80f)); // Mix
        assert(rt.SetParameterDirect(1u, 0.65f)); // Decay
        for (int i = 0; i < 24; ++i) {
            PumpSilence(&rt);
            rt.ProcessBackground();
        }

        const WavAudio tess_out = RenderOffline(rt, chord_in, 48u, 4u);
        assert(WriteWavFile(tess_out_path, tess_out, false));

        WavAudio reread;
        assert(ReadWavFile(tess_out_path, reread));
        const SignalMetrics tail = ComputeMetrics(reread, 24000u, 48000u);
        assert(tail.nan_inf_count == 0u && tail.rms_l > 0.01f);
    }

    // 2c. Filter parameter sweep check: low cutoff suppresses high-frequency sine more than high cutoff
    {
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_filter(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.SetParameterDirect(4u, 0.0f)); // LP
        const WavAudio hi_sine = GenerateSine(4800u, 5000.0f, 0.5f, 48000u);

        assert(rt.SetParameterDirect(0u, 400.0f));
        for (int i = 0; i < 30; ++i) PumpSilence(&rt);
        const SignalMetrics low_cut = ComputeMetrics(RenderOffline(rt, hi_sine), 960u);

        assert(rt.SetParameterDirect(0u, 12000.0f));
        for (int i = 0; i < 30; ++i) PumpSilence(&rt);
        const SignalMetrics hi_cut = ComputeMetrics(RenderOffline(rt, hi_sine), 960u);

        assert(hi_cut.rms_l > low_cut.rms_l * 5.0f);
    }

    fs::remove_all(tmp);
    std::printf("test_wav_harness: PASS\n");
    return 0;
}
