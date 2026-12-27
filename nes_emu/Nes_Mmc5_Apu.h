/* Sound of the Nintendo MMC5: two squares like those of the APU, and samples of 8 bits */

#ifndef NES_MMC5_APU_H
#define NES_MMC5_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

enum { mmc5_square_count = 2 };
enum { mmc5_osc_count    = 3 };

typedef struct mmc5_square
{
	uint8_t regs [4];
	uint8_t length;
	uint8_t envelope;
	uint8_t env_delay;
	uint8_t restarted;  /* 1 if the envelope starts at the next step */
	uint8_t phase;
	uint8_t unused;
	uint8_t delay [2];  /* cycles until the next phase */
} mmc5_square_t;

/* Just bytes, so it is the same everywhere */
typedef struct mmc5_apu_state
{
	mmc5_square_t squares [mmc5_square_count];
	uint8_t enables;         /* $5015 */
	uint8_t pcm_mode;        /* $5010 */
	uint8_t pcm;             /* $5011 */
	uint8_t pcm_tripped;     /* 1 if the last sample was 0 and $5010 wasn't read since */
	uint8_t step_delay [2];  /* cycles until envelopes and lengths step, 0 at first */
} mmc5_apu_state_t;

NES_STATIC_ASSERT( mmc5_apu_state_size_check, sizeof (mmc5_apu_state_t) == 30 );

typedef struct nes_mmc5_apu
{
	mmc5_apu_state_t* s; /* where the mapper has it */
	nes_time_t last_time;
	blip_buffer_t* outputs [mmc5_osc_count];
	int last_amps [mmc5_osc_count];
	blip_synth_t square_synth;
	blip_synth_t pcm_synth;
} nes_mmc5_apu_t;

void nes_mmc5_apu_init( nes_mmc5_apu_t*, mmc5_apu_state_t* );

/* After the state was cleared or loaded */
void nes_mmc5_apu_reset( nes_mmc5_apu_t* );

void nes_mmc5_apu_end_frame( nes_mmc5_apu_t*, nes_time_t );

/* addr is $5000 to $5015 */
void nes_mmc5_apu_write( nes_mmc5_apu_t*, nes_time_t, unsigned addr, int data );
int nes_mmc5_apu_read_status( nes_mmc5_apu_t*, nes_time_t );

/* Sets the level of the samples. 0 is for an interrupt, and leaves it as it is. */
void nes_mmc5_apu_sample( nes_mmc5_apu_t*, nes_time_t, int data );

/* Samples are what the CPU reads from $8000-$BFFF, rather than writes to $5011 */
#define nes_mmc5_apu_reads( apu ) ((apu)->s->pcm_mode & 1)

#define nes_mmc5_apu_irq( apu ) ((apu)->s->pcm_tripped && ((apu)->s->pcm_mode & 0x80))

#define nes_mmc5_apu_osc_output( apu, i, b ) ((void) ((apu)->outputs [i] = (b)))

#define nes_mmc5_apu_treble_eq( apu, eq ) \
	(blip_synth_treble_eq( &(apu)->square_synth, eq ), \
	 blip_synth_treble_eq( &(apu)->pcm_synth, eq ))

#endif
