#include "test.h"
#include "usb_audio.h"
#include "usb_descriptors.h"

#define MIC      ITF_NUM_AUDIO_STREAMING_IN
#define SPEAKER  ITF_NUM_AUDIO_STREAMING_OUT
#define MIDDLE   32768
#define FRAME    48

static void play_constant(int16_t v, int frames)
{
    int16_t s[FRAME];
    for (int i = 0; i < FRAME; i++) { s[i] = v; }
    while (frames--) { host_play(s, FRAME); }
}
static void start_speaker(int16_t v)
{
    host_stream(SPEAKER, true);
    play_constant(v, 5);
}
static int16_t mic_sample(uint16_t raw)
{
    int16_t s = 0x7ABC;
    audio_adc_sample(raw);
    EXPECT_EQ(host_record(&s, 1), 1);
    return s;
}

TEST(all_sample_rates_are_accurate)
{
    static const int rates[] = { 48000, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };
    boot();
    for (int i = 0; i < 8; i++) {
        EXPECT(host_audio_set(AUDIO_CTRL_ID_SPK_CLOCK, AUDIO_CS_CTRL_SAM_FREQ, 0, rates[i], 4));
        EXPECT(host_audio_set(AUDIO_CTRL_ID_MIC_CLOCK, AUDIO_CS_CTRL_SAM_FREQ, 0, rates[i], 4));
        EXPECT_NEAR(CORE_HZ / (TIM6->ARR + 1.0), rates[i], rates[i] * 100e-6);
        EXPECT_NEAR(CORE_HZ / (TIM3->ARR + 1.0), rates[i], rates[i] * 100e-6);
        EXPECT(host_audio_get(AUDIO_CTRL_ID_SPK_CLOCK, AUDIO_CS_CTRL_SAM_FREQ, 0, AUDIO_CS_REQ_CUR));
        EXPECT_EQ(*(uint32_t *) usb_ctrl, rates[i]);
    }
}

TEST(advertised_rates_and_volume_range)
{
    boot();
    EXPECT(host_audio_get(AUDIO_CTRL_ID_MIC_CLOCK, AUDIO_CS_CTRL_SAM_FREQ, 0, AUDIO_CS_REQ_RANGE));
    EXPECT_EQ(usb_ctrl[0], 8);
    EXPECT_EQ(usb_ctrl_len, 2 + 8 * 12);
    EXPECT(host_audio_get(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, AUDIO_CS_REQ_RANGE));
    EXPECT_EQ(usb_ctrl_len, 8);
    EXPECT_EQ(*(int16_t *) (usb_ctrl + 2), -96 * 256);
    EXPECT_EQ(*(int16_t *) (usb_ctrl + 4), 0);
}

TEST(microphone_samples_are_centred_and_unclipped)
{
    boot();
    audio_adc_sample(0xFFF0);
    int16_t s;
    EXPECT_EQ(host_record(&s, 1), 0);           /* nothing before the host opens it */
    host_stream(MIC, true);
    EXPECT_EQ(mic_sample(0x8000), 0);
    EXPECT_NEAR(mic_sample(0xFFF0), 32752, 1);
    EXPECT_NEAR(mic_sample(0x0000), -32768, 1);
    EXPECT_NEAR(mic_sample(0xC000), 16384, 1);
    host_stream(MIC, false);
    audio_adc_sample(0xFFF0);
    EXPECT_EQ(host_record(&s, 1), 0);
}

TEST(microphone_volume_and_mute)
{
    boot();
    host_stream(MIC, true);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, -20 * 256, 2);
    EXPECT_NEAR(mic_sample(0xC000), 1638, 2);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_MUTE, 1, 1, 1);
    EXPECT_EQ(mic_sample(0xC000), 0);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_MUTE, 1, 0, 1);
    EXPECT_NEAR(mic_sample(0xC000), 1638, 2);
}

TEST(receive_gain_setting_selects_the_amplifier)
{
    boot();
    for (uint32_t g = 0; g <= 4; g++) {
        settingsRegMap[SETTINGS_REG_AUDIO_RX] = g << 16;
        host_stream(MIC, true);
        EXPECT_EQ(!!(ADC2->CR & ADC_CR_ADSTART), g == 0);   /* direct input */
        EXPECT_EQ(!!(ADC1->CR & ADC_CR_ADSTART), g != 0);   /* through the amplifier */
        if (g) { EXPECT_EQ((OPAMP1->CSR >> 14) & 3, g - 1); }   /* 2x 4x 8x 16x */
        EXPECT_EQ(mic_sample(0x8000), 0);
        host_stream(MIC, false);
    }
}

TEST(playback_waits_for_five_frames)
{
    boot();
    EXPECT_EQ(DAC1->DHR12L1, MIDDLE);
    host_stream(SPEAKER, true);
    play_constant(1000, 4);
    EXPECT_EQ(audio_dac_tick(), MIDDLE);
    play_constant(1000, 1);
    EXPECT_NEAR(audio_dac_tick(), MIDDLE + 1000, 1);
}

