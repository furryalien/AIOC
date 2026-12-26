#include "settings.h"
#include <stdbool.h>
#include "aioc.h"
#include "stm32f3xx_hal.h"

/* Define this, so that each time the AIOC is programmed, the EEPROM is cleared.
 * This is inconvenient, but settings might not be portable across versions. */
uint32_t settingsRegMapROM[SETTINGS_REGMAP_SIZE] __attribute__ ((section (".eeprom"))) = {[0 ... (SETTINGS_REGMAP_SIZE-1)] = 0xFFFFFFFFUL};

uint32_t settingsRegMap[SETTINGS_REGMAP_SIZE] = {[0 ... (SETTINGS_REGMAP_SIZE-1)] = 0};

void Settings_Init(void)
{
    Settings_Recall();
}

/* Corrects values that would leave the device unusable or a PTT asserted */
static uint32_t Sanitize(uint8_t address, uint32_t data)
{
    switch (address) {
    case SETTINGS_REG_USBID: {
        uint16_t vid = (data & SETTINGS_REG_USBID_VID_MASK) >> SETTINGS_REG_USBID_VID_OFFS;
        uint16_t pid = (data & SETTINGS_REG_USBID_PID_MASK) >> SETTINGS_REG_USBID_PID_OFFS;
        if ((vid == 0x0000) || (vid == 0xFFFF) || (pid == 0x0000) || (pid == 0xFFFF)) {
            return SETTINGS_REG_USBID_DEFAULT;
        }
        return data;
    }

    case SETTINGS_REG_AIOC_IOMUX0:
    case SETTINGS_REG_AIOC_IOMUX1:
        return data & SETTINGS_REG_AIOC_IOMUX0_OUT1SRC_VALID_MASK;

    case SETTINGS_REG_AUDIO_RX:
        if (((data & SETTINGS_REG_AUDIO_RX_RXGAIN_MASK) >> SETTINGS_REG_AUDIO_RX_RXGAIN_OFFS) > SETTINGS_REG_AUDIO_RX_RXGAIN_16X_ENUM) {
            return (data & ~SETTINGS_REG_AUDIO_RX_RXGAIN_MASK) |
                    (SETTINGS_REG_AUDIO_RX_RXGAIN_DFLT << SETTINGS_REG_AUDIO_RX_RXGAIN_OFFS);
        }
        return data;

    case SETTINGS_REG_VPTT_TIMCTRL:
    case SETTINGS_REG_VCOS_TIMCTRL:
        /* The timers have 16 bits. A timeout of (nearly) zero could be missed and never end. */
        return data < SETTINGS_TIMEOUT_MIN ? SETTINGS_TIMEOUT_MIN :
               data > SETTINGS_TIMEOUT_MAX ? SETTINGS_TIMEOUT_MAX : data;

    case SETTINGS_REG_FOXHUNT_CTRL:
        if ((data & SETTINGS_REG_FOXHUNT_CTRL_WPM_MASK) == 0) {
            return data | SETTINGS_REG_FOXHUNT_CTRL_WPM_DFLT;
        }
        return data;

    default:
        return data;
    }
}

uint8_t Settings_RegWrite(uint8_t address, uint32_t data)
{
    if ((address != SETTINGS_REG_MAGIC) && (address < SETTINGS_REGMAP_READONLYADDR)) {
        /* Single word access is atomic */
        settingsRegMap[address] = Sanitize(address, data);

        return 1;
    }

    return 0;
}

uint8_t Settings_RegRead(uint8_t address, uint32_t * data)
{
    /* The address can not exceed SETTINGS_REGMAP_SIZE. Single word access is atomic */
    *data = settingsRegMap[address];

    return 1;
}

void Settings_InfoUpdate(uint8_t address, uint32_t clearMask, uint32_t setMask)
{
    uint32_t primask = AIOC_EnterCritical();
    settingsRegMap[address] = (settingsRegMap[address] & ~clearMask) | setMask;
    AIOC_ExitCritical(primask);
}

/* FNV-1a over the magic token and all writable registers */
uint32_t Settings_Checksum(const uint32_t * registers)
{
    uint32_t hash = 2166136261UL;

    for (uint32_t i=0; i<SETTINGS_REGMAP_READONLYADDR; i++) {
        hash = (hash ^ registers[i]) * 16777619UL;
    }

    return hash;
}

static bool ProgramWord(uint8_t address, uint32_t data)
{
    /* From linker script */
    extern uint32_t * _eeprom;

    return HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, (uint32_t) &_eeprom + address * sizeof(uint32_t), data) == HAL_OK;
}

void Settings_Store(void)
{
    extern uint32_t * _eeprom;

    FLASH_EraseInitTypeDef eraseInitStruct = {
        .TypeErase = FLASH_TYPEERASE_PAGES,
        .PageAddress = (uint32_t) &_eeprom,
        .NbPages = (SETTINGS_REGMAP_SIZE * sizeof(uint32_t) + FLASH_PAGE_SIZE-1) / FLASH_PAGE_SIZE
    };
    uint32_t pageError = 0;

    HAL_FLASH_Unlock();

    bool ok = HAL_FLASHEx_Erase(&eraseInitStruct, &pageError) == HAL_OK;

    for (uint32_t i=1; ok && (i < SETTINGS_REGMAP_READONLYADDR); i++) {
        ok = ProgramWord(i, settingsRegMap[i]);
    }

    /* The status registers are not stored, the checksum takes the place of the last one. */
    ok = ok && ProgramWord(SETTINGS_FLASH_CHECKSUM, Settings_Checksum(settingsRegMap));

    /* The magic token comes last. If power is lost before, the settings are not taken for valid. */
    ok = ok && ProgramWord(SETTINGS_REG_MAGIC, SETTINGS_REG_MAGIC_DEFAULT);

    HAL_FLASH_Lock();
}

