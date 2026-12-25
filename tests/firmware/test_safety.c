/* Guards against changes that could harm the radio or the cable */
#include "test.h"
#include "fox_hunt.h"
#include "usb.h"
#include "usb_descriptors.h"
#include "usb_hid.h"

#define SPEAKER ITF_NUM_AUDIO_STREAMING_OUT
#define MIC     ITF_NUM_AUDIO_STREAMING_IN

static uint32_t seed = 1;
static uint32_t rnd(uint32_t n)         /* repeatable, so a failure can be reproduced */
{
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return seed % n;
}
static void play(int16_t level, int samples)
{
    int16_t s[48];
    for (int i = 0; i < 48; i++) { s[i] = level; }
    for (int i = 0; i < samples; i += 48) {
        host_play(s, 48);
        for (int k = 0; k < 48; k++) { audio_dac_tick(); }
    }
}
static void drain_serial(void)
{
    uint8_t b[1024];
    uart_radio_receives(b, sizeof(b));
}

/* ---- 1: the radio is never left transmitting ---- */

typedef struct { bool dtr, rts, speaker, mic; uint8_t gpio; } host_t;

static void random_step(host_t *h, uint8_t gpios)
{
    static const uint8_t junk[64];
    uint8_t b[64];
    switch (rnd(12)) {
    case 0: case 1: h->gpio = rnd(16) & gpios; host_gpio(h->gpio); break;
    case 2: case 3: h->dtr = rnd(2); h->rts = rnd(2); tud_cdc_line_state_cb(0, h->dtr, h->rts); break;
    case 4: host_serial_write(junk, 1 + rnd(64)); break;
    case 5: uart_radio_receives(b, 1 + rnd(64)); break;
    case 6: uart_radio_sends(junk, 1 + rnd(64)); host_serial_read(b, 64); break;
    case 7: h->speaker = !h->speaker; host_stream(SPEAKER, h->speaker); break;
    case 8: h->mic = !h->mic; host_stream(MIC, h->mic); break;
    case 9: if (h->speaker) { play(rnd(2) ? 20000 : 0, 48 * (1 + rnd(8))); } break;
    case 10: audio_adc_sample(rnd(65536)); host_hid_poll(); break;
    case 11: timeouts_run(rnd(30)); input_pin(1 + rnd(2), rnd(2)); break;
    }
}

TEST(random_use_never_leaves_ptt_on)
{
    host_t h = { 0 };
    int keyed = 0;
    boot();
    for (int i = 0; i < 20000; i++) {
        random_step(&h, 0xF);
        bool serial = h.dtr && !h.rts;      /* default routing */
        EXPECT(!ptt1() || serial || (h.gpio & 4), "[step %d: PTT1 on, nothing asks for it]", i);
        EXPECT(!ptt2() || (h.gpio & 8), "[step %d: PTT2 on, nothing asks for it]", i);
        EXPECT(sim_irqs_on(), "[step %d]", i);
        keyed += ptt1();
    }
    REQUIRE(keyed > 1000);                  /* the run did exercise PTT */
    EXPECT_EQ(usb_calls_from_isr, 0);
}

TEST(random_use_with_any_routing_never_leaves_ptt_on)
{
    for (int run = 0; run < 100; run++) {
        host_t h = { 0 };
        seed = 1000 + run;
        sim_chip_reset();
        host_usb_reset();
        boot();
        /* One source per output, so no other source can cover up a lost release */
        settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = 0x100u << rnd(5);
        settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] = 0x100u << rnd(5);
        tud_cdc_line_state_cb(0, false, false);
        for (int i = 0; i < 200; i++) { random_step(&h, 0); }
        host_stream(SPEAKER, false);
        if (h.dtr || h.rts) { tud_cdc_line_state_cb(0, false, false); }
        drain_serial();
        timeouts_run(5000);
        EXPECT(!ptt1() && !ptt2(), "[run %d: still keyed, routing %x / %x]", run,
               (unsigned) settingsRegMap[SETTINGS_REG_AIOC_IOMUX0], (unsigned) settingsRegMap[SETTINGS_REG_AIOC_IOMUX1]);
    }
}

/* ---- 2: maximum transmit time ---- */

static enum { BY_CM108, BY_SERIAL, BY_AUDIO } keyed_by;
static bool early, late, was_keyed;
#define PASSES(ms) ((ms) / 100)         /* each main loop pass is 100 ms here */

