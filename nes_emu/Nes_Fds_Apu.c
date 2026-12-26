/* Famicom Disk System sound chip emulator */

#include "Nes_Fds_Apu.h"

#include <string.h>

#include "retro_endianness.h"

enum { reg_volume, reg_wave_low = 2, reg_wave_high, reg_bend_gain, reg_bend, reg_bend_low, reg_bend_high,
	reg_bend_entry, reg_master, reg_env_speed };

enum { ticks_period = 16 };
enum { wave_shift = 18, wave_size = 1 << 24 };
enum { bend_shift = 13, bend_size = 1 << 18 };

/* What stops the wave and what bends it, and the gains */
enum { wave_halt = 0x80, env_halt = 0x40 };

/* 2.4 times what a square of the APU can do. The kernel is used as it is, so
that this is the level at which the output is at that. */
enum { peak = 8870 };
enum { peak_amp = 63 * 32 };

static void set_pitch( nes_fds_apu_t* apu )
{
	int const pitch = (apu->regs [reg_wave_high] & 0x0F) << 8 | apu->regs [reg_wave_low];
	int const bend  = (int) (apu->bend ^ 0x40) - 0x40;
	int factor      = bend * apu->gains [1];
	if ( (factor & 0x0F) && factor > 0 )
		factor += 0x20;
	factor = (factor + 0x400) >> 4 & 0xFF;
	apu->pitch = (int32_t) pitch * factor;
}

/* Have the output follow what the wave is at */
static void set_amp( nes_fds_apu_t* apu, nes_time_t time )
{
	static int32_t const factors [4] = { /* full, 2/3, 2/4, 2/5 */
		(int32_t) ((int64_t) peak * 0x10000 / peak_amp),
		(int32_t) ((int64_t) peak * 0x10000 * 2 / (peak_amp * 3)),
		(int32_t) ((int64_t) peak * 0x10000 / (peak_amp * 2)),
		(int32_t) ((int64_t) peak * 0x10000 * 2 / (peak_amp * 5))
	};
	int const at = (int) (apu->wave_pos >> wave_shift);
	int delta;
	if ( apu->regs [reg_master] & 0x80 )
		return; /* held while the wave is written */
	if ( !at || !apu->gains [0] ) /* only silence doesn't wait */
		apu->volume = NES_MIN( apu->gains [0], 32 );
	apu->amp = (apu->wave [at] * apu->volume * factors [apu->regs [reg_master] & 3]) >> 16;
	delta = apu->amp - apu->last_amp;
	if ( delta && apu->output )
	{
		apu->last_amp = apu->amp;
		blip_add_good( apu->synth.impulses, apu->output->buffer,
				blip_buffer_resampled_time( apu->output, time ), delta );
	}
}

static int env_period( nes_fds_apu_t const* apu, int i )
{
	return 8 * ((apu->regs [i * reg_bend_gain] & 0x3F) + 1) * (apu->regs [reg_env_speed] + 1);
}

/* Advance the wave and what bends it until 'end'; nothing else changes */
static void run_waves( nes_fds_apu_t* apu, nes_time_t time, nes_time_t end )
{
	static signed char const steps [8] = { 0, 1, 2, 4, 0, -4, -2, -1 };
	int const bend_high = apu->regs [reg_bend_high];
	int const wave_on   = !(apu->regs [reg_wave_high] & wave_halt);
	uint32_t bend_pitch = 0;
	
	if ( wave_on && !(bend_high & 0x80) )
		bend_pitch = (uint32_t) ((bend_high & 0x0F) << 8 | apu->regs [reg_bend_low]) +
				((bend_high & 0x40) << 6); /* that has every tick carry */
	
	time += apu->delay;
	if ( time >= end )
	{
		apu->delay = time - end;
		return;
	}
	if ( !bend_pitch && (!wave_on || !apu->pitch) ) /* neither goes on */
	{
		apu->delay = (int) ((uint32_t) (time - end) % ticks_period);
		return;
	}
	
	do
	{
		if ( bend_pitch )
		{
			uint32_t const next = apu->bend_pos + bend_pitch;
			if ( (next ^ apu->bend_pos) & ~0xFFFu )
			{
				int const entry = apu->bends [apu->bend_pos >> bend_shift];
				apu->bend = (uint8_t) ((entry == 4) ? 0 : (apu->bend + steps [entry]) & 0x7F);
				set_pitch( apu );
			}
			apu->bend_pos = next & (bend_size - 1);
		}
		{
			uint32_t const next = (apu->wave_pos + (uint32_t) apu->pitch) & (wave_size - 1);
			uint32_t const changed = (next ^ apu->wave_pos) >> wave_shift;
			apu->wave_pos = next;
			if ( changed )
				set_amp( apu, time );
		}
		time += ticks_period;
	}
	while ( time < end );
	apu->delay = time - end;
}

