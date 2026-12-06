// Initialization (RCC, GPIO, NVIC)

#ifndef SYSTEM_INIT_H
#define SYSTEM_INIT_H

#include <stdint.h>
#include "../BSP/board.h"

bsp_clock_status_t system_clock_init(void);
void system_gpio_init(void);
void system_nvic_init(void);
bsp_clock_status_t system_init_all(void);

#endif
