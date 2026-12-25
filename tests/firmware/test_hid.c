#include "test.h"
#include "usb.h"
#include <setjmp.h>
#include <signal.h>
#include <sys/time.h>

TEST(cm108_gpio3_keys_ptt1_and_gpio4_keys_ptt2)
{
    boot();
    EXPECT(!ptt1() && !ptt2());
    for (int g = 0; g < 16; g++) {
        host_gpio(g);
        EXPECT_EQ(ptt1(), !!(g & 4));
        EXPECT_EQ(ptt2(), !!(g & 8));
    }
    host_gpio(0);
    EXPECT(!ptt1() && !ptt2());
}

TEST(every_cm108_ptt_routing)
{
    boot();
    for (int src = 0; src < 4; src++) {
        settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = 1 << src;
        settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] = 8 >> src;
        for (int g = 0; g < 16; g++) {
            host_gpio(g);
            EXPECT_EQ(ptt1(), !!(g & (1 << src)));
            EXPECT_EQ(ptt2(), !!(g & (8 >> src)));
        }
    }
}

TEST(other_cm108_commands_do_not_key)
{
    uint8_t r[4] = { 0x40, 0x04, 0xFF, 0 };
    boot();
    tud_hid_set_report_cb(0, 0, HID_REPORT_TYPE_OUTPUT, r, 4);
    EXPECT(!ptt1());
    r[0] = 0;
    tud_hid_set_report_cb(0, 0, HID_REPORT_TYPE_OUTPUT, r, 3);      /* wrong length */
    EXPECT(!ptt1());
}

TEST(gpio_change_is_reported_once)
{
    uint8_t r[4];
    boot();
    host_gpio(4);
    EXPECT_EQ(hid_count, 1);
    EXPECT_EQ(hid_last[1], 4);
    host_hid_poll();
    host_gpio(4);
    EXPECT_EQ(hid_count, 1);
    EXPECT_EQ(tud_hid_get_report_cb(0, 0, HID_REPORT_TYPE_INPUT, r, 4), 4);
    EXPECT_EQ(r[1], 4);
}

TEST(registers_over_hid)
{
    boot();
    EXPECT_EQ(host_reg_read(SETTINGS_REG_MAGIC), 0x434F4941);
    host_reg_write(0x01, SETTINGS_REG_AUDIO_TX, 0xA1B2C3D4);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_AUDIO_TX), 0xA1B2C3D4);
    host_reg_write(0x00, SETTINGS_REG_AUDIO_TX, 0);         /* no write strobe: selects only */
    EXPECT_EQ(host_reg_read(SETTINGS_REG_AUDIO_TX), 0xA1B2C3D4);
}

TEST(store_recall_and_default_commands)
{
    boot();
    host_reg_write(0x01, SETTINGS_REG_AUDIO_TX, 0x100);
    host_reg_write(0x80, 0, 0);
    host_reg_write(0x01, SETTINGS_REG_AUDIO_TX, 0x55);
    host_reg_write(0x40, 0, 0);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_AUDIO_TX), 0x100);
    host_reg_write(0x10, 0, 0);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_AUDIO_TX), 0);
}

static sigjmp_buf stuck;
static void on_alarm(int s) { (void) s; siglongjmp(stuck, 1); }
TEST(reboot_command_stops_feeding_the_watchdog)
{
    struct itimerval t = { .it_value.tv_usec = 100000 };
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    signal(SIGALRM, on_alarm);
    if (sigsetjmp(stuck, 1) == 0) {
        setitimer(ITIMER_REAL, &t, NULL);
        host_reg_write(0x20, 0, 0);
        EXPECT(0, "returned, so the watchdog would never fire");
    }
    EXPECT_EQ(iwdg_refreshes, 0);
    EXPECT(!ptt1());
}

