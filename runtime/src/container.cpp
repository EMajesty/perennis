#include <perennis/runtime/container.hpp>
#include <perennis/runtime/crc32.h>

#include <cstddef>
#include <cstring>

namespace perennis::runtime {

namespace {

bool IsNulTerminatedNonEmpty(const char* buf, size_t cap) {
    if (!buf || cap == 0u || buf[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < cap; ++i) {
        if (buf[i] == '\0') {
            return true;
        }
    }
    return false;
}

bool RangeFitsIn(uint32_t start, uint32_t size, uint32_t region_start, uint32_t region_size) {
    if (size == 0u) {
        return true;
    }
    const uint64_t end        = static_cast<uint64_t>(start) + static_cast<uint64_t>(size);
    const uint64_t region_end = static_cast<uint64_t>(region_start) + static_cast<uint64_t>(region_size);
    return static_cast<uint64_t>(start) >= static_cast<uint64_t>(region_start) && end <= region_end;
}

} // namespace

const char* ValidationErrorToString(ValidationError err) {
    switch (err) {
        case ValidationError::Ok:                       return "ok";
        case ValidationError::TooSmall:                 return "file too small";
        case ValidationError::BadMagic:                 return "bad magic";
        case ValidationError::UnsupportedFormatVersion: return "unsupported format version";
        case ValidationError::BadHeaderSize:            return "bad header size";
        case ValidationError::IncompatibleAbi:          return "incompatible ABI version";
        case ValidationError::HeaderCrcMismatch:        return "header CRC32 mismatch";
        case ValidationError::UnsupportedTargetArch:    return "unsupported target architecture";
        case ValidationError::InvalidMetadata:          return "invalid metadata strings";
        case ValidationError::InvalidParamCount:        return "invalid parameter count";
        case ValidationError::InvalidOverlayBounds:     return "payload exceeds plugin overlay bounds";
        case ValidationError::InvalidEntryAddress:      return "invalid entry point address";
        case ValidationError::InvalidBssBounds:         return "invalid BSS bounds";
        case ValidationError::InvalidInitFiniArray:     return "invalid init/fini array bounds";
        case ValidationError::InvalidSdramBounds:       return "invalid SDRAM BSS bounds";
        case ValidationError::ExceedsFastRamArena:      return "fast RAM requirement exceeds host arena";
        case ValidationError::ExceedsSdramArena:        return "SDRAM requirement exceeds host arena";
        case ValidationError::FileSizeMismatch:         return "file size does not match header";
        case ValidationError::PayloadCrcMismatch:       return "payload CRC32 mismatch";
        case ValidationError::EmbeddedHeaderMismatch:   return "embedded image header mismatch";
    }
    return "unknown validation error";
}

ValidationError ValidatePrxHeader(const PerennisPrxHeader& hdr,
                                  uint32_t file_size,
                                  const OverlayLimits& limits) {
    if (hdr.magic != PERENNIS_PRX_MAGIC) {
        return ValidationError::BadMagic;
    }
    if (hdr.format_version != PERENNIS_PRX_FORMAT_VERSION) {
        return ValidationError::UnsupportedFormatVersion;
    }
    if (hdr.header_size != PERENNIS_PRX_HEADER_SIZE) {
        return ValidationError::BadHeaderSize;
    }

    const uint32_t computed_crc =
        perennis_crc32(reinterpret_cast<const uint8_t*>(&hdr), offsetof(PerennisPrxHeader, header_crc32));
    if (computed_crc != hdr.header_crc32) {
        return ValidationError::HeaderCrcMismatch;
    }

    if (PERENNIS_ABI_GET_MAJOR(hdr.abi_version) != PERENNIS_ABI_MAJOR) {
        return ValidationError::IncompatibleAbi;
    }
    if (hdr.target_arch != PERENNIS_ARCH_CORTEX_M7_FPV5_D16) {
        return ValidationError::UnsupportedTargetArch;
    }
    if (!IsNulTerminatedNonEmpty(hdr.plugin_id, sizeof(hdr.plugin_id)) ||
        !IsNulTerminatedNonEmpty(hdr.name, sizeof(hdr.name))) {
        return ValidationError::InvalidMetadata;
    }
    if (hdr.param_count > PERENNIS_MAX_PARAMS) {
        return ValidationError::InvalidParamCount;
    }
    if (hdr.payload_offset != PERENNIS_PRX_HEADER_SIZE ||
        hdr.payload_size < sizeof(PerennisImageHeader)) {
        return ValidationError::InvalidOverlayBounds;
    }
    if (file_size > 0u) {
        const uint64_t expected_size =
            static_cast<uint64_t>(hdr.payload_offset) + static_cast<uint64_t>(hdr.payload_size);
        if (expected_size != static_cast<uint64_t>(file_size)) {
            return ValidationError::FileSizeMismatch;
        }
    }

    if (hdr.load_address != limits.slot_base ||
        !RangeFitsIn(hdr.load_address, hdr.payload_size, limits.slot_base, limits.slot_size)) {
        return ValidationError::InvalidOverlayBounds;
    }

    const uint32_t load_end = hdr.load_address + hdr.payload_size;
    if (limits.require_thumb && ((hdr.entry_address & 1u) == 0u)) {
        return ValidationError::InvalidEntryAddress;
    }
    const uint32_t entry_aligned = hdr.entry_address & ~1u;
    if (entry_aligned < hdr.load_address + sizeof(PerennisImageHeader) || entry_aligned >= load_end) {
        return ValidationError::InvalidEntryAddress;
    }

    if (hdr.bss_size > 0u) {
        if (hdr.bss_address < load_end ||
            !RangeFitsIn(hdr.bss_address, hdr.bss_size, limits.slot_base, limits.slot_size)) {
            return ValidationError::InvalidBssBounds;
        }
    }

    auto check_array = [&](uint32_t start, uint32_t end) -> bool {
        if (end < start || ((end - start) & 3u) != 0u) {
            return false;
        }
        if (end > start) {
            if (start < hdr.load_address || end > load_end) {
                return false;
            }
        }
        return true;
    };
    if (!check_array(hdr.init_array_start, hdr.init_array_end) ||
        !check_array(hdr.fini_array_start, hdr.fini_array_end)) {
        return ValidationError::InvalidInitFiniArray;
    }

    if (hdr.sdram_bss_size > 0u) {
        if (!RangeFitsIn(hdr.sdram_bss_address, hdr.sdram_bss_size, limits.sdram_base, limits.sdram_size)) {
            return ValidationError::InvalidSdramBounds;
        }
    }
    if (hdr.required_fast_ram > limits.fast_ram_size) {
        return ValidationError::ExceedsFastRamArena;
    }
    const uint64_t total_sdram =
        static_cast<uint64_t>(hdr.sdram_bss_size) + static_cast<uint64_t>(hdr.required_sdram);
    if (total_sdram > static_cast<uint64_t>(limits.sdram_size)) {
        return ValidationError::ExceedsSdramArena;
    }

    return ValidationError::Ok;
}

ValidationError ValidateEmbeddedImageHeader(const PerennisPrxHeader& prx_hdr,
                                            const PerennisImageHeader& img_hdr) {
    if (img_hdr.magic != PERENNIS_IMAGE_HEADER_MAGIC ||
        img_hdr.struct_size != sizeof(PerennisImageHeader) ||
        img_hdr.abi_version != prx_hdr.abi_version ||
        img_hdr.image_base != prx_hdr.load_address ||
        img_hdr.image_load_size != prx_hdr.payload_size ||
        img_hdr.entry_fn_addr != prx_hdr.entry_address ||
        img_hdr.bss_start != prx_hdr.bss_address ||
        img_hdr.bss_size != prx_hdr.bss_size ||
        img_hdr.init_array_start != prx_hdr.init_array_start ||
        img_hdr.init_array_end != prx_hdr.init_array_end ||
        img_hdr.fini_array_start != prx_hdr.fini_array_start ||
        img_hdr.fini_array_end != prx_hdr.fini_array_end ||
        img_hdr.sdram_bss_size != prx_hdr.sdram_bss_size) {
        return ValidationError::EmbeddedHeaderMismatch;
    }
    if (img_hdr.sdram_bss_size > 0u && img_hdr.sdram_bss_start != prx_hdr.sdram_bss_address) {
        return ValidationError::EmbeddedHeaderMismatch;
    }
    return ValidationError::Ok;
}

ValidationError ValidatePluginDescriptor(const PerennisPluginDescriptor* desc) {
    if (!desc) {
        return ValidationError::InvalidMetadata;
    }
    if (PERENNIS_ABI_GET_MAJOR(desc->abi_version) != PERENNIS_ABI_MAJOR) {
        return ValidationError::IncompatibleAbi;
    }
    if (desc->struct_size < sizeof(PerennisPluginDescriptor)) {
        return ValidationError::BadHeaderSize;
    }
    if (!desc->plugin_id || desc->plugin_id[0] == '\0' || !desc->name || desc->name[0] == '\0') {
        return ValidationError::InvalidMetadata;
    }
    if (desc->param_count > PERENNIS_MAX_PARAMS) {
        return ValidationError::InvalidParamCount;
    }
    if (desc->param_count > 0u && !desc->params) {
        return ValidationError::InvalidParamCount;
    }
    if (!desc->vtable.create || !desc->vtable.destroy || !desc->vtable.activate ||
        !desc->vtable.deactivate || !desc->vtable.reset || !desc->vtable.set_parameter ||
        !desc->vtable.get_parameter || !desc->vtable.process) {
        return ValidationError::InvalidMetadata;
    }
    for (uint32_t i = 0; i < desc->param_count; ++i) {
        const PerennisParamDesc& p = desc->params[i];
        if (!p.name || p.name[0] == '\0') {
            return ValidationError::InvalidMetadata;
        }
        if (p.max_value < p.min_value) {
            return ValidationError::InvalidMetadata;
        }
        if (p.type == PERENNIS_PARAM_ENUM && (p.enum_count == 0u || p.enum_count > PERENNIS_MAX_ENUM_LABELS)) {
            return ValidationError::InvalidMetadata;
        }
    }
    return ValidationError::Ok;
}

} // namespace perennis::runtime
