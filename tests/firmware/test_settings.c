#include "test.h"

static void reboot_settings(void)
{
    sim_power_cycle_ram();
    Settings_Init();
}

TEST(blank_flash_loads_defaults)
{
    Settings_Init();
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_MAGIC], 0x434F4941);        /* "AIOC" */
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], 0x73881209);        /* 1209:7388 */
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_AIOC_IOMUX0], 0x404);       /* PTT1: CM108 GPIO3, DTR and not RTS */
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_AIOC_IOMUX1], 0x008);       /* PTT2: CM108 GPIO4 */
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] & 0xFF, 0);   /* beacon off */
}

TEST(stored_settings_survive_power_cycle)
{
    uint32_t want[0xC0];
    Settings_Init();
    for (int a = 1; a < 0xC0; a++) {
        REQUIRE(Settings_RegWrite(a, 0x01010101u * a));
        want[a] = settingsRegMap[a];
    }
    EXPECT_EQ(want[SETTINGS_REG_AUDIO_TX], 0x78787878);
    Settings_Store();
    EXPECT(flash_locked);
    reboot_settings();
    for (int a = 1; a < 0xC0; a++) {
        EXPECT_EQ(settingsRegMap[a], want[a]);
    }
}

TEST(unstored_settings_are_lost_on_power_cycle)
{
    Settings_Init();
    Settings_RegWrite(SETTINGS_REG_USBID, 0x12345678);
    reboot_settings();
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], 0x73881209);
}

TEST(store_only_erases_the_settings_page)
{
    Settings_Init();
    Settings_Store();
    EXPECT_EQ(flash_first_page, 0x0801F000);
    EXPECT_EQ(flash_pages_erased, 1);
}

TEST(status_registers_are_read_only)
{
    Settings_Init();
    for (int a = 0xC0; a <= 0xFF; a++) {
        uint32_t before = settingsRegMap[a];
        EXPECT(!Settings_RegWrite(a, ~before));
        EXPECT_EQ(settingsRegMap[a], before);
    }
}

TEST(register_access_leaves_interrupts_on)
{
    uint32_t v;
    Settings_Init();
    Settings_RegWrite(SETTINGS_REG_AUDIO_RX, 1);
    EXPECT(sim_irqs_on());
    EXPECT(Settings_RegRead(SETTINGS_REG_AUDIO_RX, &v));
    EXPECT_EQ(v, 1);
    EXPECT(sim_irqs_on());
}

TEST(interrupted_store_is_not_trusted)
{
    for (int words = 0; words < 256; words++) {
        flash_writes_until_power_loss = -1;
        flash_locked = true;
        Settings_Init();
        Settings_RegWrite(SETTINGS_REG_USBID, 0x12345678);
        flash_writes_until_power_loss = words;
        Settings_Store();
        reboot_settings();
        bool complete = words >= 0xC0 + 1;
        EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], complete ? 0x12345678 : 0x73881209);
        EXPECT(settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] != 0xFFFFFFFF, "[power lost after %d words]", words);
    }
}

TEST(flash_is_locked_after_failed_store)
{
    Settings_Init();
    flash_erase_fails = true;
    Settings_Store();
    EXPECT(flash_locked);
}

TEST(damaged_settings_are_not_trusted)
{
    uint32_t *flash = (uint32_t *) 0x0801F000;
    Settings_Init();
    Settings_RegWrite(SETTINGS_REG_USBID, 0x12345678);
    Settings_Store();
    for (int bit = 0; bit < 0xC0 * 32; bit++) {
        flash[bit / 32] ^= 1u << (bit % 32);
        reboot_settings();
        EXPECT(settingsRegMap[SETTINGS_REG_USBID] == 0x73881209, "[bit %d]", bit);
        flash[bit / 32] ^= 1u << (bit % 32);
    }
    reboot_settings();
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], 0x12345678);
}

TEST(harmful_values_are_corrected)
{
    static const struct { uint8_t reg; uint32_t write, read; } v[] = {
        { SETTINGS_REG_USBID,        0x00000000, 0x73881209 },
        { SETTINGS_REG_USBID,        0xFFFF1209, 0x73881209 },
        { SETTINGS_REG_USBID,        0x000C0D8C, 0x000C0D8C },
        { SETTINGS_REG_AIOC_IOMUX0,  0xFFFFFFFF, 0x00001F0F },
        { SETTINGS_REG_AIOC_IOMUX1,  0xFFFFFFFF, 0x00001F0F },
        { SETTINGS_REG_AUDIO_RX,     0x000F0000, 0x00000000 },
        { SETTINGS_REG_AUDIO_RX,     0x00040000, 0x00040000 },
        { SETTINGS_REG_VPTT_TIMCTRL, 0,          16 },
        { SETTINGS_REG_VPTT_TIMCTRL, 0x10001,    65535 },
        { SETTINGS_REG_VCOS_TIMCTRL, 1,          16 },
        { SETTINGS_REG_FOXHUNT_CTRL, 0x8000000A, 0x8000140A },      /* 0 words per minute */
    };
    Settings_Init();
    for (unsigned i = 0; i < sizeof(v) / sizeof(*v); i++) {
        EXPECT(Settings_RegWrite(v[i].reg, v[i].write));
        EXPECT_EQ(settingsRegMap[v[i].reg], v[i].read);
    }
    EXPECT(!Settings_RegWrite(SETTINGS_REG_MAGIC, 0));
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_MAGIC], 0x434F4941);
}

TEST(harmful_values_in_flash_are_corrected)
{
    uint32_t *flash = (uint32_t *) 0x0801F000;
    Settings_Init();
    Settings_Store();
    flash[SETTINGS_REG_USBID] = 0;
    flash[SETTINGS_REG_VPTT_TIMCTRL] = 1;
    flash[SETTINGS_FLASH_CHECKSUM] = Settings_Checksum(flash);
    reboot_settings();
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_USBID], 0x73881209);
    EXPECT_EQ(settingsRegMap[SETTINGS_REG_VPTT_TIMCTRL], 16);
}
