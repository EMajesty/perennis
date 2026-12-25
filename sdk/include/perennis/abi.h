#ifndef PERENNIS_ABI_H
#define PERENNIS_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Perennis Plugin ABI v1.1 (Pure C11 / C++14+ compatible)
 *
 * Backward-compatible minor extension over v1.0:
 *   - Adds optional PerennisPluginVTable::on_action for effect-specific footswitch,
 *     momentary/latching, combo, and tap-tempo events (guarded by struct_size).
 *   - Adds parameter page encoding in PerennisParamDesc::flags (bits 8..11) and
 *     PERENNIS_PARAM_FLAG_MOMENTARY without changing sizeof(PerennisParamDesc).
 *   - v1.0 plugins remain 100% binary-compatible on a v1.1 host.
 */

#define PERENNIS_ABI_MAJOR 1u
#define PERENNIS_ABI_MINOR 1u
#define PERENNIS_MAKE_ABI_VERSION(major, minor) ((((uint32_t)(major)) << 16u) | ((uint32_t)(minor) & 0xFFFFu))
#define PERENNIS_ABI_VERSION PERENNIS_MAKE_ABI_VERSION(PERENNIS_ABI_MAJOR, PERENNIS_ABI_MINOR)
#define PERENNIS_ABI_GET_MAJOR(v) (((uint32_t)(v)) >> 16u)
#define PERENNIS_ABI_GET_MINOR(v) (((uint32_t)(v)) & 0xFFFFu)

/* Magic for the in-RAM fixed-offset plugin image header at PERENNIS_PLUGIN_SLOT_BASE */
#define PERENNIS_IMAGE_HEADER_MAGIC 0x584E5250u /* "PRNX" little-endian */

/* Maximum bounds enforced by host and tooling */
#define PERENNIS_MAX_PARAMS            32u
#define PERENNIS_MAX_ENUM_LABELS       16u
#define PERENNIS_MAX_AUDIO_CHANNELS    2u
#define PERENNIS_MAX_BLOCK_SIZE        256u
#define PERENNIS_MAX_STATUS_LEDS       4u
#define PERENNIS_MAX_PARAM_PAGES       8u

/* Status codes */
typedef enum PerennisStatus {
    PERENNIS_OK                     = 0,
    PERENNIS_ERR_INVALID_ARG        = -1,
    PERENNIS_ERR_UNSUPPORTED_ABI    = -2,
    PERENNIS_ERR_OUT_OF_FAST_RAM    = -3,
    PERENNIS_ERR_OUT_OF_SDRAM       = -4,
    PERENNIS_ERR_INVALID_PARAM      = -5,
    PERENNIS_ERR_INVALID_STATE      = -6,
    PERENNIS_ERR_INTERNAL           = -7,
    PERENNIS_ERR_UNSUPPORTED_ACTION = -8
} PerennisStatus;

/* Log levels for host->log() */
typedef enum PerennisLogLevel {
    PERENNIS_LOG_ERROR = 0,
    PERENNIS_LOG_WARN  = 1,
    PERENNIS_LOG_INFO  = 2,
    PERENNIS_LOG_DEBUG = 3
} PerennisLogLevel;

/* Effect categories for on-device browsing & sorting */
typedef enum PerennisCategory {
    PERENNIS_CAT_UTILITY      = 0,
    PERENNIS_CAT_DYNAMICS     = 1,
    PERENNIS_CAT_FILTER       = 2,
    PERENNIS_CAT_DISTORTION   = 3,
    PERENNIS_CAT_MODULATION   = 4,
    PERENNIS_CAT_DELAY        = 5,
    PERENNIS_CAT_REVERB       = 6,
    PERENNIS_CAT_PITCH        = 7,
    PERENNIS_CAT_SYNTH        = 8,
    PERENNIS_CAT_EXPERIMENTAL = 9,
    PERENNIS_CAT_COUNT        = 10
} PerennisCategory;

/* Audio I/O capabilities bitmask */
typedef enum PerennisAudioIoCaps {
    PERENNIS_IO_MONO            = 1u << 0u,
    PERENNIS_IO_STEREO          = 1u << 1u,
    PERENNIS_IO_MONO_TO_STEREO  = 1u << 2u
} PerennisAudioIoCaps;

