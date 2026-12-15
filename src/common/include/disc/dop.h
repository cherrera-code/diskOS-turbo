#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum dop_state {
	DOP_PCM = 0,
	DOP_DSD64 = 1,
	DOP_DSD128 = 2,
};

struct dop_det {
	unsigned run;
	uint8_t last_marker;
	bool shift24;
	enum dop_state state;
};

void dop_det_reset(struct dop_det *d);
enum dop_state dop_det_feed_s32(struct dop_det *d, unsigned rate, const int32_t *interleaved, size_t frames);
