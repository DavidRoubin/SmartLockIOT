#include "servo.h"
#include "main.h"

extern TIM_HandleTypeDef htim2;

void servo_init(void)
{
    HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1);
    servo_lock();
}

void servo_set_us(uint16_t us)
{
    if (us < 500u)  us = 500u;
    if (us > 2500u) us = 2500u;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, us);
}

void servo_lock(void)   { servo_set_us(SERVO_LOCKED_US); }
void servo_unlock(void) { servo_set_us(SERVO_UNLOCKED_US); }
