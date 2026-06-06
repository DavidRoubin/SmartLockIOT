#include "app.h"
#include "main.h"
#include "cmsis_os.h"
#include "protocol.h"
#include "mfrc522.h"
#include "servo.h"
#include "lora_e5.h"
#include "rtc_util.h"
#include "watchdog.h"
#include <string.h>

/* ---------------- queues ---------------- */
/* InternalTask  --card_event_t-->     CommTask    (unified outbound stream)
 * CommTask      --auth_response_t-->  InternalTask
 * UART RX ISR   --line[LORA_LINE_MAX]--> CommTask  (LoRa-E5 line stream) */
static osMessageQueueId_t q_tx;          /* card_event_t  outbound */
static osMessageQueueId_t q_auth_resp;   /* auth_response_t inbound */
static osMessageQueueId_t q_lora_lines;  /* raw AT lines from LoRa-E5 */

/* Per-device id derived from the STM32 96-bit unique ID. */
static uint32_t device_id;

/* Module busy with a TX — gates the next TXLRPKT until +TEST: TX DONE arrives. */
static volatile int lora_tx_busy;

static uint16_t next_seq(void)
{
    static uint16_t seq;
    return ++seq;
}

/* ---------------- shared LED helpers ---------------- */
static void led_on(void)     { HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_SET);   }
static void led_off(void)    { HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_RESET); }
static void led_toggle(void) { HAL_GPIO_TogglePin(LD3_GPIO_Port, LD3_Pin); }

/* ---------------- init ---------------- */
void app_init(void)
{
    device_id = HAL_GetUIDw0() ^ HAL_GetUIDw1() ^ HAL_GetUIDw2();
    if (device_id == 0) device_id = 0xDEADBEEF;

    q_tx          = osMessageQueueNew(16, sizeof(card_event_t),    NULL);
    q_auth_resp   = osMessageQueueNew(4,  sizeof(auth_response_t), NULL);
    q_lora_lines  = osMessageQueueNew(8,  LORA_LINE_MAX,           NULL);

    /* Fail loudly if any queue couldn't be created — most likely cause is
     * app_init() being called before osKernelInitialize() (kernel not yet up),
     * or insufficient FreeRTOS heap (configTOTAL_HEAP_SIZE). */
    if (!q_tx || !q_auth_resp || !q_lora_lines) {
        Error_Handler();
    }

    watchdog_init(APP_WD_TASK_TIMEOUT_MS);
}

/* ---------------- UART RX hook ---------------- */
void app_on_uart_rx_event(uint16_t size)
{
    lora_on_rx_event(size);
}

/* ---------------- helpers ---------------- */
static void enqueue_event(uint16_t seq,
                          const uint8_t *uid, uint8_t uid_len,
                          access_event_t ev)
{
    card_event_t evt = {0};
    evt.msg_type   = MSG_CARD_EVENT;
    evt.seq        = seq;
    evt.device_id  = device_id;
    evt.timestamp  = rtc_get_epoch();
    evt.uid_length = uid_len;
    memcpy(evt.uid, uid, uid_len);
    evt.event      = (uint8_t)ev;
    osMessageQueuePut(q_tx, &evt, 0, 0);
}

