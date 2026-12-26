#include "tester.h"

int main(void)
{
    board_init();
    bus_init();
    serial_init();
    host_init();
    for (;;) {
        panel();
        host_task();
        radio_task();
        measure_task();
        serial_task();
    }
}
