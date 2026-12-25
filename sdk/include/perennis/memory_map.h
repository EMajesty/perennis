#ifndef PERENNIS_MEMORY_MAP_H
#define PERENNIS_MEMORY_MAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Single source of truth for the Perennis STM32H750IB (Daisy Seed / Seed3)
 * memory map. Both host linker scripts, plugin linker scripts, runtime loaders,
 * and packaging/validation tools MUST agree on these exact constants.
 *
 * Verified against libDaisy (d74d16d4) STM32H750IB_qspi.lds and System::ConfigureMpu():
 *   - 0x00000000 (64 KB)   ITCMRAM        : Reserved for future hot DSP
 *   - 0x08000000 (128 KB)  FLASH          : DaisyBootloader (or standalone flash host)
 *   - 0x20000000 (128 KB)  DTCMRAM        : Host stack (_estack = 0x20020000) & fast host state (NO SDMMC DMA)
 *   - 0x24000000 (256 KB)  HOST_SRAM      : Host .data/.bss, FatFS, 32B-aligned SDMMC staging buffers (SDMMC1 IDMA OK)
 *   - 0x24040000 (256 KB)  PLUGIN_SLOT    : Fixed-address native executable plugin overlay (.header/.text/.rodata/.data/.bss)
 *   - 0x30000000 (32 KB)   RAM_D2_DMA     : MPU Region 0 non-cacheable SAI audio DMA buffers (host-exclusive)
 *   - 0x30008000 (256 KB)  PLUGIN_FASTRAM : Host-managed fast internal RAM arena passed to active plugin instance
 *   - 0x38000000 (64 KB)   RAM_D3         : Host auxiliary / future telemetry buffers
 *   - 0x38800000 (4 KB)    BACKUP_SRAM    : MPU Region 2 non-cacheable DaisyBootloader boot_info
 *   - 0x90040000 (7936 KB) QSPIFLASH      : Host firmware XIP image (with DaisyBootloader)
 *   - 0xC0000000 (4 MB)    HOST_SDRAM     : MPU Region 1 cacheable host SDRAM
 *   - 0xC0400000 (60 MB)   PLUGIN_SDRAM   : MPU Region 1 cacheable plugin SDRAM (.sdram_bss + dynamic SDRAM arena)
 */

#define PERENNIS_CACHE_LINE_SIZE         32u

/* Host AXI SRAM (D1) */
#define PERENNIS_HOST_SRAM_BASE          0x24000000u
#define PERENNIS_HOST_SRAM_SIZE          0x00040000u /* 256 KB */

/* Fixed-address executable plugin overlay in D1 AXI SRAM */
#define PERENNIS_PLUGIN_SLOT_BASE        0x24040000u
#define PERENNIS_PLUGIN_SLOT_SIZE        0x00040000u /* 256 KB */
#define PERENNIS_PLUGIN_SLOT_END         (PERENNIS_PLUGIN_SLOT_BASE + PERENNIS_PLUGIN_SLOT_SIZE)

/* Host audio DMA region (MPU non-cacheable, never exposed to plugins) */
#define PERENNIS_HOST_DMA_BASE           0x30000000u
#define PERENNIS_HOST_DMA_SIZE           0x00008000u /* 32 KB */

/* Plugin fast internal RAM arena in D2 SRAM (SRAM1 upper + SRAM2 + SRAM3) */
#define PERENNIS_PLUGIN_FAST_RAM_BASE    0x30008000u
#define PERENNIS_PLUGIN_FAST_RAM_SIZE    0x00040000u /* 256 KB */
#define PERENNIS_PLUGIN_FAST_RAM_END     (PERENNIS_PLUGIN_FAST_RAM_BASE + PERENNIS_PLUGIN_FAST_RAM_SIZE)

/* External 64 MB SDRAM (FMC Bank 1, MPU Region 1 cacheable/bufferable/exec) */
#define PERENNIS_SDRAM_BASE              0xC0000000u
#define PERENNIS_SDRAM_TOTAL_SIZE        0x04000000u /* 64 MB */

#define PERENNIS_HOST_SDRAM_BASE         0xC0000000u
#define PERENNIS_HOST_SDRAM_SIZE         0x00400000u /* 4 MB */

#define PERENNIS_PLUGIN_SDRAM_BASE       0xC0400000u
#define PERENNIS_PLUGIN_SDRAM_SIZE       0x03C00000u /* 60 MB */
#define PERENNIS_PLUGIN_SDRAM_END        (PERENNIS_PLUGIN_SDRAM_BASE + PERENNIS_PLUGIN_SDRAM_SIZE)

#ifdef __cplusplus
}
#endif

#endif /* PERENNIS_MEMORY_MAP_H */
