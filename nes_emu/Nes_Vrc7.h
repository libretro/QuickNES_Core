/* Konami VRC7 sound chip emulator */

/* Nes_Snd_Emu 0.1.7. Copyright (C) 2003-2005 Shay Green. GNU LGPL license. */

#ifndef NES_VRC7_H
#define NES_VRC7_H

#include "blargg_common.h"
#include "Blip_Buffer.h"
#include "vrc7_fm.h"

enum { vrc7_osc_count = fm_channel_count };

typedef struct nes_vrc7
{
	blip_buffer_t* outputs [vrc7_osc_count];
	nes_time_t last_time;
	int count;    /* of the 36 clocks of a sample */
	int last_amp;
	int latch;
	int off;      /* it's held in reset */
	blip_synth_t synth;
	vrc7_fm_t fm;
} nes_vrc7_t;

/* What of an operator was saved while emu2413 0.60 was used here */
typedef struct vrc7_old_slot
{
	int32_t unused [3];
	uint32_t phase;
	uint32_t unused2;
	uint32_t mode;
	uint32_t level;
	uint32_t unused3 [2];
} vrc7_old_slot_t;

typedef struct vrc7_old_state
{
	uint32_t vibrato;
	int32_t tremolo;
	vrc7_old_slot_t slots [fm_slot_count];
} vrc7_old_state_t;

typedef struct vrc7_snapshot
{
	uint8_t latch;
	uint8_t inst [8];
	uint8_t regs [vrc7_osc_count] [3];
	uint8_t count;
	int32_t state_size; /* says which it is */
	union
	{
		vrc7_fm_state_t now;
		vrc7_old_state_t old;
	} state;
} vrc7_snapshot_t;

NES_STATIC_ASSERT( vrc7_snapshot_size_check, sizeof (vrc7_snapshot_t) == 28 + 440 + 4 );

/* See Nes_Apu.h for reference */
void nes_vrc7_init( nes_vrc7_t* );
void nes_vrc7_reset( nes_vrc7_t* );
void nes_vrc7_end_frame( nes_vrc7_t*, nes_time_t );
void nes_vrc7_save_snapshot( const nes_vrc7_t*, vrc7_snapshot_t* );
void nes_vrc7_load_snapshot( nes_vrc7_t*, vrc7_snapshot_t const* );
void nes_vrc7_write_data( nes_vrc7_t*, nes_time_t, int data );
void nes_vrc7_enable( nes_vrc7_t*, nes_time_t, int on );

#define nes_vrc7_write_reg( v, data ) ((void) ((v)->latch = (data) & (fm_reg_count - 1)))

#define nes_vrc7_treble_eq( v, eq ) blip_synth_treble_eq( &(v)->synth, eq )

#define nes_vrc7_osc_output( v, i, b ) ((void) ((v)->outputs [i] = (b)))

#endif
