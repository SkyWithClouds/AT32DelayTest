#include "tester.h"
#include "usb_core.h"
#include "usbh_ctrl.h"
#include "usbh_int.h"

Port wired;
static otg_core_type hs;
static uint64_t repower, attach_deadline;
static volatile bool power_fault, transfer_fault, overflow;
static bool enabled;
static struct {
    uint8_t itf, ep, out, channel, step, subclass;
    uint16_t size, out_size, desc_size;
    uint32_t frames, due, sent;
    bool pending, ids;
    uint8_t data[USB_REPORT_CAP] __attribute__((aligned(4)));
} pipe_in;

typedef struct {
    uint64_t t;
    unsigned n;
    uint8_t data[USB_REPORT_CAP];
} Arrival;
#define SLOTS 8u
static Arrival queue[SLOTS];
static volatile unsigned head, tail;

static void power(bool on)
{
    gpio_bits_write(GPIOA, GPIO_PINS_8, on && pc_power());
}

static usb_sts_type vbus(void *host, confirm_state on)
{
    power(on && enabled && host == &hs.host);
    return USB_OK;
}

static usb_sts_type clear_pipe(void *ctx)
{
    (void)ctx;
    wired.connected = false;
    pipe_in.pending = false;
    head = tail = 0;
    return USB_OK;
}

static usb_sts_type attach(void)
{
    attach_deadline = micros() + 5000000;
    return USB_OK;
}

static usb_sts_type speed(uint8_t value)
{
    wired.hs = value == USB_HIGH_SPEED;
    if (value > USB_FULL_SPEED) transfer_fault = true;
    return USB_OK;
}

static usb_sts_type gone(void)
{
    if (running && !wireless) stop_test();
    forget_input(false);
    send_line("{\"type\":\"event\",\"name\":\"wired_disconnected\",\"data\":{}}");
    return USB_OK;
}

/* Parse the actual configuration, including interspersed HID/XUSB descriptors.
 * Select alt 0, prefer XInput over compatibility HID and ignore boot mice. */
static bool parse_config(const uint8_t *p, unsigned len)
{
    int best = 0, score = 0;
    uint8_t itf = 0, subclass = 0, out = 0;
    uint16_t report = 0, out_size = 0;
    memset(&pipe_in, 0, sizeof pipe_in);
    if (len < 9 || p[1] != 2 || p[0] != 9) return false;
    while (len) {
        unsigned n = p[0];
        if (n < 2 || n > len) return false;
        if (p[1] == 4 && n >= 9) {
            itf = p[2];
            subclass = p[6];
            out = out_size = report = 0;
            score = 0;
            if (!p[3] && p[5] == 3 && !(p[6] == 1 && p[7] == 2))
                score = p[7] == 1 ? 1 : 2;
            if (!p[3] && p[5] == 0xff && p[6] == 0x5d && p[7] == 1) score = 3;
        } else if (p[1] == 0x21 && n >= 9 && p[6] == 0x22) {
            report = p[7] | (p[8] << 8);
        } else if (p[1] == 5 && n >= 7 && (p[3] & 3) == 3 && score) {
            unsigned size = p[4] | (p[5] << 8);
            if (!size || size > (wired.hs ? 1024u : 64u) || !p[6] ||
                (wired.hs && p[6] > 16)) return false;
            if (!(p[2] & 0x80)) {
                out = p[2];
                out_size = size;
                if (best && pipe_in.itf == itf) {
                    pipe_in.out = out;
                    pipe_in.out_size = size;
                }
            } else if (score > best && (p[2] & 15)) {
                best = score;
                pipe_in.itf = itf;
                pipe_in.subclass = subclass;
                pipe_in.ep = p[2];
                pipe_in.size = size;
                pipe_in.out = out;
                pipe_in.out_size = out_size;
                pipe_in.desc_size = report;
                wired.xinput = score == 3;
                wired.interval = p[6];
                pipe_in.frames = wired.hs ? 1u << (p[6] - 1) : p[6];
                wired.period_us = pipe_in.frames * (wired.hs ? 125 : 1000);
            }
        }
        len -= n;
        p += n;
    }
    return best && (!wired.xinput || pipe_in.size >= 20);
}

static usb_sts_type open_pipe(void *ctx)
{
    usbh_core_type *h = ctx;
    uint16_t ch = usbh_alloc_channel(h, pipe_in.ep);
    if (ch >= USB_HOST_CHANNEL_NUM) return USB_NOT_SUPPORT;
    pipe_in.channel = ch;
    usbh_hc_open(h, ch, pipe_in.ep, h->dev.address, EPT_INT_TYPE, pipe_in.size, h->dev.speed);
    usbh_set_toggle(h, ch, 0);
    return USB_OK;
}

