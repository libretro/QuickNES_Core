/* Multi-channel sound buffer interface, and basic mono and stereo buffers */

/* Blip_Buffer 0.4.0 */

#ifndef MULTI_BUFFER_H
#define MULTI_BUFFER_H

#include "blargg_common.h"
#include "Blip_Buffer.h"

struct nes_apu;

typedef struct multi_buffer multi_buffer_t;

typedef struct multi_channel
{
	blip_buffer_t* center;
	blip_buffer_t* left;
	blip_buffer_t* right;
} multi_channel_t;

/* Operations every buffer type provides */
typedef struct multi_buffer_vt
{
	/* See Blip_Buffer.h */
	nes_err_t (*set_sample_rate)( multi_buffer_t*, int32_t rate, int msec );
	void (*clock_rate)( multi_buffer_t*, int32_t );
	void (*bass_freq)( multi_buffer_t*, int );
	void (*clear)( multi_buffer_t* );
	
	/* Get indexed channel, from 0 to channel count - 1 */
	void (*channel)( multi_buffer_t*, int index, multi_channel_t* out );
	
	/* See Blip_Buffer.h. For optimal operation, pass false for
	'added_stereo' if nothing was added to the left and right buffers of any
	channel for this time frame. */
	void (*end_frame)( multi_buffer_t*, blip_time_t, int added_stereo );
	
	/* Read at most 'max_samples' samples in the buffer's native layout
	(samples_per_frame values per output frame) and return the number of
	samples read. A NULL 'out' discards them. */
	int32_t (*read_samples)( multi_buffer_t*, blip_sample_t* out, int32_t max_samples );
	
	/* Read at most 'max_frames' interleaved stereo frames straight into
	'out' and return the number of frames read. A mono buffer writes each
	sample to both channels. */
	int32_t (*read_frames)( multi_buffer_t*, blip_sample_t* out, int32_t max_frames );
	
	int32_t (*samples_avail)( const multi_buffer_t* );
	
	void (*save_audio_state)( multi_buffer_t* );
	void (*restore_audio_state)( multi_buffer_t* );
	
	/* Attach the APU whose output the buffer shapes; NULL for buffers that
	don't need it */
	void (*set_apu)( multi_buffer_t*, struct nes_apu* );
	
	/* Release memory owned by the buffer */
	void (*destroy)( multi_buffer_t* );
} multi_buffer_vt_t;

/* Interface to one or more Blip_Buffers mapped to one or more channels
consisting of left, center, and right buffers. Embedded as the first member
of every buffer type. */
struct multi_buffer
{
	const multi_buffer_vt_t* vt;
	
	/* Count of changes to channel configuration. Incremented whenever a
	change is made to any of the Blip_Buffers for any channel. */
	unsigned channels_changed_count;
	unsigned channels_changed_count_save;
	int32_t sample_rate;
	int length;            /* length of buffer, in milliseconds */
	int samples_per_frame; /* 1 = mono, 2 = stereo */
};

void multi_buffer_init( multi_buffer_t*, const multi_buffer_vt_t*, int samples_per_frame );

/* Uses a single buffer and outputs mono samples. */
typedef struct mono_buffer
{
	multi_buffer_t base;
	blip_buffer_t buf;
} mono_buffer_t;

void mono_buffer_init( mono_buffer_t* );

/* Uses three buffers (one for center) and outputs stereo sample pairs. */
typedef struct stereo_buffer
{
	multi_buffer_t base;
	blip_buffer_t bufs [3]; /* center, left, right */
	int stereo_added;
	int was_stereo;
} stereo_buffer_t;

void stereo_buffer_init( stereo_buffer_t* );

/* Generates no samples, useful where no sound is wanted */
typedef struct silent_buffer
{
	multi_buffer_t base;
} silent_buffer_t;

void silent_buffer_init( silent_buffer_t* );

#endif
