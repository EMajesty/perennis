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

Switch      g_fs1;
Switch      g_fs2;
Switch      g_toggles[kMaxPhysicalToggles];
GPIO        g_ext_led1;
GPIO        g_ext_led2;
float       g_knob_filtered[kMaxPhysicalKnobs];
bool        g_adc_initialized = false;
BoardPinout g_pinout{};

// Simple USB CDC line buffer for interactive hardware diagnostics & control
char          g_cmd_buf[128];
size_t        g_cmd_len   = 0u;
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

const char* CategoryName(uint32_t cat) {
    switch (cat) {
        case PERENNIS_CAT_UTILITY:      return "utility";
        case PERENNIS_CAT_DYNAMICS:     return "dynamics";
        case PERENNIS_CAT_FILTER:       return "filter";
        case PERENNIS_CAT_DISTORTION:   return "distortion";
        case PERENNIS_CAT_MODULATION:   return "modulation";
        case PERENNIS_CAT_DELAY:        return "delay";
        case PERENNIS_CAT_REVERB:       return "reverb";
        case PERENNIS_CAT_PITCH:        return "pitch";
        case PERENNIS_CAT_SYNTH:        return "synth";
        case PERENNIS_CAT_EXPERIMENTAL: return "experimental";
        default:                        return "unknown";
    }
}

void PrintEffectList(int32_t filter_category = -1) {
    const EffectIndex&     idx = g_runtime.Index();
    const EffectScanStats& sc  = idx.Stats();
    DaisySeed::PrintLine("Effects: %u valid, %u quarantined, %u duplicates (seen=%u)",
                         static_cast<unsigned>(sc.valid_count),
                         static_cast<unsigned>(sc.quarantined_count),
                         static_cast<unsigned>(sc.duplicate_count),
                         static_cast<unsigned>(sc.prx_files_seen));
    for (size_t i = 0; i < idx.Count(); ++i) {
        const EffectIndexEntry* e = idx.At(i);
        if (filter_category >= 0 && e->header.category != static_cast<uint32_t>(filter_category)) {
            continue;
        }
        const char* active_mark = (static_cast<int32_t>(i) == g_runtime.ActiveIndex()) ? "*" : " ";
        DaisySeed::PrintLine("  %s[%u] %-20s %-24s %-10s v%-6s ovl=%uB sdram=%uB",
                             active_mark,
                             static_cast<unsigned>(i),
                             e->header.name,
                             e->header.plugin_id,
                             CategoryName(e->header.category),
                             e->header.version_str,
                             static_cast<unsigned>(e->header.payload_size + e->header.bss_size),
                             static_cast<unsigned>(e->header.required_sdram));
    }
    if (filter_category < 0) {
        for (size_t i = 0; i < idx.QuarantinedCount(); ++i) {
            const QuarantinedFile* q = idx.QuarantinedAt(i);
            DaisySeed::PrintLine("  [BAD] %s (%s)", q->filename, ValidationErrorToString(q->reason));
        }
    }
}

void PrintParams() {
    const LoadedPlugin& cur = g_runtime.Loader().Current();
    if (!cur.loaded || !cur.descriptor) {
        DaisySeed::PrintLine("No plugin loaded.");
        return;
    }
    const PerennisPluginDescriptor* d = cur.descriptor;
    DaisySeed::PrintLine("Active: %s (%s v%s) params=%u page=%u/%u",
                         d->name, d->plugin_id, d->version_str,
                         static_cast<unsigned>(d->param_count),
                         static_cast<unsigned>(g_runtime.ActivePage() + 1u),
                         static_cast<unsigned>(g_runtime.PageCount()));
    for (uint32_t i = 0; i < d->param_count; ++i) {
        const PerennisParamDesc& p   = d->params[i];
        const float              val = g_runtime.Controls().CurrentValue(p.id);
        DaisySeed::PrintLine("  id=%2u %-14s val=%.3f [%.2f..%.2f] %s",
                             static_cast<unsigned>(p.id),
                             p.name,
                             val,
                             p.min_value,
                             p.max_value,
                             p.unit ? p.unit : "");
    }
}

