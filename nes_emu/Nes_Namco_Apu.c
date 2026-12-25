/* Nes_Snd_Emu 0.1.7. http://www.slack.net/~ant/ */

#include "Nes_Namco_Apu.h"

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

void nes_namco_apu_reset( nes_namco_apu_t* apu )
{
	int i;
	apu->last_time = 0;
	apu->addr_reg = 0;
	
	memset( apu->reg, 0, sizeof apu->reg );
	
	for ( i = 0; i < namco_osc_count; i++ )
	{
		namco_osc_t* osc = &apu->oscs [i];
		osc->delay = 0;
		osc->last_amp = 0;
		osc->wave_pos = 0;
	}
}

void nes_namco_apu_init( nes_namco_apu_t* apu )
{
	int i;
	blip_synth_init( &apu->synth, BLIP_GOOD_QUALITY );
	for ( i = 0; i < namco_osc_count; i++ )
		apu->oscs [i].output = NULL;
	blip_synth_volume( &apu->synth, 13421773, 15 ); /* 0.10/8, Q30 */
	nes_namco_apu_reset( apu );
}

static void namco_run_until( nes_namco_apu_t* apu, nes_time_t nes_end_time )
{
	int active_oscs = (apu->reg [0x7F] >> 4 & 7) + 1;
	int i;
	for ( i = namco_osc_count - active_oscs; i < namco_osc_count; i++ )
	{
		namco_osc_t* const osc = &apu->oscs [i];
		blip_buffer_t* const output = osc->output;
		blip_resampled_time_t time, end_time;
		
		if ( !output )
			continue;
		
		time = blip_buffer_resampled_time( output, apu->last_time ) + osc->delay;
		end_time = blip_buffer_resampled_time( output, nes_end_time );
		osc->delay = 0;
		if ( time < end_time )
		{
			const uint8_t* osc_reg = &apu->reg [i * 8 + 0x40];
			int volume, wave_size, last_amp, wave_pos, factor;
			const int16_t* impulses;
			blip_buf_t* samples;
			int32_t freq;
			blip_resampled_time_t period;
			
			if ( !(osc_reg [4] & 0xE0) )
				continue;
			
			volume = osc_reg [7] & 15;
			if ( !volume )
				continue;
			
			freq = (osc_reg [4] & 3) * 0x10000 + osc_reg [2] * 0x100 + osc_reg [0];
			if ( freq < 64 * active_oscs )
				continue; /* prevent low frequencies from excessively delaying freq changes */
			period = blip_buffer_resampled_duration( output, 983040 ) / freq * active_oscs;
			
			wave_size = 32 - (osc_reg [4] >> 2 & 7) * 4;
			if ( !wave_size )
				continue;
			
			last_amp = osc->last_amp;
			wave_pos = osc->wave_pos;
			impulses = apu->synth.impulses;
			samples = output->buffer;
			factor = apu->synth.delta_factor;
			
			do
			{
				/* read wave sample */
				int addr = wave_pos + osc_reg [6];
				int sample = apu->reg [addr >> 1] >> (addr << 2 & 4);
				int delta;
				wave_pos++;
				sample = (sample & 15) * volume;
				
				/* output impulse if amplitude changed */
				delta = sample - last_amp;
				if ( delta )
				{
					last_amp = sample;
					blip_add_good( impulses, samples, time, delta * factor );
				}
				
				/* next sample */
				time += period;
				if ( wave_pos >= wave_size )
					wave_pos = 0;
			}
			while ( time < end_time );
			
			osc->wave_pos = wave_pos;
			osc->last_amp = last_amp;
		}
		osc->delay = time - end_time;
	}
	
	apu->last_time = nes_end_time;
}

#define NAMCO_ACCESS( apu, addr ) {\
	addr = (apu)->addr_reg & 0x7f;\
	if ( (apu)->addr_reg & 0x80 )\
		(apu)->addr_reg = (addr + 1) | 0x80; }

int nes_namco_apu_read_data( nes_namco_apu_t* apu )
{
	int addr;
	NAMCO_ACCESS( apu, addr )
	return apu->reg [addr];
}

void nes_namco_apu_write_data( nes_namco_apu_t* apu, nes_time_t time, int data )
{
	int addr;
	namco_run_until( apu, time );
	NAMCO_ACCESS( apu, addr )
	apu->reg [addr] = data;
}

void nes_namco_apu_end_frame( nes_namco_apu_t* apu, nes_time_t time )
{
	if ( time > apu->last_time )
		namco_run_until( apu, time );
	
	apu->last_time -= time;
}

void nes_namco_apu_save_state( const nes_namco_apu_t* apu, namco_state_t* out )
{
	int i;
	out->addr = apu->addr_reg;
	memcpy( out->regs, apu->reg, namco_reg_count );
	for ( i = 0; i < namco_osc_count; i++ )
	{
		namco_osc_t const* osc = &apu->oscs [i];
		out->delays [i] = osc->delay;
		out->positions [i] = osc->wave_pos;
	}
}

void nes_namco_apu_load_state( nes_namco_apu_t* apu, namco_state_t const* in )
{
	int i;
	nes_namco_apu_reset( apu );
	apu->addr_reg = in->addr;
	memcpy( apu->reg, in->regs, namco_reg_count );
	for ( i = 0; i < namco_osc_count; i++ )
	{
		namco_osc_t* osc = &apu->oscs [i];
		osc->delay = in->delays [i];
		osc->wave_pos = in->positions [i];
	}
	namco_run_until( apu, apu->last_time );
}
