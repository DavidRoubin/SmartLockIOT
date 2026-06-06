#ifndef RTC_UTIL_H
#define RTC_UTIL_H

#include <stdint.h>

/* Returns the current RTC time as Unix epoch (seconds since 1970-01-01 UTC). */
uint32_t rtc_get_epoch(void);

/* Sets the RTC date/time from a Unix epoch.
 * Returns 0 on success, -1 if HAL refuses the values. */
int rtc_set_epoch(uint32_t epoch);

#endif /* RTC_UTIL_H */
