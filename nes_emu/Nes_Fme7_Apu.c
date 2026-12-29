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

/* Levels as the envelope has them, 1.5 dB apart; a volume v is as 2 * v + 1. The kernel
is used as it is. At a volume of 12 it's 1.3 dB below a square of the APU, as was
measured. */
static const int16_t fme7_levels [32] =
{
	   0,    0,   58,   69,   82,   98,  116,  138,
	 164,  196,  233,  276,  329,  391,  465,  553,
	 657,  782,  930, 1106, 1315, 1564, 1860, 2212,
	2630, 3128, 3720, 4424, 5260, 6256, 7439, 8847
};

enum { period_factor = 16 };
enum { reg_noise = 6, reg_mixer, reg_volume, reg_env_low = 11, reg_env_high, reg_env_shape };
enum { by_envelope = 0x10 };
enum { env_ramp = 32 };

/* In clocks. 0 is as 1. */
static nes_time_t tone_period( nes_fme7_apu_t const* apu, int i )
{
	int const n = (apu->s.regs [i * 2 + 1] & 0x0F) * 0x100 + apu->s.regs [i * 2];
	return (n ? n : 1) * period_factor;
}

static nes_time_t noise_period( nes_fme7_apu_t const* apu )
{
	int const n = apu->s.regs [reg_noise] & 0x1F;
	return (n ? n : 1) * period_factor * 2;
}

static nes_time_t env_period( nes_fme7_apu_t const* apu )
{
	int const n = apu->s.regs [reg_env_high] * 0x100 + apu->s.regs [reg_env_low];
	return (n ? n : 1) * period_factor;
}

/* Of the shape's bits, 8 is that it goes on after the first ramp, 4 that this goes up,
2 that every other one goes the other way, and 1 that it holds */
static int env_level( int shape, int pos )
{
	int up = shape & 4;
	if ( pos & env_ramp )
	{
		if ( !(shape & 8) )
			return 0;
		if ( shape & 1 )
			return (!up == !(shape & 2)) ? 0 : env_ramp - 1;
		if ( shape & 2 )
			up = !up;
	}
	pos &= env_ramp - 1;
	return up ? pos : env_ramp - 1 - pos;
}

static int env_next( int shape, int pos )
{
	if ( (shape & 9) != 8 ) /* holds */
		return NES_MIN( pos + 1, env_ramp );
	return (pos + 1) & (env_ramp * 2 - 1);
}

/* What the channels share */
typedef struct fme7_shared
{
	uint32_t noise;
	nes_time_t noise_time;
	nes_time_t env_time;
	int env_pos;
} fme7_shared_t;

#define NOISE_STEP( n ) ((n) >> 1 | (((n) ^ (n) >> 3) & 1) << 16)

void nes_fme7_apu_reset( nes_fme7_apu_t* apu )
{
	int i;
	apu->last_time = 0;
	
	for ( i = 0; i < fme7_osc_count; i++ )
		apu->oscs [i].last_amp = 0;
	
	memset( &apu->s, 0, sizeof apu->s );
	apu->s.noise [0] = 1;
}

void nes_fme7_apu_init( nes_fme7_apu_t* apu )
{
	int i;
	blip_synth_init( &apu->synth, BLIP_GOOD_QUALITY );
	for ( i = 0; i < fme7_osc_count; i++ )
		apu->oscs [i].output = NULL;
	blip_synth_volume( &apu->synth, 8847 * 0x8000L, 1 );
	nes_fme7_apu_reset( apu );
}

void nes_fme7_apu_load_state( nes_fme7_apu_t* apu, fme7_apu_state_t const* in )
{
	nes_fme7_apu_reset( apu );
	apu->s = *in;
	apu->s.noise [1] &= 1;
	if ( !(apu->s.noise [0] | apu->s.noise [1]) )
		apu->s.noise [0] = 1;
	apu->s.env_pos &= env_ramp * 2 - 1;
	
	/* Run sound channels for 0 cycles for clean audio after loading state */
	nes_fme7_apu_run_until( apu, apu->last_time );
}

