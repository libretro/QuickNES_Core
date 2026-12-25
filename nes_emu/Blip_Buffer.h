/* Band-limited sound synthesis and buffering */

/* Blip_Buffer 0.4.0 */

#ifndef BLIP_BUFFER_H
#define BLIP_BUFFER_H

#include "blargg_common.h"

/* Time unit at source clock rate */
typedef int32_t blip_time_t;

/* Output samples are 16-bit signed, with a range of -32768 to 32767 */
typedef int16_t blip_sample_t;

/* Time in output samples, with BLIP_BUFFER_ACCURACY fraction bits */
typedef uint32_t blip_resampled_time_t;

typedef int32_t blip_buf_t;

/* Number of bits in resample ratio fraction. Higher values give a more
accurate ratio but reduce maximum buffer size. */
#define BLIP_BUFFER_ACCURACY 16

/* Number bits in phase offset. Fewer than 6 bits (64 phase offsets) results
in noticeable broadband noise when synthesizing high frequency square waves. */
#define BLIP_PHASE_BITS 6
#define BLIP_RES (1 << BLIP_PHASE_BITS)

#define BLIP_WIDEST_IMPULSE 16
#define BLIP_BUFFER_EXTRA   (BLIP_WIDEST_IMPULSE + 2)
#define BLIP_SAMPLE_BITS    30
#define BLIP_OUTPUT_LATENCY (BLIP_WIDEST_IMPULSE / 2)
#define BLIP_DEFAULT_LENGTH 250

/* Synthesis quality (impulse width) */
#define BLIP_MED_QUALITY  8
#define BLIP_GOOD_QUALITY 12

/* Snapshot area size. Between a save and a restore the worst case has the
previous frame's audio still in flight plus the impulse tail; at 44.1 kHz
and 60 fps that is ~735 + 18 entries. */
#define BLIP_EXTRA_BUFFER_SIZE 1024

typedef struct blip_buffer
{
	blip_buf_t* buffer;
	blip_resampled_time_t factor;
	blip_resampled_time_t offset;
	int32_t buffer_size;
	int32_t reader_accum;
	int32_t sample_rate;
	int32_t clock_rate;
	int bass_shift;
	int bass_freq;
	int length;
	
	/* state needed to return to an exact sample after a state load */
	blip_resampled_time_t extra_offset;
	int32_t extra_reader_accum;
	int32_t extra_live;  /* entries of extra_buffer holding saved samples */
	int extra_length;
	int extra_valid;     /* set once a snapshot has been taken */
	blip_buf_t extra_buffer [BLIP_EXTRA_BUFFER_SIZE];
} blip_buffer_t;

void blip_buffer_init( blip_buffer_t* );
void blip_buffer_free( blip_buffer_t* );

/* Set output sample rate and buffer length in milliseconds, then clear
buffer. Returns NULL on success, otherwise if there isn't enough memory,
returns error without affecting current buffer setup. */
nes_err_t blip_buffer_set_sample_rate( blip_buffer_t*, int32_t samples_per_sec, int msec_length );

/* Set number of source time units per second */
void blip_buffer_set_clock_rate( blip_buffer_t*, int32_t );

/* Set frequency high-pass filter frequency, where higher values reduce bass more */
void blip_buffer_bass_freq( blip_buffer_t*, int frequency );

/* Remove all available samples and clear buffer to silence. If
'entire_buffer' is false, just clears out any samples waiting rather than
the entire buffer. */
void blip_buffer_clear( blip_buffer_t*, int entire_buffer );

/* Remove 'count' samples from those waiting to be read */
void blip_buffer_remove_samples( blip_buffer_t*, int32_t count );

/* Read at most 'max_samples' out of buffer into 'dest', removing them from
the buffer. Returns number of samples actually read and removed. 'step' is
the distance between written samples: 1 for mono, 2 to fill one channel of an
interleaved stereo buffer. A NULL 'dest' discards the samples. */
int32_t blip_buffer_read_samples( blip_buffer_t*, blip_sample_t* dest, int32_t max_samples, int step );

/* Same, but writes every sample to both channels of an interleaved stereo
buffer. */
int32_t blip_buffer_read_samples_dup( blip_buffer_t*, blip_sample_t* dest, int32_t max_samples );

/* Number of raw samples that can be mixed within frame of specified duration. */
int32_t blip_buffer_count_samples( const blip_buffer_t*, blip_time_t duration );

