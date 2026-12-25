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
   - Manages effect indexing, integrity verification, native overlay loading,
     cache coherency, clickless effect transitions, control mapping, and fault recovery.
2. **Independently Compiled Native DSP Plugins (`sdk/` + `plugins/`)**:
   - Pure C/C++ DSP code linked against `sdk/linker/perennis_plugin_stm32h750.ld`
     with **zero dependency on `libDaisy`, STM32 HAL, interrupts, heap `malloc`/`free`,
     or specific pedal layouts**.
   - Packaged as self-contained `.prx` files users copy into `/EFFECTS/` on an SD card.

---

## 2. Upstream Ecosystem Investigation

Before designing Perennis, five upstream Daisy repositories (all MIT-licensed) were
cloned and analyzed directly at the source level:

| Repository | Key Technical Findings Applied to Perennis |
|---|---|
| `daisyaudio/libDaisy` (`d74d16d4`) | - Supports `DAISY_SEED_3` (PH6 low) using the same SAI1 audio path as Seed Rev4/1.2.<br>- `System::ConfigureMpu()` configures Region 0 (`0x30000000`, 32 KB) as Non-Cacheable DMA (`RAM_D2_DMA`), Region 1 (`0xC0000000`, 64 MB SDRAM) as Cacheable/Bufferable/Executable, and Region 2 (`0x38800000`, 4 KB Backup SRAM) as Non-Cacheable.<br>- `system_stm32h7xx.c` enables clocks for all D2 SRAM banks (`D2SRAM1EN \| D2SRAM2EN \| D2SRAM3EN`), making `0x30008000..0x30047FFF` (256 KB) available immediately.<br>- `sd_diskio.c` enables `ENABLE_SD_DMA_CACHE_MAINTENANCE=1` and SDMMC1 IDMA requires FatFS objects and read buffers to reside in D1 AXI SRAM (not DTCMRAM) and be 32-byte aligned to avoid cache-line tearing. |
| `daisyaudio/DaisyBootloader` | - Occupies internal 128 KB flash (`0x08000000`) and boots `BOOT_QSPI` apps from `0x90040000` (7936 KB) via `daisy::boot_info` in Backup SRAM.<br>- Empirically confirmed our host firmware (`libDaisy` + FatFS + SDMMC + USB CDC + runtime) links to **~223 KB**, validating `BOOT_QSPI` as the primary host deployment target (leaving all internal RAM & SDRAM free for host/plugin partitioning). |
| `bkshepherd/DaisySeedProjects` | - Demonstrates clean separation of hardware modules (`BaseHardwareModule`) from effects (`BaseEffectModule`) via declarative parameter metadata (types, curves, bin labels).<br>- Provided verified PedalPCB Terrarium pin mappings (`D16..D21` knobs, `D10/D9/D8/D7` toggles, `D25/D26` footswitches, `D22/D23` LEDs), all of which avoid SDMMC1 pins (`D1..D6`). |
| `GuitarML/FunBox` | - Stereo 6-knob / multi-toggle / MIDI TRS (`D30/D29`) pedal layout; informed our semantic role-based `ControlMapper` and `HardwareProfileId::FunBox`. |
| `VeePedalDude/CompletedFX` | - Real-world Terrarium algorithmic reverbs/delays (`CemeteryVerb`, etc.) proving the importance of large SDRAM delay pools (~1–10 MB), fast internal RAM for tight filter/state structures, and never disturbing D2 DMA audio buffers. |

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
0x24000000 .. 0x2403FFFF    256 KB    HOST_SRAM        Host .data/.bss (~68 KB), FatFS, 32B SD    Normal WB/WA (SDMMC1 IDMA OK)
0x24040000 .. 0x2407FFFF    256 KB    PLUGIN_SLOT      Fixed-address native plugin overlay        Normal WB/WA, Exec (D-clean+I-inv)
0x30000000 .. 0x30007FFF     32 KB    RAM_D2_DMA       Host SAI1 audio DMA (.sram1_bss ~18 KB)    MPU Reg 0: Non-Cacheable
0x30008000 .. 0x30047FFF    256 KB    PLUGIN_FAST_RAM  Host-managed plugin fast internal arena    Normal WB/WA
0x38000000 .. 0x3800FFFF     64 KB    RAM_D3           Reserved for host telemetry / expansion    Normal WB/WA
0x38800000 .. 0x38800FFF      4 KB    BACKUP_SRAM      DaisyBootloader boot_info (12 B)           MPU Reg 2: Non-Cacheable
0x90040000 .. 0x907FFFFF   7936 KB    QSPIFLASH        Host firmware XIP (~223 KB used, 2.75%)    Normal RX (I-Cache)
0xC0000000 .. 0xC03FFFFF      4 MB    HOST_SDRAM       Host SDRAM reserve                         MPU Reg 1: Cacheable/Exec
0xC0400000 .. 0xC3FFFFFF     60 MB    PLUGIN_SDRAM     Plugin static .sdram_bss + SDRAM arena     MPU Reg 1: Cacheable/Exec
```

### Why Fixed-Address AXI SRAM Overlay + Host-Managed Arenas?

- **Executing plugin code from AXI SRAM (`0x24040000`, 256 KB)** avoids FMC bus
  contention with audio delay lines in SDRAM, executes at full internal bus speed
  with L1 I/D caches, avoids address `0x00000000` (NULL) pitfalls in ITCM, and
  eliminates runtime ELF relocation complexity in v1 while providing 256 KB for
  code/constants (example plugins use only 3.8–8.4 KB, < 4% of the slot).
- **Host-managed `LinearArena` pools** (`PLUGIN_FAST_RAM` 256 KB + `PLUGIN_SDRAM` 60 MB)
  are passed via `PerennisHostApi::alloc_fast` / `alloc_sdram`:
  - Zero heap fragmentation (`Reset()` reclaims 100% deterministically on unload).
  - Plugins compile and run identically on desktop unit tests (backed by `std::vector`).
  - Lays the exact foundation needed for future simultaneous multi-instance effects.
  - Optional static `.sdram_bss` at `0xC0400000` is also supported (zeroed on load,
    with dynamic SDRAM arena offset past it) to simplify porting legacy `DSY_SDRAM_BSS` sketches.

---

## 4. Runtime Loading & Cache Coherency Protocol

When switching to a `.prx` plugin on the main (non-RT) thread:

1. **Clickless Quiesce**: Main thread calls `AudioEngine::RequestQuiesce()`. The
   audio ISR ramps active wet gain smoothly to `0.0` over ~8 ms (`FadingOutForSwap` ->
   `QuiescedForSwap`) and outputs clean dry pass-through without blocking.
2. **Teardown**: Host calls `deactivate()`, `destroy()`, executes `.fini_array` in
   reverse, zeroes the old `PerennisImageHeader` in `PLUGIN_SLOT`, and resets arenas.
3. **Header & Streamed Load**: Host reads the 256-byte `PerennisPrxHeader` via a
   `alignas(32)` 4 KB staging buffer in `HOST_SRAM`, validates magic/format/ABI/arch/bounds/header CRC32,
   then streams the payload into `0x24040000` while computing a streaming IEEE 802.3 CRC32.
4. **Integrity Cross-Check**: Verifies `payload_crc32` AND cross-checks the embedded
   64-byte `PerennisImageHeader` at `0x24040000` against the `.prx` header.
5. **Memory Zeroing**: Zeroes plugin `.bss` inside `PLUGIN_SLOT` and optional static `.sdram_bss`.
6. **Cortex-M7 Cache Coherency** (`SyncInstructionCacheCM7` in [daisy_platform.cpp](file:///home/emaj/git/perennis/firmware/src/daisy_platform.cpp)):
   - Cortex-M7 L1 I-Cache does **not** snoop D-Cache writes.
   - Aligns base down and size up to 32-byte cache lines (`PERENNIS_CACHE_LINE_SIZE`).
   - Calls `SCB_CleanDCache_by_Addr()` -> `__DSB()` -> `SCB_InvalidateICache()` -> `__DSB()` -> `__ISB()`.
7. **Activation**: Runs `.init_array` (if non-empty), invokes Thumb `entry_address()`
   to obtain `const PerennisPluginDescriptor*`, validates descriptor ABI & vtable,
   calls `create()` + `activate()` + default parameters, binds `ControlMapper` with
   soft-takeover enabled, and calls `AudioEngine::AttachPlugin()` (`FadingIn` -> `Active`).
8. **Fault Recovery**: Failure at any stage leaves the host cleanly detached in
   dry pass-through bypass with arenas reclaimed and diagnostic error codes recorded.

---

## 5. Real-Time Audio Safety & Control Abstraction

- **Real-Time Guarantees (`AudioEngine`)**:
  - `ProcessBlock()` performs zero heap allocation, zero SD I/O, zero locks.
  - Parameter updates cross from main loop to audio ISR via a lock-free SPSC ring
    buffer (`ParamQueue`) and are applied at block boundaries before `plugin->process()`.
  - Output sanitizer catches non-finite (`NaN`/`Inf`) samples (replacing with `0.0f`)
    and clamps runaway peaks (`±4.0f`), incrementing diagnostic counters.
- **Hardware-Independent Controls (`ControlMapper`)**:
  - Plugins declare typed parameters (`FLOAT`, `BOOL`, `ENUM`, `TRIGGER`), curves
    (`LINEAR`, `LOG`, `EXP`, `BIPOLAR`), and semantic roles (`MIX`, `TIME`, `FEEDBACK`,
    `TONE`, `DECAY`, `LEVEL`, `DRIVE`, `MODE`, `FREEZE`, etc.).
  - The host maps controls to whatever hardware profile is active (`GenericSeed`,
    `Terrarium`, `FunBox`, `Virtual`) using role preference first and sequential
    fallback second, with **soft-takeover (pickup mode)** to prevent sudden parameter
    jumps when switching effects.

---

## 6. Long-Term Evolution Path (Without Premature Complexity)

The current vertical slice deliberately stays focused and minimal while keeping
clean extension points for future milestones:

- **Terrarium Compatibility Layer**: `HardwareProfileId::Terrarium` and verified
  Terrarium pinouts already live in `firmware/src/hardware_profiles.hpp`. A future
  adapter can wrap `CompletedFX` / `DaisyDuino` sketches by mapping 6 knobs, 4 toggles,
  and 2 footswitches onto `PerennisParamDesc` parameters and routing `DSY_SDRAM_BSS`
  into `PLUGIN_SDRAM`.
- **Presets & MIDI Control**: `ControlMapper::SetParameterValueDirect(param_id, value)`
  already updates parameter state and engages knob pickup cleanly — MIDI CC/PC and
  SD-backed JSON/binary presets plug directly into this method.
- **On-Device Effects Browser**: `EffectIndex` already reads only 256 bytes per
  `.prx` file to provide name, category, author, version, and memory usage for
  fast OLED/encoder browsing.
- **Simultaneous Multi-Instance Effects**: Because plugins allocate per-instance
  state from host-managed arenas rather than globals, supporting multiple concurrent
  effects later only requires migrating from a single fixed overlay (`0x24040000`)
  to either multiple fixed slots or PIC/relocatable `.prx` v2 (`target_flags`).