/* ---------------- InternalTask ---------------- */
void app_internal_task(void)
{
    servo_init();
    mfrc522_init();
    led_off();

    uint8_t  last_uid[PROTOCOL_UID_MAX_LEN];
    uint8_t  last_uid_len = 0;
    uint32_t last_uid_tick = 0;

    for (;;) {
        watchdog_kick(WD_TASK_INTERNAL);
        watchdog_service();

        uint8_t uid[PROTOCOL_UID_MAX_LEN];
        uint8_t uid_len = 0;

        if (mfrc522_read_uid(uid, &uid_len) == 0) {
            uint32_t now = osKernelGetTickCount();
            int duplicate = (uid_len == last_uid_len)
                         && (memcmp(uid, last_uid, uid_len) == 0)
                         && ((now - last_uid_tick) < pdMS_TO_TICKS(2000));

            if (!duplicate) {
                memcpy(last_uid, uid, uid_len);
                last_uid_len  = uid_len;
                last_uid_tick = now;

                uint16_t seq = next_seq();

                /* 1. Send REQUEST event — also serves as the audit "tap" log. */
                enqueue_event(seq, uid, uid_len, EVENT_REQUEST);

                /* 2. Block on backend decision. */
                auth_response_t resp = {0};
                access_event_t  ev   = EVENT_TIMEOUT;
                uint32_t        open_ms = APP_DEFAULT_OPEN_MS;

                osStatus_t s = osMessageQueueGet(q_auth_resp, &resp, NULL,
                                                 pdMS_TO_TICKS(APP_AUTH_TIMEOUT_MS));
                if (s == osOK && resp.seq == seq) {
                    if (resp.decision == 1) {
                        ev = EVENT_GRANTED;
                        if (resp.open_ms) open_ms = resp.open_ms;
                    } else {
                        ev = EVENT_DENIED;
                    }
                }

                /* 3. Drive lock + LED. */
                if (ev == EVENT_GRANTED) {
                    led_on();
                    servo_unlock();
                    uint32_t end = osKernelGetTickCount() + pdMS_TO_TICKS(open_ms);
                    while ((int32_t)(end - osKernelGetTickCount()) > 0) {
                        watchdog_kick(WD_TASK_INTERNAL);
                        watchdog_service();
                        osDelay(pdMS_TO_TICKS(100));
                    }
                    servo_lock();
                    led_off();
                } else {
                    for (int i = 0; i < 6; i++) {
                        led_toggle();
                        osDelay(pdMS_TO_TICKS(120));
                    }
                    led_off();
                }

                /* 4. Send outcome event with the same seq. */
                enqueue_event(seq, uid, uid_len, ev);

                mfrc522_halt();
            }
        }

        osDelay(pdMS_TO_TICKS(100));
    }
}

/* ---------------- CommTask ---------------- */
static void handle_lora_line(const char *line)
{
    /* TX completion event — re-arm continuous RX so we can hear the gateway. */
    if (strstr(line, "+TEST: TX DONE") || strstr(line, "+TEST: TXDONE")) {
        lora_tx_busy = 0;
        lora_p2p_rx();
        return;
    }

    /* Inbound P2P frame:
     *   +TEST: RX "0102…"
     * Some firmware versions emit a metadata line first
     *   +TEST: LEN:N, RSSI:-X, SNR:Y
     * which we ignore. */
    const char *rx = strstr(line, "RX \"");
    if (!rx) return;
    rx += 4;
    const char *end = strchr(rx, '"');
    if (!end || end == rx) return;

    uint8_t bin[64];
    int bin_len = protocol_from_hex(rx, (size_t)(end - rx), bin, sizeof(bin));
    if (bin_len < 1) return;

    switch (bin[0]) {
    case MSG_AUTH_RESPONSE: {
        auth_response_t resp;
        if (protocol_unpack_auth_response(bin, (size_t)bin_len, &resp) == 0) {
            osMessageQueuePut(q_auth_resp, &resp, 0, 0);
        }
        break;
    }
    case MSG_TIME_SYNC: {
        time_sync_t ts;
        if (protocol_unpack_time_sync(bin, (size_t)bin_len, &ts) == 0) {
            rtc_set_epoch(ts.timestamp);
        }
        break;
    }
    default:
        break;
    }
}

void app_comm_task(void)
{
    /* Let the LoRa-E5 finish booting before we hammer it with AT commands. */
    osDelay(pdMS_TO_TICKS(1500));
    lora_init(q_lora_lines);

    watchdog_kick(WD_TASK_COMM);
    (void)lora_p2p_setup(q_lora_lines, 5000);
    watchdog_kick(WD_TASK_COMM);

    static char    line_buf[LORA_LINE_MAX];
    static uint8_t tx_buf[64];
    card_event_t   evt;

    for (;;) {
        watchdog_kick(WD_TASK_COMM);

        /* 1. Drain any pending RX lines (handles +TEST:TX DONE and +TEST:RX). */
        while (osMessageQueueGet(q_lora_lines, line_buf, NULL, 0) == osOK) {
            handle_lora_line(line_buf);
        }

        /* 2. If radio is idle and we have outbound, transmit. */
        if (!lora_tx_busy &&
            osMessageQueueGet(q_tx, &evt, NULL, 0) == osOK) {
            size_t n = protocol_pack_card_event(&evt, tx_buf);
            lora_tx_busy = 1;
            lora_p2p_tx(tx_buf, n);
        }

        osDelay(pdMS_TO_TICKS(50));
    }
}
