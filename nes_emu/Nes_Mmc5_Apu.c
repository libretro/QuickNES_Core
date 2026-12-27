/* http://www.slack.net/~ant/ */

#include "Nes_Mmc5_Apu.h"

#include <string.h>
#include <retro_endianness.h>

/* This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

/* The squares have no sweep, and what the frame counter does for those of the APU
is done at 240 Hz, for lengths too. All is the other way up than what the APU has. */

enum { step_period     = 7457 };
enum { phase_range     = 8 };
enum { audible_period  = 5 }; /* what is below is over 20 kHz */

/* those of the APU, always even */
static unsigned char const lengths [0x20] = {
	0x0A, 0xFE, 0x14, 0x02, 0x28, 0x04, 0x50, 0x06,
	0xA0, 0x08, 0x3C, 0x0A, 0x0E, 0x0C, 0x1A, 0x0E,
	0x0C, 0x10, 0x18, 0x12, 0x30, 0x14, 0x60, 0x16,
	0xC0, 0x18, 0x48, 0x1A, 0x10, 0x1C, 0x20, 0x1E
};

void nes_mmc5_apu_init( nes_mmc5_apu_t* apu, mmc5_apu_state_t* state )
{
	int i;
	apu->s = state;
	blip_synth_init( &apu->square_synth, BLIP_GOOD_QUALITY );
	blip_synth_init( &apu->pcm_synth,    BLIP_MED_QUALITY );
	blip_synth_volume( &apu->square_synth, 8074539, 1 ); /* as the APU's */
	blip_synth_volume( &apu->pcm_synth,    3597035, 1 ); /* as the DMC's */
	for ( i = 0; i < mmc5_osc_count; i++ )
		apu->outputs [i] = NULL;
	nes_mmc5_apu_reset( apu );
}

static void run_square( nes_mmc5_apu_t* apu, int n, nes_time_t time, nes_time_t end )
{
	mmc5_square_t* const s     = &apu->s->squares [n];
	blip_buffer_t* const output = apu->outputs [n];
	int const period   = (s->regs [3] & 7) << 8 | s->regs [2];
	int const step     = (period + 1) * 2;
	int const type     = s->regs [0] >> 6;
	int const duty     = (type == 2) ? 4 : (type == 0) ? 1 : 2;
	int const inverted = (type == 3);
	int volume         = (s->regs [0] & 0x10) ? s->regs [0] & 0x0F : s->envelope & 0x0F;
	int phase          = s->phase & (phase_range - 1);
	int last_amp       = apu->last_amps [n];
	int amp;
	if ( !s->length || period < audible_period )
		volume = 0;
	
	amp = ((phase < duty) != inverted) ? -volume : 0;
	if ( output && amp != last_amp )
	{
		blip_synth_offset_good( &apu->square_synth, time, amp - last_amp, output );
		last_amp = amp;
	}
	
	time += retro_get_unaligned_16le( s->delay );
	if ( time < end )
	{
		if ( output && volume )
		{
			blip_resampled_time_t const rstep = blip_buffer_resampled_duration( output, step );
			blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
			int16_t const* const impulses = apu->square_synth.impulses;
			blip_buf_t* const samples = output->buffer;
			int32_t const change = volume * apu->square_synth.delta_factor;
			do
			{
				phase = (phase + 1) & (phase_range - 1);
				if ( phase == 0 || phase == duty )
				{
					int const is_on = (phase < duty) != inverted;
					last_amp = is_on ? -volume : 0;
					blip_add_good( impulses, samples, rtime, is_on ? -change : change );
				}
				time  += step;
				rtime += rstep;
			}
			while ( time < end );
		}
		else
		{
			int const count = (end - time + step - 1) / step;
			phase = (phase + count) & (phase_range - 1);
			time += (nes_time_t) count * step;
		}
	}
	s->phase = (uint8_t) phase;
	apu->last_amps [n] = last_amp;
	retro_set_unaligned_16le( s->delay, (uint16_t) (time - end) );
}

