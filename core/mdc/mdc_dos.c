// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
// MDC1200 data operated squelch, v1: a spectral trigger, no demodulator (mdc_dos.h, docs/spec/mdc1200-dos.md)
#include "mdc/mdc_dos.h"
#include <string.h>
#include <limits.h>

// Resonators y = g (x - x[-2]) + c y[-1] - r^2 y[-2], unit gain at the center: r = 1 - pi 400 / 8000 (400 Hz
// wide), c = 2 r cos(2 pi f / 8000), g = (1 - r^2) / 2, all Q14
#define RES_G		2371
#define RES_R2		11641
#define RES_SHIFT	14
static const int32_t res_c[3] = { 16235, 10570, 4321 };	// 1200, 1500, 1800 Hz
// Samples are taken down 3 bits first: a resonator output stays near 4,096 (a little over on a step), its products
// with Q14 coefficients far under 2^31. The band (their sum) has a gain up to about 1.7, so a block's 40 squares of it
// stay under 2^32
#define IN_SHIFT	3
// Crossing interval classes, in 1/256 sample at 8 kHz: short 1.9-2.5 samples (1600-2100 Hz, MSK's 1800), long 3.0-3.7
// (1080-1330 Hz, its 1200). The gap between them is a dead zone, so no single frequency lands in both
#define ZC_SHORT_MIN	486
#define ZC_SHORT_MAX	640
#define ZC_LONG_MIN	768
#define ZC_LONG_MAX	947

void mdc_dos_params_default(mdc_dos_params_t *p)
{
	p->trig_q8 = 461;	// R >= 1.8 (MSK: 2.3-2.5)
	p->release_q8 = 410;	// R under 1.6
	p->balance_q8 = 31;	// 12 %
	p->inclass_q8 = 154;	// 60 %
	p->hold_inclass_q8 = 128;	// 50 %
	p->trig_blocks = 3;	// 15 ms
	p->hang_ms = 40;
	p->cap_ms = 600;
	p->min_burst_ms = 60;
	p->lockout_count = 3;
	p->lockout_ms = 2000;
	p->min_energy = 40u * 32u * 32u;	// rms 32 x 8 = 256 of 32,768: about -42 dBFS
}

void mdc_dos_params_preset(mdc_dos_params_t *p, uint8_t preset)
{
	mdc_dos_params_default(p);
	if (preset == MDC_DOS_PRESET_FAST) {
		p->trig_blocks = 2;	// 10 ms
	} else if (preset == MDC_DOS_PRESET_STRICT) {
		p->trig_blocks = 4;	// 20 ms
		p->inclass_q8 = 166;	// 65 %
	}
}

static uint32_t ms_blocks(uint16_t ms)
{
	return (ms + MDC_DOS_BLOCK_MS - 1u) / MDC_DOS_BLOCK_MS;
}

void mdc_dos_set_params(mdc_dos_t *d, const mdc_dos_params_t *p)
{
	uint8_t old_blocks = d->p.trig_blocks;
	d->p = *p;
	if (d->p.trig_blocks < 1u) {
		d->p.trig_blocks = 1u;
	} else if (d->p.trig_blocks > MDC_DOS_WIN_MAX) {
		d->p.trig_blocks = MDC_DOS_WIN_MAX;
	}
	if (d->p.lockout_count > sizeof d->false_at / sizeof d->false_at[0]) {
		d->p.lockout_count = sizeof d->false_at / sizeof d->false_at[0];
	}
	if (d->p.trig_blocks != old_blocks) {
		// the run restarts at the new length: a write position past it would leave a stale block in the window
		d->win_n = 0;
		d->win_pos = 0;
	}
}

void mdc_dos_init(mdc_dos_t *d, const mdc_dos_params_t *p)
{
	memset(d, 0, sizeof(*d));
	mdc_dos_set_params(d, p);
	d->state = MDC_DOS_IDLE;
	d->zc_q8 = INT32_MIN;	// no crossing yet
}

typedef struct {
	uint32_t e, band;	// energy in total and in band
	uint8_t nshort, nlong, nall;	// zero crossing intervals ending in the block, by class
} block_t;