TEST(playback_full_scale_and_underrun)
{
    boot();
    start_speaker(32767);
    EXPECT_NEAR(audio_dac_tick(), 65535, 1);
    for (int i = 1; i < 5 * FRAME; i++) { audio_dac_tick(); }
    EXPECT_EQ(audio_dac_tick(), MIDDLE);        /* nothing left: silence */
    play_constant(-32768, 1);
    EXPECT_NEAR(audio_dac_tick(), 0, 1);
}

TEST(speaker_volume_and_mute)
{
    boot();
    start_speaker(16384);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, (int) (-6.5 * 256), 2);
    EXPECT_NEAR(audio_dac_tick() - MIDDLE, 16384 * pow(10, -6.5 / 20), 2);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_MUTE, 1, 1, 1);
    EXPECT_EQ(audio_dac_tick(), MIDDLE);
}

TEST(transmit_boost_setting)
{
    boot();
    start_speaker(0);
    EXPECT(!(GPIOA->ODR & GPIO_PIN_3));
    host_stream(SPEAKER, false);
    settingsRegMap[SETTINGS_REG_AUDIO_TX] = 0x100;
    start_speaker(0);
    EXPECT(GPIOA->ODR & GPIO_PIN_3);
}

static uint32_t feedback_after(uint32_t clocks)
{
    TIM2->CNT += clocks;
    tud_audio_feedback_interval_isr(0, 0, 0);
    return fb_value;
}
TEST(playback_rate_feedback)
{
    boot();
    feedback_after(72000);
    EXPECT_EQ(feedback_after(72000), 48 << 16);         /* exactly 1 ms: 48 samples */
    EXPECT_NEAR(feedback_after(72072), 48.048 * 65536, 2);
    EXPECT_EQ(feedback_after(144000), 49 << 16);        /* never beyond one sample off */
    EXPECT_EQ(feedback_after(36000), 47 << 16);
    TIM2->CNT = 0xFFFFFF00;
    tud_audio_feedback_interval_isr(0, 0, 0);
    EXPECT_EQ(feedback_after(72000), 48 << 16);         /* counter wraps */
}

TEST(playing_audio_does_not_key_by_default)
{
    boot();
    start_speaker(30000);
    for (int i = 0; i < 100; i++) { audio_dac_tick(); }
    EXPECT(!ptt1() && !ptt2());
}

TEST(audio_keyed_ptt_with_tail)
{
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
    start_speaker(16);                          /* at the threshold: still quiet */
    audio_dac_tick();
    EXPECT(!ptt1());
    host_stream(SPEAKER, false);
    for (int i = 0; i < 5 * FRAME; i++) { audio_dac_tick(); }
    start_speaker(18);
    for (int i = 0; i < 5 * FRAME; i++) { audio_dac_tick(); }
    EXPECT(ptt1());
    EXPECT(!ptt2());
    for (int i = 0; i < 5 * FRAME; i++) { audio_dac_tick(); }
    timeouts_run(19);                           /* default tail is 20 ms */
    EXPECT(ptt1());
    timeouts_run(2);
    EXPECT(!ptt1());
}

TEST(received_audio_signals_squelch_with_tail)
{
    boot();
    host_stream(MIC, true);
    mic_sample(0x8000 + 256);                   /* at the threshold */
    EXPECT_EQ(hid_count, 0);
    mic_sample(0x9000);
    EXPECT_EQ(hid_last[0], 0x02);               /* volume down means squelch open */
    host_hid_poll();
    timeouts_run(198);
    EXPECT_EQ(hid_last[0], 0x02);
    timeouts_run(3);                            /* default tail is 200 ms */
    EXPECT_EQ(hid_last[0], 0);
    EXPECT(!ptt1() && !ptt2());
}

TEST(muted_microphone_gives_no_squelch)
{
    boot();
    host_stream(MIC, true);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_MUTE, 1, 1, 1);
    mic_sample(0xF000);
    EXPECT_EQ(hid_count, 0);
}

TEST(unknown_audio_requests_are_refused)
{
    boot();
    EXPECT(!host_audio_set(0x55, AUDIO_FU_CTRL_MUTE, 1, 1, 1));
    EXPECT(!host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, 9, 1, 1, 1));
    EXPECT(!host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_MUTE, 1, 1, 2));  /* wrong length */
    EXPECT(!host_audio_get(0x55, AUDIO_FU_CTRL_MUTE, 1, AUDIO_CS_REQ_CUR));
}

TEST(channel_number_is_checked_on_write)
{
    boot();
    for (int ch = 2; ch < 256; ch++) {
        EXPECT(!host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, ch, 0, 2));
        EXPECT(!host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_MUTE, ch, 0, 1));
        EXPECT(!host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_VOLUME, ch, 0, 2));
        EXPECT(!host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_MUTE, ch, 0, 1));
    }
}

