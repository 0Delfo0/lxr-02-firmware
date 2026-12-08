/*
 * Host-side test for the mono (single DAC channel) path of the FX bus effects
 * that need the CMSIS saturating intrinsics: Distortion, Compressor, Ringmod
 * and both delays. Run with: make -C tests/host
 *
 * The FX send is an interleaved stereo buffer and the voice pan is applied on
 * the way into it (mixer.c:342), so a voice panned hard right exists only in
 * the odd samples. Every mono branch read the even sample alone, so that voice
 * was silent (issue #20). The fix sums the pair, saturating, which is what the
 * delay's own mono feed already did (Delay.c:288).
 *
 * The assertions are exact rather than approximate: with dryWet = 0 every one
 * of these effects mixes to its dry term alone, so a send that is zero on the
 * left and v on the right must come out as exactly v. Before the fix it came
 * out as 0.
 *
 * Reverb.c and Freeze.c have the same defect and are covered by test_reverb.c
 * and test_freeze.c, which link without the CMSIS shim. FxBus_process()'s own
 * FX_OFF branch is the seventh site; it is not reachable here because it pulls
 * in the whole bus, and test_reverb.c's test_off_is_fx_off() pins REVERB_OFF to
 * it byte for byte.
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <stdio.h>
#include <string.h>

#include "Soundengine/DSPAudio/FX/Distortion.h"
#include "Soundengine/DSPAudio/FX/Compressor.h"
#include "Soundengine/DSPAudio/FX/Ringmod.h"
#include "Soundengine/DSPAudio/FX/Delay.h"

static int failures;
static int checks;

#define CHECK(c, ...) do { \
		checks++; \
		if(!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		           printf(__VA_ARGS__); printf("\n"); } \
	} while(0)

#define BLOCK 64

/* The ringmod's carrier. Oscillator.c drags the wavetables, the RNG and the
   detune table in with it, and none of that decides whether the right half of
   the send is read, so the carrier is a constant here. Said plainly because a
   stand-in that the assertion depended on would be worthless: the dryWet = 0
   cases below do not use it at all, and the one wet case states the constant. */
#define CARRIER 16384
void calcNextOscSampleBlock(OscInfo* osc, int16_t* buf, const uint8_t size,
                            const float gain, const float pwm)
{
	(void)osc; (void)gain; (void)pwm;
	for(uint8_t i = 0; i < size; i++) buf[i] = CARRIER;
}
void osc_setFreq(OscInfo* osc) { (void)osc; }

/* in[] is zero on the left and `v` on the right: one voice panned hard right.
   out[] is the interleaved DAC buffer the effect adds into; mono writes the
   even samples and must leave the odd ones alone. */
static int16_t in[2 * BLOCK], out[2 * BLOCK];

static void send(int16_t left, int16_t right)
{
	for(int i = 0; i < BLOCK; i++) { in[2 * i] = left; in[2 * i + 1] = right; }
	memset(out, 0, sizeof(out));
}

// every even sample equals want, every odd sample still 0
static int evenIs(int16_t want)
{
	for(int i = 0; i < BLOCK; i++)
		if(out[2 * i] != want || out[2 * i + 1] != 0) return 0;
	return 1;
}

//---------------------------------------------------------------------------
static void test_distortion(void)
{
	static const char* name[3] = { "tube", "fold", "rat" };
	for(uint8_t type = DISTORTION_TUBE; type <= DISTORTION_RAT; type++)
	{
		MasterDistortion d;
		// right only, fully dry: the dry term is the whole output
		Distortion_init(&d);
		d.distortionType = type;
		Distortion_setDrive(&d, 0.f);
		send(0, 8000);
		Distortion_process(&d, in, out, NULL, BLOCK, 1, 0.f);
		CHECK(evenIs(8000), "distortion %s: right-only send reaches the output (got %d)",
		      name[type], out[0]);

		// positive control: left only must be unchanged by the fix
		Distortion_init(&d);
		d.distortionType = type;
		Distortion_setDrive(&d, 0.f);
		send(8000, 0);
		Distortion_process(&d, in, out, NULL, BLOCK, 1, 0.f);
		CHECK(evenIs(8000), "distortion %s: left-only send still reaches the output (got %d)",
		      name[type], out[0]);

		// centred: both halves are summed, so the level rises
		Distortion_init(&d);
		d.distortionType = type;
		Distortion_setDrive(&d, 0.f);
		send(5000, 5000);
		Distortion_process(&d, in, out, NULL, BLOCK, 1, 0.f);
		CHECK(evenIs(10000), "distortion %s: both halves are summed (got %d)",
		      name[type], out[0]);
	}
}

