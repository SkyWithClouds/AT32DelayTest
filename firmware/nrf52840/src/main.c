#include "bridge.h"
#include <zephyr/drivers/counter.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/atomic.h>
#include <nrfx.h>

#define USER DT_PATH(zephyr_user)
static const struct gpio_dt_spec irq = GPIO_DT_SPEC_GET(USER, irq_gpios);
static const struct gpio_dt_spec keep = GPIO_DT_SPEC_GET(USER, keep_gpios);
static const struct gpio_dt_spec sync_pin = GPIO_DT_SPEC_GET(USER, sync_gpios);
static const struct device *const timer = DEVICE_DT_GET(DT_NODELABEL(timer3));
static const struct device *const spis = DEVICE_DT_GET(DT_NODELABEL(spi2));
static const struct spi_config config = {
    .operation = SPI_OP_MODE_SLAVE | SPI_WORD_SET(8) | SPI_TRANSFER_MSB,
    .frequency = 4000000
};
static struct gpio_callback sync_cb;
static struct k_spinlock guard;
static uint32_t trigger, epoch;
static atomic_t lost;
static Identity identity = {.version = {FW_MAJOR,0,0}};
K_MSGQ_DEFINE(events, sizeof(Frame), 32, 4);
K_MSGQ_DEFINE(commands, sizeof(Frame), 8, 4);
K_THREAD_STACK_DEFINE(bus_stack, 2048);
static struct k_thread bus_thread;

static void sync_edge(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    counter_get_value(timer, &trigger);
    epoch++;
}

void bridge_stamp(RadioReport *r)
{
    unsigned key = irq_lock();
    uint32_t now;
    counter_get_value(timer, &now);
    r->stamp = now;
    r->epoch = epoch;
    r->elapsed = now - trigger;
    irq_unlock(key);
}

void bridge_emit(uint8_t op, const void *p, size_t n)
{
    Frame f = packet(op, 0, p, n);
    if (k_msgq_put(&events, &f, K_NO_WAIT)) atomic_set(&lost, 1);
    k_spinlock_key_t key = k_spin_lock(&guard);
    gpio_pin_set_dt(&irq, 1);
    k_spin_unlock(&guard, key);
}

static void serve(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    Frame tx = packet(CMD_READ, 0, NULL, 0), rx;
    struct spi_buf out = {.buf=&tx, .len=sizeof tx}, in = {.buf=&rx, .len=sizeof rx};
    const struct spi_buf_set write = {.buffers=&out, .count=1}, read = {.buffers=&in, .count=1};
    unsigned verified = 0;
    for (;;) {
        int n = spi_transceive(spis, &config, &write, &read);
        if (n < 0) {
            k_sleep(K_MSEC(1));
            continue;
        }
        if (n != sizeof rx || !intact(&rx)) {
            tx = packet(EVT_FAULT, 0, NULL, 0);
        } else if (rx.op == CMD_WHOAMI && !rx.len) {
            k_spinlock_key_t key = k_spin_lock(&guard);
            tx = packet(CMD_WHOAMI, rx.seq, &identity, sizeof identity);
            if (identity.ready && verified < 3) verified++;
            k_spin_unlock(&guard, key);
        } else {
            if (rx.op != CMD_READ && (verified < 3 || k_msgq_put(&commands, &rx, K_NO_WAIT)))
                atomic_set(&lost, 1);
            if (atomic_set(&lost, 0)) tx = packet(EVT_FAULT, 0, NULL, 0);
            else if (k_msgq_get(&events, &tx, K_NO_WAIT))
                tx = packet(CMD_READ, 0, NULL, 0);
        }
        /* A newly queued event can arrive while EasyDMA holds an idle
         * frame. Keep IRQ asserted across that first empty read. */
        k_spinlock_key_t key = k_spin_lock(&guard);
        gpio_pin_set_dt(&irq, tx.op != CMD_READ || k_msgq_num_used_get(&events) || atomic_get(&lost));
        k_spin_unlock(&guard, key);
    }
}

int main(void)
{
    if (!gpio_is_ready_dt(&irq) || !gpio_is_ready_dt(&keep) ||
        gpio_pin_configure_dt(&irq, GPIO_OUTPUT_INACTIVE) ||
        gpio_pin_configure_dt(&keep, GPIO_DISCONNECTED)) return -ENODEV;
    if (!device_is_ready(spis) || !device_is_ready(timer) ||
        !gpio_is_ready_dt(&sync_pin) || counter_get_frequency(timer) != 1000000 ||
        counter_start(timer) || gpio_pin_configure_dt(&sync_pin, GPIO_INPUT)) return -EIO;
    gpio_init_callback(&sync_cb, sync_edge, BIT(sync_pin.pin));
    if (gpio_add_callback(sync_pin.port, &sync_cb) ||
        gpio_pin_interrupt_configure_dt(&sync_pin, GPIO_INT_EDGE_RISING)) return -EIO;
    identity.chip = NRF_FICR->INFO.PART;
    k_thread_create(&bus_thread, bus_stack, K_THREAD_STACK_SIZEOF(bus_stack),
                    serve, NULL, NULL, NULL, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    uint8_t mac[6];
    if (hogp_init(mac) == 0) {
        k_spinlock_key_t key = k_spin_lock(&guard);
        memcpy(identity.mac, mac, sizeof mac);
        identity.ready = 1;
        k_spin_unlock(&guard, key);
    }
    Frame cmd;
    while (!k_msgq_get(&commands, &cmd, K_FOREVER)) hogp_command(&cmd);
    return 0;
}
