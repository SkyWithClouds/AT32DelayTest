#pragma once
#include "link.h"
#include <stdio.h>
#include <stdint.h>

#define BOOL(x) ((x) ? "true" : "false")
#define MAX_SAMPLES 1000
#define USB_REPORT_CAP 1024
typedef struct {
    bool connected, hs, xinput;
    uint8_t interval;
    uint32_t period_us;
} Port;
typedef struct {
    bool checked, verified, connected, scanning, checking;
    const char *error;
    uint32_t epoch;
} Radio;
typedef struct {
    bool wireless, polling, latency, manual;
    uint16_t samples, width, gap_min, gap_max;
} Settings;

extern Port wired;
extern Radio bt;
extern volatile bool armed;
extern volatile uint64_t released;
extern bool running, wireless;

void board_init(void);
bool pc_power(void);
void panel(void);
uint64_t micros(void);
uint64_t pulse(uint16_t ms, bool sync);
void release_key(void);
void serial_init(void);
void serial_task(void);
void send_line(const char *format, ...) __attribute__((format(printf,1,2)));
void fault(const char *reason);
void host_init(void);
void host_reset(void);
void host_task(void);
void bus_init(void);
bool spi_frame(const Frame *tx, Frame *rx, bool check);
uint8_t probe_lines(void);
bool irq_pending(void);
void check_begin(void);
const char *radio_command(uint8_t op, const void *data, unsigned len);
void radio_task(void);
void forget_input(bool ble);
void input_report(bool ble, uint8_t id, const uint8_t *p, unsigned len,
                  uint64_t time, uint32_t stamp);
void radio_report(const RadioReport *r);
const char *start_test(Settings opts);
void stop_test(void);
void measure_task(void);
