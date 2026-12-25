/* Blip_Buffer 0.4.0. http://www.slack.net/~ant/ */

#include "Multi_Buffer.h"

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

void multi_buffer_init( multi_buffer_t* mb, const multi_buffer_vt_t* vt, int spf )
{
	mb->vt = vt;
	mb->channels_changed_count = 1;
	mb->channels_changed_count_save = 1;
	mb->sample_rate = 0;
	mb->length = 0;
	mb->samples_per_frame = spf;
}

/* Mono_Buffer */

static nes_err_t mono_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	mono_buffer_t* m = (mono_buffer_t*) mb;
	nes_err_t err = blip_buffer_set_sample_rate( &m->buf, rate, msec );
	if ( err )
		return err;
	mb->sample_rate = m->buf.sample_rate;
	mb->length = m->buf.length;
	return 0;
}

static void mono_clock_rate( multi_buffer_t* mb, int32_t rate )
{
	blip_buffer_set_clock_rate( &((mono_buffer_t*) mb)->buf, rate );
}

static void mono_bass_freq( multi_buffer_t* mb, int freq )
{
	blip_buffer_bass_freq( &((mono_buffer_t*) mb)->buf, freq );
}

static void mono_clear( multi_buffer_t* mb )
{
	blip_buffer_clear( &((mono_buffer_t*) mb)->buf, 1 );
}

static void mono_channel( multi_buffer_t* mb, int index, multi_channel_t* ch )
{
	blip_buffer_t* buf = &((mono_buffer_t*) mb)->buf;
	(void) index;
	ch->center = buf;
	ch->left   = buf;
	ch->right  = buf;
}

static void mono_end_frame( multi_buffer_t* mb, blip_time_t t, int stereo )
{
	mono_buffer_t* m = (mono_buffer_t*) mb;
	(void) stereo;
	blip_buffer_end_frame( &m->buf, t );
}

static int32_t mono_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return blip_buffer_read_samples( &((mono_buffer_t*) mb)->buf, out, count, 1 );
}

static int32_t mono_read_frames( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return blip_buffer_read_samples_dup( &((mono_buffer_t*) mb)->buf, out, count );
}

static int32_t mono_samples_avail( const multi_buffer_t* mb )
{
	return blip_buffer_samples_avail( &((const mono_buffer_t*) mb)->buf );
}

static void mono_save_audio_state( multi_buffer_t* mb )
{
	mb->channels_changed_count_save = mb->channels_changed_count;
	blip_buffer_save_audio_state( &((mono_buffer_t*) mb)->buf );
}

static void mono_restore_audio_state( multi_buffer_t* mb )
{
	mb->channels_changed_count = mb->channels_changed_count_save;
	blip_buffer_restore_audio_state( &((mono_buffer_t*) mb)->buf );
}

static void mono_destroy( multi_buffer_t* mb )
{
	blip_buffer_free( &((mono_buffer_t*) mb)->buf );
}

static const multi_buffer_vt_t mono_vt =
{
	mono_set_sample_rate,
	mono_clock_rate,
	mono_bass_freq,
	mono_clear,
	mono_channel,
	mono_end_frame,
	mono_read_samples,
	mono_read_frames,
	mono_samples_avail,
	mono_save_audio_state,
	mono_restore_audio_state,
	NULL,
	mono_destroy
};

void mono_buffer_init( mono_buffer_t* m )
{
	multi_buffer_init( &m->base, &mono_vt, 1 );
	blip_buffer_init( &m->buf );
}

/* Silent_Buffer */

static nes_err_t silent_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	mb->sample_rate = rate;
	mb->length = msec;
	return 0;
}

static void silent_clock_rate( multi_buffer_t* mb, int32_t rate ) { (void) mb; (void) rate; }

static void silent_bass_freq( multi_buffer_t* mb, int freq ) { (void) mb; (void) freq; }

static void silent_clear( multi_buffer_t* mb ) { (void) mb; }

static void silent_channel( multi_buffer_t* mb, int index, multi_channel_t* ch )
{
	(void) mb;
	(void) index;
	ch->center = NULL;
	ch->left   = NULL;
	ch->right  = NULL;
}

