/* Blip_Buffer 0.4.0. http://www.slack.net/~ant/ */

#include "Blip_Buffer.h"

/* Copyright (C) 2003-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

#include "blip_kernels.h"

void blip_buffer_init( blip_buffer_t* b )
{
	b->buffer = NULL;
	b->factor = 0x7FFFFFFF;
	b->offset = 0;
	b->buffer_size = 0;
	b->reader_accum = 0;
	b->sample_rate = 0;
	b->clock_rate = 0;
	b->bass_shift = 0;
	b->bass_freq = 16;
	b->length = 0;
	
	b->extra_offset = 0;
	b->extra_reader_accum = 0;
	b->extra_live = 0;
	b->extra_length = 0;
	b->extra_valid = 0;
}

void blip_buffer_free( blip_buffer_t* b )
{
	free( b->buffer );
	b->buffer = NULL;
	b->buffer_size = 0;
}

void blip_buffer_clear( blip_buffer_t* b, int entire_buffer )
{
	int32_t count = (entire_buffer ? b->buffer_size : blip_buffer_samples_avail( b ));
	b->offset = 0;
	b->reader_accum = 0;
	if ( b->buffer )
		memset( b->buffer, 0, (size_t) (count + BLIP_BUFFER_EXTRA) * sizeof (blip_buf_t) );
}

static blip_resampled_time_t blip_clock_rate_factor( const blip_buffer_t* b, int32_t clock_rate )
{
	/* factor = round( sample_rate / clock_rate * 2^BLIP_BUFFER_ACCURACY ),
	computed as an exact 64-bit integer */
	int64_t num = ((int64_t) b->sample_rate << BLIP_BUFFER_ACCURACY) + clock_rate / 2;
	return (blip_resampled_time_t) (num / clock_rate);
}

void blip_buffer_set_clock_rate( blip_buffer_t* b, int32_t cps )
{
	b->clock_rate = cps;
	b->factor = blip_clock_rate_factor( b, cps );
}

void blip_buffer_bass_freq( blip_buffer_t* b, int freq )
{
	int shift = 31;
	b->bass_freq = freq;
	if ( freq > 0 )
	{
		int32_t f = (freq << 16) / b->sample_rate;
		shift = 13;
		while ( (f >>= 1) && --shift ) { }
	}
	b->bass_shift = shift;
}

nes_err_t blip_buffer_set_sample_rate( blip_buffer_t* b, int32_t new_rate, int msec )
{
	/* start with maximum length that resampled time can represent */
	int32_t new_size = (int32_t) (0xFFFFFFFFu >> BLIP_BUFFER_ACCURACY) - BLIP_BUFFER_EXTRA - 64;
	if ( msec != 0 )
	{
		int32_t s = (int32_t) (((int64_t) new_rate * (msec + 1) + 999) / 1000);
		if ( s < new_size )
			new_size = s;
	}
	
	if ( b->buffer_size != new_size )
	{
		void* p = realloc( b->buffer, (size_t) (new_size + BLIP_BUFFER_EXTRA) * sizeof (blip_buf_t) );
		if ( !p )
			return "Out of memory";
		b->buffer = (blip_buf_t*) p;
	}
	
	b->buffer_size = new_size;
	/* update things based on the sample rate */
	b->sample_rate = new_rate;
	b->length = (int) ((int64_t) new_size * 1000 / new_rate - 1);
	if ( b->clock_rate )
		blip_buffer_set_clock_rate( b, b->clock_rate );
	blip_buffer_bass_freq( b, b->bass_freq );
	
	blip_buffer_clear( b, 1 );
	
	return 0;
}

int32_t blip_buffer_count_samples( const blip_buffer_t* b, blip_time_t t )
{
	uint32_t last_sample  = blip_buffer_resampled_time( b, t ) >> BLIP_BUFFER_ACCURACY;
	uint32_t first_sample = b->offset >> BLIP_BUFFER_ACCURACY;
	return (int32_t) (last_sample - first_sample);
}

blip_time_t blip_buffer_count_clocks( const blip_buffer_t* b, int32_t count )
{
	blip_resampled_time_t time;
	if ( count > b->buffer_size )
		count = b->buffer_size;
	time = (blip_resampled_time_t) count << BLIP_BUFFER_ACCURACY;
	return (blip_time_t) ((time - b->offset + b->factor - 1) / b->factor);
}

void blip_buffer_remove_samples( blip_buffer_t* b, int32_t count )
{
	if ( count )
	{
		int32_t remain;
		blip_buffer_remove_silence( b, count );
		
		/* copy remaining samples to beginning and clear old samples */
		remain = blip_buffer_samples_avail( b ) + BLIP_BUFFER_EXTRA;
		memmove( b->buffer, b->buffer + count, (size_t) remain * sizeof (blip_buf_t) );
		memset( b->buffer + remain, 0, (size_t) count * sizeof (blip_buf_t) );
	}
}

