/**
 * flash_if.c - STUB. Person 3 replaces this file on the `flash-driver` branch.
 * Exists so the bootloader builds and Person 2 can test the USB path first.
 */
#include "flash_if.h"
#include <string.h>

#define APP_START   0x08010000UL
#define FLASH_END   0x08100000UL

static uint32_t write_addr;   // where the next 8 bytes go
static uint8_t  dw_buf[8];    // bytes waiting to be written
static uint32_t dw_count;     // how many are in dw_buf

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
    (void)data;
    (void)len;
    return HAL_OK;   /* TODO (Person 3): double-word buffering + HAL_FLASH_Program */
}

HAL_StatusTypeDef FlashIF_Finish(void)
{
    return HAL_OK;   /* TODO (Person 3): pad with 0xFF, write last double word, lock */
}
