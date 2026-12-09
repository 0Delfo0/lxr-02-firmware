/*
 * Turning a pot while a step is held: where does the value go? (#13)
 *
 * This is the gesture the device test of 2026-12-08 actually performed, and
 * tests/emu/test_arm_lock_two_slots.c does not cover it: that one arms a step
 * and releases it without touching a pot.
 *
 * The device, on DRUM 1's OSC page with step button 4 held and pot 1 turned,
 * left the edit buffer changed in exactly one place - id 7 went from 0 to 61,
 * while id 8, which is PAR_COARSE1 and the parameter the page's pot 1 edits,
 * did not move. The pattern afterwards held, on track 0 step 3, p1 (dest 9,
 * val 108) and p2 (dest 9, val 61): dest 9 is PAR_COARSE1's CC number, so
 * buttonHandler_lockParamId() maps it to id 8, not 7.
 *
 * Two paths run during that gesture and they have to be told apart:
 *   - CortexParser.c:456-459 suppresses midiParser_ccHandler() while a step is
 *     armed, so the sound ENGINE does not take the value - the edit buffer does
 *     follow the pot, which is how the value being locked is visible, and the
 *     release reverts it;
 *   - seq_recordAutomation() (sequencer.c:2564-2583) writes the held step's
 *     slot instead;
 *   - and buttonHandler_armTimerActionStep() (buttonHandler.c:186-203) may
 *     have previewed the slot's previous contents before any of that.
 *
 * As in the two-slot test, nothing here assumes which id moves: the whole of
 * activeParameters[] is snapshotted at four points and every id that differs
 * is printed. The slots are printed too, because the question is which of the
 * two the pot wrote.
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

#define VOICE     0
#define STEP      3
#define P1_DEST   9
#define P1_VAL  108
#define P2_DEST   9
#define P2_VAL   61
#define PAR_TARGET (P1_DEST - 1)

static uint8_t s_before[NUM_PARAMS];
static uint8_t s_armed[NUM_PARAMS];
static uint8_t s_pot[NUM_PARAMS];
static uint8_t s_after[NUM_PARAMS];

static int report(const char *what, const uint8_t *a, const uint8_t *b)
{
	int n = 0;
	printf("  %s:\n", what);
	for (int i = 0; i < NUM_PARAMS; i++)
		if (a[i] != b[i]) {
			printf("      id %-4d  %3u -> %3u%s\n", i, a[i], b[i],
			       i == PAR_TARGET ? "   <- the id the lock names" : "");
			n++;
		}
	if (!n) puts("      nothing moved");
	return n;
}

static void slots(const char *what, const Step *st)
{
	printf("  %-28s p1 (dest %3u, val %3u)   p2 (dest %3u, val %3u)\n",
	       what, st->param1Nr, st->param1Val, st->param2Nr, st->param2Val);
}

int main(void)
{
	int failures = 0;

	if (lxr_init(1, 128) != 0) { puts("FAIL - did not boot"); return 2; }
	lxr_idle_blocks(400);

	/* VOICE/STEP, DRUM 1, OSC - the gesture, by its silkscreen names */
	lxr_button_click(BUT_MODE1);   lxr_idle_blocks(100);
	lxr_button_click(BUT_VOICE_1); lxr_idle_blocks(100);
	lxr_button_click(BUT_SELECT1); lxr_idle_blocks(200);
	printf("LCD: \"%.16s\" / \"%.16s\"\n", lxr_get_lcd(), lxr_get_lcd() + 16);
	printf("active voice %u (expected %d)\n\n", menu_getActiveVoice(), VOICE);
	if (menu_getActiveVoice() != VOICE) {
		puts("FAIL - could not select DRUM 1; nothing below means anything");
		return 2;
	}

	PatternSet *ps = get_seq_patternSet_p();
	Step *st = &ps->seq_subStepPattern[seq_activePattern][VOICE][STEP];
	st->param1Nr = P1_DEST; st->param1Val = P1_VAL;
	st->param2Nr = P2_DEST; st->param2Val = P2_VAL;
	slots("before the hold:", st);

	memcpy(s_before, activeParameters, NUM_PARAMS);

	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);                 /* past BUTTON_TIMEOUT = 500 ms */
	memcpy(s_armed, activeParameters, NUM_PARAMS);
	slots("after the arm:", st);

	lxr_pot_turn(0, 120);                  /* pot 1, a sizeable turn */
	lxr_idle_blocks(600);
	memcpy(s_pot, activeParameters, NUM_PARAMS);
	slots("after the pot turn:", st);

	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(600);
	memcpy(s_after, activeParameters, NUM_PARAMS);
	slots("after the release:", st);

	putchar('\n');
	report("the arm, against before the hold", s_before, s_armed);
	report("the pot turn, against the arm", s_armed, s_pot);
	report("the release, against the pot turn", s_pot, s_after);
	report("NET: after the release, against before the hold", s_before, s_after);

	printf("\n  id %d: %u before, %u armed, %u after pot, %u after release\n",
	       PAR_TARGET, s_before[PAR_TARGET], s_armed[PAR_TARGET],
	       s_pot[PAR_TARGET], s_after[PAR_TARGET]);
	printf("  id %d: %u before, %u armed, %u after pot, %u after release\n\n",
	       PAR_TARGET - 1, s_before[PAR_TARGET - 1], s_armed[PAR_TARGET - 1],
	       s_pot[PAR_TARGET - 1], s_after[PAR_TARGET - 1]);

	/* 1. Positive control, and it is the one that says the gesture happened at
	      all: the edit buffer HAS to follow the pot while the step is held,
	      because that is how the value being locked is visible on the display.
	      What CortexParser.c:456-459 suppresses is midiParser_ccHandler(), so
	      the sound engine is not asked to take the value - the buffer still
	      moves, and the release reverts it. If this check fails the pot reached
	      nothing and every reading below is about an empty gesture. */
	if (s_pot[PAR_TARGET] == s_armed[PAR_TARGET]) {
		printf("FAIL - id %d did not follow the pot while the step was held "
		       "(still %u): the gesture reached nothing\n",
		       PAR_TARGET, s_pot[PAR_TARGET]);
		failures++;
	}

	/* 2. the pot has to write one of the two slots, and its destination has to
	      stay the CC of the parameter the page edits */
	if (st->param1Val == P1_VAL && st->param2Val == P2_VAL) {
		puts("FAIL - the pot turn wrote neither slot: no lock was recorded");
		failures++;
	}
	if (st->param1Nr != P1_DEST || st->param2Nr != P2_DEST) {
		printf("FAIL - a slot's destination changed: p1 %u, p2 %u, both were %d\n",
		       st->param1Nr, st->param2Nr, P1_DEST);
		failures++;
	}

	/* 3. the release has to leave the edit buffer where it found it */
	if (report("", s_before, s_after) || memcmp(s_before, s_after, NUM_PARAMS)) {
		puts("FAIL - the edit buffer did not come back after the release");
		failures++;
	}

	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	return failures ? 1 : 0;
}
