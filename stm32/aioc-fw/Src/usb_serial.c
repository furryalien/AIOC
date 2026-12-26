#include "io.h"
#include "usb_serial.h"
#include "stm32f3xx_hal.h"
#include "aioc.h"
#include "tusb.h"
#include "led.h"
#include "settings.h"

/* tinyusb functions must not be called from interrupts. These buffers pass the data between the UART interrupt
 * and USB_SerialTask. Head is only written by the producer, tail only by the consumer. Sizes must be powers of 2.
 * The barriers in the task keep the compiler from moving buffer accesses past the head and tail updates. The interrupt
 * needs none, because the task never runs in the middle of it. */
#define TX_BUFFER_SIZE  128
#define RX_BUFFER_SIZE  256

static uint8_t txBuffer[TX_BUFFER_SIZE];    /* To the radio */
static volatile uint16_t txHead, txTail;
static uint8_t rxBuffer[RX_BUFFER_SIZE];    /* From the radio */
static volatile uint16_t rxHead, rxTail;
static volatile bool rxFlush;               /* The line went idle, don't wait for more data */

static inline uint16_t TxCount(void) { return (uint16_t) (txHead - txTail); }
static inline uint16_t RxCount(void) { return (uint16_t) (rxHead - rxTail); }

void USB_SERIAL_UART_IRQ(void)
{
    uint32_t ISR = USB_SERIAL_UART->ISR;

    if (ISR & USART_ISR_TC) {
        /* Transmission complete and no new data queued to send.
         * Clear interrupt flag and further processing inside TXE Bit Handler.
         * This is safe, because TXE bit will always be set, when TC bit is also set. */
        USB_SERIAL_UART->ICR = USART_ICR_TCCF;
    }

    /* TXE is also set while the transmitter is off. This interrupt can still run then, because of the receiver, but must
     * not take data that HostToRadio is just adding: nothing would send it. */
    if ((ISR & USART_ISR_TXE) && (USB_SERIAL_UART->CR1 & USART_CR1_TE)) {
        /* TX register is empty, load up another character if there is one left in the buffer.
         * Otherwise shutdown the transmission. */
        if (TxCount() > 0) {
            USB_SERIAL_UART->TDR = txBuffer[txTail % TX_BUFFER_SIZE];
            txTail++;
            LED_MODE(1, LED_MODE_FASTPULSE);
        } else {
            uint32_t primask = AIOC_EnterCritical();

            /* No char left in buffer. Disable the TX-empty interrupt and wait for transmission to complete */
            USB_SERIAL_UART->CR1 &= (uint32_t) ~USART_CR1_TXEIE;

            if (ISR & USART_ISR_TC) {
                /* If TC is also set, all transmissions have completed, thus disable the transmitter. */
                USB_SERIAL_UART->CR1 &= (uint32_t) ~(USART_CR1_TE | USART_CR1_TCIE);
            }

            AIOC_ExitCritical(primask);
        }
    }

    if (ISR & USART_ISR_RXNE) {
        /* RX register is not empty, get character and put into buffer */
        if (RxCount() < RX_BUFFER_SIZE) {
            uint8_t c = USB_SERIAL_UART->RDR;

            if (!(IO_PTTStatus() & SETTINGS_GET(SETTINGS_REG_SERIAL_CTRL, RXIGNPTT)) ) {
                /* Only store character when none of the enabled PTTs are asserted (shares the same pin) */
                rxBuffer[rxHead % RX_BUFFER_SIZE] = c;
                rxHead++;
                LED_MODE(0, LED_MODE_FASTPULSE);
            }
        } else {
            /* No space in buffer currently. Pause this interrupt, USB_SerialTask re-enables it */
            uint32_t primask = AIOC_EnterCritical();
            USB_SERIAL_UART->CR1 &= (uint32_t) ~USART_CR1_RXNEIE;
            AIOC_ExitCritical(primask);
        }
    }

    if (ISR & USART_ISR_RTOF) {
        /* Receiver timeout. Flush data via USB. */
        USB_SERIAL_UART->ICR = USART_ICR_RTOCF;
        rxFlush = true;
    }

    /* Overrun, framing and noise errors: just clear them */
    if (ISR & USART_ISR_ORE) {
        USB_SERIAL_UART->ICR = USART_ICR_ORECF;
    }

    if (ISR & USART_ISR_FE) {
        USB_SERIAL_UART->ICR = USART_ICR_FECF;
    }

    if (ISR & USART_ISR_NE) {
        USB_SERIAL_UART->ICR = USART_ICR_NCF;
    }
}

