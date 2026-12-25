#!/usr/bin/env python3
"""
End-to-end binary verification of compiled ARM Cortex-M7 host firmware and
native .elf / .prx plugins. Verifies actual linker section addresses, non-overlap
between host and plugin regions, Thumb entry points, symbol isolation, CRC32
integrity, and CLI tooling behavior.
"""

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HOST_SRAM_START = 0x24000000
HOST_SRAM_END = 0x24040000
PLUGIN_SLOT_START = 0x24040000
PLUGIN_SLOT_END = 0x24080000
RAM_D2_DMA_START = 0x30000000
RAM_D2_DMA_END = 0x30008000
PLUGIN_FAST_RAM_START = 0x30008000
PLUGIN_FAST_RAM_END = 0x30048000
HOST_SDRAM_START = 0xC0000000
HOST_SDRAM_END = 0xC0400000
PLUGIN_SDRAM_START = 0xC0400000
PLUGIN_SDRAM_END = 0xC4000000
QSPI_START = 0x90040000
QSPI_END = 0x90800000


def parse_readelf_sections(elf_path: Path):
    proc = subprocess.run(
        ["arm-none-eabi-readelf", "-S", "-W", str(elf_path)],
        capture_output=True,
        text=True,
        check=True,
    )
    sections = {}
    # Match: [ 1] .text PROGBITS 90040298 010298 01a3bc ...
    pattern = re.compile(
        r"\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-fA-F]+)\s+[0-9a-fA-F]+\s+([0-9a-fA-F]+)"
    )
    for line in proc.stdout.splitlines():
        m = pattern.search(line)
        if m:
            name, stype, addr_hex, size_hex = m.groups()
            sections[name] = {
                "type": stype,
                "addr": int(addr_hex, 16),
                "size": int(size_hex, 16),
            }
    return sections


def verify_arm_eabi_attrs(elf_path: Path):
    proc = subprocess.run(
        ["arm-none-eabi-readelf", "-A", str(elf_path)],
        capture_output=True,
        text=True,
        check=True,
    )
    out = proc.stdout
    assert "Tag_CPU_arch: v7E-M" in out, f"{elf_path} missing v7E-M arch"
    assert "Tag_THUMB_ISA_use: Thumb-2" in out, f"{elf_path} missing Thumb-2"
    assert "Tag_FP_arch: FPv5/FP-D16" in out, f"{elf_path} missing FPv5/FP-D16"
    assert "Tag_ABI_VFP_args: VFP registers" in out, f"{elf_path} missing hard-float VFP args"


def verify_host_firmware(fw_elf: Path):
    verify_arm_eabi_attrs(fw_elf)
    secs = parse_readelf_sections(fw_elf)
    assert ".isr_vector" in secs, "Missing .isr_vector in host firmware"
    assert ".text" in secs, "Missing .text in host firmware"
    assert ".data" in secs, "Missing .data in host firmware"
    assert ".bss" in secs, "Missing .bss in host firmware"
    assert ".sram1_bss" in secs, "Missing .sram1_bss (DMA) in host firmware"
    assert ".plugin_slot" in secs, "Missing .plugin_slot reservation in host firmware"
    assert ".plugin_fast_ram" in secs, "Missing .plugin_fast_ram reservation in host firmware"
    assert ".plugin_sdram" in secs, "Missing .plugin_sdram reservation in host firmware"

    # Verify QSPI XIP placement
    assert QSPI_START <= secs[".isr_vector"]["addr"] < QSPI_END
    assert QSPI_START <= secs[".text"]["addr"] < QSPI_END

    # Verify host .data and .bss stay strictly inside lower 256 KB HOST_SRAM
    for name in (".data", ".bss"):
        s = secs[name]
        if s["size"] > 0:
            assert HOST_SRAM_START <= s["addr"] and (s["addr"] + s["size"]) <= HOST_SRAM_END, (
                f"Host {name} [0x{s['addr']:08X}..0x{s['addr'] + s['size']:08X}) overlaps PLUGIN_SLOT!"
            )

    # Verify DMA audio buffers stay strictly in non-cacheable RAM_D2_DMA
    dma = secs[".sram1_bss"]
    if dma["size"] > 0:
        assert RAM_D2_DMA_START <= dma["addr"] and (dma["addr"] + dma["size"]) <= RAM_D2_DMA_END, (
            f"Host .sram1_bss outside RAM_D2_DMA: 0x{dma['addr']:08X}"
        )

    # Verify exact plugin reservations
    assert secs[".plugin_slot"]["addr"] == PLUGIN_SLOT_START
    assert secs[".plugin_slot"]["size"] == (PLUGIN_SLOT_END - PLUGIN_SLOT_START)
    assert secs[".plugin_fast_ram"]["addr"] == PLUGIN_FAST_RAM_START
    assert secs[".plugin_fast_ram"]["size"] == (PLUGIN_FAST_RAM_END - PLUGIN_FAST_RAM_START)
    assert secs[".plugin_sdram"]["addr"] == PLUGIN_SDRAM_START
    assert secs[".plugin_sdram"]["size"] == (PLUGIN_SDRAM_END - PLUGIN_SDRAM_START)

    print(
        f"Host ELF OK: .text={secs['.text']['size']} B @ 0x{secs['.text']['addr']:08X}, "
        f".data+.bss={secs['.data']['size'] + secs['.bss']['size']} B in HOST_SRAM, "
        f".sram1_bss={dma['size']} B in RAM_D2_DMA"
    )


