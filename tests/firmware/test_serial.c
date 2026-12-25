#include "test.h"
#include "usb_serial.h"

void USART1_IRQHandler(void);

static void line(uint32_t baud, uint8_t bits, uint8_t parity, uint8_t stop)
{
    cdc_line_coding_t c = { baud, stop, parity, bits };
    tud_cdc_line_coding_cb(0, &c);
}

TEST(baud_rates_are_accurate)
{
    static const uint32_t bauds[] = { 1200, 9600, 19200, 38400, 57600, 115200, 230400, 921600 };
    boot();
    EXPECT_NEAR(CORE_HZ / (double) USART1->BRR, 9600, 10);
    for (unsigned i = 0; i < 8; i++) {
        line(bauds[i], 8, 0, 0);
        REQUIRE(USART1->BRR <= 0xFFFF);
        EXPECT_NEAR(CORE_HZ / (double) USART1->BRR, bauds[i], bauds[i] * 0.01);
        EXPECT(USART1->CR1 & USART_CR1_UE);
        EXPECT(sim_irqs_on());
    }
}

TEST(parity_and_stop_bits)
{
    boot();
    line(9600, 8, 0, 0);
    EXPECT_EQ(USART1->CR1 & (USART_CR1_PCE | USART_CR1_PS | USART_CR1_M0), 0);
    EXPECT_EQ(USART1->CR2 & USART_CR2_STOP, 0);
    line(9600, 8, 1, 2);    /* odd, 2 stop: the parity bit makes the frame 9 bits */
    EXPECT_EQ(USART1->CR1 & (USART_CR1_PCE | USART_CR1_PS | USART_CR1_M0), USART_CR1_PCE | USART_CR1_PS | USART_CR1_M0);
    EXPECT_EQ(USART1->CR2 & USART_CR2_STOP, USART_CR2_STOP_1);
    line(9600, 8, 2, 1);    /* even, 1.5 stop */
    EXPECT_EQ(USART1->CR1 & (USART_CR1_PCE | USART_CR1_PS | USART_CR1_M0), USART_CR1_PCE | USART_CR1_M0);
    EXPECT_EQ(USART1->CR2 & USART_CR2_STOP, USART_CR2_STOP);
    line(9600, 8, 0, 0);
    EXPECT_EQ(USART1->CR1 & (USART_CR1_PCE | USART_CR1_PS | USART_CR1_M0), 0);
}

TEST(data_from_host_reaches_radio)
{
    uint8_t sent[512], got[600];
    boot();
    EXPECT(!(USART1->CR1 & USART_CR1_TE));      /* line is released while idle */
    for (int i = 0; i < 512; i++) { sent[i] = i * 7; }
    REQUIRE(host_serial_write(sent, 512) == 512);
    EXPECT_EQ(uart_radio_receives(got, sizeof(got)), 512);
    EXPECT(!memcmp(sent, got, 512));
    EXPECT(!(USART1->CR1 & USART_CR1_TE));      /* and released again afterwards */
}

TEST(data_from_radio_reaches_host)
{
    uint8_t sent[256], got[600];
    boot();
    for (int i = 0; i < 256; i++) { sent[i] = i; }
    uart_radio_sends(sent, 256);
    EXPECT(cdc_flushes > 0);                    /* idle line pushes the tail out */
    EXPECT_EQ(host_serial_read(got, sizeof(got)), 256);
    EXPECT(!memcmp(sent, got, 256));
}

TEST(slow_host_pauses_receiver_without_loss)
{
    uint8_t sent[1500], got[1600];
    size_t n = 0;
    boot();
    for (int i = 0; i < 1500; i++) { sent[i] = i * 13 >> 2; }
    uart_radio_sends(sent, 1500);
    EXPECT(!(USART1->CR1 & USART_CR1_RXNEIE));
    for (int i = 0; i < 10; i++) {
        n += host_serial_read(got + n, sizeof(got) - n);
        uart_radio_sends(sent, 0);
    }
    EXPECT_EQ(n, 1500);
    EXPECT(!memcmp(sent, got, 1500));
}

TEST(received_data_is_ignored_while_ptt_shares_the_line)
{
    uint8_t got[16];
    boot();
    tud_cdc_line_state_cb(0, true, false);
    REQUIRE(ptt1());
    uart_radio_sends((const uint8_t *) "noise", 5);
    tud_cdc_line_state_cb(0, false, false);
    uart_radio_sends((const uint8_t *) "data", 4);
    EXPECT_EQ(host_serial_read(got, sizeof(got)), 4);
    EXPECT(!memcmp(got, "data", 4));
}

