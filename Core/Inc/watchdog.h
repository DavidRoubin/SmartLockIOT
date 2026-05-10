#ifndef WATCHDOG_H
#define WATCHDOG_H

#include <stdint.h>

/* Cooperative IWDG refresh: every task must "kick" within `task_timeout_ms`
 * for the IWDG to be refreshed. If any task wedges, the chip resets when the
 * IWDG hardware timeout (~8 s with prescaler 64) elapses. */

typedef enum {
    WD_TASK_INTERNAL = 0,
    WD_TASK_COMM     = 1,
    WD_TASK_COUNT
} wd_task_t;

void watchdog_init(uint32_t task_timeout_ms);
void watchdog_kick(wd_task_t task);
void watchdog_service(void);

#endif /* WATCHDOG_H */
