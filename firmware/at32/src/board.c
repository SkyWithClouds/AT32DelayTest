#include "at32f402_405.h"
#include "usb_conf.h"
#include "tester.h"

volatile bool armed;
volatile uint64_t released;
static volatile bool emergency;
static unsigned ticks;

static void clocks(void)
{
    crm_reset();
    flash_psr_set(FLASH_WAIT_CYCLE_6);
    crm_periph_clock_enable(CRM_PWC_PERIPH_CLOCK, TRUE);
    pwc_ldo_output_voltage_set(PWC_LDO_OUTPUT_1V3);
    crm_clock_source_enable(CRM_CLOCK_SOURCE_HEXT, TRUE);
    while (crm_hext_stable_wait() == ERROR) {}
    crm_pll_config(CRM_PLL_SOURCE_HEXT, 72, 1, CRM_PLL_FP_4);
    crm_pllu_div_set(CRM_PLL_FU_18);
    crm_clock_source_enable(CRM_CLOCK_SOURCE_PLL, TRUE);
    while (!crm_flag_get(CRM_PLL_STABLE_FLAG)) {}
    crm_ahb_div_set(CRM_AHB_DIV_1);
    crm_apb1_div_set(CRM_APB1_DIV_2);
    crm_apb2_div_set(CRM_APB2_DIV_1);
    crm_auto_step_mode_enable(TRUE);
    crm_sysclk_switch(CRM_SCLK_PLL);
    while (crm_sysclk_switch_status_get() != CRM_SCLK_PLL) {}
    crm_auto_step_mode_enable(FALSE);
    system_core_clock_update();
    crm_pllu_output_set(TRUE);
    while (!crm_flag_get(CRM_PLLU_STABLE_FLAG)) {}
    crm_usb_clock_source_select(CRM_USB_CLOCK_SOURCE_PLLU);
    crm_usb_phy12_clock_select(CRM_USB_PHY12_CLOCK_HEXT_DIV_1);
    crm_periph_clock_enable(CRM_OTGHSPHY_PERIPH_CLOCK, TRUE);
}

/* Also called from SysTick every millisecond, including long idle periods. */
uint64_t micros(void)
{
    static uint32_t last;
    static uint64_t cycles;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    uint32_t now = DWT->CYCCNT;
    cycles += (uint32_t)(now - last);
    last = now;
    uint64_t result = cycles;
    __set_PRIMASK(mask);
    return result / 216u;
}

void usb_delay_us(uint32_t us)
{
    uint64_t end = micros() + us;
    while (micros() < end) {}
}
void usb_delay_ms(uint32_t ms) { usb_delay_us(ms * 1000u); }

static void configure(gpio_type *port, uint16_t pins, gpio_mode_type mode, gpio_output_type type)
{
    gpio_init_type g;
    gpio_default_para_init(&g);
    g.gpio_mode = mode;
    g.gpio_pins = pins;
    g.gpio_out_type = type;
    g.gpio_pull = GPIO_PULL_NONE;
    gpio_init(port, &g);
}

