/*
 * Delay.c
 *
 *  Created on: 30.08.2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#include "Soundengine/DSPAudio/FX/Delay.h"

void Delay_init(Delay* d)
{


	d->pendingDelayTime = 0.f;
	d->timePending = 0;
	d->oldRead = d->newRead = 0;
	d->fracReadNew = d->fracReadOld = 0;
	d->write = FX_BUFFER_SIZE/20-10;

	d->feedback = 0.7f;
	//lp.setFreq(1);
	//d->rateFilter.setFreq(CALC_FILTER_FREQ(5000));

	//lpShaper.setShape(0.9f);
	//hpShaper.setShape(-0.9f);
	d->interpStep = d->interpValue = 0;

	initOnePole(&d->tone);
	initOnePole(&d->tone2);
}

float interpolate_s16(float a, float b, float x)
{
	return a*(1-x) + b*x;
}

/* Arm the crossfade when the delay type changes.

   The delay already owns a crossfade: Delay_setDelayTime() sets interpValue to
   1 and interpStep to one over 10 ms of samples, and both process functions
   then mix the old and the new read position until it reaches zero. That is why
   changing the delay *time* is smooth.

   Changing the *type* never went through it. delayType is written directly -
   MidiParser.c on the MIDI path, and parameterArray[PAR_FX_DELAY_TYPE] holds a
   pointer to the field for the panel and for modulation - so there is no setter
   to hook. The read position then moves between the halves of FX_BUFFER
   between two consecutive samples, which is a step in the waveform: measured on
   the device as +55 to +63 dB of sample-to-sample discontinuity in about half
   the switches to ping-pong (#116).

   Comparing the field with the type the last call saw catches every writer,
   which is the shape FxBus_process() already uses for fxType and lastFxType. */
static void Delay_armTypeChange(Delay* d)
{
	if(d->delayType == d->lastDelayType)
		return;
	d->lastDelayType = d->delayType;
	d->interpValue = 1.f;
	d->interpStep  = 1.0f / (REAL_FS * 0.01f);	/* 10 ms, as the time change uses */
}

void Delay_calcBufferPingPong(Delay* d, uint8_t bufferIdx)
{
	const uint32_t halfsize = FX_BUFFER_SIZE>>1;

	if(bufferIdx==0)
	{
		//calc with read pointer 0
		uint32_t pos2 = d->oldRead+1;
		pos2 = pos2 & (halfsize);
		d->tmpBuffer[0] = interpolate_s16((float)FX_BUFFER[d->oldRead], (float)FX_BUFFER[pos2],d->fracReadOld)*32767.f ;
		d->tmpBuffer2[0] = interpolate_s16((float)FX_BUFFER[halfsize + d->oldRead], (float)FX_BUFFER[halfsize + pos2],d->fracReadOld)*32767.f ;
		d->oldRead++;
		d->oldRead = d->oldRead & (halfsize);
	} else
	{
		//calc with read pointetr 2
		uint32_t pos2 = d->newRead+1;
		pos2 = pos2 & (halfsize);
		d->tmpBuffer[1] = interpolate_s16((float)FX_BUFFER[d->newRead], (float)FX_BUFFER[pos2],d->fracReadNew)*32767.f;
		d->tmpBuffer2[1] = interpolate_s16((float)FX_BUFFER[halfsize + d->newRead], (float)FX_BUFFER[halfsize + pos2],d->fracReadNew)*32767.f;
		d->newRead++;
		d->newRead = d->newRead & (halfsize);
	}

}

void Delay_calcBuffer(Delay* d, uint8_t bufferIdx)
{
	if(bufferIdx==0)
	{
		//calc with read pointer 0
		uint32_t pos2 = d->oldRead+1;
		pos2 = pos2 & (FX_BUFFER_SIZE);
		d->tmpBuffer[0] = interpolate_s16((float)FX_BUFFER[d->oldRead], (float)FX_BUFFER[pos2],d->fracReadOld)*32767.f ;
		d->oldRead++;
		d->oldRead = d->oldRead & (FX_BUFFER_SIZE);
	} else
	{
		//calc with read pointetr 2
		uint32_t pos2 = d->newRead+1;
		pos2 = pos2 & (FX_BUFFER_SIZE);
		d->tmpBuffer[1] = interpolate_s16((float)FX_BUFFER[d->newRead], (float)FX_BUFFER[pos2],d->fracReadNew)*32767.f ;;
		d->newRead++;
		d->newRead = d->newRead & (FX_BUFFER_SIZE);
	}
}


