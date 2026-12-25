/* Multi-channel effects buffer with panning, echo and reverb */

/* Game_Music_Emu 0.3.0 */

#ifndef EFFECTS_BUFFER_H
#define EFFECTS_BUFFER_H

#include "Multi_Buffer.h"

/* Channel  Effect    Center Pan
   ---------------------------------
      0,5    reverb       pan_1
      1,6    reverb       pan_2
      2,7    echo         -
      3      echo         -
      4      echo         - */

/* Fixed-point type for pan/level coefficients (Q15). */
typedef int32_t effects_fixed_t;

/* Channel configuration. Levels/pans are Q15 fixed-point (1.0 == 1<<15);
delays are integer milliseconds. This keeps the whole effects path integer
and deterministic. */
typedef struct effects_config
{
	effects_fixed_t pan_1;          /* Q15: 0 = center, <0 = left, >0 = right */
	effects_fixed_t pan_2;
	effects_fixed_t echo_level;     /* Q15, 0..1<<15 */
	effects_fixed_t reverb_level;   /* Q15, 0..1<<15 */
	int echo_delay;                 /* msec */
	int reverb_delay;               /* msec */
	int delay_variance;             /* difference between left/right delays (msec) */
	int effects_enabled;            /* if false, use optimized simple mixer */
} effects_config_t;

enum { effects_max_buf_count = 7 };
enum { effects_chan_count = 5 };

/* Effects_Buffer uses several buffers and outputs stereo sample pairs. */
typedef struct effects_buffer
{
	multi_buffer_t base;
	
	/* delay lines and their snapshots, in one allocation */
	blip_sample_t* reverb_buf;
	blip_sample_t* echo_buf;
	blip_sample_t* extra_reverb_buf;
	blip_sample_t* extra_echo_buf;
	
	multi_channel_t channels [effects_chan_count];
	effects_config_t config;
	
	struct
	{
		effects_fixed_t pan_1_levels [2];
		effects_fixed_t pan_2_levels [2];
		effects_fixed_t echo_level;
		effects_fixed_t reverb_level;
		int echo_delay_l;
		int echo_delay_r;
		int reverb_delay_l;
		int reverb_delay_r;
	} chans;
	
	int32_t stereo_remain;
	int32_t effect_remain;
	int buf_count;
	int effects_enabled;
	int reverb_pos;
	int echo_pos;
	int extra_reverb_pos;
	int extra_echo_pos;
	int extra_valid;
	
	blip_buffer_t bufs [effects_max_buf_count];
} effects_buffer_t;

/* If center_only is true, only center buffers are created and less memory
is used. */
void effects_buffer_init( effects_buffer_t*, const multi_buffer_vt_t*, int center_only );

/* Default channel configuration */
void effects_config_default( effects_config_t* );

/* Set configuration of buffer */
void effects_buffer_config( effects_buffer_t*, const effects_config_t* );

/* Configure from a single Q15 depth (1<<15 == 1.0) */
void effects_buffer_set_depth( effects_buffer_t*, int depth_q15 );

/* Operations shared with buffer types built on this one */
nes_err_t effects_buffer_set_sample_rate( multi_buffer_t*, int32_t rate, int msec );
void effects_buffer_clock_rate( multi_buffer_t*, int32_t );
void effects_buffer_bass_freq( multi_buffer_t*, int );
void effects_buffer_clear( multi_buffer_t* );
void effects_buffer_channel( multi_buffer_t*, int index, multi_channel_t* out );
void effects_buffer_end_frame( multi_buffer_t*, blip_time_t, int was_stereo );
int32_t effects_buffer_read_samples( multi_buffer_t*, blip_sample_t*, int32_t );
int32_t effects_buffer_read_frames( multi_buffer_t*, blip_sample_t*, int32_t );
int32_t effects_buffer_samples_avail( const multi_buffer_t* );
void effects_buffer_save_audio_state( multi_buffer_t* );
void effects_buffer_restore_audio_state( multi_buffer_t* );
void effects_buffer_destroy( multi_buffer_t* );

extern const multi_buffer_vt_t effects_buffer_vt;

#endif
