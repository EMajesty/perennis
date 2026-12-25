#include <perennis/abi.h>
#include <perennis/runtime/host_runtime.hpp>
#include "../../tests/wav_io.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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

struct BuiltinPluginEntry {
    const char* name;
    const PerennisPluginDescriptor* (*entry_fn)(void);
};

const BuiltinPluginEntry kPlugins[] = {
    {"gain",          &perennis_desktop_entry_gain},
    {"filter",        &perennis_desktop_entry_filter},
    {"delay",         &perennis_desktop_entry_delay},
    {"reverb",        &perennis_desktop_entry_reverb},
    {"tesseract",     &perennis_desktop_entry_tesseract},
    {"mobius_phaser", &perennis_desktop_entry_mobius_phaser},
    {"sierpinski",    &perennis_desktop_entry_sierpinski},
};

struct ParamOverride {
    uint32_t id    = 0u;
    float    value = 0.0f;
};

struct ParamSweep {
    uint32_t id    = 0u;
    float    start = 0.0f;
    float    end   = 1.0f;
};

struct ScheduledAction {
    uint32_t action_id  = PERENNIS_ACTION_AUX_1;
    uint32_t event_type = PERENNIS_ACTION_TAP;
    float    at_sec     = 0.5f;
    bool     fired      = false;
};

uint32_t SteadyTimeUs(void* ctx) {
    auto* t0  = static_cast<std::chrono::steady_clock::time_point*>(ctx);
    auto  now = std::chrono::steady_clock::now();
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(now - *t0).count());
}

void PumpSilence(void* ctx) {
    auto* rt = static_cast<HostRuntime*>(ctx);
    float z[48]{}, ol[48]{}, orr[48]{};
    const float* in[2]  = {z, z};
    float*       out[2] = {ol, orr};
    rt->ProcessAudio(in, out, 2u, 48u);
}

void PrintUsage() {
    std::printf(
        "Usage: perennis-render [options]\n"
        "  --list                     List built-in desktop plugins & parameters\n"
        "  --plugin <name>            Plugin short name (gain, filter, delay, reverb, tesseract, mobius_phaser, sierpinski)\n"
        "  --input <path.wav>         Input WAV file (16-bit PCM or 32-bit float)\n"
        "  --signal <type>            Synthetic input: impulse | sine | chord | chirp (default: chord)\n"
        "  --seconds <sec>            Duration for synthetic input (default: 2.0)\n"
        "  --output <path.wav>        Output WAV file\n"
        "  --float32                  Write 32-bit IEEE float WAV (default: 16-bit PCM)\n"
        "  --param <id=value>         Set parameter before rendering (repeatable)\n"
        "  --sweep <id:start:end>     Linearly sweep parameter across render duration (repeatable)\n"
        "  --action <id:ev@sec>       Trigger action (id: aux1|aux2|bypass|combo, ev: tap|press|release|hold)\n");
}

