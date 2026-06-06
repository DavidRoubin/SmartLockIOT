#ifndef APP_H
#define APP_H

#include <stdint.h>

/* Default unlock dwell time when the backend's open_ms field is 0. */
#define APP_DEFAULT_OPEN_MS    3000u

/* Per-task watchdog timeout. Hardware IWDG is ~8 s; kicks must come faster. */
#define APP_WD_TASK_TIMEOUT_MS 4000u

/* Auth wait — how long InternalTask blocks for a backend response.
 * Must be < APP_WD_TASK_TIMEOUT_MS. */
#define APP_AUTH_TIMEOUT_MS    3000u

/* Called from main()'s USER CODE BEGIN 2, before the kernel starts. */
void app_init(void);

/* Bodies wired to CubeMX's StartInternalTask / StartCommTask. */
void app_internal_task(void);
void app_comm_task(void);

/* UART RX event hook — call from HAL_UARTEx_RxEventCallback. */
void app_on_uart_rx_event(uint16_t size);

#endif /* APP_H */
