/* Konami VRC7 sound chip emulator */

/* Nes_Snd_Emu 0.1.7. Copyright (C) 2003-2005 Shay Green. GNU LGPL license. */

#ifndef NES_VRC7_H
#define NES_VRC7_H

#include "blargg_common.h"
#include "Blip_Buffer.h"
#include "emu2413.h"

enum { vrc7_osc_count = 6 };

typedef struct vrc7_osc
{
	blip_buffer_t* output;
	int last_amp;
	uint8_t regs [3];
} vrc7_osc_t;

typedef struct nes_vrc7
{
	vrc7_osc_t oscs [vrc7_osc_count];
	nes_time_t last_time;
	int count;
	blip_synth_t synth; /* DB2LIN_AMP_BITS == 11, * 2 */
	OPLL opll;
} nes_vrc7_t;

typedef struct vrc7_snapshot
{
	uint8_t latch;
	uint8_t inst [8];
	uint8_t regs [6] [3];
	uint8_t count;
	int32_t internal_opl_state_size;
	OPLL_STATE internal_opl_state;
} vrc7_snapshot_t;

NES_STATIC_ASSERT( vrc7_snapshot_size_check, sizeof (vrc7_snapshot_t) == 28 + 440 + 4 );

/* See Nes_Apu.h for reference */
void nes_vrc7_init( nes_vrc7_t* );
void nes_vrc7_reset( nes_vrc7_t* );
void nes_vrc7_end_frame( nes_vrc7_t*, nes_time_t );
void nes_vrc7_save_snapshot( const nes_vrc7_t*, vrc7_snapshot_t* );
void nes_vrc7_load_snapshot( nes_vrc7_t*, vrc7_snapshot_t const* );
void nes_vrc7_write_data( nes_vrc7_t*, nes_time_t, int data );

#define nes_vrc7_write_reg( v, data ) OPLL_writeIO( &(v)->opll, 0, data )

#define nes_vrc7_treble_eq( v, eq ) blip_synth_treble_eq( &(v)->synth, eq )

#define nes_vrc7_osc_output( v, i, b ) ((void) ((v)->oscs [i].output = (b)))

#endif
