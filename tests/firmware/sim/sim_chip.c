/* Simulated STM32F302. Registers live in ordinary memory at their real addresses. For the ones
 * with side effects, every access goes through a sim_*() function that first applies the effect of
 * whatever was written last. */
#include "sim.h"
#include "settings.h"
#include "io.h"
#include "usb_hid.h"
#include "usb_serial.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define REAL(type, base) ((type *) (uintptr_t) (base))
/* Kept set in write-1-to-clear registers: if it is gone, the firmware wrote to the register */
#define UNTOUCHED (1UL << 28)

static bool masked;
void (*sim_on_irq_enable)(void);        /* lets a test run an interrupt as soon as it could run */
static bool nvic_on[128];
static int nvic_prio[128 + 16];             /* core exceptions have negative numbers */

static void map(uintptr_t addr, size_t len, int fill)
{
    void *p = mmap((void *) addr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != (void *) addr) {
        perror("cannot map simulated chip memory");
        exit(99);
    }
    memset(p, fill, len);
}

void sim_chip_reset(void)
{
    memset((void *) 0x40000000, 0, 0x26000);
    memset((void *) 0x48000000, 0, 0x2000);
    memset((void *) 0x50000000, 0, 0x1000);
    memset(nvic_on, 0, sizeof(nvic_on));
    masked = false;
    REAL(GPIO_TypeDef, GPIOB_BASE)->IDR = GPIO_PIN_6 | GPIO_PIN_7;
}

void sim_chip_init(void)
{
    map(0x40000000, 0x26000, 0);        /* APB1, APB2, AHB1 */
    map(0x48000000, 0x2000, 0);         /* GPIO */
    map(0x50000000, 0x1000, 0);         /* ADC */
    map(0x0801F000, 0x1000, 0xFF);      /* settings flash, blank */
    map(0x1FFFF000, 0x1000, 0);         /* unique id */
    for (int i = 0; i < 12; i++) {
        REAL(uint8_t, UID_BASE)[i] = '1' + i;
    }
    GPIOB->IDR = GPIO_PIN_6 | GPIO_PIN_7;       /* inputs are pulled up */
}

/* ---- interrupts ---- */
void sim_irq_disable(void) { masked = true; }
void sim_irq_enable(void)
{
    void (*hook)(void) = sim_on_irq_enable;
    masked = false;
    if (hook) {
        sim_on_irq_enable = NULL;       /* not from within itself */
        hook();
        sim_on_irq_enable = hook;
    }
}
void (*sim_on_barrier)(void);
void sim_barrier(void) { if (sim_on_barrier) { sim_on_barrier(); } }
uint32_t sim_get_primask(void) { return masked; }
void sim_set_primask(uint32_t primask)
{
    if (primask) { masked = true; }
    else if (masked) { sim_irq_enable(); }
}
bool sim_irqs_on(void) { return !masked; }
void sim_nvic_enable(int n) { nvic_on[n] = true; }
void sim_nvic_disable(int n) { nvic_on[n] = false; }
void sim_nvic_priority(int n, uint32_t p) { nvic_prio[n + 16] = p; }
bool sim_nvic_is_enabled(int n) { return nvic_on[n]; }
int sim_nvic_get_priority(int n) { return nvic_prio[n + 16]; }
static bool can_run(int n) { return !masked && nvic_on[n]; }

void sim_power_cycle_ram(void) { memset(settingsRegMap, 0, sizeof(settingsRegMap)); }

int in_isr;
static void run_isr(void (*handler)(void)) { in_isr++; handler(); in_isr--; }

/* ---- GPIO ---- */
/* PTT1 and the serial output share a wire on K1 cables. Counted whenever both are seen active */
unsigned line_conflicts;
static void check_shared_line(void)
{
    GPIO_TypeDef *g = REAL(GPIO_TypeDef, GPIOA_BASE);
    bool ptt = ((g->ODR & ~(g->BSRR >> 16)) | g->BSRR) & ~g->BRR & GPIO_PIN_1;      /* including writes not applied yet */
    bool tx = REAL(USART_TypeDef, USART1_BASE)->CR1 & USART_CR1_TE;
    line_conflicts += ptt && tx;
}

/* The parts of the main loop that finish what interrupts started */
void sim_main_loop_work(void)
{
    USB_SerialTask();
    USB_HIDTask();
    IO_Task();
}

GPIO_TypeDef *sim_gpio(uintptr_t base)
{
    GPIO_TypeDef *g = REAL(GPIO_TypeDef, base);
    g->ODR = (g->ODR & ~(g->BSRR >> 16) & ~g->BRR) | (g->BSRR & 0xFFFF);
    g->BSRR = g->BRR = 0;
    if (base == GPIOA_BASE) {
        g->IDR = g->ODR;
        check_shared_line();
    }
    return g;
}
bool ptt1(void) { return GPIOA->ODR & GPIO_PIN_1; }
bool ptt2(void) { return GPIOA->ODR & GPIO_PIN_0; }

