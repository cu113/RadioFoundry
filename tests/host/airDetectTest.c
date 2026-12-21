// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The mode detector (core/air/air_detect.c) on modeled signals. Each mode's symbols go through its transmit pulse onto
// an FM carrier, with noise added at the receiver's IF, a carrier offset, an IF filter and a discriminator, so an empty
// channel and the gaps between a DMR radio's bursts carry a discriminator's full noise. The frames are the modes'
// own sync patterns and timing around random payload.
//
// Without arguments: the checks. "measure <seconds> <seed> <runs>": detection times over runs calls each and
// false detections over seconds of each signal, for the spec.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "air/air_detect.h"
#include "air/air_syms.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng_state = 0xC0FFEE;
static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static double uniform(void) { return (rng() >> 8) / 16777216.0; }

static double gauss(void)
{
	return sqrt(-2 * log(uniform() + 1e-9)) * cos(2 * M_PI * uniform());
}

// ── The channel, at 48 kHz ──
#define FS	48000
#define DEC	6			// to the tap's 8 kHz
#define SECS	14
#define N_MAX	(FS * SECS)
#define SPAN	8			// symbols of pulse each side
#define FIR	48			// taps each side
#define NONE	9			// no symbol: the carrier is off

static double dev[N_MAX];		// Hz
static uint8_t keyed[N_MAX];
static uint32_t dev_n;
static uint8_t air[SECS * 4800];
static uint32_t air_n;
static int16_t tap[N_MAX / DEC];
static uint32_t tap_n;

enum { SIG_DMR_BS, SIG_DMR_BS2, SIG_DMR_MS, SIG_P25, SIG_NXDN48, SIG_NXDN96, SIG_YSF, SIGS };
static const struct {
	const char *name;
	uint8_t mode;
	uint16_t rate, dev;
	uint8_t shaper;			// 0 none, 1 pi f T / sin (C4FM), 2 sin / pi f T (NXDN)
	bool raised;			// raised cosine, else its root
} sigs[SIGS] = {
	[SIG_DMR_BS]	= { "DMR repeater, one slot in use", AIR_DETECT_DMR, 4800, 1944, 0, false },
	[SIG_DMR_BS2]	= { "DMR repeater, both slots voice", AIR_DETECT_DMR, 4800, 1944, 0, false },
	[SIG_DMR_MS]	= { "DMR simplex", AIR_DETECT_DMR, 4800, 1944, 0, false },
	[SIG_P25]	= { "P25", AIR_DETECT_P25, 4800, 1800, 1, true },
	[SIG_NXDN48]	= { "NXDN 4800", AIR_DETECT_NXDN48, 2400, 1050, 2, false },
	[SIG_NXDN96]	= { "NXDN 9600", AIR_DETECT_NXDN96, 4800, 2400, 2, false },
	[SIG_YSF]	= { "YSF", AIR_DETECT_YSF, 4800, 2700, 0, false },
};
static const char *const mode_name[AIR_DETECT_MODES] = { "none", "DMR", "P25", "NXDN 4800", "NXDN 9600", "YSF" };

static void put(uint8_t s)
{
	if (air_n < sizeof air)
		air[air_n++] = s;
}

static void put_random(unsigned n)
{
	while (n--)
		put((uint8_t)(rng() >> 9 & 3));
}

static void put_syms(const uint8_t *p, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		put(air_sym_get(p, (uint16_t)i));
}

// One DMR burst's 132 symbols. kind: 0 data sync, 1 voice sync, 2 embedded signaling in the sync's place
static void put_burst(const uint8_t sync[2][6], int kind)
{
	put_random(54);
	if (kind == 2)
		put_random(24);
	else
		put_syms(sync[kind], 24);
	put_random(54);
}

