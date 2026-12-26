#include "at32f402_405.h"
#include "usb_conf.h"
#include "tester.h"

#define CS GPIO_PINS_4
#define SCK GPIO_PINS_5
#define MISO GPIO_PINS_6
#define MOSI GPIO_PINS_7
#define IRQ GPIO_PINS_0
#define BITS (8u * sizeof(Frame))
static volatile bool edge;

static void input(gpio_type *port, uint16_t pin, gpio_pull_type pull, gpio_mode_type mode)
{
    gpio_init_type g;
    gpio_default_para_init(&g);
    g.gpio_mode = mode;
    g.gpio_pins = pin;
    g.gpio_pull = pull;
    g.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    g.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_init(port, &g);
}

void bus_init(void)
{
    crm_periph_clock_enable(CRM_SCFG_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_TMR1_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_DMA1_PERIPH_CLOCK, TRUE);
    dmamux_enable(DMA1, TRUE);
    gpio_pin_mux_config(GPIOA, GPIO_PINS_SOURCE5, GPIO_MUX_5);
    gpio_pin_mux_config(GPIOA, GPIO_PINS_SOURCE6, GPIO_MUX_5);
    gpio_pin_mux_config(GPIOA, GPIO_PINS_SOURCE7, GPIO_MUX_5);
    gpio_bits_reset(GPIOA, SCK | MOSI);
    input(GPIOA, SCK | MOSI, GPIO_PULL_NONE, GPIO_MODE_OUTPUT);
    input(GPIOA, MISO, GPIO_PULL_NONE, GPIO_MODE_MUX);
    input(GPIOB, IRQ, GPIO_PULL_NONE, GPIO_MODE_INPUT);
    scfg_exint_line_config(SCFG_PORT_SOURCE_GPIOB, SCFG_PINS_SOURCE0);
    exint_init_type e;
    exint_default_para_init(&e);
    e.line_enable = TRUE;
    e.line_mode = EXINT_LINE_INTERRUPT;
    e.line_select = EXINT_LINE_0;
    e.line_polarity = EXINT_TRIGGER_RISING_EDGE;
    exint_init(&e);
    nvic_irq_enable(EXINT0_IRQn, 3, 0);
}

void EXINT0_IRQHandler(void)
{
    exint_flag_clear(EXINT_LINE_0);
    edge = true;
}

bool irq_pending(void)
{
    bool signalled = edge;
    edge = false;
    return signalled || gpio_input_data_bit_read(GPIOB, IRQ);
}

static unsigned probe(gpio_type *port, uint16_t pin, gpio_pull_type pull)
{
    input(port, pin, pull, GPIO_MODE_INPUT);
    usb_delay_us(120);
    return gpio_input_data_bit_read(port, pin);
}

uint8_t probe_lines(void)
{
    NVIC_DisableIRQ(EXINT0_IRQn);
    uint8_t value = probe(GPIOA, MISO, GPIO_PULL_UP) << 3;
    value |= probe(GPIOA, MISO, GPIO_PULL_DOWN) << 2;
    value |= probe(GPIOB, IRQ, GPIO_PULL_UP) << 1;
    value |= probe(GPIOB, IRQ, GPIO_PULL_DOWN);
    input(GPIOA, MISO, GPIO_PULL_NONE, GPIO_MODE_MUX);
    input(GPIOB, IRQ, GPIO_PULL_NONE, GPIO_MODE_INPUT);
    edge = false;
    exint_flag_clear(EXINT_LINE_0);
    NVIC_ClearPendingIRQ(EXINT0_IRQn);
    NVIC_EnableIRQ(EXINT0_IRQn);
    return value;
}

/* SPI1 pin bus, Mode 0. SPI_MCLK_DIV cannot divide 216 MHz by 108 or 54.
 * TMR1/DMAMUX drives the edges independently of USB ISR latency. SCR writes
 * change only PA5/PA7. Reading IDT also works on the PA6 SPI1 alternate input. */
