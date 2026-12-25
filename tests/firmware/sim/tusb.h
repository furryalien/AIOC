/* Stand-in for tinyusb: only what the firmware uses. Values follow the USB CDC, HID and UAC2
 * specifications. Descriptor builders for whole audio/CDC/DFU blocks are placeholders, so the
 * configuration descriptor is NOT covered by these tests. */
#ifndef SIM_TUSB_H_
#define SIM_TUSB_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tusb_config.h"

#define OPT_MODE_FULL_SPEED     0x0100
#define OPT_OS_NONE             1
#define TUD_OPT_HIGH_SPEED      0

#define TU_ATTR_FAST_FUNC
#define TU_BREAKPOINT()         ((void) 0)
#define TU_LOG2(...)            ((void) 0)
#define TU_U16_LOW(x)           ((uint8_t) ((x) & 0xFF))
#define TU_U16_HIGH(x)          ((uint8_t) (((x) >> 8) & 0xFF))
#define TU_ARRAY_SIZE(a)        (sizeof(a) / sizeof((a)[0]))
#define U16_TO_U8S_LE(x)        TU_U16_LOW(x), TU_U16_HIGH(x)
/* Same behaviour as the original: leave the function when the condition is false */
#define TU_3RD(a, b, c, ...)    c
#define TU_CHECK2(cond, ret)    do { if (!(cond)) { return ret; } } while (0)
#define TU_CHECK1(cond)         TU_CHECK2(cond, false)
#define TU_ASSERT(...)          TU_3RD(__VA_ARGS__, TU_CHECK2, TU_CHECK1, 0)(__VA_ARGS__)
#define TU_VERIFY(...)          TU_3RD(__VA_ARGS__, TU_CHECK2, TU_CHECK1, 0)(__VA_ARGS__)

typedef enum { TUSB_SPEED_FULL = 0, TUSB_SPEED_LOW, TUSB_SPEED_HIGH } tusb_speed_t;
typedef enum {
    TUSB_DESC_DEVICE = 1, TUSB_DESC_CONFIGURATION = 2, TUSB_DESC_STRING = 3, TUSB_DESC_INTERFACE = 4,
    TUSB_DESC_ENDPOINT = 5, TUSB_DESC_BOS = 15
} tusb_desc_type_t;
enum { TUSB_CLASS_HID = 3, TUSB_CLASS_MISC = 0xEF, MISC_SUBCLASS_COMMON = 2, MISC_PROTOCOL_IAD = 1 };
enum { TUSB_XFER_INTERRUPT = 3 };

typedef struct __attribute__((packed)) {
    uint8_t bLength, bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    uint16_t idVendor, idProduct, bcdDevice;
    uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} tusb_desc_device_t;

typedef struct __attribute__((packed)) {
    uint8_t bmRequestType, bRequest;
    uint16_t wValue, wIndex, wLength;
} tusb_control_request_t;

/* device */
void tud_init(uint8_t rhport);
void tud_task(void);
bool tud_ready(void);
void tud_int_handler(uint8_t rhport);
tusb_speed_t tud_speed_get(void);
bool tud_control_xfer(uint8_t rhport, tusb_control_request_t const *req, void *buffer, uint16_t len);

/* CDC */
typedef struct __attribute__((packed)) {
    uint32_t bit_rate;
    uint8_t stop_bits, parity, data_bits;
} cdc_line_coding_t;
uint32_t tud_cdc_n_available(uint8_t itf);
int32_t  tud_cdc_n_read_char(uint8_t itf);
uint32_t tud_cdc_n_write_available(uint8_t itf);
uint32_t tud_cdc_n_write(uint8_t itf, void const *buffer, uint32_t len);
uint32_t tud_cdc_n_write_flush(uint8_t itf);
#define TUD_CDC_DESCRIPTOR(...)  0

/* HID. Report items are really encoded, so the tests can parse the report descriptor */
typedef enum { HID_REPORT_TYPE_INVALID, HID_REPORT_TYPE_INPUT, HID_REPORT_TYPE_OUTPUT, HID_REPORT_TYPE_FEATURE } hid_report_type_t;
bool tud_hid_ready(void);
bool tud_hid_report(uint8_t report_id, void const *report, uint16_t len);
enum { HID_ITF_PROTOCOL_NONE = 0, HID_SUBCLASS_BOOT = 1, HID_DESC_TYPE_HID = 0x21, HID_DESC_TYPE_REPORT = 0x22 };
#define HID_USAGE_PAGE_CONSUMER         0x0C
#define HID_USAGE_PAGE_TELEPHONY        0x0B
#define HID_USAGE_CONSUMER_CONTROL      0x01
#define HID_COLLECTION_APPLICATION      0x01
#define HID_DATA                        0x00
#define HID_VARIABLE                    0x02
#define HID_ABSOLUTE                    0x00
#define HID_RELATIVE                    0x04
#define HID_NULL_STATE                  0x40
#define HID_USAGE_PAGE(x)               0x05, x
#define HID_USAGE(x)                    0x09, x
#define HID_COLLECTION(x)               0xA1, x
#define HID_COLLECTION_END              0xC0
#define HID_LOGICAL_MIN(x)              0x15, x
#define HID_LOGICAL_MAX(x)              0x25, x
#define HID_LOGICAL_MAX_N(x, n)         0x26, U16_TO_U8S_LE(x)
#define HID_REPORT_SIZE(x)              0x75, x
#define HID_REPORT_COUNT(x)             0x95, x
#define HID_INPUT(x)                    0x81, x
#define HID_OUTPUT(x)                   0x91, x
#define HID_FEATURE(x)                  0xB1, x