static void silent_end_frame( multi_buffer_t* mb, blip_time_t t, int stereo )
{
	(void) mb;
	(void) t;
	(void) stereo;
}

static int32_t silent_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	(void) mb;
	(void) out;
	(void) count;
	return 0;
}

static int32_t silent_samples_avail( const multi_buffer_t* mb )
{
	(void) mb;
	return 0;
}

static void silent_save_audio_state( multi_buffer_t* mb )
{
	mb->channels_changed_count_save = mb->channels_changed_count;
}

static void silent_restore_audio_state( multi_buffer_t* mb )
{
	mb->channels_changed_count = mb->channels_changed_count_save;
}

static void silent_destroy( multi_buffer_t* mb ) { (void) mb; }

static const multi_buffer_vt_t silent_vt =
{
	silent_set_sample_rate,
	silent_clock_rate,
	silent_bass_freq,
	silent_clear,
	silent_channel,
	silent_end_frame,
	silent_read_samples,
	silent_read_samples,
	silent_samples_avail,
	silent_save_audio_state,
	silent_restore_audio_state,
	NULL,
	silent_destroy
};

void silent_buffer_init( silent_buffer_t* s )
{
	/* 0 channels would probably confuse */
	multi_buffer_init( &s->base, &silent_vt, 1 );
}

/* Stereo_Buffer */

enum { stereo_buf_count = 3 };

static nes_err_t stereo_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	for ( i = 0; i < stereo_buf_count; i++ )
	{
		nes_err_t err = blip_buffer_set_sample_rate( &s->bufs [i], rate, msec );
		if ( err )
			return err;
	}
	mb->sample_rate = s->bufs [0].sample_rate;
	mb->length = s->bufs [0].length;
	return 0;
}

static void stereo_clock_rate( multi_buffer_t* mb, int32_t rate )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_set_clock_rate( &s->bufs [i], rate );
}

static void stereo_bass_freq( multi_buffer_t* mb, int bass )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_bass_freq( &s->bufs [i], bass );
}

static void stereo_clear( multi_buffer_t* mb )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	s->stereo_added = 0;
	s->was_stereo = 0;
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_clear( &s->bufs [i], 1 );
}

static void stereo_channel( multi_buffer_t* mb, int index, multi_channel_t* ch )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	(void) index;
	ch->center = &s->bufs [0];
	ch->left   = &s->bufs [1];
	ch->right  = &s->bufs [2];
}

static void stereo_end_frame( multi_buffer_t* mb, blip_time_t clock_count, int stereo )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_end_frame( &s->bufs [i], clock_count );
	
	s->stereo_added |= stereo;
}

static void stereo_mix_stereo( stereo_buffer_t* s, blip_sample_t* out, int32_t count )
{
	const blip_buf_t *left_in, *right_in, *center_in;
	int32_t left, right, center;
	int const bass = s->bufs [0].bass_shift;
	
	BLIP_READER_BEGIN( left, left_in, &s->bufs [1] );
	BLIP_READER_BEGIN( right, right_in, &s->bufs [2] );
	BLIP_READER_BEGIN( center, center_in, &s->bufs [0] );
	
	if ( out )
	{
		while ( count-- )
		{
			int c = BLIP_READER_READ( center );
			int l = c + BLIP_READER_READ( left );
			int r = c + BLIP_READER_READ( right );
			BLIP_READER_NEXT( center, center_in, bass );
			BLIP_READER_NEXT( left, left_in, bass );
			BLIP_READER_NEXT( right, right_in, bass );
			BLIP_CLAMP( l )
			BLIP_CLAMP( r )
			out [0] = (blip_sample_t) l;
			out [1] = (blip_sample_t) r;
			out += 2;
		}
	}
	else
	{
		/* only run accumulators, do not output any audio */
		while ( count-- )
		{
			BLIP_READER_NEXT( center, center_in, bass );
			BLIP_READER_NEXT( left, left_in, bass );
			BLIP_READER_NEXT( right, right_in, bass );
		}
	}
	
	BLIP_READER_END( center, &s->bufs [0] );
	BLIP_READER_END( right, &s->bufs [2] );
	BLIP_READER_END( left, &s->bufs [1] );
}