EXTI_TypeDef *sim_exti(void)
{
    static uint32_t pending;
    EXTI_TypeDef *e = REAL(EXTI_TypeDef, EXTI_BASE);
    if (e->PR & UNTOUCHED) {
        pending = e->PR & ~UNTOUCHED;   /* only a test may have set bits */
    } else {
        pending &= ~e->PR;
    }
    e->PR = pending | UNTOUCHED;
    return e;
}

void EXTI9_5_IRQHandler(void);
void input_pin(int number, bool low)
{
    uint32_t pin = number == 1 ? GPIO_PIN_6 : GPIO_PIN_7;
    GPIOB->IDR = low ? GPIOB->IDR & ~pin : GPIOB->IDR | pin;
    EXTI->PR |= pin;
    if (can_run(EXTI9_5_IRQn)) {
        run_isr(EXTI9_5_IRQHandler);
    }
    sim_main_loop_work();
}

/* ---- UART ---- */
USART_TypeDef *sim_usart1(void)
{
    USART_TypeDef *u = REAL(USART_TypeDef, USART1_BASE);
    u->ISR &= ~u->ICR;
    u->ICR = 0;
    check_shared_line();
    return u;
}

void USART1_IRQHandler(void);
static uint8_t radio_queue[4096];
static size_t radio_len;

static uint8_t sent_queue[8192];
static size_t sent_len;
unsigned uart_tx_lost;

static void run_uart_isr(void)
{
    bool on = USART1->CR1 & USART_CR1_TE;
    if (!on) { USART1->ISR |= USART_ISR_TXE; }      /* always empty while off, like the chip after reset */
    USART1->TDR = 0xFFFF;
    run_isr(USART1_IRQHandler);
    if (USART1->TDR != 0xFFFF) {
        if (!on) { uart_tx_lost++; }
        else if (sent_len < sizeof(sent_queue)) { sent_queue[sent_len++] = USART1->TDR; }
    }
}

bool uart_rx_interrupt(uint8_t byte)
{
    if (!can_run(USART1_IRQn) || !(USART1->CR1 & USART_CR1_RXNEIE)) { return false; }
    USART1->RDR = byte;
    USART1->ISR |= USART_ISR_RXNE;
    run_uart_isr();
    USART1->ISR &= ~USART_ISR_RXNE;
    return USART1->CR1 & USART_CR1_RXNEIE;
}

void uart_tx_interrupt(void)
{
    USART1->ISR |= USART_ISR_TXE | USART_ISR_TC;
    if (can_run(USART1_IRQn)) { run_uart_isr(); }
}

/* Like the chip, the receiver holds one byte. Bytes wait in radio_queue here instead of being
 * overrun, so a paused receiver can be told apart from lost data. */
static void uart_pump_rx(void)
{
    while (radio_len && can_run(USART1_IRQn) && (USART1->CR1 & USART_CR1_RXNEIE)) {
        USART1->RDR = radio_queue[0];
        USART1->ISR |= USART_ISR_RXNE;
        run_uart_isr();
        bool paused = !(USART1->CR1 & USART_CR1_RXNEIE);
        sim_main_loop_work();
        if (paused && !(USART1->CR1 & USART_CR1_RXNEIE)) {
            return;                     /* no space at all, byte stays */
        }
        if (paused) { continue; }       /* the byte is still there and triggers again */
        USART1->ISR &= ~USART_ISR_RXNE;
        memmove(radio_queue, radio_queue + 1, --radio_len);
    }
}

void uart_radio_sends(const uint8_t *data, size_t len)
{
    memcpy(radio_queue + radio_len, data, len);
    radio_len += len;
    uart_pump_rx();
    if (can_run(USART1_IRQn)) {         /* line goes idle: receiver timeout */
        USART1->ISR |= USART_ISR_RTOF;
        run_uart_isr();
    }
    sim_main_loop_work();
}

size_t uart_radio_receives(uint8_t *out, size_t max)
{
    USART1->ISR |= USART_ISR_TXE;
    for (int guard = 0; guard < 10000; guard++) {
        uint32_t want = USART1->CR1, isr = USART1->ISR;
        bool irq = ((want & USART_CR1_TXEIE) && (isr & USART_ISR_TXE)) || ((want & USART_CR1_TCIE) && (isr & USART_ISR_TC));
        if (!irq || !can_run(USART1_IRQn)) {
            break;
        }
        run_uart_isr();
        USART1->ISR |= USART_ISR_TXE | USART_ISR_TC;    /* byte has left the shifter */
        sim_main_loop_work();
    }
    size_t n = sent_len < max ? sent_len : max;
    memcpy(out, sent_queue, n);
    sent_len = 0;
    return n;
}

