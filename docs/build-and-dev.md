# Building, Developing, and Flashing Perennis

## 1. Reproducible Nix Workflow (Recommended)

Perennis ships a complete `flake.nix` that pins `nixpkgs` and `daisyaudio/libDaisy`
(including CMSIS, STM32H7 HAL, USB, and FatFs submodules) in `flake.lock`.

```bash
# Build everything (host firmware, 7 ARM .prx plugins, perennis-pkg, perennis-render) into ./result
nix build

# Run all 9 desktop C++ test suites + ARM ELF/PRX/firmware binary layout verification checks
nix flake check -L

# Build individual packages
nix build .#firmware-qspi
nix build .#plugins-arm
nix build .#desktop-tests
nix build .#perennis-pkg
```

### Interactive Development Shell

```bash
nix develop
```

Inside `nix develop`, `arm-none-eabi-gcc`, host `g++`, `cmake`, `ninja`, `python3`,
`dfu-util`, `openocd`, and `$LIBDAISY_DIR` are automatically configured.

## 2. Offline Desktop DSP Testing (`perennis-render`)

You can audition or regression-test any plugin offline on desktop without hardware:

```bash
# List built-in plugins and all parameter IDs/ranges
./result/bin/perennis-render --list

# Render a 3-second chord burst through Tesseract to a WAV file
./result/bin/perennis-render --plugin tesseract --signal chord --seconds 3.0 \
  --param 0=0.75 --param 1=0.70 --action aux1:tap@1.5 --output /tmp/tesseract.wav

# Process your own guitar DI WAV through MobiusPhaser with a rate sweep
./result/bin/perennis-render --plugin mobius_phaser --input dry_guitar.wav \
  --sweep 0:0.15:0.85 --output phaser_sweep.wav
```

## 3. Manual CMake Commands (Inside `nix develop` or External Toolchain)

### Desktop Runtime, Offline Renderer & 9 Test Suites

```bash
cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure
```

### ARM Cortex-M7 Plugins (`.elf` -> `.prx`)

```bash
cmake -S plugins -B build-plugins -G Ninja -DPERENNIS_BUILD_TARGET=arm -DCMAKE_BUILD_TYPE=Release
cmake --build build-plugins
python3 tools/perennis-pkg/perennis_pkg.py index --strict build-plugins
```

### Daisy Seed / Seed3 Host Firmware (`BOOT_QSPI`)

```bash
cmake -S firmware -B build-fw -G Ninja \
  -DLIBDAISY_DIR="$LIBDAISY_DIR" \
  -DPERENNIS_HOST_STORAGE=qspi \
  -DPERENNIS_HW_PROFILE=generic \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-fw
```

Optional CMake flags for `firmware/`:
- `-DPERENNIS_HW_PROFILE=terrarium` — Use PedalPCB Terrarium 6-knob / 4-toggle / 2-footswitch / 2-LED pinout.
- `-DPERENNIS_ENABLE_ADC_CONTROLS=ON` — Enable ADC polling once potentiometers are wired (kept `OFF` by default so floating ADC pins on a bare Daisy Seed do not inject noise).

## 4. Flashing Host Firmware to Daisy Seed / Seed3

Perennis host firmware runs from external QSPI flash (`0x90040000`) via the
**Electrosmith Daisy Bootloader** (`v6.x`).

1. **Install Daisy Bootloader (one-time if not already installed):**
   Put Daisy into STM32 ROM DFU mode (hold `BOOT`, tap `RESET`, release `BOOT`), then:
   ```bash
   dfu-util -a 0 -s 0x08000000:leave -D "$LIBDAISY_DIR/core/dsy_bootloader_v6_4-intdfu-2000ms.bin" -d ,0483:df11
   ```
2. **Flash Perennis Host Firmware (`perennis_host.bin`):**
   Tap `RESET`, then within 2 seconds tap `BOOT` (LED breathes slowly in Daisy Bootloader mode), then:
   ```bash
   dfu-util -a 0 -s 0x90040000:leave -D result/firmware/perennis_host.bin -d ,0483:df11
   ```
   Once Perennis is running, you can also enter the bootloader anytime by typing `boot` over USB serial.

## 5. SD Card Directory Layout

Format a microSD card as **FAT32** (MBR partition table) and copy `result/sdcard/EFFECTS/*.prx`:

```
/EFFECTS/
  gain.prx
  filter.prx
  delay.prx
  reverb.prx
  tesseract.prx
  mobius_phaser.prx
  sierpinski.prx
/PRESETS/          (created automatically when saving presets)
  <plugin_id>/slot_00.prs .. slot_15.prs
/MAPPINGS/         (created automatically when saving custom control mappings)
  <plugin_id>.map
```

Insert the SD card into the SDMMC1 slot wired to Daisy Seed/Seed3 pins `D1..D6`
(`PC11`, `PC10`, `PC9`, `PC8`, `PD2`, `PC12`).

## 6. USB Serial Diagnostic CLI Commands

Connect at 115200 baud over Daisy USB CDC and type `help`:
- `list`, `cat <0..9>`, `rescan` — Browse, filter by category, or rescan `/EFFECTS`
- `load <idx|plugin_id>`, `next`, `prev`, `unload`, `bypass` — Switch or bypass effects
- `params`, `set <id> <val>`, `page [idx|next]` — Inspect/edit parameters and parameter pages
- `action <aux1|aux2|combo|tap|reset> [tap|press|release|hold]` — Trigger ABI v1.1 actions
- `preset list|save <0..15> [name]|load <0..15>|del <0..15>` — Manage SD presets
- `map knob <k> <pid>|toggle <t> <pid>|save|reset` — Manage persistent per-effect mappings
- `status` / `telemetry`, `reset-stats`, `boot` — View CPU/RAM/overrun/load telemetry or enter DFU
