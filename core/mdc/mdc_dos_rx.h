// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 cu113
// MDC1200 data operated squelch on the radio (docs/spec/mdc1200-dos.md 4): takes the board's FM receive audio through
// board.afsk's receive path (the one APRS receive uses) while the radio receives FM, and feeds the detector
// (mdc_dos.h). Radio task only.
#ifndef RFOUNDRY_MDC_DOS_RX_H
#define RFOUNDRY_MDC_DOS_RX_H

#include <stdint.h>
#include <stdbool.h>
#include "mdc/mdc_dos.h"

// On by default in this build (which channels mute is each channel's flag). Off, the receive path is let go at the next
// service call and nothing mutes (the tests)
void mdc_dos_rx_enable(bool on);
bool mdc_dos_rx_enabled(void);
// The user's settings (radio_settings_t.mdc_*): the hang and the cap in ms, the preset (MDC_DOS_PRESET_*). Cheap to
// call every poll: a change applies to a running detector at once, else at the next start
void mdc_dos_rx_config(uint16_t hang_ms, uint16_t cap_ms, uint8_t preset);
// Once a poll. want: receiving FM on a channel DOS covers, and the receive path is not APRS's (the radio core
// decides). Reads the audio that arrived since the last call
void mdc_dos_rx_service(bool want, uint32_t now_ms);
// Let go of the receive path now: before a tune away from FM, or before APRS takes the path
void mdc_dos_rx_release(void);
bool mdc_dos_rx_running(void);
// The speaker should be silent: a burst is playing
bool mdc_dos_rx_muted(void);
// The squelch state at each poll: a close resets the detector
void mdc_dos_rx_squelch(bool open);

typedef struct {
	mdc_dos_stats_t det;
	uint8_t state;		// mdc_dos_state_t
	uint16_t last_r_q8;
	uint32_t start_fails;
	bool running;
} mdc_dos_rx_stats_t;

void mdc_dos_rx_stats(mdc_dos_rx_stats_t *out);

#endif
