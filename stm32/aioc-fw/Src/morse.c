#include "morse.h"
#include <stdbool.h>
#include <stddef.h>

static const char * const letterCodes[] = { /* A to Z */
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.",
    "....", "..", ".---", "-.-", ".-..", "--", "-.",
    "---", ".--.", "--.-", ".-.", "...", "-", "..-",
    "...-", ".--", "-..-", "-.--", "--..",
};

static const char * const digitCodes[] = { /* 0 to 9 */
    "-----", ".----", "..---", "...--", "....-", ".....", "-....",
    "--...", "---..", "----.",
};

static const char * GetCode(char letter)
{
    if ((letter >= 'a') && (letter <= 'z')) {
        return letterCodes[letter - 'a'];
    } else if ((letter >= 'A') && (letter <= 'Z')) {
        return letterCodes[letter - 'A'];
    } else if ((letter >= '0') && (letter <= '9')) {
        return digitCodes[letter - '0'];
    }

    switch (letter) {
    case '.': return ".-.-.-";
    case '-': return "-....-";
    case '/': return "-..-.";
    default:  return NULL;
    }
}

uint16_t Morse_GenerateTimings(const char * messageBuffer, uint8_t messageBufferSize, uint8_t * timingsLUT, uint16_t timingsLUTSize)
{
    uint16_t timingsIndex = 0;
    uint8_t gap = MORSE_HEAD; /* Silence before the next tone. Give the PTT some time to work */
    bool started = false;

    if (timingsLUTSize == 0) {
        return 0;
    }

    timingsLUT[timingsIndex++] = gap;

    for (uint8_t i=0; (i < messageBufferSize) && (messageBuffer[i] != '\0'); i++) {
        if (messageBuffer[i] == ' ') {
            /* Several spaces are still one gap */
            gap = MORSE_WORD_GAP;
            continue;
        }

        const char * code = GetCode(messageBuffer[i]);
        if (code == NULL) {
            continue;
        }

        for (; *code != '\0'; code++) {
            /* Always add silence and tone together, so that they keep alternating. The first silence is there already */
            if ((uint32_t) timingsIndex + (started ? 2 : 1) > timingsLUTSize) {
                return timingsIndex;
            }

            if (started) {
                timingsLUT[timingsIndex++] = gap;
            }
            timingsLUT[timingsIndex++] = (*code == '.') ? MORSE_SHORT : MORSE_LONG;

            started = true;
            gap = MORSE_ELEMENT_GAP;
        }

        gap = MORSE_LETTER_GAP;
    }

    return timingsIndex;
}
