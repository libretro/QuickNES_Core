/* NES APU state snapshot support */

/* Nes_Snd_Emu 0.1.7 */

#ifndef APU_STATE_H
#define APU_STATE_H

#include "blargg_common.h"

typedef uint8_t apu_env_state_t [3]; /* delay, env, written */

typedef struct apu_square_state
{
	uint16_t delay;
	apu_env_state_t env;
	uint8_t length_counter;
	uint8_t phase;
	uint8_t swp_delay;
	uint8_t swp_reset;
	uint8_t frame_irq; /* of square1: 1 + cycles from the frame counter to its interrupt, 0 if unknown;
			of square2: cycles until one that waits is seen */
} apu_square_state_t;

typedef struct apu_state
{
	struct
	{
		uint8_t w40xx [0x14]; /* $4000-$4013 */
		uint8_t w4015; /* enables */
		uint8_t w4017; /* mode */
		uint16_t frame_delay;
		uint8_t frame_step;
		uint8_t irq_flag;
	} apu;
	
	apu_square_state_t square1;
	apu_square_state_t square2;
	
	struct
	{
		uint16_t delay;
		uint8_t length_counter;
		uint8_t phase;
		uint8_t linear_counter;
		uint8_t linear_mode;
	} triangle;
	
	struct
	{
		uint16_t delay;
		apu_env_state_t env;
		uint8_t length_counter;
		uint16_t shift_reg;
	} noise;
	
	struct
	{
		uint16_t delay;
		uint16_t remain;
		uint16_t addr;
		uint8_t buf;
		uint8_t bits_remain;
		uint8_t bits;
		uint8_t buf_full;
		uint8_t silence;
		uint8_t irq_flag;
	} dmc;
} apu_state_t;

NES_STATIC_ASSERT( apu_state_size_check, sizeof (apu_state_t) == 72 );

#endif
