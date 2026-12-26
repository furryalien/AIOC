/* Builds the firmware's main.c. Its only ARM instructions are the jump into the ROM bootloader,
 * which becomes a call the tests can see. */
#include "sim_chip.h"
void sim_enter_bootloader(void);
#define main firmware_main
#define asm
#define volatile(...) sim_enter_bootloader()
#include "main.c"
