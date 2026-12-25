#include <perennis/runtime/container.hpp>
#include <perennis/runtime/crc32.h>

#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>

using namespace perennis::runtime;

namespace {

PerennisPrxHeader MakeValidHeader() {
    PerennisPrxHeader h{};
    h.magic             = PERENNIS_PRX_MAGIC;
    h.format_version    = PERENNIS_PRX_FORMAT_VERSION;
    h.header_size       = PERENNIS_PRX_HEADER_SIZE;
    h.abi_version       = PERENNIS_ABI_VERSION;
    h.target_arch       = PERENNIS_ARCH_CORTEX_M7_FPV5_D16;
    h.target_flags      = PERENNIS_TARGET_FLAG_FIXED_OVERLAY | PERENNIS_TARGET_FLAG_HARD_FLOAT | PERENNIS_TARGET_FLAG_THUMB2;
    std::strcpy(h.plugin_id, "perennis.test");
    std::strcpy(h.name, "Test Plugin");
    std::strcpy(h.author, "Perennis");
    std::strcpy(h.version_str, "1.0.0");
    h.category          = PERENNIS_CAT_UTILITY;
    h.audio_io_caps     = PERENNIS_IO_STEREO;
    h.plugin_flags      = PERENNIS_PLUGIN_FLAG_NONE;
    h.param_count       = 2u;
    h.load_address      = PERENNIS_PLUGIN_SLOT_BASE;
    h.entry_address     = PERENNIS_PLUGIN_SLOT_BASE + sizeof(PerennisImageHeader) + 1u; // Thumb bit set
    h.payload_offset    = PERENNIS_PRX_HEADER_SIZE;
    h.payload_size      = 4096u;
    h.bss_address       = PERENNIS_PLUGIN_SLOT_BASE + 4096u;
    h.bss_size          = 1024u;
    h.init_array_start  = PERENNIS_PLUGIN_SLOT_BASE + 256u;
    h.init_array_end    = PERENNIS_PLUGIN_SLOT_BASE + 260u;
    h.fini_array_start  = PERENNIS_PLUGIN_SLOT_BASE + 260u;
    h.fini_array_end    = PERENNIS_PLUGIN_SLOT_BASE + 260u;
    h.sdram_bss_address = PERENNIS_PLUGIN_SDRAM_BASE;
    h.sdram_bss_size    = 4096u;
    h.required_fast_ram = 2048u;
    h.required_sdram    = 1024u * 1024u;
    h.payload_crc32     = 0xDEADBEEFu;
    h.header_crc32      = perennis_crc32(reinterpret_cast<const uint8_t*>(&h), offsetof(PerennisPrxHeader, header_crc32));
    return h;
}

void Rehash(PerennisPrxHeader& h) {
    h.header_crc32 = perennis_crc32(reinterpret_cast<const uint8_t*>(&h), offsetof(PerennisPrxHeader, header_crc32));
}

} // namespace

int main() {
    // 1. Standard IEEE 802.3 CRC32 check vector: "123456789" -> 0xCBF43926
    const char* vec = "123456789";
    const uint32_t crc = perennis_crc32(reinterpret_cast<const uint8_t*>(vec), 9u);
    assert(crc == 0xCBF43926u);

    // Streaming CRC32 equivalence
    uint32_t s = perennis_crc32_init();
    s = perennis_crc32_update(s, reinterpret_cast<const uint8_t*>(vec), 4u);
    s = perennis_crc32_update(s, reinterpret_cast<const uint8_t*>(vec + 4), 5u);
    assert(perennis_crc32_final(s) == 0xCBF43926u);

    // 2. Valid PRX header
    PerennisPrxHeader hdr = MakeValidHeader();
    assert(ValidatePrxHeader(hdr, PERENNIS_PRX_HEADER_SIZE + hdr.payload_size) == ValidationError::Ok);

    // 3. Header CRC corruption
    {
        PerennisPrxHeader bad = hdr;
        bad.name[0] ^= 0x01;
        assert(ValidatePrxHeader(bad) == ValidationError::HeaderCrcMismatch);
    }

    // 4. Wrong magic
    {
        PerennisPrxHeader bad = hdr;
        bad.magic = 0x12345678u;
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::BadMagic);
    }

    // 5. Incompatible ABI major version
    {
        PerennisPrxHeader bad = hdr;
        bad.abi_version = PERENNIS_MAKE_ABI_VERSION(2u, 0u);
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::IncompatibleAbi);
    }

    // 6. Missing Thumb bit on entry point
    {
        PerennisPrxHeader bad = hdr;
        bad.entry_address &= ~1u;
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::InvalidEntryAddress);
    }

    // 7. Entry address out of loaded payload range
    {
        PerennisPrxHeader bad = hdr;
        bad.entry_address = PERENNIS_PLUGIN_SLOT_BASE + hdr.payload_size + 1u;
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::InvalidEntryAddress);
    }

    // 8. BSS overflowing 256 KB overlay slot
    {
        PerennisPrxHeader bad = hdr;
        bad.bss_size = PERENNIS_PLUGIN_SLOT_SIZE;
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::InvalidBssBounds);
    }

    // 9. SDRAM requirement exceeding 60 MB pool
    {
        PerennisPrxHeader bad = hdr;
        bad.required_sdram = PERENNIS_PLUGIN_SDRAM_SIZE;
        Rehash(bad);
        assert(ValidatePrxHeader(bad) == ValidationError::ExceedsSdramArena);
    }

    // 10. File size mismatch
    assert(ValidatePrxHeader(hdr, PERENNIS_PRX_HEADER_SIZE + hdr.payload_size - 4u) == ValidationError::FileSizeMismatch);

    // 11. Embedded image header cross-check
    PerennisImageHeader ihdr{};
    ihdr.magic            = PERENNIS_IMAGE_HEADER_MAGIC;
    ihdr.abi_version      = hdr.abi_version;
    ihdr.struct_size      = sizeof(PerennisImageHeader);
    ihdr.image_base       = hdr.load_address;
    ihdr.image_load_size  = hdr.payload_size;
    ihdr.bss_start        = hdr.bss_address;
    ihdr.bss_size         = hdr.bss_size;
    ihdr.init_array_start = hdr.init_array_start;
    ihdr.init_array_end   = hdr.init_array_end;
    ihdr.fini_array_start = hdr.fini_array_start;
    ihdr.fini_array_end   = hdr.fini_array_end;
    ihdr.sdram_bss_start  = hdr.sdram_bss_address;
    ihdr.sdram_bss_size   = hdr.sdram_bss_size;
    ihdr.entry_fn_addr    = hdr.entry_address;
    assert(ValidateEmbeddedImageHeader(hdr, ihdr) == ValidationError::Ok);

    ihdr.entry_fn_addr += 4u;
    assert(ValidateEmbeddedImageHeader(hdr, ihdr) == ValidationError::EmbeddedHeaderMismatch);

    std::printf("test_container_and_crc: PASS\n");
    return 0;
}
