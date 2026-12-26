/* CI host-side tests. Only the physical clock, GPIO and CDC are replaced. */
#include "tester.h"
#include "input_pipe.h"
#include <assert.h>
#include <stdarg.h>

volatile bool armed = true;
volatile uint64_t released;
Port wired = {.connected = true, .hs=true, .period_us=125, .interval=1};
Radio bt = {.error="ERR_BT_CHECK_REQUIRED"};
static uint64_t now = 4294800000ULL;
static unsigned edges;
static char last[2500];

uint64_t micros(void) { return now; }
uint64_t pulse(uint16_t width, bool sync)
{
    assert(width==20 && sync==wireless);
    edges++;
    released = 0;
    return now;
}
void release_key(void) { released=now; }
uint64_t release_time(void) { return released; }
void fault(const char *msg) { puts(msg); assert(false); }
void send_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap,fmt);
    vsnprintf(last,sizeof last,fmt,ap);
    va_end(ap);
    puts(last);
}

static void protocols(void)
{
    const uint8_t hid[] = {9,2,34,0,1,1,0,128,50, 9,4,0,0,1,3,1,1,0,
        9,33,17,1,0,1,34,63,0, 7,5,0x81,3,64,0,1};
    uint8_t xbox[] = {9,2,32,0,1,1,0,128,50, 9,4,2,0,2,0xff,0x5d,1,0,
        7,5,0x02,3,32,0,4, 7,5,0x81,3,32,0,4};
    InputPipe p;
    Port port = {.hs=true};
    assert(parse_config(&p,&port,hid,sizeof hid) && !port.xinput && port.period_us==125);
    assert(p.desc_size==63 && p.frames==1 && p.ep==0x81);
    assert(parse_config(&p,&port,xbox,sizeof xbox) && port.period_us==1000);
    port.hs=false;
    assert(parse_config(&p,&port,xbox,sizeof xbox) && port.xinput && port.period_us==4000);
    assert(p.itf==2 && p.out==2 && p.size==32 && p.frames==4);
    assert(!parse_config(&p,&port,xbox,sizeof xbox-1));
    xbox[9]=0;
    assert(!parse_config(&p,&port,xbox,sizeof xbox));
    uint8_t input[20] = {0,20,1};
    assert(xinput_report(input,20) && !xinput_report(input,19));
    input[0]=1;
    assert(!xinput_report(input,20));
    assert(numbered((uint8_t[]){5,1,0x85,2},4));
    assert(!numbered((uint8_t[]){5,0x85,9,1},4));
    assert(crc16_ccitt("123456789",9)==0x29b1);
    Frame f = packet(CMD_WHOAMI,42,NULL,0);
    assert(intact(&f));
    f.payload[22]^=1;
    assert(!intact(&f));
}

static void report(uint8_t value)
{
    input_report(false,1,&value,1,now,(uint32_t)now);
}

static void gap(void)
{
    unsigned before = edges;
    for (unsigned i=0; i<95000; i++) {
        now++;
        measure_task();
        if (edges > before) { assert(i>=44999); return; }
    }
    assert(false);
}

int main(void)
{
    protocols();
    Settings s = {.latency=true,.polling=true,.samples=3,.width=20,.gap_min=45,.gap_max=95};
    assert(!strcmp(start_test(s),"ERR_NO_BASELINE"));
    report(0);
    assert(!start_test(s));
    for (unsigned i=0; i<2; i++) {
        gap();
        uint64_t t0=now;
        now+=1000+i*500;
        report(1);
        now+=125;
        report(1);
        now=t0+20000;
        release_key();
        now+=2000;
        report(0);
        measure_task();
        assert(strstr(last,"\"release_us\":2000"));
    }
    gap();
    now+=20000;
    release_key();
    now+=230001;
    measure_task();
    assert(!running && strstr(last,"\"timeouts\":1") && strstr(last,"\"valid\":2"));
    assert(strstr(last,"\"median_us\":1250.00") && strstr(last,"\"stddev_us\":250.00"));
    assert(strstr(last,"\"p95_us\":1500") && strstr(last,"\"p99_us\":1500"));

    s.latency=false; s.manual=true;
    assert(!start_test(s));
    for (unsigned i=0; i<70001; i++) { now+=125; report(1); }
    now+=21000;
    report(0);
    stop_test();
    assert(edges==3 && strstr(last,"\"measured_hz\":8000.00"));
    assert(strstr(last,"\"intervals\":70000") && strstr(last,"\"median_interval_us\":125.00"));

    s.wireless=true; s.latency=true; s.manual=false; s.samples=1;
    assert(!strcmp(start_test(s),bt.error));
    bt.verified=bt.connected=true;
    RadioReport r = {.size=1, .id=1};
    radio_report(&r);
    assert(!start_test(s));
    gap();
    const uint64_t origin=now;
    now+=9000;
    r.bytes[0]=1; r.elapsed=5300; r.stamp=5300;
    radio_report(&r); /* old epoch must be ignored */
    r.epoch=bt.epoch; r.elapsed=6700; r.stamp=6700;
    radio_report(&r);
    now=origin+20000;
    release_key();
    now+=12000;
    r.elapsed=27350; r.stamp=27350; r.bytes[0]=0;
    radio_report(&r);
    measure_task();
    assert(!running && strstr(last,"\"min_us\":6700") && strstr(last,"\"min_us\":7350"));
    assert(strstr(last,"\"measured_hz\":null"));
    return 0;
}
