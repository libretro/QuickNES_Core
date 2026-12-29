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

enum { turn_length = 15 };

/* Channels get their turns one after another, the last one first */
static void namco_new_turns( nes_namco_apu_t* apu )
{
	int i;
	for ( i = 0; i < namco_osc_count; i++ )
		apu->oscs [i].delay = (namco_osc_count - i) * turn_length;
}

void nes_namco_apu_reset( nes_namco_apu_t* apu )
{
	int i;
	apu->last_time = 0;
	apu->addr_reg = 0;
	apu->on       = 1;
	
	memset( apu->reg, 0, sizeof apu->reg );
	
	for ( i = 0; i < namco_osc_count; i++ )
		apu->oscs [i].last_amp = 0;
	namco_new_turns( apu );
}

/* Boards mix it differently: next to a square of the APU, one channel alone was measured
as 11 to 13 dB louder, 16 to 17 or 18 to 19.5. Submappers 3 to 5 say which it is, and
the one in the middle is taken if nothing does. */
void nes_namco_apu_init( nes_namco_apu_t* apu, int submapper )
{
	int i;
	apu->level = (submapper == 2) ? 0 : (submapper == 3) ? 70 : (submapper == 5) ? 139 : 112;
	blip_synth_init( &apu->synth, BLIP_GOOD_QUALITY );
	for ( i = 0; i < namco_osc_count; i++ )
		apu->oscs [i].output = NULL;
	/* the kernel is used as it is, with the level in what is added */
	blip_synth_volume( &apu->synth, 112 * 0x8000L, 1 );
	nes_namco_apu_reset( apu );
}

static void namco_silence( nes_namco_apu_t* apu, namco_osc_t* osc )
{
	if ( osc->last_amp )
	{
		blip_add_good( apu->synth.impulses, osc->output->buffer,
				blip_buffer_resampled_time( osc->output, apu->last_time ), -osc->last_amp );
		osc->last_amp = 0;
	}
}

/* Where a channel is in its wave is in its registers, in 1/65536 of a sample */
static uint32_t namco_phase( uint8_t const* osc_reg )
{
	return (uint32_t) osc_reg [5] << 16 | osc_reg [3] << 8 | osc_reg [1];
}

static void namco_set_phase( uint8_t* osc_reg, uint32_t phase )
{
	osc_reg [1] = (uint8_t) phase;
	osc_reg [3] = (uint8_t) (phase >> 8);
	osc_reg [5] = (uint8_t) (phase >> 16);
}

