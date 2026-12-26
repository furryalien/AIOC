#ifndef USB_AUDIO_H_
#define USB_AUDIO_H_

#include <stdint.h>

typedef enum {
    USB_AUDIO_RXGAIN_1X,
    USB_AUDIO_RXGAIN_2X,
    USB_AUDIO_RXGAIN_4X,
    USB_AUDIO_RXGAIN_8X,
    USB_AUDIO_RXGAIN_16X,
} usb_audio_rxgain_t;

typedef enum {
    USB_AUDIO_TXBOOST_OFF,
    USB_AUDIO_TXBOOST_ON
} usb_audio_txboost_t;

void USB_AudioInit(void);

#endif /* USB_AUDIO_H_ */
