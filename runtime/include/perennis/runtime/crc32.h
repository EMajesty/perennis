#ifndef PERENNIS_RUNTIME_CRC32_H
#define PERENNIS_RUNTIME_CRC32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t perennis_crc32_init(void);
uint32_t perennis_crc32_update(uint32_t crc, const uint8_t* data, size_t len);
uint32_t perennis_crc32_final(uint32_t crc);
uint32_t perennis_crc32(const uint8_t* data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* PERENNIS_RUNTIME_CRC32_H */