static void stream(dma_channel_type *ch, dmamux_channel_type *mux,
                   dmamux_requst_id_sel_type request, void *ram, bool read, bool increment)
{
    dma_init_type cfg;
    dma_reset(ch);
    dma_default_para_init(&cfg);
    cfg.buffer_size = BITS;
    cfg.peripheral_base_addr = (uint32_t)(read ? &GPIOA->idt : &GPIOA->scr);
    cfg.memory_base_addr = (uint32_t)ram;
    cfg.direction = read ? DMA_DIR_PERIPHERAL_TO_MEMORY : DMA_DIR_MEMORY_TO_PERIPHERAL;
    cfg.memory_inc_enable = increment;
    cfg.priority = DMA_PRIORITY_VERY_HIGH;
    cfg.peripheral_data_width = DMA_PERIPHERAL_DATA_WIDTH_WORD;
    cfg.memory_data_width = read ? DMA_MEMORY_DATA_WIDTH_BYTE : DMA_MEMORY_DATA_WIDTH_WORD;
    dma_init(ch, &cfg);
    dmamux_init(mux, request);
    dma_channel_enable(ch, TRUE);
}

static uint32_t mosi(const uint8_t *p, unsigned bit)
{
    return bit < BITS && (p[bit / 8] & (0x80 >> (bit % 8))) ?
           (uint32_t)MOSI : (uint32_t)MOSI << 16;
}

bool spi_frame(const Frame *tx, Frame *rx, bool check)
{
    static uint32_t rise = SCK, fall[BITS];
    static uint8_t samples[BITS];
    const uint8_t *p = (const uint8_t *)tx;
    for (unsigned k = 0; k < BITS; k++)
        fall[k] = ((uint32_t)SCK << 16) | mosi(p, k + 1);

    unsigned cycles = check ? 108 : 54;
    tmr_base_init(TMR1, cycles - 1, 0);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_1, 5);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_2, cycles / 2);
    tmr_counter_value_set(TMR1, cycles - 1);
    tmr_flag_clear(TMR1, TMR_OVF_FLAG | TMR_C1_FLAG | TMR_C2_FLAG);
    stream(DMA1_CHANNEL1, DMA1MUX_CHANNEL1, DMAMUX_DMAREQ_ID_TMR1_OVERFLOW, &rise, false, false);
    stream(DMA1_CHANNEL2, DMA1MUX_CHANNEL2, DMAMUX_DMAREQ_ID_TMR1_CH1, samples, true, true);
    stream(DMA1_CHANNEL3, DMA1MUX_CHANNEL3, DMAMUX_DMAREQ_ID_TMR1_CH2, fall, false, true);
    const uint32_t requests = TMR_OVERFLOW_DMA_REQUEST | TMR_C1_DMA_REQUEST | TMR_C2_DMA_REQUEST;
    tmr_dma_request_enable(TMR1, requests, TRUE);
    GPIOA->scr = ((uint32_t)CS << 16) | mosi(p, 0);
    usb_delay_us(3);
    uint64_t end = micros() + 1500;
    __DMB();
    tmr_counter_enable(TMR1, TRUE);
    while (dma_data_number_get(DMA1_CHANNEL3) && micros() < end) {}
    tmr_counter_enable(TMR1, FALSE);
    tmr_dma_request_enable(TMR1, requests, FALSE);
    bool done = !dma_data_number_get(DMA1_CHANNEL1) && !dma_data_number_get(DMA1_CHANNEL2)
                && !dma_data_number_get(DMA1_CHANNEL3);
    dma_channel_enable(DMA1_CHANNEL1, FALSE);
    dma_channel_enable(DMA1_CHANNEL2, FALSE);
    dma_channel_enable(DMA1_CHANNEL3, FALSE);
    gpio_bits_reset(GPIOA, SCK | MOSI);
    usb_delay_us(2);
    gpio_bits_set(GPIOA, CS);
    __DMB();
    memset(rx, 0, sizeof *rx);
    for (unsigned k = 0; k < BITS; k++)
        if (samples[k] & MISO) ((uint8_t *)rx)[k / 8] |= 0x80 >> (k % 8);
    return done;
}