TEST(report_descriptor_sizes_match_the_code)
{
    /* CM108 tools rely on 4 byte input and output reports; AIOC settings use 6 bytes */
    const uint8_t *d = tud_hid_descriptor_report_cb(0);
    unsigned size = 0, reports = 0, in = 0, out = 0, feature = 0;
    for (; *d != 0xC0; d += 1 + (*d & 3)) {
        uint8_t v = d[1];
        switch (*d) {
        case 0x75: size = v; break;
        case 0x95: reports = v; break;
        case 0x81: in += size * reports; break;
        case 0x91: out += size * reports; break;
        case 0xB1: feature += size * reports; break;
        }
    }
    EXPECT_EQ(in, 32);
    EXPECT_EQ(out, 32);
    EXPECT_EQ(feature, 48);
}

TEST(input_pins_become_buttons)
{
    boot();
    input_pin(2, true);                     /* default: IN2 is volume up */
    EXPECT_EQ(hid_last[0], 0x01);
    EXPECT_EQ(EXTI->PR & (GPIO_PIN_6 | GPIO_PIN_7), 0);
    host_hid_poll();
    input_pin(2, false);
    EXPECT_EQ(hid_last[0], 0);
    host_hid_poll();
    input_pin(1, true);                     /* IN1 is not routed by default */
    EXPECT_EQ(hid_count, 2);
}

TEST(every_input_button_routing)
{
    static const uint8_t mux[4] = { SETTINGS_REG_CM108_IOMUX0, SETTINGS_REG_CM108_IOMUX1, SETTINGS_REG_CM108_IOMUX2, SETTINGS_REG_CM108_IOMUX3 };
    boot();
    for (int in = 1; in <= 2; in++) {
        for (int b = 0; b < 4; b++) {
            for (int i = 0; i < 4; i++) { settingsRegMap[mux[i]] = i == b ? 0x10000u << (in - 1) : 0; }
            input_pin(in, true);
            EXPECT_EQ(hid_last[0], 1 << b);
            host_hid_poll();
            input_pin(in, false);
            EXPECT_EQ(hid_last[0], 0);
            host_hid_poll();
        }
    }
}

TEST(two_buttons_can_be_held)
{
    boot();
    settingsRegMap[SETTINGS_REG_CM108_IOMUX2] = SETTINGS_REG_CM108_IOMUX2_BTN3SRC_IN1_MASK;
    input_pin(2, true);
    host_hid_poll();
    input_pin(1, true);
    host_hid_poll();
    REQUIRE(hid_count == 2);
    EXPECT_EQ(hid_last[0], 0x01 | 0x04);
}

TEST(release_is_reported_after_a_busy_endpoint)
{
    boot();
    input_pin(2, true);
    input_pin(2, false);                    /* before the host polled */
    host_hid_poll();
    USB_Task();
    host_hid_poll();
    EXPECT_EQ(hid_last[0], 0);
}

TEST(ptt_is_released_when_the_pc_sleeps)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    tud_suspend_cb(false);
    USB_Task();
    timeouts_run(1000);
    EXPECT(!ptt1());
}

TEST(serial_port_activity_keeps_cm108_ptt)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    tud_cdc_line_state_cb(0, false, false);
    EXPECT(ptt1());
}

static void second_edge(void)
{
    static bool done;
    if (done) { return; }
    done = true;
    GPIOB->IDR |= GPIO_PIN_7;               /* released again while the press is being handled */
    EXTI->PR |= GPIO_PIN_7;
}
TEST(edge_during_the_interrupt_is_not_lost)
{
    boot();
    sim_on_irq_enable = second_edge;
    input_pin(2, true);
    EXPECT(EXTI->PR & GPIO_PIN_7);          /* triggers the interrupt again */
}

TEST(squelch_does_not_release_a_held_button)
{
    boot();
    input_pin(2, true);
    host_hid_poll();
    host_stream(ITF_NUM_AUDIO_STREAMING_IN, true);
    audio_adc_sample(0x9000);
    host_hid_poll();
    EXPECT_EQ(hid_last[0], 0x01 | 0x02);
    timeouts_run(1000);
    host_hid_poll();
    EXPECT_EQ(hid_last[0], 0x01);
}

TEST(gpio_state_is_forgotten_when_the_computer_sleeps)
{
    uint8_t r[4];
    boot();
    host_gpio(4);
    tud_suspend_cb(false);
    tud_hid_get_report_cb(0, 0, HID_REPORT_TYPE_INPUT, r, 4);
    EXPECT_EQ(r[1], 0);
}
