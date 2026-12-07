/*
 * Can a step automation destination name the FX dry/wet mix?
 *
 * Requested upstream by IohannRabeson in erica-synths/lxr-desktop-app#4 and
 * filed here as #44: the effects' dry/wet cannot be modulated. The reason is
 * one missing row - PAR_FX_P1 to P4 are in modTargets[] for every voice,
 * PAR_FX_DRY_WET is not - so no destination selector could name it, even
 * though the parameter itself is an ordinary sound parameter with a working
 * CC handler.
 *
 * What a tester sees without the fix: turning the encoder on AutDst to its
 * top stops at Fx / Param 4. With it, one click further reaches Fx / Dry/Wet.
 *
 * The entry is appended at index 229, after voice 6's range ends at 228, so
 * it belongs to no voice - the same place PAR_VOICE_DECIMATION_ALL sits at
 * index 1. Appending is forced rather than chosen: PAR_VEL_DEST_n and
 * PAR_TARGET_LFO n store an index into this array and are saved in .snd kit
 * files, so inserting one anywhere earlier would change what every existing
 * kit modulates. Part 4 is that regression check.
 *
 * Part 5 is the invariant the whole feature rests on and that no comment in
 * the firmware states: autoNode_updateValue() applies a lock by synthesising
 * a CC2 message whose number is destination - 128, so CC2_FX_AMOUNT has to be
 * exactly PAR_FX_DRY_WET - 128 or the lock would land on another parameter.
 *
 * Copyright (C) 2026 LXR-02 Emu contributors
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include "lxr_api.h"
#include "Parameters.h"
#include "menu/menu.h"
#include "menu/CcNr2Text.h"
#include "Soundengine/MIDI/MidiMessages.h"
#include "Soundengine/DSPAudio/automationNode.h"
#include "Soundengine/FxBus.h"
#include "buttonHandler.h"
#include "Soundengine/Sequencer/sequencer.h"
#include "frontPanelParser_ui.h"

static int fails;

static void expect(int cond, const char *what, long got, long want)
{
	if (cond) {
		printf("   ok    %-54s %ld\n", what, got);
	} else {
		printf("   FAIL  %-54s %ld, expected %ld\n", what, got, want);
		fails++;
	}
}

static void expectf(float got, float want, const char *what)
{
	const int ok = fabsf(got - want) < 1e-6f;
	if (ok)
		printf("   ok    %-54s %.4f\n", what, (double)got);
	else {
		printf("   FAIL  %-54s %.4f, expected %.4f\n", what, (double)got, (double)want);
		fails++;
	}
}

int main(void)
{
	if (lxr_init(1, 128) != 0) { printf("boot failed\n"); return 2; }
	lxr_idle_blocks(3000);

	const uint8_t nmt = getNumModTargets();
	const uint8_t last = (uint8_t)(nmt - 1);

	printf("1. the table has one more row, and it is the dry/wet\n");
	expect(nmt == 230, "getNumModTargets()", nmt, 230);
	expect(pgm_read_word(&modTargets[last].param) == PAR_FX_DRY_WET,
	       "modTargets[nmt-1].param == PAR_FX_DRY_WET",
	       pgm_read_word(&modTargets[last].param), PAR_FX_DRY_WET);

	printf("\n2. it belongs to no voice, so the gap map is untouched\n");
	expect(voiceFromModTargValue(last) == 0, "voiceFromModTargValue(229)",
	       voiceFromModTargValue(last), 0);
	expect(getModTargetGapIndex(last) == 0xFF, "getModTargetGapIndex(229)",
	       getModTargetGapIndex(last), 0xFF);
	/* index 1 is the precedent this follows */
	expect(voiceFromModTargValue(1) == 0, "voiceFromModTargValue(1), the precedent",
	       voiceFromModTargValue(1), 0);

	printf("\n3. the reverse lookup finds it\n");
	expect(paramToModTarget[PAR_FX_DRY_WET] == last,
	       "paramToModTarget[PAR_FX_DRY_WET]", paramToModTarget[PAR_FX_DRY_WET], last);

	printf("\n4. no existing index moved: saved kits keep their meaning\n");
	expect(pgm_read_word(&modTargets[0].param) == PAR_NONE, "modTargets[0] is still off",
	       pgm_read_word(&modTargets[0].param), PAR_NONE);
	expect(pgm_read_word(&modTargets[1].param) == PAR_VOICE_DECIMATION_ALL,
	       "modTargets[1] is still sample rate (all)",
	       pgm_read_word(&modTargets[1].param), PAR_VOICE_DECIMATION_ALL);
	expect(pgm_read_word(&modTargets[2].param) == PAR_COARSE1,
	       "modTargets[2] is still voice 1 coarse",
	       pgm_read_word(&modTargets[2].param), PAR_COARSE1);
	expect(pgm_read_word(&modTargets[36].param) == PAR_FX_P1,
	       "modTargets[36] is still FX Param 1",
	       pgm_read_word(&modTargets[36].param), PAR_FX_P1);
	expect(pgm_read_word(&modTargets[228].param) == PAR_FX_P4,
	       "modTargets[228] is still FX Param 4",
	       pgm_read_word(&modTargets[228].param), PAR_FX_P4);
	const uint8_t starts[6] = { 2, 40, 78, 116, 153, 191 };
	const uint8_t ends[6]   = { 39, 77, 115, 152, 190, 228 };
	for (int v = 0; v < 6; v++) {
		char b[64];
		snprintf(b, sizeof b, "voice %d range still %u..%u", v + 1, starts[v], ends[v]);
		expect(pgm_read_byte(&modTargetVoiceOffsets[v].start) == starts[v] &&
		       pgm_read_byte(&modTargetVoiceOffsets[v].end) == ends[v], b,
		       pgm_read_byte(&modTargetVoiceOffsets[v].start), starts[v]);
	}

	printf("\n5. the lock reaches the DSP, through the CC the automation synthesises\n");
	expect(CC2_FX_AMOUNT == PAR_FX_DRY_WET - 128,
	       "CC2_FX_AMOUNT == PAR_FX_DRY_WET - 128", CC2_FX_AMOUNT, PAR_FX_DRY_WET - 128);

	AutomationNode node;
	autoNode_init(&node);
	autoNode_setDestination(&node, PAR_FX_DRY_WET);
	fxBus.dryWet = -1.f;
	autoNode_updateValue(&node, 100);
	expectf(fxBus.dryWet, 1.0f, "lock value 100 -> fxBus.dryWet");
	autoNode_updateValue(&node, 0);
	expectf(fxBus.dryWet, 0.0f, "lock value 0 -> fxBus.dryWet");
	autoNode_updateValue(&node, 50);
	expectf(fxBus.dryWet, 0.5f, "lock value 50 -> fxBus.dryWet");

	printf("\n6. the panel can name a dry/wet lock instead of calling it off\n");
	/* The lock itself never needed this change and the sound is NOT the
	   observable. The Cortex stores the parameter number raw -
	   CortexParser.c:475 calls seq_recordAutomation() with data1 + 128, which
	   is 236 for a d/w pot or an incoming CC2 108 - so a step can already hold
	   a real dry/wet lock and the effect level already changes on it. What the
	   panel could not do is name it: paramToModTarget[236] was 0, index 0 is
	   PAR_NONE, and menu.c:1657 prints "off" for that. A step would hold a
	   lock the destination display denied.

	   Where the lock can be set from matters for the device procedure, and it
	   is not where I first assumed. buttonHandler.c:1189 starts the hold timer
	   only in SELECT_MODE_VOICE with no modifier held, and SHIFT + FX sets
	   SELECT_MODE_FX (buttonHandler.c, case SEQ_FX), so holding a step while
	   the FX page is shown arms nothing - the first version of this part did
	   exactly that and the test refused to pass it. The routes that do work
	   are the dst parameter on the Seq page's second screen (PAR_P1_DEST,
	   DTYPE_AUTOM_TARGET, which this change extends) and an incoming CC2 108
	   while recording (MidiParser.c:1927). */
	seq_patternSet.seq_subStepPattern[0][0][0].param1Nr  = PAR_FX_DRY_WET;
	seq_patternSet.seq_subStepPattern[0][0][0].param1Val = 100;
	activeParameters[PAR_P1_DEST] = 0;
	frontPanel_sendData(SEQ_CC, SEQ_REQUEST_STEP_PARAMS, 0);
	lxr_idle_blocks(50);
	expect(activeParameters[PAR_P1_DEST] == last,
	       "PAR_P1_DEST after the panel reads the step back",
	       activeParameters[PAR_P1_DEST], last);
	expect(pgm_read_word(&modTargets[activeParameters[PAR_P1_DEST]].param) != PAR_NONE,
	       "and it is not PAR_NONE, which displays as \"off\"",
	       pgm_read_word(&modTargets[activeParameters[PAR_P1_DEST]].param), PAR_FX_DRY_WET);

	printf("\n%s: %d check(s) failed\n", fails ? "FAILED" : "PASSED", fails);
	return fails ? 1 : 0;
}
