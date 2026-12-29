/* Konami VRC7 sound chip emulator */

#include "Nes_Vrc7.h"

#include <retro_endianness.h>

enum { sample_length = 36 };

void nes_vrc7_reset( nes_vrc7_t* v )
{
	v->last_time = 0;
	v->count     = 0;
	v->last_amp  = 0;
	v->latch     = 0;
	v->off       = 0;
	vrc7_fm_init( &v->fm );
}

void nes_vrc7_init( nes_vrc7_t* v )
{
	int i;
	blip_synth_init( &v->synth, BLIP_MED_QUALITY );
	for ( i = 0; i < vrc7_osc_count; i++ )
		v->outputs [i] = NULL;
	/* 11 dB above a square of the APU, as was measured */
	blip_synth_volume( &v->synth, 464930204, 4096 * 2 ); /* 0.433, Q30 */
	nes_vrc7_reset( v );
}

static void vrc7_run_until( nes_vrc7_t* v, nes_time_t end_time )
{
	enum { batch = 256 };
	int32_t mix [batch];
	blip_buffer_t* output = NULL;
	unsigned channels = 0;
	int i, left, total;
	nes_time_t time;
	
	if ( end_time <= v->last_time )
	{
		v->last_time = end_time;
		return;
	}
	
	/* All of them go to the same buffer, if to any */
	for ( i = 0; i < vrc7_osc_count; i++ )
	{
		if ( v->outputs [i] )
		{
			output = v->outputs [i];
			channels |= 1u << i;
		}
	}
	
	/* A sample comes at the last of its clocks */
	total = v->count + (int) (end_time - v->last_time);
	time  = v->last_time + (sample_length - 1 - v->count);
	left  = total / sample_length;
	v->count     = total % sample_length;
	v->last_time = end_time;
	
	if ( !output )
		return;
	
	while ( left > 0 )
	{
		int const n = NES_MIN( left, (int) batch );
		int last_amp = v->last_amp;
		memset( mix, 0, n * sizeof mix [0] );
		vrc7_fm_run( &v->fm, mix, n, channels );
		for ( i = 0; i < n; i++ )
		{
			int const delta = mix [i] - last_amp;
			if ( delta )
			{
				last_amp = mix [i];
				blip_synth_offset_med( &v->synth, time, delta, output );
			}
			time += sample_length;
		}
		v->last_amp = last_amp;
		left -= n;
	}
}

void nes_vrc7_write_data( nes_vrc7_t* v, nes_time_t time, int data )
{
	if ( v->off )
		return;
	vrc7_run_until( v, time );
	vrc7_fm_write( &v->fm, v->latch, data );
}

void nes_vrc7_enable( nes_vrc7_t* v, nes_time_t time, int on )
{
	if ( v->off == !on )
		return;
	vrc7_run_until( v, time );
	v->off = !on;
	if ( !on )
		vrc7_fm_reset( &v->fm );
}

void nes_vrc7_end_frame( nes_vrc7_t* v, nes_time_t time )
{
	if ( time > v->last_time )
		vrc7_run_until( v, time );
	v->last_time -= time;
}

/* Snapshots have words in little-endian order, and where numbers of 16 bits are they
come in pairs, that are swapped as such. */
#if RETRO_IS_BIG_ENDIAN
static void vrc7_swap_state( vrc7_fm_state_t* state )
{
	int i;
	retro_bswap32_buffer( &state->clock, sizeof state->clock );
	retro_bswap32_buffer( &state->vibrato, sizeof state->vibrato );
	retro_bswap32_buffer( &state->tremolo, sizeof state->tremolo );
	retro_bswap32_buffer( state->phases, sizeof state->phases );
	for ( i = 0; i < fm_slot_count; i++ )
		retro_bswap16_buffer( state->outs [i], sizeof state->outs [i] );
}
#endif

void nes_vrc7_save_snapshot( const nes_vrc7_t* v, vrc7_snapshot_t* out )
{
	int i, j;
	memset( out, 0, sizeof *out );
	out->latch = (uint8_t) v->latch;
	memcpy( out->inst, v->fm.regs, 8 );
	for ( i = 0; i < vrc7_osc_count; ++i )
		for ( j = 0; j < 3; ++j )
			out->regs [i] [j] = v->fm.regs [0x10 + j * 0x10 + i];
	out->count      = (uint8_t) v->count;
	out->state_size = (int32_t) retro_cpu_to_le32( (uint32_t) sizeof (vrc7_fm_state_t) );
	vrc7_fm_save_state( &v->fm, &out->state.now );
	out->state.now.unused [0] = (uint8_t) v->off;
#if RETRO_IS_BIG_ENDIAN
	vrc7_swap_state( &out->state.now );
#endif
}

void nes_vrc7_load_snapshot( nes_vrc7_t* v, vrc7_snapshot_t const* in )
{
	uint32_t const size = retro_le_to_cpu32( (uint32_t) in->state_size );
	int i, j;
	
	nes_vrc7_reset( v );
	nes_vrc7_write_reg( v, in->latch );
	v->count = in->count % sample_length;
	
	for ( i = 0; i < 8; ++i )
		vrc7_fm_write( &v->fm, i, in->inst [i] );
	for ( j = 0; j < 3; ++j )
		for ( i = 0; i < vrc7_osc_count; ++i )
			vrc7_fm_write( &v->fm, 0x10 + j * 0x10 + i, in->regs [i] [j] );
	
	if ( size == sizeof (vrc7_fm_state_t) )
	{
		vrc7_fm_state_t state = in->state.now;
#if RETRO_IS_BIG_ENDIAN
		vrc7_swap_state( &state );
#endif
		v->off = state.unused [0] & 1;
		vrc7_fm_load_state( &v->fm, &state );
	}
	else if ( size == sizeof (vrc7_old_state_t) )
	{
		for ( i = 0; i < fm_slot_count; i++ )
		{
			vrc7_old_slot_t const* const s = &in->state.old.slots [i];
			vrc7_fm_load_old_slot( &v->fm, i, retro_le_to_cpu32( s->phase ),
					retro_le_to_cpu32( s->mode ), retro_le_to_cpu32( s->level ) );
		}
	}
}
