# Physical Hardware Validation Procedure (Daisy Seed / Seed3)

This document clearly separates what has already been verified automatically on
desktop/toolchain from what **must be verified on physical Daisy Seed / Seed3 hardware**.

## 1. Already Verified (Automated, No Hardware Required)

- ARM Cortex-M7 host firmware (`perennis_host.elf`/`.bin`/`.hex`, 219 KB) compiles
  and links cleanly against pinned `libDaisy` (`d74d16d4`).
- Verified linker memory map (`readelf -S`):
  - `.text` @ `0x900402A0` (QSPI XIP, 2.75% of 7936 KB)
  - `.data` + `.bss` @ `0x24000000` (68 KB of 256 KB `HOST_SRAM`, zero overlap with `PLUGIN_SLOT`)
  - `.sram1_bss` @ `0x30000000` (17.9 KB of 32 KB non-cacheable `RAM_D2_DMA`)
  - Exact reserved plugin slots: `0x24040000` (256 KB), `0x30008000` (256 KB), `0xC0400000` (60 MB)
- All 4 native ARM Cortex-M7 plugins (`gain.prx`, `filter.prx`, `delay.prx`, `reverb.prx`)
  compile cleanly with matching `v7E-M`, `Thumb-2`, `FPv5/FP-D16`, `VFP registers` EABI
  attributes, valid Thumb entry points, zero forbidden/host/heap symbols, and valid CRC32.
- All 6 desktop C++ test suites pass (`container_and_crc`, `memory_arenas`,
  `control_mapper`, `audio_engine`, `effect_index`, `plugins_dsp`).

## 2. Requires Physical Daisy Seed / Seed3 Verification

The following runtime hardware interactions can ONLY be proved on real silicon:
- STM32H750 FMC 64 MB SDRAM timing & burst accesses under live SAI audio DMA
- SDMMC1 4-bit/1-bit card initialization & FatFS DMA reads from `HOST_SRAM`
- Cortex-M7 L1 I-Cache / D-Cache coherency across repeated native overlay swaps
- Live audio codec I/O (Seed Rev4/1.2/Seed3), clickless transitions, and CPU headroom
- Physical ADC knob/switch wiring & soft-takeover feel

---

## 3. Step-by-Step Bring-Up Checklist

### Prerequisites
- Electrosmith Daisy Seed (Rev4/1.1/1.2) or **Daisy Seed3** with 64 MB SDRAM
- MicroSD breakout wired to SDMMC1 (`D1=D3`, `D2=D2`, `D3=D1`, `D4=D0`, `D5=CMD`, `D6=CK`, 3.3V, GND)
- Stereo/mono audio input + output monitoring (oscilloscope or headphones/interface)
- USB cable connected to Daisy USB port; serial terminal (`picocom` / `screen` / `tio` @ 115200 baud)

### Test 1: Boot Without SD Card (Safe Fallback)
1. Flash `result/firmware/perennis_host.bin` to `0x90040000` (see `docs/build-and-dev.md`).
2. Boot **without** an SD card inserted.
3. **Expected**:
   - Onboard LED blinks slowly (1 Hz = no plugin loaded).
   - Audio passes cleanly dry input -> output with no glitches.
   - Connect USB serial and send `status`:
     - Reports detected board version (e.g. `Daisy Seed3`), `SD: unmounted`, `Plugin: <none>`, `Blocks: <incrementing>`.

### Test 2: SD Card Discovery & Native Overlay Load
1. Copy `result/sdcard/EFFECTS/*.prx` to `/EFFECTS/` on a FAT32 SD card and insert it.
2. Reset Daisy (or send `rescan` over USB serial).
3. Send `list` over USB serial.
4. **Expected**:
   - Reports `4 valid, 0 invalid` sorted alphabetically: `Clean Gain`, `Resonant SVF`, `SDRAM FDN Reverb`, `SDRAM Stereo Delay`.
   - First plugin (`Clean Gain`) auto-loads; onboard LED turns solid ON.
   - Send `params` and confirm all 4 parameters appear with ranges and defaults.

### Test 3: Live Audio & Parameter Control (`gain` + `filter`)
1. Feed a guitar signal or 440 Hz / 1 kHz sine wave into Audio In L/R.
2. While `Clean Gain` is active:
   - Send `set 0 6.0` -> output level doubles (+6 dB) cleanly without zipper noise.
   - Send `set 3 1` and `set 0 18.0` -> smooth symmetrical soft-clipping.
   - Send `bypass` -> clickless crossfade to dry signal and back.
3. Switch to `Resonant SVF` (`load 1` or `next`):
   - Sweep cutoff (`set 0 300`, `set 0 4000`) and switch mode (`set 4 0` LP, `set 4 1` BP, `set 4 2` HP).
   - Confirm clean filtering and zero clicks during plugin switch.

### Test 4: 64 MB SDRAM Allocation & Real-Time Performance (`delay` + `reverb`)
1. Switch to `SDRAM Stereo Delay` (`load 3`):
   - Send `status` -> confirm `SDRAM 1536000/... B` allocated cleanly.
   - Send `set 0 2500` (2.5-second delay — impossible in internal SRAM!) and `set 4 0.5`.
   - Feed an audio transient and verify crisp stereo ping-pong repeats 2.5 seconds later with zero audio dropouts or SDRAM corruption.
2. Switch to `SDRAM FDN Reverb` (`load 2`):
   - Send `status` -> confirm `SDRAM ~480000/... B` allocated cleanly.
   - Verify smooth stereo reverb tail; engage Freeze (`set 5 1`) and confirm clean sustained wash; disengage (`set 5 0`) and confirm smooth decay.

### Test 5: I-Cache / D-Cache Stress Test (Rapid Runtime Switching)
1. Rapidly alternate `next` 20+ times across `gain -> filter -> reverb -> delay -> gain` while continuous audio plays.
2. **Expected**:
   - Zero HardFaults, zero instruction-fetch crashes, zero audio clicks/pops, `Clamps(NaN/Peak): 0/0`, and SDRAM usage returns to `0 B` whenever `gain` or `filter` is loaded.

### Test 6: Invalid / Corrupted Plugin Recovery
1. Create two bad files on the SD card in `/EFFECTS/`:
   - `bad_header.prx`: copy `gain.prx` and flip byte `0x20`.
   - `bad_payload.prx`: copy `gain.prx` and flip the last byte.
2. Boot or run `rescan`, then run `list`:
   - **Expected**: `bad_header.prx` is quarantined during indexing (`header CRC32 mismatch`).
   - Attempt `load <idx_of_bad_payload>`:
     - **Expected**: Host prints `FAILED (validation=payload CRC32 mismatch)`, does NOT crash, and remains safely in clean dry bypass.
3. Run `load 0` immediately afterward -> **Expected**: `Clean Gain` loads and processes audio normally.

### Test 7: Hardware Controls (Optional Terrarium / Breadboard Profile)
1. Rebuild firmware with `-DPERENNIS_ENABLE_ADC_CONTROLS=ON` (and `-DPERENNIS_HW_PROFILE=terrarium` if on Terrarium).
2. Verify knob movement updates mapped parameters smoothly, soft-takeover holds until knob crosses stored default after switching effects, and footswitches toggle bypass / next effect without glitches.