static void interval(block_t *b, int32_t iv)
{
	b->nall++;
	if (iv >= ZC_SHORT_MIN && iv <= ZC_SHORT_MAX) {
		b->nshort++;
	} else if (iv >= ZC_LONG_MIN && iv <= ZC_LONG_MAX) {
		b->nlong++;
	}
}

static block_t analyze(mdc_dos_t *d, const int16_t *x)
{
	block_t b = { 0, 0, 0, 0, 0 };
	int32_t x1 = d->x1, x2 = d->x2, prev = d->band1;
	// zc_q8 counts from this block's start; a crossing older than the longest interval of interest is forgotten,
	// which also keeps it in range through silence
	int32_t zc = d->zc_q8 < -(int32_t)(64 * 256) ? -(int32_t)(64 * 256) : d->zc_q8;
	for (unsigned i = 0; i < MDC_DOS_BLOCK; i++) {
		int32_t v = x[i] >> IN_SHIFT;
		b.e += (uint32_t)(v * v);
		int32_t in = RES_G * (v - x2);
		int32_t band = 0;
		for (unsigned k = 0; k < 3; k++) {
			int32_t y = (in + res_c[k] * d->y[k][0] - RES_R2 * d->y[k][1]) >> RES_SHIFT;
			d->y[k][1] = d->y[k][0];
			d->y[k][0] = y;
			band += y;
		}
		b.band += (uint32_t)(band * band);
		x2 = x1;
		x1 = v;
		// a sign change between the last sample and this one: where the line between them crosses zero
		if ((prev < 0) != (band < 0) && prev != band) {
			int32_t frac = (int32_t)(((int64_t)prev * 256) / (prev - band));	// 0..256 past sample i - 1
			int32_t at = ((int32_t)i - 1) * 256 + frac;
			if (d->zc_q8 != INT32_MIN) {
				interval(&b, at - zc);
			}
			zc = at;
			d->zc_q8 = 0;	// any value but INT32_MIN: there is a last crossing
		}
		prev = band;
	}
	d->x1 = x1;
	d->x2 = x2;
	d->band1 = prev;
	d->zc_q8 = d->zc_q8 == INT32_MIN ? INT32_MIN : zc - (int32_t)(MDC_DOS_BLOCK * 256);
	return b;
}

// a / b >= q / 256
static bool ratio_at_least(uint64_t a, uint64_t b, uint16_t q)
{
	return a * 256u >= b * q;
}

static bool run_triggers(const mdc_dos_t *d)
{
	uint64_t e = 0, band = 0;
	unsigned nshort = 0, nlong = 0, nall = 0;
	for (unsigned i = 0; i < d->p.trig_blocks; i++) {
		e += d->win_e[i];
		band += d->win_band[i];
		nshort += d->win_short[i];
		nlong += d->win_long[i];
		nall += d->win_all[i];
	}
	// MSK alternates 1200 and 1800 Hz: both interval classes, little else. One frequency lands in one class at most
	return nall != 0u && ratio_at_least(band, e, d->p.trig_q8) && ratio_at_least(nshort, nall, d->p.balance_q8) &&
	       ratio_at_least(nlong, nall, d->p.balance_q8) &&
	       ratio_at_least((uint64_t)nshort + nlong, nall, d->p.inclass_q8);
}

static void mute_ended(mdc_dos_t *d, uint32_t now, bool capped)
{
	d->st.last_mute_ms = (now - d->mute_at + 1u) * MDC_DOS_BLOCK_MS;
	d->win_n = 0;
	d->win_pos = 0;
	bool is_false = capped || (d->strong_until - d->mute_at + 1u) < ms_blocks(d->p.min_burst_ms);
	d->state = capped ? MDC_DOS_HOLDOFF : MDC_DOS_IDLE;
	if (!is_false || d->p.lockout_count == 0u) {
		if (is_false) {
			d->st.falses++;
		}
		return;
	}
	d->st.falses++;
	const unsigned ring = sizeof d->false_at / sizeof d->false_at[0];
	d->false_at[d->false_pos] = now;
	d->false_pos = (uint8_t)((d->false_pos + 1u) % ring);
	unsigned recent = 0;
	uint32_t span = ms_blocks(d->p.lockout_ms);
	for (unsigned i = 0; i < d->p.lockout_count; i++) {
		// the newest lockout_count entries, back from the one just written
		uint32_t at = d->false_at[(d->false_pos + ring - 1u - i) % ring];
		if (at != 0u && now - at <= span) {
			recent++;
		}
	}
	if (recent >= d->p.lockout_count) {
		d->state = MDC_DOS_LOCKOUT;
		d->st.lockouts++;
	}
}

