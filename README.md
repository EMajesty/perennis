# Perennis

An open, extensible embedded audio effects platform for the **Electrosmith Daisy Seed / Seed3** (STM32H750IB Cortex-M7 @ 480 MHz, 64 MB SDRAM).

Perennis runs a persistent `libDaisy` host firmware that discovers, validates, loads, unloads, and switches independently compiled native ARM Cortex-M7 DSP plugins (`.prx`) directly from an SD card at runtime — **without rebooting or reflashing**.

## Key Features

- **Persistent Daisy Seed / Seed3 Host Firmware (`firmware/`)**: Built on `libDaisy` (`BOOT_QSPI` via DaisyBootloader), retaining exclusive ownership of audio SAI/DMA, codecs (including Seed Rev4/1.1/1.2/2 DFM/Seed3 auto-detection), SDRAM, SDMMC/FatFS (with automatic 32-byte-aligned AXI SRAM DMA bounce protection), interrupts, physical controls, dual status LEDs, and a USB CDC diagnostic CLI.
- **Versioned C ABI v1.1 & C++ DSP SDK (`sdk/`)**: Backward-compatible C11 ABI (`PerennisPluginDescriptor`, `PerennisHostApi`, `PerennisParamDesc`, optional `on_action` vtable hook, parameter pages, momentary flags) with zero `libDaisy` or pedal-layout dependency, plus C++17 `DspPluginBase` and a reusable **Terrarium / DaisyDuino compatibility layer** (`perennis/compat/terrarium_compat.hpp`).
- **Hardened Fixed-Address Native Overlay & SDRAM Management**: Dedicated 256 KB AXI SRAM executable overlay (`0x24040000`), 256 KB Fast RAM arena (`0x30008000`), and 60 MB SDRAM pool (`0xC0400000`), with strict linker isolation, `.init_array`/`.fini_array` & descriptor pointer bounds validation, overlay header scrubbing, and Cortex-M7 D-Cache clean + I-Cache invalidate coherency barriers.
- **Self-Contained `.prx` Plugin Container & SD Library Management**: Versioned 256-byte header + loadable image with dual IEEE 802.3 CRC32 checksums, 128-effect index with stable `plugin_id` reconciliation across rescans, deterministic duplicate semantic-version resolution, category filtering, and quarantine reporting.
- **Clickless Switching, Quiesce Timeout & Runtime Telemetry (`runtime/`)**: Atomic quiesce handshaking with timeout rollback (`LoadError::QuiesceTimeout`), lock-free SPSC parameter & action queues with drop counters, NaN/Inf & peak clamping, and microsecond telemetry (avg/peak callback duration, CPU load %, audio overruns, memory usage, plugin load time).
- **Hardware-Independent Controls, Pages, Presets & Mappings**: Semantic role-based binding with multi-page pagination, soft-takeover pickup mode, momentary & latching switch modes, dual-footswitch tap/hold/combo tracking (`FootswitchTracker`), CRC32-protected SD presets (`/PRESETS/<plugin_id>/slot_XX.prs`), and persistent per-effect control mapping overrides (`/MAPPINGS/<plugin_id>.map`).
- **7 Independently Compiled ARM Cortex-M7 `.prx` Plugins (`plugins/`)**:
  - **Built-in Reference Effects**:
    - `gain.prx` (`perennis.gain`) — Clean Gain / Soft Clip (`3.8 KB` overlay)
    - `filter.prx` (`perennis.filter`) — Cytomic ZDF Resonant SVF LP/BP/HP (`8.4 KB` overlay)
    - `delay.prx` (`perennis.delay`) — Stereo Ping-Pong SDRAM Delay up to 3.5 s (`7.4 KB` overlay, `1.54 MB` SDRAM)
    - `reverb.prx` (`perennis.reverb`) — 8-Line Hadamard FDN SDRAM Reverb with Freeze (`8.3 KB` overlay, `512 KB` SDRAM)
  - **Ported from `VeePedalDude/CompletedFX` (MIT License) via `VirtualTerrarium`**:
    - `tesseract.prx` (`completedfx.tesseract`) — 4D Hypercube Reverb with 80 early reflections, 8 granular voices, 16-line Hadamard FDN, Freeze & Infinite echo (`26.3 KB` overlay, `~212 KB` Fast RAM, `704 KB` SDRAM)
    - `mobius_phaser.prx` (`completedfx.mobius_phaser`) — Barber-Pole Mobius Strip Phaser with Cut Band, stage selector, and momentary Ramp (`27.2 KB` overlay, Fast RAM only)
    - `sierpinski.prx` (`completedfx.sierpinski`) — L-System Fractal Delay with 2x oversampled wavefolder & Hold (`20.0 KB` overlay, `576 KB` SDRAM)
