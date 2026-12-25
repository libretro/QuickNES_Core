/* Game_Music_Emu 0.3.0. http://www.slack.net/~ant/ */

#include "Effects_Buffer.h"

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

#define FIXED_ONE       ((effects_fixed_t) 1 << 15) /* 1.0 in Q15 */
#define FMUL( x, y )    ((int) (((int64_t) (x) * (y)) >> 15))

/* both must be powers of 2 */
enum { echo_size = 4096 };
enum { echo_mask = echo_size - 1 };

enum { reverb_size = 8192 * 2 };
enum { reverb_mask = reverb_size - 1 };

void effects_config_default( effects_config_t* c )
{
	c->pan_1           = -4915; /* -0.15 */
	c->pan_2           =  4915; /*  0.15 */
	c->reverb_delay    = 88;    /* msec */
	c->reverb_level    = 3932;  /* 0.12 */
	c->echo_delay      = 61;    /* msec */
	c->echo_level      = 3277;  /* 0.10 */
	c->delay_variance  = 18;    /* msec */
	c->effects_enabled = 0;
}

void effects_buffer_set_depth( effects_buffer_t* eb, int depth_q15 )
{
	effects_config_t c;
	/* depth is Q15 (1<<15 == 1.0); pans scale by 0.6, reverb by 0.5, echo by 0.30 */
	int64_t f = depth_q15;
	c.pan_1             = (effects_fixed_t) ((-19661 * f) >> 15); /* -0.6 * depth */
	c.pan_2             = (effects_fixed_t) (( 19661 * f) >> 15); /*  0.6 * depth */
	c.reverb_delay      = 88;
	c.echo_delay        = 61;
	if ( f > (1 << 14) )
		f = 1 << 14; /* clamp depth to 0.5 for extreme reverb/echo */
	c.reverb_level      = (effects_fixed_t) ((16384 * f) >> 15); /* 0.5  * depth */
	c.echo_level        = (effects_fixed_t) (( 9830 * f) >> 15); /* 0.30 * depth */
	c.delay_variance    = 18;
	c.effects_enabled   = ( depth_q15 > 0 );
	effects_buffer_config( eb, &c );
}

void effects_buffer_init( effects_buffer_t* eb, const multi_buffer_vt_t* vt, int center_only )
{
	int i;
	multi_buffer_init( &eb->base, vt, 2 );
	for ( i = 0; i < effects_max_buf_count; i++ )
		blip_buffer_init( &eb->bufs [i] );
	
	eb->buf_count = center_only ? effects_max_buf_count - 4 : effects_max_buf_count;
	
	eb->echo_buf = NULL;
	eb->echo_pos = 0;
	
	eb->reverb_buf = NULL;
	eb->reverb_pos = 0;
	
	eb->extra_echo_buf = NULL;
	eb->extra_reverb_buf = NULL;
	eb->extra_echo_pos = 0;
	eb->extra_reverb_pos = 0;
	eb->extra_valid = 0;
	
	eb->stereo_remain = 0;
	eb->effect_remain = 0;
	eb->effects_enabled = 0;
	effects_config_default( &eb->config );
	effects_buffer_set_depth( eb, 0 );
}

void effects_buffer_destroy( multi_buffer_t* mb )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	for ( i = 0; i < effects_max_buf_count; i++ )
		blip_buffer_free( &eb->bufs [i] );
	free( eb->reverb_buf );
	eb->reverb_buf = NULL;
	eb->echo_buf = NULL;
	eb->extra_reverb_buf = NULL;
	eb->extra_echo_buf = NULL;
}

void effects_buffer_clear( multi_buffer_t* mb )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	eb->stereo_remain = 0;
	eb->effect_remain = 0;
	if ( eb->reverb_buf )
	{
		/* reverb_buf and echo_buf are adjacent */
		memset( eb->reverb_buf, 0, (reverb_size + echo_size) * sizeof (blip_sample_t) );
	}
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_clear( &eb->bufs [i], 1 );
}