static void namco_run_osc( nes_namco_apu_t* apu, int i, int active_oscs, nes_time_t end_time )
{
	namco_osc_t* const osc = &apu->oscs [i];
	uint8_t* const osc_reg = &apu->reg [i * 8 + 0x40];
	nes_time_t const turn = active_oscs * turn_length;
	nes_time_t time = apu->last_time + osc->delay;
	uint32_t const freq = (uint32_t) (osc_reg [4] & 3) << 16 | osc_reg [2] << 8 | osc_reg [0];
	uint32_t const size = (uint32_t) (256 - (osc_reg [4] & 0xFC)) << 16;
	uint32_t phase = namco_phase( osc_reg );
	int const volume = osc_reg [7] & 15;
	int32_t left;
	
	if ( phase >= size )
		phase %= size;
	
	if ( volume && osc->output )
	{
		/* Channels take turns at the output, which has only one of them at a time, so each
		is as loud as its share. Samples are to both sides of 8. */
		int32_t const gain = ((int32_t) (volume * apu->level) << 16) / active_oscs;
		int const start = osc_reg [6];
		int const own   = 8 + i;
		int16_t const* const impulses = apu->synth.impulses;
		blip_buf_t* const samples = osc->output->buffer;
		uint32_t const steps = freq ? 0x10000 / freq : 0;
		uint32_t const rest  = 0x10000 - steps * freq;
		blip_resampled_time_t const factor = osc->output->factor;
		blip_resampled_time_t const offset = osc->output->offset;
		nes_time_t now = apu->last_time;
		int last_amp = osc->last_amp;
		
		if ( freq && start + (int) (size >> 16) <= 0x80 )
		{
			/* It has nothing of the registers, so all that changes is by one of two
			steps, once it's at the start of a sample */
			nes_time_t const step_turns = (nes_time_t) steps * turn;
			blip_resampled_time_t const step_time = (blip_resampled_time_t) step_turns * factor;
			blip_resampled_time_t const turn_time = (blip_resampled_time_t) turn * factor;
			uint32_t const step_phase = steps * freq;
			uint32_t before;
			blip_resampled_time_t at = (blip_resampled_time_t) now * factor + offset;
			for ( ;; )
			{
				unsigned const addr = (phase >> 16) + start;
				int const amp = (((apu->reg [addr >> 1] >> (addr << 2 & 4) & 15) - 8) * gain) >> 16;
				int const delta = amp - last_amp;
				uint32_t const part = phase & 0xFFFF;
				if ( delta )
				{
					last_amp = amp;
					blip_add_good( impulses, samples, at, delta );
				}
				before = phase;
				if ( part < freq && now != apu->last_time )
				{
					now += step_turns;
					at += step_time;
					phase += step_phase;
					if ( part < rest )
					{
						now += turn;
						at += turn_time;
						phase += freq;
					}
				}
				else
				{
					uint32_t const count = (0xFFFF - part) / freq + 1;
					now = time + (nes_time_t) (count - 1) * turn;
					at = (blip_resampled_time_t) now * factor + offset;
					phase += count * freq;
				}
				if ( now >= end_time )
					break;
				if ( phase >= size )
					phase -= size;
				time = now + turn;
			}
			phase = before; /* that sample is yet to come */
		}
		else for ( ;; )
		{
			unsigned const addr = ((phase >> 16) + start) & 0xFF;
			uint32_t const part = phase & 0xFFFF;
			uint32_t count;
			int amp, delta;
			if ( addr >= 0x80 ) /* may be in these */
				namco_set_phase( osc_reg, phase );
			amp = (((apu->reg [addr >> 1] >> (addr << 2 & 4) & 15) - 8) * gain) >> 16;
			delta = amp - last_amp;
			if ( delta )
			{
				blip_resampled_time_t const at = (blip_resampled_time_t) now * factor + offset;
				last_amp = amp;
				blip_add_good( impulses, samples, at, delta );
			}
			
			/* turns until the next sample */
			if ( part < freq )
				count = steps + (part < rest);
			else if ( freq )
				count = (0xFFFF - part) / freq + 1;
			else
				break;
			if ( addr >= 0x80 && (addr >> 4) == (unsigned) own && (addr & 2) && (addr & 0x0F) < 12 )
				count = 1; /* it's one of the phase, and changes with it */
			now = time + (nes_time_t) (count - 1) * turn;
			if ( now >= end_time )
				break;
			time = now + turn;
			phase += count * freq;
			if ( phase >= size )
				phase -= size;
		}
		osc->last_amp = last_amp;
	}
	else if ( osc->output )
	{
		namco_silence( apu, osc );
	}
	
	left = end_time - time;
	if ( left > 0 )
	{
		int32_t const count = (left + turn - 1) / turn;
		phase = (phase + count * freq) % size;
		time += count * turn;
	}
	namco_set_phase( osc_reg, phase );
	osc->delay = time - end_time;
}

static void namco_run_until( nes_namco_apu_t* apu, nes_time_t end_time )
{
	int const active_oscs = (apu->reg [0x7F] >> 4 & 7) + 1;
	int i;
	if ( end_time <= apu->last_time )
		return;
	
	for ( i = 0; i < namco_osc_count; i++ )
	{
		if ( apu->on && i >= namco_osc_count - active_oscs )
			namco_run_osc( apu, i, active_oscs, end_time );
		else
			namco_silence( apu, &apu->oscs [i] );
	}
	
	apu->last_time = end_time;
}

/* The address doesn't go on from the last one */
#define NAMCO_ACCESS( apu, addr ) {\
	addr = (apu)->addr_reg & 0x7f;\
	if ( ((apu)->addr_reg & 0x80) && addr < 0x7f )\
		(apu)->addr_reg++; }

int nes_namco_apu_read_data( nes_namco_apu_t* apu, nes_time_t time )
{
	int addr;
	NAMCO_ACCESS( apu, addr )
	if ( addr >= 0x40 )
		namco_run_until( apu, time );
	return apu->reg [addr];
}

void nes_namco_apu_write_data( nes_namco_apu_t* apu, nes_time_t time, int data )
{
	int addr, old;
	namco_run_until( apu, time );
	NAMCO_ACCESS( apu, addr )
	old = apu->reg [addr];
	apu->reg [addr] = (uint8_t) data;
	if ( addr == 0x7F && ((old ^ data) & 0x70) )
		namco_new_turns( apu );
}

void nes_namco_apu_enable( nes_namco_apu_t* apu, nes_time_t time, int on )
{
	if ( on != apu->on )
	{
		namco_run_until( apu, time );
		apu->on = on;
	}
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
	out->addr = (uint8_t) apu->addr_reg;
	out->in_turns = 1;
	memcpy( out->regs, apu->reg, namco_reg_count );
	for ( i = 0; i < namco_osc_count; i++ )
	{
		namco_osc_t const* osc = &apu->oscs [i];
		out->delays [i] = osc->delay;
		out->positions [i] = apu->reg [i * 8 + 0x45];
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
		if ( in->in_turns != 1 )
			namco_set_phase( &apu->reg [i * 8 + 0x40], (uint32_t) in->positions [i] << 16 );
		else if ( in->delays [i] <= namco_osc_count * turn_length )
			apu->oscs [i].delay = (int32_t) in->delays [i];
	}
}
