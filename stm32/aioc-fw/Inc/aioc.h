#ifndef AIOC_H_
#define AIOC_H_

#include <stdint.h>
#include "stm32f3xx_hal.h"

#define AIOC_IRQ_PRIO_LED        7
#define AIOC_IRQ_PRIO_SYSTICK    6
#define AIOC_IRQ_PRIO_IO         5
#define AIOC_IRQ_PRIO_USB        4
#define AIOC_IRQ_PRIO_SERIAL     3
#define AIOC_IRQ_PRIO_AUDIO      2

/* Protected sections that can be nested: interrupts only come back on when the outermost one ends.
 * Use these instead of __disable_irq()/__enable_irq(). */
static inline uint32_t AIOC_EnterCritical(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    return primask;
}

static inline void AIOC_ExitCritical(uint32_t primask)
{
    __set_PRIMASK(primask);
}

#endif /* AIOC_H_ */
