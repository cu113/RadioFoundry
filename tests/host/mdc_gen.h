// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
// Test MDC1200 bursts for the host tests (docs/spec/mdc1200-dos.md 2), generated from the public description: 1200
// baud MSK on 1200 and 1800 Hz, each bit sent as its exclusive or with the bit sent before. The bits are random apart
// from an alternating preamble: the detector reads only the spectrum and the crossings. No recorded audio
#ifndef MDC_GEN_H
#define MDC_GEN_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Burst lengths in bits (assumed: real preamble lengths are an open question in the spec)
#define MDC_GEN_PRE_BITS	24
#define MDC_GEN_SYNC_BITS	40
#define MDC_GEN_PKT_BITS	112

typedef struct {
	double amp;	// peak, of full scale 1.0
	double tilt_db;	// 1800 Hz relative to 1200 Hz (de-emphasis on a flat injected signal: about -3.5)
	double offset;	// tone frequency error, a fraction (0.01 = 1 %)
	int packets;	// 1 or 2 (more for a stuck transmitter)
} mdc_gen_t;

static inline unsigned mdc_gen_rnd(unsigned *seed)
{
	*seed = *seed * 1103515245u + 12345u;
	return (*seed >> 16) & 0x7FFFu;
}

// Adds a burst at 8 kHz to out[0..max) (adds, so noise or speech can be under it); returns its length in samples
static inline int mdc_gen_burst(float *out, int max, const mdc_gen_t *b, unsigned *seed)
{
	const double rate = 8000.0, pi = 3.14159265358979323846;
	int nbits = MDC_GEN_PRE_BITS + MDC_GEN_SYNC_BITS + MDC_GEN_PKT_BITS * b->packets;
	int n = (int)(nbits * rate / 1200.0 / (1.0 + b->offset) + 0.5);
	double hi_gain = pow(10.0, b->tilt_db / 20.0), phase = 0.0;
	int last_bit = -1, d = 0;
	for (int i = 0; i < n && i < max; i++) {
		int bit = (int)(i * 1200.0 * (1.0 + b->offset) / rate);
		if (bit != last_bit) {
			int data = bit < MDC_GEN_PRE_BITS ? (bit & 1) : (int)(mdc_gen_rnd(seed) & 1u);
			d ^= data;	// differential: the tone says whether the bit changed
			last_bit = bit;
		}
		phase += 2.0 * pi * (d ? 1200.0 : 1800.0) * (1.0 + b->offset) / rate;
		out[i] += (float)(b->amp * (d ? 1.0 : hi_gain) * sin(phase));
	}
	return n;
}

#endif
