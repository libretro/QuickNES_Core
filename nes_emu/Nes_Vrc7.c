/* Konami VRC7 sound chip emulator */

#include "Nes_Vrc7.h"

#include <retro_endianness.h>

void nes_vrc7_reset( nes_vrc7_t* v )
{
	int i, j;
	v->last_time = 0;
	v->count = 0;
	
	for ( i = 0; i < vrc7_osc_count; ++i )
	{
		vrc7_osc_t* osc = &v->oscs [i];
		for ( j = 0; j < 3; ++j )
			osc->regs [j] = 0;
		osc->last_amp = 0;
	}
	
	OPLL_reset( &v->opll );
}

void nes_vrc7_init( nes_vrc7_t* v )
{
	int i;
	OPLL_init( &v->opll, 3579545 );
	blip_synth_init( &v->synth, BLIP_MED_QUALITY );
	for ( i = 0; i < vrc7_osc_count; i++ )
		v->oscs [i].output = NULL;
	/* 11 dB above a square of the APU, as was measured */
	blip_synth_volume( &v->synth, 464930204, 2048 * 2 ); /* 0.433, Q30 */
	nes_vrc7_reset( v );
}

static void vrc7_run_until( nes_vrc7_t* v, nes_time_t end_time )
{
	int32_t total_count, num_ticks, k;
	nes_time_t tick_time;
	
	if ( end_time <= v->last_time )
	{
		v->last_time = end_time;
		return;
	}
	
	/* The OPLL ticks once every 36 CPU cycles. The first tick fires when the
	internal counter goes from 35 to 36, i.e. at last_time + (35 - count);
	subsequent ticks are 36 cycles apart. */
	total_count = v->count + (end_time - v->last_time);
	num_ticks = total_count / 36;
	tick_time = v->last_time + (35 - v->count);
	
	for ( k = 0; k < num_ticks; ++k )
	{
		int run = 0;
		unsigned i;
		for ( i = 0; i < vrc7_osc_count; ++i )
		{
			vrc7_osc_t* osc = &v->oscs [i];
			if ( osc->output )
			{
				int amp, delta;
				if ( !run )
				{
					run = 1;
					OPLL_run( &v->opll );
				}
				amp = OPLL_calcCh( &v->opll, i );
				delta = amp - osc->last_amp;
				if ( delta )
				{
					osc->last_amp = amp;
					blip_synth_offset_med( &v->synth, tick_time, delta, osc->output );
				}
			}
		}
		tick_time += 36;
	}
	
	v->count = (int) (total_count % 36);
	v->last_time = end_time;
}

void nes_vrc7_write_data( nes_vrc7_t* v, nes_time_t time, int data )
{
	if ( (unsigned) (v->opll.adr - 0x10) < 0x36 )
	{
		int type = v->opll.adr >> 4;
		int chan = v->opll.adr & 15;
		
		if ( chan < 6 )
			v->oscs [chan].regs [type - 1] = data;
	}
	
	vrc7_run_until( v, time );
	OPLL_writeIO( &v->opll, 1, data );
}

void nes_vrc7_end_frame( nes_vrc7_t* v, nes_time_t time )
{
	if ( time > v->last_time )
		vrc7_run_until( v, time );
	v->last_time -= time;
}

/* Snapshots store the OPLL words in little-endian order */
#if RETRO_IS_BIG_ENDIAN
static void OPLL_state_byteswap( OPLL_STATE* state )
{
	retro_bswap32_buffer( state, sizeof *state );
}
#endif

void nes_vrc7_save_snapshot( const nes_vrc7_t* v, vrc7_snapshot_t* out )
{
	int i, j;
	out->latch = v->opll.adr;
	memcpy( out->inst, v->opll.CustInst, 8 );
	for ( i = 0; i < vrc7_osc_count; ++i )
		for ( j = 0; j < 3; ++j )
			out->regs [i] [j] = v->oscs [i].regs [j];
	out->count = v->count;
	out->internal_opl_state_size = (int32_t) retro_cpu_to_le32( (uint32_t) sizeof (OPLL_STATE) );
	OPLL_serialize( &v->opll, &out->internal_opl_state );
#if RETRO_IS_BIG_ENDIAN
	OPLL_state_byteswap( &out->internal_opl_state );
#endif
}

static void vrc7_update_last_amp( nes_vrc7_t* v )
{
	unsigned i;
	for ( i = 0; i < vrc7_osc_count; ++i )
	{
		vrc7_osc_t* osc = &v->oscs [i];
		if ( osc->output )
		{
			int amp = OPLL_calcCh( &v->opll, i );
			int delta = amp - osc->last_amp;
			if ( delta )
			{
				osc->last_amp = amp;
				blip_synth_offset_med( &v->synth, v->last_time, delta, osc->output );
			}
		}
	}
}

void nes_vrc7_load_snapshot( nes_vrc7_t* v, vrc7_snapshot_t const* in )
{
	int i, j;
	
	nes_vrc7_reset( v );
	nes_vrc7_write_reg( v, in->latch );
	for ( i = 0; i < vrc7_osc_count; ++i )
		for ( j = 0; j < 3; ++j )
			v->oscs [i].regs [j] = in->regs [i] [j];
	v->count = in->count;
	
	for ( i = 0; i < 8; ++i )
		OPLL_writeReg( &v->opll, i, in->inst [i] );
	
	for ( i = 0; i < 3; ++i )
		for ( j = 0; j < 6; ++j )
			OPLL_writeReg( &v->opll, 0x10 + i * 0x10 + j, v->oscs [j].regs [i] );
	
	if ( retro_le_to_cpu32( (uint32_t) in->internal_opl_state_size ) == sizeof (OPLL_STATE) )
	{
#if RETRO_IS_BIG_ENDIAN
		/* swap a copy so the caller's snapshot stays in file order */
		OPLL_STATE local_state = in->internal_opl_state;
		OPLL_state_byteswap( &local_state );
		OPLL_deserialize( &v->opll, &local_state );
#else
		/* file order is host order; read the caller's snapshot in place */
		OPLL_deserialize( &v->opll, &in->internal_opl_state );
#endif
	}
	
	vrc7_update_last_amp( v );
}
