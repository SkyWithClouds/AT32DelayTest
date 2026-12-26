#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define LINK_MAGIC 0x4E52u
#define CHIP_NRF52840 0x00052840u
#define FW_MAJOR 1
#define REPORT_CAP 64
enum command {
    CMD_READ = 0, CMD_WHOAMI, CMD_BLE_SCAN_START, CMD_BLE_SCAN_STOP,
    CMD_BLE_CONNECT, CMD_BLE_DISCONNECT, CMD_GET_STATUS,
    EVT_SCAN_RESULT = 0x81, EVT_HID_REPORT, EVT_BLE_STATE, EVT_FAULT
};

/* Little endian, one 88-byte transaction per CS. CRC includes zero padding.
 * CMD_READ clocks out the armed reply. A READ never generates a reply. */
typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t op, seq;
    uint16_t len;
    uint8_t payload[80];
    uint16_t crc;
} Frame;
typedef struct __attribute__((packed)) {
    uint32_t chip;
    uint8_t version[3], ready, mac[6];
} Identity;
typedef struct __attribute__((packed)) {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t priority;
    char name[32];
} ScanResult;
typedef struct __attribute__((packed)) {
    uint32_t stamp, elapsed, epoch;
    uint8_t id, size, bytes[REPORT_CAP];
} RadioReport;
typedef struct __attribute__((packed)) {
    uint8_t connected, scanning, reason;
} LinkState;
_Static_assert(sizeof(Frame)==88 && sizeof(RadioReport)<=80, "SPI ABI");

static inline uint16_t crc16_ccitt(const void *data, unsigned n)
{
    const uint8_t *p = data;
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= (uint16_t)*p++ << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}
static inline Frame packet(uint8_t op, uint8_t seq, const void *p, uint16_t n)
{
    Frame f = {.magic = LINK_MAGIC, .op = op, .seq = seq};
    if (n <= sizeof f.payload && n) {
        f.len = n;
        memcpy(f.payload, p, n);
    }
    f.crc = crc16_ccitt(&f, sizeof f - 2);
    return f;
}
static inline bool intact(const Frame *f)
{
    return f->magic == LINK_MAGIC && f->len <= sizeof f->payload &&
           f->crc == crc16_ccitt(f, sizeof *f - 2);
}
