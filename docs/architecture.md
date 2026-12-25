# Perennis Architecture

## 1. Goals & Core Separation of Concerns

Perennis separates an embedded guitar/audio effects pedal into two strictly
decoupled domains:

1. **Persistent Host Firmware (`firmware/` + `runtime/`)**:
   - Built on Electrosmith `libDaisy` targeting **Daisy Seed / Seed3** (STM32H750IB).
   - Owns all hardware permanently: clocks (480 MHz), MPU, L1 caches, SAI1 audio
     DMA, audio codecs (Seed Rev4/1.1/1.2/2 DFM/Seed3 auto-detected by `DaisySeed::Init`),
     64 MB FMC SDRAM, SDMMC1 + FatFS, USB CDC serial, ADC/GPIO controls, LEDs,
     and interrupts.
   - Manages SD effect indexing (up to 128 effects, category filtering, semver
     deduplication), integrity verification, native overlay loading, cache coherency,
     clickless effect transitions with quiesce timeout rollback, parameter pages,
     SD presets, persistent control mappings, runtime telemetry, and fault recovery.
2. **Independently Compiled Native DSP Plugins (`sdk/` + `plugins/`)**:
   - Pure C/C++ DSP code linked against `sdk/linker/perennis_plugin_stm32h750.ld`
     with **zero dependency on `libDaisy`, STM32 HAL, interrupts, heap `malloc`/`free`,
     or specific pedal layouts**.
   - Packaged as self-contained `.prx` files users copy into `/EFFECTS/` on an SD card.

---

## 2. Upstream Ecosystem Investigation

Five upstream Daisy repositories (all MIT-licensed) were analyzed at the source level:

| Repository | Key Technical Findings Applied to Perennis |
|---|---|
| `daisyaudio/libDaisy` (`d74d16d4`) | - Supports `DAISY_SEED_3` (PH6 low) using the same SAI1 audio path as Seed Rev4/1.2.<br>- `System::ConfigureMpu()` configures Region 0 (`0x30000000`, 32 KB) as Non-Cacheable DMA (`RAM_D2_DMA`), Region 1 (`0xC0000000`, 64 MB SDRAM) as Cacheable/Bufferable/Executable, and Region 2 (`0x38800000`, 4 KB Backup SRAM) as Non-Cacheable.<br>- `system_stm32h7xx.c` enables clocks for all D2 SRAM banks (`D2SRAM1EN \| D2SRAM2EN \| D2SRAM3EN`), making `0x30008000..0x30047FFF` (256 KB) available immediately.<br>- `sd_diskio.c` enables `ENABLE_SD_DMA_CACHE_MAINTENANCE=1` and SDMMC1 IDMA requires FatFS objects and DMA buffers in D1 AXI SRAM (not DTCMRAM), 32-byte aligned. |
| `daisyaudio/DaisyBootloader` | - Occupies internal 128 KB flash (`0x08000000`) and boots `BOOT_QSPI` apps from `0x90040000` (7936 KB) via `daisy::boot_info` in Backup SRAM.<br>- Host firmware (`libDaisy` + FatFS + SDMMC + USB CDC + full runtime + presets/mappings) links to **~260 KB** (3.20% of QSPI flash). |
| `bkshepherd/DaisySeedProjects` | - Informed declarative parameter metadata and verified PedalPCB Terrarium pin mappings (`D16..D21` knobs, `D10/D9/D8/D7` toggles, `D25/D26` footswitches, `D22/D23` LEDs), all avoiding SDMMC1 pins (`D1..D6`). |
| `GuitarML/FunBox` | - Stereo 6-knob / multi-toggle / MIDI TRS (`D30/D29`) pedal layout; informed semantic role-based `ControlMapper` and `HardwareProfileId::FunBox`. |
| `VeePedalDude/CompletedFX` | - Real-world Terrarium algorithmic effects (`Tesseract`, `MobiusPhaser`, `Sierpinski`) ported directly to Perennis via `VirtualTerrarium`, validating Fast RAM / SDRAM splitting, background geometry compilation, and dual-footswitch action routing. |

---

## 3. Verified STM32H750IB Memory Map

