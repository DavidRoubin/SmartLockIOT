/*
 * Minimal bring-up build: RFID polling + LoRa AT probe.
 *
 *   InternalTask:
 *     - mfrc522_init()
 *     - poll mfrc522_read_uid() every 100 ms
 *     - on a new UID: print "UID: XX XX XX XX", light LD3
 *     - after ~2 s with no card: forget last UID, turn LD3 off
 *     - refresh IWDG every iteration
 *
 *   CommTask:
 *     - hard-reset the LoRa-E5 via PB0 (LORA_RST)
 *     - every 5 s: send "AT\r\n" on USART1, dump the response on USART2
 *
 * USART2 is the ST-Link VCP. Open a serial terminal at 115 200 8N1.
 * USART1 (PA9 TX / PA10 RX) goes to the LoRa-E5.
 */

#include "app.h"
#include "main.h"
#include "cmsis_os.h"
#include "mfrc522.h"
#include <string.h>

extern UART_HandleTypeDef huart1;   /* LoRa-E5 link */
extern IWDG_HandleTypeDef hiwdg;
extern TIM_HandleTypeDef  htim2;    /* TIM2 CH1 → servo PWM on PA5 */

/* Servo positions in microseconds (1 CCR1 count = 1 µs at our prescaler).
 * Tune to your servo's mechanical travel. */
#define SERVO_LOCKED_US      1000u    /* ~0°   */
#define SERVO_UNLOCKED_US    2000u    /* ~180° */
#define SERVO_NEUTRAL_US     1500u    /* ~90°  */
#define SERVO_UNLOCK_HOLD_MS 3000u    /* time the lock stays open after a scan */

/* ---------- in-RAM trace buffer (add `trace_buf` to the debugger Watch) ----------
 *
 * Add these three to the Expressions view:
 *
 *   trace_buf        — the ring buffer; double-click to open as a string/array
 *   trace_idx        — next byte the firmware will write (the "cursor")
 *   trace_wraps      — incremented each time the buffer rolls over
 *
 * Newest data is always at `trace_buf[trace_idx - 1]` (mod TRACE_BUF_SIZE).
 * Older data is everywhere else. When `trace_wraps == 0`, the buffer is filled
 * from index 0 up to `trace_idx`; the rest is still NUL.
 */
#define TRACE_BUF_SIZE 2048
volatile char     trace_buf[TRACE_BUF_SIZE];
volatile uint32_t trace_idx;
volatile uint32_t trace_wraps;

/* Mutex around the trace buffer so the two tasks don't interleave bytes. */
static osMutexId_t trace_mutex;

static void trace_write(const char *s, size_t len)
{
    if (trace_mutex) osMutexAcquire(trace_mutex, osWaitForever);
    for (size_t i = 0; i < len; i++) {
        trace_buf[trace_idx] = s[i];
        trace_idx++;
        if (trace_idx >= TRACE_BUF_SIZE) {
            trace_idx = 0;
            trace_wraps++;
        }
    }
    if (trace_mutex) osMutexRelease(trace_mutex);
}

static void trace_puts(const char *s)
{
    trace_write(s, strlen(s));
}

/* Aliases so the existing call sites keep working. */
#define uart_write(s, len) trace_write((s), (len))
#define uart_puts(s)       trace_puts((s))

static char hex_nibble(uint8_t n)
{
    return (char)(n < 10 ? '0' + n : 'A' + n - 10);
}

static void uart_print_uid(const uint8_t *uid, uint8_t len)
{
    /* Format: "UID: XX XX XX XX\r\n" */
    char buf[64];
    size_t idx = 0;
    const char *hdr = "UID: ";
    while (hdr[idx]) { buf[idx] = hdr[idx]; idx++; }
    for (uint8_t i = 0; i < len && i < 10; i++) {
        buf[idx++] = hex_nibble((uid[i] >> 4) & 0x0F);
        buf[idx++] = hex_nibble(uid[i] & 0x0F);
        buf[idx++] = ' ';
    }
    buf[idx++] = '\r';
    buf[idx++] = '\n';
    uart_write(buf, idx);
}

/* ---------- LED helpers ---------- */

static void led_on(void)  { HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_SET);   }
static void led_off(void) { HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_RESET); }

/* ---------- Servo helpers (TIM2 CH1 PWM on PA5) ---------- */

static void servo_set_us(uint16_t us)
{
    /* Clamp to safe range so we can never command a pulse the servo will
     * interpret as "stall against the end-stop". */
    if (us < 500u)  us = 500u;
    if (us > 2500u) us = 2500u;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, us);
}

static void servo_init(void)
{
    /* Park the lock closed before the PWM channel goes live, so the first
     * pulse the servo sees is the "locked" position. */
    servo_set_us(SERVO_LOCKED_US);
    HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1);
}

static void servo_self_test(void)
{
    /* Visible sweep at boot — proves wiring + PWM are working before the
     * RFID-driven motion has anything to react to. */
    uart_puts("servo: self-test (locked → unlocked → neutral → locked)\r\n");
    servo_set_us(SERVO_LOCKED_US);   osDelay(500);
    servo_set_us(SERVO_UNLOCKED_US); osDelay(500);
    servo_set_us(SERVO_NEUTRAL_US);  osDelay(500);
    servo_set_us(SERVO_LOCKED_US);   osDelay(500);
}

/* ---------- entry points called from main.c USER CODE regions ---------- */

void app_init(void)
{
    trace_mutex = osMutexNew(NULL);
    /* If the mutex couldn't be created we still want the build to run —
     * trace_write checks for NULL and just skips locking. */
}

void app_on_uart_rx_event(uint16_t size)
{
    /* USART1 DMA RX is never armed in this build. */
    (void)size;
}

