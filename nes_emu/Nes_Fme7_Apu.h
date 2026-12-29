/* Sunsoft FME-7 sound emulator */

/* Nes_Emu 0.7.0 */

#ifndef NES_FME7_APU_H
#define NES_FME7_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

enum { fme7_reg_count = 14 };
enum { fme7_osc_count = 3 };

typedef struct fme7_apu_state
{
	uint8_t regs [fme7_reg_count];
	uint8_t phases [3]; /* 0 or 1 */
	uint8_t latch;
	uint16_t delays [3]; /* a, b, c */
	uint16_t noise [2];  /* shift register of 17 bits, low part first */
	uint16_t noise_delay;
	uint16_t env_delay [2];
	uint8_t env_pos;     /* steps since the shape was written, of 64 at most */
	uint8_t unused;
	uint16_t middle [2]; /* that the amplifier has found of steady levels, << 12 */
} fme7_apu_state_t;

NES_STATIC_ASSERT( fme7_apu_state_size_check, sizeof (fme7_apu_state_t) == 40 );

typedef struct nes_fme7_apu
{
	fme7_apu_state_t s;
	struct
	{
		blip_buffer_t* output;
		int last_amp;
	} oscs [fme7_osc_count];
	nes_time_t last_time;
	int last_bend; /* what the amplifier has added, not in any last_amp */
	blip_synth_t synth;
} nes_fme7_apu_t;

/* See Nes_Apu.h for reference */
void nes_fme7_apu_init( nes_fme7_apu_t* );
void nes_fme7_apu_reset( nes_fme7_apu_t* );
void nes_fme7_apu_run_until( nes_fme7_apu_t*, nes_time_t );
void nes_fme7_apu_write_data( nes_fme7_apu_t*, nes_time_t, int data );
void nes_fme7_apu_load_state( nes_fme7_apu_t*, fme7_apu_state_t const* );

#define nes_fme7_apu_treble_eq( apu, eq ) blip_synth_treble_eq( &(apu)->synth, eq )

#define nes_fme7_apu_osc_output( apu, i, b ) ((void) ((apu)->oscs [i].output = (b)))

/* Mask and addresses of registers */
#define FME7_ADDR_MASK  0xe000
#define FME7_DATA_ADDR  0xe000
#define FME7_LATCH_ADDR 0xc000

/* (addr & addr_mask) == latch_addr */
#define nes_fme7_apu_write_latch( apu, data ) ((void) ((apu)->s.latch = (data)))

/* (addr & addr_mask) == data_addr: nes_fme7_apu_write_data */

#define nes_fme7_apu_end_frame( apu, time ) {\
	if ( (time) > (apu)->last_time )\
		nes_fme7_apu_run_until( apu, time );\
	(apu)->last_time -= (time); }

#define nes_fme7_apu_save_state( apu, out ) ((void) (*(out) = (apu)->s))

#endif