static void hold_ptt(unsigned pass)
{
    if (keyed_by == BY_CM108) { host_gpio(4); }             /* also when repeated all the time */
    if (keyed_by == BY_SERIAL) { tud_cdc_line_state_cb(0, true, false); }
    if (keyed_by == BY_AUDIO) {
        if (pass == 1) {
            settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
            host_stream(SPEAKER, true);
            play(0, 5 * 48);
        }
        play(20000, 96);
    }
    for (int i = 0; i < 100; i++) { HAL_IncTick(); }
    if (pass > 2 && pass < PASSES(IO_PTT_MAX_KEYED_MS - 1000)) { early |= !ptt1(); was_keyed |= ptt1(); }
    if (pass > PASSES(IO_PTT_MAX_KEYED_MS + 1000)) { late |= ptt1(); }
}
static void check_limit(int source)
{
    keyed_by = source;
    REQUIRE(run_firmware(RCC_CSR_PORRSTF, PASSES(2 * IO_PTT_MAX_KEYED_MS + 60000), hold_ptt) == 1);
    REQUIRE(was_keyed);
    EXPECT(!early, "[released before the limit]");
    EXPECT(!late, "[keyed longer than %lu minutes]", IO_PTT_MAX_KEYED_MS / 60000);
}
TEST(ptt_time_limit_protects_a_handheld)
{
    EXPECT(IO_PTT_MAX_KEYED_MS >= 3 * 60000 && IO_PTT_MAX_KEYED_MS <= 10 * 60000);
}
TEST(cm108_ptt_has_a_time_limit) { check_limit(BY_CM108); }
TEST(serial_ptt_has_a_time_limit) { check_limit(BY_SERIAL); }
TEST(audio_ptt_has_a_time_limit) { check_limit(BY_AUDIO); }

TEST(ptt_works_again_after_the_time_limit)
{
    boot();
    sim_tick_ms = 0xFFFFFFFF - 1000;        /* the clock wraps meanwhile */
    host_gpio(4 | 8);
    sim_tick_ms += IO_PTT_MAX_KEYED_MS - 1;
    IO_Task();
    EXPECT(ptt1() && ptt2());
    sim_tick_ms += 1;
    IO_Task();
    EXPECT(!ptt1() && !ptt2());
    tud_cdc_line_state_cb(0, true, false);  /* another program may still transmit */
    EXPECT(ptt1());
    tud_cdc_line_state_cb(0, false, false);
    EXPECT(!ptt1());
    host_gpio(0);
    host_gpio(4);
    IO_Task();
    EXPECT(ptt1());
}

TEST(short_transmissions_do_not_add_up)
{
    boot();
    for (int i = 0; i < 20; i++) {
        host_gpio(4);
        sim_tick_ms += IO_PTT_MAX_KEYED_MS / 2;
        IO_Task();
        EXPECT(ptt1());
        host_gpio(0);
    }
}

/* ---- the computer goes away ---- */

static void (*const gone[])(void);
static void suspend(void) { tud_suspend_cb(false); }
static void (*const gone[])(void) = { suspend, tud_umount_cb, host_usb_reset };
TEST(ptt_is_released_when_the_computer_is_gone)
{
    for (int g = 0; g < 3; g++) {
        for (int src = 0; src < 3; src++) {
            sim_chip_reset();
            boot();
            settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] |= SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
            if (src == 0) { host_gpio(4 | 8); }
            if (src == 1) { tud_cdc_line_state_cb(0, true, false); }
            if (src == 2) { host_stream(SPEAKER, true); play(20000, 6 * 48); }
            REQUIRE(ptt1());
            gone[g]();
            EXPECT(!ptt1() && !ptt2(), "[event %d, source %d]", g, src);
            timeouts_run(5000);
            EXPECT(!ptt1() && !ptt2());
            host_gpio(4);                   /* and it can transmit again afterwards */
            EXPECT(ptt1());
        }
    }
}

TEST(ptt_is_released_when_usb_is_not_ready_for_any_reason)
{
    boot();
    host_gpio(4);
    USB_Task();
    REQUIRE(ptt1());
    usb_ready = false;                      /* no callback at all */
    USB_Task();
    EXPECT(!ptt1());
}

