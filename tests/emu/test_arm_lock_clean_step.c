/*
 * The #13 gesture on a step that starts with no lock - and the measurement that
 * it cannot tell the two firmwares apart. (#13, #143)
 *
 * THIS TEST PASSES ON MAIN AS WELL, deliberately. It was written to produce a
 * device procedure and it produced the opposite: run against main's
 * buttonHandler.c and against 13-parameter-lock-slots-never-freed at 7685b7a,
 * every number below is identical. So "hold step 4 on DRUM 1's OSC page and
 * turn pot 1" - the gesture the device sessions of 2026-12-08 and 2026-12-09
 * both performed - is not an observable for this fix, on a clean project or a
 * dirty one. What it pins instead is the clean-step behaviour, as a regression
 * guard and as the reason not to send that procedure out a third time.
 *
 * The three changes on the branch each need a different gesture:
 *   - the preview reading menu_getActiveVoice() instead of a hard-coded 0
 *     needs a lock on one voice and the same step armed on another;
 *   - buttonHandler_lockParamId() handling dest 0 and dest >= 128, where
 *     main's unconditional "- 1" is wrong, needs a lock whose destination is
 *     outside 1..127;
 *   - the slot-2-before-slot-1 unwind needs both slots naming one parameter,
 *     and which slot a turn writes is seq_activeAutomTrack
 *     (sequencer.c:2548-2556), a menu parameter on RECORDING_PAGE
 *     (menuPages.h:481) - not something a second turn of the same pot does,
 *     which is what gesture 4 below measures.
 *
 * tests/emu/test_arm_lock_pot_turn.c writes a lock into the step by hand,
 * because it reproduces the state the device was in on 2026-12-08 - and that
 * state was residue from the session before, restored out of /tmp/tmp.pat at
 * every boot. With the card reset, the step is lock-free, and then
 * buttonHandler_armTimerActionStep() does nothing at all: both of its blocks
 * are guarded by `armedStep->paramNNr != NO_AUTOMATION`
 * (buttonHandler.c:201,211, both live). No preview, no original saved, no
 * restore armed.
 *
 * So the defect is not reachable with one gesture. It takes two: the first
 * creates the lock, the second arms a step that has one. Any device procedure
 * that asks for a single hold-and-turn on a clean project is testing nothing,
 * which is worth having in a test rather than in a comment - the last two
 * attempts on #13 each cost a session.
 *
 * Nothing here assumes which id moves. The whole of activeParameters[] is
 * snapshotted at six points and every id that differs is printed, because the
 * defect's signature is a write to the WRONG id and a test keyed on the right
 * one cannot see it.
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
#include "menu/menu.h"
#include "Parameters.h"

#define VOICE      0     /* DRUM 1 */
#define STEP       3     /* step button 4 */
#define COARSE1_CC 9     /* PAR_COARSE1's CC number; the id is one less */
#define PAR_TARGET (COARSE1_CC - 1)

#define NO_AUTO    255

static uint8_t s_clean[NUM_PARAMS];   /* before the first gesture */
static uint8_t s_armed1[NUM_PARAMS];  /* armed, inside the first */
static uint8_t s_pot1[NUM_PARAMS];    /* pot turned, inside the first */
static uint8_t s_g1[NUM_PARAMS];      /* after it */
static uint8_t s_pre2[NUM_PARAMS];    /* before the second */
static uint8_t s_armed2[NUM_PARAMS];  /* armed, inside the second */
static uint8_t s_pot2[NUM_PARAMS];    /* pot turned, inside the second */
static uint8_t s_g2[NUM_PARAMS];      /* after it */
static uint8_t s_pre3[NUM_PARAMS];    /* before the third */
static uint8_t s_armed3[NUM_PARAMS];  /* armed, inside the third */
static uint8_t s_g3[NUM_PARAMS];      /* after it */
static uint8_t s_pre4[NUM_PARAMS];    /* before the fourth */
static uint8_t s_armed4[NUM_PARAMS];  /* armed, inside the fourth */
static uint8_t s_g4[NUM_PARAMS];      /* after it */

static int report(const char *what, const uint8_t *a, const uint8_t *b)
{
	int n = 0;
	printf("  %s:\n", what);
	for (int i = 0; i < NUM_PARAMS; i++)
		if (a[i] != b[i]) {
			printf("      id %-4d  %3u -> %3u%s\n", i, a[i], b[i],
			       i == PAR_TARGET ? "   <- the id the lock names"
			                       : "   <- NOT the id the lock names");
			n++;
		}
	if (!n) puts("      nothing moved");
	return n;
}

static void slots(const char *what, const Step *st)
{
	printf("  %-30s p1 (dest %3u, val %3u)   p2 (dest %3u, val %3u)\n",
	       what, st->param1Nr, st->param1Val, st->param2Nr, st->param2Val);
}

/* hold step button 4 past BUTTON_TIMEOUT, turn pot 1, release */
static void gesture(int degrees, uint8_t *armed, uint8_t *potted)
{
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);              /* BUTTON_TIMEOUT = 500 ms */
	if (armed) memcpy(armed, activeParameters, NUM_PARAMS);
	lxr_pot_turn(0, degrees);
	lxr_idle_blocks(600);
	if (potted) memcpy(potted, activeParameters, NUM_PARAMS);
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(600);
}

