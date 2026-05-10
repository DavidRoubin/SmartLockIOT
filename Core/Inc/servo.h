#ifndef SERVO_H
#define SERVO_H

#include <stdint.h>

/* CCR1 values are microseconds (TIM2 prescaler 79 → 1 MHz tick).
 * Tune these to match the mechanical travel of the actual lock.
 * 1000 µs ≈ 0°, 1500 µs ≈ 90°, 2000 µs ≈ 180°. */
#define SERVO_LOCKED_US     1000u
#define SERVO_UNLOCKED_US   2000u

void servo_init(void);
void servo_set_us(uint16_t us);
void servo_lock(void);
void servo_unlock(void);

#endif /* SERVO_H */
