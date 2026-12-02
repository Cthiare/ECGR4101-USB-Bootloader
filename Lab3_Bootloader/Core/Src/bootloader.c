/**
 * bootloader.c - STUB. Person 2 replaces this file on the `usb-receive` branch.
 * Exists so main.c builds and Person 1 can test the button jump right away.
 */
#include "bootloader.h"
#include "flash_if.h"
#include "usbd_cdc_if.h"

#define MAGIC_LEN 4U
#define CHUNK_SIZE 256U
#define APP_MAX_SIZE (960UL * 1024UL)
#define RX_TIMEOUT_MS 5000U

static const uint8_t MAGIC[MAGIC_LEN] = {'B', 'O', 'O', 'T'};
static uint8_t reply_R = 'R';
static uint8_t reply_A = 'A';
static uint8_t reply_D = 'D';
static uint8_t reply_E = 'E';

#define RX_BUF_SIZE 2048U
#define RX_BUF_MASK (RX_BUF_SIZE - 1U)

static uint8_t rx_buf[RX_BUF_SIZE];
static volatile uint32_t rx_head;      // write index
static volatile uint32_t rx_tail;      // read index
static volatile bool     rx_overflow;

typedef enum{ST_IDLE, ST_GOT_MAGIC, ST_GOT_LENGTH, ST_ERASING, ST_RECEIVING, ST_DONE} bl_state_t;

static volatile bl_state_t state;
static uint32_t magic_idx;
static uint8_t  len_bytes[4];
static uint32_t len_idx;
static uint32_t image_len;
static uint32_t bytes_received;
static uint32_t chunk_bytes;
static uint32_t last_rx_tick;

static bool rx_pop(uint8_t *out) {
    uint32_t tail = rx_tail;
    if (tail == rx_head) {
        return false;
    }
    *out = rx_buf[tail & RX_BUF_MASK];
    __DMB();
    rx_tail = tail + 1U;
    return true;
}

static void rx_flush(void) {
    rx_tail = rx_head;
    rx_overflow = false;
}

static void send_reply(uint8_t *b) {
    uint32_t start = HAL_GetTick();
    while (CDC_Transmit_FS(b, 1) == USBD_BUSY) {
        if ((HAL_GetTick() - start) > 100U) {
            break;
        }
    }
}

static void reset_state(void) {
    state          = ST_IDLE;
    magic_idx      = 0;
    len_idx        = 0;
    image_len      = 0;
    bytes_received = 0;
    chunk_bytes    = 0;
}

static void fail(void) {
    HAL_FLASH_Lock();
    send_reply(&reply_E);
    rx_flush();
    reset_state();
}

static bool timed_out(void) {
    return (HAL_GetTick() - last_rx_tick) > RX_TIMEOUT_MS;
}




void Bootloader_Init(void) {
    rx_head = 0;
    rx_tail = 0;
    rx_overflow = false;
    reset_state();
}

void Bootloader_Process(void)
{
    /* TODO (Person 2): IDLE -> GOT_MAGIC -> GOT_LENGTH -> ERASING -> RECEIVING -> DONE */
}

void Bootloader_RxBytes(const uint8_t *data, uint32_t len) {
    /* TODO (Person 2): push bytes into ring buffer */
    for (uint32_t i = 0; i < len; i++) {
        uint32_t head = rx_head;
        if ((head - rx_tail) >= RX_BUF_SIZE) {
            rx_overflow = true;    /* Process() reports 'E' */
            return;
        }
        rx_buf[head & RX_BUF_MASK] = data[i];
        __DMB();                   /* byte must land before head moves */
        rx_head = head + 1U;
    }
}

bool Bootloader_IsBusy(void)
{
    bl_state_t s = state;
    return (s != ST_IDLE) && (s != ST_DONE);
}