int main(void)
{
	int failures = 0;

	if (lxr_init(1, 128) != 0) { puts("FAIL - did not boot"); return 2; }
	lxr_idle_blocks(400);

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

	/* 0. The precondition, read rather than assumed: this is the state the
	      reference project of #80 gives, and the whole point of #143 is that a
	      session must start from it. */
	slots("as booted:", st);
	if (st->param1Nr != NO_AUTO || st->param2Nr != NO_AUTO) {
		printf("FAIL - the step already carries a lock (p1 %u, p2 %u); this test "
		       "is about a clean one\n", st->param1Nr, st->param2Nr);
		return 2;
	}
	memcpy(s_clean, activeParameters, NUM_PARAMS);

	/* ---- first gesture: there is nothing to preview or restore ---------- */
	puts("\n--- gesture 1, on a step with no lock ---");
	gesture(120, s_armed1, s_pot1);
	memcpy(s_g1, activeParameters, NUM_PARAMS);
	slots("after gesture 1:", st);
	report("the arm, against as booted", s_clean, s_armed1);
	report("the pot turn, against the arm", s_armed1, s_pot1);
	report("the release, against the pot turn", s_pot1, s_g1);
	report("NET: gesture 1 as a whole", s_clean, s_g1);
	printf("\n  id %d: %u booted, %u armed, %u after the pot, %u after the release\n\n",
	       PAR_TARGET, s_clean[PAR_TARGET], s_armed1[PAR_TARGET],
	       s_pot1[PAR_TARGET], s_g1[PAR_TARGET]);

	/* 1. It has to have recorded a lock, or the second gesture has nothing to
	      arm and the rest of this test is vacuous. */
	if (st->param1Nr == NO_AUTO && st->param2Nr == NO_AUTO) {
		puts("FAIL - gesture 1 recorded no lock: the pot reached nothing");
		return 2;
	}
	/* 2. and its destination has to be the CC of the parameter the page edits */
	if (st->param1Nr != COARSE1_CC) {
		printf("FAIL - slot 1's destination is %u, expected %d (PAR_COARSE1's "
		       "CC)\n", st->param1Nr, COARSE1_CC);
		failures++;
	}
	/* 3. The positive control for gesture 1 is the lock, not the edit buffer.
	      With no lock in front of it the arm previews nothing, so the printout
	      above is the measurement of what a first hold-and-turn does to the
	      buffer - and it is what makes a one-gesture procedure unable to tell
	      the two firmwares apart. */

	/* ---- second gesture: now the arm has a lock in front of it ---------- */
	puts("\n--- gesture 2, on the step gesture 1 locked ---");
	memcpy(s_pre2, activeParameters, NUM_PARAMS);
	const uint8_t locked_val = st->param1Val;
	gesture(-60, s_armed2, s_pot2);
	memcpy(s_g2, activeParameters, NUM_PARAMS);
	slots("after gesture 2:", st);

	report("the arm, against before gesture 2", s_pre2, s_armed2);
	report("the pot turn, against the arm", s_armed2, s_pot2);
	report("the release, against the pot turn", s_pot2, s_g2);
	int net = report("NET: gesture 2 as a whole", s_pre2, s_g2);

	printf("\n  id %d (PAR_COARSE1, the id the lock names): %u before gesture 2, "
	       "%u armed, %u after the pot, %u after the release\n",
	       PAR_TARGET, s_pre2[PAR_TARGET], s_armed2[PAR_TARGET],
	       s_pot2[PAR_TARGET], s_g2[PAR_TARGET]);
	printf("  the lock gesture 1 left held value %u\n\n", locked_val);

	/* 4. The arm previews the lock: it writes the locked value into the id the
	      lock names, and nowhere else. */
	if (s_armed2[PAR_TARGET] != locked_val) {
		printf("FAIL - the arm put %u into id %d, the lock holds %u\n",
		       s_armed2[PAR_TARGET], PAR_TARGET, locked_val);
		failures++;
	}

	/* 5. Positive control: the edit buffer follows the pot while the step is
	      held, which is how the value being locked is visible.
	      CortexParser.c:456-459 suppresses midiParser_ccHandler(), so the sound
	      engine does not take the value; the buffer still moves. */
	if (s_pot2[PAR_TARGET] == s_armed2[PAR_TARGET]) {
		printf("FAIL - id %d did not follow the pot while the step was held "
		       "(still %u): the gesture reached nothing\n",
		       PAR_TARGET, s_pot2[PAR_TARGET]);
		failures++;
	}

	/* 6. The defect. The release has to put back the value the arm found, at
	      the id the lock names - and touch nothing else. A restore that indexes
	      activeParameters[] with the CC number instead of the id writes one
	      place too high, so the net change is at the wrong id and the right one
	      keeps the pot's value. */
	if (s_g2[PAR_TARGET] != s_pre2[PAR_TARGET]) {
		printf("FAIL - id %d is %u after gesture 2, it was %u before: the "
		       "release did not restore the parameter the lock names\n",
		       PAR_TARGET, s_g2[PAR_TARGET], s_pre2[PAR_TARGET]);
		failures++;
	}
	if (net) {
		puts("FAIL - gesture 2 changed the edit buffer; the ids above say where");
		failures++;
	}

	/* ---- third gesture: arm and release, no pot ------------------------
	   This is the one that separates the two firmwares, and gestures 1 and 2
	   do not. menu_parseKnobValue() writes buttonHandler_originalParameter[]
	   itself, with a parameter id (menu.c:4254,4266,4306,4336), and it runs
	   AFTER the arm - so whenever a pot is turned on the locked parameter it
	   overwrites whatever the arm put there, right or wrong. Touch no pot and
	   the arm's value is the one the release uses. */
	puts("\n--- gesture 3, arm and release with no pot turn ---");
	memcpy(s_pre3, activeParameters, NUM_PARAMS);
	const uint8_t locked3 = st->param1Val;
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);
	memcpy(s_armed3, activeParameters, NUM_PARAMS);
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(600);
	memcpy(s_g3, activeParameters, NUM_PARAMS);
	slots("after gesture 3:", st);

	report("the arm, against before gesture 3", s_pre3, s_armed3);
	report("the release, against the arm", s_armed3, s_g3);
	int net3 = report("NET: gesture 3 as a whole", s_pre3, s_g3);
	printf("\n  id %d (the id the lock names): %u before, %u armed, %u after\n",
	       PAR_TARGET, s_pre3[PAR_TARGET], s_armed3[PAR_TARGET], s_g3[PAR_TARGET]);
	printf("  id %d (one higher, the CC number read as an id): %u before, "
	       "%u armed, %u after\n", PAR_TARGET + 1, s_pre3[PAR_TARGET + 1],
	       s_armed3[PAR_TARGET + 1], s_g3[PAR_TARGET + 1]);
	printf("  the lock holds %u\n\n", locked3);

	/* 7. the arm still has to preview into the id the lock names */
	if (s_armed3[PAR_TARGET] != locked3) {
		printf("FAIL - the arm put %u into id %d, the lock holds %u\n",
		       s_armed3[PAR_TARGET], PAR_TARGET, locked3);
		failures++;
	}
	/* 8. and the release has to undo exactly that, at that id and nowhere
	      else. A restore that indexes activeParameters[] with the lock's CC
	      number writes one place too high: the parameter the lock names keeps
	      the previewed value for good, and a parameter nobody touched takes
	      the value it should have got back. */
	if (net3) {
		puts("FAIL - gesture 3 changed the edit buffer; the ids above say where");
		failures++;
	}

	/* ---- fourth gesture: two pot turns on one held step ----------------
	   This is the one that fills both slots with the same destination, which
	   is the state the device's pattern was in on 2026-12-09: track 0 step 3
	   with p1 (dest 9, val 108) and p2 (dest 9, val 61). The two originals are
	   then a stack, and unwinding them in order puts slot 1's value back into
	   the live parameter for good. */
	puts("\n--- gesture 4, two pot turns on one held step ---");
	memcpy(s_pre4, activeParameters, NUM_PARAMS);
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);
	memcpy(s_armed4, activeParameters, NUM_PARAMS);
	lxr_pot_turn(0, 100);
	lxr_idle_blocks(600);
	slots("after the first turn:", st);
	lxr_pot_turn(0, -140);
	lxr_idle_blocks(600);
	slots("after the second turn:", st);
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(600);
	memcpy(s_g4, activeParameters, NUM_PARAMS);
	slots("after gesture 4:", st);

	report("the arm, against before gesture 4", s_pre4, s_armed4);
	int net4 = report("NET: gesture 4 as a whole", s_pre4, s_g4);
	printf("\n  id %d: %u before gesture 4, %u armed, %u after the release\n",
	       PAR_TARGET, s_pre4[PAR_TARGET], s_armed4[PAR_TARGET], s_g4[PAR_TARGET]);
	printf("  slots now: p1 (dest %u, val %u)  p2 (dest %u, val %u)\n\n",
	       st->param1Nr, st->param1Val, st->param2Nr, st->param2Val);

	/* 9. The second turn has to land in the second slot, or this gesture is
	      not the collision case and the check below proves nothing. */
	if (st->param2Nr == NO_AUTO) {
		puts("NOTE - as expected, the second turn overwrote slot 1 rather than "
		     "filling slot 2: which slot a turn writes is seq_activeAutomTrack "
		     "(sequencer.c:2548-2556), not an allocation, so the two-slot "
		     "collision needs PAR_AUTOM_TRACK changed between the two turns. "
		     "Check 10 below is therefore about the single-slot case.");
	}
	/* 10. and the release has to leave the edit buffer where it found it. */
	if (net4) {
		puts("FAIL - gesture 4 changed the edit buffer; the ids above say where");
		failures++;
	}

	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	return failures ? 1 : 0;
}
