// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
/*
 * Host tests for the MDC1200 data operated squelch (core/mdc/mdc_dos.c, docs/spec/mdc1200-dos.md)
 *
 *   make -C tests/host
 *
 * The bursts come from mdc_gen.h (generated, no recorded audio).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "mdc/mdc_dos.h"
#include "mdc_gen.h"

static int failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define RATE		8000.0
#define MAXS		(8000 * 12)
#define PI		3.14159265358979323846

static float sig[MAXS];
static int16_t pcm[MAXS];
static unsigned rng = 12345u;

static unsigned rnd(void)
{
	rng = rng * 1103515245u + 12345u;
	return (rng >> 16) & 0x7FFFu;
}

static double gauss(void)
{
	double u = (rnd() + 1.0) / 32769.0, v = (rnd() + 1.0) / 32769.0;
	return sqrt(-2.0 * log(u)) * cos(2.0 * PI * v);
}

typedef mdc_gen_t burst_t;

static int add_burst(int at, const burst_t *b)
{
	return mdc_gen_burst(&sig[at], MAXS - at, b, &rng);
}

static void add_noise(int from, int n, double rms)
{
	for (int i = from; i < from + n && i < MAXS; i++) {
		sig[i] += (float)(rms * gauss());
	}
}

static void add_tone(int from, int n, double f0, double f1, double amp)
{
	double ph = 0.0;
	for (int i = 0; i < n && from + i < MAXS; i++) {
		double f = f0 + (f1 - f0) * i / n;
		ph += 2.0 * PI * f / RATE;
		sig[from + i] += (float)(amp * sin(ph));
	}
}

static void to_pcm(int n)
{
	for (int i = 0; i < n; i++) {
		double v = sig[i] * 32767.0;
		pcm[i] = (int16_t)(v > 32767.0 ? 32767 : v < -32768.0 ? -32768 : v);
	}
}

static void clear(void)
{
	memset(sig, 0, sizeof sig);
}

typedef struct {
	int first_mute, last_mute;	// samples, -1 none
	int gaps;			// unmuted stretches between the first and last mute
	uint32_t triggers;
	uint32_t falses;
} run_t;

// Feeds n samples in 256-sample halves, as the HR_C7000 hands them over, and records when the speaker was silent
static run_t run(mdc_dos_t *d, int n)
{
	run_t r = { -1, -1, 0, 0, 0 };
	bool was = false;
	for (int i = 0; i < n; i += 40) {
		int k = n - i < 40 ? n - i : 40;
		bool m = mdc_dos_feed(d, &pcm[i], (size_t)k);
		if (m) {
			if (r.first_mute < 0) {
				r.first_mute = i + k;
			} else if (!was) {
				r.gaps++;
			}
			r.last_mute = i + k;
		}
		was = m;
	}
	r.triggers = d->st.triggers;
	r.falses = d->st.falses;
	return r;
}

static uint8_t preset;	// MDC_DOS_PRESET_*: every case runs with each
static const char *const preset_names[] = { "normal", "fast", "strict" };

static void init(mdc_dos_t *d)
{
	mdc_dos_params_t p;
	mdc_dos_params_preset(&p, preset);
	mdc_dos_init(d, &p);
}

// The trigger run of the preset, in samples
static int trig_samples(void)
{
	mdc_dos_params_t p;
	mdc_dos_params_preset(&p, preset);
	return p.trig_blocks * 40;
}

static int16_t *voice;
static int voice_n;

static void load_voice(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL) {
		printf("FAIL: can't open %s\n", path);
		failures++;
		return;
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	voice = realloc(voice, (size_t)sz);
	voice_n = (int)(fread(voice, 2, (size_t)sz / 2, f));
	fclose(f);
}

// A burst after a quiet stretch: muted from 15-20 ms after its start (5 ms blocks) to its end plus the hang, no gap
static void test_single(void)
{
	static const double amps[] = { 0.7, 0.3, 0.1, 0.03 };
	static const double tilts[] = { 0.0, -3.5, 3.5 };
	static const double offs[] = { 0.0, 0.02, -0.02 };
	static const double noises[] = { 0.05, 0.2 };	// rms of the peak: 23 dB and 11 dB under the burst
	int worst_chirp = 0, cases = 0;
	for (unsigned z = 0; z < sizeof noises / sizeof noises[0]; z++)
	for (unsigned a = 0; a < sizeof amps / sizeof amps[0]; a++) {
		for (unsigned t = 0; t < sizeof tilts / sizeof tilts[0]; t++) {
			for (unsigned o = 0; o < sizeof offs / sizeof offs[0]; o++) {
				for (int packets = 1; packets <= 2; packets++) {
					for (int start = 4000; start < 4040; start += 7) {
						clear();
						add_noise(0, 16000, amps[a] * noises[z]);
						burst_t b = { amps[a], tilts[t], offs[o], packets };
						int len = add_burst(start, &b);
						to_pcm(16000);
						mdc_dos_t d;
						init(&d);
						run_t r = run(&d, 16000);
						int chirp = r.first_mute - start;
						int tail = r.last_mute - (start + len);
						cases++;
						CHECK(r.triggers == 1 && r.gaps == 0 && r.falses == 0,
						      "noise %.2f amp %.2f tilt %.1f off %.2f x%d at %d: %u triggers, %d gaps, %u false",
						      noises[z], amps[a], tilts[t], offs[o], packets, start, r.triggers, r.gaps, r.falses);
						CHECK(chirp >= 0 && chirp <= trig_samples() + 15 * 8, "chirp %d samples (amp %.2f tilt %.1f)", chirp,
						      amps[a], tilts[t]);
						CHECK(tail >= 0 && tail <= 80 * 8, "unmuted %d samples after the end (amp %.2f tilt %.1f off %.2f)", tail, amps[a], tilts[t], offs[o]);
						if (chirp > worst_chirp) {
							worst_chirp = chirp;
						}
					}
				}
			}
		}
	}
	printf("# %s: single and double bursts: %d cases, worst chirp %.1f ms before the half latency\n",
	       preset_names[preset], cases, worst_chirp / 8.0);
}

// Post-ID: the burst right after speech, no quiet between
static void test_post_id(void)
{
	clear();
	int n = voice_n < 16000 ? voice_n : 16000;
	for (int i = 0; i < n; i++) {
		sig[i] = (float)(voice[i] / 32768.0);
	}
	burst_t b = { 0.3, 0.0, 0.0, 1 };
	int len = add_burst(n, &b);
	to_pcm(n + len + 2000);
	mdc_dos_t d;
	init(&d);
	run_t r = run(&d, n + len + 2000);
	CHECK(r.triggers == 1 && r.first_mute >= n && r.first_mute - n <= trig_samples() + 10 * 8,
	      "post-ID: %u triggers, first mute %d samples after the burst start", r.triggers, r.first_mute - n);
}

// Speech at several levels must never mute
static void test_voice(const char *name)
{
	static const double gains[] = { 0.25, 1.0, 3.0 };	// 3.0 clips: an overdriven receiver
	for (unsigned g = 0; g < sizeof gains / sizeof gains[0]; g++) {
		clear();
		int n = voice_n < MAXS ? voice_n : MAXS;
		for (int i = 0; i < n; i++) {
			sig[i] = (float)(gains[g] * voice[i] / 32768.0);
		}
		to_pcm(n);
		mdc_dos_t d;
		init(&d);
		run_t r = run(&d, n);
		CHECK(r.triggers == 0, "%s at x%.2f: %u false triggers, longest mute %u ms", name, gains[g], r.triggers,
		      d.st.last_mute_ms);
		printf("# %s: %s x%.2f: %u triggers\n", preset_names[preset], name, gains[g], r.triggers);
	}
}

// Whistles, sweeps and noise
static void test_not_mdc(void)
{
	static const double tones[] = { 1200.0, 1500.0, 1800.0, 1000.0, 2000.0 };
	for (unsigned t = 0; t < sizeof tones / sizeof tones[0]; t++) {
		clear();
		add_tone(0, 8000, tones[t], tones[t], 0.5);
		to_pcm(8000);
		mdc_dos_t d;
		init(&d);
		run_t r = run(&d, 8000);
		CHECK(r.triggers == 0, "whistle at %.0f Hz: %u triggers", tones[t], r.triggers);
	}
	static const double sweeps[][2] = { { 800.0, 2400.0 }, { 2400.0, 800.0 }, { 1100.0, 1900.0 } };
	static const int sweep_n[] = { 800, 4000, 16000 };	// 100 ms, 0.5 s, 2 s
	for (unsigned s = 0; s < sizeof sweeps / sizeof sweeps[0]; s++) {
		for (unsigned k = 0; k < sizeof sweep_n / sizeof sweep_n[0]; k++) {
			clear();
			add_tone(0, sweep_n[k], sweeps[s][0], sweeps[s][1], 0.5);
			to_pcm(sweep_n[k]);
			mdc_dos_t d;
			init(&d);
			run_t r = run(&d, sweep_n[k]);
			CHECK(r.triggers == 0, "sweep %.0f-%.0f Hz in %d ms: %u triggers", sweeps[s][0], sweeps[s][1],
			      sweep_n[k] / 8, r.triggers);
		}
	}
	clear();
	add_noise(0, MAXS, 0.3);	// the C7000's copy is not squelch gated: noise while the squelch is closed
	to_pcm(MAXS);
	mdc_dos_t d;
	init(&d);
	run_t r = run(&d, MAXS);
	CHECK(r.triggers == 0, "white noise: %u triggers", r.triggers);
}

// A burst that never ends (a stuck transmitter) unmutes at the cap and stays unmuted while it goes on
static void test_cap(void)
{
	clear();
	burst_t b = { 0.3, 0.0, 0.0, 12 };	// 1.4 s of MSK without a break
	add_burst(2000, &b);
	to_pcm(24000);
	mdc_dos_t d;
	init(&d);
	run_t r = run(&d, 24000);
	CHECK(r.triggers == 1 && r.last_mute - r.first_mute <= 600 * 8, "cap: %u triggers, muted %d ms", r.triggers,
	      (r.last_mute - r.first_mute) / 8);
	CHECK(d.st.falses == 1, "cap: %u false mutes, not 1", d.st.falses);
	CHECK(d.state == MDC_DOS_IDLE, "cap: state %d, not idle after the signal ended", (int)d.state);
}

// Short MDC-like stretches (false triggers) three times in two seconds disarm until the squelch closes
static void test_lockout(void)
{
	// 40 ms MSK fragments: the shape of a false trigger that a confirm step would have undone
	clear();
	for (int i = 0; i < 4; i++) {
		int at = 2000 + i * 3000;
		burst_t b = { 0.3, 0.0, 0.0, 1 };
		add_burst(at, &b);
		for (int k = at + 320; k < at + 2000; k++) {
			sig[k] = 0.0f;	// cut to 40 ms
		}
	}
	to_pcm(16000);
	mdc_dos_t d;
	init(&d);
	run_t r = run(&d, 16000);
	CHECK(r.triggers == 3 && d.state == MDC_DOS_LOCKOUT, "lockout: %u triggers, state %d", r.triggers,
	      (int)d.state);
	mdc_dos_squelch_closed(&d);
	CHECK(d.state == MDC_DOS_IDLE, "squelch closed: state %d", (int)d.state);
}

// Live tuning to a shorter trigger run after a longer one: the window restarts, so a burst still mutes once and a
// stale block from the old window position can't hold a run open
static void test_set_params(void)
{
	mdc_dos_t d;
	mdc_dos_params_t p;
	mdc_dos_params_default(&p);
	p.trig_blocks = 6;
	mdc_dos_init(&d, &p);
	clear();
	add_noise(0, 8000, 0.01);
	burst_t b = { 0.3, 0.0, 0.0, 1 };
	add_burst(800, &b);
	to_pcm(8000);
	mdc_dos_feed(&d, pcm, 800 + 5 * 40);	// five blocks into the burst: a run of 5 of 6, write position 5
	p.trig_blocks = 3;
	mdc_dos_set_params(&d, &p);
	CHECK(d.win_n == 0 && d.win_pos == 0, "set_params: run %u at %u, not restarted", d.win_n, d.win_pos);
	mdc_dos_feed(&d, &pcm[1000], 8000 - 1000);
	CHECK(d.st.triggers == 1, "set_params: %u triggers", d.st.triggers);
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "../data/voice";
	char path[512];
	snprintf(path, sizeof path, "%s/test_transmission.pcm", dir);
	// The user's presets (mdc_dos_params_preset): each still mutes every burst and nothing else
	for (preset = MDC_DOS_PRESET_NORMAL; preset <= MDC_DOS_PRESET_STRICT; preset++) {
		snprintf(path, sizeof path, "%s/test_transmission.pcm", dir);
		load_voice(path);
		test_post_id();
		test_voice("test_transmission");
		snprintf(path, sizeof path, "%s/ten_second_countdown.pcm", dir);
		load_voice(path);
		test_voice("ten_second_countdown");
		test_single();
		test_not_mdc();
	}
	preset = MDC_DOS_PRESET_NORMAL;
	test_cap();
	test_lockout();
	test_set_params();
	free(voice);
	printf("# %s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
