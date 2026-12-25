# Physical Hardware Validation Procedure (Daisy Seed / Seed3)

This document clearly separates what has already been verified automatically on
desktop/toolchain from what **must be verified on physical Daisy Seed / Seed3 hardware**.

## 1. Already Verified (Automated, No Hardware Required)

- ARM Cortex-M7 host firmware (`perennis_host.elf`/`.bin`/`.hex`, `~260 KB`) compiles
  and links cleanly against pinned `libDaisy` (`d74d16d4`).
- Verified linker memory map (`readelf -S`):
  - `.text` @ `0x900402A0` (QSPI XIP, 3.20% of 7936 KB)
  - `.data` + `.bss` @ `0x24000000` (`103.3 KB` of 256 KB `HOST_SRAM` — 39.4%, zero overlap with `PLUGIN_SLOT`)
  - `.sram1_bss` @ `0x30000000` (`17.9 KB` of 32 KB non-cacheable `RAM_D2_DMA`)
  - Exact reserved plugin slots: `0x24040000` (256 KB), `0x30008000` (256 KB), `0xC0400000` (60 MB)
- All **7** native ARM Cortex-M7 plugins (`gain.prx`, `filter.prx`, `delay.prx`, `reverb.prx`,
  `tesseract.prx`, `mobius_phaser.prx`, `sierpinski.prx`) compile cleanly with matching
  `v7E-M`, `Thumb-2`, `FPv5/FP-D16`, `VFP registers` EABI attributes, valid Thumb entry points,
  zero forbidden/host/heap symbols, valid arena budgets, and valid CRC32.
- All **9** desktop C++ test suites pass (`test_container_and_crc`, `test_memory_arenas`,
  `test_control_mapper`, `test_audio_engine`, `test_effect_index`, `test_plugins_dsp`,
  `test_completedfx_dsp`, `test_wav_harness`, `test_hardening_and_faults`).

## 2. Requires Physical Daisy Seed / Seed3 Verification

The following runtime hardware interactions can ONLY be proved on real silicon:
- STM32H750 FMC 64 MB SDRAM timing & burst accesses under live SAI audio DMA
- SDMMC1 4-bit/1-bit card initialization & FatFS DMA read/write via `HOST_SRAM` bounce buffer
- Cortex-M7 L1 I-Cache / D-Cache coherency across repeated native overlay swaps
- Real-time Cortex-M7 CPU headroom for heavy effects (`Tesseract` 80-tap ER + 8 grains + 16-line FDN, `MobiusPhaser`, `Sierpinski`) at 48 kHz / 48-sample blocks (`1000 us` budget)
- Live audio codec I/O (Seed Rev4/1.2/Seed3), clickless transitions, and dual LED PWM/GPIO behavior
- Physical ADC knob/switch/footswitch wiring, pickup feel, and SD preset/mapping persistence across power cycles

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

### Test 2: SD Card Discovery, Categories & Native Overlay Load
1. Copy `result/sdcard/EFFECTS/*.prx` (all 7 plugins) to `/EFFECTS/` on a FAT32 SD card and insert it.
2. Reset Daisy (or send `rescan` over USB serial).
3. Send `list` and `cat 6` (Reverb category).
4. **Expected**:
   - Reports `7 valid, 0 invalid` sorted alphabetically.
   - `cat 6` lists `SDRAM FDN Reverb` and `Tesseract Reverb`.
   - First plugin auto-loads; onboard LED turns solid ON.

### Test 3: Live Audio & Parameter Control (`gain` + `filter` + `delay` + `reverb`)
1. Feed guitar or 1 kHz sine into Audio In L/R.
2. Verify `load perennis.gain` (`set 0 6.0`, `set 3 1`, `bypass`), `load perennis.filter` (cutoff sweep & LP/BP/HP modes), `load perennis.delay` (2.5-second SDRAM ping-pong echo), and `load perennis.reverb` (decay + Freeze).
3. Verify `telemetry` reports `overruns=0` and `Clamps(NaN/Peak)=0/0`.

### Test 4: Ported CompletedFX Plugins & Cortex-M7 CPU Budget
1. **Tesseract** (`load completedfx.tesseract`):
   - Send `telemetry` -> confirm `FastRAM ~212 KB / 256 KB`, `SDRAM ~655 KB / 60 MB`, and check `avg_callback_us` / `peak_callback_us` vs `1000 us` block budget (`overruns == 0`).
   - Play audio and test `action aux1 tap` (Freeze — verify LED_2 lights and tail holds cleanly) and `action combo press` (Infinite echo).
2. **MobiusPhaser** (`load completedfx.mobius_phaser`):
   - Test stage selector (`set 9 0..4`), Cut Band (`set 7 1`), and momentary Ramp (`action aux1 press` / `action aux1 release`).
   - Confirm `overruns == 0`.
3. **Sierpinski** (`load completedfx.sierpinski`):
   - Confirm `SDRAM ~576 KB`, test fractal repeats + wavefolder (`set 4 0.7`), and Hold (`action aux1 tap`).
   - Confirm `overruns == 0`.

### Test 5: SD Presets, Persistent Mappings & Power-Cycle Persistence
1. While `completedfx.tesseract` is loaded, dial custom settings (`set 0 0.8`, `set 1 0.85`).
2. Save a preset: `preset save 0 LushHall` and verify `preset list` shows slot 0.
3. Remap knob 0 and save: `map knob 0 1` then `map save`.
4. Power-cycle Daisy completely (unplug/replug USB), reload `completedfx.tesseract`, run `preset load 0`, and check `params` and knob 0 binding.
5. **Expected**: Both preset values and custom knob mapping survive power cycling intact with valid CRC32 and zero SDMMC DMA errors.

### Test 6: I-Cache / D-Cache Stress Test (Rapid Runtime Switching)
1. Rapidly alternate `next` 25+ times across all 7 plugins (including heavy SDRAM/FastRAM switches `tesseract -> gain -> sierpinski -> mobius_phaser -> delay -> reverb`) while continuous audio plays.
2. **Expected**:
   - Zero HardFaults, zero instruction-fetch crashes, zero audio clicks/pops, `Clamps(NaN/Peak): 0/0`, `overruns: 0`, and arenas reclaim cleanly between loads.

### Test 7: Invalid / Corrupted Plugin & Duplicate Resolution
1. Copy `gain.prx` to `bad_header.prx` (flip byte `0x20`) and `bad_payload.prx` (flip last byte) in `/EFFECTS/`.
2. Run `rescan`, then `list`:
   - `bad_header.prx` is quarantined (`header CRC32 mismatch`).
   - `load <idx_of_bad_payload>` fails cleanly (`payload CRC32 mismatch`) and leaves host in clean dry bypass.
   - `load perennis.gain` immediately recovers and runs normally.

### Test 8: Hardware Controls (Optional Terrarium Profile)
1. Rebuild firmware with `-DPERENNIS_ENABLE_ADC_CONTROLS=ON -DPERENNIS_HW_PROFILE=terrarium`.
2. Verify all 6 knobs, 4 toggles, 2 footswitches (short tap, long hold, FS1+FS2 combo), soft-takeover pickup across effect & page switches (`page next`), and both LEDs (`LED_1` active/bypass, `LED_2` effect status).