- **Developer Tooling & Offline WAV Simulator**:
  - `perennis-pkg` (`tools/perennis-pkg/`) — `pack`, `inspect`, `validate`, `index` enforcing ABI, overlay bounds, Thumb entry points, CRC32 integrity, and zero host/heap symbol leakage.
  - `perennis-render` (`tools/perennis-render/`) — Offline desktop WAV/impulse/chirp/chord renderer with parameter overrides, sweeps, scheduled footswitch actions, and full CPU/memory telemetry.

## Quickstart (Nix)

```bash
# Build firmware, all 7 ARM .prx plugins, perennis-pkg, and perennis-render into ./result
nix build

# Run all 9 desktop C++ test suites + ARM ELF/PRX/firmware binary verification checks
nix flake check -L

# Inspect packaged ARM plugins
./result/bin/perennis-pkg index --strict ./result/sdcard/EFFECTS
./result/bin/perennis-pkg inspect ./result/sdcard/EFFECTS/tesseract.prx

# Render Tesseract offline on desktop to a WAV file
./result/bin/perennis-render --plugin tesseract --signal chord --seconds 3.0 --output /tmp/tesseract.wav
```

Release bundle layout in `./result`:
- `result/firmware/perennis_host.bin` — Flash to QSPI (`0x90040000`) via DaisyBootloader DFU
- `result/sdcard/EFFECTS/*.prx` — Copy `/EFFECTS` folder directly to a FAT32 SD card
- `result/bin/perennis-pkg` — Packaging, validation, and inspection CLI
- `result/bin/perennis-render` — Offline desktop WAV renderer & telemetry harness

## Verification Status

| Area | Status | Evidence |
|---|---|---|
| C/C++ Plugin ABI v1.0 & v1.1, `.prx` format & CRC32 validation | **Verified** | `test_container_and_crc`, `test_hardening_and_faults`, `perennis-pkg` |
| Deterministic Fast RAM & SDRAM arena management & fault recovery | **Verified** | `test_memory_arenas`, `test_hardening_and_faults` (OOM, create/activate fail, 120x switch stress) |
| Quiesce timeout rollback, malformed descriptors, queue drops, telemetry | **Verified** | `test_hardening_and_faults`, `test_audio_engine` |
| SD index (128 cap, semver dedup, categories, rescan reconciliation), presets, mappings | **Verified** | `test_effect_index`, `test_hardening_and_faults` |
| Control mapping, pages, soft-takeover, momentary/latching, footswitch gestures | **Verified** | `test_control_mapper`, `test_hardening_and_faults` |
| DSP behavior of all 7 plugins (incl. Tesseract, MobiusPhaser, Sierpinski) & WAV I/O | **Verified** | `test_plugins_dsp`, `test_completedfx_dsp`, `test_wav_harness`, `perennis-render` |
| ARM Cortex-M7 host firmware & 7 `.prx` plugins compilation/linking/layout | **Verified** | `nix build`, `arm-e2e` (`readelf` sections, FPv5-D16 hard-float, Thumb-2 entry, zero symbol leakage) |
| Physical Daisy Seed / Seed3 execution (SDMMC DMA, SDRAM, I/D-cache, live audio, CPU headroom) | **Requires Physical Hardware** | Follow [docs/hardware-validation.md](docs/hardware-validation.md) |

## Documentation

- [docs/architecture.md](docs/architecture.md) — System architecture, verified STM32H750 memory map, cache coherency, Terrarium compatibility layer, and roadmap
- [docs/plugin-abi.md](docs/plugin-abi.md) — Versioned C ABI v1.1, `.prx` format spec, plugin authoring, and porting guide
- [docs/build-and-dev.md](docs/build-and-dev.md) — Nix & standalone CMake builds, flashing, `perennis-render`, and SD card layout
- [docs/hardware-validation.md](docs/hardware-validation.md) — Step-by-step physical Daisy Seed / Seed3 bring-up and test procedure
- [AGENTS.md](AGENTS.md) — Invariants and workflows for contributors and AI agents
- [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) — Upstream attributions and MIT licenses