TEST(beacon_continues_without_a_computer)
{
    Settings_Init();
    settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] = 1 | 20 << 8 | 32768u << 16;
    Settings_Store();
    boot();
    FoxHunt_Tick();
    REQUIRE(ptt1());
    tud_suspend_cb(false);                  /* a power bank looks like a sleeping computer */
    usb_ready = false;
    USB_Task();
    EXPECT(ptt1());
}

TEST(changing_ptt_routing_releases_ptt)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    host_reg_write(0x01, SETTINGS_REG_AIOC_IOMUX0, 0);
    EXPECT(!ptt1());
    host_reg_write(0x10, 0, 0);
    host_gpio(4);
    REQUIRE(ptt1());
    host_reg_write(0x10, 0, 0);
    EXPECT(!ptt1());
}

TEST(any_source_holds_ptt_until_the_last_one_lets_go)
{
    boot();
    host_gpio(4);
    tud_cdc_line_state_cb(0, true, false);
    host_gpio(0);
    EXPECT(ptt1());
    tud_cdc_line_state_cb(0, false, false);
    EXPECT(!ptt1());
}

TEST(longest_beacon_ends_by_itself)
{
    long samples = 0;
    Settings_Init();
    settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] = 1 | 20 << 8 | 32768u << 16;
    for (int i = 0; i < 4; i++) { settingsRegMap[SETTINGS_REG_FOXHUNT_MSG0 + i] = 0x30303030; }    /* sixteen 0s */
    Settings_Store();
    boot();
    FoxHunt_Tick();
    REQUIRE(ptt1());
    while (ptt1() && samples < 48000 * 60) { foxhunt_tick(); samples++; }
    EXPECT(!ptt1(), "[still keyed after a minute]");
}

/* ---- 3: PTT1 and serial output share a wire ---- */

static void audio_ptt_now(void)
{
    host_stream(SPEAKER, true);
    play(20000, 6 * 48);
}

TEST(no_source_keys_ptt1_during_serial_output)
{
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] |= SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
    settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] |= 1;
    host_serial_write("programming", 11);
    REQUIRE(USART1->CR1 & USART_CR1_TE);
    host_gpio(4);
    EXPECT(!ptt1(), "[CM108]");
    tud_cdc_line_state_cb(0, true, false);
    EXPECT(!ptt1(), "[serial DTR]");
    audio_ptt_now();
    EXPECT(!ptt1(), "[audio]");
    FoxHunt_Tick();
    EXPECT(!ptt1(), "[beacon]");
    EXPECT_EQ(line_conflicts, 0);
}

TEST(refused_ptt_does_not_corrupt_data_or_key_later)
{
    uint8_t got[16];
    boot();
    host_serial_write("programming", 11);
    host_gpio(4);
    EXPECT_EQ(uart_radio_receives(got, sizeof(got)), 11);
    EXPECT(!memcmp(got, "programming", 11));
    timeouts_run(1000);
    EXPECT(!ptt1());                        /* must not start transmitting by surprise */
    host_gpio(0);
    host_gpio(4);
    EXPECT(ptt1());                         /* a new request works */
}

TEST(refused_ptt_is_not_reported_as_on)
{
    boot();
    host_serial_write("x", 1);
    host_gpio(4);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_INFO_AIOC0) & SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK, 0);
}

TEST(serial_output_turns_ptt1_off_with_led_and_status)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1() && LedStates[1]);
    host_serial_write("x", 1);
    EXPECT(!ptt1());
    EXPECT(!LedStates[1]);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_INFO_AIOC0) & SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK, 0);
}

TEST(ptt2_has_its_own_wire_and_still_works)
{
    boot();
    host_serial_write("x", 1);
    host_gpio(8);
    EXPECT(ptt2());
    host_gpio(0);
    EXPECT(!ptt2());
}

TEST(overlap_protection_follows_its_setting)
{
    boot();                                 /* TXFRCPTT 0: for boards with the split pad cut */
    settingsRegMap[SETTINGS_REG_SERIAL_CTRL] &= ~SETTINGS_REG_SERIAL_CTRL_TXFRCPTT_MASK;
    host_serial_write("x", 1);
    host_gpio(4);
    EXPECT(ptt1());
    host_gpio(0);
    settingsRegMap[SETTINGS_REG_SERIAL_CTRL] |= SETTINGS_REG_SERIAL_CTRL_TXFRCPTT_PTT2_MASK;
    host_gpio(8);
    EXPECT(!ptt2());
}

