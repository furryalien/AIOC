/* Forced into every firmware file with -include. It loads the real ST device headers, then points
 * the few peripherals whose registers have side effects at the simulation in sim_chip.c.
 * The remaining peripherals are plain memory mapped at their real addresses. */
#ifndef SIM_CHIP_H_
#define SIM_CHIP_H_

#include <stdint.h>

/* Replaces cmsis_compiler.h, which holds ARM instructions */
#define __CMSIS_COMPILER_H
#define __ASM                   __asm
#define __INLINE                inline
#define __STATIC_INLINE         static inline
#define __STATIC_FORCEINLINE    static inline
#define __NO_RETURN             __attribute__((noreturn))
#define __USED                  __attribute__((used))
#define __WEAK                  __attribute__((weak))
#define __PACKED                __attribute__((packed))
#define __ALIGNED(x)            __attribute__((aligned(x)))
#define __RESTRICT              __restrict
#define __NOP()                 ((void) 0)
#define __DSB()                 ((void) 0)
#define __DMB()                 sim_barrier()
#define __ISB()                 ((void) 0)
#define __CLZ(x)                ((uint8_t) ((x) ? __builtin_clz(x) : 32))
#define __disable_irq()         sim_irq_disable()
#define __enable_irq()          sim_irq_enable()
#define __get_PRIMASK()         sim_get_primask()
#define __set_PRIMASK(x)        sim_set_primask(x)

void sim_barrier(void);
void sim_irq_disable(void);
void sim_irq_enable(void);
uint32_t sim_get_primask(void);
void sim_set_primask(uint32_t primask);

#define CMSIS_NVIC_VIRTUAL
#define CMSIS_NVIC_VIRTUAL_HEADER_FILE "sim_nvic.h"

#include "stm32f3xx_hal.h"

GPIO_TypeDef *  sim_gpio(uintptr_t base);
USART_TypeDef * sim_usart1(void);
TIM_TypeDef *   sim_tim(uintptr_t base);
ADC_TypeDef *   sim_adc(uintptr_t base);
EXTI_TypeDef *  sim_exti(void);
SysTick_Type *  sim_systick(void);
uint32_t        sim_itm_send(uint32_t ch);

#undef GPIOA
#undef GPIOB
#undef USART1
#undef TIM6
#undef TIM15
#undef TIM16
#undef TIM17
#undef ADC1
#undef ADC2
#undef EXTI
#undef SysTick
#define GPIOA   sim_gpio(GPIOA_BASE)
#define GPIOB   sim_gpio(GPIOB_BASE)
#define USART1  sim_usart1()
#define TIM6    sim_tim(TIM6_BASE)
#define TIM15   sim_tim(TIM15_BASE)
#define TIM16   sim_tim(TIM16_BASE)
#define TIM17   sim_tim(TIM17_BASE)
#define ADC1    sim_adc(ADC1_BASE)
#define ADC2    sim_adc(ADC2_BASE)
#define EXTI    sim_exti()
#define SysTick sim_systick()
#define ITM_SendChar(ch) sim_itm_send(ch)

#endif