int32_t blip_buffer_read_samples( blip_buffer_t* b, blip_sample_t* out, int32_t max_samples, int step )
{
	int32_t count = blip_buffer_samples_avail( b );
	if ( count > max_samples )
		count = max_samples;
	
	if ( count )
	{
		enum { sample_shift = BLIP_SAMPLE_BITS - 16 };
		int const bass_shift = b->bass_shift;
		int32_t accum = b->reader_accum;
		const blip_buf_t* in = b->buffer;
		int32_t n;
		
		if ( out )
		{
			for ( n = count; n--; )
			{
				int32_t s = accum >> sample_shift;
				accum -= accum >> bass_shift;
				accum += *in++;
				BLIP_CLAMP( s )
				*out = (blip_sample_t) s;
				out += step;
			}
		}
		else
		{
			/* only run accumulator, do not output anything */
			for ( n = count; n--; )
			{
				accum -= accum >> bass_shift;
				accum += *in++;
			}
		}
		
		b->reader_accum = accum;
		blip_buffer_remove_samples( b, count );
	}
	return count;
}

int32_t blip_buffer_read_samples_dup( blip_buffer_t* b, blip_sample_t* out, int32_t max_samples )
{
	int32_t count = blip_buffer_samples_avail( b );
	if ( count > max_samples )
		count = max_samples;
	
	if ( count )
	{
		enum { sample_shift = BLIP_SAMPLE_BITS - 16 };
		int const bass_shift = b->bass_shift;
		int32_t accum = b->reader_accum;
		const blip_buf_t* in = b->buffer;
		int32_t n;
		
		for ( n = count; n--; )
		{
			int32_t s = accum >> sample_shift;
			accum -= accum >> bass_shift;
			accum += *in++;
			BLIP_CLAMP( s )
			out [0] = (blip_sample_t) s;
			out [1] = (blip_sample_t) s;
			out += 2;
		}
		
		b->reader_accum = accum;
		blip_buffer_remove_samples( b, count );
	}
	return count;
}

void blip_buffer_mix_samples( blip_buffer_t* b, blip_sample_t const* in, int32_t count )
{
	enum { sample_shift = BLIP_SAMPLE_BITS - 16 };
	blip_buf_t* out = b->buffer + (b->offset >> BLIP_BUFFER_ACCURACY) + BLIP_WIDEST_IMPULSE / 2;
	int32_t prev = 0;
	while ( count-- )
	{
		int32_t s = (int32_t) *in++ << sample_shift;
		*out += s - prev;
		prev = s;
		++out;
	}
	*out -= prev;
}

void blip_buffer_save_audio_state( blip_buffer_t* b )
{
	/* Save the live portion of the buffer (samples_avail + the impulse
	tail), bounded by the snapshot area's capacity. */
	int32_t live = blip_buffer_samples_avail( b ) + BLIP_BUFFER_EXTRA;
	if ( live > BLIP_EXTRA_BUFFER_SIZE )
		live = BLIP_EXTRA_BUFFER_SIZE;
	if ( live < 0 || !b->buffer )
		live = 0;
	b->extra_length = b->length;
	b->extra_offset = b->offset;
	b->extra_reader_accum = b->reader_accum;
	b->extra_live = live;
	if ( live )
		memcpy( b->extra_buffer, b->buffer, (size_t) live * sizeof (blip_buf_t) );
	b->extra_valid = 1;
}

void blip_buffer_restore_audio_state( blip_buffer_t* b )
{
	if ( !b->extra_valid )
		return; /* no snapshot was taken in this buffer's lifetime */
	b->length = b->extra_length;
	b->offset = b->extra_offset;
	b->reader_accum = b->extra_reader_accum;
	if ( b->buffer && b->buffer_size > 0 )
	{
		int32_t copy = b->extra_live;
		if ( copy > b->buffer_size )
			copy = b->buffer_size;
		memcpy( b->buffer, b->extra_buffer, (size_t) copy * sizeof (blip_buf_t) );
		/* Beyond the snapshot, the buffer may still hold samples written by
		the emulation that ran between save and restore. Clear them so the
		restored read state is exact. */
		if ( copy < b->buffer_size )
			memset( b->buffer + copy, 0,
					(size_t) (b->buffer_size - copy) * sizeof (blip_buf_t) );
	}
}

/* blip_synth_t */

void blip_synth_init( blip_synth_t* s, int quality )
{
	s->buf = NULL;
	s->impulses = s->attenuated;
	s->volume_unit_q30 = 0;
	s->kernel_unit = 0;
	s->last_amp = 0;
	s->delta_factor = 0;
	s->width = quality;
}