/* ---- timers ---- */
TIM_TypeDef *sim_tim(uintptr_t base)
{
    static uint32_t status[4];
    TIM_TypeDef *t = REAL(TIM_TypeDef, base);
    uint32_t *sr = &status[base == TIM6_BASE ? 0 : base == TIM15_BASE ? 1 : base == TIM16_BASE ? 2 : 3];
    *sr &= t->SR;                       /* writing 0 clears, writing 1 keeps */
    if (t->EGR & TIM_EGR_UG) {
        t->EGR = 0;
        t->CNT = 0;
        *sr |= TIM_SR_UIF;
    }
    if (t->DMAR) {                      /* DMAR is unused: tests raise flags through it */
        *sr |= t->DMAR;
        t->DMAR = 0;
    }
    t->SR = *sr;
    return t;
}

void TIM16_IRQHandler(void);
void TIM17_IRQHandler(void);
static void timeout_irqs(void)
{
    if ((TIM16->SR & TIM16->DIER) && can_run(TIM16_IRQn)) { run_isr(TIM16_IRQHandler); }
    if ((TIM17->SR & TIM17->DIER) && can_run(TIM17_IRQn)) { run_isr(TIM17_IRQHandler); }
}

static void timeout_advance(uintptr_t base, unsigned ticks)
{
    TIM_TypeDef *t = sim_tim(base);
    if (t->CR1 & TIM_CR1_CEN) {
        uint32_t before = t->CNT, compare = t->CCR1 & 0xFFFF;
        t->CNT = before + ticks;
        if (before < compare && t->CNT >= compare) {
            t->DMAR = TIM_SR_CC1IF;
        }
    }
}

void timeouts_run(unsigned ms)
{
    timeout_irqs();
    for (unsigned i = 0; i < ms; i++) {
        timeout_advance(TIM16_BASE, 16);    /* the firmware sets both to 16 kHz */
        timeout_advance(TIM17_BASE, 16);
        timeout_irqs();
        sim_main_loop_work();
    }
}

void TIM6_DAC_IRQHandler(void);
uint16_t audio_dac_tick(void)
{
    if (can_run(TIM6_DAC1_IRQn)) {
        TIM6->DMAR = TIM_SR_UIF;
        run_isr(TIM6_DAC_IRQHandler);
    }
    timeout_irqs();
    return DAC1->DHR12L1;
}

void TIM15_IRQHandler(void);
uint16_t foxhunt_tick(void)
{
    if (can_run(TIM15_IRQn) && (TIM15->CR1 & TIM_CR1_CEN) && (TIM15->DIER & TIM_DIER_UIE)) {
        TIM15->DMAR = TIM_SR_UIF;
        run_isr(TIM15_IRQHandler);
    }
    return DAC1->DHR12L1;
}

/* ---- ADC ---- */
ADC_TypeDef *sim_adc(uintptr_t base)
{
    static uint32_t status[2];
    ADC_TypeDef *a = REAL(ADC_TypeDef, base);
    uint32_t *isr = &status[base == ADC2_BASE];
    if (a->ISR & UNTOUCHED) {
        *isr = a->ISR & ~UNTOUCHED;
    } else {
        *isr &= ~a->ISR;
    }
    a->CR &= ~ADC_CR_ADCAL;                                     /* calibration finishes */
    if (a->CR & ADC_CR_ADEN) { *isr |= ADC_ISR_ADRDY; }
    if (a->CR & ADC_CR_ADSTP) { a->CR &= ~(ADC_CR_ADSTP | ADC_CR_ADSTART); }
    a->ISR = *isr | UNTOUCHED;
    return a;
}

void ADC1_2_IRQHandler(void);
void audio_adc_sample(uint16_t raw)
{
    ADC_TypeDef *a = (ADC1->CR & ADC_CR_ADSTART) ? ADC1 : ADC2;
    if ((a->CR & ADC_CR_ADSTART) && can_run(ADC1_2_IRQn)) {
        a->DR = raw;
        a->ISR |= ADC_ISR_EOS;
        run_isr(ADC1_2_IRQHandler);
    }
    timeout_irqs();
    sim_main_loop_work();
}

/* ---- rest of the core ---- */
SysTick_Type *sim_systick(void)
{
    static SysTick_Type s;
    s.CTRL |= SysTick_CTRL_COUNTFLAG_Msk;       /* any delay is over at once */
    return &s;
}
uint32_t sim_itm_send(uint32_t ch) { return ch; }

