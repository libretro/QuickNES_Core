/* Namco 106 sound chip emulator */

/* Nes_Snd_Emu 0.1.7 */

#ifndef NES_NAMCO_APU_H
#define NES_NAMCO_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

enum { namco_osc_count = 8 };
enum { namco_reg_count = 0x80 };

/* Read/write data register is at 0x4800 */
#define NAMCO_DATA_REG_ADDR 0x4800

/* Write-only address register is at 0xF800 */
#define NAMCO_ADDR_REG_ADDR 0xF800

typedef struct namco_osc
{
	blip_buffer_t* output;
	int32_t delay;      /* clocks until its next turn */
	int32_t last_amp;
} namco_osc_t;

typedef struct nes_namco_apu
{
	namco_osc_t oscs [namco_osc_count];
	nes_time_t last_time;
	int addr_reg;
	int level;  /* of the chip on its board */
	int on;
	uint8_t reg [namco_reg_count];
	blip_synth_t synth;
} nes_namco_apu_t;

typedef struct namco_state
{
	uint8_t regs [0x80];
	uint8_t addr;
	uint8_t in_turns;   /* 1 if phases are in regs and delays in clocks */
	uint8_t positions [8];
	uint32_t delays [8];
} namco_state_t;

NES_STATIC_ASSERT( namco_state_size_check, sizeof (namco_state_t) == 172 );

/* See Nes_Apu.h for reference. */
void nes_namco_apu_init( nes_namco_apu_t*, int submapper );
void nes_namco_apu_enable( nes_namco_apu_t*, nes_time_t, int on );
void nes_namco_apu_reset( nes_namco_apu_t* );
void nes_namco_apu_end_frame( nes_namco_apu_t*, nes_time_t );
void nes_namco_apu_write_data( nes_namco_apu_t*, nes_time_t, int );
int nes_namco_apu_read_data( nes_namco_apu_t*, nes_time_t );
void nes_namco_apu_save_state( const nes_namco_apu_t*, namco_state_t* out );
void nes_namco_apu_load_state( nes_namco_apu_t*, namco_state_t const* );

#define nes_namco_apu_treble_eq( apu, eq ) blip_synth_treble_eq( &(apu)->synth, eq )

#define nes_namco_apu_write_addr( apu, v ) ((void) ((apu)->addr_reg = (v)))

#define nes_namco_apu_osc_output( apu, i, b ) ((void) ((apu)->oscs [i].output = (b)))

#endif
