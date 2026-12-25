#include "io.h"
#include "fox_hunt.h"
#include "morse.h"
#include <stdbool.h>

#define FOXHUNT_SAMPLERATE      48000
#define FOXHUNT_CARRIERLUT_SIZE (sizeof(carrierLUT)/sizeof(*carrierLUT))

static bool isEnabled = false;
static volatile bool isIdentifying = false;
static uint32_t secondsPassed = 0;
static bool isKeying = false;
static uint32_t cyclesPerUnit; /* Samples per morse unit (dit) */
static uint32_t remainingCycles;
static uint16_t timingsLength;
static uint16_t timingsIndex = 0;
static uint8_t timingsLUT[FOXHUNT_MAX_TIMINGS];
static uint8_t sampleIndex = 0;

/* One period of a sine wave, 750 Hz at 48000 Hz sample rate and 16 bits/sample */
static const int16_t carrierLUT[] = {
         0,   3211,   6391,   9509,  12536,  15442,  18199,  20781,
     23163,  25322,  27236,  28889,  30264,  31346,  32128,  32599,
     32757,  32599,  32128,  31346,  30264,  28889,  27236,  25322,
     23163,  20781,  18199,  15442,  12536,   9509,   6391,   3211,
         0,  -3211,  -6391,  -9509, -12536, -15442, -18199, -20781,
    -23163, -25322, -27236, -28889, -30264, -31346, -32128, -32599,
    -32757, -32599, -32128, -31346, -30264, -28889, -27236, -25322,
    -23163, -20781, -18199, -15442, -12536,  -9509,  -6391,  -3211
};

static void Timer_DAC_Init(void)
{
    /* Calculate clock rate divider for requested sample rate with rounding */
    uint32_t timerFreq = (HAL_RCC_GetHCLKFreq() == HAL_RCC_GetPCLK2Freq()) ? HAL_RCC_GetPCLK2Freq() : 2 * HAL_RCC_GetPCLK2Freq();
    uint32_t rateDivider = (timerFreq + FOXHUNT_SAMPLERATE / 2) / FOXHUNT_SAMPLERATE;

    /* Enable clock and (re-) initialize timer */
    __HAL_RCC_TIM15_CLK_ENABLE();

    /* TIM15_TRGO triggers DAC */
    TIM15->CR1 &= ~TIM_CR1_CEN;
    TIM15->CR1 = TIM_CLOCKDIVISION_DIV1 | TIM_COUNTERMODE_UP | TIM_AUTORELOAD_PRELOAD_ENABLE;
    TIM15->CR2 = TIM_TRGO_UPDATE;
    TIM15->PSC = 0;
    TIM15->ARR = rateDivider - 1;
    TIM15->EGR = TIM_EGR_UG;

    TIM15->DIER = TIM_DIER_UIE;
    TIM15->CR1 |= TIM_CR1_CEN;

    NVIC_SetPriority(TIM15_IRQn, AIOC_IRQ_PRIO_AUDIO);
}

static void DAC_Init(void)
{
    __HAL_RCC_DAC1_CLK_ENABLE();

    /* Make sure DAC is disabled */
    DAC->CR = 0x00;

    /* Select TIM15 TRGO as trigger and enable DAC */
    DAC->CR = (0x3 << DAC_CR_TSEL1_Pos) | DAC_CR_TEN1 | DAC_CR_EN1;

    /* Output VDD/2 */
    DAC1->DHR12L1 = 32768;
}

