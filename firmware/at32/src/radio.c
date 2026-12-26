#include "tester.h"
#include "at32f402_405.h"

#define ABSENT "ERR_NRF_NOT_SOLDERED"
#define BAD "ERR_SPI_BAD_CRC"
#define TIMEOUT "ERR_SPI_TIMEOUT"
#define UNREADY "ERR_BLE_NOT_READY"
Radio bt = {.error = "ERR_BT_CHECK_REQUIRED"};
static enum {RESET_LOW, BOOT, ASK, ANSWER} stage;
static uint64_t due, deadline, heartbeat, scan_end, last_status;
static Identity who;
static uint8_t seq, passed;
static bool pins;
static unsigned failures;

static void mac_text(char *out, const uint8_t *p)
{
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", p[5],p[4],p[3],p[2],p[1],p[0]);
}

static void connection(bool on, uint8_t reason)
{
    if (on == bt.connected && !reason) return;
    bt.connected = on;
    if (!on && running && wireless) stop_test();
    forget_input(true);
    send_line("{\"type\":\"event\",\"name\":\"ble_%s\",\"data\":{\"reason\":%u}}",
              on ? "connected" : "disconnected", reason);
}

static void result(const char *err, const char *detail)
{
    char mac[18];
    mac_text(mac, who.mac);
    bt.checked = true;
    bt.checking = false;
    bt.verified = !err;
    bt.error = err ? err : "NONE";
    last_status = micros();
    heartbeat = last_status + 500000;
    failures = 0;
    send_line("{\"type\":\"bt_check\",\"ok\":%s,\"stage1_pin_ok\":%s,"
              "\"stage2_spi_ok\":%s,\"err\":\"%s\",\"chip_id\":\"0x%08lX\","
              "\"fw_ver\":\"%u.%u.%u\",\"mac\":\"%s\",\"ble_ready\":%s,\"detail\":\"%s\"}",
              BOOL(bt.verified), BOOL(pins), BOOL(passed == 3), bt.error, (unsigned long)who.chip,
              who.version[0], who.version[1], who.version[2], mac, BOOL(who.ready), detail);
}

void check_begin(void)
{
    connection(false, 0);
    bt = (Radio){.checking=true, .error="ERR_BT_CHECK_REQUIRED"};
    who = (Identity){0};
    pins = false;
    passed = 0;
    stage = RESET_LOW;
    gpio_bits_set(GPIOA, GPIO_PINS_4);
    gpio_bits_reset(GPIOB, GPIO_PINS_2);
    due = micros() + 10000;
}

static const char *exchange(uint8_t op, const void *data, unsigned n, Frame *rx)
{
    Frame f = packet(op, op ? ++seq : 0, data, n);
    bool done = spi_frame(&f, rx, bt.checking);
    due = micros() + 450; /* SPIS processing and EasyDMA re-arm time */
    if (!done) return TIMEOUT;
    if (intact(rx)) return NULL;
    const uint8_t *bytes = (const void *)rx;
    for (unsigned i=1; i<sizeof *rx; i++) if (bytes[i] != bytes[0]) return BAD;
    return bytes[0] == 0 || bytes[0] == 255 ? ABSENT : BAD;
}

