/*
 * Both automation slots of one step, pointing at the same parameter: what does
 * arming it write, and what does the release leave behind? (#13)
 *
 * tests/emu/test_arm_lock_preview.c and test_arm_lock_restore.c both set
 * param1Nr and leave param2Nr at NO_AUTOMATION, so the two-slot case has never
 * been exercised - and it is the case the issue's own title is about.
 *
 * The state reproduced here is the one read off the device on 2026-12-08 with
 * tools/lxr_test.py pattern 0, on the reference project in slot 63:
 *
 *   track 0 (DRUM 1) step 3   p1_dest 9  p1_val 108   p2_dest 9  p2_val 61
 *
 * dest 9 is the CC number of PAR_COARSE1, whose parameter id is 8
 * (docs/params.json: param 8, label "coa"), so buttonHandler_lockParamId()
 * maps both slots onto id 8. After holding step button 4 on DRUM 1 and
 * releasing it, the device's edit buffer had moved in exactly one place: id 7
 * went from 0 to 61. Id 8 was unchanged at 90.
 *
 * 61 is p2_val, and id 7 is PAR_WAVE1_HH - HH OPN's waveform, range 0..5 - so
 * the value is both on the wrong parameter and out of that parameter's range.
 * A write through the parameter path cannot do that: set 7 33 reads back 5. The
 * unclamped writes of a lock value are buttonHandler.c:191 and :201.
 *
 * This test does not assume which index moves. It snapshots the whole of
 * activeParameters[] before the hold, while the button is down, and after the
 * release, and prints every index that differs at each stage - because the
 * device said the index that moved was not the one the lock names, and a test
 * that only watches the expected index would have reported "passed".
 *
 * Copyright (C) 2026 LXR-02 Emu contributors
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "lxr_api.h"
#include "buttonHandler.h"
#include "Soundengine/Sequencer/sequencer.h"
#include "Soundengine/MIDI/MidiMessages.h"
#include "menu/menu.h"
#include "Parameters.h"

#define VOICE     0     /* DRUM 1, as the device test used */
#define STEP      3     /* step button 4 -> step index 3 */

/* exactly what the device held */
#define P1_DEST   9
#define P1_VAL  108
#define P2_DEST   9
#define P2_VAL   61

/* the id both slots name, via lockParamId(cc) = cc - 1 */
#define PAR_TARGET (P1_DEST - 1)

static uint8_t snap_before[NUM_PARAMS];
static uint8_t snap_armed[NUM_PARAMS];
static uint8_t snap_after[NUM_PARAMS];

static int report(const char *what, const uint8_t *a, const uint8_t *b)
{
	int n = 0;
	printf("  %s:\n", what);
	for (int i = 0; i < NUM_PARAMS; i++) {
		if (a[i] != b[i]) {
			printf("      id %-4d  %3u -> %3u%s\n", i, a[i], b[i],
			       i == PAR_TARGET ? "   <- the id the lock names" : "");
			n++;
		}
	}
	if (!n)
		puts("      nothing moved");
	return n;
}

int main(void)
{
	int failures = 0;

	if (lxr_init(1, 128) != 0) { puts("FAIL - did not boot"); return 2; }
	lxr_idle_blocks(400);

	/* select DRUM 1 in voice mode, the way the panel does */
	lxr_button(BUT_VOICE_1, 1); lxr_idle_blocks(8);
	lxr_button(BUT_VOICE_1, 0); lxr_idle_blocks(200);
	printf("active voice %u (expected %d)\n", menu_getActiveVoice(), VOICE);
	if (menu_getActiveVoice() != VOICE) {
		puts("FAIL - could not select DRUM 1; nothing below means anything");
		return 2;
	}

	PatternSet *ps = get_seq_patternSet_p();
	const uint8_t pat = seq_activePattern;
	Step *st = &ps->seq_subStepPattern[pat][VOICE][STEP];
	st->param1Nr = P1_DEST; st->param1Val = P1_VAL;
	st->param2Nr = P2_DEST; st->param2Val = P2_VAL;

	printf("step %d of voice %d: p1 (dest %d, val %d), p2 (dest %d, val %d)\n",
	       STEP, VOICE, st->param1Nr, st->param1Val, st->param2Nr, st->param2Val);
	printf("both slots name id %d; id %d is the one below it\n\n",
	       PAR_TARGET, PAR_TARGET - 1);

	memcpy(snap_before, activeParameters, NUM_PARAMS);

	/* hold past BUTTON_TIMEOUT (2000 ticks of 250 us = 500 ms) */
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);
	memcpy(snap_armed, activeParameters, NUM_PARAMS);
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(400);
	memcpy(snap_after, activeParameters, NUM_PARAMS);

	const int moved_armed = report("while the button is held", snap_before, snap_armed);
	const int moved_after = report("after the release, against before the hold",
	                               snap_before, snap_after);

	printf("\n  id %d: %u before, %u while armed, %u after\n",
	       PAR_TARGET, snap_before[PAR_TARGET], snap_armed[PAR_TARGET],
	       snap_after[PAR_TARGET]);
	printf("  id %d: %u before, %u while armed, %u after\n\n",
	       PAR_TARGET - 1, snap_before[PAR_TARGET - 1],
	       snap_armed[PAR_TARGET - 1], snap_after[PAR_TARGET - 1]);

	/* 1. the preview has to reach the id the locks name, and the second slot
	      is the one that wins because it is applied last */
	if (snap_armed[PAR_TARGET] != P2_VAL) {
		printf("FAIL - while armed id %d is %u, not p2_val %d: the preview did not "
		       "land on the id the locks name\n",
		       PAR_TARGET, snap_armed[PAR_TARGET], P2_VAL);
		failures++;
	}

	/* 2. nothing may move except that id */
	for (int i = 0; i < NUM_PARAMS; i++) {
		if (i == PAR_TARGET) continue;
		if (snap_armed[i] != snap_before[i]) {
			printf("FAIL - while armed id %d moved %u -> %u, and no lock names it\n",
			       i, snap_before[i], snap_armed[i]);
			failures++;
		}
	}

	/* 3. the release has to put everything back. With two slots on one id the
	      originals are captured in order, so originalValue[1] is the value slot
	      1 had just written - restoring slot 2 after slot 1 leaves p1_val
	      behind instead of the pre-arm value. */
	if (moved_after) {
		printf("FAIL - %d id(s) did not come back after the release\n", moved_after);
		if (snap_after[PAR_TARGET] == P1_VAL)
			printf("       id %d is %d, which is p1_val: the two restores ran in "
			       "the order that captures slot 1's write as slot 2's original\n",
			       PAR_TARGET, P1_VAL);
		failures++;
	}

	(void)moved_armed;
	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	return failures ? 1 : 0;
}
