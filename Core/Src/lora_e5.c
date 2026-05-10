#include "lora_e5.h"
#include "main.h"
#include "cmsis_os.h"
#include "watchdog.h"
#include <string.h>
#include <stdio.h>

extern UART_HandleTypeDef huart1;

#define DMA_RX_BUF_SIZE 128

static uint8_t  dma_rx_buf[DMA_RX_BUF_SIZE];
static uint16_t dma_rx_pos;            /* read cursor into dma_rx_buf */

static char     line_acc[LORA_LINE_MAX];
static size_t   line_len;

static osMessageQueueId_t line_q;

static void push_line(void)
{
    if (line_len == 0) return;
    if (line_len >= LORA_LINE_MAX) line_len = LORA_LINE_MAX - 1;
    line_acc[line_len] = '\0';
    /* osMessageQueuePut copies LORA_LINE_MAX bytes from line_acc.
     * Safe from ISR — CMSIS-OS v2 routes to FromISR variant when in handler mode. */
    osMessageQueuePut(line_q, line_acc, 0, 0);
    line_len = 0;
}

static void feed_byte(uint8_t b)
{
    if (b == '\r' || b == '\n') {
        push_line();
    } else if (line_len < LORA_LINE_MAX - 1) {
        line_acc[line_len++] = (char)b;
    } else {
        /* overflow — drop accumulated line */
        line_len = 0;
    }
}

void lora_on_rx_event(uint16_t size)
{
    while (dma_rx_pos != size) {
        feed_byte(dma_rx_buf[dma_rx_pos]);
        dma_rx_pos = (uint16_t)((dma_rx_pos + 1) % DMA_RX_BUF_SIZE);
    }
}

void lora_init(osMessageQueueId_t line_queue)
{
    line_q     = line_queue;
    dma_rx_pos = 0;
    line_len   = 0;

    /* Reset pulse on LoRa-E5 (NRST is active low). */
    HAL_GPIO_WritePin(LORA_RST_GPIO_Port, LORA_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(50);
    HAL_GPIO_WritePin(LORA_RST_GPIO_Port, LORA_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(500);

    HAL_UARTEx_ReceiveToIdle_DMA(&huart1, dma_rx_buf, DMA_RX_BUF_SIZE);
    /* We don't need half-transfer events — only idle + full-transfer. */
    __HAL_DMA_DISABLE_IT(huart1.hdmarx, DMA_IT_HT);
}

static void send_raw(const char *data, size_t len)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)data, (uint16_t)len, 1000);
}

static void send_cmd(const char *cmd)
{
    send_raw(cmd, strlen(cmd));
    send_raw("\r\n", 2);
}

/* Wait for any line containing `tok`. Pulls non-matching lines off the queue
 * (they are best-effort discarded — call only during init / TX synchronisation
 * where no MSG_AUTH_RESPONSE traffic is expected). */
static int wait_for_token(osMessageQueueId_t q, const char *tok, uint32_t timeout_ms)
{
    static char line[LORA_LINE_MAX];
    const uint32_t slice_ms = 200;
    uint32_t start = osKernelGetTickCount();
    while ((osKernelGetTickCount() - start) < timeout_ms) {
        watchdog_kick(WD_TASK_COMM);
        if (osMessageQueueGet(q, line, NULL, pdMS_TO_TICKS(slice_ms)) == osOK) {
            if (strstr(line, tok)) return 0;
        }
    }
    return -1;
}

int lora_p2p_setup(osMessageQueueId_t line_queue, uint32_t timeout_ms)
{
    char cmd[160];
    uint32_t deadline = osKernelGetTickCount() + pdMS_TO_TICKS(timeout_ms);

    /* Probe — clear any boot banner, prime the parser. */
    send_cmd("AT");
    osDelay(pdMS_TO_TICKS(100));

    send_cmd("AT+MODE=TEST");
    if (wait_for_token(line_queue, "+MODE: TEST",
                       (uint32_t)(deadline - osKernelGetTickCount()) / portTICK_PERIOD_MS) != 0) {
        /* Some firmware echoes "+MODE: TEST", others "+TEST: ..." — best effort. */
    }

    /* AT+TEST=RFCFG,F,SF,BW,TXPR,RXPR,POW,CRC,IQ,NET */
    snprintf(cmd, sizeof(cmd),
             "AT+TEST=RFCFG,%u,SF%u,%u,%u,%u,%u,%s,%s,%s",
             (unsigned)LORA_FREQ_MHZ,
             (unsigned)LORA_SF,
             (unsigned)LORA_BW,
             (unsigned)LORA_TX_PREAMBLE,
             (unsigned)LORA_RX_PREAMBLE,
             (unsigned)LORA_TX_POWER_DBM,
             LORA_CRC_ON     ? "ON"  : "OFF",
             LORA_IQ_INVERTED? "ON"  : "OFF",
             LORA_PUBLIC_NET ? "ON"  : "OFF");
    send_cmd(cmd);
    osDelay(pdMS_TO_TICKS(100));

    /* Start continuous RX. */
    lora_p2p_rx();
    return 0;
}

int lora_p2p_tx(const uint8_t *data, size_t len)
{
    static char hex[2 * 64 + 1];
    static char cmd[160];
    static const char digits[] = "0123456789ABCDEF";

    if (len > 64) return -1;
    for (size_t i = 0; i < len; i++) {
        hex[2 * i]     = digits[(data[i] >> 4) & 0x0F];
        hex[2 * i + 1] = digits[data[i] & 0x0F];
    }
    hex[2 * len] = '\0';

    int n = snprintf(cmd, sizeof(cmd), "AT+TEST=TXLRPKT,\"%s\"\r\n", hex);
    if (n < 0 || n >= (int)sizeof(cmd)) return -1;
    send_raw(cmd, (size_t)n);
    return 0;
}

void lora_p2p_rx(void)
{
    send_cmd("AT+TEST=RXLRPKT");
}