/* =========================================================================
 *  InternalTask — RFID polling
 * ========================================================================= */

void app_internal_task(void)
{
    uart_puts("\r\n--- SmartLock RFID + servo test ---\r\n");

    /* Servo first so the lock is in a defined position before anything else. */
    servo_init();
    servo_self_test();

    mfrc522_init();
    uart_puts("mfrc522: init done, polling...\r\n");

    led_off();

    uint8_t  last_uid[10] = {0};
    uint8_t  last_uid_len = 0;
    uint32_t miss_count   = 0;

    for (;;) {
        uint8_t uid[10];
        uint8_t uid_len = 0;

        if (mfrc522_read_uid(uid, &uid_len) == 0) {
            led_on();
            miss_count = 0;

            int is_new = (uid_len != last_uid_len) ||
                         (memcmp(uid, last_uid, uid_len) != 0);
            if (is_new) {
                uart_print_uid(uid, uid_len);
                memcpy(last_uid, uid, uid_len);
                last_uid_len = uid_len;

                /* End-to-end demo: unlock, hold for a few seconds, relock.
                 * In the final firmware this gate will be controlled by the
                 * gateway's auth_response_t, not by the mere fact a card was
                 * tapped — but for bench-testing this proves the chain. */
                uart_puts("servo: UNLOCKED\r\n");
                servo_set_us(SERVO_UNLOCKED_US);

                /* Slice the hold so the IWDG keeps getting refreshed. */
                for (uint32_t held = 0; held < SERVO_UNLOCK_HOLD_MS; held += 100) {
                    HAL_IWDG_Refresh(&hiwdg);
                    osDelay(100);
                }

                servo_set_us(SERVO_LOCKED_US);
                uart_puts("servo: LOCKED\r\n");
            }
            mfrc522_halt();
        } else {
            if (++miss_count > 20) {
                if (last_uid_len) {
                    uart_puts("mfrc522: card removed\r\n");
                    last_uid_len = 0;
                }
                led_off();
                miss_count = 0;
            }
        }

        HAL_IWDG_Refresh(&hiwdg);
        osDelay(100);
    }
}

/* =========================================================================
 *  CommTask — LoRa-E5 AT probe
 * ========================================================================= */

static void lora_reset(void)
{
    /* LORA_RST is active low. Default state in main.c is high (released). */
    HAL_GPIO_WritePin(LORA_RST_GPIO_Port, LORA_RST_Pin, GPIO_PIN_RESET);
    osDelay(50);
    HAL_GPIO_WritePin(LORA_RST_GPIO_Port, LORA_RST_Pin, GPIO_PIN_SET);
    osDelay(500);   /* Seeed module boot-up time, then it's ready for AT. */
}

/* Send `cmd` then read whatever the module emits, up to `timeout_ms` or until
 * an idle line is detected. Returns bytes received (0 on no-response). */
static size_t lora_at(const char *cmd, uint8_t *rx, size_t rx_max,
                      uint32_t timeout_ms)
{
    /* Wipe any stale UART error flags (overrun/frame/noise/parity/idle) and
     * the receive state — otherwise HAL_UARTEx_ReceiveToIdle bails out
     * immediately with 0 bytes when ORE is left over from the previous call. */
    __HAL_UART_CLEAR_FLAG(&huart1, UART_CLEAR_OREF | UART_CLEAR_FEF
                                 | UART_CLEAR_NEF  | UART_CLEAR_PEF
                                 | UART_CLEAR_IDLEF);
    huart1.ErrorCode = HAL_UART_ERROR_NONE;
    huart1.RxState   = HAL_UART_STATE_READY;

    /* Drain any byte already sitting in the data register so it doesn't get
     * prepended to the next response. */
    while (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_RXNE)) {
        (void)huart1.Instance->RDR;
    }

    HAL_UART_Transmit(&huart1, (uint8_t *)cmd, (uint16_t)strlen(cmd), 200);

    uint16_t got = 0;
    /* Polling variant of ReceiveToIdle — blocks the task but uses no DMA / IT,
     * which keeps this test self-contained. */
    HAL_UARTEx_ReceiveToIdle(&huart1, rx, (uint16_t)(rx_max - 1), &got,
                             timeout_ms);
    rx[got] = '\0';
    return got;
}

static void lora_dump_response(const uint8_t *rx, size_t len)
{
    /* Prefix each non-empty line with "LoRa> " and strip stray \r so the
     * terminal output is readable. */
    uart_puts("LoRa> ");
    size_t line_start = 0;
    for (size_t i = 0; i < len; i++) {
        if (rx[i] == '\r') continue;
        if (rx[i] == '\n') {
            if (i > line_start) {
                uart_write((const char *)&rx[line_start], i - line_start);
            }
            uart_puts("\r\n");
            line_start = i + 1;
            if (line_start < len) uart_puts("LoRa> ");
        }
    }
    if (line_start < len) {
        uart_write((const char *)&rx[line_start], len - line_start);
        uart_puts("\r\n");
    }
}

void app_comm_task(void)
{
    osDelay(2000);   /* let the RFID side finish booting and printing */

    uart_puts("\r\n--- LoRa-E5 test ---\r\n");
    uart_puts("LoRa: resetting module...\r\n");
    lora_reset();
    uart_puts("LoRa: probing with AT every 5 s\r\n");

    uint8_t rx_buf[128];

    for (;;) {
        size_t n = lora_at("AT\r\n", rx_buf, sizeof(rx_buf), 2000);
        if (n == 0) {
            uart_puts("NO_RESPONSE\r\n");
        } else {
            lora_dump_response(rx_buf, n);
        }

        /* Sleep in 1-second slices so the RFID side keeps refreshing IWDG. */
        for (int i = 0; i < 1; i++) osDelay(1000);
    }
}