void Delay_processPingPong(Delay *d, int16_t *fxBuffer,int16_t* outL, int16_t* outR, uint16_t size,  uint8_t channels, float dryWet)
{
	Delay_armTypeChange(d);
	/* Each ping-pong line owns half of FX_BUFFER, and the right line is
	   addressed as (FX_BUFFER_SIZE>>1) + pointer. The plain delay keeps the
	   same pointers anywhere in the whole buffer - Delay_process() masks
	   d->write with FX_BUFFER_SIZE, not with half of it - so after a switch
	   from it the right line reads and writes past the end of the array until
	   the pointers happen to wrap. FX_BUFFER lives in DTCM, so the store lands
	   on whatever the linker put next.
	     Clamping on entry is a no-op whenever the pointers are already inside,
	   which is every block but the first after a mode change. */
	d->oldRead	&= FX_BUFFER_SIZE>>1;
	d->newRead	&= FX_BUFFER_SIZE>>1;
	d->write	&= FX_BUFFER_SIZE>>1;

	int32_t x;
	int32_t* stereoOut = (int32_t*)outL;

	for(uint8_t i=0;i<size;i++)
	{

		const uint8_t idx1 = i*2;
		const uint8_t idx2 = i*2+1;


			int16_t outL, outR;


			if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
			{
				Delay_calcBufferPingPong(d, 0);
				outL = d->tmpBuffer[0];
				outR = d->tmpBuffer2[0];
				//if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
				{
					//lfo modulation can cause pending delay times
					if(	d->timePending )
					{
						d->timePending = 0;
						Delay_setDelayTime(d, d->pendingDelayTime);
					}
				}
				//out = fourPole.process(out,sizeParameter,variationParameter*5);
			} else
			{
				Delay_calcBufferPingPong(d, 0);
				Delay_calcBufferPingPong(d, 1);

				outL = d->tmpBuffer[0] * d->interpValue + d->tmpBuffer[1] * (1.0 - d->interpValue);
				outR = d->tmpBuffer2[0] * d->interpValue + d->tmpBuffer2[1] * (1.0 - d->interpValue);
				//out = fourPole.process(out,sizeParameter,variationParameter*200);
				d->interpValue -= d->interpStep; //decrement InterpFactor toward zero


				if (d->interpValue <= 0.0)
				{
					d->oldRead = d->newRead; //update the OldParms after crossfade finished
					d->fracReadOld = d->fracReadNew;
				}
			}

			//calc tone filter
			outL = calcOnePole(&d->tone, outL);
			outR = calcOnePole(&d->tone2, outR);

			//-------------
			//left delay line
			int16_t itg = (__QADD16(fxBuffer[idx1] , (int16_t)(outL*d->feedback)));
			float val = itg/32767.f;
			if(val > 1.f) val = 1.f;
			else if(val < -1.f) val = -1.f;
			FX_BUFFER[(FX_BUFFER_SIZE>>1) + d->write] = (__fp16)val;//(itg/32767.f);

			//right delay line
			itg = (__QADD16(fxBuffer[idx2] , (int16_t)(outR*d->feedback)));
			val = itg/32767.f;
			if(val > 1.f) val = 1.f;
			else if(val < -1.f) val = -1.f;
			FX_BUFFER[d->write++] = (__fp16)val;//(itg/32767.f);
			//*signalFeedback = out;

			d->write &= FX_BUFFER_SIZE>>1;


			//*fxBuffer = out;//dryWetMixer(out,*signalAudio,d->dryWet);
			int16_t wet =  outL;
			int16_t wet2 =  outR;

			//LERP dryWet
			if (channels == 2)
      {
        x = __PKHBT(__SSAT(fxBuffer[idx1] + __SSAT((wet - fxBuffer[idx1]) * dryWet,16),16),   __SSAT(fxBuffer[idx2] + __SSAT((wet2 - fxBuffer[idx2]) * dryWet,16),16), 16);
        *stereoOut = __QADD16(*stereoOut, x);
        stereoOut++;
      }
      else
      {
        /* One DAC channel: both halves are summed, dry and wet.  The send is
           interleaved stereo with the pan applied on the way in (mixer.c:342),
           so taking the low half of the packed mix dropped everything panned
           right; and because the two ping-pong lines are fed separately at
           :187 and :194, it also threw away the second tap, which is the whole
           point of the effect.  Summing keeps both.
             Write the low half and step over the pair, which is what the
           int16_t* + 2 in Distortion.c's mono branch does. Reading *stereoOut
           as int32_t to get there is undefined - the pointer is only 2-byte
           aligned here, which is what UBSan reported - and the packed add's
           upper half was discarded anyway. */
        const int16_t dry = (int16_t)__QADD16(fxBuffer[idx1], fxBuffer[idx2]);
        const int16_t w   = (int16_t)__QADD16(wet, wet2);
        const int16_t dw  = (int16_t)__SSAT(dry + __SSAT((w - dry) * dryWet,16), 16);
        int16_t *monoOut = (int16_t*)stereoOut;
        *monoOut = (int16_t)__SSAT((int32_t)*monoOut + dw, 16);
        stereoOut++;
      }

			//*input1 = dryWet*out + (1-dryWet)* (*input1);

	}
}