/* Plugin capability flags */
typedef enum PerennisPluginFlags {
    PERENNIS_PLUGIN_FLAG_NONE           = 0u,
    PERENNIS_PLUGIN_FLAG_HAS_BACKGROUND = 1u << 0u,
    PERENNIS_PLUGIN_FLAG_TAIL_ON_BYPASS = 1u << 1u,
    PERENNIS_PLUGIN_FLAG_HAS_TAP_TEMPO  = 1u << 2u,
    PERENNIS_PLUGIN_FLAG_HAS_FREEZE     = 1u << 3u,
    PERENNIS_PLUGIN_FLAG_HAS_ACTIONS    = 1u << 4u,
    PERENNIS_PLUGIN_FLAG_OWNS_BYPASS    = 1u << 5u /* Plugin handles soft bypass internally (e.g. Terrarium sketches) */
} PerennisPluginFlags;

/* Parameter types */
typedef enum PerennisParamType {
    PERENNIS_PARAM_FLOAT   = 0,
    PERENNIS_PARAM_BOOL    = 1,
    PERENNIS_PARAM_ENUM    = 2,
    PERENNIS_PARAM_TRIGGER = 3
} PerennisParamType;

/* Parameter response curves for hardware-independent control mapping */
typedef enum PerennisParamCurve {
    PERENNIS_CURVE_LINEAR  = 0,
    PERENNIS_CURVE_LOG     = 1, /* Audio/frequency taper (concentrated at low end) */
    PERENNIS_CURVE_EXP     = 2, /* Exponential taper */
    PERENNIS_CURVE_BIPOLAR = 3  /* Center-detent symmetric curve */
} PerennisParamCurve;

/* Semantic role hints for hardware-independent control binding */
typedef enum PerennisControlRole {
    PERENNIS_ROLE_GENERIC    = 0,
    PERENNIS_ROLE_LEVEL      = 1,
    PERENNIS_ROLE_MIX        = 2,
    PERENNIS_ROLE_DRIVE      = 3,
    PERENNIS_ROLE_TONE       = 4,
    PERENNIS_ROLE_TIME       = 5,
    PERENNIS_ROLE_FEEDBACK   = 6,
    PERENNIS_ROLE_RATE       = 7,
    PERENNIS_ROLE_DEPTH      = 8,
    PERENNIS_ROLE_RESONANCE  = 9,
    PERENNIS_ROLE_DECAY      = 10,
    PERENNIS_ROLE_MODE       = 11,
    PERENNIS_ROLE_FREEZE     = 12,
    PERENNIS_ROLE_TAP_TEMPO  = 13
} PerennisControlRole;

typedef enum PerennisParamFlags {
    PERENNIS_PARAM_FLAG_NONE        = 0u,
    PERENNIS_PARAM_FLAG_AUTOMATABLE = 1u << 0u,
    PERENNIS_PARAM_FLAG_SMOOTHED    = 1u << 1u,
    PERENNIS_PARAM_FLAG_SECONDARY   = 1u << 2u,
    PERENNIS_PARAM_FLAG_READ_ONLY   = 1u << 3u,
    PERENNIS_PARAM_FLAG_MOMENTARY   = 1u << 4u /* Momentary hold action (vs latching toggle) */
} PerennisParamFlags;

/* Optional explicit parameter page hint encoded in flags bits 8..11 (0..7) */
#define PERENNIS_PARAM_PAGE_SHIFT        8u
#define PERENNIS_PARAM_PAGE_MASK         (0xFu << PERENNIS_PARAM_PAGE_SHIFT)
#define PERENNIS_PARAM_PAGE(page_idx)    ((((uint32_t)(page_idx)) & 0xFu) << PERENNIS_PARAM_PAGE_SHIFT)
#define PERENNIS_PARAM_GET_PAGE(flags)   ((((uint32_t)(flags)) & PERENNIS_PARAM_PAGE_MASK) >> PERENNIS_PARAM_PAGE_SHIFT)

