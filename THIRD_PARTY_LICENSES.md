# Third-Party Licenses and Upstream Acknowledgments

Perennis builds on and ports algorithms from the following open-source projects,
preserving upstream copyright notices and MIT license terms.

## Direct Build Dependency

- **libDaisy** (`https://github.com/daisyaudio/libDaisy`, pinned commit `d74d16d43e4b3079725552ea9bbabc0114292ce7`)
  - License: MIT License (Electrosmith)
  - Contains third-party drivers and middlewares under their respective permissive
    licenses: ARM CMSIS (Apache-2.0), STMicroelectronics STM32H7 HAL & USB
    libraries (BSD-3-Clause / ST SLA0044), and FatFs (FatFs permissive license).
  - Host linker scripts in `firmware/linker/` are adapted from libDaisy's
    `core/STM32H750IB_qspi.lds` and `core/STM32H750IB_flash.lds`.

## Ported Third-Party DSP Plugins (MIT License)

The following plugins in `plugins/` are ports of algorithms from
**VeePedalDude/CompletedFX** (`https://github.com/VeePedalDude/CompletedFX`),
licensed under the MIT License (`Copyright (c) 2026 VeePedalDude <veepedaldude@gmail.com>`):

- **Tesseract** (`plugins/tesseract/tesseract_plugin.cpp`, plugin ID `completedfx.tesseract`)
  - Upstream source: `Reverb/Tesseract/Tesseract.ino`
  - Modifications for Perennis: Adapted from DaisyDuino/Terrarium globals to the
    Perennis native plugin ABI v1.1 via `perennis::compat::VirtualTerrarium`.
    DSP math, 4D hypercube geometry, background frame compiler, granular layer,
    echo, and 16-line Hadamard FDN are preserved; large buffers are allocated from
    host-managed Fast RAM (`hist_mem` + `grain_mem` = 192 KB) and SDRAM
    (`echo_mem` + `line_mem` = ~655 KB) arenas.
- **MobiusPhaser** (`plugins/mobius_phaser/mobius_phaser_plugin.cpp`, plugin ID `completedfx.mobius_phaser`)
  - Upstream source: `Modulation/MobiusPhaser/MobiusPhaser.ino`
  - Modifications for Perennis: Adapted via `perennis::compat::VirtualTerrarium`
    to Perennis ABI v1.1 with discrete stage enum (`2/4/6/8/12`), momentary Ramp
    footswitch action, and Fast RAM state allocation.
- **Sierpinski** (`plugins/sierpinski/sierpinski_plugin.cpp`, plugin ID `completedfx.sierpinski`)
  - Upstream source: `Delay/Sierpinski/Sierpinski.ino`
  - Modifications for Perennis: Adapted via `perennis::compat::VirtualTerrarium`
    to Perennis ABI v1.1, allocating the 3-second delay buffer (576 KB) from the
    host SDRAM arena and exposing Hold/Bypass actions and LED_2 status.

## Studied Reference Projects (Architectural & Hardware Compatibility Research)

- **DaisyBootloader** (`https://github.com/daisyaudio/DaisyBootloader`) — MIT License (Electrosmith)
  - Referenced for QSPI memory map (`0x90040000`), Backup SRAM boot handshake, and SDMMC bootloader behavior.
- **bkshepherd/DaisySeedProjects** (`https://github.com/bkshepherd/DaisySeedProjects`) — MIT License (Keith Shepherd)
  - Referenced for `BaseHardwareModule` / `BaseEffectModule` parameter metadata patterns and verified PedalPCB Terrarium pin mappings.
- **GuitarML/FunBox** (`https://github.com/GuitarML/FunBox`) — MIT License (Keith Bloemer)
  - Referenced for stereo pedal control layouts (6 knobs, multi-position switches, MIDI TRS) and hardware profile design.
