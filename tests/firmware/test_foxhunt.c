#include "test.h"
#include "fox_hunt.h"
#include "morse.h"

/* Independent table (ITU-R M.1677), not taken from the firmware */
static const char *itu(char c)
{
    static const char *letters[] = { ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-",
        ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.." };
    static const char *digits[] = { "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----." };
    return c >= 'A' && c <= 'Z' ? letters[c - 'A'] : c >= '0' && c <= '9' ? digits[c - '0'] :
           c == '.' ? ".-.-.-" : c == '-' ? "-....-" : c == '/' ? "-..-." : NULL;
}

/* Turns alternating gap/mark lengths (starting with a gap) back into text */
static void decode(const uint8_t *t, int n, char *out)
{
    char el[16] = "";
    int e = 0;
    for (int i = 1; i <= n; i++) {
        if (i < n && (i & 1)) {
            if (e < 15 && (t[i] == 1 || t[i] == 3)) { el[e++] = t[i] == 1 ? '.' : '-'; el[e] = 0; }
            else { e = 0; strcpy(el, "?"); }
        } else if (i == n || t[i] >= 3) {
            char c = '#';
            for (int k = 32; k < 127; k++) { if (itu(k) && !strcmp(itu(k), el)) { c = k; } }
            *out++ = c;
            if (i < n && t[i] == 7) { *out++ = ' '; }
            e = 0; el[0] = 0;
        }
    }
    *out = 0;
}

static const char *round_trip(const char *text)
{
    static char out[200];
    char buf[32] = { 0 };       /* larger than the message, see message_end_is_respected */
    uint8_t t[FOXHUNT_MAX_TIMINGS];
    strncpy(buf, text, 16);
    int n = Morse_GenerateTimings(buf, 16, t, sizeof(t));
    if (!(n & 1)) { n--; }
    if (n + 1 <= (int) sizeof(t) && n > 0) { n++; }
    decode(t, n, out);
    return out;
}

TEST(every_supported_character)
{
    for (int c = 32; c < 127; c++) {
        char s[2] = { c, 0 };
        if (itu(c)) { EXPECT(!strcmp(round_trip(s), s), "['%c' was sent as '%s']", c, round_trip(s)); }
    }
}

TEST(messages_keep_letters_and_words_apart)
{
    static const char *m[] = { "N0CALL", "CQ CQ DE W1AW", "PARIS", "K1ABC-9", "73 A.B", "N0CALL/B", "................" };
    for (int i = 0; i < 7; i++) { EXPECT(!strcmp(round_trip(m[i]), m[i]), "['%s' was sent as '%s']", m[i], round_trip(m[i])); }
    EXPECT(!strcmp(round_trip("n0call"), "N0CALL"));
    EXPECT(!strcmp(round_trip("  A   B  "), "A B"));
    EXPECT(!strcmp(round_trip("A#B # C\xFF"), "AB C"));      /* unsupported ones are left out */
}

TEST(timing_table_never_overflows)
{
    for (int size = 0; size <= 160; size++) {
        uint8_t *t = malloc(size);          /* the address sanitizer watches the end */
        char buf[17] = "0000000000000000";
        EXPECT(Morse_GenerateTimings(buf, 16, t, size) <= size);
        free(t);
    }
}

static void boot_beacon(int interval, int wpm, const char *text)
{
    char m[16] = { 0 };
    boot();
    strncpy(m, text, 16);
    host_reg_write(0x01, SETTINGS_REG_FOXHUNT_CTRL, interval | wpm << 8 | 32768u << 16);
    for (int i = 0; i < 4; i++) {
        host_reg_write(0x01, SETTINGS_REG_FOXHUNT_MSG0 + i, m[4 * i] | m[4 * i + 1] << 8 | m[4 * i + 2] << 16 | (uint32_t) m[4 * i + 3] << 24);
    }
    host_reg_write(0x80, 0, 0);
    sim_power_cycle_ram();
    boot();
}

TEST(beacon_is_off_by_default)
{
    boot();
    for (int s = 0; s < 600; s++) { FoxHunt_Tick(); EXPECT(!ptt1()); }
    EXPECT(!sim_nvic_is_enabled(TIM15_IRQn));
}

TEST(beacon_transmits_its_message_and_unkeys)
{
    enum { UNIT = 2880 };                   /* 20 WPM: 60 ms at 48 kHz */
    uint8_t t[200];
    char text[100];
    int n = 0, run = 0, quiet = 0, crossings = 0, total = 0, last = 0;
    bool mark = false;
    boot_beacon(3, 20, "N0CALL");
    EXPECT_NEAR(CORE_HZ / (TIM15->ARR + 1.0), 48000, 1);
    FoxHunt_Tick(); FoxHunt_Tick();
    EXPECT(!ptt1());
    FoxHunt_Tick();
    EXPECT(ptt1());
    while (ptt1() && total < 48000 * 60) {
        int v = foxhunt_tick() - 32768;
        total++;
        run++;
        EXPECT(abs(v) <= 16384);            /* volume is set to half */
        if (mark && last < 0 && v >= 0) { crossings++; }
        last = v;
        quiet = v ? 0 : quiet + 1;
        if ((mark && quiet > 40) || (!mark && v)) {     /* the tone itself passes through 0 */
            int len = mark ? run - quiet : run;
            t[n++] = (len + UNIT / 2) / UNIT;
            run = mark ? quiet : 1;
            mark = !mark;
            REQUIRE(n < 199);
        }
    }
    EXPECT(!ptt1(), "[still keyed after a minute]");
    if (mark) { t[n++] = (run + UNIT / 2) / UNIT; }
    EXPECT_EQ(t[0], 10);                    /* time for the transmitter to come up */
    decode(t, n, text);
    EXPECT(!strcmp(text, "N0CALL"), "[sent '%s']", text);
    int marks = 0;
    for (int i = 1; i < n; i += 2) { marks += t[i]; }
    EXPECT_NEAR(crossings / (marks * 0.06), 750, 25);   /* tone in Hz */
}

TEST(beacon_repeats)
{
    int sent = 0;
    boot_beacon(5, 60, "E");
    for (int s = 0; s < 21; s++) {
        FoxHunt_Tick();
        sent += ptt1();
        for (int i = 0; i < 48000; i++) { foxhunt_tick(); }
        EXPECT(!ptt1());
    }
    EXPECT_EQ(sent, 4);
}

TEST(enabling_the_beacon_without_reboot_does_not_stick)
{
    boot();
    host_reg_write(0x01, SETTINGS_REG_FOXHUNT_CTRL, 100 | 20 << 8 | 32768u << 16);
    int keyed = 0;
    for (int s = 0; s < 190; s++) {
        FoxHunt_Tick();
        for (int i = 0; i < 48000; i++) { foxhunt_tick(); }
        keyed += ptt1();
    }
    EXPECT(keyed <= 10, "[keyed for %d of 190 seconds]", keyed);
}

TEST(hyphen_is_sent_as_hyphen)
{
    EXPECT(!strcmp(round_trip("-"), "-"));
}

TEST(slash_does_not_garble_the_rest)
{
    EXPECT(!strncmp(round_trip("N0CALL/B"), "N0CALL", 6) && strchr(round_trip("N0CALL/B"), 'B'), "[sent '%s']", round_trip("N0CALL/B"));
}

TEST(leading_space_does_not_garble)
{
    EXPECT(strstr(round_trip(" CQ"), "CQ"), "[sent '%s']", round_trip(" CQ"));
}

TEST(sixteen_digits_are_sent_completely)
{
    EXPECT(!strcmp(round_trip("0000000000000000"), "0000000000000000"), "[sent '%s']", round_trip("0000000000000000"));
}

TEST(slow_beacon_keeps_its_lead_time)
{
    int lead = 0;
    boot_beacon(1, 5, "E");
    FoxHunt_Tick();
    REQUIRE(ptt1());
    while (lead < 200000 && foxhunt_tick() == 32768) { lead++; }
    EXPECT_NEAR(lead, 10 * 48000 * 1.2 / 5, 10);
}

TEST(message_end_is_respected)
{
    char *m = malloc(16);
    uint8_t t[FOXHUNT_MAX_TIMINGS];
    memset(m, 'A', 16);
    Morse_GenerateTimings(m, 16, t, sizeof(t));
}

TEST(beacon_tone_is_a_clean_sine)
{
    double wave[64], sum = 0, err = 0;
    boot_beacon(1, 1, "T");
    FoxHunt_Tick();
    int v = 0, n = 0;
    while (n < 48000 * 13 && (v = foxhunt_tick() - 32768) == 0) { n++; }
    REQUIRE(v);
    wave[0] = 0; wave[1] = v;
    for (int i = 2; i < 64; i++) { wave[i] = foxhunt_tick() - 32768; }
    for (int i = 0; i < 64; i++) {
        double ideal = 32757 / 2. * sin(2 * M_PI * i / 64);
        sum += ideal * ideal;
        err += (wave[i] - ideal) * (wave[i] - ideal);
    }
    EXPECT(sqrt(err / sum) < 0.001, "[%.2f %% distortion]", 100 * sqrt(err / sum));
}

TEST(beacon_can_be_switched_off_at_any_time)
{
    boot_beacon(1, 60, "E");
    host_reg_write(0x01, SETTINGS_REG_FOXHUNT_CTRL, 0);
    for (int i = 0; i < 300; i++) { FoxHunt_Tick(); EXPECT(!ptt1()); }
}

static unsigned beacon_hooks;
static void sample_is_due(void) { beacon_hooks++; foxhunt_tick(); }
static long message_length(void)
{
    long n = 0;
    FoxHunt_Tick();
    REQUIRE(ptt1());
    while (ptt1() && n < 48000 * 10) { foxhunt_tick(); n++; }
    return n;
}
TEST(beacon_starts_only_when_it_is_set_up)
{
    boot_beacon(1, 60, "E");
    long first = message_length();
    REQUIRE(first < 48000 * 10);
    sim_on_barrier = sample_is_due;         /* an interrupt right before the message starts */
    long second = message_length();
    EXPECT_EQ(beacon_hooks, 1);
    EXPECT_EQ(second, first);               /* the early interrupt has not used up a sample */
}
