// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
// MDC1200 data operated squelch (docs/spec/mdc1200-dos.md): mutes the speaker during an MDC1200 burst (1200 baud
// MSK, tones 1200 and 1800 Hz) so the listener hears a short chirp, not the whole burst. v1 has no demodulator: no
// bit clock, no sync word. A band pass (three 400 Hz wide resonators at 1200, 1500 and 1800 Hz, summed) runs on the
// received FM audio, and each 5 ms block measures two things on it:
//   - R, the band's share of the block's energy: MSK puts nearly all of it there, speech mostly below
//   - the band signal's zero crossing intervals, interpolated: MSK's instantaneous frequency sits at 1200 Hz (half
//     period 3.33 samples) and at 1800 Hz (2.22 samples) in turn, so both "long" and "short" intervals appear. A
//     whistle or a sweep is one frequency at a time, which lands in one class or in the dead zone between them
// A run of blocks with R high, both classes present and most intervals in one class or the other mutes; the mute
// holds while R stays up, then for a short hang.
//
// Not a spectrum of bins: MSK's spectrum is one lobe centered at 1500 Hz, not two lines, and a 5 ms Goertzel sum at a
// tone adds that tone's stretches at different phases, which cancel (measured: under 0.6 of a pure tone's power in
// half the blocks of a burst).
//
// The state machine keeps a place for a later confirm step (a sync word match from an MDC demodulator) between the
// trigger and the hold: without one, a false trigger lasts as long as the audio looks like MDC plus the hang, never
// longer than the mute cap, and repeated short mutes disarm the detector until the squelch closes.
//
// Integer only, at 8 kHz (the HR_C7000's FM receive copy). No RTOS, no board: the host tests run it as is.
#ifndef RFOUNDRY_MDC_DOS_H
#define RFOUNDRY_MDC_DOS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MDC_DOS_RATE		8000u
#define MDC_DOS_BLOCK		40u	// samples: 5 ms
#define MDC_DOS_BLOCK_MS	5u
#define MDC_DOS_WIN_MAX		8u	// the longest trigger run, in blocks

// Every threshold is a starting value: tuned on generated bursts and on air (live over the debug link)
typedef struct {
	uint16_t trig_q8;	// band ratio R over the run that mutes, 1/256 (R is about 2.4 on MSK, the band's gain)
	uint16_t release_q8;	// R of a block under which the run restarts, or a held mute starts its hang
	uint16_t balance_q8;	// short and long intervals are each at least this share of all intervals over the run
	uint16_t inclass_q8;	// short and long together are at least this share
	uint16_t hold_inclass_q8;	// a block holds a mute with R over release_q8 and at least this share in class
	uint8_t trig_blocks;	// blocks in a row over trig_q8 that mute (the chirp's length), 1..MDC_DOS_WIN_MAX
	uint16_t hang_ms;	// the mute holds this long after R drops under release_q8
	uint16_t cap_ms;	// nothing mutes longer
	uint16_t min_burst_ms;	// a mute shorter than this (trigger to unmute, without the hang) counts as false
	uint8_t lockout_count;	// that many false mutes ...
	uint16_t lockout_ms;	// ... within this time disarm the detector until the squelch closes
	uint32_t min_energy;	// a block's energy (sum of (x / 8)^2) under this never counts: too quiet to judge
} mdc_dos_params_t;

typedef enum {
	MDC_DOS_IDLE,		// listening, speaker plays
	MDC_DOS_MUTED,		// a burst is playing, speaker silent
	MDC_DOS_HANG,		// the burst seems over, silent for the hang
	MDC_DOS_HOLDOFF,	// the cap ran out: plays, and won't mute again until the band goes quiet
	MDC_DOS_LOCKOUT,	// too many false mutes: plays until the squelch closes
} mdc_dos_state_t;

typedef struct {
	uint32_t blocks;
	uint32_t triggers;	// mutes started
	uint32_t falses;	// mutes shorter than min_burst_ms, and cap run outs
	uint32_t lockouts;
	uint32_t last_mute_ms;	// how long the last mute lasted, hang included
} mdc_dos_stats_t;

typedef struct {
	mdc_dos_params_t p;
	mdc_dos_state_t state;
	int16_t buf[MDC_DOS_BLOCK];
	uint8_t fill;
	int32_t x1, x2;		// resonator input history
	int32_t y[3][2];	// resonator outputs, 1200, 1500, 1800 Hz, one and two samples back
	int32_t band1;		// the band signal one sample back
	int32_t zc_q8;		// the last zero crossing, in 1/256 sample, from the start of the next block (negative)
	// the last trig_blocks blocks: energy in total and in band (sum of (x / 8)^2), crossing interval counts
	uint32_t win_e[MDC_DOS_WIN_MAX], win_band[MDC_DOS_WIN_MAX];
	uint8_t win_short[MDC_DOS_WIN_MAX], win_long[MDC_DOS_WIN_MAX], win_all[MDC_DOS_WIN_MAX];
	uint8_t win_pos;
	uint8_t win_n;
	uint32_t now_blocks;	// blocks fed
	uint32_t mute_at;	// block the mute started
	uint32_t strong_until;	// last block over release_q8
	uint32_t false_at[8];	// blocks of the recent false mutes (ring)
	uint8_t false_pos;
	uint16_t last_r;	// the last block's R, for the debug link
	mdc_dos_stats_t st;
} mdc_dos_t;

void mdc_dos_params_default(mdc_dos_params_t *p);
// The presets a user picks from (docs/spec/mdc1200-dos.md 5): the defaults, then the trigger changed
#define MDC_DOS_PRESET_NORMAL	0u	// the defaults: a 15 ms run mutes
#define MDC_DOS_PRESET_FAST	1u	// a 10 ms run: a shorter chirp, more false mutes
#define MDC_DOS_PRESET_STRICT	2u	// a 20 ms run, and 65 % of the intervals in class: fewer false mutes
void mdc_dos_params_preset(mdc_dos_params_t *p, uint8_t preset);
void mdc_dos_init(mdc_dos_t *d, const mdc_dos_params_t *p);
// New parameters, keeping the state (live tuning). Out of range values are clamped
void mdc_dos_set_params(mdc_dos_t *d, const mdc_dos_params_t *p);
// Received FM audio, any number of samples. Returns true while the speaker should be silent
bool mdc_dos_feed(mdc_dos_t *d, const int16_t *s, size_t n);
// The squelch closed: back to idle, the lockout cleared. Muting is the board's to ignore while the squelch is closed
void mdc_dos_squelch_closed(mdc_dos_t *d);
bool mdc_dos_muted(const mdc_dos_t *d);
// The sample index (counted from init) at which the current or last mute started, for the chirp measurement
uint32_t mdc_dos_mute_sample(const mdc_dos_t *d);

#endif