nes_err_t effects_buffer_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	
	if ( !eb->reverb_buf )
	{
		/* live delay lines first, then their snapshots */
		blip_sample_t* p = (blip_sample_t*) calloc( (reverb_size + echo_size) * 2, sizeof (blip_sample_t) );
		if ( !p )
			return "Out of memory";
		eb->reverb_buf       = p;
		eb->echo_buf         = p + reverb_size;
		eb->extra_reverb_buf = p + reverb_size + echo_size;
		eb->extra_echo_buf   = p + reverb_size * 2 + echo_size;
	}
	
	for ( i = 0; i < eb->buf_count; i++ )
	{
		nes_err_t err = blip_buffer_set_sample_rate( &eb->bufs [i], rate, msec );
		if ( err )
			return err;
	}
	
	/* delays depend on the sample rate */
	mb->sample_rate = eb->bufs [0].sample_rate;
	mb->length = eb->bufs [0].length;
	effects_buffer_config( eb, &eb->config );
	mb->vt->clear( mb );
	
	return 0;
}

void effects_buffer_clock_rate( multi_buffer_t* mb, int32_t rate )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_set_clock_rate( &eb->bufs [i], rate );
}

void effects_buffer_bass_freq( multi_buffer_t* mb, int freq )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_bass_freq( &eb->bufs [i], freq );
}

void effects_buffer_channel( multi_buffer_t* mb, int i, multi_channel_t* out )
{
	*out = ((effects_buffer_t*) mb)->channels [i % effects_chan_count];
}

#define PIN_RANGE( n, max, min ) ((n) < (min) ? (min) : (n) > (max) ? (max) : (n))

void effects_buffer_config( effects_buffer_t* eb, const effects_config_t* cfg )
{
	int i;
	
	eb->base.channels_changed_count++;
	
	/* clear echo and reverb buffers */
	if ( !eb->config.effects_enabled && cfg->effects_enabled && eb->reverb_buf )
		memset( eb->reverb_buf, 0, (reverb_size + echo_size) * sizeof (blip_sample_t) );
	
	if ( cfg != &eb->config )
		eb->config = *cfg;
	
	if ( eb->config.effects_enabled )
	{
		int32_t const sample_rate = eb->base.sample_rate;
		int delay_offset, reverb_sample_delay, echo_sample_delay, n;
		
		/* convert to internal format; pan/level fields are already Q15 */
		
		eb->chans.pan_1_levels [0] = FIXED_ONE - eb->config.pan_1;
		eb->chans.pan_1_levels [1] = (FIXED_ONE * 2) - eb->chans.pan_1_levels [0];
		
		eb->chans.pan_2_levels [0] = FIXED_ONE - eb->config.pan_2;
		eb->chans.pan_2_levels [1] = (FIXED_ONE * 2) - eb->chans.pan_2_levels [0];
		
		eb->chans.reverb_level = eb->config.reverb_level;
		eb->chans.echo_level = eb->config.echo_level;
		
		delay_offset = (int) ((int64_t) eb->config.delay_variance * sample_rate / 2000);
		
		reverb_sample_delay = (int) ((int64_t) eb->config.reverb_delay * sample_rate / 1000);
		n = reverb_size - (reverb_sample_delay - delay_offset) * 2;
		eb->chans.reverb_delay_l = PIN_RANGE( n, reverb_size - 2, 0 );
		n = reverb_size + 1 - (reverb_sample_delay + delay_offset) * 2;
		eb->chans.reverb_delay_r = PIN_RANGE( n, reverb_size - 1, 1 );
		
		echo_sample_delay = (int) ((int64_t) eb->config.echo_delay * sample_rate / 1000);
		n = echo_size - 1 - (echo_sample_delay - delay_offset);
		eb->chans.echo_delay_l = PIN_RANGE( n, echo_size - 1, 0 );
		n = echo_size - 1 - (echo_sample_delay + delay_offset);
		eb->chans.echo_delay_r = PIN_RANGE( n, echo_size - 1, 0 );
		
		/* set up outputs */
		for ( i = 0; i < effects_chan_count; i++ )
		{
			multi_channel_t* o = &eb->channels [i];
			if ( i < 2 )
			{
				o->center = &eb->bufs [i];
				o->left   = &eb->bufs [3];
				o->right  = &eb->bufs [4];
			}
			else
			{
				o->center = &eb->bufs [2];
				o->left   = &eb->bufs [5];
				o->right  = &eb->bufs [6];
			}
		}
	}
	else
	{
		/* set up outputs */
		for ( i = 0; i < effects_chan_count; i++ )
		{
			multi_channel_t* o = &eb->channels [i];
			o->center = &eb->bufs [0];
			o->left   = &eb->bufs [1];
			o->right  = &eb->bufs [2];
		}
	}
	
	if ( eb->buf_count < effects_max_buf_count )
	{
		for ( i = 0; i < effects_chan_count; i++ )
		{
			multi_channel_t* o = &eb->channels [i];
			o->left   = o->center;
			o->right  = o->center;
		}
	}
}

