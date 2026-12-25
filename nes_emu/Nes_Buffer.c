/* Nes_Emu 0.7.0. http://www.slack.net/~ant/libs/ */

#include "Nes_Buffer.h"

#include "Nes_Apu.h"
#include "nes_nonlin_table.h"

/* Library Copyright (C) 2003-2006 Shay Green. This library is free software;
you can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more
details. You should have received a copy of the GNU Lesser General Public
License along with this library; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

/* Nes_Nonlinearizer */

enum { table_bits = 11 };
enum { table_size = 1 << table_bits };

NES_STATIC_ASSERT( nonlin_table_size_check,
		sizeof baked_nonlin_table == table_size * sizeof (int16_t) );

/* The deterministic baked DAC curve is read in place. The reference math
lives in the offline tools/gen_nes_nonlin_table.c. */
#define ENTRY( s ) \
	baked_nonlin_table [(s) >> (BLIP_SAMPLE_BITS - table_bits - 1) & (table_size - 1)]

static void nonlin_init( nes_nonlinearizer_t* n )
{
	n->apu = NULL;
	n->enabled = 1;
	n->accum = 0;
	n->prev = 0;
	n->extra_accum = 0;
	n->extra_prev = 0;
	n->extra_valid = 0;
}

static void nonlin_enable( nes_nonlinearizer_t* n, int b, blip_buffer_t* buf )
{
	nes_apu_osc_output( n->apu, 2, buf );
	nes_apu_osc_output( n->apu, 3, buf );
	nes_apu_osc_output( n->apu, 4, buf );
	n->enabled = b;
	if ( b )
		nes_apu_enable_nonlinear( n->apu );
	else
		nes_apu_volume( n->apu );
}

static int32_t nonlin_make_nonlinear( nes_nonlinearizer_t* n, blip_buffer_t* buf, int32_t count )
{
	int32_t avail = blip_buffer_samples_avail( buf );
	if ( count > avail )
		count = avail;
	if ( count && n->enabled )
	{
		blip_buf_t* p = buf->buffer;
		uint32_t accum = (uint32_t) n->accum; /* wraps if a state was damaged */
		int32_t prev = n->prev;
		uint32_t i;
		for ( i = (uint32_t) count; i; --i )
		{
			int32_t entry = ENTRY( accum );
			accum += (uint32_t) *p;
			*p++ = (entry - prev) * (1 << (BLIP_SAMPLE_BITS - 16));
			prev = entry;
		}
		
		n->prev = prev;
		n->accum = (int32_t) accum;
	}
	
	return count;
}

static void nonlin_clear( nes_nonlinearizer_t* n )
{
	n->accum = 0;
	n->prev = ENTRY( 86016000 ); /* avoid thump due to APU's triangle dc bias */
	/* TODO: still results in slight clicks and thumps */
}

static void nonlin_save_audio_state( nes_nonlinearizer_t* n )
{
	n->extra_accum = n->accum;
	n->extra_prev = n->prev;
	n->extra_valid = 1;
}

static void nonlin_restore_audio_state( nes_nonlinearizer_t* n )
{
	if ( !n->extra_valid )
		return;
	n->accum = n->extra_accum;
	n->prev = n->extra_prev;
}

/* Nes_Buffer */

static void nes_buffer_clear( multi_buffer_t* mb )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	nonlin_clear( &nb->nonlin );
	blip_buffer_clear( &nb->buf, 1 );
	blip_buffer_clear( &nb->tnd, 1 );
}

void nes_buffer_enable_nonlinearity( nes_buffer_t* nb, int b )
{
	if ( b )
		nes_buffer_clear( &nb->base );
	
	nonlin_enable( &nb->nonlin, b, &nb->tnd );
	nes_apu_osc_output( nb->nonlin.apu, 0, &nb->buf );
	nes_apu_osc_output( nb->nonlin.apu, 1, &nb->buf );
}

static void nes_buffer_set_apu( multi_buffer_t* mb, struct nes_apu* apu )
{
	((nes_buffer_t*) mb)->nonlin.apu = apu;
}

static nes_err_t nes_buffer_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	nes_err_t err;
	nes_buffer_enable_nonlinearity( nb, nb->nonlin.enabled ); /* reapply */
	if ( (err = blip_buffer_set_sample_rate( &nb->buf, rate, msec )) != 0 )
		return err;
	if ( (err = blip_buffer_set_sample_rate( &nb->tnd, rate, msec )) != 0 )
		return err;
	mb->sample_rate = nb->buf.sample_rate;
	mb->length = nb->buf.length;
	return 0;
}

