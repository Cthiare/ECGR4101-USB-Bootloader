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
        dw_buf[dw_count++] = data[i];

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
static uint32_t crc32_calc(const uint8_t *p, uint32_t len)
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
    if (crc32_calc((const uint8_t *)APP_START, len) == expected_crc) {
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