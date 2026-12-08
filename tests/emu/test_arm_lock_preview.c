/*
 * When a step is armed, whose lock does the preview show, and on which
 * parameter? (#13, review item U-B2)
 *
 * Holding a step button for BUTTON_TIMEOUT arms it for automation, and
 * buttonHandler_armTimerActionStep() previews the step's locks by writing
 * their values into activeParameters, remembering the originals so the disarm
 * can put them back. Two things about those twenty-five lines
 * (buttonHandler.c:144-165):
 *
 *   - the step is read from seq_subStepPattern[pattern][0][stepNr] - voice
 *     **0**, hardcoded - while the line immediately above sends the panel
 *     menu_getActiveVoice(). So arming a step on voice 4 previews voice 1's
 *     lock;
 *   - the empty slot was tested as 254 rather than as NO_AUTOMATION, which is
 *     the same test written with a magic number. The "- 1" beside it is NOT a
 *     bug: param1Nr holds the CC number the parameter arrived as, and
 *     activeParameters[] is indexed by id. Removing it moved the preview one
 *     parameter ABOVE the lock's own target, which is what the device measured
 *     on 2026-12-08 and what tests/emu/test_arm_lock_restore.c reproduces.
 *
 * The review described neither: it said the lock slots are never freed and run
 * out. They are freed - buttonHandler_disarmTimerActionStep() clears
 * resetLock1 and resetLock2 on the only path through it
 * (buttonHandler.c:241,271) - so that half of U-B2 is not present here.
 *
 * The preview is only visible while the button is held: the release calls
 * buttonHandler_TimerActionOccured(), which disarms and restores. So the
 * reading is taken mid-gesture, and the restore is checked afterwards.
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

#define VOICE      3        /* the voice whose lock must be previewed */
#define STEP       3        /* step button 4 -> step index 3 */

/* A step stores the number the parameter ARRIVED as, which for a sound
   parameter 0..126 is CC id+1 (docs/params.json, midi_rules.cc). So a lock
   written here as CC_VOICE names parameter id CC_VOICE-1, and that is the one
   the preview has to move. This file used to assert the opposite - that the
   stored number was the id - which is the belief the first attempt at the #13
   fix was built on and which the device measurement refuted on 2026-12-08. */
#define CC_VOICE   21       /* the lock on VOICE, as stored */
#define PAR_VOICE  (CC_VOICE - 1)
#define VAL_VOICE  100
#define CC_ZERO    31       /* a different lock on voice 0, same step */
#define PAR_ZERO   (CC_ZERO - 1)
#define VAL_ZERO   50

int main(void)
{
	int failures = 0;

	if (lxr_init(1, 128) != 0) { puts("FAIL - did not boot"); return 2; }
	lxr_idle_blocks(400);

	PatternSet *ps = get_seq_patternSet_p();
	const uint8_t pat = seq_activePattern;

	/* both steps carry a lock, on different parameters with different values,
	   so the readout names which one was used */
	Step *sv = &ps->seq_subStepPattern[pat][VOICE][STEP];
	Step *s0 = &ps->seq_subStepPattern[pat][0][STEP];
	sv->param1Nr = CC_VOICE; sv->param1Val = VAL_VOICE;
	sv->param2Nr = NO_AUTOMATION;
	s0->param1Nr = CC_ZERO;  s0->param1Val = VAL_ZERO;
	s0->param2Nr = NO_AUTOMATION;

	/* pick the voice, in voice mode, the way the panel does */
	lxr_button(BUT_VOICE_4, 1); lxr_idle_blocks(8);
	lxr_button(BUT_VOICE_4, 0); lxr_idle_blocks(200);
	printf("active voice %u (expected %d)\n", menu_getActiveVoice(), VOICE);
	if (menu_getActiveVoice() != VOICE) {
		puts("FAIL - could not select the voice; nothing below means anything");
		return 2;
	}

	const uint8_t b_voice   = activeParameters[PAR_VOICE];
	const uint8_t b_voiceM1 = activeParameters[CC_VOICE];
	const uint8_t b_zero    = activeParameters[PAR_ZERO];
	const uint8_t b_zeroM1  = activeParameters[CC_ZERO];

	/* hold the step past BUTTON_TIMEOUT (2000 ticks of 250 us = 500 ms) and
	   read while it is still down */
	lxr_button(BUT_SEQ4, 1);
	lxr_idle_blocks(4000);
	const uint8_t a_voice   = activeParameters[PAR_VOICE];
	const uint8_t a_voiceM1 = activeParameters[CC_VOICE];
	const uint8_t a_zero    = activeParameters[PAR_ZERO];
	const uint8_t a_zeroM1  = activeParameters[CC_ZERO];
	lxr_button(BUT_SEQ4, 0);
	lxr_idle_blocks(400);

	printf("\n                        before  while armed   expected while armed\n");
	printf("  par %-3d (voice %d lock) %4u    %4u          %u\n",
	       PAR_VOICE, VOICE, b_voice, a_voice, VAL_VOICE);
	printf("  par %-3d                %4u    %4u          %u (unchanged)\n",
	       CC_VOICE, b_voiceM1, a_voiceM1, b_voiceM1);
	printf("  par %-3d (voice 1 lock) %4u    %4u          %u (unchanged)\n",
	       PAR_ZERO, b_zero, a_zero, b_zero);
	printf("  par %-3d                %4u    %4u          %u (unchanged)\n",
	       CC_ZERO, b_zeroM1, a_zeroM1, b_zeroM1);

	if (a_voice != VAL_VOICE) {
		printf("\nFAIL - the armed voice's own lock was not previewed: par %d is %u, not %u\n",
		       PAR_VOICE, a_voice, VAL_VOICE);
		failures++;
	}
	if (a_zeroM1 != b_zeroM1) {
		printf("FAIL - par %d changed to %u: that is voice 1's lock value %u written one "
		       "parameter below voice 1's own lock target\n",
		       CC_ZERO, a_zeroM1, VAL_ZERO);
		failures++;
	}
	if (a_voiceM1 != b_voiceM1) {
		printf("FAIL - par %d changed to %u: the parameter above the lock's target: the CC number used as an id\n",
		       CC_VOICE, a_voiceM1);
		failures++;
	}
	if (a_zero != b_zero) {
		printf("FAIL - par %d changed to %u: voice 1's lock was previewed\n",
		       PAR_ZERO, a_zero);
		failures++;
	}

	/* The restore, which is the half of U-B2 that is not broken: everything
	   must be back where it was. */
	printf("\n  after the release: par %d = %u (was %u), par %d = %u (was %u)\n",
	       PAR_VOICE, activeParameters[PAR_VOICE], b_voice,
	       CC_ZERO, activeParameters[CC_ZERO], b_zeroM1);
	if (activeParameters[PAR_VOICE] != b_voice || activeParameters[CC_ZERO] != b_zeroM1) {
		puts("FAIL - the disarm did not put the originals back");
		failures++;
	}

	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	return failures ? 1 : 0;
}
