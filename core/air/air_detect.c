// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The mode detector (air_detect.h, docs/spec/air-interface.md 6.4)
#include "config.h"
#if CONFIG_AIR_DETECT	// the whole file
#include "air_detect.h"

#include <string.h>

#include "../../hal/hal_radio.h"

// A pattern of 19 symbols or more names its mode by itself. NXDN's 10-symbol frame sync word appears in other modes'
// payload and in noise, so it takes two of them a whole number of frames apart
#define FRAME_SYMS	192		// NXDN's frame (nxdn.md)
#define FRAMES_MAX	4		// up to three FSWs missed between the two
#define SLACK_SYMS_8	4		// how far off the spacing may be, in eighths of a symbol

typedef struct {
	uint8_t mode;
	uint8_t nsyms;
	uint8_t syms[AIR_SYNC_SYMS_MAX / 4];
} pattern_t;

// ETSI TS 102 361-1 9.1.1 (repeater and direct mode; the dual slot direct mode's four don't fit AIR_SYNCS_MAX), p25.md,
// ysf.md 2, nxdn.md (the FSW, and the preamble's end with it). The index is the pattern's sync id
static const pattern_t patterns_4800[] = {
	{ AIR_DETECT_DMR, 24, { 0x75, 0x5F, 0xD7, 0xDF, 0x75, 0xF7 } },	// repeater voice, data
	{ AIR_DETECT_DMR, 24, { 0xDF, 0xF5, 0x7D, 0x75, 0xDF, 0x5D } },
	{ AIR_DETECT_DMR, 24, { 0x7F, 0x7D, 0x5D, 0xD5, 0x7D, 0xFD } },	// radio voice, data
	{ AIR_DETECT_DMR, 24, { 0xD5, 0xD7, 0xF7, 0x7F, 0xD7, 0x57 } },
	{ AIR_DETECT_P25, 24, { 0x55, 0x75, 0xF5, 0xFF, 0x77, 0xFF } },
	{ AIR_DETECT_YSF, 20, { 0xD4, 0x71, 0xC9, 0x63, 0x4D } },
	{ AIR_DETECT_NXDN96, 19, { 0xDD, 0x7F, 0x73, 0x7D, 0x64 } },
	{ AIR_DETECT_NXDN96, 10, { 0xCD, 0xF5, 0x90 } },
};
static const pattern_t patterns_2400[] = {
	{ AIR_DETECT_NXDN48, 19, { 0xDD, 0x7F, 0x73, 0x7D, 0x64 } },
	{ AIR_DETECT_NXDN48, 10, { 0xCD, 0xF5, 0x90 } },
};
#define COUNT(a)	(sizeof(a) / sizeof((a)[0]))
_Static_assert(COUNT(patterns_4800) <= AIR_SYNCS_MAX, "one profile holds every pattern of a rate");

static const struct {
	const pattern_t *pattern;
	uint8_t n;
	uint16_t sym_rate;
	uint16_t dev_outer_hz;		// of the modes at this rate, about the middle: a sync's fit gives the signal's own
} rates[AIR_DETECT_RATES] = {
	{ patterns_4800, COUNT(patterns_4800), 4800, 2100 },
	{ patterns_2400, COUNT(patterns_2400), 2400, 1050 },
};

static bool frames_apart(uint32_t us, uint16_t sym_rate)
{
	uint32_t syms_8 = (uint32_t)(((uint64_t)us * sym_rate * 8u + 500000u) / 1000000u);

	for (uint32_t k = 1; k <= FRAMES_MAX; k++) {
		uint32_t want = k * FRAME_SYMS * 8u;

		if (syms_8 + SLACK_SYMS_8 >= want && syms_8 <= want + SLACK_SYMS_8)
			return true;
	}
	return false;
}

static void on_chunk(const air_chunk_t *c, void *ctx)
{
	air_detect_rate_t *r = ctx;
	air_detect_t *d = r->owner;
	const air_sync_t *s;
	uint32_t t_us;
	uint8_t mode;

	if (c->flags & AIR_CHUNK_GAP)
		r->past_n = r->past_at = 0;
	if (c->sync_at < 0 || d->mode != AIR_DETECT_NONE)
		return;
	mode = c->sync_id >> 4;
	s = &r->profile.sync[c->sync_id & 0x0F];
	t_us = c->t_us + (uint32_t)c->sync_at * 1000000u / r->profile.sym_rate;
	if (s->nsyms < 19) {
		bool pair = false;

		for (uint8_t i = 0; i < r->past_n; i++)
			pair |= frames_apart(t_us - r->past_us[i], r->profile.sym_rate);
		r->past_us[r->past_at] = t_us;
		r->past_at = (uint8_t)((r->past_at + 1u) % AIR_DETECT_PAST);
		if (r->past_n < AIR_DETECT_PAST)
			r->past_n++;
		if (!pair)
			return;
	}
	d->mode = mode;
	d->t_us = t_us;
}

bool air_detect_open(air_detect_t *d, uint32_t modes, const hal_baseband_t *bb)
{
	memset(d, 0, sizeof *d);
	if (!(modes & AIR_DETECT_ALL))
		return false;
	for (uint8_t i = 0; i < AIR_DETECT_RATES; i++) {
		air_detect_rate_t *r = &d->rate[i];
		air_profile_t *p = &r->profile;

		r->owner = d;
		p->sym_rate = rates[i].sym_rate;
		p->levels = 4;
		p->shape = AIR_SHAPE_RRC;	// the short receive filter: it suits every mode's pulse well enough for a sync
		p->shape_param = 20;
		p->shaper = p->sym_rate == 2400;	// NXDN alone at this rate: its own filter, where the board has it
		p->dev_outer_hz = rates[i].dev_outer_hz;
		p->timing = AIR_TIMING_CONTINUOUS;
		p->bw = RADIO_BW_12K5;
		p->sync_any_syms = FRAME_SYMS;
		for (uint8_t k = 0; k < rates[i].n; k++) {
			const pattern_t *pt = &rates[i].pattern[k];
			air_sync_t *s = &p->sync[p->nsyncs];

			if (!(modes & AIR_DETECT_BIT(pt->mode)))
				continue;
			s->id = (uint8_t)(pt->mode << 4 | p->nsyncs);
			s->nsyms = pt->nsyms;
			memcpy(s->syms, pt->syms, sizeof s->syms);
			p->nsyncs++;
		}
		if (!p->nsyncs)
			continue;
		if (!air_softmodem_rx_fit(p, bb) ||
		    !air_softmodem_rx_open(&r->modem, p, bb->rx_rate_hz, bb->rx_counts_per_khz, bb->rx_slope_hz, on_chunk, r) ||
		    !air_softmodem_rx_path(&r->modem, bb))
			return false;
		r->on = true;
	}
	return true;
}

void air_detect_reset(air_detect_t *d)
{
	d->mode = AIR_DETECT_NONE;
	for (uint8_t i = 0; i < AIR_DETECT_RATES; i++) {
		d->rate[i].past_n = d->rate[i].past_at = 0;
		if (d->rate[i].on)
			air_softmodem_rx_reset(&d->rate[i].modem);
	}
}

air_detect_mode_t air_detect_rx(air_detect_t *d, const int16_t *samples, uint16_t n, uint32_t t_us)
{
	for (uint8_t i = 0; i < AIR_DETECT_RATES && d->mode == AIR_DETECT_NONE; i++) {
		if (d->rate[i].on)
			air_softmodem_rx(&d->rate[i].modem, samples, n, t_us);
	}
	return (air_detect_mode_t)d->mode;
}
#endif
