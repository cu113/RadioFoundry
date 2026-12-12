// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
// MDC1200 data operated squelch on the radio (mdc_dos_rx.h)
#include "config.h"
#if CONFIG_MDC_DOS
#include "mdc/mdc_dos_rx.h"
#include "board.h"

// A start the board refused is tried again this much later: each try routes the receiver and back (as APRS does)
#define RX_RETRY_MS	1000u

static struct {
	mdc_dos_t det;
	bool disabled;
	bool running;
	bool retry_wait;
	bool sql_open;
	uint32_t retry_ms;
	uint32_t start_fails;
	uint16_t hang_ms, cap_ms;	// mdc_dos_rx_config; 0 = the default
	uint8_t preset;
} dos;

static void params(mdc_dos_params_t *p)
{
	mdc_dos_params_preset(p, dos.preset);
	if (dos.cap_ms != 0) {
		p->hang_ms = dos.hang_ms;
		p->cap_ms = dos.cap_ms;
	}
}

void mdc_dos_rx_config(uint16_t hang_ms, uint16_t cap_ms, uint8_t preset)
{
	if (hang_ms == dos.hang_ms && cap_ms == dos.cap_ms && preset == dos.preset) {
		return;
	}
	dos.hang_ms = hang_ms;
	dos.cap_ms = cap_ms;
	dos.preset = preset;
	if (dos.running) {
		mdc_dos_params_t p;
		params(&p);
		mdc_dos_set_params(&dos.det, &p);
	}
}

static bool path_ok(void)
{
	const hal_afsk_t *h = board.afsk;
	// the detector's filters are for 8 kHz, the rate of the receive copy on the boards that have one
	return h != NULL && h->rx_start != NULL && h->rx_read != NULL && h->rx_rate_hz == MDC_DOS_RATE;
}

void mdc_dos_rx_release(void)
{
	if (!dos.running) {
		return;
	}
	if (board.afsk->rx_stop != NULL) {
		board.afsk->rx_stop();
	}
	dos.running = false;
	mdc_dos_squelch_closed(&dos.det);	// unmuted, so nothing stays silent after the path goes
}

bool mdc_dos_rx_running(void)
{
	return dos.running;
}

void mdc_dos_rx_enable(bool on)
{
	dos.disabled = !on;
}

bool mdc_dos_rx_enabled(void)
{
	return !dos.disabled;
}

void mdc_dos_rx_service(bool want, uint32_t now_ms)
{
	want = want && !dos.disabled && path_ok();
	if (want && !dos.running && (!dos.retry_wait || (int32_t)(now_ms - dos.retry_ms) >= 0)) {
		mdc_dos_params_t p;
		params(&p);
		mdc_dos_init(&dos.det, &p);
		dos.running = board.afsk->rx_start();
		dos.retry_wait = !dos.running;
		if (!dos.running) {
			dos.start_fails++;
			dos.retry_ms = now_ms + RX_RETRY_MS;
		}
	} else if (!want && dos.running) {
		mdc_dos_rx_release();
	}
	if (!want) {
		dos.retry_wait = false;
	}
	if (dos.running) {
		int16_t buf[64];
		uint16_t k;
		while ((k = board.afsk->rx_read(buf, (uint16_t)(sizeof(buf) / sizeof(buf[0])))) != 0) {
			mdc_dos_feed(&dos.det, buf, k);
		}
	}
}

bool mdc_dos_rx_muted(void)
{
	return dos.running && mdc_dos_muted(&dos.det);
}

void mdc_dos_rx_squelch(bool open)
{
	if (dos.sql_open && !open) {
		mdc_dos_squelch_closed(&dos.det);
	}
	dos.sql_open = open;
}

void mdc_dos_rx_stats(mdc_dos_rx_stats_t *out)
{
	out->det = dos.det.st;
	out->state = (uint8_t)dos.det.state;
	out->last_r_q8 = dos.det.last_r;
	out->start_fails = dos.start_fails;
	out->running = dos.running;
}
#endif