static void HostToRadio(void)
{
    bool added = false;

    while ((TxCount() < TX_BUFFER_SIZE) && (tud_cdc_n_available(0) > 0)) {
        int32_t c = tud_cdc_n_read_char(0);
        if (c < 0) {
            break;
        }

        txBuffer[txHead % TX_BUFFER_SIZE] = (uint8_t) c;
        __DMB(); /* Data first, then make it visible to the interrupt */
        txHead++;
        added = true;
    }

    if (added) {
        uint32_t primask = AIOC_EnterCritical();

        /* Make sure the selected PTTs are disabled, since they might share a signal with the UART lines.
         * No interrupt may assert them again before the transmitter is on. From then on, IO_PTTRequest refuses to. */
        IO_PTTReleaseForSerial();

        /* This enables the transmitter and the TX-empty interrupt, which handles writing UART data */
        USB_SERIAL_UART->CR1 |= USART_CR1_TE | USART_CR1_TXEIE | USART_CR1_TCIE;

        AIOC_ExitCritical(primask);
    }
}

static void RadioToHost(void)
{
    /* Clear the flag before looking at the buffer, so that no request gets lost */
    bool flush = rxFlush;
    rxFlush = false;

    while ((RxCount() > 0) && (tud_cdc_n_write_available(0) > 0)) {
        __DMB(); /* Read the data after its head update was seen, and before giving its place back */
        uint8_t c = rxBuffer[rxTail % RX_BUFFER_SIZE];
        __DMB();
        rxTail++;
        tud_cdc_n_write(0, &c, 1);
    }

    if (flush) {
        tud_cdc_n_write_flush(0);

        if (RxCount() > 0) {
            /* Not everything did fit */
            rxFlush = true;
        }
    }

    if ( !(USB_SERIAL_UART->CR1 & USART_CR1_RXNEIE) && (RxCount() < RX_BUFFER_SIZE) ) {
        /* There is space again, resume reception */
        uint32_t primask = AIOC_EnterCritical();
        USB_SERIAL_UART->CR1 |= USART_CR1_RXNEIE;
        AIOC_ExitCritical(primask);
    }
}

void USB_SerialTask(void)
{
    HostToRadio();
    RadioToHost();
}

void USB_SerialReset(void)
{
    uint32_t primask = AIOC_EnterCritical();

    txTail = txHead;
    rxTail = rxHead;
    rxFlush = false;
    USB_SERIAL_UART->CR1 |= USART_CR1_RXNEIE;

    AIOC_ExitCritical(primask);
}

// Invoked when CDC interface received data from host
void tud_cdc_rx_cb(uint8_t itf)
{
    TU_ASSERT(itf == 0, /**/);

    HostToRadio();
}

// Invoked when space becomes available in TX buffer
void tud_cdc_tx_complete_cb(uint8_t itf)
{
    TU_ASSERT(itf == 0, /**/);

    RadioToHost();
}

// Invoked when line coding is change via SET_LINE_CODING
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const* p_line_coding)
{
    TU_ASSERT(itf == 0, /**/);

    uint32_t frame, stopBits;

    /* Check everything first. Unsupported settings are ignored and the previous ones stay in effect. */
    if (p_line_coding->data_bits != 8) {
        /* Support only 8 bit character size */
        return;
    }

    switch (p_line_coding->parity) {
    case 0: frame = UART_PARITY_NONE; break;
    case 1: frame = UART_PARITY_ODD | UART_WORDLENGTH_9B; break;
    case 2: frame = UART_PARITY_EVEN | UART_WORDLENGTH_9B; break;
    default: return;
    }

    switch (p_line_coding->stop_bits) {
    case 0: stopBits = UART_STOPBITS_1; break;
    case 1: stopBits = UART_STOPBITS_1_5; break;
    case 2: stopBits = UART_STOPBITS_2; break;
    default: return;
    }

    if (p_line_coding->bit_rate == 0) {
        return;
    }

    /* Calculate new baudrate */
    uint32_t clockSource = RCC_USART1CLKSOURCE_SYSCLK;
    uint32_t divider = (HAL_RCC_GetSysClockFreq() + p_line_coding->bit_rate/2) / p_line_coding->bit_rate;

    if (divider > 0xFFFF) {
        /* Too slow for the 16 bit divider (below approx. 1100 baud), use the 8 MHz internal oscillator. */
        clockSource = RCC_USART1CLKSOURCE_HSI;
        divider = (HSI_VALUE + p_line_coding->bit_rate/2) / p_line_coding->bit_rate;
    }

    if ((divider < 16) || (divider > 0xFFFF)) {
        /* Out of range */
        return;
    }

    /* Disable IRQs and UART */
    uint32_t primask = AIOC_EnterCritical();
    USB_SERIAL_UART->CR1 &= (uint32_t) ~USART_CR1_UE;

    __HAL_RCC_USART1_CONFIG(clockSource);
    USB_SERIAL_UART->BRR = divider;
    USB_SERIAL_UART->CR1 = (USB_SERIAL_UART->CR1 & (uint32_t) ~(USART_CR1_PCE | USART_CR1_PS | USART_CR1_M | USART_CR1_M0)) | frame;
    USB_SERIAL_UART->CR2 = (USB_SERIAL_UART->CR2 & (uint32_t) ~USART_CR2_STOP) | stopBits;

    /* Re-enable UART */
    USB_SERIAL_UART->CR1 |= USART_CR1_UE;
    AIOC_ExitCritical(primask);
}