void board_init(void)
{
    nvic_priority_group_config(NVIC_PRIORITY_GROUP_4);
    clocks();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    gpio_bits_reset(GPIOA, GPIO_PINS_8);
    gpio_bits_set(GPIOA, GPIO_PINS_4);
    /* The library writes mode before output type. Preload OD while PB2
     * is still an input so there is no push-pull high against SW4. */
    configure(GPIOB, GPIO_PINS_2, GPIO_MODE_INPUT, GPIO_OUTPUT_OPEN_DRAIN);
    gpio_bits_set(GPIOB, GPIO_PINS_2 | GPIO_PINS_12);
    gpio_bits_reset(GPIOB, GPIO_PINS_1);
    gpio_bits_set(GPIOC, GPIO_PINS_13);
    configure(GPIOA, GPIO_PINS_0 | GPIO_PINS_9, GPIO_MODE_INPUT, GPIO_OUTPUT_PUSH_PULL);
    configure(GPIOA, GPIO_PINS_4 | GPIO_PINS_8, GPIO_MODE_OUTPUT, GPIO_OUTPUT_PUSH_PULL);
    GPIOB->cfgr_bit.iomc2 = GPIO_MODE_OUTPUT;
    configure(GPIOB, GPIO_PINS_1 | GPIO_PINS_12, GPIO_MODE_OUTPUT, GPIO_OUTPUT_PUSH_PULL);
    configure(GPIOC, GPIO_PINS_13, GPIO_MODE_OUTPUT, GPIO_OUTPUT_PUSH_PULL);
    crm_periph_clock_enable(CRM_TMR2_PERIPH_CLOCK, TRUE);
    tmr_base_init(TMR2, 1999, 2159); /* APB1 x2, 10 us per tick */
    tmr_one_cycle_mode_enable(TMR2, TRUE);
    tmr_flag_clear(TMR2, TMR_OVF_FLAG);
    tmr_interrupt_enable(TMR2, TMR_OVF_INT, TRUE);
    nvic_irq_enable(TMR2_GLOBAL_IRQn, 0, 0);
    SysTick_Config(216000);
    NVIC_SetPriority(SysTick_IRQn, 2);
}

bool pc_power(void) { return gpio_input_data_bit_read(GPIOA, GPIO_PINS_9); }

void release_key(void)
{
    if (armed) gpio_bits_reset(GPIOA, GPIO_PINS_14);
    tmr_counter_enable(TMR2, FALSE);
    tmr_flag_clear(TMR2, TMR_OVF_FLAG);
    gpio_bits_reset(GPIOB, GPIO_PINS_1);
}

void TMR2_GLOBAL_IRQHandler(void)
{
    if (tmr_flag_get(TMR2, TMR_OVF_FLAG)) {
        gpio_bits_reset(GPIOA, GPIO_PINS_14);
        released = micros();
        tmr_flag_clear(TMR2, TMR_OVF_FLAG);
    }
}

uint64_t release_time(void)
{
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    uint64_t value = released;
    __set_PRIMASK(saved);
    return value;
}

uint64_t pulse(uint16_t ms, bool sync)
{
    tmr_period_value_set(TMR2, 100u * ms - 1);
    tmr_counter_value_set(TMR2, 0);
    tmr_flag_clear(TMR2, TMR_OVF_FLAG);
    __disable_irq();
    released = 0;
    uint64_t t = micros();
    GPIOA->scr = GPIO_PINS_14;
    if (sync) GPIOB->scr = GPIO_PINS_1;
    tmr_counter_enable(TMR2, TRUE);
    __enable_irq();
    if (sync) {
        usb_delay_us(20);
        gpio_bits_reset(GPIOB, GPIO_PINS_1);
    }
    return t;
}

void SysTick_Handler(void)
{
    static unsigned low;
    micros();
    if (!armed && ++ticks == 2000) {
        gpio_bits_reset(GPIOA, GPIO_PINS_14);
        configure(GPIOA, GPIO_PINS_14, GPIO_MODE_OUTPUT, GPIO_OUTPUT_PUSH_PULL);
        armed = true;
    }
    if (gpio_input_data_bit_read(GPIOA, GPIO_PINS_0)) low = 0;
    else if (low < 20 && ++low == 20) {
        release_key();
        emergency = true;
    }
}

void panel(void)
{
    static unsigned last;
    if (emergency) {
        emergency = false;
        stop_test();
    }
    unsigned now = (unsigned)(micros() / 1000);
    if (now == last) return;
    last = now;
    bool blue = running ? (now / 60) % 2 : wired.connected || (now / 500) % 2;
    bool green = bt.connected || (bt.verified ? (now / 500) % 2 :
                            (bt.checked || bt.checking) && (now / 90) % 2);
    gpio_bits_write(GPIOB, GPIO_PINS_12, !blue);
    gpio_bits_write(GPIOC, GPIO_PINS_13, !green);
}
