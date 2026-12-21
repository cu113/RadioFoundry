// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Tools > DTMF (docs/spec/radio-features.md 3.7b): the codeplug's DTMF contacts. OK on one picks it, and the radio core
// sends its code at the start of every FM transmission until Off (the first row) is picked or the radio restarts. The
// strip on Home shows DTMF while one is picked
#include "config.h"
#if CONFIG_DTMF_CONTACTS	// the whole file
#include <string.h>
#include "ui_nav.h"
#include "fmt.h"
#include "i18n.h"
#include "codeplug/codeplug.h"

static uint8_t used[CODEPLUG_DTMF_CONTACTS];	// the contacts that hold a code, by number, read on entry
static uint8_t n_used;

// Row 0 is Off, then the contacts in codeplug order
static uint16_t dtmf_count(void)
{
	return (uint16_t)(1u + n_used);
}

static void dtmf_item(uint16_t i, ui_item_t *it)
{
	uint8_t picked = ui_view()->dtmf_contact;
	sbuf_t b;

	sb_init(&b, it->value, sizeof it->value);
	if (i == 0) {
		str_copy(it->label, sizeof it->label, TR(VALUE_OFF, "Off"));
		return;
	}
	char name[CODEPLUG_NAME_LEN + 1], code[CODEPLUG_DTMF_CODE_LEN + 1];
	uint8_t n = used[i - 1u];
	if (!codeplug_dtmf_contact(n, name, code))
		return;	// written underneath since entry: an empty row until the list is opened again
	str_copy(it->label, sizeof it->label, name);
	if (n == picked) {
		// The code where it fits beside "On", else only "On"
		sb_str(&b, TEXT_ALT_OPEN);
		sb_str(&b, TR(VALUE_ON, "On"));
		sb_chr(&b, ' ');
		sb_str(&b, code);
		sb_str(&b, TEXT_ALT_NEXT);
		sb_str(&b, TR(VALUE_ON, "On"));
		sb_str(&b, TEXT_ALT_CLOSE);
	} else {
		sb_str(&b, code);
	}
}

static void dtmf_select(uint16_t i, bool hold)
{
	(void)hold;
	uint8_t n = i == 0 ? 0 : used[i - 1u];
	if (n != 0 && n == ui_view()->dtmf_contact)
		n = 0;	// OK on the contact already picked turns it off
	ui_svc_dtmf_contact(n);
	ui_toast(n != 0 ? TR(DTMF_TOAST_ON, "Code sent on every FM PTT") : TR(DTMF_TOAST_OFF, "DTMF code off"));
	ui_dirty();
}

static const char *dtmf_body(void)
{
	return n_used == 0 ? TR(DTMF_BODY_EMPTY, "No DTMF contacts in the codeplug.") : NULL;
}

static void dtmf_enter(void)
{
	n_used = 0;
	for (uint8_t n = 1; n <= CODEPLUG_DTMF_CONTACTS; n++) {
		if (codeplug_dtmf_contact(n, NULL, NULL))
			used[n_used++] = n;
	}
}

const ui_scr_def_t ui_dtmf_screen = {
	.name = "dtmf", .flags = SF_LIST | SF_FIELD, .prefix = TRX(WORD_DTMF, "DTMF"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = dtmf_count, .item = dtmf_item, .select = dtmf_select, .enter = dtmf_enter,
	.body = dtmf_body,
};
#endif
