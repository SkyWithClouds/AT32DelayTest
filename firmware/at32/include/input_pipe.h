#pragma once
#include "tester.h"

typedef struct {
    uint8_t itf, ep, out, channel, step, subclass;
    uint16_t size, out_size, desc_size;
    uint32_t frames, due, sent;
    bool pending, ids;
    uint8_t data[USB_REPORT_CAP] __attribute__((aligned(4)));
} InputPipe;

bool parse_config(InputPipe *pipe, Port *port, const uint8_t *data, unsigned n);
bool numbered(const uint8_t *data, unsigned n);
bool xinput_report(const uint8_t *data, unsigned n);