// Invoked when cdc when line state changed e.g connected/disconnected
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    TU_ASSERT(itf == 0, /**/);

    uint32_t signals =
            (dtr ? SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_SERIALDTR_MASK : 0) |
            (rts ? SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_SERIALRTS_MASK : 0) |
            (dtr && !rts ? SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_SERIALDTRNRTS_MASK : 0) |
            (!dtr && rts ? SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_SERIALNDTRRTS_MASK : 0);

    IO_PTTRequest(IO_PTT_SRC_SERIAL, IO_PTTRoute(signals));
}

void USB_SerialInit(void)
{
    txHead = txTail = 0;
    rxHead = rxTail = 0;
    rxFlush = false;

    /* Set up GPIO */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef SerialGpio;
    SerialGpio.Pin = (USB_SERIAL_UART_PIN_TX | USB_SERIAL_UART_PIN_RX);
    SerialGpio.Mode = GPIO_MODE_AF_PP;
    SerialGpio.Pull = GPIO_PULLUP;
    SerialGpio.Speed = GPIO_SPEED_FREQ_LOW;
    SerialGpio.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(USB_SERIAL_UART_GPIO, &SerialGpio);

    /* Errata 2.11.5 When PCLK is selected as clock source for USART1, PCLK1 is used instead of PCLK2.
     *  To reach 9 Mbaud, System Clock (SYSCLK) should be selected as USART1 clock source. */
    RCC_PeriphCLKInitTypeDef PeriphClk = {
        .PeriphClockSelection = RCC_PERIPHCLK_USART1,
        .Usart1ClockSelection = RCC_USART1CLKSOURCE_SYSCLK
    };

    HAL_StatusTypeDef status = HAL_RCCEx_PeriphCLKConfig(&PeriphClk);
    TU_ASSERT(status == HAL_OK, /**/);

    /* Initialize UART */
    __HAL_RCC_USART1_CLK_ENABLE();
    USB_SERIAL_UART->CR1 = USART_CR1_RTOIE | UART_OVERSAMPLING_16 | UART_WORDLENGTH_8B
            | UART_PARITY_NONE | USART_CR1_RXNEIE | UART_MODE_RX; /* Enable receiver only, transmitter will be enabled on-demand */
    USB_SERIAL_UART->CR2 = UART_RECEIVER_TIMEOUT_ENABLE | UART_STOPBITS_1;
    USB_SERIAL_UART->CR3 = USART_CR3_EIE;
    USB_SERIAL_UART->BRR = (HAL_RCCEx_GetPeriphCLKFreq(USB_SERIAL_UART_PERIPHCLK) + USB_SERIAL_UART_DEFBAUD/2) / USB_SERIAL_UART_DEFBAUD;
    USB_SERIAL_UART->RTOR = ((uint32_t) USB_SERIAL_UART_RXTIMEOUT << USART_RTOR_RTO_Pos) & USART_RTOR_RTO_Msk;
    USB_SERIAL_UART->CR1 |= USART_CR1_UE;

    /* Enable interrupt */
    NVIC_SetPriority(USART1_IRQn, AIOC_IRQ_PRIO_SERIAL);
    NVIC_EnableIRQ(USART1_IRQn);
}
