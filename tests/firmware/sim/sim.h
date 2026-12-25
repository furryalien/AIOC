/* What the tests use to drive the simulated chip and USB host */
#ifndef SIM_H_
#define SIM_H_

#include <stdbool.h>
#include "sim_chip.h"
#include "tusb.h"

#define CORE_HZ 72000000UL

/* ---- chip ---- */
void sim_chip_init(void);                       /* map registers and blank flash */
void sim_chip_reset(void);                      /* registers to reset values, flash kept */
extern void (*sim_on_irq_enable)(void);         /* run a simulated interrupt at every chance */
extern void (*sim_on_barrier)(void);            /* run a simulated interrupt at each memory barrier */
extern unsigned line_conflicts;                 /* times PTT1 and serial output were both active */
extern uint16_t gpio_configured[6];             /* pins set up by the firmware, per port */
bool sim_irqs_on(void);                         /* false after __disable_irq() */
bool sim_nvic_is_enabled(int irqn);
int  sim_nvic_get_priority(int irqn);
void sim_power_cycle_ram(void);                 /* settings RAM to zero, flash kept */

bool ptt1(void);                                /* level of the pin that keys the radio */
bool ptt2(void);

/* UART: radio side */
void   uart_radio_sends(const uint8_t *data, size_t len);
size_t uart_radio_receives(uint8_t *out, size_t max);  /* runs the transmitter until idle */

bool   uart_rx_interrupt(uint8_t byte);         /* only the interrupt, no main loop. false: no space, byte not taken */
void   uart_tx_interrupt(void);                 /* the same when a byte has been sent */
extern unsigned uart_tx_lost;                   /* bytes given to the transmitter while it was off */

/* audio: one sample period */
void     audio_adc_sample(uint16_t raw);        /* left aligned converter value */
uint16_t audio_dac_tick(void);                  /* returns value sent to the converter */
void     timeouts_run(unsigned ms);             /* let the PTT and COS tail timers run */
uint16_t foxhunt_tick(void);                    /* one beacon sample, if its interrupt is on */

void input_pin(int number, bool low);           /* IN1 / IN2 edge */

/* flash */
extern int  flash_writes_until_power_loss;      /* -1: never */
extern bool flash_erase_fails, flash_locked;
extern unsigned flash_pages_erased, flash_erases, flash_programs;
extern bool flash_outside_settings;
extern uint32_t flash_first_page;
extern bool iwdg_started, clock_guarded;         /* watchdog on; and already before clock setup */
extern unsigned iwdg_refreshes, iwdg_reload, iwdg_prescaler;
extern bool wwdg_started;
extern unsigned wwdg_counter;
extern uint32_t sim_tick_ms;

/* ---- USB host ---- */
extern int in_isr;
extern unsigned usb_calls_from_isr;             /* tinyusb forbids these for serial and HID */
#define HOST_IN  0x80
extern uint8_t  usb_ctrl[256];                  /* last control reply */
extern unsigned usb_ctrl_len;
extern bool     usb_started;
extern unsigned usb_tasks;
extern bool     usb_ready;                      /* configured and not suspended */
extern bool     hid_busy;                       /* a report waits for the host to poll */
extern uint8_t  hid_last[8];
extern unsigned hid_count;
extern uint32_t fb_value;
extern tusb_speed_t usb_speed;

size_t host_serial_write(const void *data, size_t len);    /* host -> firmware */
size_t host_serial_read(void *data, size_t max);           /* host <- firmware */
extern unsigned cdc_flushes;
extern void (*sim_on_cdc_read)(void);           /* run a simulated interrupt after each byte the firmware reads */
void   sim_main_loop_work(void);                /* what the main loop does besides USB */
void   host_usb_reset(void);
void   host_hid_poll(void);                     /* host takes the waiting report */
void   host_gpio(uint8_t mask);                 /* CM108 output report */
void   host_reg_write(uint8_t ctrl, uint8_t addr, uint32_t value);
uint32_t host_reg_read(uint8_t addr);
bool   host_audio_set(uint8_t entity, uint8_t control, uint8_t channel, int32_t value, uint16_t len);
bool   host_audio_get(uint8_t entity, uint8_t control, uint8_t channel, uint8_t request);
void   host_stream(uint8_t itf, bool on);
void   host_play(const int16_t *samples, size_t count);
size_t host_record(int16_t *samples, size_t max);

#endif