void Delay_process(Delay *d, int16_t *fxBuffer,int16_t* outL, int16_t* outR, uint16_t size,  uint8_t channels, float dryWet)
{
	Delay_armTypeChange(d);
	//FX_BUFFER[0] = 0;

	int32_t x;
	int32_t* stereoOut = (int32_t*)outL;

	for(uint8_t i=0;i<size;i++)
	{

		const uint8_t idx1 = i*2;
		const uint8_t idx2 = i*2+1;

    int16_t out;


    if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
    {
      Delay_calcBuffer(d, 0);
      out = d->tmpBuffer[0];
      //if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
      {
        //lfo modulation can cause pending delay times
        if(	d->timePending )
        {
          d->timePending = 0;
          Delay_setDelayTime(d, d->pendingDelayTime);
        }
      }
      //out = fourPole.process(out,sizeParameter,variationParameter*5);
    } else
    {
      Delay_calcBuffer(d, 0);
      Delay_calcBuffer(d, 1);

      out = d->tmpBuffer[0] * d->interpValue + d->tmpBuffer[1] * (1.0 - d->interpValue);
      //out = fourPole.process(out,sizeParameter,variationParameter*200);
      d->interpValue -= d->interpStep; //decrement InterpFactor toward zero


      if (d->interpValue <= 0.0)
      {
        d->oldRead = d->newRead; //update the OldParms after crossfade finished
        d->fracReadOld = d->fracReadNew;
      }
    }

    //calc tone filter
    out = calcOnePole(&d->tone, out);

    //-------------


    //we add both stereo channels together for a mono delay
    int16_t itg = (__QADD16(__QADD16(fxBuffer[idx1], fxBuffer[idx2]) , (int16_t)(out*d->feedback)));
    float val = itg/32767.f;
    if(val > 1.f) val = 1.f;
    else if(val < -1.f) val = -1.f;
    FX_BUFFER[d->write++] = (__fp16)val;//(itg/32767.f);
    //*signalFeedback = out;

    d->write &= FX_BUFFER_SIZE;


    //*fxBuffer = out;//dryWetMixer(out,*signalAudio,d->dryWet);
    int16_t wet =  out;
    int16_t wet2 =  out;

    /* With one DAC channel only the low half of this mix is written, and its
       dry term was fxBuffer[idx1] - the left channel.  The send is interleaved
       stereo with the pan applied on the way in (mixer.c:342), so a voice
       panned hard right was audible in the delay's tail, which is fed with
       both halves at :288, and absent from the dry.  Sum the pair for the dry
       term too, saturating, which is that same idiom.  In stereo the term is
       unchanged. */
    const int16_t dry1 = channels == 2 ? fxBuffer[idx1]
                                       : (int16_t)__QADD16(fxBuffer[idx1], fxBuffer[idx2]);

    x = __PKHBT(__SSAT(dry1 + __SSAT((wet - dry1) * dryWet,16),16),   __SSAT(fxBuffer[idx2] + __SSAT((wet2 - fxBuffer[idx2]) * dryWet,16),16), 16);
    //LERP dryWet
    if (channels == 2)
    {
      *stereoOut = __QADD16(*stereoOut, x);
      stereoOut++;
    }
    else
    {
      /* One DAC channel: write the low half and step over the pair, which is
         what the int16_t* + 2 in Distortion.c's mono branch does. Reading
         *stereoOut as int32_t to get there is undefined - the pointer is only
         2-byte aligned here, which is what UBSan reported - and the packed
         add's upper half was discarded anyway. A 16-bit saturating add stores
         the same value with nothing undefined. */
      int16_t *monoOut = (int16_t*)stereoOut;
      *monoOut = (int16_t)__SSAT((int32_t)*monoOut + (int16_t)x, 16);
      stereoOut++;
    }

    //*input1 = dryWet*out + (1-dryWet)* (*input1);
	}
}

