#pragma once

#include <perennis/abi.h>
#include <perennis/format.h>
#include <perennis/memory_map.h>

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

enum class ValidationError : uint8_t {
    Ok = 0,
    TooSmall,
    BadMagic,
    UnsupportedFormatVersion,
    BadHeaderSize,
    IncompatibleAbi,
    HeaderCrcMismatch,
    UnsupportedTargetArch,
    InvalidMetadata,
    InvalidParamCount,
    InvalidOverlayBounds,
    InvalidEntryAddress,
    InvalidBssBounds,
    InvalidInitFiniArray,
    InvalidSdramBounds,
    ExceedsFastRamArena,
    ExceedsSdramArena,
    FileSizeMismatch,
    PayloadCrcMismatch,
    EmbeddedHeaderMismatch,
    DuplicatePluginId,
    InvalidDescriptorPointer,
    InvalidParamDescriptor,
};

const char* ValidationErrorToString(ValidationError err);

/** Memory layout bounds used when validating a .prx header and native descriptor */
struct OverlayLimits {
    uint32_t slot_base      = PERENNIS_PLUGIN_SLOT_BASE;
    uint32_t slot_size      = PERENNIS_PLUGIN_SLOT_SIZE;
    uint32_t fast_ram_size  = PERENNIS_PLUGIN_FAST_RAM_SIZE;
    uint32_t sdram_base     = PERENNIS_PLUGIN_SDRAM_BASE;
    uint32_t sdram_size     = PERENNIS_PLUGIN_SDRAM_SIZE;
    bool     require_thumb  = true;
};

/** Validates safe ASCII identifier for plugin_id (no path separators or traversal) */
bool IsValidPluginId(const char* id, size_t max_len = PERENNIS_PRX_ID_MAX);

/**
 * Validates the fixed 256-byte PRX header (including header_crc32 and all
 * memory/ABI bounds). If file_size > 0, also validates payload_offset + payload_size == file_size.
 */
ValidationError ValidatePrxHeader(const PerennisPrxHeader& hdr,
                                  uint32_t file_size = 0u,
                                  const OverlayLimits& limits = OverlayLimits{});

/**
 * Cross-checks the embedded PerennisImageHeader loaded at offset 0 of the
 * overlay against the validated PerennisPrxHeader.
 */
ValidationError ValidateEmbeddedImageHeader(const PerennisPrxHeader& prx_hdr,
                                            const PerennisImageHeader& img_hdr);

/**
 * Validates a plugin descriptor returned by perennis_plugin_entry().
 * Checks ABI major version, v1.0/v1.1 struct_size, safe plugin_id, duplicate
 * param IDs, finite parameter ranges/defaults, valid enum label arrays,
 * declared arena bounds, and (when native_bounds != nullptr) verifies all
 * descriptor/vtable pointers reside within the loaded overlay slot!
 */
ValidationError ValidatePluginDescriptor(const PerennisPluginDescriptor* desc,
                                         const OverlayLimits* native_bounds = nullptr);

/** Helper checking whether a descriptor supports ABI v1.1 on_action() */
inline bool DescriptorSupportsActions(const PerennisPluginDescriptor* desc) {
    return desc != nullptr &&
           desc->struct_size >= PERENNIS_DESCRIPTOR_SIZE_V1_1 &&
           desc->vtable.on_action != nullptr;
}

} // namespace perennis::runtime