// A call of the mode in air[], from its start, n symbols
static void call(int sig, uint32_t n)
{
	static const uint8_t bs[2][6] = { { 0xDF, 0xF5, 0x7D, 0x75, 0xDF, 0x5D }, { 0x75, 0x5F, 0xD7, 0xDF, 0x75, 0xF7 } };
	static const uint8_t ms[2][6] = { { 0xD5, 0xD7, 0xF7, 0x7F, 0xD7, 0x57 }, { 0x7F, 0x7D, 0x5D, 0xD5, 0x7D, 0xFD } };
	static const uint8_t p25[] = { 0x55, 0x75, 0xF5, 0xFF, 0x77, 0xFF }, ysf[] = { 0xD4, 0x71, 0xC9, 0x63, 0x4D };
	static const uint8_t pre[] = { 0xDD, 0x7F, 0x73, 0x7D, 0x64 }, fsw[] = { 0xCD, 0xF5, 0x90 };
	unsigned k = 0, other = rng() % 6;

	air_n = 0;
	if (sig == SIG_YSF)
		for (unsigned i = 0; i < 48; i++)
			put(i & 1 ? 3 : 1);
	if (sig == SIG_NXDN48 || sig == SIG_NXDN96)
		put_syms(pre, 9);
	for (; air_n < n; k++) {
		switch (sig) {
		case SIG_DMR_BS:
		case SIG_DMR_BS2:
		case SIG_DMR_MS:
			// Two header bursts, then superframes of six
			if (sig == SIG_DMR_MS) {
				put_burst(ms, k < 2 ? 0 : (k - 2) % 6 ? 2 : 1);
				for (unsigned i = 0; i < 156; i++)
					put(NONE);
				break;
			}
			put_random(12);			// the CACH
			put_burst(bs, k < 2 ? 0 : (k - 2) % 6 ? 2 : 1);
			put_random(12);
			put_burst(bs, sig == SIG_DMR_BS ? 0 : (k + other) % 6 ? 2 : 1);
			break;
		case SIG_P25:
			put_syms(p25, 24);
			put_random(k ? 840 : 372);	// the header unit, then voice units
			break;
		case SIG_NXDN48:
		case SIG_NXDN96:
			put_syms(fsw, 10);
			put_random(182);
			break;
		default:
			put_syms(ysf, 20);
			put_random(460);
			break;
		}
	}
	air_n = n;
}

// air[] from symbol `from` on to dev[], after `lead` samples of no carrier
static void modulate(int sig, uint32_t from, uint32_t lead)
{
	static double h[2 * SPAN * 20 + 1];
	int osr = FS / sigs[sig].rate, len = 2 * SPAN * osr;
	double sum = 0, rate = sigs[sig].rate;

	for (int i = 0; i <= len; i++) {
		double t = (double)(i - SPAN * osr) / FS, v = 0;

		for (double f = 5; f < rate * 0.6; f += 10) {
			double a = rate * 0.4, b = rate * 0.6, x = M_PI * f / rate;
			double hf = f < a ? 1 : 0.5 + 0.5 * cos(M_PI * (f - a) / (b - a));

			hf = sigs[sig].raised ? hf : sqrt(hf);
			hf *= sigs[sig].shaper == 1 ? x / sin(x) : sigs[sig].shaper == 2 ? sin(x) / x : 1;
			v += hf * cos(2 * M_PI * f * t);
		}
		h[i] = v;
		sum += v;
	}
	dev_n = lead + (air_n - from) * (uint32_t)osr;
	if (dev_n > N_MAX)
		dev_n = N_MAX;
	memset(dev, 0, sizeof dev);
	memset(keyed, 0, sizeof keyed);
	for (uint32_t k = from; k < air_n; k++) {
		long at = (long)lead + (long)(k - from) * osr;

		if (air[k] == NONE)
			continue;
		for (int i = 0; i < osr; i++)
			if (at + i < (long)dev_n)
				keyed[at + i] = 1;
		at += osr / 2 - SPAN * osr;
		for (int i = 0; i <= len; i++)
			if (at + i >= 0 && at + i < (long)dev_n)
				dev[at + i] += air_sym_level(air[k]) * (sigs[sig].dev / 3.0) * h[i] * osr / sum;
	}
}

static void lowpass(double *f, double hz)
{
	double sum = 0;

	for (int i = -FIR; i <= FIR; i++) {
		double x = 2 * M_PI * hz / FS * i;

		f[i + FIR] = (i ? sin(x) / x : 1) * (0.54 + 0.46 * cos(M_PI * i / FIR));
		sum += f[i + FIR];
	}
	for (int i = 0; i <= 2 * FIR; i++)
		f[i] /= sum;
}

