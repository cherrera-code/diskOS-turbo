#include <disc/dop.h>

#include <string.h>

#define DOP_LOCK_FRAMES 32U

void dop_det_reset(struct dop_det *d)
{
	memset(d, 0, sizeof(*d));
}

static bool extract_marker(int32_t l_raw, int32_t r_raw, uint8_t *marker, bool *shift24)
{
	uint32_t l = (uint32_t)l_raw, r = (uint32_t)r_raw;
	uint8_t lm0 = (uint8_t)(l >> 24), rm0 = (uint8_t)(r >> 24);

	if ((lm0 == 0x05 && rm0 == 0x05) || (lm0 == 0xFA && rm0 == 0xFA)) {
		*marker = lm0;
		*shift24 = false;
		return true;
	}
	if ((lm0 == 0x00 || lm0 == 0xFF) && (rm0 == 0x00 || rm0 == 0xFF)) {
		uint8_t lm1 = (uint8_t)(l >> 16), rm1 = (uint8_t)(r >> 16);
		if ((lm1 == 0x05 && rm1 == 0x05) || (lm1 == 0xFA && rm1 == 0xFA)) {
			*marker = lm1;
			*shift24 = true;
			return true;
		}
	}
	return false;
}

enum dop_state dop_det_feed_s32(struct dop_det *d, unsigned rate, const int32_t *interleaved, size_t frames)
{
	if (rate != 176400 && rate != 352800) {
		dop_det_reset(d);
		return DOP_PCM;
	}
	if (!interleaved || !frames)
		return d->state;

	enum dop_state target = (rate == 352800) ? DOP_DSD128 : DOP_DSD64;

	for (size_t i = 0; i < frames; i++) {
		uint8_t m = 0;
		bool s24 = false;

		if (!extract_marker(interleaved[2 * i], interleaved[2 * i + 1], &m, &s24)) {
			dop_det_reset(d);
			continue;
		}
		if (d->run == 0) {
			d->run = 1;
			d->last_marker = m;
			d->shift24 = s24;
			d->state = DOP_PCM;
		} else if (m != d->last_marker && s24 == d->shift24) {
			d->last_marker = m;
			if (d->run < 1024)
				d->run++;
			if (d->run >= DOP_LOCK_FRAMES)
				d->state = target;
		} else {
			d->run = 1;
			d->last_marker = m;
			d->shift24 = s24;
			d->state = DOP_PCM;
		}
	}
	return d->state;
}
