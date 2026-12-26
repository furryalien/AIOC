/* Simulated USB stack and host */
#include "sim.h"
#include <string.h>

typedef struct { uint8_t data[8192]; size_t len, cap; } fifo_t;
static fifo_t to_fw = { .cap = CFG_TUD_CDC_RX_BUFSIZE }, to_host = { .cap = CFG_TUD_CDC_TX_BUFSIZE };
static fifo_t play = { .cap = CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ }, record = { .cap = 8192 };

static size_t put(fifo_t *f, const void *data, size_t n)
{
    n = n < f->cap - f->len ? n : f->cap - f->len;
    memcpy(f->data + f->len, data, n);
    f->len += n;
    return n;
}
static size_t get(fifo_t *f, void *data, size_t n)
{
    n = n < f->len ? n : f->len;
    memcpy(data, f->data, n);
    memmove(f->data, f->data + n, f->len -= n);
    return n;
}

bool usb_started;
unsigned usb_tasks;
tusb_speed_t usb_speed = TUSB_SPEED_FULL;
void tud_init(uint8_t p) { (void) p; usb_started = true; }
void tud_task(void) { usb_tasks++; }
bool usb_ready = true;
bool tud_ready(void) { return usb_ready; }
void tud_int_handler(uint8_t p) { (void) p; }
tusb_speed_t tud_speed_get(void) { return usb_speed; }

uint8_t usb_ctrl[256];
unsigned usb_ctrl_len;
bool tud_control_xfer(uint8_t p, tusb_control_request_t const *r, void *buffer, uint16_t len)
{
    (void) p;
    usb_ctrl_len = len < r->wLength ? len : r->wLength;
    memcpy(usb_ctrl, buffer, usb_ctrl_len);
    return true;
}
bool tud_audio_buffer_and_schedule_control_xfer(uint8_t p, tusb_control_request_t const *r, void *data, uint16_t len)
{
    return tud_control_xfer(p, r, data, len);
}

/* CDC */
unsigned usb_calls_from_isr;
#define TASK_ONLY() (usb_calls_from_isr += in_isr > 0)
unsigned cdc_flushes;
uint32_t tud_cdc_n_available(uint8_t i) { TASK_ONLY(); (void) i; return to_fw.len; }
void (*sim_on_cdc_read)(void);
int32_t tud_cdc_n_read_char(uint8_t i)
{
    TASK_ONLY();
    uint8_t c;
    (void) i;
    int32_t r = get(&to_fw, &c, 1) ? c : -1;
    if (sim_on_cdc_read) { sim_on_cdc_read(); }
    return r;
}
uint32_t tud_cdc_n_write_available(uint8_t i) { TASK_ONLY(); (void) i; return to_host.cap - to_host.len; }
uint32_t tud_cdc_n_write(uint8_t i, void const *b, uint32_t n) { TASK_ONLY(); (void) i; return put(&to_host, b, n); }
uint32_t tud_cdc_n_write_flush(uint8_t i) { TASK_ONLY(); (void) i; cdc_flushes++; return to_host.len; }
size_t host_serial_write(const void *data, size_t len)
{
    size_t n = put(&to_fw, data, len);
    tud_cdc_rx_cb(0);
    return n;
}
size_t host_serial_read(void *data, size_t max)
{
    size_t n = get(&to_host, data, max);
    if (n) { tud_cdc_tx_complete_cb(0); }
    return n;
}

/* HID */
bool hid_busy;
uint8_t hid_last[8];
unsigned hid_count;
bool tud_hid_ready(void) { TASK_ONLY();  return !hid_busy; }
bool tud_hid_report(uint8_t id, void const *report, uint16_t len)
{ TASK_ONLY();
(void) id;
    if (hid_busy || len > sizeof(hid_last)) { return false; }   /* like tinyusb: endpoint in use */
    memcpy(hid_last, report, len);
    hid_count++;
    hid_busy = true;
    return true;
}
__attribute__((weak)) void tud_hid_report_complete_cb(uint8_t i, uint8_t const *r, uint16_t n) { (void) i; (void) r; (void) n; }
void host_hid_poll(void)
{
    if (hid_busy) {
        hid_busy = false;
        tud_hid_report_complete_cb(0, hid_last, 4);
    }
    sim_main_loop_work();
}
void host_gpio(uint8_t mask)
{
    uint8_t r[4] = { 0, mask, 0xFF, 0 };
    tud_hid_set_report_cb(0, 0, HID_REPORT_TYPE_OUTPUT, r, 4);
    sim_main_loop_work();
}
void host_reg_write(uint8_t ctrl, uint8_t addr, uint32_t v)
{
    uint8_t r[6] = { ctrl, addr, v, v >> 8, v >> 16, v >> 24 };
    tud_hid_set_report_cb(0, 0, HID_REPORT_TYPE_FEATURE, r, 6);
}
uint32_t host_reg_read(uint8_t addr)
{
    uint8_t r[6];
    host_reg_write(0, addr, 0);
    tud_hid_get_report_cb(0, 0, HID_REPORT_TYPE_FEATURE, r, 6);
    return r[2] | r[3] << 8 | r[4] << 16 | (uint32_t) r[5] << 24;
}

/* audio */
uint32_t fb_value;
uint16_t tud_audio_available(void) { return play.len; }
uint16_t tud_audio_read(void *b, uint16_t n) { return get(&play, b, n); }
uint16_t tud_audio_write(const void *b, uint16_t n) { return put(&record, b, n); }
bool tud_audio_n_fb_set(uint8_t f, uint32_t v) { (void) f; fb_value = v; return true; }
bool host_audio_set(uint8_t entity, uint8_t control, uint8_t ch, int32_t v, uint16_t len)
{
    uint8_t buf[64] = { v, v >> 8, v >> 16, v >> 24 };
    tusb_control_request_t r = { 0x21, AUDIO_CS_REQ_CUR, control << 8 | ch, entity << 8 | ITF_NUM_AUDIO_CONTROL, len };
    return tud_audio_set_req_entity_cb(0, &r, buf);
}
bool host_audio_get(uint8_t entity, uint8_t control, uint8_t ch, uint8_t request)
{
    tusb_control_request_t r = { 0xA1, request, control << 8 | ch, entity << 8 | ITF_NUM_AUDIO_CONTROL, 256 };
    return tud_audio_get_req_entity_cb(0, &r);
}
void host_stream(uint8_t itf, bool on)
{
    tusb_control_request_t r = { 0x01, 11, on, itf, 0 };
    if (on) {
        tud_audio_set_itf_cb(0, &r);
        if (itf == ITF_NUM_AUDIO_STREAMING_IN) { tud_audio_tx_done_pre_load_cb(0, itf, EPNUM_AUDIO_IN, 1); }
    } else {
        tud_audio_set_itf_close_EP_cb(0, &r);
        tud_audio_set_itf_cb(0, &r);
    }
}
void host_play(const int16_t *s, size_t count)
{
    size_t n = put(&play, s, count * 2);
    tud_audio_rx_done_post_read_cb(0, n, 0, EPNUM_AUDIO_OUT, 1);
}
size_t host_record(int16_t *s, size_t max) { return get(&record, s, max * 2) / 2; }
__attribute__((weak)) void tud_mount_cb(void) {}
void host_usb_reset(void)
{
    /* What tinyusb does on a bus reset: drop queued data. The firmware then only hears of the new mount */
    to_fw.len = to_host.len = play.len = 0;
    hid_busy = false;
    tud_mount_cb();
}
