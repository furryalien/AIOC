#include "test.h"
#include "usb.h"
#include "usb_descriptors.h"

void TIM4_IRQHandler(void);

TEST(boots_unkeyed_with_watchdog_running)
{
    EXPECT_EQ(run_firmware(RCC_CSR_PORRSTF, 50, NULL), 1);
    EXPECT(!ptt1() && !ptt2());
    EXPECT(sim_irqs_on());
    EXPECT(usb_started && iwdg_started);
    EXPECT(clock_guarded);                  /* a dead crystal must not hang it for good */
    EXPECT_EQ(usb_tasks, 50);               /* USB is served on every pass */
    double ms = (iwdg_reload + 1) * iwdg_prescaler / 40.0;
    EXPECT(ms > 100 && ms < 300, "[%g ms]", ms);
    /* PTT pins are outputs; inputs stay inputs */
    EXPECT_EQ(GPIOA->MODER & 0xF, 0x5);
    EXPECT_EQ((GPIOB->MODER >> 12) & 0xF, 0);
}

TEST(only_the_dfu_reset_enters_the_bootloader)
{
    EXPECT_EQ(run_firmware(RCC_CSR_IWDGRSTF, 1, NULL), 1);
    EXPECT_EQ(run_firmware(RCC_CSR_WWDGRSTF, 1, NULL), 2);
}

TEST(dfu_request_starts_the_reset_timer)
{
    tud_dfu_runtime_reboot_to_dfu_cb();
    EXPECT(wwdg_started);
    EXPECT(wwdg_counter > 0x40 && wwdg_counter <= 0x7F);    /* outside this it resets at once */
}

TEST(interrupt_priorities)
{
    boot();         /* lower number wins: audio must not wait for serial, nor serial for USB */
    EXPECT(sim_nvic_get_priority(TIM6_DAC1_IRQn) < sim_nvic_get_priority(USART1_IRQn));
    EXPECT(sim_nvic_get_priority(ADC1_2_IRQn) < sim_nvic_get_priority(USART1_IRQn));
    EXPECT(sim_nvic_get_priority(USART1_IRQn) < sim_nvic_get_priority(USB_LP_IRQn));
    EXPECT(sim_nvic_get_priority(USB_LP_IRQn) < sim_nvic_get_priority(TIM4_IRQn));
}

static void led_ticks(int n) { while (n--) { TIM4_IRQHandler(); } }
TEST(led_follows_ptt)
{
    boot();
    led_ticks(1);
    uint32_t idle = TIM4->CCR4;
    host_gpio(4);
    led_ticks(1);
    EXPECT(TIM4->CCR4 > idle + 100);
    host_gpio(0);
    led_ticks(1);
    EXPECT_EQ(TIM4->CCR4, idle);
}

TEST(led_blinks_on_serial_data_then_rests)
{
    boot();
    led_ticks(1);
    uint32_t idle = TIM4->CCR3, bright = 0;
    uart_radio_sends((const uint8_t *) "x", 1);
    for (int i = 0; i < 0x1000; i++) { led_ticks(1); bright += TIM4->CCR3 != idle; }
    EXPECT(bright > 0);
    EXPECT_EQ(TIM4->CCR3, idle);
}

static const char *string(int i)
{
    static char s[64];
    const uint8_t *d = (const uint8_t *) tud_descriptor_string_cb(i, 0x409);
    REQUIRE(d && d[1] == 3 && d[0] <= 64);
    int n = 0;
    for (int k = 2; k < d[0]; k += 2) { EXPECT_EQ(d[k + 1], 0); s[n++] = d[k]; }
    s[n] = 0;
    return s;
}
TEST(usb_identity)
{
    boot();
    const tusb_desc_device_t *d = (const void *) tud_descriptor_device_cb();
    EXPECT_EQ(sizeof(*d), 18);
    EXPECT_EQ(d->idVendor, 0x1209);
    EXPECT_EQ(d->idProduct, 0x7388);
    EXPECT(!strcmp(string(STR_IDX_MANUFACTURER), "AIOC"));
    EXPECT(!strcmp(string(STR_IDX_PRODUCT), "All-In-One-Cable"));
    EXPECT(!strcmp(string(STR_IDX_SERIAL), "4df4abcd"), "[%s]", string(STR_IDX_SERIAL));
    EXPECT(!tud_descriptor_string_cb(99, 0));
    host_reg_write(0x01, SETTINGS_REG_USBID, 0x000C0D8C);
    d = (const void *) tud_descriptor_device_cb();
    EXPECT_EQ(d->idVendor, 0x0D8C);
    EXPECT_EQ(d->idProduct, 0x000C);
}

TEST(macos_gets_its_own_feedback_format)
{
    boot();
    tud_descriptor_device_cb();             /* Windows and Linux: configuration comes first */
    const uint8_t *normal = tud_descriptor_configuration_cb(0);
    tud_descriptor_string_cb(0, 0);
    EXPECT(!tud_audio_feedback_format_correction_cb(0));
    tud_descriptor_device_cb();             /* macOS: strings first */
    tud_descriptor_string_cb(0, 0);
    EXPECT(tud_descriptor_configuration_cb(0) != normal);
    EXPECT(tud_audio_feedback_format_correction_cb(0));
}

TEST(protected_sections_can_be_nested)
{
    uint32_t outer = AIOC_EnterCritical();
    uint32_t inner = AIOC_EnterCritical();
    AIOC_ExitCritical(inner);
    EXPECT(!sim_irqs_on());
    LED_MODE(0, LED_MODE_FASTPULSE);
    IO_PTTReleaseAll();
    Settings_InfoUpdate(SETTINGS_REG_INFO_AIOC0, 0, 0);
    EXPECT(!sim_irqs_on());
    AIOC_ExitCritical(outer);
    EXPECT(sim_irqs_on());
}

TEST(squelch_and_ptt2_share_an_led)
{
    boot();
    host_stream(ITF_NUM_AUDIO_STREAMING_IN, true);
    audio_adc_sample(0x9000);
    host_gpio(8);
    host_gpio(0);
    EXPECT(LedStates[0]);                   /* squelch is still open */
    timeouts_run(1000);
    EXPECT(!LedStates[0]);
}
