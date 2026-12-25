# Perennis Plugin ABI v1.1 & `.prx` Container Specification

## 1. C Plugin ABI v1.1 (`sdk/include/perennis/abi.h`)

The binary interface between the Perennis host and loaded plugins is pure C11
with explicit major/minor versioning (`PERENNIS_ABI_VERSION = 0x00010001`, major=1, minor=1)
and `struct_size` fields on every cross-boundary struct.

### Backward Compatibility (v1.0 <-> v1.1)

- **ABI v1.0 plugins (`struct_size == PERENNIS_DESCRIPTOR_SIZE_V1_0`) run unmodified on a v1.1 host.**
- ABI v1.1 appends one optional vtable slot (`on_action`) at the tail of `PerennisPluginVTable`
  (guarded by `desc->struct_size >= PERENNIS_DESCRIPTOR_SIZE_V1_1`) and adds backward-compatible
  flag bits in `PerennisParamDesc::flags` and `PerennisPluginDescriptor::flags`:
  - `PERENNIS_PARAM_PAGE(n)` (bits `8..11` of `PerennisParamDesc::flags`) — explicit parameter page hint (`0..7`).
  - `PERENNIS_PARAM_FLAG_MOMENTARY` — momentary hold button behavior (press=`1.0`, release=`0.0`).
  - `PERENNIS_PLUGIN_FLAG_HAS_ACTIONS` — plugin handles `vtable.on_action`.
  - `PERENNIS_PLUGIN_FLAG_OWNS_BYPASS` — plugin manages soft bypass internally.

### Target Calling Convention (Daisy Seed / Seed3)

- Architecture: ARMv7E-M (`-mcpu=cortex-m7 -mthumb`)
- Floating Point: Hardware FPv5-D16 (`-mfpu=fpv5-d16 -mfloat-abi=hard`, `Tag_ABI_VFP_args: VFP registers`)
- Struct enums: All ABI struct fields use fixed-width `uint32_t` / `int32_t` / `float`
  so enum-size compiler flags cannot break ABI layout.
- Exceptions / RTTI / Heap: Disabled (`-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit`).

### Embedded Image Header (`PerennisImageHeader`, 64 bytes @ `0x24040000`)

Placed at exact offset `0` of `PLUGIN_SLOT` via section `.perennis_header`:

| Offset | Field | Description |
|---|---|---|
| `0x00` | `magic` | `0x584E5250` (`"PRNX"`) |
| `0x04` | `abi_version` | `0x00010001` (v1.1) |
| `0x08` | `struct_size` | `64` |
| `0x0C` | `image_flags` | Reserved (`0`) |
| `0x10` | `image_base` | `0x24040000` |
| `0x14` | `image_load_size` | Bytes of `.perennis_header` + `.text` + `.rodata` + `.init_array` + `.fini_array` + `.data` |
| `0x18` | `bss_start` | VMA of `.bss` |
| `0x1C` | `bss_size` | Byte length of `.bss` to zero |
| `0x20` | `init_array_start` | VMA start of `.init_array` |
| `0x24` | `init_array_end` | VMA end of `.init_array` |
| `0x28` | `fini_array_start` | VMA start of `.fini_array` |
| `0x2C` | `fini_array_end` | VMA end of `.fini_array` |
| `0x30` | `sdram_bss_start` | VMA of optional static `.sdram_bss` (`0xC0400000`) |
| `0x34` | `sdram_bss_size` | Byte length of static `.sdram_bss` |
| `0x38` | `entry_fn_addr` | Address of `perennis_plugin_entry` (Thumb bit 0 set!) |
| `0x3C` | `reserved` | `0` |

### Lifecycle Contract (`PerennisPluginVTable`)