void effects_buffer_end_frame( multi_buffer_t* mb, blip_time_t clock_count, int stereo )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_end_frame( &eb->bufs [i], clock_count );
	
	if ( stereo && eb->buf_count == effects_max_buf_count )
		eb->stereo_remain = blip_buffer_samples_avail( &eb->bufs [0] ) + BLIP_OUTPUT_LATENCY;
	
	if ( eb->effects_enabled || eb->config.effects_enabled )
		eb->effect_remain = blip_buffer_samples_avail( &eb->bufs [0] ) + BLIP_OUTPUT_LATENCY;
	
	eb->effects_enabled = eb->config.effects_enabled;
}

int32_t effects_buffer_samples_avail( const multi_buffer_t* mb )
{
	return blip_buffer_samples_avail( &((const effects_buffer_t*) mb)->bufs [0] ) * 2;
}

static void effects_mix_mono( effects_buffer_t* eb, blip_sample_t* out, int32_t count )
{
	const blip_buf_t* in;
	int32_t accum;
	int const shift = eb->bufs [0].bass_shift;
	
	BLIP_READER_BEGIN( accum, in, &eb->bufs [0] );
	
	while ( count-- )
	{
		int s = BLIP_READER_READ( accum );
		BLIP_READER_NEXT( accum, in, shift );
		BLIP_CLAMP( s )
		out [0] = (blip_sample_t) s;
		out [1] = (blip_sample_t) s;
		out += 2;
	}
	
	BLIP_READER_END( accum, &eb->bufs [0] );
}

static void effects_mix_stereo( effects_buffer_t* eb, blip_sample_t* out, int32_t count )
{
	const blip_buf_t *l_in, *r_in, *c_in;
	int32_t l, r, c;
	int const shift = eb->bufs [0].bass_shift;
	
	BLIP_READER_BEGIN( l, l_in, &eb->bufs [1] );
	BLIP_READER_BEGIN( r, r_in, &eb->bufs [2] );
	BLIP_READER_BEGIN( c, c_in, &eb->bufs [0] );
	
	while ( count-- )
	{
		int cs = BLIP_READER_READ( c );
		int left = cs + BLIP_READER_READ( l );
		int right = cs + BLIP_READER_READ( r );
		BLIP_READER_NEXT( c, c_in, shift );
		BLIP_READER_NEXT( l, l_in, shift );
		BLIP_READER_NEXT( r, r_in, shift );
		
		BLIP_CLAMP( left )
		BLIP_CLAMP( right )
		
		out [0] = (blip_sample_t) left;
		out [1] = (blip_sample_t) right;
		out += 2;
	}
	
	BLIP_READER_END( c, &eb->bufs [0] );
	BLIP_READER_END( r, &eb->bufs [2] );
	BLIP_READER_END( l, &eb->bufs [1] );
}

