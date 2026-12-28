/* NES non-linear audio buffers */

/* Nes_Emu 0.7.0 */

#ifndef NES_BUFFER_H
#define NES_BUFFER_H

#include "Multi_Buffer.h"
#include "Effects_Buffer.h"

struct nes_apu;

/* Shapes the triangle/noise/DMC mix through the 2A03's non-linear DAC curve. With
nes_buffer_t, 'prev' is what both DACs give, and 'squares' is for the other one. */
typedef struct nes_nonlinearizer
{
	struct nes_apu* apu;
	int32_t accum;
	int32_t prev;
	int32_t squares;
	int32_t extra_accum;
	int32_t extra_squares;
	int32_t extra_prev;
	int extra_valid; /* see Blip_Buffer.h */
	int enabled;
} nes_nonlinearizer_t;

/* Mono buffer with non-linear sound */
typedef struct nes_buffer
{
	multi_buffer_t base;
	nes_nonlinearizer_t nonlin;
	blip_buffer_t buf; /* squares */
	blip_buffer_t tnd; /* triangle, noise and DMC */
	blip_buffer_t ext; /* other sound chips, if there are any */
	int uses_ext;
} nes_buffer_t;

void nes_buffer_init( nes_buffer_t* );

/* Enable/disable non-linear output */
void nes_buffer_enable_nonlinearity( nes_buffer_t*, int enabled );

/* Effects_Buffer with non-linear sound; outputs stereo sample pairs */
typedef struct nes_effects_buffer
{
	effects_buffer_t base;
	nes_nonlinearizer_t nonlin;
} nes_effects_buffer_t;

void nes_effects_buffer_init( nes_effects_buffer_t* );

/* Enable/disable non-linear output */
void nes_effects_buffer_enable_nonlinearity( nes_effects_buffer_t*, int enabled );

/* See Effects_Buffer.h for reference */
void nes_effects_buffer_config( nes_effects_buffer_t*, const effects_config_t* );

#endif
