

#include "system_init.h"
#include "../BSP/board.h"


bsp_clock_status_t system_clock_init(void)
{
    return bsp_clock_init();
}


void system_gpio_init(void)
{
    bsp_gpio_init();
}


void system_nvic_init(void)
{
    bsp_nvic_init();
}

bsp_clock_status_t system_init_all(void)
{
    return bsp_board_init();
}