/* Effect-specific footswitch & action IDs (ABI v1.1) */
typedef enum PerennisActionId {
    PERENNIS_ACTION_AUX_1      = 0u, /* Secondary footswitch (e.g. Terrarium FS2: Freeze / Hold / Ramp) */
    PERENNIS_ACTION_AUX_2      = 1u, /* Optional third footswitch */
    PERENNIS_ACTION_BYPASS_FS  = 2u, /* Primary bypass footswitch forwarded to plugin */
    PERENNIS_ACTION_COMBO_1_2  = 3u, /* Both FS1 + FS2 pressed together (e.g. Tesseract Infinite) */
    PERENNIS_ACTION_TAP_TEMPO  = 4u, /* Host tap-tempo pulse */
    PERENNIS_ACTION_RESET      = 5u  /* Reset DSP state / tails */
} PerennisActionId;

/* Action event types */
typedef enum PerennisActionEvent {
    PERENNIS_ACTION_PRESS   = 0u, /* Momentary press down */
    PERENNIS_ACTION_RELEASE = 1u, /* Momentary release */
    PERENNIS_ACTION_TAP     = 2u, /* Short tap gesture */
    PERENNIS_ACTION_HOLD    = 3u, /* Long press / hold gesture */
    PERENNIS_ACTION_TOGGLE  = 4u  /* Latching toggle (value 0.0 or 1.0) */
} PerennisActionEvent;

/* Parameter metadata descriptor (binary-identical across v1.0 and v1.1) */
typedef struct PerennisParamDesc {
    uint32_t           id;
    const char*        name;         /* Human-readable name (e.g. "Cutoff") */
    const char*        short_name;   /* <= 8 chars for compact UIs (e.g. "CUT") */
    const char*        unit;         /* Unit label (e.g. "Hz", "dB", "ms", "%", "") */
    uint32_t           type;         /* PerennisParamType */
    uint32_t           curve;        /* PerennisParamCurve */
    uint32_t           role;         /* PerennisControlRole */
    uint32_t           flags;        /* PerennisParamFlags | PERENNIS_PARAM_PAGE(n) */
    float              min_value;
    float              max_value;
    float              default_value;
    float              step;         /* 0.0f for continuous */
    uint32_t           enum_count;   /* Valid for PERENNIS_PARAM_ENUM */
    const char* const* enum_labels;  /* Array of enum_count C strings, or NULL */
} PerennisParamDesc;

/*
 * Host services table passed to plugin->create().
 * All memory allocated via alloc_fast / alloc_sdram is owned by the host
 * arenas and automatically reclaimed when the plugin is unloaded.
 */
typedef struct PerennisHostApi {
    uint32_t abi_version;
    uint32_t struct_size;
    void*    host_context;

    void*    (*alloc_fast)(void* host_ctx, size_t bytes, size_t alignment);
    void*    (*alloc_sdram)(void* host_ctx, size_t bytes, size_t alignment);
    size_t   (*fast_ram_available)(void* host_ctx);
    size_t   (*sdram_available)(void* host_ctx);
    void     (*log)(void* host_ctx, uint32_t level, const char* message);
    uint32_t (*get_time_us)(void* host_ctx);
    uint32_t (*random_u32)(void* host_ctx);
} PerennisHostApi;

/* Creation arguments supplied by host */
typedef struct PerennisCreateArgs {
    uint32_t struct_size;
    float    sample_rate;
    uint32_t max_block_size;
    uint32_t num_channels;
} PerennisCreateArgs;

/* Audio buffer flags */
typedef enum PerennisAudioFlags {
    PERENNIS_AUDIO_FLAG_NONE        = 0u,
    PERENNIS_AUDIO_FLAG_BYPASSED    = 1u << 0u, /* Effect bypassed (may still process tail if supported) */
    PERENNIS_AUDIO_FLAG_SILENT_IN   = 1u << 1u
} PerennisAudioFlags;

/* Planar audio block passed to process() */
typedef struct PerennisAudioBuffer {
    const float* const* inputs;       /* Array of num_channels pointers, each of num_frames floats */
    float* const*       outputs;      /* Array of num_channels pointers, each of num_frames floats */
    uint32_t            num_channels; /* 1 or 2 */
    uint32_t            num_frames;   /* <= max_block_size */
    uint32_t            flags;        /* PerennisAudioFlags */
} PerennisAudioBuffer;

