# Building, Developing, and Flashing Perennis

## 1. Reproducible Nix Workflow (Recommended)

Perennis ships a complete `flake.nix` that pins `nixpkgs` and `daisyaudio/libDaisy`
(including CMSIS, STM32H7 HAL, USB, and FatFs submodules) in `flake.lock`.

```bash
# Build everything (host firmware, 4 ARM .prx plugins, perennis-pkg CLI) into ./result
nix build

# Run all desktop C++ unit/DSP tests + ARM ELF/PRX binary layout verification checks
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

## 2. Manual CMake Commands (Inside `nix develop` or External Toolchain)

### Desktop Runtime & DSP Test Suite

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
- `-DPERENNIS_HW_PROFILE=terrarium` — Use PedalPCB Terrarium 6-knob / 4-toggle pinout.
- `-DPERENNIS_ENABLE_ADC_CONTROLS=ON` — Enable ADC polling once potentiometers are wired (kept `OFF` by default so floating ADC pins on a bare Daisy Seed do not inject noise).

## 3. Flashing Host Firmware to Daisy Seed / Seed3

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

## 4. Preparing the SD Card

1. Format a microSD card as **FAT32** (MBR partition table).
2. Create an `EFFECTS` directory at the root of the card.
3. Copy `result/sdcard/EFFECTS/*.prx` into `/EFFECTS/`:
   ```
   /EFFECTS/
     gain.prx
     filter.prx
     delay.prx
     reverb.prx
   ```
4. Insert the SD card into the SDMMC1 slot wired to Daisy Seed/Seed3 pins `D1..D6`
   (`PC11`, `PC10`, `PC9`, `PC8`, `PD2`, `PC12`).