bool ParseActionSpec(const char* spec, ScheduledAction& out) {
    const std::string s(spec);
    const size_t      colon = s.find(':');
    const size_t      at    = s.find('@');
    if (colon == std::string::npos || at == std::string::npos || at <= colon) {
        return false;
    }
    const std::string id_str = s.substr(0, colon);
    const std::string ev_str = s.substr(colon + 1u, at - colon - 1u);
    const std::string tm_str = s.substr(at + 1u);

    if (id_str == "bypass") out.action_id = PERENNIS_ACTION_BYPASS_FS;
    else if (id_str == "aux1") out.action_id = PERENNIS_ACTION_AUX_1;
    else if (id_str == "aux2") out.action_id = PERENNIS_ACTION_AUX_2;
    else if (id_str == "combo") out.action_id = PERENNIS_ACTION_COMBO_1_2;
    else out.action_id = static_cast<uint32_t>(std::strtoul(id_str.c_str(), nullptr, 10));

    if (ev_str == "press") out.event_type = PERENNIS_ACTION_PRESS;
    else if (ev_str == "release") out.event_type = PERENNIS_ACTION_RELEASE;
    else if (ev_str == "tap") out.event_type = PERENNIS_ACTION_TAP;
    else if (ev_str == "hold") out.event_type = PERENNIS_ACTION_HOLD;
    else return false;

    out.at_sec = std::strtof(tm_str.c_str(), nullptr);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    bool                       list_mode   = false;
    bool                       float32_out = false;
    std::string                plugin_name = "tesseract";
    std::string                input_path;
    std::string                output_path;
    std::string                signal_type = "chord";
    float                      seconds     = 2.0f;
    std::vector<ParamOverride> params;
    std::vector<ParamSweep>    sweeps;
    std::vector<ScheduledAction> actions;

    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            PrintUsage();
            return 0;
        } else if (arg == "--list") {
            list_mode = true;
        } else if (arg == "--float32") {
            float32_out = true;
        } else if (arg == "--plugin" && i + 1 < argc) {
            plugin_name = argv[++i];
        } else if (arg == "--input" && i + 1 < argc) {
            input_path = argv[++i];
        } else if (arg == "--output" && i + 1 < argc) {
            output_path = argv[++i];
        } else if (arg == "--signal" && i + 1 < argc) {
            signal_type = argv[++i];
        } else if (arg == "--seconds" && i + 1 < argc) {
            seconds = std::strtof(argv[++i], nullptr);
        } else if (arg == "--param" && i + 1 < argc) {
            const std::string kv(argv[++i]);
            const size_t      eq = kv.find('=');
            if (eq == std::string::npos) {
                std::fprintf(stderr, "Invalid --param '%s' (expected id=value)\n", kv.c_str());
                return 2;
            }
            ParamOverride p{};
            p.id    = static_cast<uint32_t>(std::strtoul(kv.substr(0, eq).c_str(), nullptr, 10));
            p.value = std::strtof(kv.substr(eq + 1u).c_str(), nullptr);
            params.push_back(p);
        } else if (arg == "--sweep" && i + 1 < argc) {
            const std::string sp(argv[++i]);
            const size_t      c1 = sp.find(':');
            const size_t      c2 = (c1 == std::string::npos) ? std::string::npos : sp.find(':', c1 + 1u);
            if (c1 == std::string::npos || c2 == std::string::npos) {
                std::fprintf(stderr, "Invalid --sweep '%s' (expected id:start:end)\n", sp.c_str());
                return 2;
            }
            ParamSweep sw{};
            sw.id    = static_cast<uint32_t>(std::strtoul(sp.substr(0, c1).c_str(), nullptr, 10));
            sw.start = std::strtof(sp.substr(c1 + 1u, c2 - c1 - 1u).c_str(), nullptr);
            sw.end   = std::strtof(sp.substr(c2 + 1u).c_str(), nullptr);
            sweeps.push_back(sw);
        } else if (arg == "--action" && i + 1 < argc) {
            ScheduledAction act{};
            if (!ParseActionSpec(argv[++i], act)) {
                std::fprintf(stderr, "Invalid --action spec\n");
                return 2;
            }
            actions.push_back(act);
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            PrintUsage();
            return 2;
        }
    }

    if (list_mode) {
        for (const auto& entry : kPlugins) {
            const PerennisPluginDescriptor* d = entry.entry_fn();
            std::printf("%-15s %-28s v%s (%u params, Fast=%u B, SDRAM=%u B)\n",
                        entry.name,
                        d->plugin_id,
                        d->version_str,
                        d->param_count,
                        d->min_fast_ram_bytes,
                        d->min_sdram_bytes);
            for (uint32_t i = 0; i < d->param_count; ++i) {
                const auto& p = d->params[i];
                std::printf("    [%2u] %-16s [%.3f .. %.3f] def=%.3f %s\n",
                            p.id, p.name, p.min_value, p.max_value, p.default_value, p.unit ? p.unit : "");
            }
        }
        return 0;
    }

    const PerennisPluginDescriptor* desc = nullptr;
    for (const auto& entry : kPlugins) {
        if (plugin_name == entry.name || plugin_name == entry.entry_fn()->plugin_id) {
            desc = entry.entry_fn();
            break;
        }
    }
    if (!desc) {
        std::fprintf(stderr, "Unknown plugin '%s'. Use --list to view available plugins.\n", plugin_name.c_str());
        return 2;
    }

    WavAudio input;
    if (!input_path.empty()) {
        if (!ReadWavFile(input_path, input)) {
            std::fprintf(stderr, "Failed to read WAV input: %s\n", input_path.c_str());
            return 1;
        }
    } else {
        const size_t frames = static_cast<size_t>(std::max(0.05f, seconds) * 48000.0f);
        if (signal_type == "impulse") {
            input = GenerateImpulse(frames, 48000u, 0.9f, 96u);
        } else if (signal_type == "sine") {
            input = GenerateSine(frames, 440.0f, 0.5f, 48000u);
        } else if (signal_type == "chirp") {
            input = GenerateLogChirp(frames, 80.0f, 8000.0f, 0.45f, 48000u);
        } else {
            input = GenerateGuitarChordBurst(frames, 48000u, 0.35f);
        }
    }

    std::vector<uint8_t> fast_ram(PERENNIS_PLUGIN_FAST_RAM_SIZE, 0u);
    std::vector<uint8_t> sdram(8u * 1024u * 1024u, 0u);
    auto                 t0 = std::chrono::steady_clock::now();

    HostRuntime::Config cfg{};
    cfg.sample_rate               = static_cast<float>(input.sample_rate);
    cfg.block_size                = 48u;
    cfg.num_channels              = 2u;
    cfg.hw_profile                = HardwareProfileId::Terrarium;
    cfg.loader_cfg.fast_ram_base  = fast_ram.data();
    cfg.loader_cfg.fast_ram_size  = fast_ram.size();
    cfg.loader_cfg.sdram_base     = sdram.data();
    cfg.loader_cfg.sdram_size     = sdram.size();
    cfg.loader_cfg.platform.user_ctx    = &t0;
    cfg.loader_cfg.platform.get_time_us = &SteadyTimeUs;

    HostRuntime rt;
    rt.Init(cfg, nullptr);

    ValidationError verr = ValidationError::Ok;
    const LoadError lerr = rt.SwitchToDirectDescriptor(desc, &PumpSilence, &rt, &verr);
    if (lerr != LoadError::Ok) {
        std::fprintf(stderr, "Failed to load plugin '%s': %s (val=%d)\n",
                     desc->plugin_id, LoadErrorToString(lerr), static_cast<int>(verr));
        return 1;
    }

    // Apply static parameter overrides and let fade-in settle
    for (const auto& p : params) {
        rt.SetParameterDirect(p.id, p.value);
    }
    for (int i = 0; i < 16; ++i) {
        PumpSilence(&rt);
        rt.ProcessBackground();
    }
    rt.ResetPeakTelemetry();

    // Render block-by-block with optional sweeps and scheduled actions
    WavAudio output;
    output.Resize(input.NumFrames(), input.sample_rate, 2u);

    constexpr uint32_t kBlk = 48u;
    float in_l[kBlk]{}, in_r[kBlk]{}, out_l[kBlk]{}, out_r[kBlk]{};
    const float* in_ptrs[2]  = {in_l, in_r};
    float*       out_ptrs[2] = {out_l, out_r};

    size_t   pos   = 0u;
    uint32_t block = 0u;
    while (pos < input.NumFrames()) {
        const float t_sec = static_cast<float>(pos) / static_cast<float>(input.sample_rate);
        const float frac  = (input.NumFrames() > 1u)
                                ? static_cast<float>(pos) / static_cast<float>(input.NumFrames() - 1u)
                                : 0.0f;

        for (const auto& sw : sweeps) {
            rt.SetParameterDirect(sw.id, sw.start + (sw.end - sw.start) * frac);
        }
        for (auto& act : actions) {
            if (!act.fired && t_sec >= act.at_sec) {
                rt.SendAction(act.action_id, act.event_type, 1.0f);
                act.fired = true;
            }
        }

        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(kBlk, input.NumFrames() - pos));
        for (uint32_t i = 0; i < n; ++i) {
            in_l[i] = input.left[pos + i];
            in_r[i] = input.right[pos + i];
        }
        rt.ProcessAudio(in_ptrs, out_ptrs, 2u, n);
        for (uint32_t i = 0; i < n; ++i) {
            output.left[pos + i]  = out_l[i];
            output.right[pos + i] = out_r[i];
        }
        if ((block % 8u) == 0u) {
            rt.ProcessBackground();
        }
        pos += n;
        ++block;
    }

    if (!output_path.empty()) {
        if (!WriteWavFile(output_path, output, float32_out)) {
            std::fprintf(stderr, "Failed to write WAV output: %s\n", output_path.c_str());
            return 1;
        }
    }

    const SignalMetrics         m   = ComputeMetrics(output);
    const AudioEngineStats      st  = rt.Engine().Stats();
    const LoaderMemoryTelemetry mem = rt.Loader().MemoryTelemetry();

    std::printf("Plugin:    %s (%s v%s)\n", desc->name, desc->plugin_id, desc->version_str);
    std::printf("Rendered:  %zu frames @ %u Hz (%.2f s)\n",
                output.NumFrames(), output.sample_rate,
                static_cast<double>(output.NumFrames()) / static_cast<double>(output.sample_rate));
    std::printf("Output:    RMS=(%.4f, %.4f) Peak=(%.4f, %.4f) DC=(%.5f, %.5f) NaN/Inf=%u\n",
                m.rms_l, m.rms_r, m.peak_l, m.peak_r, m.dc_offset_l, m.dc_offset_r, m.nan_inf_count);
    std::printf("Memory:    FastRAM=%zu/%zu B  SDRAM=%zu/%zu B  Load=%u us\n",
                mem.fast_ram_used_bytes, mem.fast_ram_capacity_bytes,
                mem.sdram_used_bytes, mem.sdram_capacity_bytes, mem.last_load_time_us);
    std::printf("Telemetry: blocks=%u avg=%u us (%.2f%%) peak=%u us (%.2f%%) overruns=%u clamps=%u/%u\n",
                st.blocks_processed, st.avg_callback_us, st.cpu_load_avg_pct,
                st.peak_callback_us, st.cpu_load_peak_pct, st.audio_overruns,
                st.nan_inf_clamps, st.peak_clamps);
    if (!output_path.empty()) {
        std::printf("Wrote WAV: %s (%s)\n", output_path.c_str(), float32_out ? "32-bit float" : "16-bit PCM");
    }

    rt.UnloadCurrent(&PumpSilence, &rt);
    return 0;
}
