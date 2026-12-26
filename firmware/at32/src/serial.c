#include "tester.h"
#include "usb_core.h"
#include "usbd_int.h"
#include "cdc_class.h"
#include "cdc_desc.h"
#include <ctype.h>
#include <stdarg.h>

static otg_core_type fs;
static uint8_t fifo[6144], tx[64] __attribute__((aligned(4)));
static unsigned put, take;
static bool online, lost;
static char line[512];
static unsigned used;

void OTGFS1_IRQHandler(void) { usbd_irq_handler(&fs); }

void serial_init(void)
{
    crm_periph_clock_enable(CRM_OTGFS1_PERIPH_CLOCK, TRUE);
    OTG1_GLOBAL->gccfg_bit.vbusig = TRUE;
    usbd_init(&fs, USB_FULL_SPEED_CORE_ID, USB_OTG1_ID, &cdc_class_handler, &cdc_desc_handler);
    fs.usb_reg->gccfg_bit.vbusig = TRUE;
    online = pc_power();
    if (!online) usbd_disconnect(&fs.dev);
    nvic_irq_enable(OTGFS1_IRQn, 3, 0);
}

void send_line(const char *format, ...)
{
    static char message[2496];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(message, sizeof message, format, ap);
    va_end(ap);
    if (n < 0 || (unsigned)n >= sizeof message ||
        (unsigned)n+1 > (take+sizeof fifo-put-1)%sizeof fifo) {
        lost = true;
        return;
    }
    message[n++] = '\n';
    for (int i=0; i<n; i++) {
        fifo[put] = message[i];
        put = (put+1)%sizeof fifo;
    }
}

void fault(const char *reason)
{
    send_line("{\"type\":\"event\",\"name\":\"error\",\"data\":{\"err\":\"%s\"}}", reason);
}

static void ack(const char *cmd, const char *err, const char *data)
{
    send_line("{\"type\":\"ack\",\"cmd\":\"%s\",\"ok\":%s,\"err\":\"%s\",\"data\":%s}",
              cmd, BOOL(!err), err ? err : "NONE", data ? data : "{}");
}

static void status(const char *cmd)
{
    char data[512];
    snprintf(data, sizeof data, "{\"fw_ver\":\"1.0.0\",\"hw_model\":\"AT32F405-DELAY-TESTER\","
             "\"sysclk\":216000000,\"state\":\"%s\",\"armed\":%s,\"wired_connected\":%s,"
             "\"protocol\":\"%s\",\"usb_speed\":\"%s\",\"endpoint_binterval\":%u,"
             "\"period_us\":%lu,\"bt_hw_verified\":%s,\"ble_connected\":%s,"
             "\"bt_checking\":%s,\"scanning\":%s,\"bt_error\":\"%s\"}",
             running ? "running" : bt.checking ? "checking" : "idle", BOOL(armed),
             BOOL(wired.connected), wired.connected ? (wired.xinput ? "XInput" : "HID") : "",
             wired.connected ? (wired.hs ? "HS" : "FS") : "", wired.connected ? wired.interval : 0,
             wired.connected ? (unsigned long)wired.period_us : 0ul, BOOL(bt.verified),
             BOOL(bt.connected), BOOL(bt.checking), BOOL(bt.scanning), bt.error);
    ack(cmd, NULL, data);
}

/* Flat NDJSON command objects. Reject duplicate fields, escapes, signed or
 * fractional integers, trailing content and ambiguous partial command names. */
static struct { char *key, *str; int value; } fields[12];
static int nf;
static char *space(char *p) { while (isspace((unsigned char)*p)) p++; return p; }

static char *quoted(char **cursor)
{
    char *p = space(*cursor);
    if (*p++ != '"') return NULL;
    char *s = p;
    while (*p != '"') {
        if ((unsigned char)*p < 32 || *p == '\\') return NULL;
        p++;
    }
    *p++ = 0;
    *cursor = space(p);
    return s;
}

static int lookup(const char *key)
{
    for (int i=0; i<nf; i++) if (!strcmp(key, fields[i].key)) return i;
    return -1;
}
static const char *str(const char *key)
{
    int i = lookup(key);
    return i < 0 || !fields[i].str ? "" : fields[i].str;
}
static int num(const char *key, int fallback)
{
    int i = lookup(key);
    return i < 0 ? fallback : fields[i].str ? -1 : fields[i].value;
}
static bool parse(char *p)
{
    p = space(p);
    if (*p++ != '{') return false;
    for (nf=0; nf<12;) {
        char *key = quoted(&p);
        if (!key || lookup(key)>=0 || *p++ != ':') return false;
        p = space(p);
        fields[nf].key = key;
        fields[nf].str = NULL;
        if (*p == '"') {
            fields[nf].str = quoted(&p);
            if (!fields[nf].str) return false;
        } else {
            if (!isdigit((unsigned char)*p) || (*p=='0' && isdigit((unsigned char)p[1]))) return false;
            int v = 0;
            while (isdigit((unsigned char)*p)) {
                if (v > 100000) return false;
                v = v*10 + *p++ - '0';
            }
            fields[nf].value = v;
            p = space(p);
        }
        nf++;
        if (*p == '}') return !*space(p+1);
        if (*p++ != ',') return false;
    }
    return false;
}

