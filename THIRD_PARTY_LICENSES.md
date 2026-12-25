# Third-Party Licenses and Upstream Acknowledgments

Perennis builds on and studied the following open-source projects. All referenced
upstream Daisy ecosystem projects are MIT-licensed; no upstream effect DSP code
was copied verbatim into Perennis.

## Direct Build Dependency

- **libDaisy** (`https://github.com/daisyaudio/libDaisy`, pinned commit `d74d16d43e4b3079725552ea9bbabc0114292ce7`)
  - License: MIT License (Electrosmith)
  - Contains third-party drivers and middlewares under their respective permissive
    licenses: ARM CMSIS (Apache-2.0), STMicroelectronics STM32H7 HAL & USB
    libraries (BSD-3-Clause / ST SLA0044), and FatFs (FatFs permissive license).
  - Host linker scripts in `firmware/linker/` are adapted from libDaisy's
    `core/STM32H750IB_qspi.lds` and `core/STM32H750IB_flash.lds`.

## Studied Reference Projects (Architectural & Hardware Compatibility Research)

- **DaisyBootloader** (`https://github.com/daisyaudio/DaisyBootloader`) — MIT License (Electrosmith)
  - Referenced for QSPI memory map (`0x90040000`), Backup SRAM boot handshake, and SDMMC bootloader behavior.
- **bkshepherd/DaisySeedProjects** (`https://github.com/bkshepherd/DaisySeedProjects`) — MIT License (Keith Shepherd)
  - Referenced for `BaseHardwareModule` / `BaseEffectModule` parameter metadata patterns and verified PedalPCB Terrarium pin mappings.
- **GuitarML/FunBox** (`https://github.com/GuitarML/FunBox`) — MIT License (Keith Bloemer)
  - Referenced for stereo pedal control layouts (6 knobs, multi-position switches, MIDI TRS) and hardware profile design.
- **VeePedalDude/CompletedFX** (`https://github.com/VeePedalDude/CompletedFX`) — MIT License (VeePedalDude)
  - Referenced for Terrarium control conventions, SDRAM reverb/delay buffer sizing, and audio DMA D2 RAM isolation considerations.