static void nes_buffer_clock_rate( multi_buffer_t* mb, int32_t rate )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	blip_buffer_set_clock_rate( &nb->buf, rate );
	blip_buffer_set_clock_rate( &nb->tnd, rate );
}

static void nes_buffer_bass_freq( multi_buffer_t* mb, int freq )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	blip_buffer_bass_freq( &nb->buf, freq );
	blip_buffer_bass_freq( &nb->tnd, freq );
}

static void nes_buffer_channel( multi_buffer_t* mb, int i, multi_channel_t* c )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	c->center = &nb->buf;
	if ( 2 <= i && i <= 4 )
		c->center = &nb->tnd; /* only use for triangle, noise, and dmc */
	c->left   = c->center;
	c->right  = c->center;
}

static void nes_buffer_end_frame( multi_buffer_t* mb, blip_time_t length, int stereo )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	(void) stereo;
	blip_buffer_end_frame( &nb->buf, length );
	blip_buffer_end_frame( &nb->tnd, length );
}

static int32_t nes_buffer_samples_avail( const multi_buffer_t* mb )
{
	return blip_buffer_samples_avail( &((const nes_buffer_t*) mb)->buf );
}

/* Mixes both buffers into 'out', advancing it by 'step' per sample; with
'dup' set each sample is also written to the slot after it. */
static int32_t nes_buffer_mix( nes_buffer_t* nb, blip_sample_t* out, int32_t count, int dup )
{
	count = nonlin_make_nonlinear( &nb->nonlin, &nb->tnd, count );
	if ( count )
	{
		const blip_buf_t *lin_in, *nonlin_in;
		int32_t lin, nonlin;
		int const lin_bass = nb->buf.bass_shift;
		int const nonlin_bass = nb->tnd.bass_shift;
		int32_t n;
		
		BLIP_READER_BEGIN( lin, lin_in, &nb->buf );
		BLIP_READER_BEGIN( nonlin, nonlin_in, &nb->tnd );
		
		if ( !out )
		{
			/* only run accumulators, do not output audio */
			for ( n = count; n--; )
			{
				BLIP_READER_NEXT( lin, lin_in, lin_bass );
				BLIP_READER_NEXT( nonlin, nonlin_in, nonlin_bass );
			}
		}
		else if ( dup )
		{
			for ( n = count; n--; )
			{
				int s = BLIP_READER_READ( lin ) + BLIP_READER_READ( nonlin );
				BLIP_READER_NEXT( lin, lin_in, lin_bass );
				BLIP_READER_NEXT( nonlin, nonlin_in, nonlin_bass );
				BLIP_CLAMP( s )
				out [0] = (blip_sample_t) s;
				out [1] = (blip_sample_t) s;
				out += 2;
			}
		}
		else
		{
			for ( n = count; n--; )
			{
				int s = BLIP_READER_READ( lin ) + BLIP_READER_READ( nonlin );
				BLIP_READER_NEXT( lin, lin_in, lin_bass );
				BLIP_READER_NEXT( nonlin, nonlin_in, nonlin_bass );
				BLIP_CLAMP( s )
				*out++ = (blip_sample_t) s;
			}
		}
		
		BLIP_READER_END( lin, &nb->buf );
		BLIP_READER_END( nonlin, &nb->tnd );
		
		blip_buffer_remove_samples( &nb->buf, count );
		blip_buffer_remove_samples( &nb->tnd, count );
	}
	
	return count;
}

static int32_t nes_buffer_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return nes_buffer_mix( (nes_buffer_t*) mb, out, count, 0 );
}

static int32_t nes_buffer_read_frames( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return nes_buffer_mix( (nes_buffer_t*) mb, out, count, 1 );
}

static void nes_buffer_save_audio_state( multi_buffer_t* mb )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	mb->channels_changed_count_save = mb->channels_changed_count;
	nonlin_save_audio_state( &nb->nonlin );
	blip_buffer_save_audio_state( &nb->buf );
	blip_buffer_save_audio_state( &nb->tnd );
}

static void nes_buffer_restore_audio_state( multi_buffer_t* mb )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	mb->channels_changed_count = mb->channels_changed_count_save;
	nonlin_restore_audio_state( &nb->nonlin );
	blip_buffer_restore_audio_state( &nb->buf );
	blip_buffer_restore_audio_state( &nb->tnd );
}

static void nes_buffer_destroy( multi_buffer_t* mb )
{
	nes_buffer_t* nb = (nes_buffer_t*) mb;
	blip_buffer_free( &nb->buf );
	blip_buffer_free( &nb->tnd );
}

