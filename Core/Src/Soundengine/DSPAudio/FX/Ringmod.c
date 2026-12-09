/*
 * Ringmod.c
 *
 *  Created on: 26.08.2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#include "Soundengine/DSPAudio/FX/Ringmod.h"

void Ringmod_init(Ringmod *rm)
{
	rm->freq = 0.5f;


	rm->osc.freq = 100;
	rm->osc.modNodeValue = 1;
	rm->osc.waveform = REC; //for testing init to tri,saw,rec
	rm->osc.fmMod = 0;
	rm->osc.midiFreq = 70<<8 | 64;
	rm->osc.pitchMod = 1.0f;
	osc_setFreq(&rm->osc);
}
void Ringmod_process(Ringmod *rm, int16_t *fxBuffer, int16_t* outL, int16_t* outR, uint16_t size,  uint8_t channels, float dryWet)
{
	int16_t buf[size];
	int32_t x;
	int32_t* stereoOut = (int32_t*)outL;

	calcNextOscSampleBlock(&rm->osc, buf, size, 1.f, 0.3f);

	if(channels==2)
	{
		for(uint8_t i=0;i<size;i++)
		{
			const uint8_t idx1 = i*2;
			const uint8_t idx2 = i*2+1;

			//TODO could probably be simd optimized
			int32_t val1 = ((int32_t)fxBuffer[idx1]) * buf[i];
			int32_t val2 = ((int32_t)fxBuffer[idx2]) * buf[i];
			//int32_t val2 = *outR * buf[i];


			int16_t wet =  val1>>16;
			int16_t wet2 =  val2>>16;
			//int16_t dw = fxBuffer[i] + __SSAT((wet - fxBuffer[i]) * dryWet,16);

			x = __PKHBT(fxBuffer[idx1] + __SSAT((wet - fxBuffer[idx1]) * dryWet,16), fxBuffer[idx2] + __SSAT((wet2 - fxBuffer[idx2]) * dryWet,16), 16);
			//LERP dryWet
			*stereoOut = __QADD16(*stereoOut, x);
			stereoOut++;
		}
	}
	else
	{
		for(uint8_t i=0;i<size;i++)
		{
			const uint8_t idx1 = i*2;
			/* One DAC channel: the send is interleaved stereo and the pan is
			   applied on the way in (mixer.c:342), so reading idx1 alone dropped
			   everything panned right and a voice panned hard right was silent.
			   Sum the pair, saturating, which is the idiom the delay's mono feed
			   already uses (Delay.c:288). */
			const int16_t monoIn = (int16_t)__QADD16(fxBuffer[idx1], fxBuffer[idx1+1]);
			int32_t val1 = ((int32_t)monoIn) * buf[i];

			//*outL = val1>>16;
			//*outR = val2>>16;

			/* The stereo branch above computes wet as the ringmod product alone.
			   Folding *outL into it here made the bus content arrive twice: with
			   dryWet at 1.0 the result was 2*(*outL) + product instead of
			   *outL + product, so the whole dry mix was doubled on this path and
			   the error scaled with dryWet (#19).  The dry reference is the summed
			   pair and not the even sample alone (#20), and val1 above is already
			   computed from it, so the two fixes compose here rather than choose. */
			const int16_t wet = (int16_t)(val1>>16);
			const int16_t dw = monoIn + __SSAT((wet - monoIn) * dryWet,16);
			*outL = __QADD16(*outL, dw);
			outL += 2;
		}
	}
}
void Ringmod_setFreq(Ringmod *rm, float f)
{
	rm->osc.freq = f*880.f;
	osc_setFreq(&rm->osc);
}
void Ringmod_setWave(Ringmod *rm, uint8_t w)
{
	rm->osc.waveform = w;
}

void Ringmod_resetPhase(Ringmod* rm)
{
	if(rm->osc.waveform == SINE)
		rm->osc.phase = 1024 + ( (0x3ff<<20) - 1024);//voiceArray[voiceNr].osc.startPhase ;
	else //if(rm->osc.waveform > SINE && rm->osc.waveform <= REC)
		rm->osc.phase = (0xff<<22);

}

