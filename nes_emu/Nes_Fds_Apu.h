/* Famicom Disk System sound chip emulator */

#ifndef NES_FDS_APU_H
#define NES_FDS_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

/* Registers are at $4080-$408A, the wave at $4040-$407F. There is one channel:
a wave of 64 samples whose pitch a second one bends. Both advance, or not,
every 16 CPU cycles. */
enum { fds_osc_count = 1 };
enum { fds_reg_count = 11 };
enum { fds_apu_state_size = 128 };

typedef struct nes_fds_apu
{
	uint8_t wave [64];      /* 6 bits */
	uint8_t bends [32];     /* 3 bits: what each does to the pitch */
	uint8_t regs [fds_reg_count];
	uint8_t gains [2];      /* of the volume, and of the bend; 6 bits */
	uint8_t volume;         /* what the wave has; changes when that starts over */
	uint8_t bend;           /* 7 bits, signed */
	uint32_t wave_pos;      /* 24 bits, of which the first 6 select a sample */
	uint32_t bend_pos;      /* 18 bits, of which the first 5 select an entry */
	int delay;              /* until both advance */
	int env_delays [2];     /* until the gains change */
	int32_t pitch;          /* what is added to wave_pos */
	int32_t amp;
	int32_t last_amp;       /* what the output has */
	nes_time_t last_time;
	blip_buffer_t* output;
	blip_synth_t synth;
} nes_fds_apu_t;

void nes_fds_apu_init( nes_fds_apu_t* );
void nes_fds_apu_reset( nes_fds_apu_t* );
void nes_fds_apu_end_frame( nes_fds_apu_t*, nes_time_t );

/* Both take $4040-$408A, and reads $4090-$4097 as well. A read gives the bits
that there are; -1 is for none. */
void nes_fds_apu_write( nes_fds_apu_t*, nes_time_t, nes_addr_t, int data );
int nes_fds_apu_read( nes_fds_apu_t*, nes_time_t, nes_addr_t );

/* fds_apu_state_size bytes, the same on any host */
void nes_fds_apu_save_state( const nes_fds_apu_t*, uint8_t* out );
void nes_fds_apu_load_state( nes_fds_apu_t*, uint8_t const* in );

#define nes_fds_apu_treble_eq( apu, eq ) blip_synth_treble_eq( &(apu)->synth, eq )

#endif
