#include "daisy_platform.hpp"
#include "daisy_storage.hpp"
#include "hardware_profiles.hpp"

#include <daisy_seed.h>
#include <perennis/memory_map.h>
#include <perennis/runtime/host_runtime.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace daisy;
using namespace perennis::runtime;
using namespace perennis::firmware;

extern "C" {
extern uint8_t _perennis_plugin_slot_start[];
extern uint8_t _perennis_plugin_slot_end[];
extern uint8_t _perennis_plugin_fast_ram_start[];
extern uint8_t _perennis_plugin_fast_ram_end[];
extern uint8_t _perennis_plugin_sdram_start[];
extern uint8_t _perennis_plugin_sdram_end[];
}

namespace {

constexpr uint32_t kAudioBlockSize = 48u;
constexpr uint32_t kNumChannels    = 2u;

// Placed in HOST_SRAM (.bss, 0x24000000..0x2403FFFF) so SDMMC1 IDMA can access FatFS & staging safely.
DaisySeed      g_hw;
DaisySdStorage g_storage;
HostRuntime    g_runtime;

alignas(32) uint8_t g_sd_staging_buf[4096];

Switch g_bypass_sw;
Switch g_next_sw;
Switch g_toggles[kMaxPhysicalToggles];
float  g_knob_filtered[kMaxPhysicalKnobs];
bool   g_adc_initialized = false;
BoardPinout g_pinout{};

// Simple USB CDC line buffer for interactive hardware test & diagnostics
char   g_cmd_buf[128];
size_t g_cmd_len = 0u;
volatile bool g_cmd_ready = false;

void UsbRxCallback(uint8_t* buf, uint32_t* len) {
    if (!buf || !len || g_cmd_ready) {
        return;
    }
    for (uint32_t i = 0; i < *len; ++i) {
        const char c = static_cast<char>(buf[i]);
        if (c == '\r' || c == '\n') {
            if (g_cmd_len > 0u) {
                g_cmd_buf[g_cmd_len] = '\0';
                g_cmd_ready          = true;
                break;
            }
        } else if (g_cmd_len + 1u < sizeof(g_cmd_buf)) {
            g_cmd_buf[g_cmd_len++] = c;
        }
    }
}

void AudioCallback(AudioHandle::InputBuffer in, AudioHandle::OutputBuffer out, size_t size) {
    g_runtime.ProcessAudio(in, out, kNumChannels, static_cast<uint32_t>(size));
}

void WaitOneMs(void* /*ctx*/) {
    System::Delay(1);
}

const char* BoardVersionName(DaisySeed::BoardVersion v) {
    switch (v) {
        case DaisySeed::BoardVersion::DAISY_SEED:       return "Daisy Seed (Rev4)";
        case DaisySeed::BoardVersion::DAISY_SEED_1_1:   return "Daisy Seed 1.1 (Rev5)";
        case DaisySeed::BoardVersion::DAISY_SEED_1_2:   return "Daisy Seed 1.2 (Rev7)";
        case DaisySeed::BoardVersion::DAISY_SEED_2_DFM: return "Daisy Seed2 DFM";
        case DaisySeed::BoardVersion::DAISY_SEED_3:     return "Daisy Seed3";
        default:                                        return "Unknown";
    }
}

void PrintEffectList() {
    const EffectIndex& idx = g_runtime.Index();
    DaisySeed::PrintLine("Effects indexed: %u valid, %u quarantined",
                         static_cast<unsigned>(idx.Count()),
                         static_cast<unsigned>(idx.QuarantinedCount()));
    for (size_t i = 0; i < idx.Count(); ++i) {
        const EffectIndexEntry* e = idx.At(i);
        const char* active_mark   = (static_cast<int32_t>(i) == g_runtime.ActiveIndex()) ? "*" : " ";
        DaisySeed::PrintLine("  %s[%u] %s (%s v%s) file=%s overlay=%u B sdram=%u B",
                             active_mark,
                             static_cast<unsigned>(i),
                             e->header.name,
                             e->header.plugin_id,
                             e->header.version_str,
                             e->filename,
                             static_cast<unsigned>(e->header.payload_size + e->header.bss_size),
                             static_cast<unsigned>(e->header.required_sdram));
    }
    for (size_t i = 0; i < idx.QuarantinedCount(); ++i) {
        const QuarantinedFile* q = idx.QuarantinedAt(i);
        DaisySeed::PrintLine("  [BAD] %s (%s)", q->filename, ValidationErrorToString(q->reason));
    }
}

void PrintParams() {
    const LoadedPlugin& cur = g_runtime.Loader().Current();
    if (!cur.loaded || !cur.descriptor) {
        DaisySeed::PrintLine("No plugin loaded.");
        return;
    }
    const PerennisPluginDescriptor* d = cur.descriptor;
    DaisySeed::PrintLine("Active: %s (%s v%s) params=%u",
                         d->name, d->plugin_id, d->version_str, static_cast<unsigned>(d->param_count));
    for (uint32_t i = 0; i < d->param_count; ++i) {
        const PerennisParamDesc& p = d->params[i];
        float val                  = g_runtime.Controls().CurrentValue(p.id);
        DaisySeed::PrintLine("  id=%u %-14s val=%.3f [%.2f..%.2f] %s",
                             static_cast<unsigned>(p.id),
                             p.name,
                             val,
                             p.min_value,
                             p.max_value,
                             p.unit ? p.unit : "");
    }
}

void PrintStatus() {
    const AudioEngineStats st = g_runtime.Engine().Stats();
    const LoadedPlugin& cur   = g_runtime.Loader().Current();
    DaisySeed::PrintLine("Board: %s | Profile: %s | SD: %s | Bypass: %s",
                         BoardVersionName(g_hw.CheckBoardVersion()),
                         g_runtime.Controls().Hardware().name,
                         g_storage.IsMounted() ? "mounted" : "unmounted",
                         g_runtime.Engine().IsBypassed() ? "ON" : "OFF");
    DaisySeed::PrintLine("Plugin: %s | Switches: %u | Blocks: %u | Clamps(NaN/Peak): %u/%u",
                         (cur.loaded && cur.descriptor) ? cur.descriptor->name : "<none>",
                         static_cast<unsigned>(st.switch_count),
                         static_cast<unsigned>(st.blocks_processed),
                         static_cast<unsigned>(st.nan_inf_clamps),
                         static_cast<unsigned>(st.peak_clamps));
    DaisySeed::PrintLine("Arenas: FastRAM %u/%u B | SDRAM %u/%u B",
                         static_cast<unsigned>(g_runtime.Loader().FastRamArena().Used()),
                         static_cast<unsigned>(g_runtime.Loader().FastRamArena().Capacity()),
                         static_cast<unsigned>(g_runtime.Loader().SdramArena().Used()),
                         static_cast<unsigned>(g_runtime.Loader().SdramArena().Capacity()));
}

void HandleSerialCommand(const char* cmd) {
    if (std::strcmp(cmd, "help") == 0) {
        DaisySeed::PrintLine("Commands: list | load <idx> | next | prev | unload | rescan | bypass | params | set <id> <val> | status | boot");
    } else if (std::strcmp(cmd, "list") == 0) {
        PrintEffectList();
    } else if (std::strcmp(cmd, "status") == 0) {
        PrintStatus();
    } else if (std::strcmp(cmd, "params") == 0) {
        PrintParams();
    } else if (std::strcmp(cmd, "next") == 0) {
        const LoadError err = g_runtime.SwitchNext(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("SwitchNext -> %s", err == LoadError::Ok ? "OK" : "FAILED");
        if (err == LoadError::Ok) {
            PrintParams();
        }
    } else if (std::strcmp(cmd, "prev") == 0) {
        const LoadError err = g_runtime.SwitchPrev(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("SwitchPrev -> %s", err == LoadError::Ok ? "OK" : "FAILED");
        if (err == LoadError::Ok) {
            PrintParams();
        }
    } else if (std::strcmp(cmd, "unload") == 0) {
        g_runtime.UnloadCurrent(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("Unloaded active plugin.");
    } else if (std::strcmp(cmd, "bypass") == 0) {
        g_runtime.OnBypassToggled();
        DaisySeed::PrintLine("Bypass: %s", g_runtime.Engine().IsBypassed() ? "ON" : "OFF");
    } else if (std::strcmp(cmd, "rescan") == 0) {
        if (!g_storage.IsMounted()) {
            g_storage.InitAndMount(true);
        }
        g_runtime.RescanEffects();
        PrintEffectList();
    } else if (std::strncmp(cmd, "load ", 5) == 0) {
        const size_t idx = static_cast<size_t>(std::strtoul(cmd + 5, nullptr, 10));
        ValidationError verr = ValidationError::Ok;
        const LoadError err  = g_runtime.SwitchToIndex(idx, &WaitOneMs, nullptr, &verr);
        if (err == LoadError::Ok) {
            DaisySeed::PrintLine("Loaded index %u OK", static_cast<unsigned>(idx));
            PrintParams();
        } else {
            DaisySeed::PrintLine("Load index %u FAILED (err=%u, validation=%s)",
                                 static_cast<unsigned>(idx),
                                 static_cast<unsigned>(err),
                                 ValidationErrorToString(verr));
        }
    } else if (std::strncmp(cmd, "set ", 4) == 0) {
        char* end_id = nullptr;
        const uint32_t pid = static_cast<uint32_t>(std::strtoul(cmd + 4, &end_id, 10));
        if (end_id && *end_id != '\0') {
            const float val = std::strtof(end_id, nullptr);
            if (g_runtime.SetParameterDirect(pid, val)) {
                DaisySeed::PrintLine("Set param %u = %.3f", static_cast<unsigned>(pid), val);
            } else {
                DaisySeed::PrintLine("Unknown param id %u", static_cast<unsigned>(pid));
            }
        }
    } else if (std::strcmp(cmd, "boot") == 0) {
        DaisySeed::PrintLine("Rebooting to Daisy Bootloader...");
        System::Delay(50);
        System::ResetToBootloader(System::BootloaderMode::DAISY_INFINITE_TIMEOUT);
    } else {
        DaisySeed::PrintLine("Unknown command '%s'. Type 'help'.", cmd);
    }
}

void InitHardwareControls() {
    g_pinout = GetBoardPinout();

    // Switches use internal pull-ups (active low) so unconnected bare Seed pins stay idle!
    g_bypass_sw.Init(g_pinout.bypass_switch_pin, 100.0f, Switch::TYPE_MOMENTARY, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);
    g_next_sw.Init(g_pinout.next_effect_switch_pin, 100.0f, Switch::TYPE_MOMENTARY, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);

    for (uint8_t i = 0; i < g_pinout.toggle_count; ++i) {
        g_toggles[i].Init(g_pinout.toggle_pins[i], 100.0f, Switch::TYPE_TOGGLE, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);
    }

#if defined(PERENNIS_ENABLE_ADC_CONTROLS)
    if (g_pinout.knob_count > 0u) {
        AdcChannelConfig adc_cfg[kMaxPhysicalKnobs]{};
        for (uint8_t i = 0; i < g_pinout.knob_count; ++i) {
            adc_cfg[i].InitSingle(g_pinout.knob_pins[i]);
            g_knob_filtered[i] = 0.0f;
        }
        g_hw.adc.Init(adc_cfg, g_pinout.knob_count);
        g_hw.adc.Start();
        g_adc_initialized = true;
    }
#endif
}

void PollHardwareControls() {
    g_bypass_sw.Debounce();
    if (g_bypass_sw.RisingEdge()) {
        g_runtime.OnBypassToggled();
    }

    g_next_sw.Debounce();
    if (g_next_sw.RisingEdge() && g_runtime.Index().Count() > 0u) {
        g_runtime.SwitchNext(&WaitOneMs, nullptr);
    }

    for (uint8_t i = 0; i < g_pinout.toggle_count; ++i) {
        g_toggles[i].Debounce();
        g_runtime.OnToggleChanged(i, g_toggles[i].Pressed() ? 1u : 0u);
    }

    if (g_adc_initialized) {
        for (uint8_t i = 0; i < g_pinout.knob_count; ++i) {
            const float raw    = g_hw.adc.GetFloat(i);
            g_knob_filtered[i] += 0.15f * (raw - g_knob_filtered[i]);
            g_runtime.OnKnobChanged(i, g_knob_filtered[i]);
        }
    }
}

} // namespace

int main() {
    // 1. Initialize Daisy Seed / Seed3 @ 480 MHz (clocks, MPU, L1 caches, QSPI, 64 MB SDRAM, codec)
    g_hw.Init(true);
    g_hw.SetAudioBlockSize(kAudioBlockSize);
    g_hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);

    // 2. Non-blocking USB CDC serial logging & command receiver
    DaisySeed::StartLog(false);
    g_hw.usb_handle.SetReceiveCallback(&UsbRxCallback, UsbHandle::FS_INTERNAL);

    // 3. Configure HostRuntime using exact linker-reserved memory regions
    HostRuntime::Config rcfg{};
    rcfg.sample_rate               = g_hw.AudioSampleRate();
    rcfg.block_size                = kAudioBlockSize;
    rcfg.num_channels              = kNumChannels;
    rcfg.hw_profile                = GetBoardPinout().profile_id;
    rcfg.effects_dir               = "/EFFECTS";
    rcfg.loader_cfg.overlay_base   = _perennis_plugin_slot_start;
    rcfg.loader_cfg.overlay_size   = static_cast<uint32_t>(_perennis_plugin_slot_end - _perennis_plugin_slot_start);
    rcfg.loader_cfg.fast_ram_base  = _perennis_plugin_fast_ram_start;
    rcfg.loader_cfg.fast_ram_size  = static_cast<size_t>(_perennis_plugin_fast_ram_end - _perennis_plugin_fast_ram_start);
    rcfg.loader_cfg.sdram_base     = _perennis_plugin_sdram_start;
    rcfg.loader_cfg.sdram_size     = static_cast<size_t>(_perennis_plugin_sdram_end - _perennis_plugin_sdram_start);
    rcfg.loader_cfg.io_staging_buf = g_sd_staging_buf;
    rcfg.loader_cfg.io_staging_len = sizeof(g_sd_staging_buf);
    rcfg.loader_cfg.platform       = MakeDaisyPlatformHooks();

    g_runtime.Init(rcfg, &g_storage);
    InitHardwareControls();

    // 4. Start deterministic real-time audio immediately (dry bypass until a plugin is loaded)
    g_hw.StartAudio(AudioCallback);

    // 5. Mount SD card and index /EFFECTS/*.prx (try 4-bit SDMMC first, fall back to 1-bit)
    bool sd_ok = g_storage.InitAndMount(true);
    if (!sd_ok) {
        sd_ok = g_storage.InitAndMount(false);
    }

    if (sd_ok) {
        g_runtime.RescanEffects();
        if (g_runtime.Index().Count() > 0u) {
            g_runtime.SwitchToIndex(0u, &WaitOneMs, nullptr);
        }
    }

    uint32_t last_ctrl_ms = System::GetNow();
    uint32_t last_led_ms  = last_ctrl_ms;
    bool     led_state    = false;

    // 6. Main non-RT supervision loop
    for (;;) {
        const uint32_t now = System::GetNow();

        if (g_cmd_ready) {
            char local_cmd[sizeof(g_cmd_buf)]{};
            std::strncpy(local_cmd, g_cmd_buf, sizeof(local_cmd) - 1u);
            g_cmd_len   = 0u;
            g_cmd_ready = false;
            HandleSerialCommand(local_cmd);
        }

        if ((now - last_ctrl_ms) >= 5u) {
            last_ctrl_ms = now;
            PollHardwareControls();
            g_runtime.ProcessBackground();
        }

        // Heartbeat / status LED: solid when plugin active, slow blink when bypassed/empty
        const uint32_t blink_ms = g_runtime.Loader().IsLoaded()
                                      ? (g_runtime.Engine().IsBypassed() ? 500u : 100u)
                                      : 1000u;
        if ((now - last_led_ms) >= blink_ms) {
            last_led_ms = now;
            if (g_runtime.Loader().IsLoaded() && !g_runtime.Engine().IsBypassed()) {
                g_hw.SetLed(true);
            } else {
                led_state = !led_state;
                g_hw.SetLed(led_state);
            }
        }
    }
}