// dev[] through the receiver to tap[]: cn_db is the carrier over the noise in the IF filter (11 kHz)
static void receive(double cn_db, double offset_hz)
{
	static double ri[N_MAX], rq[N_MAX], disc[N_MAX];
	double fi[2 * FIR + 1], fa[2 * FIR + 1], ph = 0, pi = 1, pq = 0;
	double sigma = sqrt(pow(10, -cn_db / 10) * FS / 11000 / 2);

	lowpass(fi, 5500);
	lowpass(fa, 3200);
	for (uint32_t i = 0; i < dev_n; i++) {
		ph = fmod(ph + 2 * M_PI * (dev[i] + offset_hz) / FS, 2 * M_PI);
		ri[i] = keyed[i] * cos(ph) + sigma * gauss();
		rq[i] = keyed[i] * sin(ph) + sigma * gauss();
	}
	for (uint32_t i = 0; i < dev_n; i++) {
		double a = 0, b = 0;

		if (i >= FIR && i + FIR < dev_n)
			for (int k = 0; k <= 2 * FIR; k++) {
				a += ri[i - FIR + (uint32_t)k] * fi[k];
				b += rq[i - FIR + (uint32_t)k] * fi[k];
			}
		disc[i] = atan2(b * pi - a * pq, a * pi + b * pq) * FS / (2 * M_PI);
		pi = a;
		pq = b;
	}
	tap_n = 0;
	for (uint32_t i = 0; i < dev_n; i += DEC) {
		double v = 0;

		if (i >= FIR && i + FIR < dev_n)
			for (int k = 0; k <= 2 * FIR; k++)
				v += disc[i - FIR + (uint32_t)k] * fa[k];
		v *= 4;			// 4000 counts per kHz; the detector isn't told
		tap[tap_n++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

static bool rx_start(void) { return true; }
static uint16_t rx_read(int16_t *buf, uint16_t max) { return 0; }
static const hal_baseband_t bb = { .rx_rate_hz = 8000, .rx_channels = 1, .rx_hi_hz = 3200, .rx_start = rx_start, .rx_read = rx_read };
#define T0	0xFFFF0000u		// the clock wraps inside every run

// The tap from sample at on, as a 32 ms copy gives it. The mode, and where it was named (tap samples)
static air_detect_mode_t detect(air_detect_t *d, uint32_t *at)
{
	while (*at < tap_n) {
		uint16_t n = (uint16_t)(tap_n - *at < 32 ? tap_n - *at : 32);
		air_detect_mode_t m = air_detect_rx(d, tap + *at, n, T0 + *at * 125u);

		*at += n;
		if (m != AIR_DETECT_NONE)
			return m;
	}
	return AIR_DETECT_NONE;
}

#define LEAD_MS	200

typedef struct { unsigned n, right, wrong; double ms[2000]; } tally_t;

static int by_ms(const void *a, const void *b)
{
	double d = *(const double *)a - *(const double *)b;

	return d < 0 ? -1 : d > 0;
}

// One reception: the call from its start or from anywhere in it
static void one(tally_t *t, int sig, bool start, double cn_db, double secs)
{
	static air_detect_t d;
	uint32_t from = start ? 0 : rng() % sigs[sig].rate, at = 0;
	air_detect_mode_t m;

	call(sig, from + (uint32_t)(secs * sigs[sig].rate));
	modulate(sig, from, FS * LEAD_MS / 1000 + rng() % DEC);
	receive(cn_db, (uniform() - 0.5) * 1000);
	CHECK(air_detect_open(&d, AIR_DETECT_ALL, &bb), "opens");
	m = detect(&d, &at);
	t->n++;
	if (m == sigs[sig].mode)
		t->ms[t->right++] = at / 8.0 - LEAD_MS;
	else if (m != AIR_DETECT_NONE)
		t->wrong++;
}

// ── What isn't a digital call ──
enum { FM_EMPTY, FM_CARRIER, FM_VOICE, FM_VOICE_TONE, FM_AFSK, FM_TONE, FMS };
static const char *const fm_name[FMS] = { "empty channel", "FM, no modulation", "FM voice", "FM voice, CTCSS 100.0 Hz",
	"FM, 1200 baud AFSK", "FM, 1 kHz tone" };

static int16_t speech[90000];
static uint32_t speech_n;

static void fm(int kind)
{
	double ph = 0, prev = 0, f = 1200;
	uint32_t skip = speech_n ? rng() % speech_n : 0;

	dev_n = FS * 10;
	for (uint32_t i = 0; i < dev_n; i++) {
		double v = 0;

		keyed[i] = kind != FM_EMPTY;
		if (kind == FM_VOICE || kind == FM_VOICE_TONE) {
			uint32_t k = (skip + i / 6) % (speech_n - 1);
			double s = speech[k] + (speech[k + 1] - speech[k]) * (i % 6) / 6.0;

			v = (s - prev) * 1.6 + s * 0.05;	// pre-emphasis, then the transmitter's limiter
			prev = s;
			v = v * 6;
			v = v > 2200 ? 2200 : v < -2200 ? -2200 : v;
			if (kind == FM_VOICE_TONE)
				v += 350 * sin(2 * M_PI * 100 * i / FS);
		} else if (kind == FM_AFSK || kind == FM_TONE) {
			if (kind == FM_AFSK && i % 40 == 0)
				f = rng() >> 9 & 1 ? 1200 : 2200;
			ph += 2 * M_PI * (kind == FM_TONE ? 1000 : f) / FS;
			v = 2200 * sin(ph);
		}
		dev[i] = v;
	}
}

// Every mode of `modes` named in tap[], the detector starting over after each. Adds to by[]
static unsigned count(uint32_t modes, unsigned *by)
{
	static air_detect_t d;
	uint32_t at = 0;
	air_detect_mode_t m;
	unsigned n = 0;

	CHECK(air_detect_open(&d, modes, &bb), "opens");
	while ((m = detect(&d, &at)) != AIR_DETECT_NONE) {
		by[m]++;
		n++;
		air_detect_reset(&d);
	}
	return n;
}

// False detections over secs of it, by mode
static unsigned false_on(int kind, unsigned secs, double cn_db, unsigned *by)
{
	unsigned n = 0;

	for (unsigned s = 0; s < secs; s += 10) {
		fm(kind);
		receive(cn_db, (uniform() - 0.5) * 1000);
		n += count(AIR_DETECT_ALL, by);
	}
	return n;
}

// Other modes named in a mode's call, its own left out: over secs of random payload
static unsigned cross(int sig, unsigned secs, double cn_db, unsigned *by)
{
	unsigned n = 0;

	for (unsigned s = 0; s < secs; s += 10) {
		call(sig, 10u * sigs[sig].rate);
		modulate(sig, 0, 0);
		receive(cn_db, (uniform() - 0.5) * 1000);
		n += count(AIR_DETECT_ALL & ~AIR_DETECT_BIT(sigs[sig].mode), by);
	}
	return n;
}

static void load_speech(void)
{
	FILE *f = fopen("../data/voice/ten_second_countdown.pcm", "rb");

	if (f) {
		speech_n = (uint32_t)fread(speech, 2, sizeof speech / 2, f);
		fclose(f);
	}
	CHECK(speech_n > 8000, "the test speech");
}

static void measure(unsigned secs, unsigned runs)
{
	static const double cn[] = { 25, 12, 9, 7 };
	static tally_t t;

	printf("signal | joined | C/N dB | named | wrong | median ms | 95 %% ms | worst ms\n");
	for (int sig = 0; sig < SIGS; sig++)
		for (int start = 1; start >= 0; start--)
			for (unsigned c = 0; c < sizeof cn / sizeof cn[0]; c++) {
				memset(&t, 0, sizeof t);
				for (unsigned i = 0; i < runs; i++)
					one(&t, sig, start, cn[c], 1.5);
				qsort(t.ms, t.right, sizeof t.ms[0], by_ms);
				printf("%s | %s | %.0f | %u/%u | %u | %.0f | %.0f | %.0f\n", sigs[sig].name, start ? "start" : "mid-call",
				       cn[c], t.right, t.n, t.wrong, t.right ? t.ms[t.right / 2] : 0,
				       t.right ? t.ms[t.right * 95 / 100] : 0, t.right ? t.ms[t.right - 1] : 0);
				fflush(stdout);
			}
	printf("no digital call | C/N dB | seconds | false\n");
	for (int k = 0; k < FMS + SIGS; k++)
		for (unsigned c = 0; c < 2; c++) {
			unsigned by[AIR_DETECT_MODES] = { 0 };
			unsigned n = k < FMS ? false_on(k, secs, c ? 7 : 20, by) : cross(k - FMS, secs, c ? 7 : 20, by);

			printf("%s%s | %d | %u | %u |", k < FMS ? fm_name[k] : sigs[k - FMS].name, k < FMS ? "" : ", its own mode left out",
			       c ? 7 : 20, secs, n);
			for (int m = 1; m < AIR_DETECT_MODES; m++)
				printf(" %s %u", mode_name[m], by[m]);
			printf("\n");
			fflush(stdout);
		}
}

// Every mode from its start and from anywhere in a call: named, as itself, within half a second
static void testNamed(void)
{
	static tally_t t;

	for (int sig = 0; sig < SIGS; sig++)
		for (int start = 0; start < 2; start++) {
			memset(&t, 0, sizeof t);
			for (int i = 0; i < 4; i++)
				one(&t, sig, start, 18, 0.8);
			CHECK(t.right == t.n, "%s, %s: %u of %u named, %u as another mode", sigs[sig].name,
			      start ? "start" : "mid-call", t.right, t.n, t.wrong);
			for (unsigned i = 0; i < t.right; i++)
				CHECK(t.ms[i] > 0 && t.ms[i] < 500, "%s: named after %.0f ms", sigs[sig].name, t.ms[i]);
		}
}

// Nothing named on an empty channel, on FM, or in the call of a mode not asked for
static void testNotNamed(void)
{
	unsigned by[AIR_DETECT_MODES] = { 0 };

	for (int k = 0; k < FMS; k++)
		CHECK(false_on(k, 10, 20, by) == 0, "%s: a mode named", fm_name[k]);
	for (int sig = 0; sig < SIGS; sig++)
		CHECK(cross(sig, 10, 20, by) == 0, "%s: another mode named", sigs[sig].name);
}

// One NXDN frame sync word alone names nothing; a second a frame later does, and a reset forgets both
static void testPair(void)
{
	static const uint8_t fsw[] = { 0xCD, 0xF5, 0x90 };

	for (int two = 0; two < 2; two++) {
		static air_detect_t d;
		uint32_t at = 0;
		air_detect_mode_t m;

		rng_state = 0x1234567;
		air_n = 0;
		put_random(300);
		put_syms(fsw, 10);
		put_random(182);
		if (two)
			put_syms(fsw, 10);
		put_random(300);
		modulate(SIG_NXDN96, 0, 0);
		receive(25, 0);
		CHECK(air_detect_open(&d, AIR_DETECT_ALL, &bb), "opens");
		m = detect(&d, &at);
		CHECK(m == (two ? AIR_DETECT_NXDN96 : AIR_DETECT_NONE), "%d sync words: %s", two + 1, mode_name[m]);
		air_detect_reset(&d);
		CHECK(d.mode == AIR_DETECT_NONE && air_detect_rx(&d, tap, 0, 0) == AIR_DETECT_NONE, "a reset forgets");
	}
}

static void testOpen(void)
{
	static air_detect_t d;
	hal_baseband_t narrow = bb;

	CHECK(!air_detect_open(&d, 0, &bb) && !air_detect_open(&d, AIR_DETECT_BIT(AIR_DETECT_NONE), &bb), "no mode asked for");
	narrow.rx_hi_hz = 2000;		// carries 2400 symbols/s, not 4800
	CHECK(!air_detect_open(&d, AIR_DETECT_ALL, &narrow), "a tap too narrow for one of the modes");
	CHECK(air_detect_open(&d, AIR_DETECT_BIT(AIR_DETECT_NXDN48), &narrow), "... and wide enough for the other rate");
	CHECK(sizeof(air_detect_t) <= 1400, "state is %zu bytes", sizeof(air_detect_t));
}

int main(int argc, char **argv)
{
	load_speech();
	if (argc > 3 && !strcmp(argv[1], "measure")) {
		rng_state = 0x9E3779B9u * (uint32_t)(atoi(argv[3]) + 1);
		measure((unsigned)atoi(argv[2]), argc > 4 ? (unsigned)atoi(argv[4]) : 50);
		return 0;
	}
	testOpen();
	testNamed();
	testNotNamed();
	testPair();
	printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