void Settings_Recall(void)
{
    /* From linker script */
    extern uint32_t * _eeprom;
    const uint32_t * stored = (const uint32_t *) &_eeprom;

    /* Keep the compiler from assuming that flash still has its initial content */
    asm volatile ("" : "+r" (stored));

    if ( (stored[SETTINGS_REG_MAGIC] == SETTINGS_REG_MAGIC_DEFAULT) &&
         (stored[SETTINGS_FLASH_CHECKSUM] == Settings_Checksum(stored)) ) {
        for (uint32_t i=0; i<SETTINGS_REGMAP_READONLYADDR; i++) {
            settingsRegMap[i] = Sanitize(i, stored[i]);
        }
    } else {
        /* Flash is unprogrammed, or storing was interrupted */
        Settings_Default();
    }

}

void Settings_Default(void)
{
    settingsRegMap[SETTINGS_REG_MAGIC] = SETTINGS_REG_MAGIC_DEFAULT;
    settingsRegMap[SETTINGS_REG_USBID] = SETTINGS_REG_USBID_DEFAULT;

    /* AIOC registers */
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX0] = SETTINGS_REG_AIOC_IOMUX0_DEFAULT;
    settingsRegMap[SETTINGS_REG_AIOC_IOMUX1] = SETTINGS_REG_AIOC_IOMUX1_DEFAULT;

    /* CM108 registers */
    settingsRegMap[SETTINGS_REG_CM108_IOMUX0] = SETTINGS_REG_CM108_IOMUX0_DEFAULT;
    settingsRegMap[SETTINGS_REG_CM108_IOMUX1] = SETTINGS_REG_CM108_IOMUX1_DEFAULT;
    settingsRegMap[SETTINGS_REG_CM108_IOMUX2] = SETTINGS_REG_CM108_IOMUX2_DEFAULT;
    settingsRegMap[SETTINGS_REG_CM108_IOMUX3] = SETTINGS_REG_CM108_IOMUX3_DEFAULT;

    /* Serial (CDC) registers */
    settingsRegMap[SETTINGS_REG_SERIAL_CTRL] = SETTINGS_REG_SERIAL_CTRL_DEFAULT;
    settingsRegMap[SETTINGS_REG_SERIAL_IOMUX0] = SETTINGS_REG_SERIAL_IOMUX0_DEFAULT;
    settingsRegMap[SETTINGS_REG_SERIAL_IOMUX1] = SETTINGS_REG_SERIAL_IOMUX1_DEFAULT;
    settingsRegMap[SETTINGS_REG_SERIAL_IOMUX2] = SETTINGS_REG_SERIAL_IOMUX2_DEFAULT;
    settingsRegMap[SETTINGS_REG_SERIAL_IOMUX3] = SETTINGS_REG_SERIAL_IOMUX3_DEFAULT;

    /* Audio settings registers */
    settingsRegMap[SETTINGS_REG_AUDIO_RX] = SETTINGS_REG_AUDIO_RX_DEFAULT;
    settingsRegMap[SETTINGS_REG_AUDIO_TX] = SETTINGS_REG_AUDIO_TX_DEFAULT;

    /* Virtual PTT registers */
    settingsRegMap[SETTINGS_REG_VPTT_LVLCTRL] = SETTINGS_REG_VPTT_LVLCTRL_DEFAULT;
    settingsRegMap[SETTINGS_REG_VPTT_TIMCTRL] = SETTINGS_REG_VPTT_TIMCTRL_DEFAULT;

    /* Virtual COS registers */
    settingsRegMap[SETTINGS_REG_VCOS_LVLCTRL] = SETTINGS_REG_VCOS_LVLCTRL_DEFAULT;
    settingsRegMap[SETTINGS_REG_VCOS_TIMCTRL] = SETTINGS_REG_VCOS_TIMCTRL_DEFAULT;

    /* Fox Hunt registers */
    settingsRegMap[SETTINGS_REG_FOXHUNT_CTRL] = SETTINGS_REG_FOXHUNT_CTRL_DEFAULT;
    settingsRegMap[SETTINGS_REG_FOXHUNT_MSG0] = SETTINGS_REG_FOXHUNT_MSG0_DEFAULT;
    settingsRegMap[SETTINGS_REG_FOXHUNT_MSG1] = SETTINGS_REG_FOXHUNT_MSG1_DEFAULT;
    settingsRegMap[SETTINGS_REG_FOXHUNT_MSG2] = SETTINGS_REG_FOXHUNT_MSG2_DEFAULT;
    settingsRegMap[SETTINGS_REG_FOXHUNT_MSG3] = SETTINGS_REG_FOXHUNT_MSG3_DEFAULT;
}