static void fme7_output( nes_fme7_apu_t* apu, int i, nes_time_t time, int amp )
{
	int const delta = amp - apu->oscs [i].last_amp;
	if ( delta )
	{
		blip_buffer_t* const output = apu->oscs [i].output;
		apu->oscs [i].last_amp = amp;
		blip_add_good( apu->synth.impulses, output->buffer,
				blip_buffer_resampled_time( output, time ), delta );
	}
}

/* A channel with noise, the envelope or neither tone nor noise */
static void fme7_run_mixed( nes_fme7_apu_t* apu, int i, nes_time_t end_time, fme7_shared_t sh )
{
	int const mixer     = apu->s.regs [reg_mixer] >> i;
	int const vol       = apu->s.regs [reg_volume + i];
	int const shape     = apu->s.regs [reg_env_shape];
	int const tone_off  = mixer & 1;
	int const noise_off = mixer >> 3 & 1;
	nes_time_t const period  = tone_period( apu, i );
	nes_time_t const nperiod = noise_period( apu );
	nes_time_t const eperiod = env_period( apu );
	nes_time_t time = apu->last_time;
	nes_time_t tone = time + apu->s.delays [i];
	int phase       = apu->s.phases [i] & 1;
	
	for ( ;; )
	{
		int const level = (vol & by_envelope) ? env_level( shape, sh.env_pos ) : (vol & 0x0F) * 2 + 1;
		int const on    = (phase | tone_off) & (sh.noise | noise_off) & 1;
		fme7_output( apu, i, time, on ? fme7_levels [level] : 0 );
		
		time = tone;
		if ( !noise_off )
			time = NES_MIN( time, sh.noise_time );
		if ( vol & by_envelope )
			time = NES_MIN( time, sh.env_time );
		if ( time >= end_time )
			break;
		
		if ( time == tone )
		{
			phase ^= 1;
			tone += period;
		}
		if ( time == sh.noise_time )
		{
			sh.noise = NOISE_STEP( sh.noise );
			sh.noise_time += nperiod;
		}
		if ( time == sh.env_time )
		{
			sh.env_pos = env_next( shape, sh.env_pos );
			sh.env_time += eperiod;
		}
	}
	
	apu->s.phases [i] = (uint8_t) phase;
	apu->s.delays [i] = (uint16_t) (tone - end_time);
}

static int noise_heard( nes_fme7_apu_t const* apu )
{
	int i;
	for ( i = 0; i < fme7_osc_count; i++ )
		if ( !(apu->s.regs [reg_mixer] >> (3 + i) & 1) && (apu->s.regs [reg_volume + i] & 0x1F) )
			return 1;
	return 0;
}

/* The envelope goes on whether it's heard or not */
static void fme7_run_shared( nes_fme7_apu_t* apu, nes_time_t end_time, fme7_shared_t* sh )
{
	if ( sh->env_time < end_time )
	{
		nes_time_t const period = env_period( apu );
		int32_t count = (end_time - sh->env_time + period - 1) / period;
		int const shape = apu->s.regs [reg_env_shape];
		sh->env_time += count * period;
		if ( (shape & 9) != 8 )
			sh->env_pos = (int) NES_MIN( sh->env_pos + count, (int32_t) env_ramp );
		else
			sh->env_pos = (int) ((sh->env_pos + count) & (env_ramp * 2 - 1));
	}
	
	if ( sh->noise_time < end_time )
	{
		nes_time_t const period = noise_period( apu );
		if ( !noise_heard( apu ) ) /* nobody can tell which bits were left out */
		{
			sh->noise_time += (end_time - sh->noise_time + period - 1) / period * period;
		}
		else
		{
			do
			{
				sh->noise = NOISE_STEP( sh->noise );
				sh->noise_time += period;
			}
			while ( sh->noise_time < end_time );
		}
	}
	
	apu->s.noise [0]     = (uint16_t) sh->noise;
	apu->s.noise [1]     = (uint16_t) (sh->noise >> 16);
	apu->s.noise_delay   = (uint16_t) (sh->noise_time - end_time);
	apu->s.env_delay [0] = (uint16_t) (sh->env_time - end_time);
	apu->s.env_delay [1] = (uint16_t) ((uint32_t) (sh->env_time - end_time) >> 16);
	apu->s.env_pos       = (uint8_t) sh->env_pos;
}

