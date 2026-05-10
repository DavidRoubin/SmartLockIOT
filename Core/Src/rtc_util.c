#include "rtc_util.h"
#include "main.h"

extern RTC_HandleTypeDef hrtc;

static const uint8_t days_per_month[12] = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

static int is_leap(int y)
{
    return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

uint32_t rtc_get_epoch(void)
{
    RTC_TimeTypeDef t;
    RTC_DateTypeDef d;
    /* Order matters on STM32: read time first, then date, to release the shadow lock. */
    if (HAL_RTC_GetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK) return 0;
    if (HAL_RTC_GetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK) return 0;

    int year = 2000 + d.Year;
    uint32_t days = 0;
    for (int y = 1970; y < year; y++) {
        days += is_leap(y) ? 366 : 365;
    }
    int month = d.Month;
    int leap = is_leap(year);
    for (int m = 0; m < month - 1; m++) {
        days += days_per_month[m] + ((m == 1 && leap) ? 1 : 0);
    }
    days += d.Date - 1;

    return days * 86400u + (uint32_t)t.Hours * 3600u
                          + (uint32_t)t.Minutes * 60u
                          + (uint32_t)t.Seconds;
}

int rtc_set_epoch(uint32_t epoch)
{
    RTC_TimeTypeDef t = {0};
    RTC_DateTypeDef d = {0};

    t.Seconds = epoch % 60u; epoch /= 60u;
    t.Minutes = epoch % 60u; epoch /= 60u;
    t.Hours   = epoch % 24u; epoch /= 24u;

    int year = 1970;
    while (1) {
        uint32_t diy = is_leap(year) ? 366u : 365u;
        if (epoch < diy) break;
        epoch -= diy;
        year++;
    }
    if (year < 2000 || year > 2099) return -1;
    d.Year = (uint8_t)(year - 2000);

    int leap = is_leap(year);
    int month = 0;
    while (month < 12) {
        uint32_t dim = days_per_month[month] + ((month == 1 && leap) ? 1u : 0u);
        if (epoch < dim) break;
        epoch -= dim;
        month++;
    }
    d.Month = (uint8_t)(month + 1);
    d.Date  = (uint8_t)(epoch + 1u);
    d.WeekDay = RTC_WEEKDAY_MONDAY;  /* not used; HAL still requires a value */

    t.TimeFormat     = RTC_HOURFORMAT12_AM;
    t.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    t.StoreOperation = RTC_STOREOPERATION_RESET;

    if (HAL_RTC_SetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK) return -1;
    if (HAL_RTC_SetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK) return -1;
    return 0;
}