static void run_until( nes_fds_apu_t* apu, nes_time_t end )
{
	nes_time_t time = apu->last_time;
	int const env_on = !(apu->regs [reg_wave_high] & (wave_halt | env_halt)) && apu->regs [reg_env_speed];
	while ( time < end )
	{
		nes_time_t next = end;
		int i;
		if ( env_on )
		{
			for ( i = 0; i < 2; i++ )
				if ( !(apu->regs [i * reg_bend_gain] & 0x80) && apu->env_delays [i] < next - time )
					next = time + apu->env_delays [i];
		}
		run_waves( apu, time, next );
		if ( env_on )
		{
			for ( i = 0; i < 2; i++ )
			{
				uint8_t* const gain = &apu->gains [i];
				int const control   = apu->regs [i * reg_bend_gain];
				if ( control & 0x80 )
					continue;
				apu->env_delays [i] -= next - time;
				if ( apu->env_delays [i] > 0 )
					continue;
				apu->env_delays [i] = env_period( apu, i );
				if ( !(control & 0x40) )
					*gain -= (*gain > 0);
				else
					*gain += (*gain < 32);
				if ( i )
					set_pitch( apu );
			}
		}
		time = next;
	}
	apu->last_time = end;
}

void nes_fds_apu_write( nes_fds_apu_t* apu, nes_time_t time, nes_addr_t addr, int data )
{
	int const reg = (int) addr - 0x4080;
	run_until( apu, time );
	if ( reg < 0 )
	{
		if ( apu->regs [reg_master] & 0x80 )
			apu->wave [addr & 0x3F] = data & 0x3F;
		return;
	}
	if ( reg >= fds_reg_count )
		return;
	
	apu->regs [reg] = (uint8_t) data;
	switch ( reg )
	{
	case reg_volume:
	case reg_bend_gain: {
		int const i = (reg == reg_bend_gain);
		if ( data & 0x80 )
			apu->gains [i] = data & 0x3F;
		apu->env_delays [i] = env_period( apu, i );
		break;
	}
	
	case reg_wave_high:
		if ( data & wave_halt )
			apu->wave_pos = 0;
		if ( data & (wave_halt | env_halt) )
		{
			apu->env_delays [0] = env_period( apu, 0 );
			apu->env_delays [1] = env_period( apu, 1 );
		}
		break;
	
	case reg_bend: apu->bend = data & 0x7F; break;
	
	case reg_bend_high:
		if ( data & 0x80 )
			apu->bend_pos &= ~0x1FFFu;
		break;
	
	case reg_bend_entry:
		if ( apu->regs [reg_bend_high] & 0x80 )
		{
			apu->bends [apu->bend_pos >> bend_shift] = data & 7;
			apu->bend_pos = (apu->bend_pos + (1 << bend_shift)) & (bend_size - 1);
		}
		return;
	}
	set_pitch( apu );
	set_amp( apu, time );
}

int nes_fds_apu_read( nes_fds_apu_t* apu, nes_time_t time, nes_addr_t addr )
{
	run_until( apu, time );
	if ( addr < 0x4080 )
		return apu->wave [(apu->regs [reg_master] & 0x80) ? addr & 0x3F : apu->wave_pos >> wave_shift];
	if ( addr == 0x4090 || addr == 0x4092 )
		return apu->gains [addr >> 1 & 1];
	return -1;
}

