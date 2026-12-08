/*
 * #13, the half the device test could not explain: after the step is released,
 * does the disarm put the previewed parameter back?
 *
 * tests/emu/test_arm_lock_preview.c writes the locks straight into
 * seq_subStepPattern and its restore check passes. On the device, 2026-12-08,
 * the restore did not happen: PAR_FINE4 (15) was set to 30, arming step 4 on
 * SNARE made it 125, and releasing left it at 125. The one difference between
 * the two is how the lock got there - by gesture on the device, by assignment
 * in the test - so this test records the lock the way the panel does and then
 * repeats the arm/release.
 *
 * It prints, rather than asserts, the two things the device could not show:
 * what seq_recordAutomation() actually stored in param1Nr, and which index the
 * preview and the restore each touch. The assertions are only on what must be
 * true either way: the parameter the lock names is previewed while held, and
 * every parameter is back where it was after the release.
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

#define STEP      3            /* step button 4 -> step index 3 */
#define PRESET    47           /* a value PAR_COARSE4 does not hold by default */
#define PAR_COARSE4 14
#define PAR_FINE4   15

static uint8_t snap[NUM_PARAMS];

static void take(uint8_t *dst) { memcpy(dst, activeParameters, NUM_PARAMS); }

static int diff(const char *what, const uint8_t *a, const uint8_t *b)
{
	int n = 0;
	for (int i = 0; i < NUM_PARAMS; i++)
		if (a[i] != b[i]) {
			printf("    %s: par %-3d %3u -> %3u\n", what, i, a[i], b[i]);
			n++;
		}
	if (!n) printf("    %s: nothing changed\n", what);
	return n;
}

/* Hold the step past BUTTON_TIMEOUT so it arms, move pot 1, let go: that is
   how a parameter lock is recorded on the panel. */
static void record_lock(int degrees)
{
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);          /* > 500 ms, so the arm has happened */
	lxr_pot_turn(0, degrees);
	lxr_idle_blocks(400);
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(400);
}

/* Pressing the sub-page button that is already selected gives its SECOND
   screen, so going through another page first is what reliably lands on OSC's
   first one - coa fin wav pwm, where pot 1 is the coarse tune. Pressing
   BUT_SELECT1 alone put the first run on "ENG tmd" and the lock was recorded on
   whatever parameter sat under pot 1 there. */
static void osc_page(void)
{
	lxr_button(BUT_SELECT2, 1); lxr_idle_blocks(8);
	lxr_button(BUT_SELECT2, 0); lxr_idle_blocks(200);
	lxr_button(BUT_SELECT1, 1); lxr_idle_blocks(8);
	lxr_button(BUT_SELECT1, 0); lxr_idle_blocks(200);
	printf("  lcd: %s\n", lxr_get_lcd());
}

static void pick_voice(int but, const char *name, int voice)
{
	lxr_button(but, 1); lxr_idle_blocks(8);
	lxr_button(but, 0); lxr_idle_blocks(200);
	printf("  selected %s: menu_getActiveVoice() = %u (wanted %d)\n",
	       name, menu_getActiveVoice(), voice);
}