static usb_sts_type control(usbh_core_type *h, uint8_t type, uint8_t op, uint16_t value,
                            uint16_t length)
{
    if (h->ctrl.state == CONTROL_IDLE) {
        h->ctrl.setup = (usb_setup_type){.bmRequestType = type, .bRequest = op,
            .wIndex = pipe_in.itf, .wValue = value, .wLength = length};
        usbh_ctrl_request(h, pipe_in.data, length);
    }
    return usbh_ctrl_result_check(h, CONTROL_IDLE, ENUM_COMPLETE);
}

static bool numbered(const uint8_t *p, unsigned n)
{
    for (unsigned i = 0; i < n;) {
        uint8_t tag = p[i++];
        if (tag == 0x85 && i < n) return true;
        if (tag == 0xfe && i < n) i += 2u + p[i];
        else i += (tag & 3) == 3 ? 4 : tag & 3;
    }
    return false;
}

static usb_sts_type setup_pad(void *ctx)
{
    usbh_core_type *h = ctx;
    usb_sts_type status = USB_OK;
    if (wired.xinput) {
        /* Xbox 360 third-party controllers may wait for this vendor IN. */
        status = control(h, 0xc1, 1, 0x0100, 20);
        if (status == USB_WAIT) return status;
        if (pipe_in.out && pipe_in.out_size >= 3) {
            static uint8_t led[4] = {1, 3, 2, 0};
            uint16_t ch = usbh_alloc_channel(h, pipe_in.out);
            if (ch < USB_HOST_CHANNEL_NUM) {
                usbh_hc_open(h, ch, pipe_in.out, h->dev.address, EPT_INT_TYPE,
                             pipe_in.out_size, h->dev.speed);
                usbh_set_toggle(h, ch, 0);
                usbh_interrupt_send(h, ch, led, 3);
            }
        }
    } else {
        switch (pipe_in.step) {
        case 0:
            if (pipe_in.desc_size && pipe_in.desc_size <= sizeof pipe_in.data) {
                status = control(h, 0x81, 6, 0x2200, pipe_in.desc_size);
                if (status == USB_OK)
                    pipe_in.ids = numbered(pipe_in.data, h->hch[h->ctrl.hch_in].trans_count);
            }
            break;
        case 1:
            if (pipe_in.subclass == 1) status = control(h, 0x21, 11, 1, 0);
            break;
        case 2:
            status = control(h, 0x21, 10, 0, 0); /* SET_IDLE, change only */
            break;
        case 3:
            if (!pipe_in.ids) {
                status = control(h, 0xa1, 1, 0x100, pipe_in.size);
                unsigned n = h->hch[h->ctrl.hch_in].trans_count;
                if (status == USB_OK && n && n <= pipe_in.size)
                    input_report(false, 0, pipe_in.data, n, micros(), 0);
            }
            break;
        }
        if (status == USB_WAIT) return status;
        if (status == USB_ERROR) return status;
        if (++pipe_in.step < 4) return USB_WAIT;
    }
    if (status == USB_ERROR) return status;
    attach_deadline = 0;
    pipe_in.due = h->timer;
    __DMB();
    wired.connected = true;
    send_line("{\"type\":\"event\",\"name\":\"wired_connected\",\"data\":{"
              "\"protocol\":\"%s\",\"usb_speed\":\"%s\",\"endpoint_binterval\":%u,"
              "\"period_us\":%lu}}", wired.xinput ? "XInput" : "HID",
              wired.hs ? "HS" : "FS", wired.interval, (unsigned long)wired.period_us);
    return USB_OK;
}

/* The controller schedules the next frame using HFNUM parity. Re-arm inside
 * the IRQ, including on NAK, so bInterval=1 needs no main-loop or ms tick. */
