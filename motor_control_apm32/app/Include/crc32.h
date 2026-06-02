#ifndef CRC32_H
#define CRC32_H

#include <stdint.h>

/**
 * @brief One-shot IEEE 802.3 CRC-32 (poly 0xEDB88320, init 0xFFFFFFFF,
 *        reflected, final XOR 0xFFFFFFFF) over a byte buffer.
 *
 * Used by the flash-storage records (calibration map, node id) to detect
 * corruption. The bootloader's firmware-over-CAN path uses its own incremental
 * @ref ota_crc32_update API (common/ota_protocol.h); that lives in a separate
 * binary with a different include tree, so it is intentionally not shared here.
 *
 * @param data   Pointer to the buffer to checksum.
 * @param length Number of bytes to process.
 * @return The CRC-32 of the buffer.
 */
uint32_t Crc32Compute(const void *data, uint32_t length);

#endif /* CRC32_H */
