// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// See codeplug_copy_stub.h
#include <string.h>
#include "codeplug/codeplug.h"
#include "codeplug_copy_stub.h"

uint16_t sim_tag_copy_from;

bool codeplug_channel_name(uint16_t number, char out[CODEPLUG_NAME_LEN + 1])
{
	sim_tag_copy_from = number;
	out[0] = '\0';
	return false;
}

bool codeplug_base_copy(uint16_t from, uint16_t to)
{
	(void)from;
	(void)to;
	return false;
}

#if CONFIG_DTMF_CONTACTS
// DTMF contacts (radioFeaturesTest): 1 "Gate" 12*#, 2 empty, 3 "Long" with the longest code
bool codeplug_dtmf_contact(uint8_t n, char name[CODEPLUG_NAME_LEN + 1], char code[CODEPLUG_DTMF_CODE_LEN + 1])
{
	static const char *const names[] = { "Gate", NULL, "Long" }, *const codes[] = { "12*#", NULL, "0123456789ABCD*#" };
	if (n < 1 || n > 3 || names[n - 1] == NULL) {
		return false;
	}
	if (name != NULL) {
		strcpy(name, names[n - 1]);
	}
	if (code != NULL) {
		strcpy(code, codes[n - 1]);
	}
	return true;
}
#endif
