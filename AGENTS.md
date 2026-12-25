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

- `sdk/` — Public C11/C++17 plugin ABI (`abi.h`), `.prx` format (`format.h`),
  STM32H750 memory map (`memory_map.h`), C++ DSP helpers (`dsp_plugin.hpp`,
  `dsp_helpers.hpp`), and fixed-overlay plugin linker script (`perennis_plugin_stm32h750.ld`).
  **Invariant:** Zero dependency on `libDaisy`, STM32 HAL, or physical hardware.
- `runtime/` — Platform-independent host runtime (`crc32`, `container`,
  `memory_arenas`, `effect_index`, `control_mapper`, `plugin_loader`,
  `audio_engine`, `host_runtime`). Compiled identically into both the Daisy
  firmware and the desktop test suite.
  **Invariant:** No exceptions, no RTTI, no dynamic heap (`new`/`malloc`/`std::vector`).
- `firmware/` — Daisy Seed / Seed3 host firmware using `libDaisy`, FatFS/SDMMC1,
  Cortex-M7 cache maintenance, hardware profiles, and USB CDC diagnostic CLI.
- `plugins/` — Example DSP plugins (`gain`, `filter`, `delay`, `reverb`) and
  reusable CMake packaging rules (`plugins/cmake/PerennisPlugin.cmake`).
- `tools/perennis-pkg/` — Zero-dependency Python CLI (`pack`, `inspect`, `validate`, `index`).
- `tests/` — Desktop C++ unit/DSP/integration tests + Python ARM ELF/PRX E2E verifier.
- `docs/` — Architecture, plugin ABI, build/dev guide, and hardware validation procedure.

## Critical Hardware & Toolchain Invariants

1. **Single Source of Truth for Memory Map:**
   `sdk/include/perennis/memory_map.h`, `sdk/linker/perennis_plugin_stm32h750.ld`,
   `firmware/linker/perennis_host_qspi.lds`, `tools/perennis-pkg/perennis_pkg.py`,
   and `tests/test_elf_and_prx_e2e.py` MUST agree on all region addresses:
   - `HOST_SRAM`:       `0x24000000` (256 KB) — Host `.data`/`.bss`, FatFS, 32B-aligned SD staging
   - `PLUGIN_SLOT`:     `0x24040000` (256 KB) — Loaded native plugin overlay
   - `RAM_D2_DMA`:      `0x30000000` (32 KB)  — MPU Region 0 non-cacheable SAI audio DMA (host-only)
   - `PLUGIN_FAST_RAM`: `0x30008000` (256 KB) — Host-managed plugin Fast RAM arena
   - `HOST_SDRAM`:      `0xC0000000` (4 MB)   — Host SDRAM
   - `PLUGIN_SDRAM`:    `0xC0400000` (60 MB)  — Plugin `.sdram_bss` + dynamic SDRAM arena
2. **SDMMC1 DMA Placement:**
   STM32H750 SDMMC1 IDMA cannot access `DTCMRAM` (`0x20000000`). Keep `FatFSInterface`,
   `FIL`, and `g_sd_staging_buf` (`alignas(32)`) in `HOST_SRAM` (`0x24000000..0x2403FFFF`).
3. **Cortex-M7 Cache Coherency:**
   After copying plugin code into `PLUGIN_SLOT` and zeroing `.bss`, ALWAYS call
   `SyncInstructionCacheCM7()` (`SCB_CleanDCache_by_Addr` on 32B-aligned range ->
   `__DSB()` -> `SCB_InvalidateICache()` -> `__DSB()` -> `__ISB()`) BEFORE running
   `.init_array` or invoking `entry_fn_addr`.
4. **Plugin Isolation & Zero Heap:**
   - Plugins MUST NOT use `virtual` destructors on `DspPluginBase` (Itanium ABI emits
     a deleting destructor `D0` that drags in `operator delete` -> `free()`).
   - `perennis_image_header` MUST remain statically emitted (via `.perennis_header`
     linker relocations) rather than a C++ dynamic constructor in `.init_array`.
   - `perennis-pkg` rejects plugins with undefined symbols or forbidden host/heap
     symbols (`HAL_*`, `daisy::*`, `malloc`, `free`, `_sbrk`, `printf`, `__cxa_atexit`).
5. **Cross-ABI Struct Stability:**
   All structs in `sdk/include/perennis/abi.h` and `format.h` use fixed-width
   integer types (`uint32_t`, `int32_t`, `float`) — never bare `enum` fields — so
   `-fshort-enums` vs default enum sizing cannot break host/plugin compatibility.
6. **Real-Time Audio Safety:**
   Never perform SD I/O, logging, memory allocation, or blocking waits inside
   `AudioEngine::ProcessBlock()`. Plugin swaps MUST go through the quiesce protocol
   (`RequestQuiesce` -> fade-out -> `QuiescedForSwap` -> unload/load -> `AttachPlugin` -> fade-in).

## Build & Verification Commands

All builds and checks are reproducible via Nix Flakes:

```bash
# Run all desktop C++ tests, ARM plugin builds, libDaisy firmware build, and ARM E2E binary checks
nix flake check -L

# Build the complete release bundle (result/firmware/, result/sdcard/EFFECTS/, result/bin/perennis-pkg)
nix build

# Enter interactive development shell (arm-none-eabi-gcc, cmake, ninja, python3, dfu-util, openocd, LIBDAISY_DIR)
nix develop
```

Note: Nix flakes only package git-tracked files. Run `git add` on newly created
files before running `nix build` or `nix flake check`.