/* Plugin lifecycle & processing vtable (v1.0 prefix + v1.1 on_action tail) */
typedef struct PerennisPluginVTable {
    int32_t  (*create)(const PerennisHostApi* host, const PerennisCreateArgs* args, void** out_instance);
    void     (*destroy)(void* instance);
    int32_t  (*activate)(void* instance, float sample_rate, uint32_t max_block_size);
    void     (*deactivate)(void* instance);
    void     (*reset)(void* instance);
    int32_t  (*set_parameter)(void* instance, uint32_t param_id, float value);
    int32_t  (*get_parameter)(void* instance, uint32_t param_id, float* out_value);
    void     (*process)(void* instance, const PerennisAudioBuffer* audio);
    void     (*process_background)(void* instance);                                                /* Optional (may be NULL) */
    uint32_t (*get_status_leds)(void* instance, float* out_led_values, uint32_t max_leds);        /* Optional (may be NULL) */
    /* ABI v1.1 optional extension (check descriptor->struct_size >= PERENNIS_DESCRIPTOR_SIZE_V1_1) */
    int32_t  (*on_action)(void* instance, uint32_t action_id, uint32_t event_type, float value);  /* Optional (may be NULL) */
} PerennisPluginVTable;

/* Top-level descriptor returned by perennis_plugin_entry() */
typedef struct PerennisPluginDescriptor {
    uint32_t                 abi_version;
    uint32_t                 struct_size;
    const char*              plugin_id;       /* Stable ASCII slug, e.g. "perennis.delay" */
    const char*              name;            /* Display name, e.g. "Stereo Delay" */
    const char*              author;          /* Author/vendor string */
    const char*              version_str;     /* Semantic version string, e.g. "0.1.0" */
    uint32_t                 category;        /* PerennisCategory */
    uint32_t                 audio_io_caps;   /* PerennisAudioIoCaps */
    uint32_t                 flags;           /* PerennisPluginFlags */
    uint32_t                 min_fast_ram_bytes;
    uint32_t                 min_sdram_bytes;
    uint32_t                 param_count;
    const PerennisParamDesc* params;
    PerennisPluginVTable     vtable;
} PerennisPluginDescriptor;

#define PERENNIS_DESCRIPTOR_SIZE_V1_0 (offsetof(PerennisPluginDescriptor, vtable) + offsetof(PerennisPluginVTable, on_action))
#define PERENNIS_DESCRIPTOR_SIZE_V1_1 (sizeof(PerennisPluginDescriptor))

/* Entry function signature exported by every plugin */
typedef const PerennisPluginDescriptor* (*PerennisEntryFn)(void);

/*
 * Embedded image header placed at exact offset 0 of the fixed-address native
 * plugin overlay (PERENNIS_PLUGIN_SLOT_BASE = 0x24040000) via section
 * ".perennis_header". Populated by linker symbols so both perennis-pkg and the
 * Daisy host loader can verify exact section geometry before invoking code.
 */
typedef struct PerennisImageHeader {
    uint32_t magic;            /* PERENNIS_IMAGE_HEADER_MAGIC */
    uint32_t abi_version;      /* PERENNIS_ABI_VERSION */
    uint32_t struct_size;      /* sizeof(PerennisImageHeader) == 64 */
    uint32_t image_flags;      /* Reserved / target flags */
    uint32_t image_base;       /* VMA of overlay start (0x24040000) */
    uint32_t image_load_size;  /* Bytes to copy from .prx payload into image_base */
    uint32_t bss_start;        /* VMA of .bss inside overlay */
    uint32_t bss_size;         /* Bytes of .bss to zero */
    uint32_t init_array_start; /* VMA of .init_array */
    uint32_t init_array_end;   /* VMA end of .init_array */
    uint32_t fini_array_start; /* VMA of .fini_array */
    uint32_t fini_array_end;   /* VMA end of .fini_array */
    uint32_t sdram_bss_start;  /* VMA of optional static .sdram_bss */
    uint32_t sdram_bss_size;   /* Bytes of optional static .sdram_bss to zero */
    uint32_t entry_fn_addr;    /* Address of perennis_plugin_entry (Thumb bit set on ARM) */
    uint32_t reserved;         /* Must be 0 */
} PerennisImageHeader;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(PerennisImageHeader) == 64u, "PerennisImageHeader must be 64 bytes");
#elif defined(__cplusplus)
static_assert(sizeof(PerennisImageHeader) == 64u, "PerennisImageHeader must be 64 bytes");
#endif

#ifdef __cplusplus
}
#endif

#endif /* PERENNIS_ABI_H */
