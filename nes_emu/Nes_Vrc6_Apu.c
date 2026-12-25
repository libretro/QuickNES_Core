/* Nes_Snd_Emu 0.1.7. http://www.slack.net/~ant/ */

#include "Nes_Vrc6_Apu.h"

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

#define VRC6_PERIOD( osc ) (((osc)->regs [2] & 0x0f) * 0x100 + (osc)->regs [1] + 1)

void nes_vrc6_apu_reset( nes_vrc6_apu_t* apu )
{
	int i, j;
	apu->last_time = 0;
	for ( i = 0; i < vrc6_osc_count; i++ )
	{
		vrc6_osc_t* osc = &apu->oscs [i];
		for ( j = 0; j < vrc6_reg_count; j++ )
			osc->regs [j] = 0;
		osc->delay = 0;
		osc->last_amp = 0;
		osc->phase = 1;
		osc->amp = 0;
	}
}

void nes_vrc6_apu_init( nes_vrc6_apu_t* apu )
{
	int i;
	blip_synth_init( &apu->saw_synth, BLIP_MED_QUALITY );
	blip_synth_init( &apu->square_synth, BLIP_GOOD_QUALITY );
	for ( i = 0; i < vrc6_osc_count; i++ )
		apu->oscs [i].output = NULL;
	blip_synth_volume( &apu->saw_synth,    6698764, 1 ); /* 0.0967*2/31,     Q30 */
	blip_synth_volume( &apu->square_synth, 6922056, 1 ); /* 0.0967*2*0.5/15, Q30 */
	nes_vrc6_apu_reset( apu );
}

static void vrc6_run_square( nes_vrc6_apu_t* apu, vrc6_osc_t* osc, nes_time_t end_time )
{
	blip_buffer_t* const output = osc->output;
	int volume, gate, duty, delta, period;
	nes_time_t time;
	
	if ( !output )
		return;
	
	volume = osc->regs [0] & 15;
	if ( !(osc->regs [2] & 0x80) )
		volume = 0;
	
	gate = osc->regs [0] & 0x80;
	duty = ((osc->regs [0] >> 4) & 7) + 1;
	delta = ((gate || osc->phase < duty) ? volume : 0) - osc->last_amp;
	time = apu->last_time;
	if ( delta )
	{
		osc->last_amp += delta;
		blip_synth_offset_good( &apu->square_synth, time, delta, output );
	}
	
	time += osc->delay;
	osc->delay = 0;
	period = VRC6_PERIOD( osc );
	if ( volume && !gate && period > 4 )
	{
		if ( time < end_time )
		{
			blip_resampled_time_t rperiod = blip_buffer_resampled_duration( output, period );
			blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
			const int16_t* const impulses = apu->square_synth.impulses;
			blip_buf_t* const samples = output->buffer;
			const int32_t step = volume * apu->square_synth.delta_factor;
			int phase = osc->phase;
			int last_amp = osc->last_amp;
			
			do
			{
				phase++;
				if ( phase == 16 )
				{
					phase = 0;
					last_amp = volume;
					blip_add_good( impulses, samples, rtime, step );
				}
				if ( phase == duty )
				{
					last_amp = 0;
					blip_add_good( impulses, samples, rtime, -step );
				}
				time += period;
				rtime += rperiod;
			}
			while ( time < end_time );
			
			osc->phase = phase;
			osc->last_amp = last_amp;
		}
		osc->delay = time - end_time;
	}
}

static void vrc6_run_saw( nes_vrc6_apu_t* apu, nes_time_t end_time )
{
	vrc6_osc_t* const osc = &apu->oscs [2];
	blip_buffer_t* const output = osc->output;
	int amp, amp_step, last_amp;
	nes_time_t time;
	
	if ( !output )
		return;
	
	amp = osc->amp;
	amp_step = osc->regs [0] & 0x3F;
	time = apu->last_time;
	last_amp = osc->last_amp;
	if ( !(osc->regs [2] & 0x80) || !(amp_step | amp) )
	{
		int delta = (amp >> 3) - last_amp;
		osc->delay = 0;
		last_amp = amp >> 3;
		blip_synth_offset_med( &apu->saw_synth, time, delta, output );
	}
	else
	{
		time += osc->delay;
		if ( time < end_time )
		{
			int period = VRC6_PERIOD( osc ) * 2;
			blip_resampled_time_t rperiod = blip_buffer_resampled_duration( output, period );
			blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
			const int16_t* const impulses = apu->saw_synth.impulses;
			blip_buf_t* const samples = output->buffer;
			const int factor = apu->saw_synth.delta_factor;
			int phase = osc->phase;
			
			do
			{
				int delta;
				if ( --phase == 0 )
				{
					phase = 7;
					amp = 0;
				}
				
				delta = (amp >> 3) - last_amp;
				if ( delta )
				{
					last_amp = amp >> 3;
					blip_add_med( impulses, samples, rtime, delta * factor );
				}
				
				time += period;
				rtime += rperiod;
				amp = (amp + amp_step) & 0xFF;
			}
			while ( time < end_time );
			
			osc->phase = phase;
			osc->amp = amp;
		}
		
		osc->delay = time - end_time;
	}
	
	osc->last_amp = last_amp;
}

static void vrc6_run_until( nes_vrc6_apu_t* apu, nes_time_t time )
{
	vrc6_run_square( apu, &apu->oscs [0], time );
	vrc6_run_square( apu, &apu->oscs [1], time );
	vrc6_run_saw( apu, time );
	apu->last_time = time;
}

void nes_vrc6_apu_write_osc( nes_vrc6_apu_t* apu, nes_time_t time, int osc_index, int reg, int data )
{
	vrc6_run_until( apu, time );
	apu->oscs [osc_index].regs [reg] = data;
}

void nes_vrc6_apu_end_frame( nes_vrc6_apu_t* apu, nes_time_t time )
{
	if ( time > apu->last_time )
		vrc6_run_until( apu, time );
	apu->last_time -= time;
}

void nes_vrc6_apu_save_state( const nes_vrc6_apu_t* apu, vrc6_apu_state_t* out )
{
	int i, r;
	out->saw_amp = apu->oscs [2].amp;
	for ( i = 0; i < vrc6_osc_count; i++ )
	{
		vrc6_osc_t const* osc = &apu->oscs [i];
		for ( r = 0; r < vrc6_reg_count; r++ )
			out->regs [i] [r] = osc->regs [r];
		
		out->delays [i] = osc->delay;
		out->phases [i] = osc->phase;
	}
}

void nes_vrc6_apu_load_state( nes_vrc6_apu_t* apu, vrc6_apu_state_t const* in )
{
	int i, r;
	nes_vrc6_apu_reset( apu );
	apu->oscs [2].amp = in->saw_amp;
	for ( i = 0; i < vrc6_osc_count; i++ )
	{
		vrc6_osc_t* osc = &apu->oscs [i];
		for ( r = 0; r < vrc6_reg_count; r++ )
			osc->regs [r] = in->regs [i] [r];
		
		osc->delay = in->delays [i];
		osc->phase = in->phases [i];
	}
	if ( !apu->oscs [2].phase )
		apu->oscs [2].phase = 1;
	
	/* Run sound channels for 0 cycles for clean audio after loading state */
	vrc6_run_until( apu, apu->last_time );
}
