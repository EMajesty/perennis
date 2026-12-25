# AGENTS.md — Perennis Contributor & AI Agent Guide

This file documents the architectural invariants, directory structure, build/test
commands, and pitfalls for contributors and AI agents working on **Perennis**.

## Project Overview

Perennis is an open, extensible embedded audio effects platform for the
**Electrosmith Daisy Seed / Seed3** (STM32H750IB Cortex-M7 @ 480 MHz, 64 MB SDRAM).
A persistent `libDaisy` host firmware loads independently compiled native ARM
Cortex-M7 DSP plugins (`.prx` containers) from an SD card (`/EFFECTS/*.prx`) at
runtime into a fixed-address AXI SRAM overlay without rebooting or reflashing.

## Repository Structure

- `sdk/` — Public C11/C++17 plugin ABI v1.1 (`abi.h`), `.prx` format (`format.h`),
  STM32H750 memory map (`memory_map.h`), C++ DSP helpers (`dsp_plugin.hpp`,
  `dsp_helpers.hpp`), Terrarium/DaisyDuino compatibility layer
  (`compat/terrarium_compat.hpp`), and fixed-overlay plugin linker script
  (`perennis_plugin_stm32h750.ld`).
  **Invariant:** Zero dependency on `libDaisy`, STM32 HAL, or physical hardware.
- `runtime/` — Platform-independent host runtime (`crc32`, `container`,
  `memory_arenas`, `effect_index`, `control_mapper`, `preset_store`,
  `plugin_loader`, `audio_engine`, `host_runtime`). Compiled identically into
  both the Daisy firmware and the desktop test suite.
  **Invariant:** No exceptions, no RTTI, no dynamic heap (`new`/`malloc`/`std::vector`).
- `firmware/` — Daisy Seed / Seed3 host firmware using `libDaisy`, FatFS/SDMMC1
  (with AXI SRAM DMA bounce protection), Cortex-M7 cache maintenance, hardware
  profiles, dual status LEDs, and USB CDC diagnostic CLI.
- `plugins/` — 7 native DSP plugins (`gain`, `filter`, `delay`, `reverb`, plus
  MIT-licensed `CompletedFX` ports `tesseract`, `mobius_phaser`, `sierpinski`)
  and reusable CMake packaging rules (`plugins/cmake/PerennisPlugin.cmake`).
- `tools/perennis-pkg/` — Zero-dependency Python CLI (`pack`, `inspect`, `validate`, `index`).
- `tools/perennis-render/` — Offline desktop WAV/impulse/sweep renderer (`perennis-render`).
- `tests/` — 9 desktop C++ unit/DSP/WAV/fault-injection tests (`wav_io.hpp`, `test_*.cpp`)
  + Python ARM ELF/PRX E2E verifier (`test_elf_and_prx_e2e.py`).
- `docs/` — Architecture, plugin ABI v1.1, build/dev guide, and hardware validation procedure.

## Critical Hardware & Toolchain Invariants

1. **Single Source of Truth for Memory Map:**
   `sdk/include/perennis/memory_map.h`, `sdk/linker/perennis_plugin_stm32h750.ld`,
   `firmware/linker/perennis_host_qspi.lds`, `tools/perennis-pkg/perennis_pkg.py`,
   and `tests/test_elf_and_prx_e2e.py` MUST agree on all region addresses:
   - `HOST_SRAM`:       `0x24000000` (256 KB) — Host `.data`/`.bss`, FatFS, 32B-aligned SD staging & DMA bounce
   - `PLUGIN_SLOT`:     `0x24040000` (256 KB) — Loaded native plugin overlay
   - `RAM_D2_DMA`:      `0x30000000` (32 KB)  — MPU Region 0 non-cacheable SAI audio DMA (host-only)
   - `PLUGIN_FAST_RAM`: `0x30008000` (256 KB) — Host-managed plugin Fast RAM arena
   - `HOST_SDRAM`:      `0xC0000000` (4 MB)   — Host SDRAM
   - `PLUGIN_SDRAM`:    `0xC0400000` (60 MB)  — Plugin `.sdram_bss` + dynamic SDRAM arena
2. **SDMMC1 DMA Placement:**
   STM32H750 SDMMC1 IDMA cannot access `DTCMRAM` (`0x20000000`). Keep `FatFSInterface`,
   `FIL`, `g_sd_staging_buf`, `g_preset_io_buf`, `g_map_io_buf`, and `DaisySdStorage::dma_bounce_`
   (`alignas(32)`) in `HOST_SRAM` (`0x24000000..0x2403FFFF`). Never pass stack buffers directly
   to `f_read`/`f_write` without bouncing through AXI SRAM.
3. **Cortex-M7 Cache Coherency:**
   After copying plugin code into `PLUGIN_SLOT` and zeroing `.bss`, ALWAYS call
   `SyncInstructionCacheCM7()` (`SCB_CleanDCache_by_Addr` on 32B-aligned range ->
   `__DSB()` -> `SCB_InvalidateICache()` -> `__DSB()` -> `__ISB()`) BEFORE running
   `.init_array` or invoking `entry_fn_addr`, and after scrubbing the overlay header on unload.
4. **Plugin Isolation & Zero Heap:**
   - Plugins MUST NOT use `virtual` destructors on `DspPluginBase` (Itanium ABI emits
     a deleting destructor `D0` that drags in `operator delete` -> `free()`).
   - `perennis_image_header` MUST remain statically emitted (via `.perennis_header`
     linker relocations) rather than a C++ dynamic constructor in `.init_array`.
   - `perennis-pkg` rejects plugins with undefined symbols or forbidden host/heap
     symbols (`HAL_*`, `daisy::*`, `malloc`, `free`, `_sbrk`, `printf`, `__cxa_atexit`).
5. **Cross-ABI Struct Stability & v1.0 Backward Compatibility:**
   All structs in `sdk/include/perennis/abi.h` and `format.h` use fixed-width
   integer types (`uint32_t`, `int32_t`, `float`) — never bare `enum` fields — so
   `-fshort-enums` vs default enum sizing cannot break host/plugin compatibility.
   Any minor ABI extension (such as v1.1 `on_action`) MUST be appended at the end
   and guarded by `descriptor->struct_size`.
6. **Real-Time Audio Safety & Quiesce Protocol:**
   Never perform SD I/O, logging, memory allocation, or blocking waits inside
   `AudioEngine::ProcessBlock()`. Plugin swaps MUST go through the atomic quiesce
   protocol (`RequestQuiesce` -> fade-out -> `QuiescedForSwap` -> unload/load ->
   `AttachPlugin` -> fade-in), with bounded timeout (`quiesce_max_polls`) and
   `CancelQuiesce()` rollback on timeout.

## Build & Verification Commands

All builds and checks are reproducible via Nix Flakes:

```bash
# Run all 9 desktop C++ tests, 7 ARM plugin builds, libDaisy firmware build, and ARM E2E checks
nix flake check -L

# Build the complete release bundle (result/firmware/, result/sdcard/EFFECTS/, result/bin/{perennis-pkg,perennis-render})
nix build

# Enter interactive development shell (arm-none-eabi-gcc, cmake, ninja, python3, dfu-util, openocd, LIBDAISY_DIR)
nix develop
```

Note: Nix flakes only package git-tracked files. Run `git add` on newly created
files before running `nix build` or `nix flake check`.
