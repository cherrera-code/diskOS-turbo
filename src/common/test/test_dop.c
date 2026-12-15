#include "check.h"
#include <disc/dop.h>

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

static void gen_dop_s32(int32_t *buf, size_t frames, bool shift24, uint8_t start_marker)
{
	uint8_t m = start_marker;

	for (size_t i = 0; i < frames; i++) {
		uint32_t payload_l = (uint32_t)((i * 37) & 0xFFFF);
		uint32_t payload_r = (uint32_t)((i * 73 + 0x1234) & 0xFFFF);
		if (shift24) {
			uint32_t l24 = ((uint32_t)m << 16) | payload_l;
			uint32_t r24 = ((uint32_t)m << 16) | payload_r;
			buf[2 * i] = (int32_t)(l24 << 8) >> 8;
			buf[2 * i + 1] = (int32_t)(r24 << 8) >> 8;
		} else {
			buf[2 * i] = (int32_t)(((uint32_t)m << 24) | (payload_l << 8));
			buf[2 * i + 1] = (int32_t)(((uint32_t)m << 24) | (payload_r << 8));
		}
		m = (m == 0x05) ? 0xFA : 0x05;
	}
}

int main(void)
{
	int32_t buf[128 * 2];
	struct dop_det d;

	dop_det_reset(&d);
	CHECK(d.state == DOP_PCM);

	/* Left-aligned DoP64 at 176.4 kHz locks after >= 32 frames */
	gen_dop_s32(buf, 16, false, 0x05);
	CHECK(dop_det_feed_s32(&d, 176400, buf, 16) == DOP_PCM);
	gen_dop_s32(buf, 20, false, 0x05);
	CHECK(dop_det_feed_s32(&d, 176400, buf, 20) == DOP_DSD64);

	/* Non-DoP sample rates reset immediately to PCM */
	CHECK(dop_det_feed_s32(&d, 48000, buf, 20) == DOP_PCM);
	CHECK(dop_det_feed_s32(&d, 384000, buf, 20) == DOP_PCM);

	/* 24-in-32 right-aligned DoP128 at 352.8 kHz */
	dop_det_reset(&d);
	gen_dop_s32(buf, 64, true, 0xFA);
	CHECK(dop_det_feed_s32(&d, 352800, buf, 64) == DOP_DSD128);

	/* Switching back to PCM sine wave drops cleanly to DOP_PCM */
	for (size_t i = 0; i < 64; i++) {
		buf[2 * i] = (int32_t)(0.5 * 2147483647.0 * sin(2 * M_PI * 1000.0 * i / 352800.0));
		buf[2 * i + 1] = buf[2 * i];
	}
	CHECK(dop_det_feed_s32(&d, 352800, buf, 64) == DOP_PCM);

	/* Random PCM at 176.4 kHz never triggers DoP */
	srand(123);
	for (size_t i = 0; i < 128 * 2; i++)
		buf[i] = (int32_t)(((uint32_t)rand() << 16) ^ (uint32_t)rand());
	CHECK(dop_det_feed_s32(&d, 176400, buf, 128) == DOP_PCM);

	CHECK_DONE();
}
