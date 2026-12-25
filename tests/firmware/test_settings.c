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
    Settings_Init();
    for (int a = 1; a < 0xC0; a++) {
        REQUIRE(Settings_RegWrite(a, 0x01010101u * a));
    }
    Settings_Store();
    EXPECT(flash_locked);
    reboot_settings();
    for (int a = 1; a < 0xC0; a++) {
        EXPECT_EQ(settingsRegMap[a], 0x01010101u * a);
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

KNOWN_BUG(interrupted_store_is_not_trusted, "power loss while saving leaves 0xFF settings that count as valid")
{
    for (int words = 0; words < 256; words++) {
        flash_writes_until_power_loss = -1;
        flash_locked = true;
        Settings_Init();
        flash_writes_until_power_loss = words;
        Settings_Store();
        reboot_settings();
        EXPECT(settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] != 0xFFFFFFFF, "[power lost after %d words]", words);
    }
}

KNOWN_BUG(flash_is_locked_after_failed_store, "flash stays writable after an erase error")
{
    Settings_Init();
    flash_erase_fails = true;
    Settings_Store();
    EXPECT(flash_locked);
}