1. `perennis_plugin_entry()` -> returns `const PerennisPluginDescriptor*` (static, immutable).
2. `create(host, args, &instance)` -> allocates state from `host->alloc_fast()` and large buffers from `host->alloc_sdram()`. Called on main thread.
3. `activate(instance, sample_rate, max_block_size)` -> initializes sample-rate-dependent coefficients and smoothers. Called on main thread.
4. `set_parameter(instance, param_id, value)` -> **real-time safe**; called on audio thread before `process()` (and during initial setup on main thread).
5. `on_action(instance, action_id, event_type, value)` -> *(ABI v1.1 optional)* **real-time safe**; receives footswitch & gesture events (`PERENNIS_ACTION_AUX_1`, `AUX_2`, `BYPASS_FS`, `COMBO_1_2`, `TAP_TEMPO`, `RESET` with `PRESS`, `RELEASE`, `TAP`, `HOLD`, `TOGGLE`).
6. `process(instance, audio)` -> **strictly real-time safe**; planar `inputs[ch][frame]` -> `outputs[ch][frame]`, zero allocation, zero blocking.
7. `process_background(instance)` -> optional non-RT periodic hook (~200 Hz) on main thread (used e.g. by `Tesseract` to compile 4D hypercube reflection geometry off the audio thread).
8. `get_status_leds(instance, out_leds, max_leds)` -> optional status LED brightness values `[0.0 .. 1.0]`.
9. `reset(instance)` -> clears delay lines and filter states.
10. `deactivate(instance)` / `destroy(instance)` -> called on main thread after audio quiesce.

---

## 2. `.prx` Container Format v1 (`sdk/include/perennis/format.h`)

Little-endian binary file consisting of a fixed **256-byte header** (`PerennisPrxHeader`)
immediately followed by the raw loadable overlay image (`payload_size` bytes).

| Offset | Size | Field(s) | Description |
|---|---|---|---|
| `0x00` | 24 B | `magic` (`"PRX1"`), `format_version` (`1`), `header_size` (`256`), `abi_version`, `target_arch` (`1` = Cortex-M7 FPv5-D16), `target_flags` | Format & target identification |
| `0x18` | 112 B | `plugin_id[32]`, `name[32]`, `author[32]`, `version_str[16]` | Safe ASCII `plugin_id` (`[a-zA-Z0-9._-]`, no path traversal) + NUL-terminated metadata |
| `0x88` | 16 B | `category`, `audio_io_caps`, `plugin_flags`, `param_count` | Discovery metadata |
| `0x98` | 48 B | `load_address`, `entry_address`, `payload_offset` (`256`), `payload_size`, `bss_address`, `bss_size`, `init_array_start/end`, `fini_array_start/end`, `sdram_bss_address`, `sdram_bss_size` | Exact overlay & section geometry |
| `0xC8` | 8 B | `required_fast_ram`, `required_sdram` | Declared host arena minimums |
| `0xD0` | 40 B | `reserved[10]` | Zeroed for forward compatibility |
| `0xF8` | 4 B | `payload_crc32` | IEEE 802.3 CRC32 over `[256 .. 256 + payload_size)` |
| `0xFC` | 4 B | `header_crc32` | IEEE 802.3 CRC32 over `[0 .. 252)` |

---

## 3. Authoring or Porting a C++ Plugin

### Native C++ Plugin (`DspPluginBase`)
1. Create `plugins/<my_fx>/plugin.json` and `plugins/<my_fx>/<my_fx>_plugin.cpp`.
2. Subclass `perennis::DspPluginBase` (non-virtual!) and allocate large buffers via
   `AllocFast<T>(host, count)` / `AllocSdram<T>(host, count)`.
3. Export with `PERENNIS_EXPORT_PLUGIN(MyFxPlugin, (PerennisPluginDescriptor{ ... }))`.

### Porting a Terrarium / DaisyDuino Sketch (`VirtualTerrarium`)
1. Include `<perennis/compat/terrarium_compat.hpp>` instead of `DaisyDuino.h`.
2. Hold a `perennis::compat::VirtualTerrarium` member inside your `DspPluginBase`
   subclass and wire `SetParameter()` -> `SetKnob()`/`SetSwitch()`, `OnAction()` ->
   `ApplyAction()`, and `GetStatusLeds()` -> `ExportLeds()`.
3. Replace static `DSY_SDRAM_BSS` / global scratch arrays with `AllocSdram` / `AllocFast`
   so your plugin runs identically on both Daisy hardware and desktop WAV tests.
4. See `plugins/tesseract/tesseract_plugin.cpp`, `plugins/mobius_phaser/mobius_phaser_plugin.cpp`,
   and `plugins/sierpinski/sierpinski_plugin.cpp` for complete reference ports.

### Packaging & Offline Verification
```bash
# Validate ELF isolation + PRX integrity
perennis-pkg validate my_fx.prx --elf my_fx.elf

# Test DSP offline to a WAV file
perennis-render --plugin tesseract --signal chord --seconds 3.0 --output out.wav
```