static void interrupt_keys_ptt(void) { IO_PTTRequest(IO_PTT_SRC_VPTT, IO_PTT_MASK_PTT1); }
TEST(ptt_from_an_interrupt_while_serial_output_starts)
{
    boot();
    sim_on_irq_enable = interrupt_keys_ptt;     /* the worst moment, every time */
    host_serial_write("abc", 3);
    sim_on_irq_enable = NULL;
    REQUIRE(USART1->CR1 & USART_CR1_TE);
    EXPECT(!ptt1());
}

TEST(random_use_never_overlaps_ptt1_and_serial_output)
{
    host_t h = { 0 };
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = 0x1F0F;      /* every source at once */
    for (int i = 0; i < 20000; i++) {
        random_step(&h, 0xF);
        EXPECT(line_conflicts == 0, "[step %d]", i);
    }
}

/* ---- 4: pin setup ---- */

typedef struct { char port; int pin; char mode; bool open_drain; char pull; int af; const char *net; } pin_t;
/* Mode: I input, O output, F peripheral, A analog. Pull: - none, U up, D down.
 * Checked against the 1.0 and 1.2 schematics. NC1.0: not connected on 1.0 boards. */
static const pin_t approved[] = {
    { 'A',  0, 'O', 0, 'D', 0,  "PTT2 transistor" },
    { 'A',  1, 'O', 0, 'D', 0,  "PTT1 transistor" },
    { 'A',  3, 'O', 1, '-', 0,  "transmit attenuator, may only pull low" },
    { 'A',  4, 'A', 0, '-', 0,  "audio to radio" },
    { 'A',  5, 'A', 0, '-', 0,  "audio from radio, amplified, NC1.0" },
    { 'A',  6, 'A', 0, '-', 0,  "input bias, NC1.0" },
    { 'A',  8, 'F', 0, '-', 0,  "clock output, not connected" },
    { 'A',  9, 'F', 0, 'U', 7,  "serial to radio" },
    { 'A', 10, 'F', 0, 'U', 7,  "serial from radio" },
    { 'A', 11, 'F', 0, '-', 14, "USB D-" },
    { 'A', 12, 'F', 0, '-', 14, "USB D+" },
    { 'B',  0, 'F', 0, '-', 2,  "sample clock, not connected" },
    { 'B',  2, 'A', 0, '-', 0,  "audio from radio" },
    { 'B',  3, 'F', 0, '-', 0,  "debug output" },
    { 'B',  6, 'I', 0, 'U', 0,  "IN1, on the PTT1 wire, NC1.0" },
    { 'B',  7, 'I', 0, 'U', 0,  "IN2, on the PTT2 wire, NC1.0" },
    { 'B',  8, 'F', 0, '-', 2,  "LEDs" },
    { 'B',  9, 'F', 0, '-', 2,  "LEDs" },
};
static void check_pins(void)
{
    uint16_t want[6] = { 0 };
    for (unsigned i = 0; i < sizeof(approved) / sizeof(*approved); i++) {
        const pin_t *p = &approved[i];
        GPIO_TypeDef *g = p->port == 'A' ? GPIOA : GPIOB;
        want[p->port - 'A'] |= 1 << p->pin;
        char mode = "IOFA"[(g->MODER >> (2 * p->pin)) & 3], pull = "-UD?"[(g->PUPDR >> (2 * p->pin)) & 3];
        EXPECT(mode == p->mode, "[P%c%d %s: mode %c, approved %c]", p->port, p->pin, p->net, mode, p->mode);
        EXPECT(((g->OTYPER >> p->pin) & 1) == p->open_drain, "[P%c%d %s: drive type]", p->port, p->pin, p->net);
        EXPECT(pull == p->pull, "[P%c%d %s: pull %c, approved %c]", p->port, p->pin, p->net, pull, p->pull);
        if (mode == 'F') { EXPECT(((g->AFR[p->pin / 8] >> (4 * (p->pin % 8))) & 15) == p->af, "[P%c%d %s: function]", p->port, p->pin, p->net); }
    }
    /* Includes the debug pins A13 and A14, needed for recovery */
    for (int i = 0; i < 6; i++) { EXPECT(gpio_configured[i] == want[i], "[port %c: pins %04x in use, approved %04x]", 'A' + i, gpio_configured[i], want[i]); }
}

