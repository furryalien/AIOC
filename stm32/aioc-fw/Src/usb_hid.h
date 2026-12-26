#ifndef USB_HID_H_
#define USB_HID_H_

#include <stdint.h>
#include <stdbool.h>

#define USB_HID_BUTTON_VOLUP    0x01
#define USB_HID_BUTTON_VOLDN    0x02
#define USB_HID_BUTTON_PLAYMUTE 0x04
#define USB_HID_BUTTON_RECMUTE  0x08

void USB_HIDInit(void);
void USB_HIDTask(void);

/* Forgets the GPIO state set by the host. To be called when the host is gone or (re-)enumerates. */
void USB_HIDReset(void);

/* Updates the buttons from the states of all inputs (IO_INPUT_x). Can be called from interrupts. */
void USB_HIDUpdateButtons(uint32_t inputs);

#endif /* USB_HID_H_ */
