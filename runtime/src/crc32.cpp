#include <perennis/runtime/crc32.h>

uint32_t perennis_crc32_init(void) {
    return 0xFFFFFFFFu;
}

uint32_t perennis_crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    if (!data) {
        return crc;
    }
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = -(crc & 1u);
            crc                 = (crc >> 1u) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

uint32_t perennis_crc32_final(uint32_t crc) {
    return ~crc;
}

uint32_t perennis_crc32(const uint8_t* data, size_t len) {
    return perennis_crc32_final(perennis_crc32_update(perennis_crc32_init(), data, len));
}
