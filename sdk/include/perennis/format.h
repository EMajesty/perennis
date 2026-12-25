#ifndef PERENNIS_FORMAT_H
#define PERENNIS_FORMAT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Perennis Self-Contained Plugin Container Format (.prx) v1
 *
 * File layout (little-endian):
 *   [0x000 .. 0x0FF]  PerennisPrxHeader (256 bytes, fixed size, includes header_crc32)
 *   [0x100 .. end  ]  Raw loadable binary image (starts with PerennisImageHeader at offset 0)
 *
 * Design rationale:
 *   - Fixed 256-byte header enables fast SD-card effect indexing by reading only
 *     the first 256 bytes (half a 512-byte SD sector) of each .prx file.
 *   - Independent header_crc32 and payload_crc32 (IEEE 802.3 CRC32) guarantee
 *     integrity before loading and before jumping into native code.
 *   - Explicitly records target architecture, ABI version, fixed overlay address,
 *     BSS ranges, and host arena requirements so incompatible or corrupted files
 *     are rejected cleanly without crashing the host.
 */

#define PERENNIS_PRX_MAGIC          0x31585250u /* "PRX1" little-endian */
#define PERENNIS_PRX_FORMAT_VERSION 1u
#define PERENNIS_PRX_HEADER_SIZE    256u

/* Target architecture IDs */
typedef enum PerennisTargetArch {
    PERENNIS_ARCH_UNKNOWN            = 0u,
    PERENNIS_ARCH_CORTEX_M7_FPV5_D16 = 1u /* STM32H750IB (Daisy Seed / Seed3), Thumb-2, hard-float */
} PerennisTargetArch;

/* Target/build flags */
typedef enum PerennisTargetFlags {
    PERENNIS_TARGET_FLAG_NONE          = 0u,
    PERENNIS_TARGET_FLAG_FIXED_OVERLAY = 1u << 0u,
    PERENNIS_TARGET_FLAG_HARD_FLOAT    = 1u << 1u,
    PERENNIS_TARGET_FLAG_THUMB2        = 1u << 2u
} PerennisTargetFlags;

#define PERENNIS_PRX_ID_MAX      32u
#define PERENNIS_PRX_NAME_MAX    32u
#define PERENNIS_PRX_AUTHOR_MAX  32u
#define PERENNIS_PRX_VERSION_MAX 16u

typedef struct PerennisPrxHeader {
    /* 0x00: Identification & versioning (24 bytes) */
    uint32_t magic;               /* PERENNIS_PRX_MAGIC ("PRX1") */
    uint32_t format_version;      /* PERENNIS_PRX_FORMAT_VERSION (1) */
    uint32_t header_size;         /* PERENNIS_PRX_HEADER_SIZE (256) */
    uint32_t abi_version;         /* PERENNIS_ABI_VERSION */
    uint32_t target_arch;         /* PerennisTargetArch */
    uint32_t target_flags;        /* PerennisTargetFlags */

    /* 0x18: Metadata strings, NUL-terminated UTF-8/ASCII (112 bytes) */
    char     plugin_id[PERENNIS_PRX_ID_MAX];
    char     name[PERENNIS_PRX_NAME_MAX];
    char     author[PERENNIS_PRX_AUTHOR_MAX];
    char     version_str[PERENNIS_PRX_VERSION_MAX];

    /* 0x88: Capabilities & discovery summary (16 bytes) */
    uint32_t category;            /* PerennisCategory */
    uint32_t audio_io_caps;       /* PerennisAudioIoCaps */
    uint32_t plugin_flags;        /* PerennisPluginFlags */
    uint32_t param_count;         /* Declared parameter count */

    /* 0x98: Binary image & memory layout (48 bytes) */
    uint32_t load_address;        /* Expected overlay base (PERENNIS_PLUGIN_SLOT_BASE) */
    uint32_t entry_address;       /* Entry function address (Thumb bit set on ARM) */
    uint32_t payload_offset;      /* Byte offset from start of file (256) */
    uint32_t payload_size;        /* Byte length of loadable payload */
    uint32_t bss_address;         /* VMA of .bss inside overlay */
    uint32_t bss_size;            /* Byte length of .bss */
    uint32_t init_array_start;    /* VMA of .init_array */
    uint32_t init_array_end;      /* VMA end of .init_array */
    uint32_t fini_array_start;    /* VMA of .fini_array */
    uint32_t fini_array_end;      /* VMA end of .fini_array */
    uint32_t sdram_bss_address;   /* VMA of static .sdram_bss (0 or PERENNIS_PLUGIN_SDRAM_BASE) */
    uint32_t sdram_bss_size;      /* Byte length of static .sdram_bss */

    /* 0xC8: Arena requirements (8 bytes) */
    uint32_t required_fast_ram;   /* Minimum fast internal RAM arena bytes */
    uint32_t required_sdram;      /* Minimum dynamic SDRAM arena bytes */

    /* 0xD0: Reserved for future format extensions (40 bytes, must be 0) */
    uint32_t reserved[10];

    /* 0xF8: Integrity checksums (8 bytes) */
    uint32_t payload_crc32;       /* IEEE 802.3 CRC32 over payload bytes */
    uint32_t header_crc32;        /* IEEE 802.3 CRC32 over header bytes [0x00 .. 0xFB] */
} PerennisPrxHeader;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(PerennisPrxHeader) == PERENNIS_PRX_HEADER_SIZE, "PerennisPrxHeader must be 256 bytes");
#elif defined(__cplusplus)
static_assert(sizeof(PerennisPrxHeader) == PERENNIS_PRX_HEADER_SIZE, "PerennisPrxHeader must be 256 bytes");
#endif

#ifdef __cplusplus
}
#endif

#endif /* PERENNIS_FORMAT_H */