static const char *begin(void)
{
    const char *ch = str("channel"), *mode = str("test_mode");
    if (lookup("test_mode") < 0) mode = "both";
    int n = num("samples", 100), w = num("pulse_ms", 20);
    int a = num("min_gap_ms", 45), b = num("max_gap_ms", 95);
    bool ble = !strcmp(ch, "ble");
    if (ble && !bt.verified) return bt.error;
    if ((!ble && strcmp(ch, "wired")) || n<1 || n>MAX_SAMPLES || w<1 || w>250 ||
        a<1 || b<=a || b>1000 || (strcmp(mode,"latency") && strcmp(mode,"polling") &&
        strcmp(mode,"both"))) return "ERR_PARAMS";
    bool manual = !strcmp(str("trigger"),"manual");
    if ((manual && strcmp(mode,"polling")) ||
        (!manual && lookup("trigger") >= 0 && strcmp(str("trigger"),"auto"))) return "ERR_PARAMS";
    Settings cfg = {ble, strcmp(mode,"latency") != 0, strcmp(mode,"polling") != 0,
                    manual, n,w,a,b};
    return start_test(cfg);
}

static const char *connect_mac(const char *s)
{
    uint8_t addr[6];
    if (strlen(s) != 17) return "ERR_MAC";
    for (unsigned i=0; i<6; i++,s+=3) {
        if (!isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]) ||
            (i<5 && s[2]!=':')) return "ERR_MAC";
        unsigned b;
        if (sscanf(s,"%2x",&b)!=1) return "ERR_MAC";
        addr[5-i] = b;
    }
    return radio_command(CMD_BLE_CONNECT, addr, sizeof addr);
}

static void dispatch(void)
{
    if (!parse(line)) { ack("", "ERR_JSON", NULL); return; }
    const char *cmd = str("cmd"), *err = NULL;
    if (!strcmp(cmd,"GET_INFO") || !strcmp(cmd,"GET_STATUS")) {status(cmd); return;}
    if (!strcmp(cmd,"PING")) {ack(cmd, NULL, "{\"pong\":true}"); return;}
    if (!strcmp(cmd,"STOP_TEST")) stop_test();
    else if (!strcmp(cmd,"START_TEST")) err = begin();
    else if (!strcmp(cmd,"HOST_RESET")) host_reset();
    else if (!strcmp(cmd,"BT_CHECK")) {
        if (running || bt.checking) err = "ERR_BUSY";
        else check_begin();
    } else if (!strncmp(cmd,"BT_",3) && !bt.verified) err = bt.error;
    else if (!strcmp(cmd,"BT_DISCONNECT")) {
        if (running && wireless) stop_test();
        err = radio_command(CMD_BLE_DISCONNECT,NULL,0);
    } else if (!strcmp(cmd,"BT_SCAN") || !strcmp(cmd,"BT_CONNECT")) {
        if (running || bt.connected) err = "ERR_BUSY";
        else if (!strcmp(cmd,"BT_SCAN")) {
            uint32_t ms = num("duration_ms",5000);
            err = ms<500 || ms>60000 ? "ERR_PARAMS" :
                  radio_command(CMD_BLE_SCAN_START, &ms, sizeof ms);
        } else err = connect_mac(str("mac"));
    } else err = "ERR_COMMAND";
    ack(cmd, err, NULL);
}

void serial_task(void)
{
    if (pc_power() != online) {
        online = !online;
        if (online) usbd_connect(&fs.dev);
        else {
            stop_test();
            usbd_disconnect(&fs.dev);
            used = put = take = 0;
        }
    }
    if (!online || usbd_connect_state_get(&fs.dev) != USB_CONN_STATE_CONFIGURED) return;
    cdc_struct_type *cdc = fs.dev.class_handler->pdata;
    if (take != put && cdc->g_tx_completed) {
        unsigned n = 0, end = take;
        /* Always terminate the transfer with a short packet. */
        while (end != put && n < 63) {
            tx[n++] = fifo[end];
            end = (end+1)%sizeof fifo;
        }
        if (usb_vcp_send_data(&fs.dev, tx, n) == SUCCESS) take = end;
    }
    if (lost && put == take) {
        lost = false;
        fault("ERR_CDC_BACKLOG");
        stop_test();
    }
    uint8_t rx[64];
    unsigned n = usb_vcp_get_rxdata(&fs.dev, rx);
    for (unsigned i=0; i<n; i++) {
        if (rx[i] == '\n') {
            if (used >= sizeof line) ack("", "ERR_LINE", NULL);
            else if (used) { line[used] = 0; dispatch(); }
            used = 0;
        } else if (used < sizeof line) {
            if (rx[i] == 0) used = sizeof line;
            else line[used++] = rx[i];
        }
    }
}
