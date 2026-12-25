#ifndef IO_H_
#define IO_H_

#include <stdint.h>
#include <stdbool.h>
#include "stm32f3xx_hal.h"
#include "aioc.h"
#include "settings.h"

#define IO_PTT_MASK_NONE        0x00
#define IO_PTT_MASK_PTT1        0x01
#define IO_PTT_MASK_PTT2        0x02

#define IO_OUT_GPIO             GPIOA
#define IO_OUT_PIN_1            GPIO_PIN_1
#define IO_OUT_PIN_2            GPIO_PIN_0
#define IO_IN_GPIO              GPIOB
#define IO_IN_PIN_1             GPIO_PIN_6
#define IO_IN_PIN_2             GPIO_PIN_7
#define IO_IN_EXTI_ISR          EXTI9_5_IRQHandler
#define IO_IN_PIN_1_EXTI_PR     EXTI_PR_PR6
#define IO_IN_PIN_2_EXTI_PR     EXTI_PR_PR7
#define IO_IN_IRQN              EXTI9_5_IRQn

/* A PTT is switched off after being asserted for this long without a break, to protect the radio.
 * It stays off until every source that held it has let go of it. */
#define IO_PTT_MAX_KEYED_MS     (10UL * 60UL * 1000UL)

/* Inputs, numbered like the source bits of the CM108_IOMUXx registers */
#define IO_INPUT_IN1            SETTINGS_REG_CM108_IOMUX0_BTN1SRC_IN1_MASK
#define IO_INPUT_IN2            SETTINGS_REG_CM108_IOMUX0_BTN1SRC_IN2_MASK
#define IO_INPUT_VCOS           SETTINGS_REG_CM108_IOMUX0_BTN1SRC_VCOS_MASK

/* Everything that can assert a PTT. The output is on while at least one source requests it. */
typedef enum {
    IO_PTT_SRC_SERIAL,
    IO_PTT_SRC_CM108,
    IO_PTT_SRC_VPTT,
    IO_PTT_SRC_FOXHUNT,
    IO_PTT_SRC_COUNT
} IO_PTTSource;

void IO_Init(void);
void IO_Task(void);

/* Returns the PTTs that the AIOC_IOMUXx registers connect to any of the given signals (OUT1SRC bits) */
uint8_t IO_PTTRoute(uint32_t signals);

/* Sets which PTTs a source wants asserted. Replaces the previous request of that source only. */
void IO_PTTRequest(IO_PTTSource source, uint8_t pttMask);

/* Drops the requests made by the host, e.g. because it is gone */
void IO_PTTReleaseHost(void);
void IO_PTTReleaseAll(void);

/* Drops all requests for PTTs that must stay off while serial data is sent to the radio. Call this in
 * the same critical section that enables the UART transmitter. */
void IO_PTTReleaseForSerial(void);

uint8_t IO_PTTStatus(void);

/* Reports a change of one of the IO_INPUT_x */
void IO_InputUpdate(uint32_t input, bool active);

#endif /* IO_H_ */