TEST(line_errors_do_not_stop_reception)
{
    uint8_t got[16];
    boot();
    USART1->ISR |= USART_ISR_FE | USART_ISR_NE;
    USART1_IRQHandler();
    EXPECT_EQ(USART1->ISR & (USART_ISR_FE | USART_ISR_NE), 0);
    USART1->ISR |= USART_ISR_ORE;
    USART1_IRQHandler();
    EXPECT_EQ(USART1->ISR & USART_ISR_ORE, 0);
    uart_radio_sends((const uint8_t *) "ok", 2);
    EXPECT_EQ(host_serial_read(got, sizeof(got)), 2);
}

TEST(default_serial_ptt_is_dtr_without_rts)
{
    boot();
    for (int i = 0; i < 4; i++) {
        bool dtr = i & 1, rts = i & 2;
        tud_cdc_line_state_cb(0, dtr, rts);
        EXPECT_EQ(ptt1(), dtr && !rts);
        EXPECT(!ptt2());
    }
}

TEST(every_serial_ptt_routing)
{
    boot();
    for (int out = 0; out < 2; out++) {
        for (int src = 0; src < 4; src++) {
            settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = out ? 0 : 0x100 << src;
            settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] = out ? 0x100 << src : 0;
            for (int i = 0; i < 4; i++) {
                bool dtr = i & 1, rts = i & 2;
                bool want = src == 0 ? dtr : src == 1 ? rts : src == 2 ? dtr && !rts : !dtr && rts;
                tud_cdc_line_state_cb(0, dtr, rts);
                EXPECT_EQ(ptt1(), want && !out);
                EXPECT_EQ(ptt2(), want && out);
            }
        }
    }
}

TEST(sending_data_releases_ptt_and_blocks_it_until_done)
{
    uint8_t got[16];
    boot();
    tud_cdc_line_state_cb(0, true, false);
    REQUIRE(ptt1());
    host_serial_write("abc", 3);
    EXPECT(!ptt1());
    tud_cdc_line_state_cb(0, true, false);
    EXPECT(!ptt1());
    EXPECT_EQ(uart_radio_receives(got, sizeof(got)), 3);
    EXPECT(!memcmp(got, "abc", 3));
    tud_cdc_line_state_cb(0, true, false);
    EXPECT(ptt1());
}

TEST(seven_data_bits_do_not_hang)
{
    boot();
    line(9600, 7, 0, 0);
    EXPECT(sim_irqs_on());
}

TEST(mark_parity_does_not_hang)
{
    boot();
    line(9600, 8, 3, 0);
    EXPECT(sim_irqs_on());
}

TEST(low_baud_rates_are_accurate)
{
    boot();
    static const uint32_t bauds[] = { 150, 300, 600, 1000, 1100, 1200 };
    for (int i = 0; i < 6; i++) {
        line(bauds[i], 8, 0, 0);
        double clock = (RCC->CFGR3 & RCC_CFGR3_USART1SW) == RCC_CFGR3_USART1SW_HSI ? 8e6 : CORE_HZ;
        REQUIRE(USART1->BRR <= 0xFFFF);
        EXPECT_NEAR(clock / USART1->BRR, bauds[i], bauds[i] * 0.01);
    }
    line(115200, 8, 0, 0);                      /* and back to the accurate clock */
    EXPECT((RCC->CFGR3 & RCC_CFGR3_USART1SW) == RCC_CFGR3_USART1SW_SYSCLK);
}

TEST(ptt2_release_during_data_is_not_lost)
{
    uint8_t got[16];
    boot();
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] = SETTINGS_REG_AIOC_IOMUX1_OUT2SRC_SERIALRTS_MASK;
    tud_cdc_line_state_cb(0, false, true);
    REQUIRE(ptt2());
    host_serial_write("abc", 3);
    tud_cdc_line_state_cb(0, false, false);
    REQUIRE(uart_radio_receives(got, sizeof(got)) == 3);
    timeouts_run(1000);
    EXPECT(!ptt2());
}

TEST(receiver_recovers_after_usb_reset)
{
    uint8_t data[1000] = { 0 }, got[1000];
    boot();
    uart_radio_sends(data, 1000);
    REQUIRE(!(USART1->CR1 & USART_CR1_RXNEIE));
    host_usb_reset();
    line(9600, 8, 0, 0);
    tud_cdc_line_state_cb(0, true, true);
    uart_radio_sends(data, 100);
    EXPECT(host_serial_read(got, sizeof(got)) >= 100);
}