static void effects_mix_mono_enhanced( effects_buffer_t* eb, blip_sample_t* out, int32_t count )
{
	const blip_buf_t *sq1_in, *sq2_in, *center_in;
	int32_t sq1, sq2, center;
	int const shift = eb->bufs [2].bass_shift;
	
	/* everything the loop reads is held in locals so the stores to the delay
	lines can't force reloads */
	blip_sample_t* const reverb_buf = eb->reverb_buf;
	blip_sample_t* const echo_buf = eb->echo_buf;
	effects_fixed_t const pan_1_l = eb->chans.pan_1_levels [0];
	effects_fixed_t const pan_1_r = eb->chans.pan_1_levels [1];
	effects_fixed_t const pan_2_l = eb->chans.pan_2_levels [0];
	effects_fixed_t const pan_2_r = eb->chans.pan_2_levels [1];
	effects_fixed_t const reverb_level = eb->chans.reverb_level;
	effects_fixed_t const echo_level = eb->chans.echo_level;
	int const reverb_delay_l = eb->chans.reverb_delay_l;
	int const reverb_delay_r = eb->chans.reverb_delay_r;
	int const echo_delay_l = eb->chans.echo_delay_l;
	int const echo_delay_r = eb->chans.echo_delay_r;
	int echo_pos = eb->echo_pos;
	int reverb_pos = eb->reverb_pos;
	
	BLIP_READER_BEGIN( sq1, sq1_in, &eb->bufs [0] );
	BLIP_READER_BEGIN( sq2, sq2_in, &eb->bufs [1] );
	BLIP_READER_BEGIN( center, center_in, &eb->bufs [2] );
	
	while ( count-- )
	{
		int sum1_s = BLIP_READER_READ( sq1 );
		int sum2_s = BLIP_READER_READ( sq2 );
		int new_reverb_l, new_reverb_r, sum3_s, left, right;
		
		BLIP_READER_NEXT( sq1, sq1_in, shift );
		BLIP_READER_NEXT( sq2, sq2_in, shift );
		
		new_reverb_l = FMUL( sum1_s, pan_1_l ) + FMUL( sum2_s, pan_2_l ) +
				reverb_buf [(reverb_pos + reverb_delay_l) & reverb_mask];
		
		new_reverb_r = FMUL( sum1_s, pan_1_r ) + FMUL( sum2_s, pan_2_r ) +
				reverb_buf [(reverb_pos + reverb_delay_r) & reverb_mask];
		
		reverb_buf [reverb_pos] = (blip_sample_t) FMUL( new_reverb_l, reverb_level );
		reverb_buf [reverb_pos + 1] = (blip_sample_t) FMUL( new_reverb_r, reverb_level );
		reverb_pos = (reverb_pos + 2) & reverb_mask;
		
		sum3_s = BLIP_READER_READ( center );
		BLIP_READER_NEXT( center, center_in, shift );
		
		left = new_reverb_l + sum3_s + FMUL( echo_level,
				echo_buf [(echo_pos + echo_delay_l) & echo_mask] );
		right = new_reverb_r + sum3_s + FMUL( echo_level,
				echo_buf [(echo_pos + echo_delay_r) & echo_mask] );
		
		echo_buf [echo_pos] = (blip_sample_t) sum3_s;
		echo_pos = (echo_pos + 1) & echo_mask;
		
		BLIP_CLAMP( left )
		BLIP_CLAMP( right )
		
		out [0] = (blip_sample_t) left;
		out [1] = (blip_sample_t) right;
		out += 2;
	}
	eb->reverb_pos = reverb_pos;
	eb->echo_pos = echo_pos;
	
	BLIP_READER_END( sq1, &eb->bufs [0] );
	BLIP_READER_END( sq2, &eb->bufs [1] );
	BLIP_READER_END( center, &eb->bufs [2] );
}