int main(void)
{
	int failures = 0;

	if (lxr_init(1, 128) != 0) { puts("FAIL - did not boot"); return 2; }
	lxr_idle_blocks(3000);          /* the splash has to clear, or the first
	                                   gesture lands on whatever page is up and
	                                   records a lock on another parameter */

	PatternSet *ps = get_seq_patternSet_p();
	const uint8_t pat = seq_activePattern;

	puts("-- 1. record a lock on DRUM 1 and a different one on SNARE, by gesture");
	pick_voice(BUT_VOICE_1, "DRUM 1", 0);
	osc_page();
	record_lock(-120);

	pick_voice(BUT_VOICE_4, "SNARE", 3);
	osc_page();
	record_lock(+100);

	const Step *d1 = &ps->seq_subStepPattern[pat][0][STEP];
	const Step *sn = &ps->seq_subStepPattern[pat][3][STEP];
	/* The lock goes into whichever of the two slots is free, so which one it
	   lands in is not something a test may assume. */
	const uint8_t sn_nr  = sn->param1Nr != NO_AUTOMATION ? sn->param1Nr  : sn->param2Nr;
	const uint8_t sn_val = sn->param1Nr != NO_AUTOMATION ? sn->param1Val : sn->param2Val;
	printf("\n  what seq_recordAutomation() stored:\n");
	printf("    DRUM 1 step %d: param1Nr %3u val %3u | param2Nr %3u val %3u\n",
	       STEP, d1->param1Nr, d1->param1Val, d1->param2Nr, d1->param2Val);
	printf("    SNARE  step %d: param1Nr %3u val %3u | param2Nr %3u val %3u\n",
	       STEP, sn->param1Nr, sn->param1Val, sn->param2Nr, sn->param2Val);
	printf("    PAR_COARSE4 is id %d, so CC %d; PAR_FINE4 is id %d\n",
	       PAR_COARSE4, PAR_COARSE4 + 1, PAR_FINE4);
	if (sn_nr == NO_AUTOMATION) {
		puts("\nFAIL - no lock was recorded on SNARE, so nothing below means anything");
		return 2;
	}

	puts("\n-- 2. put a known value under the lock's two candidate indices");
	lxr_set_param(PAR_COARSE4, PRESET);
	lxr_set_param(PAR_FINE4, PRESET + 1);
	printf("  par %d = %u, par %d = %u\n", PAR_COARSE4, activeParameters[PAR_COARSE4],
	       PAR_FINE4, activeParameters[PAR_FINE4]);
	/* DRUM 1's lock target gets a value its lock does not hold, or the
	   wrong-voice check below cannot fail. */
	const uint8_t d1_nr0 = d1->param1Nr != NO_AUTOMATION ? d1->param1Nr : d1->param2Nr;
	const uint8_t d1_val = d1->param1Nr != NO_AUTOMATION ? d1->param1Val : d1->param2Val;
	if (d1_nr0 != NO_AUTOMATION) {
		const uint8_t t = (uint8_t)(d1_nr0 && d1_nr0 < 128 ? d1_nr0 - 1 : d1_nr0);
		lxr_set_param(t, (uint8_t)(d1_val == 70 ? 71 : 70));
		printf("  DRUM 1's lock names id %u with value %u; par %u preset to %u so a "
		       "wrong-voice preview would show\n", t, d1_val, t, activeParameters[t]);
	}
	lxr_idle_blocks(200);

	static uint8_t at_rest[NUM_PARAMS], while_held[NUM_PARAMS], after[NUM_PARAMS];
	take(at_rest);

	puts("\n-- 3. arm the same step again and read while it is still held");
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);
	take(while_held);
	printf("  armed step: %d\n", buttonHandler_getArmedAutomationStep());
	diff("while held", at_rest, while_held);

	puts("\n-- 4. release, and read again");
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(800);
	take(after);
	const int moved = diff("after release vs at rest", at_rest, after);

	const uint8_t target = (uint8_t)(sn_nr && sn_nr < 128 ? sn_nr - 1 : sn_nr);
	printf("\n  the lock stores %u, which in CC numbering is parameter id %u\n",
	       sn_nr, target);
	if (while_held[target] != sn_val) {
		printf("FAIL - the preview did not write the lock's own parameter: par %u is %u, "
		       "not the lock value %u\n", target, while_held[target], sn_val);
		failures++;
	}

	/* The voice half, made assertable: DRUM 1 also has a lock on this step and
	   it must not be the one previewed. Before the voice fix it was. */
	const uint8_t d1_nr = d1->param1Nr != NO_AUTOMATION ? d1->param1Nr : d1->param2Nr;
	if (d1_nr != NO_AUTOMATION) {
		const uint8_t d1_target = (uint8_t)(d1_nr && d1_nr < 128 ? d1_nr - 1 : d1_nr);
		printf("  DRUM 1's lock on the same step names id %u; while held it read %u "
		       "(was %u)\n", d1_target, while_held[d1_target], at_rest[d1_target]);
		if (d1_target != target && while_held[d1_target] != at_rest[d1_target]) {
			printf("FAIL - par %u moved: the preview read voice 1's lock, not the "
			       "armed voice's\n", d1_target);
			failures++;
		}
	} else {
		puts("  NOTE DRUM 1 recorded no lock, so the voice half is covered only by the "
		     "diff above showing exactly one parameter moving");
	}
	if (moved) {
		printf("FAIL - the release left %d parameter(s) moved; the disarm must restore "
		       "every one it previewed\n", moved);
		failures++;
	}

	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	(void)snap;
	return failures ? 1 : 0;
}
