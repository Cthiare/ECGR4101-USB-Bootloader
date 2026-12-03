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
static uint8_t reply_N = 'N';

// chunk frame: seq(1) | len(2, LE) | data(len) | crc32(4, LE)
#define FRAME_HDR    3U
#define FRAME_MAX    (FRAME_HDR + CHUNK_SIZE + 4U)
#define FRAME_GAP_MS 300U   // a frame stalled this long is incomplete, ask again

#define RX_BUF_SIZE 2048U
#define RX_BUF_MASK (RX_BUF_SIZE - 1U)

static uint8_t rx_buf[RX_BUF_SIZE];
static volatile uint32_t rx_head;      // write index
static volatile uint32_t rx_tail;      // read index
static volatile bool     rx_overflow;

typedef enum{ST_IDLE, ST_GOT_MAGIC, ST_GOT_LENGTH, ST_ERASING, ST_RECEIVING, ST_DONE} bl_state_t;

static volatile bl_state_t state;
static uint32_t magic_idx;
static uint8_t  len_bytes[20];          // length + CRC + nonce
static uint32_t len_idx;
static uint32_t image_len;
static uint32_t image_crc;              // image CRC
static uint32_t bytes_received;
static uint32_t last_rx_tick;
static uint8_t  frame[FRAME_MAX];
static uint32_t frame_fill;
static uint8_t  expect_seq;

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
    frame_fill     = 0;
    expect_seq     = 0;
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

// bytes the current frame needs in total (header first, then the rest)
static uint32_t frame_need(void) {
    if (frame_fill < FRAME_HDR) {
        return FRAME_HDR;
    }
    return FRAME_HDR + (frame[1] | ((uint32_t)frame[2] << 8)) + 4U;
}

// throw away a bad or incomplete frame and ask the PC to resend it
static void nak(void) {
    frame_fill = 0;
    rx_flush();
    send_reply(&reply_N);
}

// a full frame arrived. Returns false once the transfer is over (done or failed)
static bool handle_frame(void) {
    uint8_t  seq  = frame[0];
    uint32_t len  = frame[1] | ((uint32_t)frame[2] << 8);
    const uint8_t *data = &frame[FRAME_HDR];
    const uint8_t *c    = &frame[FRAME_HDR + len];
    uint32_t crc  = c[0] | ((uint32_t)c[1] << 8) | ((uint32_t)c[2] << 16) | ((uint32_t)c[3] << 24);

    frame_fill = 0;

    if (FlashIF_Crc32(data, len) != crc) {   // corrupted on the way
        nak();
        return true;
    }
    if ((bytes_received > 0U) && (seq == (uint8_t)(expect_seq - 1U))) {
        send_reply(&reply_A);                // our 'A' got lost, already written
        return true;
    }
    if ((seq != expect_seq) || (len > image_len - bytes_received)) {
        fail();                              // out of order, can't recover
        return false;
    }

    if (FlashIF_Write(data, len) != HAL_OK) {
        fail();
        return false;
    }
    bytes_received += len;
    expect_seq++;

    if (bytes_received == image_len) {
        if ((FlashIF_Finish() != HAL_OK) || (FlashIF_Verify(image_len, image_crc) != HAL_OK)) {
            fail();                          // bad image CRC, app page wiped
            return false;
        }
        send_reply(&reply_A);
        send_reply(&reply_D);
        state = ST_DONE;
        return false;
    }
    send_reply(&reply_A);
    return true;
}

void Bootloader_Init(void) {
    rx_head = 0;
    rx_tail = 0;
    rx_overflow = false;
    reset_state();
}

void Bootloader_Process(void)
{
    uint8_t b;

    if (rx_overflow) {
        fail();
        return;
    }

    switch (state) {
        case ST_IDLE:
        case ST_DONE: // scan for "BOOT." A DONE board can accept another update
            while (rx_pop(&b)) {
                if (b == MAGIC[magic_idx]) {
                    if (++magic_idx == MAGIC_LEN) {
                        magic_idx = 0;
                        len_idx = 0;
                        last_rx_tick = HAL_GetTick();
                        state = ST_GOT_MAGIC;
                        break;
                    }
                } else {
                    magic_idx = (b == MAGIC[0]) ? 1U: 0U;
                }
            }
            break;

        case ST_GOT_MAGIC:
            while((len_idx < 20U) && rx_pop(&b)) {
                len_bytes[len_idx++] = b;
                last_rx_tick = HAL_GetTick();
            }
            if (len_idx == 20U) {
                FlashIF_StartDecrypt(&len_bytes[8]);  // initialize decryption
                image_len = (uint32_t)len_bytes[0]
                      | ((uint32_t)len_bytes[1] << 8)
                      | ((uint32_t)len_bytes[2] << 16)
                      | ((uint32_t)len_bytes[3] << 24);
                                image_crc = (uint32_t)len_bytes[4]
                      | ((uint32_t)len_bytes[5] << 8)
                      | ((uint32_t)len_bytes[6] << 16)
                      | ((uint32_t)len_bytes[7] << 24);
                FlashIF_StartDecrypt(&len_bytes[8]);   // bytes 8-19: nonce
                state = ST_GOT_LENGTH;
            } else if (timed_out()) {
                fail();
            }
            break;

        case ST_GOT_LENGTH:
            if ((image_len == 0U) || (image_len > APP_MAX_SIZE)) {
                fail();
            } else {
                state = ST_ERASING;
            }
            break;

        case ST_ERASING:
        /* Person 3's driver erases Bank 1 pages 32-255 + Bank 2 pages 0-255
         * and resets its write pointer to 0x08010000. */
            if (FlashIF_EraseApp() != HAL_OK) {
                fail();
                break;
            }
            bytes_received = 0;
            frame_fill     = 0;
            expect_seq     = 0;
            last_rx_tick   = HAL_GetTick();
            state          = ST_RECEIVING;
            send_reply(&reply_R);              /* PC may start sending now */
            break;

        case ST_RECEIVING:
            while (rx_pop(&b)) {
                last_rx_tick = HAL_GetTick();
                frame[frame_fill++] = b;

                if (frame_fill == FRAME_HDR) {
                    uint32_t len = frame[1] | ((uint32_t)frame[2] << 8);
                    if ((len == 0U) || (len > CHUNK_SIZE)) {
                        nak();               // garbage header
                        break;
                    }
                }
                if ((frame_fill >= FRAME_HDR) && (frame_fill == frame_need())) {
                    if (!handle_frame()) {
                        return;
                    }
                    break;                   // one frame per pass
                }
            }
            if (state == ST_RECEIVING) {
                if ((frame_fill > 0U) && ((HAL_GetTick() - last_rx_tick) > FRAME_GAP_MS)) {
                    nak();                   // part of the frame went missing
                } else if (timed_out()) {
                    fail();
                }
            }
            break;

        default:
            reset_state();
            break;
    }
}

void Bootloader_RxBytes(const uint8_t *data, uint32_t len) {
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