static void effects_mix_enhanced( effects_buffer_t* eb, blip_sample_t* out, int32_t count )
{
	const blip_buf_t *l1_in, *r1_in, *l2_in, *r2_in, *sq1_in, *sq2_in, *center_in;
	int32_t l1, r1, l2, r2, sq1, sq2, center;
	int const shift = eb->bufs [2].bass_shift;
	
	blip_sample_t* const reverb_buf = eb->reverb_buf;
	blip_sample_t* const echo_buf = eb->echo_buf;
	effects_fixed_t const pan_1_l = eb->chans.pan_1_levels [0];
	effects_fixed_t const pan_1_r = eb->chans.pan_1_levels [1];
	effects_fixed_t const pan_2_l = eb->chans.pan_2_levels [0];
	effects_fixed_t const pan_2_r = eb->chans.pan_2_levels [1];
	effects_fixed_t const reverb_level = eb->chans.reverb_level;
	effects_fixed_t const echo_level = eb->chans.echo_level;
	int const reverb_delay_l = eb->chans.reverb_delay_l;
	int const reverb_delay_r = eb->chans.reverb_delay_r;
	int const echo_delay_l = eb->chans.echo_delay_l;
	int const echo_delay_r = eb->chans.echo_delay_r;
	int echo_pos = eb->echo_pos;
	int reverb_pos = eb->reverb_pos;
	
	BLIP_READER_BEGIN( l1, l1_in, &eb->bufs [3] );
	BLIP_READER_BEGIN( r1, r1_in, &eb->bufs [4] );
	BLIP_READER_BEGIN( l2, l2_in, &eb->bufs [5] );
	BLIP_READER_BEGIN( r2, r2_in, &eb->bufs [6] );
	BLIP_READER_BEGIN( sq1, sq1_in, &eb->bufs [0] );
	BLIP_READER_BEGIN( sq2, sq2_in, &eb->bufs [1] );
	BLIP_READER_BEGIN( center, center_in, &eb->bufs [2] );
	
	while ( count-- )
	{
		int sum1_s = BLIP_READER_READ( sq1 );
		int sum2_s = BLIP_READER_READ( sq2 );
		int new_reverb_l, new_reverb_r, sum3_s, left, right;
		
		BLIP_READER_NEXT( sq1, sq1_in, shift );
		BLIP_READER_NEXT( sq2, sq2_in, shift );
		
		new_reverb_l = FMUL( sum1_s, pan_1_l ) + FMUL( sum2_s, pan_2_l ) +
				BLIP_READER_READ( l1 ) +
				reverb_buf [(reverb_pos + reverb_delay_l) & reverb_mask];
		
		new_reverb_r = FMUL( sum1_s, pan_1_r ) + FMUL( sum2_s, pan_2_r ) +
				BLIP_READER_READ( r1 ) +
				reverb_buf [(reverb_pos + reverb_delay_r) & reverb_mask];
		
		BLIP_READER_NEXT( l1, l1_in, shift );
		BLIP_READER_NEXT( r1, r1_in, shift );
		
		reverb_buf [reverb_pos] = (blip_sample_t) FMUL( new_reverb_l, reverb_level );
		reverb_buf [reverb_pos + 1] = (blip_sample_t) FMUL( new_reverb_r, reverb_level );
		reverb_pos = (reverb_pos + 2) & reverb_mask;
		
		sum3_s = BLIP_READER_READ( center );
		BLIP_READER_NEXT( center, center_in, shift );
		
		left = new_reverb_l + sum3_s + BLIP_READER_READ( l2 ) + FMUL( echo_level,
				echo_buf [(echo_pos + echo_delay_l) & echo_mask] );
		right = new_reverb_r + sum3_s + BLIP_READER_READ( r2 ) + FMUL( echo_level,
				echo_buf [(echo_pos + echo_delay_r) & echo_mask] );
		
		BLIP_READER_NEXT( l2, l2_in, shift );
		BLIP_READER_NEXT( r2, r2_in, shift );
		
		echo_buf [echo_pos] = (blip_sample_t) sum3_s;
		echo_pos = (echo_pos + 1) & echo_mask;
		
		BLIP_CLAMP( left )
		BLIP_CLAMP( right )
		
		out [0] = (blip_sample_t) left;
		out [1] = (blip_sample_t) right;
		out += 2;
	}
	eb->reverb_pos = reverb_pos;
	eb->echo_pos = echo_pos;
	
	BLIP_READER_END( sq1, &eb->bufs [0] );
	BLIP_READER_END( sq2, &eb->bufs [1] );
	BLIP_READER_END( center, &eb->bufs [2] );
	BLIP_READER_END( l1, &eb->bufs [3] );
	BLIP_READER_END( r1, &eb->bufs [4] );
	BLIP_READER_END( l2, &eb->bufs [5] );
	BLIP_READER_END( r2, &eb->bufs [6] );
}

