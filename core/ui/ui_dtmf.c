// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Tools > DTMF (docs/spec/radio-features.md 3.7b): which codeplug DTMF contact goes out at the start of every FM
// transmission. Channel's (the default) sends the FM channel's own DTMF contact, if it has one; Off sends none; a
// contact sends that one on every FM channel. The pick lasts until changed or the radio restarts. OK on the contact
// already picked goes back to Channel's. The strip on Home shows DTMF while a code goes out at PTT
#include "config.h"
#if CONFIG_DTMF_CONTACTS	// the whole file
#include <string.h>
#include "ui_nav.h"
#include "fmt.h"
#include "i18n.h"
#include "codeplug/codeplug.h"

enum { DT_CHANNEL, DT_OFF, DT_FIRST };		// the rows before the contacts

static uint8_t used[CODEPLUG_DTMF_CONTACTS];	// the contacts that hold a code, by number, read on entry
static uint8_t n_used;

static uint8_t row_pick(uint16_t i)
{
	return i == DT_CHANNEL ? 0 : i == DT_OFF ? RADIO_DTMF_PICK_OFF : used[i - DT_FIRST];
}

static uint16_t dtmf_count(void)
{
	return (uint16_t)(DT_FIRST + n_used);
}

// The value of the row that is picked: its own text where it fits beside "On", else only "On"
static void value_on(sbuf_t *b, const char *text)
{
	sb_str(b, TEXT_ALT_OPEN);
	sb_str(b, TR(VALUE_ON, "On"));
	if (text[0] != '\0') {
		sb_chr(b, ' ');
		sb_str(b, text);
	}
	sb_str(b, TEXT_ALT_NEXT);
	sb_str(b, TR(VALUE_ON, "On"));
	sb_str(b, TEXT_ALT_CLOSE);
}

static void dtmf_item(uint16_t i, ui_item_t *it)
{
	const radio_view_t *v = ui_view();
	bool picked = row_pick(i) == v->dtmf_pick;
	char name[CODEPLUG_NAME_LEN + 1], code[CODEPLUG_DTMF_CODE_LEN + 1];
	sbuf_t b;

	sb_init(&b, it->value, sizeof it->value);
	switch (i) {
	case DT_CHANNEL: {
		// The channel's own contact by name, or None
		str_copy(it->label, sizeof it->label, TR(DTMF_ROW_CHANNEL, "Channel's"));
		uint16_t c = v->ch.contact;
		bool has = v->ch.mode == RADIO_MODE_FM && (c & CODEPLUG_CONTACT_DTMF) != 0 &&
			   codeplug_dtmf_contact((uint8_t)(c & CODEPLUG_CONTACT_DTMF_NUM), name, NULL);
		const char *text = has ? name : TR(VALUE_NONE, "None");
		if (picked)
			value_on(&b, text);
		else
			sb_str(&b, text);
		return;
	}
	case DT_OFF:
		str_copy(it->label, sizeof it->label, TR(VALUE_OFF, "Off"));
		if (picked)
			value_on(&b, "");
		return;
	default:
		break;
	}
	if (!codeplug_dtmf_contact(used[i - DT_FIRST], name, code))
		return;	// written underneath since entry: an empty row until the list is opened again
	str_copy(it->label, sizeof it->label, name);
	if (picked)
		value_on(&b, code);
	else
		sb_str(&b, code);
}

static void dtmf_select(uint16_t i, bool hold)
{
	(void)hold;
	uint8_t pick = row_pick(i);
	if (i >= DT_FIRST && pick == ui_view()->dtmf_pick)
		pick = 0;	// OK on the contact already picked goes back to the channel's
	ui_svc_dtmf_contact(pick);
	ui_toast(pick == 0 ? TR(DTMF_TOAST_CHANNEL, "Channel's DTMF contact") :
		 pick == RADIO_DTMF_PICK_OFF ? TR(DTMF_TOAST_OFF, "DTMF code off") :
		 TR(DTMF_TOAST_ON, "Code sent on every FM PTT"));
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
