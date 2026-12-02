#pragma once
#include <stdbool.h>

struct kvbuf;

void usbhost_init(long long now);
bool usbhost_tick(long long now);
void usbhost_status(struct kvbuf *b);
int usbhost_vol(int pct);
void usbhost_reload(void);

int vol_att_cdb(int pct);
