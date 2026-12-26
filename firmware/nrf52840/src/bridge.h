#pragma once
#include <zephyr/kernel.h>
#include "link.h"

void bridge_emit(uint8_t op, const void *p, size_t n);
void bridge_stamp(RadioReport *r);
int hogp_init(uint8_t mac[6]);
void hogp_command(const Frame *cmd);
