#ifndef APP_H
#define APP_H

#include <stdint.h>

/* Minimal RFID-only test build.
 *
 * - app_init() is empty; no queues, no watchdog, no LoRa.
 * - app_internal_task() owns the MFRC522 + LD3 + USART2 trace.
 * - app_comm_task() is an idle sleep so the second task body still exists
 *   (the .ioc still declares it; deleting it would require regenerating).
 * - app_on_uart_rx_event() is a no-op (USART1 DMA RX is never started).
 */
void app_init(void);
void app_internal_task(void);
void app_comm_task(void);
void app_on_uart_rx_event(uint16_t size);

#endif /* APP_H */