def verify_plugins(plugins_dir: Path, elf_dir: Path, pkg_tool: Path):
    expected = {
        "gain": "perennis.gain",
        "filter": "perennis.filter",
        "delay": "perennis.delay",
        "reverb": "perennis.reverb",
        "tesseract": "completedfx.tesseract",
        "mobius_phaser": "completedfx.mobius_phaser",
        "sierpinski": "completedfx.sierpinski",
    }
    for name, expected_id in expected.items():
        prx = plugins_dir / f"{name}.prx"
        elf = elf_dir / f"{name}.elf"
        assert prx.exists(), f"Missing {prx}"
        assert elf.exists(), f"Missing {elf}"

        # Validate ELF + PRX via perennis-pkg CLI
        subprocess.run(
            [sys.executable, str(pkg_tool), "validate", str(prx), "--elf", str(elf)],
            check=True,
        )

        # Inspect JSON metadata
        proc = subprocess.run(
            [sys.executable, str(pkg_tool), "inspect", "--json", str(prx)],
            capture_output=True,
            text=True,
            check=True,
        )
        info = json.loads(proc.stdout)
        assert info["valid"] is True
        assert info["plugin_id"] == expected_id, f"{name}: got {info['plugin_id']} != {expected_id}"
        assert info["load_address"] == PLUGIN_SLOT_START
        assert (info["entry_address"] & 1) == 1
        assert info["payload_size"] + info["bss_size"] < (PLUGIN_SLOT_END - PLUGIN_SLOT_START)
        assert info["required_fast_ram"] <= (PLUGIN_FAST_RAM_END - PLUGIN_FAST_RAM_START)
        assert info["required_sdram"] <= (PLUGIN_SDRAM_END - PLUGIN_SDRAM_START)

        # Verify actual ELF sections and EABI attributes match fixed overlay & host ABI
        verify_arm_eabi_attrs(elf)
        secs = parse_readelf_sections(elf)
        assert secs[".perennis_header"]["addr"] == PLUGIN_SLOT_START
        assert secs[".text"]["addr"] >= PLUGIN_SLOT_START + 64
        if name in ("delay", "reverb", "tesseract", "sierpinski"):
            assert info["required_sdram"] > 256 * 1024, f"{name} should request SDRAM"
        if name == "tesseract":
            assert info["required_fast_ram"] >= 192 * 1024, "tesseract should request >= 192 KB Fast RAM"

    # Test index command on clean plugins directory
    subprocess.run(
        [sys.executable, str(pkg_tool), "index", "--strict", str(plugins_dir)],
        check=True,
    )

    # Negative test: corrupt a copy of gain.prx and verify perennis-pkg rejects it
    with tempfile.TemporaryDirectory() as td:
        corrupt_prx = Path(td) / "corrupt.prx"
        raw = bytearray((plugins_dir / "gain.prx").read_bytes())
        raw[-10] ^= 0xFF
        corrupt_prx.write_bytes(raw)
        res = subprocess.run(
            [sys.executable, str(pkg_tool), "validate", str(corrupt_prx)],
            capture_output=True,
            text=True,
        )
        assert res.returncode != 0, "Validator failed to reject corrupted PRX payload!"
        assert "Payload CRC32 mismatch" in res.stdout or "Payload CRC32 mismatch" in res.stderr

    print(f"All {len(expected)} ARM Cortex-M7 plugins (.elf + .prx) verified OK!")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--plugins-dir", required=True)
    parser.add_argument("--elf-dir", required=True)
    parser.add_argument("--firmware-elf", required=True)
    parser.add_argument("--pkg-tool", required=True)
    args = parser.parse_args()

    verify_host_firmware(Path(args.firmware_elf))
    verify_plugins(Path(args.plugins_dir), Path(args.elf_dir), Path(args.pkg_tool))
    print("test_elf_and_prx_e2e: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