static const multi_buffer_vt_t nes_buffer_vt =
{
	nes_buffer_set_sample_rate,
	nes_buffer_clock_rate,
	nes_buffer_bass_freq,
	nes_buffer_clear,
	nes_buffer_channel,
	nes_buffer_end_frame,
	nes_buffer_read_samples,
	nes_buffer_read_frames,
	nes_buffer_samples_avail,
	nes_buffer_save_audio_state,
	nes_buffer_restore_audio_state,
	nes_buffer_set_apu,
	nes_buffer_destroy
};

void nes_buffer_init( nes_buffer_t* nb )
{
	multi_buffer_init( &nb->base, &nes_buffer_vt, 1 );
	nonlin_init( &nb->nonlin );
	blip_buffer_init( &nb->buf );
	blip_buffer_init( &nb->tnd );
}

/* Nes_Effects_Buffer */

static void nes_effects_channel( multi_buffer_t* mb, int i, multi_channel_t* out )
{
	effects_buffer_channel( mb, (2 <= i && i <= 4) ? 2 : i & 1, out );
}

static void nes_effects_clear( multi_buffer_t* mb )
{
	nonlin_clear( &((nes_effects_buffer_t*) mb)->nonlin );
	effects_buffer_clear( mb );
}

void nes_effects_buffer_enable_nonlinearity( nes_effects_buffer_t* neb, int b )
{
	multi_channel_t ch;
	
	if ( b )
		nes_effects_clear( &neb->base.base );
	
	nes_effects_channel( &neb->base.base, 2, &ch );
	nonlin_enable( &neb->nonlin, b, ch.center );
	nes_effects_channel( &neb->base.base, 0, &ch );
	nes_apu_osc_output( neb->nonlin.apu, 0, ch.center );
	nes_effects_channel( &neb->base.base, 1, &ch );
	nes_apu_osc_output( neb->nonlin.apu, 1, ch.center );
}

void nes_effects_buffer_config( nes_effects_buffer_t* neb, const effects_config_t* in )
{
	effects_config_t c = *in;
	if ( !c.effects_enabled )
	{
		/* effects must always be enabled to keep separate buffers, so
		set parameters to be equivalent to disabled */
		c.pan_1 = 0;
		c.pan_2 = 0;
		c.echo_level = 0;
		c.reverb_level = 0;
		c.effects_enabled = 1;
	}
	effects_buffer_config( &neb->base, &c );
}

static void nes_effects_set_apu( multi_buffer_t* mb, struct nes_apu* apu )
{
	((nes_effects_buffer_t*) mb)->nonlin.apu = apu;
}

static nes_err_t nes_effects_set_sample_rate( multi_buffer_t* mb, int32_t rate, int msec )
{
	nes_effects_buffer_t* neb = (nes_effects_buffer_t*) mb;
	nes_effects_buffer_enable_nonlinearity( neb, neb->nonlin.enabled ); /* reapply */
	return effects_buffer_set_sample_rate( mb, rate, msec );
}

static int32_t nes_effects_read_frames( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	nes_effects_buffer_t* neb = (nes_effects_buffer_t*) mb;
	multi_channel_t ch;
	nes_effects_channel( mb, 2, &ch );
	count = nonlin_make_nonlinear( &neb->nonlin, ch.center, count );
	return effects_buffer_read_frames( mb, out, count );
}

static int32_t nes_effects_read_samples( multi_buffer_t* mb, blip_sample_t* out, int32_t count )
{
	return nes_effects_read_frames( mb, out, count / 2 ) * 2;
}

static void nes_effects_save_audio_state( multi_buffer_t* mb )
{
	effects_buffer_save_audio_state( mb );
	nonlin_save_audio_state( &((nes_effects_buffer_t*) mb)->nonlin );
}

static void nes_effects_restore_audio_state( multi_buffer_t* mb )
{
	effects_buffer_restore_audio_state( mb );
	nonlin_restore_audio_state( &((nes_effects_buffer_t*) mb)->nonlin );
}

static const multi_buffer_vt_t nes_effects_buffer_vt =
{
	nes_effects_set_sample_rate,
	effects_buffer_clock_rate,
	effects_buffer_bass_freq,
	nes_effects_clear,
	nes_effects_channel,
	effects_buffer_end_frame,
	nes_effects_read_samples,
	nes_effects_read_frames,
	effects_buffer_samples_avail,
	nes_effects_save_audio_state,
	nes_effects_restore_audio_state,
	nes_effects_set_apu,
	effects_buffer_destroy
};

void nes_effects_buffer_init( nes_effects_buffer_t* neb )
{
	effects_config_t c;
	
	/* nes never uses stereo channels */
	effects_buffer_init( &neb->base, &nes_effects_buffer_vt, 1 );
	nonlin_init( &neb->nonlin );
	
	effects_config_default( &c );
	c.effects_enabled = 0;
	nes_effects_buffer_config( neb, &c );
}