static void check_task(void)
{
    Frame f;
    const char *err;
    uint64_t now = micros();
    if (now < due) return;
    switch (stage) {
    case RESET_LOW:
        gpio_bits_set(GPIOB, GPIO_PINS_2);
        due = micros() + 100000;
        stage = BOOT;
        break;
    case BOOT: {
        uint8_t bits = probe_lines();
        if (bits != 8) {
            const char *why = (bits >> 2) == 0 ? "MISO stuck LOW" :
                (bits >> 2) == 3 ? "MISO stuck HIGH" :
                (bits >> 2) != 2 ? "MISO inconsistent" :
                (bits & 3) == 2 ? "IRQ floating: check RAW, solder and firmware" :
                "IRQ stuck HIGH or inconsistent";
            result(ABSENT, why);
            break;
        }
        pins = true;
        stage = ASK;
        break;
    }
    case ASK:
        err = exchange(CMD_WHOAMI, NULL, 0, &f);
        if (err) { result(err, "Failed to clock SPIS idle frame"); break; }
        stage = ANSWER;
        deadline = micros() + 50000;
        break;
    case ANSWER:
        if (!irq_pending()) {
            if (now >= deadline) result(TIMEOUT, "WHOAMI IRQ timeout");
            break;
        }
        err = exchange(CMD_READ, NULL, 0, &f);
        if (err) { result(err, "Invalid WHOAMI response"); break; }
        if (f.op != CMD_WHOAMI || f.seq != seq || f.len != sizeof who) {
            result(BAD, "Unexpected WHOAMI header");
            break;
        }
        memcpy(&who, f.payload, sizeof who);
        if (who.chip != CHIP_NRF52840) { result(BAD, "Wrong chip ID"); break; }
        if (who.ready != 1 || who.version[0] != FW_MAJOR) {
            result(UNREADY, "BLE stack or major version");
            break;
        }
        if (++passed == 3) result(NULL, "Pins OK, WHOAMI 3/3");
        else stage = ASK;
        break;
    }
}

static void event(const Frame *f)
{
    if (f->op == EVT_SCAN_RESULT && f->len == sizeof(ScanResult)) {
        ScanResult r;
        char mac[18];
        memcpy(&r, f->payload, sizeof r);
        mac_text(mac, r.mac);
        r.name[sizeof r.name - 1] = 0;
        for (char *p=r.name; *p; p++)
            if ((unsigned char)*p < 32 || *p == '"' || *p == '\\') *p = ' ';
        send_line("{\"type\":\"event\",\"name\":\"ble_scan_result\",\"data\":{"
                  "\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d,\"priority\":%u}}",
                  mac, r.name, r.rssi, r.priority);
    } else if (f->op == EVT_BLE_STATE && f->len == sizeof(LinkState)) {
        LinkState s;
        memcpy(&s, f->payload, sizeof s);
        last_status = micros();
        bt.scanning = s.scanning;
        connection(s.connected, s.reason);
    } else if (f->op == EVT_HID_REPORT && f->len == sizeof(RadioReport) && bt.connected) {
        RadioReport r;
        memcpy(&r, f->payload, sizeof r);
        radio_report(&r);
    } else if (f->op == EVT_FAULT) {
        fault("ERR_NRF_EVENT");
        if (running && wireless) stop_test();
    }
}

static void lock(const char *err)
{
    bt.verified = bt.scanning = false;
    bt.error = err;
    connection(false, 0);
    fault(err);
}

const char *radio_command(uint8_t op, const void *data, unsigned len)
{
    if (!bt.verified) return bt.error;
    if (micros() < due) return "ERR_BUSY";
    Frame rx;
    const char *err = exchange(op, data, len, &rx);
    if (err) {
        if (op != CMD_READ || ++failures >= 3) lock(err);
        return err;
    }
    failures = 0;
    event(&rx);
    if (op == CMD_BLE_SCAN_START) {
        uint32_t ms;
        memcpy(&ms, data, sizeof ms);
        scan_end = micros() + ms * 1000u;
        bt.scanning = true;
    }
    if (op == CMD_BLE_SCAN_STOP || op == CMD_BLE_CONNECT) bt.scanning = false;
    return NULL;
}

void radio_task(void)
{
    if (bt.checking) { check_task(); return; }
    uint64_t now = micros();
    if (!bt.verified || now < due) return;
    if (now - last_status > 3000000) { lock(TIMEOUT); return; }
    if (irq_pending()) radio_command(CMD_READ, NULL, 0);
    else if (bt.scanning && now >= scan_end) radio_command(CMD_BLE_SCAN_STOP, NULL, 0);
    else if (now >= heartbeat) {
        radio_command(CMD_GET_STATUS, NULL, 0);
        heartbeat = now + 800000;
    }
}
