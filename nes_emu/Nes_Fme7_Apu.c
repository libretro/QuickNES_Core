/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Fme7_Apu.h"

/* Copyright (C) 2003-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

/* can be any value; this gives best error/quality tradeoff */
enum { fme7_amp_range = 192 };

/* Sunsoft 5B/FME7 logarithmic volume levels, baked to integers. Each entry
is (unsigned char)(coeff * amp_range + 0.5) with amp_range==192 and coeff =
{ .0000, .0078, .0110, .0156, .0221, .0312, .0441, .0624, .0883, .1249,
.1766, .2498, .3534, .4998, .7070, 1.0000 }. */
static const unsigned char fme7_amp_table [16] =
{
	0,  1,  2,  3,
	4,  6,  8,  12,
	17, 24, 34, 48,
	68, 96, 136, 192
};

void nes_fme7_apu_reset( nes_fme7_apu_t* apu )
{
	int i;
	apu->last_time = 0;
	
	for ( i = 0; i < fme7_osc_count; i++ )
		apu->oscs [i].last_amp = 0;
	
	memset( &apu->s, 0, sizeof apu->s );
}

void nes_fme7_apu_init( nes_fme7_apu_t* apu )
{
	int i;
	blip_synth_init( &apu->synth, BLIP_GOOD_QUALITY );
	for ( i = 0; i < fme7_osc_count; i++ )
		apu->oscs [i].output = NULL;
	/* at 12 it's 1.3 dB below a square of the APU, as was measured */
	blip_synth_volume( &apu->synth, 1509949, 1 ); /* 0.27/192, Q30 */
	nes_fme7_apu_reset( apu );
}

void nes_fme7_apu_load_state( nes_fme7_apu_t* apu, fme7_apu_state_t const* in )
{
	nes_fme7_apu_reset( apu );
	apu->s = *in;
	
	/* Run sound channels for 0 cycles for clean audio after loading state */
	nes_fme7_apu_run_until( apu, apu->last_time );
}

void nes_fme7_apu_run_until( nes_fme7_apu_t* apu, nes_time_t end_time )
{
	int index;
	for ( index = 0; index < fme7_osc_count; index++ )
	{
		blip_buffer_t* const osc_output = apu->oscs [index].output;
		int mode = apu->s.regs [7] >> index;
		int vol_mode = apu->s.regs [010 + index];
		int volume = fme7_amp_table [vol_mode & 0x0f];
		enum { period_factor = 16 };
		unsigned period;
		int amp, delta;
		nes_time_t time;
		
		if ( !osc_output )
			continue;
		
		if ( (mode & 001) | (vol_mode & 0x10) )
			volume = 0; /* noise and envelope aren't supported */
		
		/* period */
		period = (apu->s.regs [index * 2 + 1] & 0x0f) * 0x100 * period_factor +
				apu->s.regs [index * 2] * period_factor;
		if ( period < 50 ) /* around 22 kHz */
		{
			volume = 0;
			if ( !period ) /* on my AY-3-8910A, period doesn't have extra one added */
				period = period_factor;
		}
		
		/* current amplitude */
		amp = volume;
		if ( !apu->s.phases [index] )
			amp = 0;
		delta = amp - apu->oscs [index].last_amp;
		if ( delta )
		{
			apu->oscs [index].last_amp = amp;
			blip_synth_offset_good( &apu->synth, apu->last_time, delta, osc_output );
		}
		
		time = apu->last_time + apu->s.delays [index];
		if ( time < end_time )
		{
			delta = amp * 2 - volume;
			if ( volume )
			{
				blip_resampled_time_t rperiod = blip_buffer_resampled_duration( osc_output, period );
				blip_resampled_time_t rtime = blip_buffer_resampled_time( osc_output, time );
				const int16_t* const impulses = apu->synth.impulses;
				blip_buf_t* const samples = osc_output->buffer;
				int32_t step = delta * apu->synth.delta_factor;
				do
				{
					delta = -delta;
					step = -step;
					blip_add_good( impulses, samples, rtime, step );
					time += period;
					rtime += rperiod;
				}
				while ( time < end_time );
				
				apu->oscs [index].last_amp = (delta + volume) >> 1;
				apu->s.phases [index] = (delta > 0);
			}
			else
			{
				/* maintain phase when silent */
				int count = (end_time - time + period - 1) / period;
				apu->s.phases [index] ^= count & 1;
				time += (nes_time_t) count * period;
			}
		}
		
		apu->s.delays [index] = time - end_time;
	}
	
	apu->last_time = end_time;
}