/* Mix 'count' samples from 'buf' into buffer. */
void blip_buffer_mix_samples( blip_buffer_t*, blip_sample_t const* buf, int32_t count );

/* Count number of clocks needed until 'count' samples will be available.
If buffer can't even hold 'count' samples, returns number of clocks until
buffer becomes full. */
blip_time_t blip_buffer_count_clocks( const blip_buffer_t*, int32_t count );

void blip_buffer_save_audio_state( blip_buffer_t* );
void blip_buffer_restore_audio_state( blip_buffer_t* );

/* End current time frame of specified duration and make its samples
available (along with any still-unread samples) for reading. Begins a new
time frame at the end of the current frame. */
#define blip_buffer_end_frame( b, t ) \
	((void) ((b)->offset += (blip_resampled_time_t) (t) * (b)->factor))

/* Number of samples available for reading */
#define blip_buffer_samples_avail( b ) \
	((int32_t) ((b)->offset >> BLIP_BUFFER_ACCURACY))

/* Remove 'count' samples of silence without touching the buffer */
#define blip_buffer_remove_silence( b, count ) \
	((void) ((b)->offset -= (blip_resampled_time_t) (count) << BLIP_BUFFER_ACCURACY))

#define blip_buffer_resampled_duration( b, t ) \
	((blip_resampled_time_t) (t) * (b)->factor)

#define blip_buffer_resampled_time( b, t ) \
	((blip_resampled_time_t) (t) * (b)->factor + (b)->offset)

/* Low-pass equalization parameters */
typedef struct blip_eq
{
	/* Logarithmic rolloff to treble dB at half sampling rate. Negative values
	reduce treble, small positive values (0 to 5) increase treble. */
	int treble;
	int32_t rolloff_freq;
	int32_t sample_rate;
	int32_t cutoff_freq;
} blip_eq_t;

/* Fixed-point volume unit: 1.0 == BLIP_Q30_ONE. Chip volumes are passed as
exact Q30 integer constants, so the whole volume path is integer and
deterministic. */
#define BLIP_Q30_ONE ((int64_t) 1 << 30)

#define BLIP_IMPULSES_MAX (BLIP_RES * (BLIP_GOOD_QUALITY / 2) + 1)

typedef struct blip_synth
{
	blip_buffer_t* buf;
	/* Impulse kernel in use. Borrowed from the baked kernel table unless the
	volume is small enough to need an attenuated copy, kept in 'attenuated'. */
	const int16_t* impulses;
	int64_t volume_unit_q30; /* current volume, Q30 fixed (1.0 == 1<<30) */
	int32_t kernel_unit;
	int last_amp;
	int delta_factor;
	int width;               /* BLIP_MED_QUALITY or BLIP_GOOD_QUALITY */
	int16_t attenuated [BLIP_IMPULSES_MAX];
} blip_synth_t;

void blip_synth_init( blip_synth_t*, int quality );

/* Set overall volume of waveform. v is a Q30 fixed-point scalar and range
the greatest expected change in amplitude (max - min). */
void blip_synth_volume( blip_synth_t*, int64_t v_q30, int range );

/* Configure low-pass filter */
void blip_synth_treble_eq( blip_synth_t*, blip_eq_t const* );

#define blip_synth_output( s, b ) \
	((void) ((s)->buf = (b), (s)->last_amp = 0))

/* Add an amplitude transition through the kernel 'impulses' into the samples
of 'buffer', at a position given in fractional output samples. 'delta' is
already multiplied by the synth's delta_factor. One variant per impulse
width.

An oscillator's inner loop copies synth->impulses, synth->delta_factor and
the buffer's sample pointer to locals and calls these directly: the samples
written are of the same type as those fields, so going through the synth
would reload them after every transition. */
#define BLIP_FWD( i ) {\
	int32_t t0 = i0 * delta + buf [fwd + i];\
	int32_t t1 = imp [BLIP_RES * (i + 1)] * delta + buf [fwd + 1 + i];\
	i0 = imp [BLIP_RES * (i + 2)];\
	buf [fwd + i] = t0;\
	buf [fwd + 1 + i] = t1; }

#define BLIP_REV( r ) {\
	int32_t t0 = i0 * delta + buf [rev - r];\
	int32_t t1 = imp [BLIP_RES * r] * delta + buf [rev + 1 - r];\
	i0 = imp [BLIP_RES * (r - 1)];\
	buf [rev - r] = t0;\
	buf [rev + 1 - r] = t1; }

