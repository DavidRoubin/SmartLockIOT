#ifndef LORA_E5_H
#define LORA_E5_H

#include <stdint.h>
#include <stddef.h>
#include "cmsis_os.h"

#define LORA_LINE_MAX        96    /* AT response line size, including NUL */

/* P2P RF parameters — both ends of the link must agree.
 * Format matches AT+TEST=RFCFG. */
#define LORA_FREQ_MHZ        868
#define LORA_SF              7      /* 7..12 */
#define LORA_BW              125    /* 125, 250, 500 (kHz) */
#define LORA_TX_PREAMBLE     12
#define LORA_RX_PREAMBLE     15
#define LORA_TX_POWER_DBM    14
#define LORA_CRC_ON          1      /* 1 = CRC ON */
#define LORA_IQ_INVERTED     0      /* 0 = symmetric */
#define LORA_PUBLIC_NET      0      /* 0 = private sync word, matches the gateway */

/* Initialise UART RX (DMA + idle line) and reset the LoRa-E5 module.
 * Lines arriving from the module are pushed onto `line_queue`
 * (item size = LORA_LINE_MAX). */
void lora_init(osMessageQueueId_t line_queue);

/* Walk the LoRa-E5 through MODE=TEST + RFCFG, then start continuous RX.
 * Returns 0 on success, <0 if the module didn't acknowledge.
 * Pulls confirmation lines from `line_queue`. */
int  lora_p2p_setup(osMessageQueueId_t line_queue, uint32_t timeout_ms);

/* Send a binary payload as one P2P frame.
 * Module exits RX → transmits → emits "+TEST: TX DONE" → returns to IDLE.
 * Caller is expected to issue lora_p2p_rx() after seeing TX DONE. */
int  lora_p2p_tx(const uint8_t *data, size_t len);

/* Re-arm continuous RX (AT+TEST=RXLRPKT). Call after each TX DONE. */
void lora_p2p_rx(void);

/* Hook for HAL_UARTEx_RxEventCallback — accumulates UART bytes into lines and
 * pushes complete lines onto the queue. Safe from ISR context. */
void lora_on_rx_event(uint16_t size);

#endif /* LORA_E5_H */