static void step(mdc_dos_t *d, const block_t *b)
{
	uint32_t now = ++d->now_blocks;	// from 1, so a false_at of 0 means none
	d->st.blocks++;
	uint64_t r = b->e != 0u ? (uint64_t)b->band * 256u / b->e : 0u;
	d->last_r = r > 0xFFFFu ? 0xFFFFu : (uint16_t)r;
	bool strong = b->e >= d->p.min_energy && d->last_r >= d->p.release_q8;
	// Holding a mute needs the crossings to stay MSK-like too: noise after a burst passes the band as well
	bool holds = strong && ratio_at_least((uint64_t)b->nshort + b->nlong, b->nall, d->p.hold_inclass_q8);
	if (strong) {
		d->win_e[d->win_pos] = b->e;
		d->win_band[d->win_pos] = b->band;
		d->win_short[d->win_pos] = b->nshort;
		d->win_long[d->win_pos] = b->nlong;
		d->win_all[d->win_pos] = b->nall;
		d->win_pos = (uint8_t)((d->win_pos + 1u) % d->p.trig_blocks);
		if (d->win_n < d->p.trig_blocks) {
			d->win_n++;
		}
	} else {
		d->win_n = 0;
		d->win_pos = 0;
	}
	switch (d->state) {
	case MDC_DOS_IDLE:
		if (d->win_n >= d->p.trig_blocks && run_triggers(d)) {
			// A confirm step (sync word match) would go here: muted now, unmuted at its timeout without a match
			d->state = MDC_DOS_MUTED;
			d->mute_at = now;
			d->strong_until = now;
			d->st.triggers++;
		}
		return;
	case MDC_DOS_MUTED:
	case MDC_DOS_HANG:
		if (holds) {
			d->strong_until = now;
			d->state = MDC_DOS_MUTED;
		} else if (d->state == MDC_DOS_MUTED) {
			d->state = MDC_DOS_HANG;
		}
		if (now - d->mute_at + 1u >= ms_blocks(d->p.cap_ms)) {
			mute_ended(d, now, true);
		} else if (d->state == MDC_DOS_HANG && now - d->strong_until >= ms_blocks(d->p.hang_ms)) {
			mute_ended(d, now, false);
		}
		return;
	case MDC_DOS_HOLDOFF:
		if (!holds) {
			d->state = MDC_DOS_IDLE;
		}
		return;
	case MDC_DOS_LOCKOUT:
		return;
	}
}

bool mdc_dos_feed(mdc_dos_t *d, const int16_t *s, size_t n)
{
	while (n != 0u) {
		size_t k = MDC_DOS_BLOCK - d->fill;
		if (k > n) {
			k = n;
		}
		memcpy(&d->buf[d->fill], s, k * sizeof(int16_t));
		d->fill = (uint8_t)(d->fill + k);
		s += k;
		n -= k;
		if (d->fill == MDC_DOS_BLOCK) {
			d->fill = 0;
			block_t b = analyze(d, d->buf);
			step(d, &b);
		}
	}
	return mdc_dos_muted(d);
}

void mdc_dos_squelch_closed(mdc_dos_t *d)
{
	d->state = MDC_DOS_IDLE;
	d->win_n = 0;
	d->win_pos = 0;
	memset(d->false_at, 0, sizeof d->false_at);
}

bool mdc_dos_muted(const mdc_dos_t *d)
{
	return d->state == MDC_DOS_MUTED || d->state == MDC_DOS_HANG;
}

uint32_t mdc_dos_mute_sample(const mdc_dos_t *d)
{
	return d->mute_at * MDC_DOS_BLOCK;	// the end of the block that muted
}
