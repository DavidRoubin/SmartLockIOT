#include "watchdog.h"
#include "main.h"
#include "cmsis_os.h"

extern IWDG_HandleTypeDef hiwdg;

static volatile uint32_t last_kick_tick[WD_TASK_COUNT];
static uint32_t          task_timeout_ticks;

void watchdog_init(uint32_t task_timeout_ms)
{
    task_timeout_ticks = pdMS_TO_TICKS(task_timeout_ms);
    uint32_t now = osKernelGetTickCount();
    for (int i = 0; i < WD_TASK_COUNT; i++) {
        last_kick_tick[i] = now;
    }
}

void watchdog_kick(wd_task_t task)
{
    if ((unsigned)task >= WD_TASK_COUNT) return;
    last_kick_tick[task] = osKernelGetTickCount();
}

void watchdog_service(void)
{
    uint32_t now = osKernelGetTickCount();
    for (int i = 0; i < WD_TASK_COUNT; i++) {
        if ((uint32_t)(now - last_kick_tick[i]) > task_timeout_ticks) {
            /* A task is stale — let the hardware IWDG expire. */
            return;
        }
    }
    HAL_IWDG_Refresh(&hiwdg);
}
