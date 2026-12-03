/**
 * flash_if.h - Application flash erase/program interface (Requirement 2)
 * Owner: Eric Volotao
 *
 * DO NOT change these signatures without telling the team - Person 2's
 * bootloader.c calls them.
 */
#ifndef FLASH_IF_H
#define FLASH_IF_H

#include "main.h"
#include <stdint.h>

/* Erase application region: Bank 1 pages 32-255 and Bank 2 pages 0-255.
 * Takes ~10 s. Leaves the write pointer at 0x08010000. */
HAL_StatusTypeDef FlashIF_EraseApp(void);

/* Set up ChaCha20 with this update's 12-byte nonce. Call before the first Write. */
void FlashIF_StartDecrypt(const uint8_t nonce[12]);

/* Append len bytes to the image. Buffers into 8-byte double words and
 * programs each one as soon as it is full. */
HAL_StatusTypeDef FlashIF_Write(const uint8_t *data, uint32_t len);

/* Pad any leftover (<8) bytes with 0xFF, program them, and lock flash. */
HAL_StatusTypeDef FlashIF_Finish(void);

/* CRC32 of the written image (same as Python's zlib.crc32).
 * On mismatch, erases the app's first page so it won't be launched. */
HAL_StatusTypeDef FlashIF_Verify(uint32_t len, uint32_t expected_crc);

/* CRC32 of any buffer, same as zlib.crc32. Used for each chunk too. */
uint32_t FlashIF_Crc32(const uint8_t *p, uint32_t len);

#endif /* FLASH_IF_H */