void PrintStatus() {
    const AudioEngineStats      st  = g_runtime.Engine().Stats();
    const LoaderMemoryTelemetry mem = g_runtime.Loader().MemoryTelemetry();
    const LoadedPlugin&         cur = g_runtime.Loader().Current();
    DaisySeed::PrintLine("Board: %s | Profile: %s | SD: %s | Bypass: %s",
                         BoardVersionName(g_hw.CheckBoardVersion()),
                         g_runtime.Controls().Hardware().name,
                         g_storage.IsMounted() ? "mounted" : "unmounted",
                         g_runtime.Engine().IsBypassed() ? "ON" : "OFF");
    DaisySeed::PrintLine("Plugin: %s (%s) | Page: %u/%u | Switches: %u | Load: %u us",
                         (cur.loaded && cur.descriptor) ? cur.descriptor->name : "<none>",
                         g_runtime.ActivePluginId()[0] ? g_runtime.ActivePluginId() : "-",
                         static_cast<unsigned>(g_runtime.ActivePage() + 1u),
                         static_cast<unsigned>(g_runtime.PageCount()),
                         static_cast<unsigned>(st.switch_count),
                         static_cast<unsigned>(mem.last_load_time_us));
    DaisySeed::PrintLine("CPU: avg=%.1f%% (%u us) peak=%.1f%% (%u us) budget=%u us | Overruns=%u | Blocks=%u",
                         st.cpu_load_avg_pct,
                         static_cast<unsigned>(st.avg_callback_us),
                         st.cpu_load_peak_pct,
                         static_cast<unsigned>(st.peak_callback_us),
                         static_cast<unsigned>(st.block_budget_us),
                         static_cast<unsigned>(st.audio_overruns),
                         static_cast<unsigned>(st.blocks_processed));
    DaisySeed::PrintLine("Safety: Clamps(NaN/Peak)=%u/%u | Drops(Param/Act)=%u/%u | LEDs=[%.1f, %.1f]",
                         static_cast<unsigned>(st.nan_inf_clamps),
                         static_cast<unsigned>(st.peak_clamps),
                         static_cast<unsigned>(st.param_queue_drops),
                         static_cast<unsigned>(st.action_queue_drops),
                         g_runtime.StatusLed(0),
                         g_runtime.StatusLed(1));
    DaisySeed::PrintLine("Memory: Overlay=%u/%u B | FastRAM=%u/%u B | SDRAM=%u/%u B",
                         static_cast<unsigned>(mem.overlay_used_bytes),
                         static_cast<unsigned>(mem.overlay_capacity_bytes),
                         static_cast<unsigned>(mem.fast_ram_used_bytes),
                         static_cast<unsigned>(mem.fast_ram_capacity_bytes),
                         static_cast<unsigned>(mem.sdram_used_bytes),
                         static_cast<unsigned>(mem.sdram_capacity_bytes));
}

