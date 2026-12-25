#!/usr/bin/env python3
"""
perennis-pkg: Plugin packaging, inspection, validation, and SD index CLI tool
for the Perennis embedded audio effects platform (Daisy Seed / Seed3).
"""

import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

# Must match sdk/include/perennis/memory_map.h, abi.h, and format.h
PERENNIS_ABI_MAJOR = 1
PERENNIS_ABI_MINOR = 1
PERENNIS_ABI_VERSION = (PERENNIS_ABI_MAJOR << 16) | PERENNIS_ABI_MINOR

PERENNIS_IMAGE_HEADER_MAGIC = 0x584E5250  # "PRNX"
PERENNIS_PRX_MAGIC = 0x31585250           # "PRX1"
PERENNIS_PRX_FORMAT_VERSION = 1
PERENNIS_PRX_HEADER_SIZE = 256

PERENNIS_ARCH_CORTEX_M7_FPV5_D16 = 1
PERENNIS_TARGET_FLAG_FIXED_OVERLAY = 1 << 0
PERENNIS_TARGET_FLAG_HARD_FLOAT = 1 << 1
PERENNIS_TARGET_FLAG_THUMB2 = 1 << 2

PERENNIS_PLUGIN_SLOT_BASE = 0x24040000
PERENNIS_PLUGIN_SLOT_SIZE = 0x00040000
PERENNIS_PLUGIN_SLOT_END = PERENNIS_PLUGIN_SLOT_BASE + PERENNIS_PLUGIN_SLOT_SIZE

PERENNIS_PLUGIN_FAST_RAM_SIZE = 0x00040000
PERENNIS_PLUGIN_SDRAM_BASE = 0xC0400000
PERENNIS_PLUGIN_SDRAM_SIZE = 0x03C00000
PERENNIS_PLUGIN_SDRAM_END = PERENNIS_PLUGIN_SDRAM_BASE + PERENNIS_PLUGIN_SDRAM_SIZE

IMAGE_HEADER_FMT = "<16I"
IMAGE_HEADER_SIZE = struct.calcsize(IMAGE_HEADER_FMT)
assert IMAGE_HEADER_SIZE == 64

PRX_HEADER_FMT = "<6I32s32s32s16s4I12I2I10I2I"
assert struct.calcsize(PRX_HEADER_FMT) == PERENNIS_PRX_HEADER_SIZE

CATEGORY_MAP = {
    "utility": 0,
    "dynamics": 1,
    "filter": 2,
    "distortion": 3,
    "modulation": 4,
    "delay": 5,
    "reverb": 6,
    "pitch": 7,
    "synth": 8,
    "experimental": 9,
}
CATEGORY_NAMES = {v: k for k, v in CATEGORY_MAP.items()}

IO_CAPS_MAP = {
    "mono": 1 << 0,
    "stereo": 1 << 1,
    "mono_to_stereo": 1 << 2,
}

PLUGIN_FLAGS_MAP = {
    "has_background": 1 << 0,
    "tail_on_bypass": 1 << 1,
    "has_tap_tempo": 1 << 2,
    "has_freeze": 1 << 3,
    "has_actions": 1 << 4,
    "owns_bypass": 1 << 5,
}

FORBIDDEN_SYMBOL_PREFIXES = (
    "HAL_",
    "_sbrk",
    "malloc",
    "calloc",
    "realloc",
    "free",
    "printf",
    "fprintf",
    "puts",
    "__cxa_atexit",
    "__cxa_guard_acquire",
    "SystemInit",
    "Reset_Handler",
)

FORBIDDEN_SYMBOL_SUBSTRINGS = (
    "daisy::",
    "DaisySeed",
    "SdmmcHandler",
    "FatFSInterface",
)


