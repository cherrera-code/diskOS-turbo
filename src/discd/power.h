#pragma once
#include <stdbool.h>
#include <stddef.h>

struct kvbuf;

#define VBUS_OTG 7

void power_init(void);
void power_reload(void);
void power_charge_full(bool on);
bool power_tick(void);
bool power_on_charger(void);
void power_status(struct kvbuf *b, bool full);
int power_vbus(bool fresh);
void power_boost_off(void);
