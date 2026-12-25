# Perennis

An open, extensible embedded audio effects platform for the **Electrosmith Daisy Seed / Seed3** (STM32H750IB Cortex-M7 @ 480 MHz, 64 MB SDRAM).

Perennis runs a persistent `libDaisy` host firmware that discovers, validates, loads, unloads, and switches independently compiled native ARM Cortex-M7 DSP plugins (`.prx`) directly from an SD card at runtime — **without rebooting or reflashing**.

## Key Features (Initial Vertical Slice)

- **Persistent Daisy Seed / Seed3 Host Firmware (`firmware/`)**: Built on `libDaisy` (`BOOT_QSPI` via DaisyBootloader), retaining exclusive ownership of audio SAI/DMA, codecs (including Seed Rev4/1.1/1.2/2 DFM/Seed3 auto-detection), SDRAM, SDMMC/FatFS, interrupts, and physical controls.
- **Versioned C ABI & C++ DSP SDK (`sdk/`)**: Pure C11 ABI (`PerennisPluginDescriptor`, `PerennisHostApi`, `PerennisParamDesc`) with zero `libDaisy` or pedal-layout dependency, plus ergonomic C++17 `DspPluginBase` and DSP helpers.
- **Fixed-Address Native Overlay & SDRAM Management**: Dedicated 256 KB AXI SRAM executable overlay (`0x24040000`), 256 KB Fast RAM arena (`0x30008000`), and 60 MB SDRAM pool (`0xC0400000`), with strict linker isolation and Cortex-M7 D-Cache clean + I-Cache invalidate coherency barriers.
- **Self-Contained `.prx` Plugin Container**: Versioned 256-byte header + loadable image with dual IEEE 802.3 CRC32 checksums (fast 256-byte SD header indexing + full payload verification before execution).
- **Clickless Switching & Fault Recovery (`runtime/`)**: Lock-free fade-out -> quiesce -> swap -> fade-in state machine, NaN/Inf and runaway peak output sanitization, and clean quarantine/recovery from corrupted or incompatible `.prx` files.
- **Hardware-Independent Control Abstraction**: Semantic role-based binding, `LINEAR`/`LOG`/`EXP`/`BIPOLAR` curves, soft-takeover (pickup mode), and profiles for `GenericSeed`, `Terrarium`, and `FunBox`.
- **Packaging & Inspection CLI (`tools/perennis-pkg/`)**: `perennis-pkg` (`pack`, `inspect`, `validate`, `index`) enforces ABI, overlay bounds, Thumb entry points, CRC32 integrity, and zero host/heap symbol leakage.
- **4 Example Native DSP Plugins (`plugins/`)**:
  - `gain.prx` — Clean Gain / Soft Clip (`3.8 KB` overlay, Fast RAM only)
  - `filter.prx` — Cytomic ZDF Resonant SVF LP/BP/HP (`8.4 KB` overlay, Fast RAM only)
  - `delay.prx` — Stereo Ping-Pong SDRAM Delay up to 3.5 s (`7.4 KB` overlay, `1.54 MB` SDRAM, background tempo LED)
  - `reverb.prx` — 8-Line Hadamard FDN SDRAM Reverb with Freeze (`8.2 KB` overlay, `~480 KB` SDRAM)
- **Reproducible Nix Build & Automated Test Suite (`flake.nix`, `tests/`)**: One-command build and verification of desktop unit/DSP tests, ARM host firmware, ARM `.prx` plugins, and binary layout E2E checks.

## Quickstart (Nix)

```bash
# Build firmware, ARM plugins, perennis-pkg CLI, and SD card bundle into ./result
nix build

# Run all desktop C++ tests and ARM binary layout/ABI/CRC verification checks
nix flake check -L

# Inspect packaged plugins
./result/bin/perennis-pkg index --strict ./result/sdcard/EFFECTS
./result/bin/perennis-pkg inspect ./result/sdcard/EFFECTS/delay.prx
```

Release bundle layout in `./result`:
- `result/firmware/perennis_host.bin` — Flash to QSPI (`0x90040000`) via DaisyBootloader DFU
- `result/sdcard/EFFECTS/*.prx` — Copy `/EFFECTS` folder directly to a FAT32 SD card
- `result/bin/perennis-pkg` — Packaging, validation, and inspection CLI

## Verification Status

| Area | Status | Evidence |
|---|---|---|
| C/C++ Plugin ABI, `.prx` format & CRC32 validation | **Verified** | `test_container_and_crc`, `test_effect_index`, `perennis-pkg` |
| Deterministic Fast RAM & SDRAM arena management | **Verified** | `test_memory_arenas`, `test_plugins_dsp` |
| Control mapping, curves, soft-takeover, hardware profiles | **Verified** | `test_control_mapper` |
| Clickless switching, quiesce protocol, NaN/peak safety | **Verified** | `test_audio_engine` |
| DSP behavior of Gain, Filter, SDRAM Delay, SDRAM Reverb | **Verified** | `test_plugins_dsp` (desktop execution through identical `HostRuntime`) |
| ARM Cortex-M7 host firmware & plugin compilation/linking | **Verified** | `nix build`, `arm-e2e` (`readelf` sections, EABI FPv5-D16 hard-float, Thumb-2 entry, zero symbol leakage) |
| Physical Daisy Seed / Seed3 execution (SDMMC, SDRAM, I/D-cache, live audio) | **Requires Physical Hardware** | Follow [docs/hardware-validation.md](docs/hardware-validation.md) |

## Documentation

- [docs/architecture.md](docs/architecture.md) — System architecture, verified STM32H750 memory map, cache coherency, upstream analysis, and roadmap
- [docs/plugin-abi.md](docs/plugin-abi.md) — Versioned C ABI v1.0, `.prx` format spec, and plugin authoring guide
- [docs/build-and-dev.md](docs/build-and-dev.md) — Nix & standalone CMake builds, flashing, and plugin packaging
- [docs/hardware-validation.md](docs/hardware-validation.md) — Step-by-step physical Daisy Seed / Seed3 bring-up and test procedure
- [AGENTS.md](AGENTS.md) — Invariants and workflows for contributors and AI agents
- [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) — Upstream attributions and licenses