All memory constants are defined in a single header ([memory_map.h](file:///home/emaj/git/perennis/sdk/include/perennis/memory_map.h))
and enforced simultaneously by `firmware/linker/perennis_host_qspi.lds`,
`sdk/linker/perennis_plugin_stm32h750.ld`, `perennis-pkg`, and `tests/test_elf_and_prx_e2e.py`.

```
Address Range                Size     Region Name      Owner / Usage                              MPU / Cache
----------------------------------------------------------------------------------------------------------------------
0x00000000 .. 0x0000FFFF     64 KB    ITCMRAM          Reserved (future hot DSP kernels)          Default (TCM)
0x08000000 .. 0x0801FFFF    128 KB    FLASH            DaisyBootloader (when BOOT_QSPI)           Normal RX
0x20000000 .. 0x2001FFFF    128 KB    DTCMRAM          Host call stack (_estack=0x20020000)       Default (TCM, NO SDMMC DMA)
0x24000000 .. 0x2403FFFF    256 KB    HOST_SRAM        Host .data/.bss (~103 KB), FatFS, 32B SD   Normal WB/WA (SDMMC1 IDMA OK)
0x24040000 .. 0x2407FFFF    256 KB    PLUGIN_SLOT      Fixed-address native plugin overlay        Normal WB/WA, Exec (D-clean+I-inv)
0x30000000 .. 0x30007FFF     32 KB    RAM_D2_DMA       Host SAI1 audio DMA (.sram1_bss ~17.9 KB)  MPU Reg 0: Non-Cacheable
0x30008000 .. 0x30047FFF    256 KB    PLUGIN_FAST_RAM  Host-managed plugin fast internal arena    Normal WB/WA
0x38000000 .. 0x3800FFFF     64 KB    RAM_D3           Reserved for host telemetry / expansion    Normal WB/WA
0x38800000 .. 0x38800FFF      4 KB    BACKUP_SRAM      DaisyBootloader boot_info (12 B)           MPU Reg 2: Non-Cacheable
0x90040000 .. 0x907FFFFF   7936 KB    QSPIFLASH        Host firmware XIP (~260 KB used, 3.20%)    Normal RX (I-Cache)
0xC0000000 .. 0xC03FFFFF      4 MB    HOST_SDRAM       Host SDRAM reserve                         MPU Reg 1: Cacheable/Exec
0xC0400000 .. 0xC3FFFFFF     60 MB    PLUGIN_SDRAM     Plugin static .sdram_bss + SDRAM arena     MPU Reg 1: Cacheable/Exec
```

### Why Fixed-Address AXI SRAM Overlay + Host-Managed Arenas?

- **Executing plugin code from AXI SRAM (`0x24040000`, 256 KB)** avoids FMC bus
  contention with audio delay lines in SDRAM, executes at full internal bus speed
  with L1 I/D caches, avoids address `0x00000000` (NULL) pitfalls in ITCM, and
  eliminates dynamic linker complexity while providing generous code room (all 7
  current plugins — including `Tesseract` at `26.3 KB` and `MobiusPhaser` at `27.2 KB` —
  use `< 11%` of `PLUGIN_SLOT`).
- **Host-managed `LinearArena` pools** (`PLUGIN_FAST_RAM` 256 KB + `PLUGIN_SDRAM` 60 MB)
  are passed via `PerennisHostApi::alloc_fast` / `alloc_sdram`:
  - Zero heap fragmentation (`Reset()` reclaims 100% deterministically on unload).
  - Complex effects like `Tesseract` keep latency-critical history & grain buffers
    (192 KB) in internal `PLUGIN_FAST_RAM` while placing large FDN/echo lines (~655 KB)
    in `PLUGIN_SDRAM`.
  - Plugins compile and run identically in desktop tests and `perennis-render`.

---

## 4. Hardened Loading, DMA Safety & Cache Coherency Protocol

When switching to a `.prx` plugin on the main (non-RT) thread:

1. **Atomic Quiesce with Timeout Rollback**: Main thread calls `AudioEngine::RequestQuiesce()`
   (atomic CAS transition). The audio ISR ramps active wet gain smoothly to `0.0` over ~8 ms
   (`FadingOutForSwap` -> `QuiescedForSwap`) and outputs dry pass-through. If the audio
   callback stalls beyond `quiesce_max_polls`, `WaitUntilQuiesced()` calls `CancelQuiesce()`
   and returns `LoadError::QuiesceTimeout`, leaving the currently loaded plugin intact.
2. **Teardown & Header Scrub**: Host calls `deactivate()`, `destroy()`, runs `.fini_array`
   in reverse (after bounds checking), zeroes the old `PerennisImageHeader` at `0x24040000`
   with cache sync, and resets both arenas.
3. **SDMMC1 AXI-Safe I/O**: `DaisySdStorage::{ReadFile,WriteFile}` validates every buffer
   pointer; any buffer outside AXI SRAM (`0x24000000..0x2407FFFF`) or misaligned to 32 bytes
   is automatically bounced through an internal `alignas(32)` 512-byte AXI SRAM buffer.
   `EffectIndex::Scan`, `PresetStore`, and `ControlMappingStore` also use `alignas(32)`
   static buffers in `HOST_SRAM`.
4. **Header, Streamed Payload & Embedded Image Verification**: Validates magic, format,
   ABI major version, target arch, overlay/BSS/SDRAM bounds, safe `plugin_id` (no path
   traversal), `header_crc32`, streaming `payload_crc32`, embedded `PerennisImageHeader`
   match, and every `.init_array` / `.fini_array` function pointer.
5. **Cortex-M7 Cache Coherency** (`SyncInstructionCacheCM7` in [daisy_platform.cpp](file:///home/emaj/git/perennis/firmware/src/daisy_platform.cpp)):
   - Aligns base down and size up to 32-byte cache lines (`PERENNIS_CACHE_LINE_SIZE`).
   - Calls `SCB_CleanDCache_by_Addr()` -> `__DSB()` -> `SCB_InvalidateICache()` -> `__DSB()` -> `__ISB()`.
6. **Descriptor Hardening & Activation**: Invokes Thumb `entry_address()`, runs
   `ValidatePluginDescriptor(desc, &native_bounds)` verifying v1.0/v1.1 `struct_size`,
   duplicate parameter IDs, finite parameter ranges/defaults, valid enum labels, and
   in-overlay pointers for all descriptor/vtable fields, then calls `create()` +
   `activate()` + defaults, auto-loads any SD mapping override (`/MAPPINGS/<id>.map`),
   and calls `AudioEngine::AttachPlugin()` (`FadingIn` -> `Active`).

---

## 5. Real-Time Audio Safety, Controls, Presets & Telemetry

- **Audio Engine (`AudioEngine`)**:
  - Lock-free SPSC `ParamQueue` (128 entries) and `ActionQueue` (32 entries) with drop telemetry.
  - Supports plugins that own internal bypass (`PERENNIS_PLUGIN_FLAG_OWNS_BYPASS`) as well as host soft-bypass crossfade.
  - Output sanitizer clamps `NaN`/`Inf` to `0.0f` and peaks to `±4.0f`.
  - Microsecond telemetry tracks `last_callback_us`, `peak_callback_us`, EMA `avg_callback_us`,
    `cpu_load_avg_pct`, `cpu_load_peak_pct`, and `audio_overruns` (`callback_us > block_budget_us`).
- **SD Library (`EffectIndex`)**:
  - Indexes up to 128 effects with compact `EffectSummary` entries.
  - Resolves duplicate `plugin_id`s deterministically (highest semantic version wins; shadowed file quarantined as `DuplicatePluginId`).
  - Supports category filtering (`CountByCategory`, `AtCategory`) and stable `active_plugin_id_` reconciliation across `RescanEffects()`.
- **Controls, Pages, Actions & Persistence (`ControlMapper`, `FootswitchTracker`, `PresetStore`)**:
  - Explicit `PERENNIS_PARAM_PAGE(n)` hints plus automatic overflow pagination for hardware with fewer knobs than plugin parameters.
  - Latching and `PERENNIS_PARAM_FLAG_MOMENTARY` switch modes plus dual-footswitch press/release/tap/hold/FS1+FS2 combo detection without single-tap misfire.
  - Human-readable, IEEE 802.3 CRC32-protected SD persistence for presets (`/PRESETS/<plugin_id>/slot_XX.prs`, 16 slots) and per-effect custom knob/toggle overrides (`/MAPPINGS/<plugin_id>.map`).

---

## 6. Terrarium / DaisyDuino Compatibility Layer

`sdk/include/perennis/compat/terrarium_compat.hpp` provides a zero-`libDaisy`,
header-only `VirtualTerrarium` helper so existing PedalPCB Terrarium / DaisyDuino
sketches can be ported cleanly to Perennis plugins:

- Maps `KNOB_1..6`, `SWITCH_1..4`, `FOOTSWITCH_1..2`, and `LED_1..2` onto standard
  Perennis parameters, ABI v1.1 `OnAction()` events, and `GetStatusLeds()`.
- Provides `PI_F`, `TWOPI_F`, `fclamp`, `fonepole`, `DSY_SDRAM_BSS`, `COMPILER_FENCE`,
  and deterministic audio-block-driven `Micros()`/`Millis()` (so ported plugins run
  deterministically in both live hardware and offline desktop WAV tests).
- Proven across three non-trivial `VeePedalDude/CompletedFX` ports: `Tesseract`,
  `MobiusPhaser`, and `Sierpinski`.