TEST(pins_match_the_approved_table)
{
    REQUIRE(run_firmware(RCC_CSR_PORRSTF, 5, NULL) == 1);
    check_pins();
}

TEST(pins_stay_as_approved_in_use_and_for_every_setting)
{
    host_t h = { 0 };
    REQUIRE(run_firmware(RCC_CSR_PORRSTF, 5, NULL) == 1);
    for (int i = 0; i < 5000; i++) {
        if (i % 50 == 0) { host_reg_write(0x01, 1 + rnd(0x9F), rnd(0xFFFFFFFF)); }
        random_step(&h, 0xF);
    }
    check_pins();
}

/* ---- 5: flash ---- */

static void check_flash_protection_untouched(void)
{
    EXPECT(!flash_outside_settings);
    EXPECT_EQ(FLASH->OPTKEYR, 0);           /* unlocking these can lock the chip for good */
    EXPECT_EQ(FLASH->CR, 0);
    EXPECT_EQ(FLASH->AR, 0);
}

TEST(only_the_store_command_writes_flash)
{
    boot();
    for (int ctrl = 0; ctrl < 256; ctrl++) {
        if (ctrl & 0x20) { continue; }      /* reboot: does not return */
        unsigned erases = flash_erases, programs = flash_programs;
        host_reg_write(ctrl, SETTINGS_REG_AUDIO_TX, ctrl);
        EXPECT(flash_erases - erases == !!(ctrl & 0x80), "[command %02x]", ctrl);
        EXPECT(flash_programs - programs == (ctrl & 0x80 ? 0xC0 + 1 : 0), "[command %02x]", ctrl);
        EXPECT(flash_locked);
    }
    check_flash_protection_untouched();
}

TEST(normal_use_does_not_wear_flash)
{
    host_t h = { 0 };
    REQUIRE(run_firmware(RCC_CSR_PORRSTF, 1000, NULL) == 1);
    for (int i = 0; i < 5000; i++) { random_step(&h, 0xF); }
    tud_suspend_cb(false);
    EXPECT_EQ(flash_erases, 0);
    EXPECT_EQ(flash_programs, 0);
    check_flash_protection_untouched();
}

/* ---- 6: always recoverable ---- */

static uint32_t *const saved = (uint32_t *) 0x0801F000;
static bool keyed_at_start;
static void note_ptt(unsigned pass) { if (pass == 1) { keyed_at_start = ptt1() || ptt2(); } }

static void check_recoverable(int trial)
{
    sim_chip_reset();
    sim_power_cycle_ram();
    wwdg_started = false;
    keyed_at_start = true;
    EXPECT(run_firmware(RCC_CSR_PORRSTF, 3, note_ptt) == 1, "[trial %d: did not reach the main loop]", trial);
    EXPECT(!keyed_at_start, "[trial %d: transmits at power-on]", trial);
    EXPECT(sim_irqs_on(), "[trial %d]", trial);
    tud_dfu_runtime_reboot_to_dfu_cb();
    EXPECT(wwdg_started, "[trial %d: no firmware update mode]", trial);
    host_reg_write(0x10, 0, 0);             /* defaults, then store */
    host_reg_write(0x80, 0, 0);
    sim_power_cycle_ram();
    Settings_Init();
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], 0x73881209);
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_AIOC_IOMUX0], 0x404);
}

TEST(any_saved_settings_can_be_recovered_from)
{
    static const uint32_t fill[] = { 0xFFFFFFFF, 0, 0x55555555, 0xAAAAAAAA };
    for (int t = 0; t < 300; t++) {
        for (int i = 0; i < 256; i++) { saved[i] = t < 4 ? fill[t] : rnd(0xFFFFFFFF); }
        if (t < 4 || t % 4) {
            saved[SETTINGS_REG_MAGIC] = SETTINGS_REG_MAGIC_DEFAULT;
            saved[SETTINGS_FLASH_CHECKSUM] = Settings_Checksum(saved);
        }
        check_recoverable(t);
    }
}

TEST(update_mode_works_while_transmitting)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    tud_dfu_runtime_reboot_to_dfu_cb();
    EXPECT(wwdg_started);
    EXPECT(!ptt1());
    sim_chip_reset();                       /* reset releases every pin */
    EXPECT(!ptt1());
    EXPECT_EQ(run_firmware(RCC_CSR_WWDGRSTF, 1, NULL), 2);
    EXPECT(!ptt1());
}
