/* Konami VRC6 sound chip emulator */

/* Nes_Snd_Emu 0.1.7 */

#ifndef NES_VRC6_APU_H
#define NES_VRC6_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

enum { vrc6_osc_count = 3 };
enum { vrc6_reg_count = 3 };

/* Oscillator 0 write-only registers are at $9000-$9002
   Oscillator 1 write-only registers are at $A000-$A002
   Oscillator 2 write-only registers are at $B000-$B002 */
#define VRC6_BASE_ADDR 0x9000
#define VRC6_ADDR_STEP 0x1000

typedef struct vrc6_osc
{
	blip_buffer_t* output;
	int delay;
	int last_amp;
	int phase;
	int amp; /* only used by saw */
	uint8_t regs [3];
} vrc6_osc_t;

typedef struct nes_vrc6_apu
{
	vrc6_osc_t oscs [vrc6_osc_count];
	nes_time_t last_time;
	blip_synth_t saw_synth;
	blip_synth_t square_synth;
} nes_vrc6_apu_t;

typedef struct vrc6_apu_state
{
	uint8_t regs [3] [3];
	uint8_t saw_amp;
	uint16_t delays [3];
	uint8_t phases [3];
	uint8_t unused;
} vrc6_apu_state_t;

NES_STATIC_ASSERT( vrc6_apu_state_size_check, sizeof (vrc6_apu_state_t) == 20 );

/* See Nes_Apu.h for reference */
void nes_vrc6_apu_init( nes_vrc6_apu_t* );
void nes_vrc6_apu_reset( nes_vrc6_apu_t* );
void nes_vrc6_apu_end_frame( nes_vrc6_apu_t*, nes_time_t );
void nes_vrc6_apu_save_state( const nes_vrc6_apu_t*, vrc6_apu_state_t* );
void nes_vrc6_apu_load_state( nes_vrc6_apu_t*, vrc6_apu_state_t const* );
void nes_vrc6_apu_write_osc( nes_vrc6_apu_t*, nes_time_t, int osc, int reg, int data );

#define nes_vrc6_apu_osc_output( apu, i, b ) ((void) ((apu)->oscs [i].output = (b)))

#define nes_vrc6_apu_treble_eq( apu, eq ) \
	(blip_synth_treble_eq( &(apu)->saw_synth, eq ), \
	 blip_synth_treble_eq( &(apu)->square_synth, eq ))

#endif
