/* NES 2A03 APU sound chip emulator */

/* Nes_Snd_Emu 0.1.7 */

#ifndef NES_APU_H
#define NES_APU_H

#include "blargg_common.h"
#include "Blip_Buffer.h"
#include "apu_state.h"

struct nes_apu;

/* Oscillators */

typedef struct nes_osc
{
	blip_buffer_t* output;
	int length_counter;/* length counter (0 if unused by oscillator) */
	int delay;      /* delay until next (potential) transition */
	int last_amp;   /* last amplitude oscillator was outputting */
	uint8_t regs [4];
	uint8_t reg_written [4];
} nes_osc_t;

typedef struct nes_envelope
{
	nes_osc_t osc;
	int envelope;
	int env_delay;
} nes_envelope_t;

typedef struct nes_square
{
	nes_envelope_t env;
	int phase;
	int sweep_delay;
} nes_square_t;

typedef struct nes_triangle
{
	nes_osc_t osc;
	int phase;
	int linear_counter;
	blip_synth_t synth;
} nes_triangle_t;

typedef struct nes_noise
{
	nes_envelope_t env;
	int noise;
	blip_synth_t synth;
	int pal_mode;
} nes_noise_t;

typedef struct nes_dmc
{
	nes_osc_t osc; /* length_counter holds bytes remaining to play */
	int (*prg_reader)( void*, nes_addr_t );
	void* prg_reader_data;
	struct nes_apu* apu;
	int address;    /* address of next byte to read */
	int period;
	int buf;
	int bits_remain;
	int bits;
	int dac;
	nes_time_t next_irq;
	uint8_t buf_full;
	uint8_t silence;
	uint8_t irq_enabled;
	uint8_t irq_flag;
	uint8_t pal_mode;
	uint8_t nonlinear;
	blip_synth_t synth;
} nes_dmc_t;

/* The oscillators are indexed as follows: 0) Square 1, 1) Square 2,
2) Triangle, 3) Noise, 4) DMC. */
enum { nes_apu_osc_count = 5 };

#define NES_APU_START_ADDR  0x4000
#define NES_APU_END_ADDR    0x4017
#define NES_APU_STATUS_ADDR 0x4015

/* Returned by earliest_irq when no IRQ will occur / an IRQ is pending */
#define NES_APU_NO_IRQ      NES_TIME_NEVER
#define NES_APU_IRQ_WAITING 0

typedef struct nes_apu
{
	nes_osc_t*          oscs [nes_apu_osc_count];
	void (*irq_notifier)( void* user_data );
	void* irq_data;
	
	nes_time_t last_time; /* has been run until this time in current frame */
	nes_time_t last_dmc_time;
	nes_time_t earliest_irq;
	nes_time_t next_irq;
	int frame_period;
	int frame_delay; /* cycles until frame counter runs next */
	int frame; /* current frame (0-3) */
	int osc_enables;
	int frame_mode;
	int irq_flag;
	
	nes_square_t        square1;
	nes_square_t        square2;
	nes_noise_t         noise;
	nes_triangle_t      triangle;
	nes_dmc_t           dmc;
	blip_synth_t        square_synth; /* shared by squares */
} nes_apu_t;

void nes_apu_init( nes_apu_t* );

/* Set buffer to generate all sound into, or disable sound if NULL */
void nes_apu_output( nes_apu_t*, blip_buffer_t* );

/* All time values are the number of CPU clock cycles relative to the
beginning of the current time frame. Before resetting the CPU clock
count, call end_frame( last_cpu_time ). */

/* Write to register (0x4000-0x4017, except 0x4014 and 0x4016) */
void nes_apu_write_register( nes_apu_t*, nes_time_t, nes_addr_t, int data );

/* Read from status register at 0x4015 */
int nes_apu_read_status( nes_apu_t*, nes_time_t );

/* Run all oscillators up to specified time, end current time frame, then
start a new time frame at time 0. */
void nes_apu_end_frame( nes_apu_t*, nes_time_t );

/* Reset internal frame counter, registers, and all oscillators. Use PAL
timing if pal_timing is true, otherwise use NTSC timing. Set the DMC
oscillator's initial DAC value to initial_dmc_dac without any audible click. */
void nes_apu_reset( nes_apu_t*, int pal_timing, int initial_dmc_dac );

/* What the console's reset button does: silences all channels and restarts
the frame counter in its current mode. Channel registers keep their values. */
void nes_apu_soft_reset( nes_apu_t* );

/* Save/load exact emulation state */
void nes_apu_save_state( const nes_apu_t*, apu_state_t* out );
void nes_apu_load_state( nes_apu_t*, apu_state_t const* );

/* Set overall volume to the linear default */
void nes_apu_volume( nes_apu_t* );

/* Set volumes for output through the non-linear mixer */
/* What a step of the triangle then adds in the buffer */
enum { nes_apu_triangle_unit = 165 * 0x8000 };

/* Levels as nes_nonlin_table.h has them, for the triangle, noise and DMC, and with
'squares' set for those as well */
void nes_apu_enable_nonlinear( nes_apu_t*, int squares );

/* Set treble equalization */
void nes_apu_treble_eq( nes_apu_t*, const blip_eq_t* );

/* Count number of DMC reads that would occur if 'run_until( t )' were
executed. If last_read is not NULL, set *last_read to the earliest time that
'count_dmc_reads( time )' would result in the same result. */
int nes_apu_count_dmc_reads( const nes_apu_t*, nes_time_t t, nes_time_t* last_read );

/* Run DMC until specified time, so that any DMC memory reads can be
accounted for (i.e. inserting CPU wait states). */
void nes_apu_run_until( nes_apu_t*, nes_time_t );

/* Run everything until specified time */
void nes_apu_run_until_( nes_apu_t*, nes_time_t );

/* Set sound output of specific oscillator to buffer. If buffer is NULL,
the specified oscillator is muted and emulation accuracy is reduced. */
#define nes_apu_osc_output( apu, index, b ) \
	((void) ((apu)->oscs [index]->output = (b)))

/* Set memory reader callback used by DMC oscillator to fetch samples.
When callback is invoked, 'user_data' is passed unchanged as the first
parameter. */
#define nes_apu_dmc_reader( apu, func, user_data ) \
	((void) ((apu)->dmc.prg_reader_data = (user_data), (apu)->dmc.prg_reader = (func)))

/* Set IRQ time callback that is invoked when the time of earliest IRQ may
have changed, or NULL to disable. */
#define nes_apu_set_irq_notifier( apu, func, user_data ) \
	((void) ((apu)->irq_notifier = (func), (apu)->irq_data = (user_data)))

/* Time that APU-generated IRQ will occur if no further register reads or
writes occur. If IRQ is already pending, NES_APU_IRQ_WAITING. If no IRQ will
occur, NES_APU_NO_IRQ. */
#define nes_apu_earliest_irq( apu ) ((apu)->earliest_irq)

/* Time when next DMC memory read will occur */
#define nes_apu_next_dmc_read_time( apu ) \
	((apu)->dmc.osc.length_counter == 0 ? NES_APU_NO_IRQ : \
		(apu)->last_dmc_time + (apu)->dmc.osc.delay + \
		(nes_time_t) ((apu)->dmc.bits_remain - 1) * (apu)->dmc.period)

#endif