/* ---- HAL ---- */
uint32_t sim_tick_ms;
bool iwdg_started;
HAL_StatusTypeDef HAL_Init(void) { return HAL_OK; }
void HAL_IncTick(void) { sim_tick_ms++; }
uint32_t HAL_GetTick(void) { return sim_tick_ms; }
uint32_t HAL_RCC_GetHCLKFreq(void) { return CORE_HZ; }
uint32_t HAL_RCC_GetPCLK1Freq(void) { return CORE_HZ / 2; }
uint32_t HAL_RCC_GetPCLK2Freq(void) { return CORE_HZ; }
uint32_t HAL_RCC_GetSysClockFreq(void) { return CORE_HZ; }
uint32_t HAL_RCCEx_GetPeriphCLKFreq(uint32_t clk) { (void) clk; return CORE_HZ; }
HAL_StatusTypeDef HAL_RCCEx_PeriphCLKConfig(RCC_PeriphCLKInitTypeDef *c) { (void) c; return HAL_OK; }
bool clock_guarded;
HAL_StatusTypeDef HAL_RCC_OscConfig(RCC_OscInitTypeDef *c) { (void) c; clock_guarded = iwdg_started; return HAL_OK; }
HAL_StatusTypeDef HAL_RCC_ClockConfig(RCC_ClkInitTypeDef *c, uint32_t l) { (void) c; (void) l; return HAL_OK; }
void HAL_RCC_MCOConfig(uint32_t a, uint32_t b, uint32_t c) { (void) a; (void) b; (void) c; }

uint16_t gpio_configured[6];
void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init)
{
    gpio_configured[((uintptr_t) port - GPIOA_BASE) / 0x400] |= init->Pin;
    for (int pin = 0; pin < 16; pin++) {
        if (init->Pin & (1U << pin)) {
            port->MODER = (port->MODER & ~(3U << (2 * pin))) | ((init->Mode & 3U) << (2 * pin));
            port->PUPDR = (port->PUPDR & ~(3U << (2 * pin))) | (init->Pull << (2 * pin));
            port->OTYPER = (port->OTYPER & ~(1U << pin)) | (((init->Mode >> 4) & 1U) << pin);
            if ((init->Mode & 3U) == 2) {
                port->AFR[pin / 8] = (port->AFR[pin / 8] & ~(0xFU << (4 * (pin % 8)))) | (init->Alternate << (4 * (pin % 8)));
            }
        }
    }
}

bool wwdg_started;
unsigned iwdg_refreshes, iwdg_reload, iwdg_prescaler, wwdg_counter;
HAL_StatusTypeDef HAL_IWDG_Init(IWDG_HandleTypeDef *h)
{
    iwdg_started = true;
    iwdg_reload = h->Init.Reload;
    iwdg_prescaler = 4U << h->Init.Prescaler;
    return HAL_OK;
}
__attribute__((weak)) void sim_main_loop_pass(void) {}
HAL_StatusTypeDef HAL_IWDG_Refresh(IWDG_HandleTypeDef *h) { (void) h; iwdg_refreshes++; sim_main_loop_pass(); return HAL_OK; }
HAL_StatusTypeDef HAL_WWDG_Init(WWDG_HandleTypeDef *h) { wwdg_started = true; wwdg_counter = h->Init.Counter; return HAL_OK; }

/* Flash behaves like the real thing: erase to 0xFF, then program erased cells only */
int flash_writes_until_power_loss = -1;
bool flash_erase_fails, flash_locked = true;
unsigned flash_pages_erased, flash_erases, flash_programs;
uint32_t flash_first_page;
bool flash_outside_settings;
HAL_StatusTypeDef HAL_FLASH_Unlock(void) { flash_locked = false; return HAL_OK; }
HAL_StatusTypeDef HAL_FLASH_Lock(void) { flash_locked = true; return HAL_OK; }
uint32_t HAL_FLASH_GetError(void) { return 1; }
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *e, uint32_t *bad)
{
    if (flash_locked || flash_erase_fails) { *bad = e->PageAddress; return HAL_ERROR; }
    flash_first_page = e->PageAddress;
    flash_pages_erased = e->NbPages;
    flash_erases++;
    if (e->PageAddress != 0x0801F000 || e->NbPages != 1) { flash_outside_settings = true; return HAL_ERROR; }
    memset((void *) (uintptr_t) e->PageAddress, 0xFF, e->NbPages * 2048);
    return HAL_OK;
}
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t addr, uint64_t data)
{
    uint32_t *cell = (uint32_t *) (uintptr_t) addr;
    flash_programs++;
    if (addr < 0x0801F000 || addr > 0x0801F800 - 4) { flash_outside_settings = true; return HAL_ERROR; }
    if (flash_locked || type != FLASH_TYPEPROGRAM_WORD || *cell != 0xFFFFFFFF) { return HAL_ERROR; }
    if (flash_writes_until_power_loss == 0) { return HAL_ERROR; }
    if (flash_writes_until_power_loss > 0) { flash_writes_until_power_loss--; }
    *cell = (uint32_t) data;
    return HAL_OK;
}