def crc32_ieee(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def encode_fixed_str(value: str, size: int, field_name: str) -> bytes:
    raw = value.encode("utf-8")
    if len(raw) >= size:
        raise ValueError(f"Field '{field_name}' exceeds max length {size - 1}: {value!r}")
    return raw + b"\x00" * (size - len(raw))


def decode_fixed_str(raw: bytes) -> str:
    nul = raw.find(b"\x00")
    if nul >= 0:
        raw = raw[:nul]
    return raw.decode("utf-8", errors="replace")


def parse_image_header(payload: bytes) -> Dict[str, int]:
    if len(payload) < IMAGE_HEADER_SIZE:
        raise ValueError(f"Payload too small ({len(payload)} bytes) to contain PerennisImageHeader")
    fields = struct.unpack_from(IMAGE_HEADER_FMT, payload, 0)
    keys = [
        "magic",
        "abi_version",
        "struct_size",
        "image_flags",
        "image_base",
        "image_load_size",
        "bss_start",
        "bss_size",
        "init_array_start",
        "init_array_end",
        "fini_array_start",
        "fini_array_end",
        "sdram_bss_start",
        "sdram_bss_size",
        "entry_fn_addr",
        "reserved",
    ]
    return dict(zip(keys, fields))


def parse_prx_header(data: bytes) -> Dict[str, Any]:
    if len(data) < PERENNIS_PRX_HEADER_SIZE:
        raise ValueError(f"File too small ({len(data)} bytes) for PRX header")
    vals = struct.unpack_from(PRX_HEADER_FMT, data, 0)
    computed_hdr_crc = crc32_ieee(data[: PERENNIS_PRX_HEADER_SIZE - 4])
    return {
        "magic": vals[0],
        "format_version": vals[1],
        "header_size": vals[2],
        "abi_version": vals[3],
        "target_arch": vals[4],
        "target_flags": vals[5],
        "plugin_id": decode_fixed_str(vals[6]),
        "name": decode_fixed_str(vals[7]),
        "author": decode_fixed_str(vals[8]),
        "version_str": decode_fixed_str(vals[9]),
        "category": vals[10],
        "audio_io_caps": vals[11],
        "plugin_flags": vals[12],
        "param_count": vals[13],
        "load_address": vals[14],
        "entry_address": vals[15],
        "payload_offset": vals[16],
        "payload_size": vals[17],
        "bss_address": vals[18],
        "bss_size": vals[19],
        "init_array_start": vals[20],
        "init_array_end": vals[21],
        "fini_array_start": vals[22],
        "fini_array_end": vals[23],
        "sdram_bss_address": vals[24],
        "sdram_bss_size": vals[25],
        "required_fast_ram": vals[26],
        "required_sdram": vals[27],
        "reserved": list(vals[28:38]),
        "payload_crc32": vals[38],
        "header_crc32": vals[39],
        "computed_header_crc32": computed_hdr_crc,
    }


def validate_prx_bytes(data: bytes) -> Tuple[List[str], Optional[Dict[str, Any]]]:
    errors: List[str] = []
    if len(data) < PERENNIS_PRX_HEADER_SIZE:
        return [f"File shorter than 256-byte PRX header ({len(data)} bytes)"], None

    hdr = parse_prx_header(data)
    if hdr["magic"] != PERENNIS_PRX_MAGIC:
        errors.append(f"Bad magic: 0x{hdr['magic']:08X} (expected 0x{PERENNIS_PRX_MAGIC:08X})")
    if hdr["format_version"] != PERENNIS_PRX_FORMAT_VERSION:
        errors.append(f"Unsupported format_version: {hdr['format_version']}")
    if hdr["header_size"] != PERENNIS_PRX_HEADER_SIZE:
        errors.append(f"Invalid header_size: {hdr['header_size']}")
    if (hdr["abi_version"] >> 16) != PERENNIS_ABI_MAJOR:
        errors.append(
            f"Incompatible ABI major version: {hdr['abi_version'] >> 16}.{hdr['abi_version'] & 0xFFFF}"
        )
    if hdr["header_crc32"] != hdr["computed_header_crc32"]:
        errors.append(
            f"Header CRC32 mismatch: stored=0x{hdr['header_crc32']:08X} computed=0x{hdr['computed_header_crc32']:08X}"
        )
    if hdr["target_arch"] != PERENNIS_ARCH_CORTEX_M7_FPV5_D16:
        errors.append(f"Unsupported target_arch: {hdr['target_arch']}")
    if not hdr["plugin_id"]:
        errors.append("Empty plugin_id")
    if not hdr["name"]:
        errors.append("Empty plugin name")
    if hdr["param_count"] > 32:
        errors.append(f"param_count {hdr['param_count']} exceeds max 32")

    # Overlay bounds checks
    if hdr["load_address"] != PERENNIS_PLUGIN_SLOT_BASE:
        errors.append(
            f"load_address 0x{hdr['load_address']:08X} != PERENNIS_PLUGIN_SLOT_BASE 0x{PERENNIS_PLUGIN_SLOT_BASE:08X}"
        )
    if hdr["payload_offset"] != PERENNIS_PRX_HEADER_SIZE:
        errors.append(f"payload_offset {hdr['payload_offset']} != {PERENNIS_PRX_HEADER_SIZE}")
    if hdr["payload_size"] < IMAGE_HEADER_SIZE:
        errors.append(f"payload_size {hdr['payload_size']} too small")
    if hdr["payload_offset"] + hdr["payload_size"] != len(data):
        errors.append(
            f"File size mismatch: expected {hdr['payload_offset'] + hdr['payload_size']}, got {len(data)}"
        )

    load_end = hdr["load_address"] + hdr["payload_size"]
    if load_end > PERENNIS_PLUGIN_SLOT_END:
        errors.append(f"Payload end 0x{load_end:08X} exceeds PLUGIN_SLOT end 0x{PERENNIS_PLUGIN_SLOT_END:08X}")

    # Entry address validation (ARM Cortex-M Thumb bit must be set)
    entry = hdr["entry_address"]
    if (entry & 1) == 0:
        errors.append(f"entry_address 0x{entry:08X} missing Thumb bit (bit 0 must be 1)")
    entry_aligned = entry & ~1
    if not (hdr["load_address"] + IMAGE_HEADER_SIZE <= entry_aligned < load_end):
        errors.append(
            f"entry_address 0x{entry:08X} outside loaded image [0x{hdr['load_address'] + IMAGE_HEADER_SIZE:08X}, 0x{load_end:08X})"
        )

    # BSS checks
    if hdr["bss_size"] > 0:
        bss_end = hdr["bss_address"] + hdr["bss_size"]
        if hdr["bss_address"] < load_end or bss_end > PERENNIS_PLUGIN_SLOT_END:
            errors.append(
                f"BSS [0x{hdr['bss_address']:08X}..0x{bss_end:08X}) invalid for slot [0x{load_end:08X}..0x{PERENNIS_PLUGIN_SLOT_END:08X})"
            )

    # Init/fini arrays
    for arr_name in ("init_array", "fini_array"):
        s = hdr[f"{arr_name}_start"]
        e = hdr[f"{arr_name}_end"]
        if e < s or ((e - s) % 4) != 0:
            errors.append(f"Invalid {arr_name} range [0x{s:08X}..0x{e:08X})")
        if e > s and (s < hdr["load_address"] or e > load_end):
            errors.append(f"{arr_name} [0x{s:08X}..0x{e:08X}) outside loaded image")

    # SDRAM BSS & arena requirements
    if hdr["sdram_bss_size"] > 0:
        sdram_end = hdr["sdram_bss_address"] + hdr["sdram_bss_size"]
        if hdr["sdram_bss_address"] < PERENNIS_PLUGIN_SDRAM_BASE or sdram_end > PERENNIS_PLUGIN_SDRAM_END:
            errors.append(
                f"sdram_bss [0x{hdr['sdram_bss_address']:08X}..0x{sdram_end:08X}) outside PLUGIN_SDRAM"
            )
    if hdr["required_fast_ram"] > PERENNIS_PLUGIN_FAST_RAM_SIZE:
        errors.append(
            f"required_fast_ram {hdr['required_fast_ram']} exceeds {PERENNIS_PLUGIN_FAST_RAM_SIZE}"
        )
    if hdr["sdram_bss_size"] + hdr["required_sdram"] > PERENNIS_PLUGIN_SDRAM_SIZE:
        errors.append(
            f"Total SDRAM requirement ({hdr['sdram_bss_size'] + hdr['required_sdram']}) exceeds {PERENNIS_PLUGIN_SDRAM_SIZE}"
        )

    # Payload CRC + embedded PerennisImageHeader cross-check
    if hdr["payload_offset"] + hdr["payload_size"] <= len(data):
        payload = data[hdr["payload_offset"] : hdr["payload_offset"] + hdr["payload_size"]]
        computed_payload_crc = crc32_ieee(payload)
        hdr["computed_payload_crc32"] = computed_payload_crc
        if computed_payload_crc != hdr["payload_crc32"]:
            errors.append(
                f"Payload CRC32 mismatch: stored=0x{hdr['payload_crc32']:08X} computed=0x{computed_payload_crc:08X}"
            )
        if len(payload) >= IMAGE_HEADER_SIZE:
            ihdr = parse_image_header(payload)
            hdr["image_header"] = ihdr
            if ihdr["magic"] != PERENNIS_IMAGE_HEADER_MAGIC:
                errors.append(f"Embedded image header bad magic: 0x{ihdr['magic']:08X}")
            if ihdr["abi_version"] != hdr["abi_version"]:
                errors.append("Embedded image header abi_version differs from PRX header")
            if ihdr["image_base"] != hdr["load_address"]:
                errors.append("Embedded image header image_base differs from PRX load_address")
            if ihdr["entry_fn_addr"] != hdr["entry_address"]:
                errors.append("Embedded image header entry_fn_addr differs from PRX entry_address")
            if ihdr["image_load_size"] != hdr["payload_size"]:
                errors.append(
                    f"Embedded image_load_size ({ihdr['image_load_size']}) != payload_size ({hdr['payload_size']})"
                )

    return errors, hdr


def check_elf_symbols(elf_path: Path, nm_bin: str) -> List[str]:
    errors: List[str] = []
    proc = subprocess.run(
        [nm_bin, "--demangle", str(elf_path)],
        capture_output=True,
        text=True,
        check=True,
    )
    for line in proc.stdout.splitlines():
        parts = line.strip().split(None, 2)
        if len(parts) == 2:
            sym_type, sym_name = parts
        elif len(parts) == 3:
            _, sym_type, sym_name = parts
        else:
            continue
        if sym_type == "U":
            errors.append(f"Unresolved undefined symbol in ELF: {sym_name}")
        for pref in FORBIDDEN_SYMBOL_PREFIXES:
            if sym_name == pref or sym_name.startswith(pref):
                errors.append(f"Forbidden symbol linked into plugin: {sym_name}")
        for sub in FORBIDDEN_SYMBOL_SUBSTRINGS:
            if sub in sym_name:
                errors.append(f"Forbidden host dependency symbol in plugin: {sym_name}")
    return errors


def cmd_pack(args: argparse.Namespace) -> int:
    elf_path = Path(args.elf)
    manifest_path = Path(args.manifest)
    out_path = Path(args.output)

    with manifest_path.open("r", encoding="utf-8") as f:
        manifest = json.load(f)

    # Verify ELF symbols before packaging
    sym_errors = check_elf_symbols(elf_path, args.nm)
    if sym_errors:
        for e in sym_errors:
            print(f"ERROR: {e}", file=sys.stderr)
        return 1

    # Extract loadable overlay binary (excluding NOLOAD .bss and .sdram_bss)
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as tf:
        tmp_bin = Path(tf.name)
    try:
        subprocess.run(
            [
                args.objcopy,
                "-O",
                "binary",
                "-R",
                ".bss",
                "-R",
                ".sdram_bss",
                str(elf_path),
                str(tmp_bin),
            ],
            check=True,
        )
        payload = tmp_bin.read_bytes()
    finally:
        if tmp_bin.exists():
            tmp_bin.unlink()

    ihdr = parse_image_header(payload)
    if ihdr["magic"] != PERENNIS_IMAGE_HEADER_MAGIC:
        print(
            f"ERROR: ELF binary does not start with PerennisImageHeader (got 0x{ihdr['magic']:08X})",
            file=sys.stderr,
        )
        return 1

    # Pad payload to match linker's exact _perennis_image_load_end if trailing alignment differs
    expected_len = ihdr["image_load_size"]
    if len(payload) < expected_len:
        payload += b"\x00" * (expected_len - len(payload))
    elif len(payload) > expected_len:
        print(
            f"ERROR: Extracted binary ({len(payload)} B) exceeds image_load_size ({expected_len} B)",
            file=sys.stderr,
        )
        return 1

    cat_str = str(manifest.get("category", "utility")).lower()
    if cat_str not in CATEGORY_MAP:
        raise ValueError(f"Unknown category {cat_str!r}")
    category = CATEGORY_MAP[cat_str]

    io_caps = 0
    for cap in manifest.get("audio_io_caps", ["stereo"]):
        io_caps |= IO_CAPS_MAP[cap.lower()]

    plugin_flags = 0
    for fl in manifest.get("flags", []):
        plugin_flags |= PLUGIN_FLAGS_MAP[fl.lower()]

    target_flags = (
        PERENNIS_TARGET_FLAG_FIXED_OVERLAY
        | PERENNIS_TARGET_FLAG_HARD_FLOAT
        | PERENNIS_TARGET_FLAG_THUMB2
    )

    payload_crc = crc32_ieee(payload)
    reserved = [0] * 10

    header_no_crc = struct.pack(
        "<6I32s32s32s16s4I12I2I10II",
        PERENNIS_PRX_MAGIC,
        PERENNIS_PRX_FORMAT_VERSION,
        PERENNIS_PRX_HEADER_SIZE,
        ihdr["abi_version"],
        PERENNIS_ARCH_CORTEX_M7_FPV5_D16,
        target_flags,
        encode_fixed_str(manifest["plugin_id"], 32, "plugin_id"),
        encode_fixed_str(manifest["name"], 32, "name"),
        encode_fixed_str(manifest.get("author", "Perennis"), 32, "author"),
        encode_fixed_str(manifest.get("version", "0.1.0"), 16, "version"),
        category,
        io_caps,
        plugin_flags,
        int(manifest.get("param_count", 0)),
        ihdr["image_base"],
        ihdr["entry_fn_addr"],
        PERENNIS_PRX_HEADER_SIZE,
        len(payload),
        ihdr["bss_start"],
        ihdr["bss_size"],
        ihdr["init_array_start"],
        ihdr["init_array_end"],
        ihdr["fini_array_start"],
        ihdr["fini_array_end"],
        ihdr["sdram_bss_start"] if ihdr["sdram_bss_size"] > 0 else 0,
        ihdr["sdram_bss_size"],
        int(manifest.get("required_fast_ram", 4096)),
        int(manifest.get("required_sdram", 0)),
        *reserved,
        payload_crc,
    )
    header_crc = crc32_ieee(header_no_crc)
    prx_bytes = header_no_crc + struct.pack("<I", header_crc) + payload

    # Self-validate generated PRX before writing
    errors, _ = validate_prx_bytes(prx_bytes)
    if errors:
        for e in errors:
            print(f"ERROR (self-check): {e}", file=sys.stderr)
        return 1

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(prx_bytes)
    total_overlay = len(payload) + ihdr["bss_size"]
    print(
        f"Packed {out_path.name}: id={manifest['plugin_id']} payload={len(payload)} B "
        f"bss={ihdr['bss_size']} B overlay={total_overlay}/{PERENNIS_PLUGIN_SLOT_SIZE} B "
        f"sdram_req={manifest.get('required_sdram', 0)} B crc32=0x{payload_crc:08X}"
    )
    return 0


def cmd_inspect(args: argparse.Namespace) -> int:
    data = Path(args.prx).read_bytes()
    errors, hdr = validate_prx_bytes(data)
    if hdr is None:
        print(f"INVALID: {'; '.join(errors)}", file=sys.stderr)
        return 1

    if args.json:
        out = dict(hdr)
        out["valid"] = len(errors) == 0
        out["errors"] = errors
        out["category_name"] = CATEGORY_NAMES.get(hdr["category"], "unknown")
        print(json.dumps(out, indent=2))
        return 0 if not errors else 1

    abi_maj = hdr["abi_version"] >> 16
    abi_min = hdr["abi_version"] & 0xFFFF
    print(f"File:             {args.prx}")
    print(f"Status:           {'VALID' if not errors else 'INVALID'}")
    print(f"Plugin ID:        {hdr['plugin_id']}")
    print(f"Name:             {hdr['name']} (v{hdr['version_str']}) by {hdr['author']}")
    print(f"Category:         {CATEGORY_NAMES.get(hdr['category'], hdr['category'])}")
    print(f"ABI / Format:     ABI v{abi_maj}.{abi_min}, PRX v{hdr['format_version']}, Arch={hdr['target_arch']}")
    print(f"Params / IO Caps: {hdr['param_count']} params, io_caps=0x{hdr['audio_io_caps']:X}, flags=0x{hdr['plugin_flags']:X}")
    print(f"Overlay Load:     0x{hdr['load_address']:08X} .. 0x{hdr['load_address'] + hdr['payload_size']:08X} ({hdr['payload_size']} B)")
    print(f"Entry Address:    0x{hdr['entry_address']:08X} (Thumb={'yes' if hdr['entry_address'] & 1 else 'NO'})")
    print(f"Overlay BSS:      0x{hdr['bss_address']:08X} ({hdr['bss_size']} B)")
    print(f"Static SDRAM BSS: 0x{hdr['sdram_bss_address']:08X} ({hdr['sdram_bss_size']} B)")
    print(f"Arena Requests:   Fast RAM={hdr['required_fast_ram']} B, SDRAM={hdr['required_sdram']} B")
    print(f"Header CRC32:     0x{hdr['header_crc32']:08X} (computed 0x{hdr['computed_header_crc32']:08X})")
    if "computed_payload_crc32" in hdr:
        print(f"Payload CRC32:    0x{hdr['payload_crc32']:08X} (computed 0x{hdr['computed_payload_crc32']:08X})")
    if errors:
        print("Errors:")
        for e in errors:
            print(f"  - {e}")
    return 0 if not errors else 1


def cmd_validate(args: argparse.Namespace) -> int:
    ok = True
    for prx_file in args.files:
        p = Path(prx_file)
        data = p.read_bytes()
        errors, _ = validate_prx_bytes(data)
        if errors:
            ok = False
            print(f"FAIL {p}:")
            for e in errors:
                print(f"  - {e}")
        else:
            print(f"PASS {p}")
    if args.elf:
        sym_errors = check_elf_symbols(Path(args.elf), args.nm)
        if sym_errors:
            ok = False
            print(f"FAIL ELF {args.elf}:")
            for e in sym_errors:
                print(f"  - {e}")
        else:
            print(f"PASS ELF {args.elf}")
    return 0 if ok else 1


def cmd_index(args: argparse.Namespace) -> int:
    root = Path(args.directory)
    entries = []
    invalid = []
    for p in sorted(root.glob("*.prx")):
        data = p.read_bytes()
        errors, hdr = validate_prx_bytes(data)
        if errors or hdr is None:
            invalid.append((p.name, errors))
        else:
            entries.append((p.name, hdr))

    print(f"Indexed {root}: {len(entries)} valid, {len(invalid)} invalid")
    for fname, hdr in entries:
        print(
            f"  [OK]   {fname:<24} {hdr['plugin_id']:<20} {hdr['name']:<20} "
            f"{CATEGORY_NAMES.get(hdr['category'], '?'):<10} "
            f"overlay={hdr['payload_size'] + hdr['bss_size']:>6} B  sdram={hdr['required_sdram']:>8} B"
        )
    for fname, errs in invalid:
        print(f"  [BAD]  {fname:<24} {errs[0]}")
    return 0 if not invalid or not args.strict else 1


def main() -> int:
    parser = argparse.ArgumentParser(prog="perennis-pkg", description="Perennis plugin packaging & validation tool")
    sub = parser.add_subparsers(dest="command", required=True)

    p_pack = sub.add_parser("pack", help="Package an ARM Cortex-M7 plugin ELF into a .prx container")
    p_pack.add_argument("--elf", required=True, help="Input plugin .elf file")
    p_pack.add_argument("--manifest", required=True, help="Input plugin.json metadata manifest")
    p_pack.add_argument("--output", required=True, help="Output .prx file")
    p_pack.add_argument("--objcopy", default="arm-none-eabi-objcopy", help="Path to arm-none-eabi-objcopy")
    p_pack.add_argument("--nm", default="arm-none-eabi-nm", help="Path to arm-none-eabi-nm")
    p_pack.set_defaults(func=cmd_pack)

    p_inspect = sub.add_parser("inspect", help="Inspect a .prx plugin container")
    p_inspect.add_argument("prx", help="Path to .prx file")
    p_inspect.add_argument("--json", action="store_true", help="Output JSON")
    p_inspect.set_defaults(func=cmd_inspect)

    p_val = sub.add_parser("validate", help="Validate one or more .prx files (and optional ELF)")
    p_val.add_argument("files", nargs="+", help=".prx files to validate")
    p_val.add_argument("--elf", help="Optional ELF file to check for forbidden/unresolved symbols")
    p_val.add_argument("--nm", default="arm-none-eabi-nm", help="Path to arm-none-eabi-nm")
    p_val.set_defaults(func=cmd_validate)

    p_idx = sub.add_parser("index", help="Scan and validate all .prx files in a directory")
    p_idx.add_argument("directory", help="Directory to scan (e.g. SD card EFFECTS/ folder)")
    p_idx.add_argument("--strict", action="store_true", help="Exit non-zero if any invalid .prx is present")
    p_idx.set_defaults(func=cmd_index)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