#define BLIP_MID( mid ) {\
	int32_t t0 = i0 * delta + buf [fwd + mid - 1];\
	int32_t t1 = imp [BLIP_RES * mid] * delta + buf [fwd + mid];\
	imp = impulses + phase;\
	i0 = imp [BLIP_RES * mid];\
	buf [fwd + mid - 1] = t0;\
	buf [fwd + mid] = t1; }

#define BLIP_END() {\
	int32_t t0 = i0 * delta + buf [rev];\
	int32_t t1 = *imp * delta + buf [rev + 1];\
	buf [rev] = t0;\
	buf [rev + 1] = t1; }

static INLINE void blip_add_med( const int16_t* impulses, blip_buf_t* buffer,
		blip_resampled_time_t time, int32_t delta )
{
	enum { fwd = (BLIP_WIDEST_IMPULSE - BLIP_MED_QUALITY) / 2 };
	enum { rev = fwd + BLIP_MED_QUALITY - 2 };
	int phase = (int) (time >> (BLIP_BUFFER_ACCURACY - BLIP_PHASE_BITS) & (BLIP_RES - 1));
	const int16_t* imp = impulses + BLIP_RES - phase;
	blip_buf_t* buf = buffer + (time >> BLIP_BUFFER_ACCURACY);
	int32_t i0 = *imp;
	
	BLIP_FWD( 0 )
	BLIP_MID( 3 )
	BLIP_REV( 2 )
	BLIP_END()
}

static INLINE void blip_add_good( const int16_t* impulses, blip_buf_t* buffer,
		blip_resampled_time_t time, int32_t delta )
{
	enum { fwd = (BLIP_WIDEST_IMPULSE - BLIP_GOOD_QUALITY) / 2 };
	enum { rev = fwd + BLIP_GOOD_QUALITY - 2 };
	int phase = (int) (time >> (BLIP_BUFFER_ACCURACY - BLIP_PHASE_BITS) & (BLIP_RES - 1));
	const int16_t* imp = impulses + BLIP_RES - phase;
	blip_buf_t* buf = buffer + (time >> BLIP_BUFFER_ACCURACY);
	int32_t i0 = *imp;
	
	BLIP_FWD( 0 )
	BLIP_FWD( 2 )
	BLIP_MID( 5 )
	BLIP_REV( 4 )
	BLIP_REV( 2 )
	BLIP_END()
}

#undef BLIP_FWD
#undef BLIP_REV
#undef BLIP_MID
#undef BLIP_END

/* Add an amplitude transition of specified delta into specified buffer at a
position given in fractional output samples. The actual change in amplitude
is delta * (volume / range). The buffer must be long enough to hold the
time. The synth must have been initialized with the matching quality. */
#define blip_synth_offset_resampled_med( s, t, delta, b ) \
	blip_add_med( (s)->impulses, (b)->buffer, t, (delta) * (s)->delta_factor )

#define blip_synth_offset_resampled_good( s, t, delta, b ) \
	blip_add_good( (s)->impulses, (b)->buffer, t, (delta) * (s)->delta_factor )

/* Same, with the time given in source clocks */
#define blip_synth_offset_med( s, t, delta, b ) \
	blip_synth_offset_resampled_med( s, blip_buffer_resampled_time( b, t ), delta, b )

#define blip_synth_offset_good( s, t, delta, b ) \
	blip_synth_offset_resampled_good( s, blip_buffer_resampled_time( b, t ), delta, b )

/* Sample reader for mixing several buffers. 'accum' is an int32_t local and
'in' a const blip_buf_t* local. */
#define BLIP_READER_BEGIN( accum, in, b ) \
	((void) ((in) = (b)->buffer, (accum) = (b)->reader_accum))

#define BLIP_READER_READ( accum ) ((accum) >> (BLIP_SAMPLE_BITS - 16))

/* Done in unsigned arithmetic, so that a sum which runs out of range wraps
instead of being undefined; samples that large only come from a damaged
state. */
#define BLIP_READER_NEXT( accum, in, bass ) \
	((void) ((accum) = (int32_t) ((uint32_t) (accum) + (uint32_t) *(in)++ - \
			(uint32_t) ((accum) >> (bass)))))

#define BLIP_READER_END( accum, b ) ((void) ((b)->reader_accum = (accum)))

/* Clamp a mixed sample held in an int to 16 bits */
#define BLIP_CLAMP( s ) \
	{ if ( (int16_t) (s) != (s) ) (s) = 0x7FFF - ((s) >> 24); }

#endif
