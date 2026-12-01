#pragma once
#include <stdint.h>

struct cs_sb {
	const char *name;
	uint16_t map[128];
};

extern const struct cs_sb cs_sb_tabs[];
extern const int cs_sb_count;