/* DFU */
enum { DFU_ATTR_CAN_DOWNLOAD = 1, DFU_ATTR_CAN_UPLOAD = 2, DFU_ATTR_WILL_DETACH = 8 };
#define TUD_DFU_RT_DESCRIPTOR(...) 0

/* audio */
enum { AUDIO_CS_REQ_CUR = 1, AUDIO_CS_REQ_RANGE = 2 };
enum { AUDIO_FU_CTRL_MUTE = 1, AUDIO_FU_CTRL_VOLUME = 2 };
enum { AUDIO_CS_CTRL_SAM_FREQ = 1, AUDIO_CS_CTRL_CLK_VALID = 2 };
enum { AUDIO_TE_CTRL_CONNECTOR = 2 };
enum { AUDIO_FEEDBACK_METHOD_FREQUENCY_FIXED = 1 };
typedef struct __attribute__((packed)) { int8_t  bCur; } audio_control_cur_1_t;
typedef struct __attribute__((packed)) { int16_t bCur; } audio_control_cur_2_t;
typedef struct __attribute__((packed)) { int32_t bCur; } audio_control_cur_4_t;
#define audio_control_range_2_n_t(n) struct __attribute__((packed)) { uint16_t wNumSubRanges; \
    struct __attribute__((packed)) { int16_t bMin, bMax; uint16_t bRes; } subrange[n]; }
#define audio_control_range_4_n_t(n) struct __attribute__((packed)) { uint16_t wNumSubRanges; \
    struct __attribute__((packed)) { int32_t bMin, bMax; uint32_t bRes; } subrange[n]; }
typedef struct __attribute__((packed)) { uint8_t bNrChannels; uint32_t bmChannelConfig; uint8_t iChannelNames; } audio_desc_channel_cluster_t;
typedef struct {
    uint8_t method;
    uint32_t sample_freq;
    union { struct { uint32_t mclk_freq; } frequency; };
} audio_feedback_params_t;
bool     tud_audio_buffer_and_schedule_control_xfer(uint8_t rhport, tusb_control_request_t const *req, void *data, uint16_t len);
uint16_t tud_audio_available(void);
uint16_t tud_audio_read(void *buffer, uint16_t len);
uint16_t tud_audio_write(const void *data, uint16_t len);
bool     tud_audio_n_fb_set(uint8_t func_id, uint32_t feedback);

#define TUD_CONFIG_DESCRIPTOR(...)                      0
#define TUD_AUDIO_DESC_IAD(...)                         0
#define TUD_AUDIO_DESC_STD_AC(...)                      0
#define TUD_AUDIO_DESC_CS_AC(...)                       0
#define TUD_AUDIO_DESC_CLK_SRC(...)                     0
#define TUD_AUDIO_DESC_INPUT_TERM(...)                  0
#define TUD_AUDIO_DESC_OUTPUT_TERM(...)                 0
#define TUD_AUDIO_DESC_FEATURE_UNIT_ONE_CHANNEL(...)    0
#define TUD_AUDIO_DESC_STD_AS_INT(...)                  0
#define TUD_AUDIO_DESC_CS_AS_INT(...)                   0
#define TUD_AUDIO_DESC_TYPE_I_FORMAT(...)               0
#define TUD_AUDIO_DESC_STD_AS_ISO_EP(...)               0
#define TUD_AUDIO_DESC_CS_AS_ISO_EP(...)                0
#define TUD_AUDIO_DESC_STD_AS_ISO_FB_EP(...)            0

/* Callbacks the firmware provides */
void     tud_suspend_cb(bool remote_wakeup_en);
void     tud_umount_cb(void);
void     tud_cdc_rx_cb(uint8_t itf);
void     tud_cdc_tx_complete_cb(uint8_t itf);
void     tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding);
void     tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts);
uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t id, hid_report_type_t type, uint8_t *buffer, uint16_t len);
void     tud_hid_set_report_cb(uint8_t itf, uint8_t id, hid_report_type_t type, uint8_t const *buffer, uint16_t len);
uint8_t const  *tud_hid_descriptor_report_cb(uint8_t itf);
uint8_t const  *tud_descriptor_device_cb(void);
uint8_t const  *tud_descriptor_configuration_cb(uint8_t index);
uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid);
bool     tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *req, uint8_t *buf);
bool     tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *req);
bool     tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *req);
bool     tud_audio_set_itf_close_EP_cb(uint8_t rhport, tusb_control_request_t const *req);
bool     tud_audio_tx_done_pre_load_cb(uint8_t rhport, uint8_t itf, uint8_t ep_in, uint8_t alt);
bool     tud_audio_rx_done_post_read_cb(uint8_t rhport, uint16_t bytes, uint8_t func_id, uint8_t ep_out, uint8_t alt);
void     tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt, audio_feedback_params_t *param);
void     tud_audio_feedback_interval_isr(uint8_t func_id, uint32_t frame, uint8_t shift);
bool     tud_audio_feedback_format_correction_cb(uint8_t func_id);
void     tud_dfu_runtime_reboot_to_dfu_cb(void);

#endif
