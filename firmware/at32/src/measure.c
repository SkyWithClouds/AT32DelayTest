#include "tester.h"
#include <math.h>
#include <stdlib.h>

bool running, wireless;
static Settings cfg;
static enum {GAP, ACTIVE} phase;
static uint32_t random_state, pressed[MAX_SAMPLES], lifted[MAX_SAMPLES];
static uint64_t next, down, up, detected, restored;
static unsigned count, good, timeouts;
static uint8_t target;
static char hex[2*USB_REPORT_CAP+1];
static char xinput_json[156];

/* One unnumbered full-size USB report and additional small HID report IDs.
 * Keep BLE inputs separated by GATT characteristic, including between tests. */
typedef struct { uint8_t id; uint16_t len; uint8_t *p; } Base;
static Base base[2][8];
static uint8_t primary[USB_REPORT_CAP], small[2][8][REPORT_CAP];

void forget_input(bool ble) { memset(base[ble], 0, sizeof base[ble]); }

static Base *find_base(bool ble, uint8_t id, unsigned n)
{
    for (unsigned i=0; i<8; i++) {
        Base *b = &base[ble][i];
        if (b->p && b->id != id) continue;
        if (n > REPORT_CAP && (ble || i)) return NULL;
        b->id = id;
        b->p = (!ble && !i) ? primary : small[ble][i];
        return b;
    }
    return NULL;
}

static uint32_t gap(void)
{
    uint32_t x = random_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    random_state = x;
    return cfg.gap_min * 1000u + x % ((cfg.gap_max - cfg.gap_min)*1000u + 1);
}

/* Dense microsecond bins plus sparse high words. Do not discard long runs
 * of the same interval (a 16-bit counter alone overflows in ~8 s at HS). */
static struct {
    uint16_t bins[20001];
    struct {uint16_t dt, carry;} high[256];
    unsigned used, n, min, max;
    uint32_t prev;
    uint64_t sum;
    bool seen;
} poll;

static void interval(uint32_t stamp)
{
    unsigned dt = stamp - poll.prev;
    bool seen = poll.seen;
    poll.seen = true;
    poll.prev = stamp;
    if (!seen || !dt || dt > 20000) return;
    if (!poll.n || dt < poll.min) poll.min = dt;
    if (dt > poll.max) poll.max = dt;
    poll.n++;
    poll.sum += dt;
    if (!++poll.bins[dt]) {
        unsigned i = 0;
        while (i < poll.used && poll.high[i].dt != dt) i++;
        if (i == 256) {
            fault("ERR_INTERVAL_CAPACITY");
            stop_test();
            return;
        }
        if (i == poll.used) {
            poll.used++;
            poll.high[i].dt = dt;
        }
        poll.high[i].carry++;
    }
}

static unsigned nth_interval(unsigned k)
{
    for (unsigned dt = poll.min; dt <= poll.max; dt++) {
        unsigned n = poll.bins[dt];
        for (unsigned i = 0; i < poll.used; i++)
            if (poll.high[i].dt == dt) n += (uint32_t)poll.high[i].carry << 16;
        if (k < n) return dt;
        k -= n;
    }
    return 0;
}

static void hex_report(const uint8_t *p, unsigned n)
{
    static const char digits[] = "0123456789ABCDEF";
    for (unsigned i=0; i<n; i++) {
        hex[2*i] = digits[p[i] >> 4];
        hex[2*i+1] = digits[p[i] & 15];
    }
    hex[n*2] = 0;
    if (!wireless && wired.xinput && n == 20) {
        /* 00 14, wButtons, two triggers, four signed axes, six reserved bytes */
        int16_t axes[4];
        memcpy(axes, p+6, sizeof axes);
        snprintf(xinput_json, sizeof xinput_json,
                 ",\"xinput\":{\"buttons\":%u,\"lt\":%u,\"rt\":%u,\"lx\":%d,"
                 "\"ly\":%d,\"rx\":%d,\"ry\":%d}", p[2] | (p[3]<<8),
                 p[4], p[5], axes[0], axes[1], axes[2], axes[3]);
    }
}

void input_report(bool ble, uint8_t id, const uint8_t *p, unsigned n, uint64_t t, uint32_t stamp)
{
    if (!n || n > USB_REPORT_CAP) return;
    bool measuring = running && ble == wireless;
    if (measuring && cfg.polling) interval(stamp);
    Base *b = find_base(ble, id, n);
    if (!b) return;
    if (!measuring || phase == GAP || !cfg.latency) {
        if (measuring && phase == ACTIVE && !cfg.latency && !hex[0]) hex_report(p, n);
        memcpy(b->p, p, n);
        b->len = n;
        return;
    }
    if (!b->len || t < down) return;
    bool same = b->len == n && !memcmp(b->p, p, n);
    if (!detected && !same && t-down <= 250000) {
        detected = t;
        target = id;
        hex_report(p, n);
    }
    /* TMR2 has priority over USB. Its timestamp remains constant until
     * the next press, even if a report was queued during SPI activity. */
    if (!up) up = release_time();
    if (detected && !restored && target == id && same && up && t >= up &&
        t >= detected && t-up <= 250000) restored = t;
}

void radio_report(const RadioReport *r)
{
    if (!r->size || r->size > REPORT_CAP) return;
    uint64_t t = micros();
    if (running && wireless && phase == ACTIVE && !cfg.manual) {
        if (r->epoch != bt.epoch) return;
        t = down + r->elapsed;
    }
    input_report(true, r->id, r->bytes, r->size, t, r->stamp);
}

