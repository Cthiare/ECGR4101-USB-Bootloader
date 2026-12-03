/**
 * flash_if.c - erase and program the app region (0x08010000+)
 * Owner: Eric Volotao
 */
 
#include "flash_if.h"
#include <string.h>

#define APP_START   0x08010000UL
#define APP_END     0x08100000UL

static uint32_t write_addr;   // where the next 8 bytes go
static uint8_t  dw_buf[8];    // bytes waiting to be written
static uint32_t dw_count;     // how many are in dw_buf


// ---- ChaCha20 decryption (Bonus A) ----
// Shared key, compiled in. Must match KEY in tools/firmware_sender.py
static const uint8_t KEY[32] = {
    0x14, 0x30, 0xAA, 0x36, 0x29, 0x3E, 0x07, 0x2D,
    0x80, 0x69, 0xBA, 0x33, 0xDB, 0x6D, 0x24, 0x8D,
    0x07, 0x57, 0xBB, 0xDD, 0x42, 0x13, 0x0F, 0xF6,
    0x98, 0x79, 0x37, 0x16, 0x5A, 0x71, 0xBF, 0xC4,
};

static uint32_t cc_state[16];
static uint8_t  cc_block[64];
static uint32_t cc_pos;       // next unused byte in cc_block

#define ROTL(v, n) (((v) << (n)) | ((v) >> (32 - (n))))
#define QR(a, b, c, d) \
    a += b; d ^= a; d = ROTL(d, 16); \
    c += d; b ^= c; b = ROTL(b, 12); \
    a += b; d ^= a; d = ROTL(d, 8);  \
    c += d; b ^= c; b = ROTL(b, 7);

// make the next 64 bytes of keystream
static void chacha_next_block(void)
{
    uint32_t x[16];

    memcpy(x, cc_state, sizeof(x));
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8],  x[12]);
        QR(x[1], x[5], x[9],  x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8],  x[13]);
        QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) {
        x[i] += cc_state[i];
    }
    memcpy(cc_block, x, sizeof(cc_block));   // MCU is little-endian, same as ChaCha
    cc_state[12]++;                          // block counter
    cc_pos = 0;
}

void FlashIF_StartDecrypt(const uint8_t nonce[12])
{
    cc_state[0] = 0x61707865UL;              // "expand 32-byte k"
    cc_state[1] = 0x3320646EUL;
    cc_state[2] = 0x79622D32UL;
    cc_state[3] = 0x6B206574UL;
    memcpy(&cc_state[4], KEY, 32);
    cc_state[12] = 0;                        // counter starts at 0
    memcpy(&cc_state[13], nonce, 12);
    cc_pos = 64;                             // block made on first use
}

static uint8_t decrypt_byte(uint8_t c)
{
    if (cc_pos == 64U) {
        chacha_next_block();
    }
    return c ^ cc_block[cc_pos++];
}
// end of ChaCha20 decryption block

// write the 8 bytes in dw_buf to flash and move on
static HAL_StatusTypeDef program_dw(void)
{
    uint64_t dword;

    if (write_addr + 8U > APP_END) {
        return HAL_ERROR;   // image too big
    }

    memcpy(&dword, dw_buf, 8);
    if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, write_addr, dword) != HAL_OK) {
        return HAL_ERROR;
    }

    write_addr += 8U;
    dw_count = 0;
    return HAL_OK;
}

HAL_StatusTypeDef FlashIF_EraseApp(void)
{
    FLASH_EraseInitTypeDef erase = {0};
    uint32_t page_err = 0;

    // start a fresh image
    write_addr = APP_START;
    dw_count = 0;

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);

    // bank 1: pages 32-255 (pages 0-31 are the bootloader)
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.Banks     = FLASH_BANK_1;
    erase.Page      = 32;
    erase.NbPages   = 224;
    if (HAL_FLASHEx_Erase(&erase, &page_err) != HAL_OK) {
        HAL_FLASH_Lock();
        return HAL_ERROR;
    }

    // bank 2: all 256 pages
    erase.Banks   = FLASH_BANK_2;
    erase.Page    = 0;
    erase.NbPages = 256;
    if (HAL_FLASHEx_Erase(&erase, &page_err) != HAL_OK) {
        HAL_FLASH_Lock();
        return HAL_ERROR;
    }

    return HAL_OK;   // left unlocked for FlashIF_Write
}



HAL_StatusTypeDef FlashIF_Write(const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        dw_buf[dw_count++] = decrypt_byte(data[i]);

        if (dw_count == 8U) {
            if (program_dw() != HAL_OK) {
                HAL_FLASH_Lock();
                return HAL_ERROR;
            }
        }
    }
    return HAL_OK;
}

HAL_StatusTypeDef FlashIF_Finish(void)
{
    HAL_StatusTypeDef status = HAL_OK;

    // pad the last partial double word with 0xFF (same as erased flash)
    if (dw_count > 0U) {
        while (dw_count < 8U) {
            dw_buf[dw_count++] = 0xFF;
        }
        status = program_dw();
    }

    HAL_FLASH_Lock();
    return status;
}

// standard CRC32, matches zlib.crc32 in Python
uint32_t FlashIF_Crc32(const uint8_t *p, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;

    for (uint32_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1U) ? (crc >> 1) ^ 0xEDB88320UL : (crc >> 1);
        }
    }
    return ~crc;
}

HAL_StatusTypeDef FlashIF_Verify(uint32_t len, uint32_t expected_crc)
{
    if (FlashIF_Crc32((const uint8_t *)APP_START, len) == expected_crc) {
        return HAL_OK;
    }

    // bad image: wipe its vector table so the bootloader refuses to jump
    FLASH_EraseInitTypeDef erase = {0};
    uint32_t page_err = 0;

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.Banks     = FLASH_BANK_1;
    erase.Page      = 32;
    erase.NbPages   = 1;
    HAL_FLASHEx_Erase(&erase, &page_err);
    HAL_FLASH_Lock();

    return HAL_ERROR;
}