TEST(channel_number_is_checked_on_read)
{
    boot();
    for (int ch = 2; ch < 256; ch++) {
        EXPECT(!host_audio_get(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, ch, AUDIO_CS_REQ_CUR));
        EXPECT(!host_audio_get(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_MUTE, ch, AUDIO_CS_REQ_CUR));
        EXPECT(!host_audio_get(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_VOLUME, ch, AUDIO_CS_REQ_CUR));
        EXPECT(!host_audio_get(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_MUTE, ch, AUDIO_CS_REQ_CUR));
    }
}

TEST(microphone_volume_has_fine_steps)
{
    boot();
    host_stream(MIC, true);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, -128, 2);     /* -0.5 dB */
    EXPECT_NEAR(mic_sample(0xC000), 16384 * pow(10, -0.5 / 20), 5);
}

TEST(master_mute_works)
{
    boot();
    start_speaker(16384);
    REQUIRE(host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_MUTE, 0, 1, 1));
    EXPECT_EQ(audio_dac_tick(), MIDDLE);
}

TEST(absurd_sample_rate_is_refused)
{
    boot();
    for (int clock = 0; clock < 2; clock++) {
        static const int bad[] = { 0, 1, 7999, 48001, 96000, 4000000, -1 };
        for (int i = 0; i < 7; i++) {
            EXPECT(!host_audio_set(clock ? AUDIO_CTRL_ID_SPK_CLOCK : AUDIO_CTRL_ID_MIC_CLOCK, AUDIO_CS_CTRL_SAM_FREQ, 0, bad[i], 4));
        }
    }
    EXPECT(CORE_HZ / (TIM3->ARR + 1.0) <= 48100);
    EXPECT(CORE_HZ / (TIM6->ARR + 1.0) <= 48100, "[%g interrupts/s]", CORE_HZ / (TIM6->ARR + 1.0));
}

TEST(average_buffer_level_starts_at_the_real_level)
{
    boot();
    start_speaker(0);
    EXPECT_NEAR(host_reg_read(SETTINGS_REG_INFO_AUDIO10), 480, 5);
}

TEST(opening_microphone_keeps_the_ptt_tail_timer)
{
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
    start_speaker(20000);
    for (int i = 0; i < 5 * FRAME; i++) { audio_dac_tick(); }
    REQUIRE(ptt1());
    timeouts_run(5);
    host_stream(MIC, true);
    timeouts_run(5000);
    EXPECT(!ptt1());
}

TEST(ptt_state_is_in_its_documented_register)
{
    boot();
    host_gpio(4);
    REQUIRE(ptt1());
    EXPECT(host_reg_read(SETTINGS_REG_INFO_AIOC0) & SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK);
}

TEST(master_and_channel_volume_combine)
{
    boot();
    start_speaker(16384);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 0, -6 * 256, 2);
    EXPECT_NEAR(audio_dac_tick() - MIDDLE, 16384 * pow(10, -6 / 20.), 2);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, -6 * 256, 2);
    EXPECT_NEAR(audio_dac_tick() - MIDDLE, 16384 * pow(10, -12 / 20.), 2);
    host_stream(MIC, true);
    host_audio_set(AUDIO_CTRL_ID_MIC_FUNIT, AUDIO_FU_CTRL_VOLUME, 0, -6 * 256, 2);
    EXPECT_NEAR(mic_sample(0xC000), 16384 * pow(10, -6 / 20.), 2);
}

TEST(volume_limits)
{
    boot();
    start_speaker(16384);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, 10 * 256, 2);      /* above the maximum */
    EXPECT_NEAR(audio_dac_tick() - MIDDLE, 16384, 1);
    host_audio_set(AUDIO_CTRL_ID_SPK_FUNIT, AUDIO_FU_CTRL_VOLUME, 1, -32768, 2);        /* code for silence */
    EXPECT_EQ(audio_dac_tick(), MIDDLE);
}

TEST(output_rests_in_the_middle_after_playback)
{
    boot();
    start_speaker(20000);
    REQUIRE(audio_dac_tick() > 50000);
    host_stream(SPEAKER, false);
    EXPECT_EQ(audio_dac_tick(), MIDDLE);
}

TEST(squelch_tail_survives_opening_a_stream)
{
    boot();
    host_stream(MIC, true);
    mic_sample(0x9000);
    host_hid_poll();
    host_stream(SPEAKER, true);
    timeouts_run(5000);
    EXPECT_EQ(hid_last[0], 0);
}

TEST(status_bits_do_not_overlap)
{
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VPTT_MASK;
    start_speaker(20000);
    for (int i = 0; i < 10; i++) { audio_dac_tick(); }
    EXPECT_EQ(host_reg_read(SETTINGS_REG_INFO_AIOC0), SETTINGS_REG_INFO_AIOC0_PTT1STATE_MASK | SETTINGS_REG_INFO_AIOC0_VPTTSTATE_MASK);
    EXPECT_EQ(host_reg_read(SETTINGS_REG_INFO_AUDIO0), 2u << 28);      /* playing, nothing muted */
}