#define IMPULSES_SIZE( s ) (BLIP_RES / 2 * (s)->width + 1)

/* The reference (float) kernel math lives in the offline generator
tools/gen_blip_kernels.c, which produced blip_kernels.h. The library itself
contains no floating point. */

static void blip_synth_adjust_impulse( blip_synth_t* s )
{
	/* sum pairs for each phase and add error correction to end of first half */
	int const size = IMPULSES_SIZE( s );
	int16_t* const impulses = s->attenuated;
	int p;
	for ( p = BLIP_RES; p-- >= BLIP_RES / 2; )
	{
		int p2 = BLIP_RES - 2 - p;
		int32_t error = s->kernel_unit;
		int i;
		for ( i = 1; i < size; i += BLIP_RES )
		{
			error -= impulses [i + p ];
			error -= impulses [i + p2];
		}
		if ( p == p2 )
			error /= 2; /* phase = 0.5 impulse uses same half for both sides */
		impulses [size - BLIP_RES + p] += (int16_t) error;
	}
}

/* Selects the deterministic baked base kernel for a known (width, treble,
rolloff, sample_rate) combo. */
static void blip_synth_load_baked_kernel( blip_synth_t* s, blip_eq_t const* eq )
{
	int n = 0;
	const short* k = 0;
	/* All EQ presets leave cutoff_freq at 0; anything else is off-menu. */
	if ( eq->cutoff_freq == 0 )
		k = blip_lookup_kernel( s->width, eq->treble, eq->rolloff_freq, eq->sample_rate, &n );
	if ( !k || n != IMPULSES_SIZE( s ) )
	{
		/* Off-menu combo (never requested in normal operation): fall back to
		the canonical 'nes' kernel @44100 for this width, which is always
		baked. */
		k = blip_lookup_kernel( s->width, -1, 80, 44100, &n );
		if ( !k || n != IMPULSES_SIZE( s ) )
			return;
	}
	s->impulses = k;
	s->kernel_unit = 32768; /* matches the baked (post-adjust_impulse) state */
}

static void blip_synth_volume_unit( blip_synth_t* s, int64_t unit_q30 );

void blip_synth_treble_eq( blip_synth_t* s, blip_eq_t const* eq )
{
	int64_t vol;
	blip_synth_load_baked_kernel( s, eq );
	
	/* volume might require rescaling */
	vol = s->volume_unit_q30;
	if ( vol )
	{
		s->volume_unit_q30 = 0;
		blip_synth_volume_unit( s, vol );
	}
}

static void blip_synth_volume_unit( blip_synth_t* s, int64_t unit_q30 )
{
	if ( unit_q30 != s->volume_unit_q30 )
	{
		int64_t factor_q16;
		
		/* use default eq if it hasn't been set yet */
		if ( !s->kernel_unit )
		{
			blip_eq_t eq;
			eq.treble = -8;
			eq.rolloff_freq = 0;
			eq.sample_rate = 44100;
			eq.cutoff_freq = 0;
			blip_synth_treble_eq( s, &eq );
		}
		
		s->volume_unit_q30 = unit_q30;
		
		/* factor(real) = unit * 2^BLIP_SAMPLE_BITS / kernel_unit. With unit
		stored in Q30, factor == unit_q30 / kernel_unit; carry it in Q16
		fixed for the attenuation test and the final round. */
		factor_q16 = (unit_q30 << 16) / s->kernel_unit;
		
		if ( factor_q16 > 0 )
		{
			int shift = 0;
			
			/* if unit is really small, might need to attenuate kernel; the
			factor is at least 8 to round it well */
			while ( factor_q16 < ((int64_t) 8 << 16) )
			{
				shift++;
				factor_q16 <<= 1;
			}
			
			if ( shift )
			{
				/* keep values positive to avoid round-towards-zero of
				sign-preserving right shift for negative values */
				int32_t offset = 0x8000 + (1 << (shift - 1));
				int32_t offset2 = 0x8000 >> shift;
				const int16_t* in = s->impulses;
				int i;
				s->kernel_unit >>= shift;
				for ( i = IMPULSES_SIZE( s ); i--; )
					s->attenuated [i] = (int16_t) (((in [i] + offset) >> shift) - offset2);
				s->impulses = s->attenuated;
				blip_synth_adjust_impulse( s );
			}
		}
		s->delta_factor = (int) ((factor_q16 + (1 << 15)) >> 16); /* round(factor) */
	}
}

void blip_synth_volume( blip_synth_t* s, int64_t v_q30, int range )
{
	blip_synth_volume_unit( s, v_q30 / (range < 0 ? -range : range) );
}