/* A period that is changed counts from where the last one began */
static nes_time_t new_delay( nes_time_t delay, nes_time_t from, nes_time_t to )
{
	return NES_MAX( delay + to - from, 0 );
}

void nes_fme7_apu_write_data( nes_fme7_apu_t* apu, nes_time_t time, int data )
{
	int const reg = apu->s.latch;
	nes_time_t from;
	if ( reg >= fme7_reg_count )
		return;
	
	nes_fme7_apu_run_until( apu, time );
	if ( reg < reg_noise )
	{
		int const i = reg >> 1;
		from = tone_period( apu, i );
		apu->s.regs [reg] = (uint8_t) data;
		apu->s.delays [i] = (uint16_t) new_delay( apu->s.delays [i], from, tone_period( apu, i ) );
	}
	else if ( reg == reg_noise )
	{
		from = noise_period( apu );
		apu->s.regs [reg] = (uint8_t) data;
		apu->s.noise_delay = (uint16_t) new_delay( apu->s.noise_delay, from, noise_period( apu ) );
	}
	else if ( reg == reg_env_low || reg == reg_env_high )
	{
		nes_time_t delay = apu->s.env_delay [1] * 0x10000L + apu->s.env_delay [0];
		from = env_period( apu );
		apu->s.regs [reg] = (uint8_t) data;
		delay = new_delay( delay, from, env_period( apu ) );
		apu->s.env_delay [0] = (uint16_t) delay;
		apu->s.env_delay [1] = (uint16_t) (delay >> 16);
	}
	else
	{
		apu->s.regs [reg] = (uint8_t) data;
		if ( reg == reg_env_shape )
		{
			nes_time_t const delay = env_period( apu );
			apu->s.env_pos = 0;
			apu->s.env_delay [0] = (uint16_t) delay;
			apu->s.env_delay [1] = (uint16_t) (delay >> 16);
		}
	}
}

void nes_fme7_apu_run_until( nes_fme7_apu_t* apu, nes_time_t end_time )
{
	int index;
	fme7_shared_t sh;
	sh.noise      = (uint32_t) apu->s.noise [1] << 16 | apu->s.noise [0];
	sh.noise_time = apu->last_time + apu->s.noise_delay;
	sh.env_time   = apu->last_time + apu->s.env_delay [1] * 0x10000L + apu->s.env_delay [0];
	sh.env_pos    = apu->s.env_pos;
	
	for ( index = 0; index < fme7_osc_count; index++ )
	{
		blip_buffer_t* const osc_output = apu->oscs [index].output;
		int mode = apu->s.regs [reg_mixer] >> index;
		int vol_mode = apu->s.regs [reg_volume + index];
		int volume = fme7_levels [(vol_mode & 0x0f) * 2 + 1];
		nes_time_t period;
		int amp, delta;
		nes_time_t time;
		
		if ( !osc_output )
			continue;
		
		if ( !(vol_mode & 0x1F) )
		{
			volume = 0;
		}
		else if ( (mode & 011) != 010 || (vol_mode & by_envelope) )
		{
			fme7_run_mixed( apu, index, end_time, sh );
			continue;
		}
		
		/* current amplitude */
		amp = volume;
		if ( !apu->s.phases [index] )
			amp = 0;
		
		period = tone_period( apu, index );
		if ( period < 50 ) /* around 22 kHz: only its average is left */
		{
			amp = volume >> 1;
			volume = 0;
		}
		delta = amp - apu->oscs [index].last_amp;
		if ( delta )
		{
			apu->oscs [index].last_amp = amp;
			blip_add_good( apu->synth.impulses, osc_output->buffer,
					blip_buffer_resampled_time( osc_output, apu->last_time ), delta );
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
				do
				{
					delta = -delta;
					blip_add_good( impulses, samples, rtime, delta );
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
	
	fme7_run_shared( apu, end_time, &sh );
	apu->last_time = end_time;
}