void FoxHunt_Init(void) {
	char messageBuffer[FOXHUNT_MAX_CHARS] = {
        /* Read the ID from the settings registers */
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG0, CHAR00),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG0, CHAR01),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG0, CHAR02),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG0, CHAR03),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG1, CHAR04),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG1, CHAR05),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG1, CHAR06),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG1, CHAR07),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG2, CHAR08),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG2, CHAR09),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG2, CHAR10),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG2, CHAR11),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG3, CHAR12),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG3, CHAR13),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG3, CHAR14),
        SETTINGS_GET(SETTINGS_REG_FOXHUNT_MSG3, CHAR15),
	};

	timingsLength = Morse_GenerateTimings(messageBuffer, FOXHUNT_MAX_CHARS, timingsLUT, FOXHUNT_MAX_TIMINGS);

	uint32_t wpm = SETTINGS_GET(SETTINGS_REG_FOXHUNT_CTRL, WPM);
	cyclesPerUnit = (uint32_t) (MORSE_UNIT_LENGTH * FOXHUNT_SAMPLERATE) / (wpm > 0 ? wpm : 1);

	isIdentifying = false;
	secondsPassed = 0;
	isEnabled = SETTINGS_GET(SETTINGS_REG_FOXHUNT_CTRL, INTERVAL) != 0;

	if (isEnabled) {
        /* Set up the DAC and timer. Note, this needs to happen after the "regular" USB Audio Subsystem Init,
         * to overwrite their DAC configuration for our purpose here. */
        Timer_DAC_Init();
        DAC_Init();

        /* Make sure the TIM15 IRQ is enabled */
        NVIC_EnableIRQ(TIM15_IRQn);
	}
}

void FoxHunt_Tick(void) {
    uint32_t interval = SETTINGS_GET(SETTINGS_REG_FOXHUNT_CTRL, INTERVAL);

    /* Enabling the beacon, its message and its speed take effect after a reboot. Without the timer started by
     * FoxHunt_Init, nothing would end the transmission. Disabling works at any time. */
    if (!isEnabled || (interval == 0)) {
        return;
    }

    secondsPassed++;

	if ((secondsPassed >= interval) && !isIdentifying) {
		secondsPassed = 0;
		IO_PTTRequest(IO_PTT_SRC_FOXHUNT, IO_PTT_MASK_PTT1);

		timingsIndex = 0;
		remainingCycles = timingsLUT[timingsIndex] * cyclesPerUnit;
		isKeying = false;
		__DMB(); /* Keeps the compiler from moving the writes above past the next one */
		isIdentifying = true; /* Last, because the interrupt uses the others from now on */
	}
}

void TIM15_IRQHandler(void)
{
    if (TIM15->SR & TIM_SR_UIF) {
        TIM15->SR = (uint32_t) ~TIM_SR_UIF;

        int16_t sample = 0x0000;

        if (isIdentifying) {
            /* If the key is down, pull samples from our sine waveform */
            if (isKeying) {
                sample = carrierLUT[sampleIndex++];
                if (sampleIndex == FOXHUNT_CARRIERLUT_SIZE) {
                    sampleIndex = 0;
                }
            }

            /* state machine for morse output
             * we ssume that we alternate between a sine wave and silence
             * timings[] has the amount of time we spend for each element
             */
            remainingCycles--;
            if (remainingCycles == 0) {
                timingsIndex++;
                if (timingsIndex >= timingsLength) {
                    /* All done IDing */
                    isIdentifying = false;
                    IO_PTTRequest(IO_PTT_SRC_FOXHUNT, IO_PTT_MASK_NONE);
                } else {
                    /* Move on to the next timing */
                    remainingCycles = timingsLUT[timingsIndex] * cyclesPerUnit;
                    /* if we were silent start making noise, if we were making noise be silent */
                    isKeying = !isKeying;
                }
            }
        }

        /* Get volume */
        uint16_t volume = SETTINGS_GET(SETTINGS_REG_FOXHUNT_CTRL, VOLUME);

        /* Scale with 16-bit unsigned volume and round */
        sample = (int16_t) (((int32_t) sample * volume + (sample > 0 ? 32768 : -32768)) / 65536);

        /* Load DAC holding register with sample */
        DAC1->DHR12L1 = ((int32_t) sample + 32768) & 0xFFFFU;

    }
}
