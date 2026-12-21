// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The mode detector (docs/spec/air-interface.md 6.4): names the digital mode of a signal from a receive tap's samples,
// before any mode's engine runs. One soft modem per symbol rate looks for the sync patterns of every mode asked for at
// once. It decodes nothing and knows no color code, NAC, RAN or DG-ID. No RTOS or board call.
#ifndef RFOUNDRY_AIR_DETECT_H
#define RFOUNDRY_AIR_DETECT_H

#include <stdbool.h>
#include <stdint.h>

#include "air_softmodem.h"

typedef enum {
	AIR_DETECT_NONE,
	AIR_DETECT_DMR,
	AIR_DETECT_P25,
	AIR_DETECT_NXDN48,		// 4800 bit/s, 2400 symbols/s: a soft modem of its own
	AIR_DETECT_NXDN96,		// 9600 bit/s
	AIR_DETECT_YSF,
	AIR_DETECT_MODES
} air_detect_mode_t;

#define AIR_DETECT_BIT(mode)	(1u << (mode))
#define AIR_DETECT_ALL		(AIR_DETECT_BIT(AIR_DETECT_MODES) - 2u)

#define AIR_DETECT_RATES	2	// 4800 and 2400 symbols/s
#define AIR_DETECT_PAST		4	// short syncs remembered while waiting for one a frame later

struct air_detect;
typedef struct {
	air_softmodem_t modem;
	air_profile_t profile;		// the patterns of every mode at this rate, ids as air_detect.c numbers them
	struct air_detect *owner;
	uint32_t past_us[AIR_DETECT_PAST];	// when the last short syncs came (NXDN's FSW)
	uint8_t past_n, past_at;
	bool on;
} air_detect_rate_t;

typedef struct air_detect {
	air_detect_rate_t rate[AIR_DETECT_RATES];
	uint8_t mode;			// air_detect_mode_t: the first mode named since the open or the last reset
	uint32_t t_us;			// the time of the sync that named it, on the tap's clock
} air_detect_t;

// Look for the modes in the set (AIR_DETECT_BIT) on tap bb. False: none asked for, or one the tap can't carry
bool air_detect_open(air_detect_t *d, uint32_t modes, const hal_baseband_t *bb);
// Forget the signal: a retune, or the carrier gone
void air_detect_reset(air_detect_t *d);
// n samples, the first taken at t_us. Returns the mode named, which stays until air_detect_reset
air_detect_mode_t air_detect_rx(air_detect_t *d, const int16_t *samples, uint16_t n, uint32_t t_us);

#endif