int32_t effects_buffer_read_frames( multi_buffer_t* mb, blip_sample_t* out, int32_t total_frames )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int32_t remain = blip_buffer_samples_avail( &eb->bufs [0] );
	if ( remain > total_frames )
		remain = total_frames;
	total_frames = remain;
	while ( remain )
	{
		int active_bufs = eb->buf_count;
		int32_t count = remain;
		int i;
		
		/* optimizing mixing to skip any channels which had nothing added */
		if ( eb->effect_remain )
		{
			if ( count > eb->effect_remain )
				count = eb->effect_remain;
			
			if ( eb->stereo_remain )
			{
				effects_mix_enhanced( eb, out, count );
			}
			else
			{
				effects_mix_mono_enhanced( eb, out, count );
				active_bufs = 3;
			}
		}
		else if ( eb->stereo_remain )
		{
			effects_mix_stereo( eb, out, count );
			active_bufs = 3; 
		}
		else
		{
			effects_mix_mono( eb, out, count );
			active_bufs = 1; 
		}
		
		out += count * 2;
		remain -= count;
		
		eb->stereo_remain -= count;
		if ( eb->stereo_remain < 0 )
			eb->stereo_remain = 0;
		
		eb->effect_remain -= count;
		if ( eb->effect_remain < 0 )
			eb->effect_remain = 0;
		
		for ( i = 0; i < eb->buf_count; i++ )
		{
			if ( i < active_bufs )
				blip_buffer_remove_samples( &eb->bufs [i], count );
			else
				blip_buffer_remove_silence( &eb->bufs [i], count ); /* keep time synchronized */
		}
	}
	
	return total_frames;
}

int32_t effects_buffer_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t total_samples )
{
	return effects_buffer_read_frames( mb, out, total_samples >> 1 ) * 2;
}

void effects_buffer_save_audio_state( multi_buffer_t* mb )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	mb->channels_changed_count_save = mb->channels_changed_count;
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_save_audio_state( &eb->bufs [i] );
	eb->extra_echo_pos = eb->echo_pos;
	eb->extra_reverb_pos = eb->reverb_pos;
	if ( eb->reverb_buf )
		memcpy( eb->extra_reverb_buf, eb->reverb_buf,
				(reverb_size + echo_size) * sizeof (blip_sample_t) );
	eb->extra_valid = 1;
}

void effects_buffer_restore_audio_state( multi_buffer_t* mb )
{
	effects_buffer_t* eb = (effects_buffer_t*) mb;
	int i;
	if ( !eb->extra_valid )
		return; /* freshly-constructed buffer; nothing snapshotted yet */
	mb->channels_changed_count = mb->channels_changed_count_save;
	for ( i = 0; i < eb->buf_count; i++ )
		blip_buffer_restore_audio_state( &eb->bufs [i] );
	eb->echo_pos = eb->extra_echo_pos;
	eb->reverb_pos = eb->extra_reverb_pos;
	if ( eb->reverb_buf )
		memcpy( eb->reverb_buf, eb->extra_reverb_buf,
				(reverb_size + echo_size) * sizeof (blip_sample_t) );
}

const multi_buffer_vt_t effects_buffer_vt =
{
	effects_buffer_set_sample_rate,
	effects_buffer_clock_rate,
	effects_buffer_bass_freq,
	effects_buffer_clear,
	effects_buffer_channel,
	effects_buffer_end_frame,
	effects_buffer_read_samples,
	effects_buffer_read_frames,
	effects_buffer_samples_avail,
	effects_buffer_save_audio_state,
	effects_buffer_restore_audio_state,
	NULL,
	effects_buffer_destroy
};