float interpolate(float a, float b, float x)
{
	return a*(1-x) + b*x;
}
float calcDelayTime(Delay* d, float timeCv)
{
	if(d->delayType == DELAY_NORMAL)
	{
		const float min = interpolate(LOW_MIN,HI_MIN,d->range);
		const float max = interpolate(LOW_MAX,HI_MAX,d->range);
		return interpolate(min,max,timeCv);
	}
	else
	{
		const float min = interpolate(LOW_MIN,HI_MIN,d->range);
		const float max = interpolate(LOW_MAX,HI_MAX*0.48f,d->range);
		return interpolate(min,max,timeCv);
	}

}

void Delay_setDelayTime(Delay* d, float t)
{




#if 1
	if(d->interpValue <=0)
	{
		d->delayTime = t;//rateFilter.process(t);


		//uint32_t offset = medianFilter(delayTime*SRAM_SIZE*range);
		float offset =  /*medianFilter*/(calcDelayTime(d, d->delayTime * d->range));
		//timeBuffer.write(offset);
		//offset = timeBuffer.getAverage();

		uint32_t offItg = (uint32_t)offset;
		d->fracReadNew = offset-offItg;


		//MainApplication::setLedTempo(offset/(float)(SAMPLE_RATE)*500.f);

		//newRead = medianFilter((uint32_t)(write-1-delayTime*SRAM_SIZE*range));
		d->newRead = (d->write-1-  offItg);

		//read = (uint32_t)(write-t*44100);
		if(d->delayType == DELAY_NORMAL)
		{
			d->newRead = d->newRead & (FX_BUFFER_SIZE);
		}
		else
		{
			d->newRead = d->newRead & (FX_BUFFER_SIZE>>1);
		}

		d->interpValue = 1.f;
		const float fadeSeconds = 0.01f;//100 ms
		const float fadeInSamps = REAL_FS * fadeSeconds;
		d->interpStep = 1.0f / fadeInSamps;
	}
	else
	{
		d->pendingDelayTime = t;
		d->timePending = 1;
	}
#else
	d->delayTime = t;

	d->oldRead = (uint32_t)(d->write - 1 -  (d->delayTime*d->bufferSize));
	d->oldRead = d->oldRead & (d->bufferSize);

#endif

}

void Delay_setFeedback(Delay* d, float fb)
{
	d->feedback = fb;
}
void Delay_setRange(Delay* d, float r)
{
	d->range = r;
	Delay_setDelayTime(d, d->delayTime);

}
void Delay_setFilter(Delay* d, float f)
{
	setOnePoleCoef(&d->tone, f*f);
	setOnePoleCoef(&d->tone2, f*f);
}