static void stereo_mix_mono( stereo_buffer_t* s, blip_sample_t* out, int32_t count )
{
	const blip_buf_t* in;
	int32_t accum;
	int const bass = s->bufs [0].bass_shift;
	
	BLIP_READER_BEGIN( accum, in, &s->bufs [0] );
	
	if ( out )
	{
		while ( count-- )
		{
			int c = BLIP_READER_READ( accum );
			BLIP_READER_NEXT( accum, in, bass );
			BLIP_CLAMP( c )
			out [0] = (blip_sample_t) c;
			out [1] = (blip_sample_t) c;
			out += 2;
		}
	}
	else
	{
		while ( count-- )
			BLIP_READER_NEXT( accum, in, bass );
	}
	
	BLIP_READER_END( accum, &s->bufs [0] );
}

static int32_t stereo_read_frames( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int32_t avail = blip_buffer_samples_avail( &s->bufs [0] );
	if ( count > avail )
		count = avail;
	if ( count )
	{
		if ( s->stereo_added || s->was_stereo )
		{
			stereo_mix_stereo( s, out, count );
			
			blip_buffer_remove_samples( &s->bufs [0], count );
			blip_buffer_remove_samples( &s->bufs [1], count );
			blip_buffer_remove_samples( &s->bufs [2], count );
		}
		else
		{
			stereo_mix_mono( s, out, count );
			
			blip_buffer_remove_samples( &s->bufs [0], count );
			
			blip_buffer_remove_silence( &s->bufs [1], count );
			blip_buffer_remove_silence( &s->bufs [2], count );
		}
		
		/* to do: this might miss opportunities for optimization */
		if ( !blip_buffer_samples_avail( &s->bufs [0] ) )
		{
			s->was_stereo = s->stereo_added;
			s->stereo_added = 0;
		}
	}
	
	return count;
}

static int32_t stereo_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return stereo_read_frames( mb, out, (int32_t) ((uint32_t) count / 2) ) * 2;
}

static int32_t stereo_samples_avail( const multi_buffer_t* mb )
{
	return blip_buffer_samples_avail( &((const stereo_buffer_t*) mb)->bufs [0] ) * 2;
}

static void stereo_save_audio_state( multi_buffer_t* mb )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	mb->channels_changed_count_save = mb->channels_changed_count;
	blip_buffer_save_audio_state( &s->bufs [1] );
	blip_buffer_save_audio_state( &s->bufs [0] );
	blip_buffer_save_audio_state( &s->bufs [2] );
}

static void stereo_restore_audio_state( multi_buffer_t* mb )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	mb->channels_changed_count = mb->channels_changed_count_save;
	blip_buffer_restore_audio_state( &s->bufs [1] );
	blip_buffer_restore_audio_state( &s->bufs [0] );
	blip_buffer_restore_audio_state( &s->bufs [2] );
}

static void stereo_destroy( multi_buffer_t* mb )
{
	stereo_buffer_t* s = (stereo_buffer_t*) mb;
	int i;
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_free( &s->bufs [i] );
}

static const multi_buffer_vt_t stereo_vt =
{
	stereo_set_sample_rate,
	stereo_clock_rate,
	stereo_bass_freq,
	stereo_clear,
	stereo_channel,
	stereo_end_frame,
	stereo_read_samples,
	stereo_read_frames,
	stereo_samples_avail,
	stereo_save_audio_state,
	stereo_restore_audio_state,
	NULL,
	stereo_destroy
};

void stereo_buffer_init( stereo_buffer_t* s )
{
	int i;
	multi_buffer_init( &s->base, &stereo_vt, 2 );
	for ( i = 0; i < stereo_buf_count; i++ )
		blip_buffer_init( &s->bufs [i] );
	s->stereo_added = 0;
	s->was_stereo = 0;
}
