#include "io.h"
#include "led.h"
#include "usb_hid.h"
#include "usb_serial.h"

static uint8_t pttRequests[IO_PTT_SRC_COUNT];
static uint8_t pttLocked[IO_PTT_SRC_COUNT]; /* Requests that ran into the time limit and are ignored until released */
static volatile uint8_t pttState;
static uint32_t pttSince[2];
static uint32_t inputState;

static void UpdateLEDs(void)
{
    LedStates[0] = (pttState & IO_PTT_MASK_PTT2) || (inputState & IO_INPUT_VCOS);
    LedStates[1] = (pttState & IO_PTT_MASK_PTT1) != 0;
}

/* Applies the requests to the outputs. Call with interrupts disabled. */
static void UpdatePTT(void)
{
    uint8_t state = IO_PTT_MASK_NONE;

    for (uint8_t i=0; i<IO_PTT_SRC_COUNT; i++) {
        pttLocked[i] &= pttRequests[i];
        state |= pttRequests[i] & ~pttLocked[i];
    }

    uint32_t pinsOn = (state & IO_PTT_MASK_PTT1 ? IO_OUT_PIN_1 : 0) | (state & IO_PTT_MASK_PTT2 ? IO_OUT_PIN_2 : 0);
    uint32_t pinsOff = (IO_OUT_PIN_1 | IO_OUT_PIN_2) & ~pinsOn;
    IO_OUT_GPIO->BSRR = pinsOn | (pinsOff << 16);

    for (uint8_t i=0; i<2; i++) {
        if (state & ~pttState & (1 << i)) {
            pttSince[i] = HAL_GetTick();
        }
    }

    pttState = state;
    UpdateLEDs();

    Settings_InfoUpdate(SETTINGS_REG_INFO_AIOC0,
            SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK | SETTINGS_REG_INFO_AIOC0_PTT2STATE_MASK,
            (state & IO_PTT_MASK_PTT1 ? SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK : 0) |
            (state & IO_PTT_MASK_PTT2 ? SETTINGS_REG_INFO_AIOC0_PTT2STATE_MASK : 0));
}

/* PTTs that must stay off while the UART transmitter is on, since they might share a signal with the UART lines */
static uint8_t SerialForceMask(void)
{
    return SETTINGS_GET(SETTINGS_REG_SERIAL_CTRL, TXFRCPTT);
}

uint8_t IO_PTTRoute(uint32_t signals)
{
    return (settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] & signals ? IO_PTT_MASK_PTT1 : 0) |
           (settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] & signals ? IO_PTT_MASK_PTT2 : 0);
}

void IO_PTTRequest(IO_PTTSource source, uint8_t pttMask)
{
    uint32_t primask = AIOC_EnterCritical();

    if (USB_SERIAL_UART->CR1 & USART_CR1_TE) {
        /* Serial data is being sent. Drop the request for those PTTs, it is not made up for later */
        pttMask &= ~SerialForceMask();
    }

    pttRequests[source] = pttMask;
    UpdatePTT();

    AIOC_ExitCritical(primask);
}

void IO_PTTReleaseHost(void)
{
    uint32_t primask = AIOC_EnterCritical();

    /* The fox hunt beacon also runs without a host */
    pttRequests[IO_PTT_SRC_SERIAL] = IO_PTT_MASK_NONE;
    pttRequests[IO_PTT_SRC_CM108] = IO_PTT_MASK_NONE;
    pttRequests[IO_PTT_SRC_VPTT] = IO_PTT_MASK_NONE;
    UpdatePTT();

    AIOC_ExitCritical(primask);
}

void IO_PTTReleaseAll(void)
{
    uint32_t primask = AIOC_EnterCritical();

    pttRequests[IO_PTT_SRC_FOXHUNT] = IO_PTT_MASK_NONE;
    IO_PTTReleaseHost();

    AIOC_ExitCritical(primask);
}

void IO_PTTReleaseForSerial(void)
{
    uint32_t primask = AIOC_EnterCritical();

    for (uint8_t i=0; i<IO_PTT_SRC_COUNT; i++) {
        pttRequests[i] &= ~SerialForceMask();
    }
    UpdatePTT();

    AIOC_ExitCritical(primask);
}

uint8_t IO_PTTStatus(void)
{
    return pttState;
}

void IO_InputUpdate(uint32_t input, bool active)
{
    uint32_t primask = AIOC_EnterCritical();

    inputState = active ? (inputState | input) : (inputState & ~input);
    UpdateLEDs();
    USB_HIDUpdateButtons(inputState);

    AIOC_ExitCritical(primask);
}

void IO_IN_EXTI_ISR(void)
{
    /* Clear the flags before reading the pins, so that an edge in between triggers the interrupt again */
    uint32_t pending = EXTI->PR & (IO_IN_PIN_1_EXTI_PR | IO_IN_PIN_2_EXTI_PR);
    EXTI->PR = pending;

    if (pending & IO_IN_PIN_1_EXTI_PR) {
        IO_InputUpdate(IO_INPUT_IN1, !(IO_IN_GPIO->IDR & IO_IN_PIN_1));
    }

    if (pending & IO_IN_PIN_2_EXTI_PR) {
        IO_InputUpdate(IO_INPUT_IN2, !(IO_IN_GPIO->IDR & IO_IN_PIN_2));
    }
}

void IO_Task(void)
{
    uint32_t primask = AIOC_EnterCritical();

    for (uint8_t i=0; i<2; i++) {
        uint8_t ptt = 1 << i;

        if ((pttState & ptt) && ((HAL_GetTick() - pttSince[i]) >= IO_PTT_MAX_KEYED_MS)) {
            for (uint8_t source=0; source<IO_PTT_SRC_COUNT; source++) {
                pttLocked[source] |= pttRequests[source] & ptt;
            }
            UpdatePTT();
        }
    }

    AIOC_ExitCritical(primask);
}

void IO_Init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();

    /* Start with all PTTs off */
    inputState = 0;
    IO_PTTReleaseAll();

    /* Set up output GPIOs */
    GPIO_InitTypeDef outGPIO = {
        .Pin = (IO_OUT_PIN_2 | IO_OUT_PIN_1),
        .Mode = GPIO_MODE_OUTPUT_PP,
        .Pull = GPIO_PULLDOWN,
        .Speed = GPIO_SPEED_FREQ_LOW,
        .Alternate = 0
    };
    HAL_GPIO_Init(IO_OUT_GPIO, &outGPIO);

    __HAL_RCC_GPIOB_CLK_ENABLE();

    /* Set up input GPIOs */
    GPIO_InitTypeDef inGPIO = {
        .Pin = (IO_IN_PIN_2 | IO_IN_PIN_1),
        .Mode = GPIO_MODE_IT_RISING_FALLING,
        .Pull = GPIO_PULLUP,
        .Speed = GPIO_SPEED_FREQ_LOW,
        .Alternate = 0
    };
    HAL_GPIO_Init(IO_IN_GPIO, &inGPIO);

    /* Clear any external interrupt and enable */
    EXTI->PR = IO_IN_PIN_1_EXTI_PR | IO_IN_PIN_2_EXTI_PR;
    NVIC_SetPriority(IO_IN_IRQN, AIOC_IRQ_PRIO_IO);
    NVIC_ClearPendingIRQ(IO_IN_IRQN);
    NVIC_EnableIRQ(IO_IN_IRQN);
}