static int compare(const void *x, const void *y)
{
    uint32_t a = *(const uint32_t *)x, b = *(const uint32_t *)y;
    return (a>b)-(a<b);
}

/* Decimal JSON without a floating-point printf dependency. */
static void decimal(char *out, double x)
{
    unsigned long v = (unsigned long)(x * 100 + 0.5);
    sprintf(out, "%lu.%02lu", v/100, v%100);
}

static void statistics(char *out, uint32_t *values)
{
    if (!good) {
        strcpy(out, "{\"min_us\":null,\"avg_us\":null,\"median_us\":null,\"p95_us\":null,"
                    "\"p99_us\":null,\"max_us\":null,\"stddev_us\":null}");
        return;
    }
    double mean = 0, s = 0;
    for (unsigned i = 0; i < good; i++) {
        double delta = values[i] - mean;
        mean += delta / (i+1);
        s += delta * (values[i] - mean);
    }
    qsort(values, good, sizeof *values, compare);
    char avg[20], med[20], sd[20];
    decimal(avg, mean);
    decimal(med, (values[(good-1)/2] + values[good/2]) / 2.0);
    decimal(sd, sqrt(s / good));
    sprintf(out, "{\"min_us\":%lu,\"avg_us\":%s,\"median_us\":%s,\"p95_us\":%lu,"
            "\"p99_us\":%lu,\"max_us\":%lu,\"stddev_us\":%s}",
            (unsigned long)values[0], avg, med, (unsigned long)values[(good*95-1)/100],
            (unsigned long)values[(good*99-1)/100], (unsigned long)values[good-1], sd);
}

static const char *channel(void) { return wireless ? "ble" : "wired"; }

void stop_test(void)
{
    release_key();
    if (!running) return;
    running = false;
    char press[220], release[220], hz[20]="null", median[20]="null";
    char low[16]="null", high[16]="null", mean[20]="null";
    statistics(press, pressed);
    statistics(release, lifted);
    if (poll.n) {
        decimal(hz, 1e6 * poll.n / poll.sum);
        decimal(mean, (double)poll.sum / poll.n);
        decimal(median, (nth_interval((poll.n-1)/2) + nth_interval(poll.n/2)) / 2.0);
        sprintf(low, "%u", poll.min);
        sprintf(high, "%u", poll.max);
    }
    send_line("{\"type\":\"summary\",\"channel\":\"%s\",\"count\":%u,\"valid\":%u,"
              "\"timeouts\":%u,\"press\":%s,\"release\":%s,\"polling\":{"
              "\"measured_hz\":%s,\"intervals\":%u,\"min_interval_us\":%s,"
              "\"median_interval_us\":%s,\"avg_interval_us\":%s,\"max_interval_us\":%s,"
              "\"endpoint_binterval\":%u,\"usb_speed\":\"%s\",\"period_us\":%lu}}",
              channel(), count, cfg.latency ? good : count, timeouts, press, release,
              hz, poll.n, low, median, mean, high, wireless ? 0 : wired.interval,
              wireless ? "BLE" : wired.hs ? "HS" : "FS", wireless ? 0ul : (unsigned long)wired.period_us);
}

const char *start_test(Settings opts)
{
    if (opts.wireless && !bt.verified) return bt.error;
    if (running || bt.checking) return "ERR_BUSY";
    if (!armed) return "ERR_SWD_WINDOW";
    if (!(opts.wireless ? bt.connected : wired.connected)) return "ERR_DISCONNECTED";
    if (opts.latency && !base[opts.wireless][0].len) return "ERR_NO_BASELINE";
    cfg = opts;
    wireless = cfg.wireless;
    count = good = timeouts = 0;
    memset(&poll, 0, sizeof poll);
    random_state ^= (uint32_t)micros();
    if (!random_state) random_state = 0x9e3779b9u;
    phase = GAP;
    next = micros() + gap();
    running = true;
    return NULL;
}

void measure_task(void)
{
    if (!running) return;
    uint64_t now = micros();
    if (phase == GAP) {
        if (now < next) return;
        up = detected = restored = 0;
        hex[0] = xinput_json[0] = 0;
        phase = ACTIVE;
        if (cfg.manual) {
            down = now;
            up = down + 1000u * cfg.width;
        } else {
            if (wireless) ++bt.epoch;
            down = pulse(cfg.width, wireless);
        }
        return;
    }
    if (!up) up = release_time();
    if (!up && now - down > 250000) {
        release_key();
        fault("ERR_TRIGGER_TIMER");
        stop_test();
        return;
    }
    if (!up || now < up) return;
    bool valid = detected && restored;
    if (cfg.latency && !valid) {
        uint64_t deadline = (detected ? up : down) + 250000;
        if (now < deadline) return;
        timeouts++;
    }
    char a[16]="null", b[16]="null", live[20]="null";
    if (detected) sprintf(a, "%lu", (unsigned long)(detected - down));
    if (valid) {
        pressed[good] = detected - down;
        lifted[good++] = restored - up;
        sprintf(b, "%lu", (unsigned long)(restored - up));
    }
    if (poll.n) decimal(live, 1e6 * poll.n / poll.sum);
    send_line("{\"type\":\"sample\",\"seq\":%u,\"channel\":\"%s\",\"press_us\":%s,"
              "\"release_us\":%s,\"valid\":%s,\"timeout\":%s,\"report_hex\":\"%s\","
              "\"measured_hz\":%s%s}", ++count, channel(), a, b, BOOL(valid || !cfg.latency),
              BOOL(!valid && cfg.latency), hex, live, xinput_json);
    if (count == cfg.samples) stop_test();
    else {
        phase = GAP;
        next = micros() + gap();
    }
}
