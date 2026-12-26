#include "input_pipe.h"

/* Parse the actual configuration, including interspersed HID/XUSB descriptors.
 * Select alt 0, prefer XInput over compatibility HID and ignore boot mice. */
bool parse_config(InputPipe *in, Port *port, const uint8_t *p, unsigned len)
{
    int best = 0, score = 0;
    uint8_t itf = 0, subclass = 0, out = 0;
    uint16_t report = 0, out_size = 0;
    memset(in, 0, sizeof *in);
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
            if (!size || size > (port->hs ? 1024u : 64u) || !p[6] ||
                (port->hs && p[6] > 16)) return false;
            if (!(p[2] & 0x80)) {
                out = p[2];
                out_size = size;
                if (best && in->itf == itf) {
                    in->out = out;
                    in->out_size = size;
                }
            } else if (score > best && (p[2] & 15)) {
                best = score;
                in->itf = itf;
                in->subclass = subclass;
                in->ep = p[2];
                in->size = size;
                in->out = out;
                in->out_size = out_size;
                in->desc_size = report;
                port->xinput = score == 3;
                port->interval = p[6];
                in->frames = port->hs ? 1u << (p[6] - 1) : p[6];
                port->period_us = in->frames * (port->hs ? 125 : 1000);
            }
        }
        len -= n;
        p += n;
    }
    return best && (!port->xinput || in->size >= 20);
}

bool numbered(const uint8_t *p, unsigned n)
{
    for (unsigned i = 0; i < n;) {
        uint8_t tag = p[i++];
        if (tag == 0x85 && i < n) return true;
        if (tag == 0xfe && i < n) i += 2u + p[i];
        else i += (tag & 3) == 3 ? 4 : tag & 3;
    }
    return false;
}

bool xinput_report(const uint8_t *data, unsigned n)
{
    return n == 20 && data[0] == 0 && data[1] == 20;
}