static void step_square( mmc5_square_t* s )
{
	int const period = s->regs [0] & 0x0F;
	int const loops  = s->regs [0] & 0x20;
	if ( s->restarted )
	{
		s->restarted = 0;
		s->envelope  = 15;
		s->env_delay = (uint8_t) period;
	}
	else if ( s->env_delay )
	{
		s->env_delay--;
	}
	else
	{
		s->env_delay = (uint8_t) period;
		if ( s->envelope )
			s->envelope--;
		else if ( loops )
			s->envelope = 15;
	}
	if ( s->length && !loops )
		s->length--;
}

static void run_until( nes_mmc5_apu_t* apu, nes_time_t end )
{
	mmc5_apu_state_t* const s = apu->s;
	while ( apu->last_time < end )
	{
		int delay = retro_get_unaligned_16le( s->step_delay );
		nes_time_t const time = NES_MIN( end, apu->last_time + delay );
		run_square( apu, 0, apu->last_time, time );
		run_square( apu, 1, apu->last_time, time );
		delay -= time - apu->last_time;
		apu->last_time = time;
		if ( !delay )
		{
			step_square( &s->squares [0] );
			step_square( &s->squares [1] );
			delay = step_period;
		}
		retro_set_unaligned_16le( s->step_delay, (uint16_t) delay );
	}
}

static void update_pcm( nes_mmc5_apu_t* apu, nes_time_t time )
{
	enum { n = mmc5_square_count };
	int const amp = -apu->s->pcm;
	if ( apu->outputs [n] && amp != apu->last_amps [n] )
	{
		blip_synth_offset_med( &apu->pcm_synth, time, amp - apu->last_amps [n], apu->outputs [n] );
		apu->last_amps [n] = amp;
	}
}

void nes_mmc5_apu_sample( nes_mmc5_apu_t* apu, nes_time_t time, int data )
{
	apu->s->pcm_tripped = !data;
	if ( data )
	{
		apu->s->pcm = (uint8_t) data;
		update_pcm( apu, time );
	}
}

void nes_mmc5_apu_reset( nes_mmc5_apu_t* apu )
{
	apu->last_time = 0;
	memset( apu->last_amps, 0, sizeof apu->last_amps );
}

void nes_mmc5_apu_end_frame( nes_mmc5_apu_t* apu, nes_time_t time )
{
	run_until( apu, time );
	update_pcm( apu, time );
	apu->last_time -= time;
}

void nes_mmc5_apu_write( nes_mmc5_apu_t* apu, nes_time_t time, unsigned addr, int data )
{
	mmc5_apu_state_t* const s = apu->s;
	unsigned const reg = addr & 0x1F;
	run_until( apu, time );
	if ( reg < 8 )
	{
		mmc5_square_t* const square = &s->squares [reg >> 2];
		square->regs [reg & 3] = (uint8_t) data;
		if ( (reg & 3) == 3 )
		{
			if ( s->enables >> (reg >> 2) & 1 )
				square->length = lengths [data >> 3 & 0x1F];
			square->restarted = 1;
			square->phase     = phase_range - 1;
		}
	}
	else if ( reg == 0x10 )
	{
		s->pcm_mode = data & 0x81;
	}
	else if ( reg == 0x11 && !nes_mmc5_apu_reads( apu ) )
	{
		nes_mmc5_apu_sample( apu, time, data );
	}
	else if ( reg == 0x15 )
	{
		s->enables = data & 3;
		if ( !(data & 1) )
			s->squares [0].length = 0;
		if ( !(data & 2) )
			s->squares [1].length = 0;
	}
}

int nes_mmc5_apu_read_status( nes_mmc5_apu_t* apu, nes_time_t time )
{
	run_until( apu, time );
	return (apu->s->squares [0].length != 0) | (apu->s->squares [1].length != 0) << 1;
}