TEST(unsupported_line_settings_change_nothing)
{
    boot();
    line(19200, 8, 2, 2);
    uint32_t cr1 = USART1->CR1, cr2 = USART1->CR2, brr = USART1->BRR;
    static const cdc_line_coding_t bad[] = {
        { 9600, 0, 0, 5 }, { 9600, 0, 0, 7 }, { 9600, 0, 0, 16 }, { 9600, 0, 3, 8 }, { 9600, 0, 4, 8 },
        { 9600, 3, 0, 8 }, { 0, 0, 0, 8 }, { 50, 0, 0, 8 }, { 10000000, 0, 0, 8 }, { 0xFFFFFFFF, 0, 0, 8 },
    };
    for (int i = 0; i < 10; i++) {
        tud_cdc_line_coding_cb(0, &bad[i]);
        EXPECT(sim_irqs_on(), "[%d]", i);
        EXPECT(USART1->CR1 == cr1 && USART1->CR2 == cr2 && USART1->BRR == brr, "[%d]", i);
    }
}

TEST(old_data_is_dropped_on_usb_reset)
{
    uint8_t data[800] = { 0 }, got[800];
    boot();
    uart_radio_sends(data, 600);
    host_serial_write("old", 3);
    host_usb_reset();
    EXPECT_EQ(host_serial_read(got, sizeof(got)), 0);
    EXPECT_EQ(uart_radio_receives(got, sizeof(got)), 0);
    EXPECT(!(USART1->CR1 & USART_CR1_TE));
}

/* ---- interrupts in the middle of the main loop's work ---- */

static unsigned hooks, next_byte;
static void radio_byte_arrives(void) { hooks++; uart_rx_interrupt('r'); }
TEST(radio_data_does_not_swallow_a_command)
{
    uint8_t got[64];
    boot();
    REQUIRE(!(USART1->CR1 & USART_CR1_TE));
    sim_on_cdc_read = radio_byte_arrives;   /* while the command is copied, transmitter still off */
    host_serial_write("hello", 5);
    sim_on_cdc_read = NULL;
    EXPECT_EQ(hooks, 5);
    EXPECT_EQ(uart_tx_lost, 0);
    size_t n = uart_radio_receives(got, sizeof(got));
    EXPECT(n == 5 && !memcmp(got, "hello", 5), "[radio got %d bytes: %.*s]", (int) n, (int) n, got);
    USB_SerialTask();
    n = host_serial_read(got, sizeof(got));
    EXPECT(n == 5 && !memcmp(got, "rrrrr", 5));
}

static void byte_was_sent(void) { hooks++; uart_tx_interrupt(); }
TEST(no_byte_is_sent_before_it_is_stored)
{
    uint8_t data[100], got[200];
    for (int i = 0; i < 100; i++) { data[i] = i + 1; }
    boot();
    host_serial_write(data, 1);
    uart_tx_interrupt();                    /* the buffer is empty now, transmitter still on */
    REQUIRE(USART1->CR1 & USART_CR1_TE);
    sim_on_barrier = byte_was_sent;
    host_serial_write(data + 1, 99);
    sim_on_barrier = NULL;
    EXPECT_EQ(hooks, 99);                   /* one barrier for each byte */
    size_t n = uart_radio_receives(got, sizeof(got));
    EXPECT(n == 100 && !memcmp(got, data, 100), "[%d bytes]", (int) n);
}

static uint8_t pattern(unsigned i) { return i * 7 + i / 256; }  /* differs one buffer size later */
static void more_from_radio(void)
{
    hooks++;
    if (next_byte < 400 && uart_rx_interrupt(pattern(next_byte))) { next_byte++; }
}
TEST(received_data_is_not_overwritten_while_read)
{
    uint8_t got[512];
    boot();
    for (int round = 0; round < 4; round++) {
        /* One place left. The first interrupt takes it, the next one finds the buffer full */
        for (int i = 0; i < 255 && next_byte < 400; i++) { REQUIRE(uart_rx_interrupt(pattern(next_byte))); next_byte++; }
        sim_on_barrier = more_from_radio;
        USB_SerialTask();
        sim_on_barrier = NULL;
    }
    EXPECT_EQ(next_byte, 400);
    EXPECT_EQ(hooks, 2 * 400);              /* before and after reading each byte */
    size_t n = host_serial_read(got, sizeof(got));
    EXPECT_EQ(n, 400);
    for (unsigned i = 0; i < n; i++) { EXPECT(got[i] == pattern(i), "[byte %u]", i); }
}