void nes_fds_apu_end_frame( nes_fds_apu_t* apu, nes_time_t time )
{
	if ( time > apu->last_time )
		run_until( apu, time );
	apu->last_time -= time;
}

/* As the BIOS of the disk system leaves it, which these games don't have */
void nes_fds_apu_reset( nes_fds_apu_t* apu )
{
	blip_buffer_t* const output = apu->output;
	memset( apu, 0, offsetof( nes_fds_apu_t, output ) );
	apu->output = output;
	apu->regs [reg_volume]    = 0x80;
	apu->regs [reg_wave_high] = wave_halt;
	apu->regs [reg_bend_gain] = 0x80;
	apu->regs [reg_bend_high] = 0x80;
	apu->regs [reg_env_speed] = 0xE8;
}

void nes_fds_apu_init( nes_fds_apu_t* apu )
{
	memset( apu, 0, sizeof *apu );
	blip_synth_init( &apu->synth, BLIP_GOOD_QUALITY );
	blip_synth_volume( &apu->synth, (int64_t) peak * 0x8000, 1 );
	nes_fds_apu_reset( apu );
}

/* The parts of a state, in order. The rest follows from them. */
enum { state_wave = 0, state_bends = 64, state_regs = 96, state_gains = 107, state_volume = 109, state_bend,
	state_delay, state_wave_pos, state_bend_pos = 116, state_env_delays = 120 };

NES_STATIC_ASSERT( fds_state_size_check, (int) state_env_delays + 8 == fds_apu_state_size );

void nes_fds_apu_save_state( const nes_fds_apu_t* apu, uint8_t* out )
{
	memcpy( out + state_wave,  apu->wave,  sizeof apu->wave );
	memcpy( out + state_bends, apu->bends, sizeof apu->bends );
	memcpy( out + state_regs,  apu->regs,  sizeof apu->regs );
	memcpy( out + state_gains, apu->gains, sizeof apu->gains );
	out [state_volume] = apu->volume;
	out [state_bend]   = apu->bend;
	out [state_delay]  = (uint8_t) apu->delay;
	retro_set_unaligned_32le( out + state_wave_pos, apu->wave_pos );
	retro_set_unaligned_32le( out + state_bend_pos, apu->bend_pos );
	retro_set_unaligned_32le( out + state_env_delays,     (uint32_t) apu->env_delays [0] );
	retro_set_unaligned_32le( out + state_env_delays + 4, (uint32_t) apu->env_delays [1] );
}

void nes_fds_apu_load_state( nes_fds_apu_t* apu, uint8_t const* in )
{
	int32_t const last_amp = apu->last_amp; /* the output goes on */
	int i;
	nes_fds_apu_reset( apu );
	apu->last_amp = last_amp;
	for ( i = 0; i < 64; i++ )
		apu->wave [i] = in [state_wave + i] & 0x3F;
	for ( i = 0; i < 32; i++ )
		apu->bends [i] = in [state_bends + i] & 7;
	memcpy( apu->regs, in + state_regs, sizeof apu->regs );
	for ( i = 0; i < 2; i++ )
	{
		uint32_t const delay = retro_get_unaligned_32le( in + state_env_delays + i * 4 );
		apu->gains [i]      = in [state_gains + i] & 0x3F;
		apu->env_delays [i] = (int) NES_MIN( NES_MAX( delay, 1 ), 8 * 64 * 256 );
	}
	apu->volume   = NES_MIN( in [state_volume], 32 );
	apu->bend     = in [state_bend] & 0x7F;
	apu->delay    = in [state_delay] % ticks_period;
	apu->wave_pos = retro_get_unaligned_32le( in + state_wave_pos ) & (wave_size - 1);
	apu->bend_pos = retro_get_unaligned_32le( in + state_bend_pos ) & (bend_size - 1);
	set_pitch( apu );
}