void OTGHS_IRQHandler(void)
{
    usbh_core_type *h = &hs.host;
    uint64_t t = micros();
    if (OTG_HOST(h->usb_reg)->hprt & USB_OTG_HPRT_PRTOVRCACT) {
        power(false);
        power_fault = true;
    }
    usbh_irq_handler(&hs);
    if (!wired.connected || !h->conn_sts || power_fault) return;
    unsigned ch = pipe_in.channel;
    if (pipe_in.pending) {
        urb_sts_type state = h->urb_state[ch];
        if (state == URB_IDLE) {
            if (h->timer - pipe_in.sent > 32) transfer_fault = true;
            return;
        }
        pipe_in.pending = false;
        if (state == URB_DONE) {
            unsigned n = h->hch[ch].trans_count;
            uint8_t *data = pipe_in.data;
            if (n && n <= pipe_in.size &&
                (!wired.xinput || (n == 20 && data[0] == 0 && data[1] == 20))) {
                unsigned next = (head + 1) % SLOTS;
                if (next == tail) overflow = true;
                else {
                    Arrival *r = &queue[head];
                    r->t = t;
                    r->n = n;
                    memcpy(r->data, data, n);
                    __DMB();
                    head = next;
                }
            }
        } else if (state != URB_NOTREADY && state != URB_NYET) {
            transfer_fault = true;
            return;
        }
    }
    if ((int32_t)(h->timer - pipe_in.due) >= 0) {
        pipe_in.pending = true;
        pipe_in.sent = h->timer;
        pipe_in.due = h->timer + pipe_in.frames;
        usbh_interrupt_recv(h, ch, pipe_in.data, pipe_in.size);
    }
}

static usb_sts_type drain(void *ctx)
{
    if (ctx != &hs.host) return USB_FAIL;
    while (tail != head) {
        __DMB();
        Arrival *r = &queue[tail];
        input_report(false, pipe_in.ids ? r->data[0] : 0, r->data, r->n, r->t, (uint32_t)r->t);
        __DMB();
        tail = (tail + 1) % SLOTS;
    }
    return USB_OK;
}

static usbh_class_handler_type pad = {open_pipe, clear_pipe, setup_pad, drain, &pipe_in};
static usbh_user_handler_type app = {
    .user_init = attach, .user_reset = attach, .user_attached = attach,
    .user_disconnect = gone, .user_speed = speed,
    .user_enumeration_done = attach, .user_active_vbus = vbus
};

void host_init(void)
{
    power(false);
    enabled = false;
    crm_periph_clock_enable(CRM_OTGHS_PERIPH_CLOCK, TRUE);
    OTG2_GLOBAL->gccfg_bit.pwrdown = TRUE;
    usb_delay_ms(2);
    usbh_init(&hs, USB_HIGH_SPEED_CORE_ID, USB_OTG2_ID, &pad, &app);
    attach_deadline = 0;
    enabled = true;
    nvic_irq_enable(OTGHS_IRQn, 1, 0);
    power(true);
}

void host_reset(void)
{
    NVIC_DisableIRQ(OTGHS_IRQn);
    power(false);
    if (wired.connected) gone();
    clear_pipe(&hs.host);
    wired = (Port){0};
    enabled = power_fault = transfer_fault = overflow = false;
    repower = micros() + 500000;
}

void host_task(void)
{
    usbh_core_type *h = &hs.host;
    if (!enabled) {
        if (pc_power() && micros() >= repower && !running) {
            memset(&hs, 0, sizeof hs);
            NVIC_ClearPendingIRQ(OTGHS_IRQn);
            host_init();
        }
        return;
    }
    if (overflow) {
        overflow = false;
        if (running && !wireless) {
            fault("ERR_USB_BACKLOG");
            stop_test();
        }
    }
    if (!pc_power() || power_fault || transfer_fault || h->global_state == USBH_DISCONNECT ||
        h->global_state == USBH_ERROR_STATE || h->global_state == USBH_UNSUPPORT ||
        (attach_deadline && micros() > attach_deadline)) {
        if (power_fault) fault("ERR_OVERCURRENT");
        else if (pc_power() && h->global_state != USBH_DISCONNECT) fault("ERR_USB_ENUM");
        host_reset();
        return;
    }
    if (h->global_state == USBH_IDLE && (running || bt.checking)) return;
    /* Bound configuration reads BEFORE letting the middleware use wTotalLength.
     * Skip optional string requests, which would overwrite rx_buffer. */
    if (h->global_state == USBH_ENUMERATION && h->enum_state == ENUM_GET_FULL_CFG) {
        unsigned n = h->dev.cfg_desc.cfg.wTotalLength;
        if (n < 9 || n > sizeof h->rx_buffer) {
            transfer_fault = true;
            return;
        }
        if (h->ctrl.state == CONTROL_IDLE) usbh_get_configure_descriptor(h, n);
        usb_sts_type st = usbh_ctrl_result_check(h, CONTROL_IDLE, ENUM_SET_CONFIG);
        if (st == USB_OK) {
            if (h->hch[h->ctrl.hch_in].trans_count != n || !parse_config(h->rx_buffer, n))
                transfer_fault = true;
        } else if (st != USB_WAIT) transfer_fault = true;
        return;
    }
    usbh_loop_handler(h);
}