void HandleSerialCommand(const char* cmd) {
    if (std::strcmp(cmd, "help") == 0) {
        DaisySeed::PrintLine("Commands: list | cat <0..9> | load <idx|id> | next | prev | unload | rescan");
        DaisySeed::PrintLine("          bypass | params | set <id> <val> | page [n|next] | action <aux1|combo> <press|release|tap>");
        DaisySeed::PrintLine("          preset <list|save <slot> <name>|load <slot>|del <slot>> | map <knob <k> <id>|save|reset> | status | boot");
    } else if (std::strcmp(cmd, "list") == 0) {
        PrintEffectList(-1);
    } else if (std::strncmp(cmd, "cat ", 4) == 0) {
        const int32_t cat = static_cast<int32_t>(std::strtol(cmd + 4, nullptr, 10));
        PrintEffectList(cat);
    } else if (std::strcmp(cmd, "status") == 0 || std::strcmp(cmd, "telemetry") == 0) {
        PrintStatus();
    } else if (std::strcmp(cmd, "params") == 0) {
        PrintParams();
    } else if (std::strcmp(cmd, "next") == 0) {
        const LoadError err = g_runtime.SwitchNext(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("SwitchNext -> %s", LoadErrorToString(err));
        if (err == LoadError::Ok) PrintParams();
    } else if (std::strcmp(cmd, "prev") == 0) {
        const LoadError err = g_runtime.SwitchPrev(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("SwitchPrev -> %s", LoadErrorToString(err));
        if (err == LoadError::Ok) PrintParams();
    } else if (std::strcmp(cmd, "unload") == 0) {
        const LoadError err = g_runtime.UnloadCurrent(&WaitOneMs, nullptr);
        DaisySeed::PrintLine("Unload -> %s", LoadErrorToString(err));
    } else if (std::strcmp(cmd, "bypass") == 0) {
        g_runtime.OnBypassToggled();
        DaisySeed::PrintLine("Bypass: %s", g_runtime.Engine().IsBypassed() ? "ON" : "OFF");
    } else if (std::strcmp(cmd, "rescan") == 0) {
        if (!g_storage.IsMounted()) {
            g_storage.InitAndMount(true);
        }
        g_runtime.RescanEffects();
        PrintEffectList(-1);
    } else if (std::strncmp(cmd, "load ", 5) == 0) {
        const char*     arg  = cmd + 5;
        char*           endp = nullptr;
        const size_t    idx  = static_cast<size_t>(std::strtoul(arg, &endp, 10));
        ValidationError verr = ValidationError::Ok;
        LoadError       err  = LoadError::NotFound;
        if (endp && *endp == '\0') {
            err = g_runtime.SwitchToIndex(idx, &WaitOneMs, nullptr, &verr);
        } else {
            err = g_runtime.SwitchToId(arg, &WaitOneMs, nullptr, &verr);
        }
        if (err == LoadError::Ok) {
            DaisySeed::PrintLine("Loaded '%s' OK (%u us)",
                                 g_runtime.ActivePluginId(),
                                 static_cast<unsigned>(g_runtime.Loader().MemoryTelemetry().last_load_time_us));
            PrintParams();
        } else {
            DaisySeed::PrintLine("Load '%s' FAILED (%s, validation=%s)",
                                 arg, LoadErrorToString(err), ValidationErrorToString(verr));
        }
    } else if (std::strncmp(cmd, "set ", 4) == 0) {
        char*          end_id = nullptr;
        const uint32_t pid    = static_cast<uint32_t>(std::strtoul(cmd + 4, &end_id, 10));
        if (end_id && *end_id != '\0') {
            const float val = std::strtof(end_id, nullptr);
            if (g_runtime.SetParameterDirect(pid, val)) {
                DaisySeed::PrintLine("Set param %u = %.3f", static_cast<unsigned>(pid), val);
            } else {
                DaisySeed::PrintLine("Unknown param id %u", static_cast<unsigned>(pid));
            }
        }
    } else if (std::strncmp(cmd, "page", 4) == 0) {
        if (std::strcmp(cmd, "page next") == 0) {
            g_runtime.NextPage();
        } else if (std::strncmp(cmd, "page ", 5) == 0) {
            const uint8_t pg = static_cast<uint8_t>(std::strtoul(cmd + 5, nullptr, 10));
            g_runtime.SetPage(pg);
        }
        DaisySeed::PrintLine("Page %u/%u",
                             static_cast<unsigned>(g_runtime.ActivePage() + 1u),
                             static_cast<unsigned>(g_runtime.PageCount()));
    } else if (std::strncmp(cmd, "action ", 7) == 0) {
        uint32_t aid = PERENNIS_ACTION_AUX_1;
        uint32_t ev  = PERENNIS_ACTION_TAP;
        if (std::strstr(cmd + 7, "combo")) aid = PERENNIS_ACTION_COMBO_1_2;
        else if (std::strstr(cmd + 7, "bypass")) aid = PERENNIS_ACTION_BYPASS_FS;
        if (std::strstr(cmd + 7, "press")) ev = PERENNIS_ACTION_PRESS;
        else if (std::strstr(cmd + 7, "release")) ev = PERENNIS_ACTION_RELEASE;
        else if (std::strstr(cmd + 7, "hold")) ev = PERENNIS_ACTION_HOLD;
        g_runtime.SendAction(aid, ev, ev == PERENNIS_ACTION_RELEASE ? 0.0f : 1.0f);
        DaisySeed::PrintLine("Sent action=%u event=%u", static_cast<unsigned>(aid), static_cast<unsigned>(ev));
    } else if (std::strncmp(cmd, "preset ", 7) == 0) {
        const char* sub = cmd + 7;
        if (std::strcmp(sub, "list") == 0) {
            PresetSlotInfo slots[kMaxPresetSlots]{};
            const PresetStatus st = g_runtime.ListPresets(slots);
            DaisySeed::PrintLine("Presets (%s):", PresetStatusToString(st));
            for (uint32_t s = 0; s < kMaxPresetSlots; ++s) {
                if (slots[s].occupied) {
                    DaisySeed::PrintLine("  [%02u] %s", static_cast<unsigned>(s), slots[s].name);
                }
            }
        } else if (std::strncmp(sub, "save ", 5) == 0) {
            char*          endp = nullptr;
            const uint32_t slot = static_cast<uint32_t>(std::strtoul(sub + 5, &endp, 10));
            const char*    name = (endp && *endp == ' ') ? (endp + 1) : "UserPreset";
            DaisySeed::PrintLine("Save preset %u -> %s",
                                 static_cast<unsigned>(slot),
                                 PresetStatusToString(g_runtime.SavePreset(slot, name)));
        } else if (std::strncmp(sub, "load ", 5) == 0) {
            const uint32_t slot = static_cast<uint32_t>(std::strtoul(sub + 5, nullptr, 10));
            DaisySeed::PrintLine("Load preset %u -> %s",
                                 static_cast<unsigned>(slot),
                                 PresetStatusToString(g_runtime.LoadPreset(slot)));
        } else if (std::strncmp(sub, "del ", 4) == 0) {
            const uint32_t slot = static_cast<uint32_t>(std::strtoul(sub + 4, nullptr, 10));
            DaisySeed::PrintLine("Delete preset %u -> %s",
                                 static_cast<unsigned>(slot),
                                 PresetStatusToString(g_runtime.DeletePreset(slot)));
        }
    } else if (std::strncmp(cmd, "map ", 4) == 0) {
        const char* sub = cmd + 4;
        if (std::strcmp(sub, "save") == 0) {
            DaisySeed::PrintLine("Save mapping -> %u", static_cast<unsigned>(g_runtime.SaveControlMapping()));
        } else if (std::strcmp(sub, "reset") == 0) {
            DaisySeed::PrintLine("Reset mapping -> %u", static_cast<unsigned>(g_runtime.ResetControlMapping()));
        } else if (std::strncmp(sub, "knob ", 5) == 0) {
            unsigned k = 0u, pid = 0u;
            if (std::sscanf(sub + 5, "%u %u", &k, &pid) == 2) {
                DaisySeed::PrintLine("Remap knob %u -> param %u: %s",
                                     k, pid, g_runtime.RemapKnob(static_cast<uint8_t>(k), pid) ? "OK" : "FAIL");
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

    g_fs1.Init(g_pinout.footswitch_1_pin, 200.0f, Switch::TYPE_MOMENTARY, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);
    g_fs2.Init(g_pinout.footswitch_2_pin, 200.0f, Switch::TYPE_MOMENTARY, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);

    for (uint8_t i = 0; i < g_pinout.toggle_count; ++i) {
        g_toggles[i].Init(g_pinout.toggle_pins[i], 200.0f, Switch::TYPE_TOGGLE, Switch::POLARITY_INVERTED, GPIO::Pull::PULLUP);
    }

    g_ext_led1.Init(g_pinout.led_1_pin, GPIO::Mode::OUTPUT);
    g_ext_led1.Write(false);
    if (g_pinout.has_led_2) {
        g_ext_led2.Init(g_pinout.led_2_pin, GPIO::Mode::OUTPUT);
        g_ext_led2.Write(false);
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

void PollHardwareControls(uint32_t now_ms) {
    g_fs1.Debounce();
    g_fs2.Debounce();
    g_runtime.OnFootswitches(g_fs1.Pressed(), g_fs2.Pressed(), now_ms);

    for (uint8_t i = 0; i < g_pinout.toggle_count; ++i) {
        g_toggles[i].Debounce();
        g_runtime.OnToggleChanged(i, g_toggles[i].Pressed() ? 1u : 0u);
    }

    if (g_adc_initialized) {
        for (uint8_t i = 0; i < g_pinout.knob_count; ++i) {
            const float raw = g_hw.adc.GetFloat(i);
            g_knob_filtered[i] += 0.15f * (raw - g_knob_filtered[i]);
            g_runtime.OnKnobChanged(i, g_knob_filtered[i]);
        }
    }
}

} // namespace

int main() {
    g_hw.Init(true);
    g_hw.SetAudioBlockSize(kAudioBlockSize);
    g_hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);

    DaisySeed::StartLog(false);
    g_hw.usb_handle.SetReceiveCallback(&UsbRxCallback, UsbHandle::FS_INTERNAL);

    HostRuntime::Config rcfg{};
    rcfg.sample_rate               = g_hw.AudioSampleRate();
    rcfg.block_size                = kAudioBlockSize;
    rcfg.num_channels              = kNumChannels;
    rcfg.hw_profile                = GetBoardPinout().profile_id;
    rcfg.effects_dir               = "/EFFECTS";
    rcfg.presets_dir               = "/PRESETS";
    rcfg.mappings_dir              = "/MAPPINGS";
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

    g_hw.StartAudio(AudioCallback);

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

    for (;;) {
        const uint32_t now = System::GetNow();

        if (g_cmd_ready) {
            char local_cmd[sizeof(g_cmd_buf)]{};
            std::strncpy(local_cmd, g_cmd_buf, sizeof(local_cmd) - 1u);
            g_cmd_len   = 0u;
            g_cmd_ready = false;
            HandleSerialCommand(local_cmd);
        }

        // Run background DSP compiler (e.g. Tesseract 4ms frame updates) & control polling frequently
        g_runtime.ProcessBackground();

        if ((now - last_ctrl_ms) >= 4u) {
            last_ctrl_ms = now;
            PollHardwareControls(now);
        }

        // Update physical LEDs from plugin semantic status LEDs or host heartbeat
        if (g_runtime.Loader().IsLoaded()) {
            const bool l1 = (g_runtime.StatusLedCount() >= 1u)
                                ? (g_runtime.StatusLed(0) >= 0.5f)
                                : !g_runtime.Engine().IsBypassed();
            g_hw.SetLed(l1);
            g_ext_led1.Write(l1);
            if (g_pinout.has_led_2) {
                g_ext_led2.Write(g_runtime.StatusLedCount() >= 2u && g_runtime.StatusLed(1) >= 0.5f);
            }
        } else if ((now - last_led_ms) >= 1000u) {
            last_led_ms = now;
            led_state   = !led_state;
            g_hw.SetLed(led_state);
            g_ext_led1.Write(led_state);
            if (g_pinout.has_led_2) {
                g_ext_led2.Write(false);
            }
        }
    }
}
