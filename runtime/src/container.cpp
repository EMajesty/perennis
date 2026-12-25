#include <perennis/runtime/container.hpp>
#include <perennis/runtime/crc32.h>

#include <cmath>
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

bool PtrInOverlay(const void* ptr, const OverlayLimits& lim, size_t min_bytes = 1u) {
    if (!ptr) {
        return false;
    }
    const uintptr_t addr       = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t base       = static_cast<uintptr_t>(lim.slot_base);
    const uintptr_t end        = base + static_cast<uintptr_t>(lim.slot_size);
    return addr >= base && min_bytes <= (end - addr);
}

bool CodePtrInOverlay(uintptr_t addr, const OverlayLimits& lim) {
    if (addr == 0u) {
        return false;
    }
    if (lim.require_thumb && ((addr & 1u) == 0u)) {
        return false;
    }
    const uintptr_t aligned = addr & ~static_cast<uintptr_t>(1u);
    const uintptr_t base    = static_cast<uintptr_t>(lim.slot_base) + sizeof(PerennisImageHeader);
    const uintptr_t end     = static_cast<uintptr_t>(lim.slot_base) + static_cast<uintptr_t>(lim.slot_size);
    return aligned >= base && aligned < end;
}

} // namespace

bool IsValidPluginId(const char* id, size_t max_len) {
    if (!id || max_len < 2u || id[0] == '\0' || id[0] == '.') {
        return false;
    }
    size_t len       = 0u;
    char   prev_char = '\0';
    while (len < max_len && id[len] != '\0') {
        const char c = id[len];
        const bool ok = (c >= 'a' && c <= 'z') ||
                        (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') ||
                        c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
        if (c == '.' && prev_char == '.') {
            return false; // Reject path traversal ".."
        }
        prev_char = c;
        ++len;
    }
    return len > 0u && len < max_len && id[len] == '\0';
}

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
        case ValidationError::DuplicatePluginId:        return "duplicate plugin_id";
        case ValidationError::InvalidDescriptorPointer: return "descriptor or vtable pointer outside overlay";
        case ValidationError::InvalidParamDescriptor:   return "malformed parameter descriptor";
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
    if (!IsValidPluginId(hdr.plugin_id, sizeof(hdr.plugin_id)) ||
        !IsNulTerminatedNonEmpty(hdr.name, sizeof(hdr.name))) {
        return ValidationError::InvalidMetadata;
    }
    if (hdr.category >= PERENNIS_CAT_COUNT) {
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

ValidationError ValidatePluginDescriptor(const PerennisPluginDescriptor* desc,
                                         const OverlayLimits* native_bounds) {
    if (!desc) {
        return ValidationError::InvalidDescriptorPointer;
    }
    if (native_bounds && !PtrInOverlay(desc, *native_bounds, PERENNIS_DESCRIPTOR_SIZE_V1_0)) {
        return ValidationError::InvalidDescriptorPointer;
    }
    if (PERENNIS_ABI_GET_MAJOR(desc->abi_version) != PERENNIS_ABI_MAJOR) {
        return ValidationError::IncompatibleAbi;
    }
    if (desc->struct_size < PERENNIS_DESCRIPTOR_SIZE_V1_0) {
        return ValidationError::BadHeaderSize;
    }
    if (native_bounds && !PtrInOverlay(desc, *native_bounds, desc->struct_size)) {
        return ValidationError::InvalidDescriptorPointer;
    }
    if (native_bounds) {
        if (!PtrInOverlay(desc->plugin_id, *native_bounds) || !PtrInOverlay(desc->name, *native_bounds)) {
            return ValidationError::InvalidDescriptorPointer;
        }
    }
    if (!IsValidPluginId(desc->plugin_id, PERENNIS_PRX_ID_MAX) ||
        !desc->name || desc->name[0] == '\0') {
        return ValidationError::InvalidMetadata;
    }
    if (desc->category >= PERENNIS_CAT_COUNT) {
        return ValidationError::InvalidMetadata;
    }
    if (desc->param_count > PERENNIS_MAX_PARAMS) {
        return ValidationError::InvalidParamCount;
    }
    if (desc->param_count > 0u && !desc->params) {
        return ValidationError::InvalidParamCount;
    }
    if (native_bounds && desc->param_count > 0u &&
        !PtrInOverlay(desc->params, *native_bounds, sizeof(PerennisParamDesc) * desc->param_count)) {
        return ValidationError::InvalidDescriptorPointer;
    }
    if (native_bounds) {
        if (desc->min_fast_ram_bytes > native_bounds->fast_ram_size) {
            return ValidationError::ExceedsFastRamArena;
        }
        if (desc->min_sdram_bytes > native_bounds->sdram_size) {
            return ValidationError::ExceedsSdramArena;
        }
    }

    // Required vtable hooks
    if (!desc->vtable.create || !desc->vtable.destroy || !desc->vtable.activate ||
        !desc->vtable.deactivate || !desc->vtable.reset || !desc->vtable.set_parameter ||
        !desc->vtable.get_parameter || !desc->vtable.process) {
        return ValidationError::InvalidDescriptorPointer;
    }

    if (native_bounds) {
        const uintptr_t required_fns[] = {
            reinterpret_cast<uintptr_t>(desc->vtable.create),
            reinterpret_cast<uintptr_t>(desc->vtable.destroy),
            reinterpret_cast<uintptr_t>(desc->vtable.activate),
            reinterpret_cast<uintptr_t>(desc->vtable.deactivate),
            reinterpret_cast<uintptr_t>(desc->vtable.reset),
            reinterpret_cast<uintptr_t>(desc->vtable.set_parameter),
            reinterpret_cast<uintptr_t>(desc->vtable.get_parameter),
            reinterpret_cast<uintptr_t>(desc->vtable.process),
        };
        for (uintptr_t fn : required_fns) {
            if (!CodePtrInOverlay(fn, *native_bounds)) {
                return ValidationError::InvalidDescriptorPointer;
            }
        }
        if (desc->vtable.process_background &&
            !CodePtrInOverlay(reinterpret_cast<uintptr_t>(desc->vtable.process_background), *native_bounds)) {
            return ValidationError::InvalidDescriptorPointer;
        }
        if (desc->vtable.get_status_leds &&
            !CodePtrInOverlay(reinterpret_cast<uintptr_t>(desc->vtable.get_status_leds), *native_bounds)) {
            return ValidationError::InvalidDescriptorPointer;
        }
        if (desc->struct_size >= PERENNIS_DESCRIPTOR_SIZE_V1_1 && desc->vtable.on_action &&
            !CodePtrInOverlay(reinterpret_cast<uintptr_t>(desc->vtable.on_action), *native_bounds)) {
            return ValidationError::InvalidDescriptorPointer;
        }
    }

    // Validate each parameter descriptor & reject duplicate IDs
    for (uint32_t i = 0; i < desc->param_count; ++i) {
        const PerennisParamDesc& p = desc->params[i];
        if (native_bounds && !PtrInOverlay(p.name, *native_bounds)) {
            return ValidationError::InvalidDescriptorPointer;
        }
        if (!p.name || p.name[0] == '\0') {
            return ValidationError::InvalidParamDescriptor;
        }
        if (!std::isfinite(p.min_value) || !std::isfinite(p.max_value) ||
            !std::isfinite(p.default_value) || !std::isfinite(p.step)) {
            return ValidationError::InvalidParamDescriptor;
        }
        if (p.max_value < p.min_value || p.step < 0.0f) {
            return ValidationError::InvalidParamDescriptor;
        }
        if (p.default_value < p.min_value || p.default_value > p.max_value) {
            return ValidationError::InvalidParamDescriptor;
        }
        if (p.type > PERENNIS_PARAM_TRIGGER || p.curve > PERENNIS_CURVE_BIPOLAR) {
            return ValidationError::InvalidParamDescriptor;
        }
        if (p.type == PERENNIS_PARAM_ENUM) {
            if (p.enum_count == 0u || p.enum_count > PERENNIS_MAX_ENUM_LABELS || !p.enum_labels) {
                return ValidationError::InvalidParamDescriptor;
            }
            if (native_bounds && !PtrInOverlay(p.enum_labels, *native_bounds, sizeof(const char*) * p.enum_count)) {
                return ValidationError::InvalidDescriptorPointer;
            }
            for (uint32_t e = 0; e < p.enum_count; ++e) {
                if (!p.enum_labels[e] || p.enum_labels[e][0] == '\0') {
                    return ValidationError::InvalidParamDescriptor;
                }
            }
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (desc->params[j].id == p.id) {
                return ValidationError::InvalidParamDescriptor;
            }
        }
    }

    return ValidationError::Ok;
}

} // namespace perennis::runtime