static void test_compressor(void)
{
	Compressor c;
	Compressor_init(&c);
	send(0, 8000);
	Compressor_process(&c, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "compressor: right-only send reaches the output (got %d)", out[0]);

	Compressor_init(&c);
	send(8000, 0);
	Compressor_process(&c, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "compressor: left-only send still reaches the output (got %d)", out[0]);

	/* The detector reads the same sum, which is the half of this defect a level
	   measurement would not show: before the fix a voice panned hard right did
	   not duck the others either. c.env rises only if the detector saw it. */
	Compressor_init(&c);
	Compressor_setTreshold(&c, 0.1f);
	Compressor_setRatio(&c, 4);
	send(0, 20000);
	for(int b = 0; b < 8; b++) Compressor_process(&c, in, out, NULL, BLOCK, 1, 1.f);
	CHECK(c.env > 0.0, "compressor: a right-only send drives the detector (env %f)", (double)c.env);
}

static void test_ringmod(void)
{
	Ringmod rm;
	Ringmod_init(&rm);
	send(0, 8000);
	Ringmod_process(&rm, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "ringmod: right-only send reaches the output (got %d)", out[0]);

	Ringmod_init(&rm);
	send(8000, 0);
	Ringmod_process(&rm, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "ringmod: left-only send still reaches the output (got %d)", out[0]);

	// fully wet: the modulator input is the sum too. 8000 * 16384 >> 16 = 2000
	Ringmod_init(&rm);
	send(0, 8000);
	Ringmod_process(&rm, in, out, NULL, BLOCK, 1, 1.f);
	CHECK(evenIs(2000), "ringmod: right-only send reaches the modulator (got %d)", out[0]);
}

static void test_delay(void)
{
	Delay d;
	Delay_init(&d);
	d.delayType = DELAY_NORMAL;
	Delay_setFeedback(&d, 0.f);
	send(0, 8000);
	Delay_process(&d, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "delay: right-only send reaches the dry output (got %d)", out[0]);

	Delay_init(&d);
	d.delayType = DELAY_NORMAL;
	Delay_setFeedback(&d, 0.f);
	send(8000, 0);
	Delay_process(&d, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "delay: left-only send still reaches the dry output (got %d)", out[0]);

	Delay_init(&d);
	d.delayType = DELAY_PINGPONG;
	Delay_setFeedback(&d, 0.f);
	send(0, 8000);
	Delay_processPingPong(&d, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "ping-pong: right-only send reaches the dry output (got %d)", out[0]);

	Delay_init(&d);
	d.delayType = DELAY_PINGPONG;
	Delay_setFeedback(&d, 0.f);
	send(8000, 0);
	Delay_processPingPong(&d, in, out, NULL, BLOCK, 1, 0.f);
	CHECK(evenIs(8000), "ping-pong: left-only send still reaches the dry output (got %d)", out[0]);
}

/* Stereo must be untouched: the fix is in the mono branches only, so with two
   channels and dryWet = 0 both halves still arrive on their own side. */
static void test_stereo_unchanged(void)
{
	MasterDistortion d;
	Distortion_init(&d);
	d.distortionType = DISTORTION_TUBE;
	Distortion_setDrive(&d, 0.f);
	send(4000, 8000);
	Distortion_process(&d, in, out, NULL, BLOCK, 2, 0.f);
	int ok = 1;
	for(int i = 0; i < BLOCK; i++)
		if(out[2 * i] != 4000 || out[2 * i + 1] != 8000) ok = 0;
	CHECK(ok, "stereo keeps the halves apart (got %d / %d)", out[0], out[1]);
}

int main(void)
{
	test_distortion();
	test_compressor();
	test_ringmod();
	test_delay();
	test_stereo_unchanged();
	printf("test_fx_mono: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
