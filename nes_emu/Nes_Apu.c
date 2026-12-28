/* Nes_Snd_Emu 0.1.7. http://www.slack.net/~ant/ */

#include "Nes_Apu.h"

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

enum { negate_flag = 0x08 };
enum { shift_mask = 0x07 };
enum { square_phase_range = 8 };
enum { triangle_phase_range = 16 };
enum { loop_flag = 0x40 };

static const unsigned char length_table [0x20] = {
	0x0A, 0xFE, 0x14, 0x02, 0x28, 0x04, 0x50, 0x06,
	0xA0, 0x08, 0x3C, 0x0A, 0x0E, 0x0C, 0x1A, 0x0E, 
	0x0C, 0x10, 0x18, 0x12, 0x30, 0x14, 0x60, 0x16,
	0xC0, 0x18, 0x48, 0x1A, 0x10, 0x1C, 0x20, 0x1E
};

static const short dmc_period_table [2] [16] = {
	{0x1ac, 0x17c, 0x154, 0x140, 0x11e, 0x0fe, 0x0e2, 0x0d6, /* NTSC */
	 0x0be, 0x0a0, 0x08e, 0x080, 0x06a, 0x054, 0x048, 0x036},
	
	{0x18e, 0x162, 0x13c, 0x12a, 0x114, 0x0ec, 0x0d2, 0x0c6, /* PAL */
	 0x0b0, 0x094, 0x084, 0x076, 0x062, 0x04e, 0x042, 0x032}
};

static const unsigned char dac_table [128] =
{
	 0, 1, 2, 3, 4, 5, 6, 7, 7, 8, 9,10,11,12,13,14,
	15,15,16,17,18,19,20,20,21,22,23,24,24,25,26,27,
	27,28,29,30,31,31,32,33,33,34,35,36,36,37,38,38,
	39,40,41,41,42,43,43,44,45,45,46,47,47,48,48,49,
	50,50,51,52,52,53,53,54,55,55,56,56,57,58,58,59,
	59,60,60,61,61,62,63,63,64,64,65,65,66,66,67,67,
	68,68,69,70,70,71,71,72,72,73,73,74,74,75,75,75,
	76,76,77,77,78,78,79,79,80,80,81,81,82,82,82,83
};

static const short noise_period_table [2] [16] = {
	{0x004, 0x008, 0x010, 0x020, 0x040, 0x060, 0x080, 0x0A0, /* NTSC */
	 0x0CA, 0x0FE, 0x17C, 0x1FC, 0x2FA, 0x3F8, 0x7F2, 0xFE4},
	
	{0x004, 0x008, 0x00E, 0x01E, 0x03C, 0x058, 0x076, 0x094, /* PAL */
	 0x0BC, 0x0EC, 0x162, 0x1D8, 0x2C4, 0x3B0, 0x762, 0xEC2}
};

#define OSC_PERIOD( osc ) (((osc)->regs [3] & 7) * 0x100 + ((osc)->regs [2] & 0xff))

#define OSC_CLOCK_LENGTH( osc, halt_mask ) \
	{ if ( (osc)->length_counter && !((osc)->regs [0] & (halt_mask)) ) (osc)->length_counter--; }

#define ENV_VOLUME( e ) \
	((e)->osc.length_counter == 0 ? 0 : \
		((e)->osc.regs [0] & 0x10) ? ((e)->osc.regs [0] & 15) : (e)->envelope)

static void apu_irq_changed( nes_apu_t* apu )
{
	nes_time_t new_irq = apu->dmc.next_irq;
	if ( apu->dmc.irq_flag | apu->irq_flag )
		new_irq = 0;
	else if ( new_irq > apu->next_irq )
		new_irq = apu->next_irq;
	
	if ( new_irq != apu->earliest_irq )
	{
		apu->earliest_irq = new_irq;
		if ( apu->irq_notifier )
			apu->irq_notifier( apu->irq_data );
	}
}

/* Envelope */

static void clock_envelope( nes_envelope_t* e )
{
	int period = e->osc.regs [0] & 15;
	if ( e->osc.reg_written [3] )
	{
		e->osc.reg_written [3] = 0;
		e->env_delay = period;
		e->envelope = 15;
	}
	else if ( --e->env_delay < 0 )
	{
		e->env_delay = period;
		if ( e->envelope | (e->osc.regs [0] & 0x20) )
			e->envelope = (e->envelope - 1) & 15;
	}
}

/* Square */

static void square_clock_sweep( nes_square_t* sq, int negative_adjust )
{
	nes_osc_t* const osc = &sq->env.osc;
	int sweep = osc->regs [1];
	
	if ( --sq->sweep_delay < 0 )
	{
		int period = OSC_PERIOD( osc );
		int shift = sweep & shift_mask;
		osc->reg_written [1] = 1;
		
		if ( shift && (sweep & 0x80) && period >= 8 )
		{
			int offset = period >> shift;
			
			if ( sweep & negate_flag )
				offset = negative_adjust - offset;
			
			if ( period + offset < 0x800 )
			{
				period += offset;
				/* rewrite period */
				osc->regs [2] = period & 0xff;
				osc->regs [3] = (osc->regs [3] & ~7) | ((period >> 8) & 7);
			}
		}
	}
	
	if ( osc->reg_written [1] )
	{
		osc->reg_written [1] = 0;
		sq->sweep_delay = (sweep >> 4) & 7;
	}
}

static void square_run( nes_square_t* sq, const blip_synth_t* synth,
		nes_time_t time, nes_time_t end_time )
{
	nes_osc_t* const osc = &sq->env.osc;
	blip_buffer_t* const output = osc->output;
	const int period = OSC_PERIOD( osc );
	const int timer_period = (period + 1) * 2;
	
	if ( !output )
	{
		/* maintain phase */
		nes_time_t remain;
		time += osc->delay;
		remain = end_time - time;
		if ( remain > 0 )
		{
			int count = (remain + timer_period - 1) / timer_period;
			sq->phase = (sq->phase + count) & (square_phase_range - 1);
			time += (nes_time_t) count * timer_period;
		}
		osc->delay = time - end_time;
		return;
	}
	
	{
		const int volume = ENV_VOLUME( &sq->env );
		int offset = period >> (osc->regs [1] & shift_mask);
		if ( osc->regs [1] & negate_flag )
			offset = 0;
		
		if ( volume == 0 || period < 8 || (period + offset) >= 0x800 )
		{
			nes_time_t remain;
			if ( osc->last_amp )
			{
				blip_synth_offset_good( synth, time, -osc->last_amp, output );
				osc->last_amp = 0;
			}
			
			time += osc->delay;
			remain = end_time - time;
			if ( remain > 0 )
			{
				int count = (remain + timer_period - 1) / timer_period;
				sq->phase = (sq->phase + count) & (square_phase_range - 1);
				time += (nes_time_t) count * timer_period;
			}
		}
		else
		{
			/* handle duty select */
			int duty_select = (osc->regs [0] >> 6) & 3;
			int duty = 1 << duty_select; /* 1, 2, 4, 2 */
			int amp = 0;
			int delta;
			if ( duty_select == 3 )
			{
				duty = 2; /* negated 25% */
				amp = volume;
			}
			if ( sq->phase < duty )
				amp ^= volume;
			
			delta = amp - osc->last_amp;
			osc->last_amp = amp;
			if ( delta )
				blip_synth_offset_good( synth, time, delta, output );
			
			time += osc->delay;
			if ( time < end_time )
			{
				/* resampled time advances by a fixed step per period, which
				avoids a multiply per transition */
				blip_resampled_time_t rperiod = blip_buffer_resampled_duration( output, timer_period );
				blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
				const int16_t* const impulses = synth->impulses;
				blip_buf_t* const samples = output->buffer;
				int phase = sq->phase;
				int32_t step;
				delta = amp * 2 - volume;
				step = delta * synth->delta_factor;
				
				do
				{
					phase = (phase + 1) & (square_phase_range - 1);
					if ( phase == 0 || phase == duty )
					{
						delta = -delta;
						step = -step;
						blip_add_good( impulses, samples, rtime, step );
					}
					time += timer_period;
					rtime += rperiod;
				}
				while ( time < end_time );
				
				osc->last_amp = (delta + volume) >> 1;
				sq->phase = phase;
			}
		}
	}
	
	osc->delay = time - end_time;
}

/* Triangle */

#define TRIANGLE_CALC_AMP( amp, phase ) {\
	amp = triangle_phase_range - (phase);\
	if ( amp < 0 )\
		amp = (phase) - (triangle_phase_range + 1); }

static void triangle_clock_linear_counter( nes_triangle_t* tr )
{
	if ( tr->osc.reg_written [3] )
		tr->linear_counter = tr->osc.regs [0] & 0x7f;
	else if ( tr->linear_counter )
		tr->linear_counter--;
	
	if ( !(tr->osc.regs [0] & 0x80) )
		tr->osc.reg_written [3] = 0;
}

static void triangle_run( nes_triangle_t* tr, nes_time_t time, nes_time_t end_time )
{
	nes_osc_t* const osc = &tr->osc;
	blip_buffer_t* const output = osc->output;
	const int timer_period = OSC_PERIOD( osc ) + 1;
	int amp, delta;
	
	if ( !output )
	{
		time += osc->delay;
		osc->delay = 0;
		if ( osc->length_counter && tr->linear_counter && timer_period >= 3 )
		{
			/* maintain phase */
			nes_time_t remain = end_time - time;
			if ( remain > 0 )
			{
				int count = (remain + timer_period - 1) / timer_period;
				tr->phase = ((unsigned) tr->phase + 1 - count) & (triangle_phase_range * 2 - 1);
				tr->phase++;
				time += (nes_time_t) count * timer_period;
			}
			osc->delay = time - end_time;
		}
		return;
	}
	
	/* to do: track phase when period < 3 */
	/* to do: Output 7.5 on dac when period < 2? More accurate, but results in more clicks. */
	
	TRIANGLE_CALC_AMP( amp, tr->phase )
	delta = amp - osc->last_amp;
	osc->last_amp = amp;
	if ( delta )
		blip_synth_offset_med( &tr->synth, time, delta, output );
	
	time += osc->delay;
	if ( osc->length_counter == 0 || tr->linear_counter == 0 || timer_period < 3 )
	{
		time = end_time;
	}
	else if ( time < end_time )
	{
		blip_resampled_time_t rperiod = blip_buffer_resampled_duration( output, timer_period );
		blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
		const int16_t* const impulses = tr->synth.impulses;
		blip_buf_t* const samples = output->buffer;
		int32_t step = tr->synth.delta_factor;
		int phase = tr->phase;
		int volume = 1;
		if ( phase > triangle_phase_range )
		{
			phase -= triangle_phase_range;
			volume = -volume;
			step = -step;
		}
		
		do
		{
			if ( --phase == 0 )
			{
				phase = triangle_phase_range;
				volume = -volume;
				step = -step;
			}
			else
			{
				blip_add_med( impulses, samples, rtime, step );
			}
			
			time += timer_period;
			rtime += rperiod;
		}
		while ( time < end_time );
		
		if ( volume < 0 )
			phase += triangle_phase_range;
		tr->phase = phase;
		TRIANGLE_CALC_AMP( amp, phase )
		osc->last_amp = amp;
	}
	osc->delay = time - end_time;
}

/* DMC */

#define DMC_RELOAD_SAMPLE( dmc ) {\
	(dmc)->address = 0x4000 + (dmc)->osc.regs [2] * 0x40;\
	(dmc)->osc.length_counter = (dmc)->osc.regs [3] * 0x10 + 1; }

static void dmc_reset( nes_dmc_t* dmc )
{
	dmc->address = 0;
	dmc->dac = 0;
	dmc->buf = 0;
	dmc->bits_remain = 1;
	dmc->bits = 0;
	dmc->buf_full = 0;
	dmc->silence = 1;
	dmc->next_irq = NES_APU_NO_IRQ;
	dmc->irq_flag = 0;
	dmc->irq_enabled = 0;
	
	dmc->osc.delay = 1; /* on the same cycles of the divider by two as the frame counter */
	dmc->osc.last_amp = 0;
	dmc->period = 0x1ac;
}

static void dmc_recalc_irq( nes_dmc_t* dmc )
{
	nes_time_t irq = NES_APU_NO_IRQ;
	if ( dmc->irq_enabled && dmc->osc.length_counter )
		irq = dmc->apu->last_dmc_time + dmc->osc.delay +
				((dmc->osc.length_counter - 1) * 8 + dmc->bits_remain - 1) * (nes_time_t) dmc->period + 1;
	if ( irq != dmc->next_irq )
	{
		dmc->next_irq = irq;
		apu_irq_changed( dmc->apu );
	}
}

int nes_apu_count_dmc_reads( const nes_apu_t* apu, nes_time_t time, nes_time_t* last_read )
{
	const nes_dmc_t* const dmc = &apu->dmc;
	nes_time_t first_read, avail;
	int count;
	
	if ( last_read )
		*last_read = time;
	
	if ( dmc->osc.length_counter == 0 )
		return 0; /* not reading */
	
	first_read = nes_apu_next_dmc_read_time( apu );
	avail = time - first_read;
	if ( avail <= 0 )
		return 0;
	
	count = (avail - 1) / (dmc->period * 8) + 1;
	if ( !(dmc->osc.regs [0] & loop_flag) && count > dmc->osc.length_counter )
		count = dmc->osc.length_counter;
	
	if ( last_read )
		*last_read = first_read + (count - 1) * (dmc->period * 8) + 1;
	
	return count;
}

static void dmc_write_register( nes_dmc_t* dmc, int addr, int data )
{
	if ( addr == 0 )
	{
		dmc->period = dmc_period_table [dmc->pal_mode] [data & 15];
		dmc->irq_enabled = (data & 0xc0) == 0x80; /* enabled only if loop disabled */
		if ( dmc->irq_flag && !dmc->irq_enabled )
		{
			dmc->irq_flag = 0;
			apu_irq_changed( dmc->apu );
		}
		dmc_recalc_irq( dmc );
	}
	else if ( addr == 1 )
	{
		int old_dac = dmc->dac;
		dmc->dac = data & 0x7F;
		
		/* adjust last_amp so that "pop" amplitude will be properly non-linear
		with respect to change in dac */
		if ( !dmc->nonlinear )
			dmc->osc.last_amp = dmc->dac - (dac_table [dmc->dac] - dac_table [old_dac]);
	}
}

static void dmc_fill_buffer( nes_dmc_t* dmc )
{
	if ( !dmc->buf_full && dmc->osc.length_counter )
	{
		dmc->buf = dmc->prg_reader( dmc->prg_reader_data, 0x8000u + dmc->address );
		dmc->address = (dmc->address + 1) & 0x7FFF;
		dmc->buf_full = 1;
		if ( --dmc->osc.length_counter == 0 )
		{
			if ( dmc->osc.regs [0] & loop_flag )
			{
				DMC_RELOAD_SAMPLE( dmc )
			}
			else
			{
				dmc->apu->osc_enables &= ~0x10;
				dmc->irq_flag = dmc->irq_enabled;
				dmc->next_irq = NES_APU_NO_IRQ;
				apu_irq_changed( dmc->apu );
			}
		}
	}
}

static void dmc_start( nes_dmc_t* dmc )
{
	DMC_RELOAD_SAMPLE( dmc )
	dmc_fill_buffer( dmc );
	dmc_recalc_irq( dmc );
}

static void dmc_run( nes_dmc_t* dmc, nes_time_t time, nes_time_t end_time )
{
	nes_osc_t* const osc = &dmc->osc;
	int delta = dmc->dac - osc->last_amp;
	osc->last_amp = dmc->dac;
	if ( !osc->output )
		dmc->silence = 1;
	else if ( delta )
		blip_synth_offset_med( &dmc->synth, time, delta, osc->output );
	
	time += osc->delay;
	if ( time < end_time )
	{
		int bits_remain = dmc->bits_remain;
		if ( dmc->silence && !dmc->buf_full )
		{
			int count = (end_time - time + dmc->period - 1) / dmc->period;
			bits_remain = (bits_remain - 1 + 8 - (count % 8)) % 8 + 1;
			time += count * dmc->period;
		}
		else
		{
			blip_buffer_t* const output = osc->output;
			const int period = dmc->period;
			int bits = dmc->bits;
			int dac = dmc->dac;
			int silence = dmc->silence;
			/* what the transitions need, held in locals; without an output
			the channel is silent and none of it is used */
			const int16_t* const impulses = dmc->synth.impulses;
			blip_buf_t* const samples = output ? output->buffer : NULL;
			const int32_t up = 2 * dmc->synth.delta_factor;
			blip_resampled_time_t rperiod = 0;
			blip_resampled_time_t rtime = 0;
			if ( output )
			{
				rperiod = blip_buffer_resampled_duration( output, period );
				rtime = blip_buffer_resampled_time( output, time );
			}
			
			do
			{
				if ( !silence )
				{
					int step = (bits & 1) * 4 - 2;
					bits >>= 1;
					if ( (unsigned) (dac + step) <= 0x7F )
					{
						dac += step;
						blip_add_med( impulses, samples, rtime, step < 0 ? -up : up );
					}
				}
				
				time += period;
				rtime += rperiod;
				
				if ( --bits_remain == 0 )
				{
					bits_remain = 8;
					if ( !dmc->buf_full )
					{
						silence = 1;
					}
					else
					{
						silence = 0;
						bits = dmc->buf;
						dmc->buf_full = 0;
						if ( !output )
							silence = 1;
						dmc_fill_buffer( dmc );
					}
				}
			}
			while ( time < end_time );
			
			dmc->silence = silence;
			dmc->dac = dac;
			osc->last_amp = dac;
			dmc->bits = bits;
		}
		dmc->bits_remain = bits_remain;
	}
	osc->delay = time - end_time;
}

/* Noise */

static void noise_run( nes_noise_t* ns, nes_time_t time, nes_time_t end_time )
{
	nes_osc_t* const osc = &ns->env.osc;
	blip_buffer_t* const output = osc->output;
	int period = noise_period_table [ns->pal_mode] [osc->regs [2] & 15];
	#if NES_APU_NOISE_LOW_CPU
		if ( period < 8 )
		{
			period = 8;
		}
	#endif
	
	if ( !output )
	{
		/* TODO: clean up */
		time += osc->delay;
		osc->delay = time + (end_time - time + period - 1) / period * period - end_time;
		return;
	}
	
	{
		const int volume = ENV_VOLUME( &ns->env );
		int amp = (ns->noise & 1) ? volume : 0;
		int delta = amp - osc->last_amp;
		osc->last_amp = amp;
		if ( delta )
			blip_synth_offset_med( &ns->synth, time, delta, output );
		
		time += osc->delay;
		if ( time < end_time )
		{
			enum { mode_flag = 0x80 };
			
			if ( !volume )
			{
				/* round to next multiple of period */
				time += (end_time - time + period - 1) / period * period;
				
				/* approximate noise cycling while muted, by shuffling up noise register */
				/* to do: precise muted noise cycling? */
				if ( !(osc->regs [2] & mode_flag) )
				{
					int feedback = (ns->noise << 13) ^ (ns->noise << 14);
					ns->noise = (feedback & 0x4000) | (ns->noise >> 1);
				}
			}
			else
			{
				/* using resampled time avoids conversion in the synth */
				blip_resampled_time_t rperiod = blip_buffer_resampled_duration( output, period );
				blip_resampled_time_t rtime = blip_buffer_resampled_time( output, time );
				
				const int16_t* const impulses = ns->synth.impulses;
				blip_buf_t* const samples = output->buffer;
				int noise = ns->noise;
				const int tap = (osc->regs [2] & mode_flag ? 8 : 13);
				int32_t step;
				delta = amp * 2 - volume;
				step = delta * ns->synth.delta_factor;
				
				do
				{
					int feedback = (noise << tap) ^ (noise << 14);
					time += period;
					
					if ( (noise + 1) & 2 )
					{
						/* bits 0 and 1 of noise differ */
						delta = -delta;
						step = -step;
						blip_add_med( impulses, samples, rtime, step );
					}
					
					rtime += rperiod;
					noise = (feedback & 0x4000) | (noise >> 1);
				}
				while ( time < end_time );
				
				osc->last_amp = (delta + volume) >> 1;
				ns->noise = noise;
			}
		}
	}
	
	osc->delay = time - end_time;
}

/* APU */

void nes_apu_init( nes_apu_t* apu )
{
	memset( apu, 0, sizeof *apu );
	blip_synth_init( &apu->square_synth, BLIP_GOOD_QUALITY );
	blip_synth_init( &apu->triangle.synth, BLIP_MED_QUALITY );
	blip_synth_init( &apu->noise.synth, BLIP_MED_QUALITY );
	blip_synth_init( &apu->dmc.synth, BLIP_MED_QUALITY );
	apu->dmc.apu = apu;
	
	apu->oscs [0] = &apu->square1.env.osc;
	apu->oscs [1] = &apu->square2.env.osc;
	apu->oscs [2] = &apu->triangle.osc;
	apu->oscs [3] = &apu->noise.env.osc;
	apu->oscs [4] = &apu->dmc.osc;
	
	nes_apu_output( apu, NULL );
	nes_apu_volume( apu );
	nes_apu_reset( apu, 0, 0 );
}

void nes_apu_treble_eq( nes_apu_t* apu, const blip_eq_t* eq )
{
	blip_synth_treble_eq( &apu->square_synth, eq );
	blip_synth_treble_eq( &apu->triangle.synth, eq );
	blip_synth_treble_eq( &apu->noise.synth, eq );
	blip_synth_treble_eq( &apu->dmc.synth, eq );
}

/* Volumes are exact Q30 fixed-point constants (BLIP_Q30_ONE == 1.0), equal
to round(volume * 2^30) of the original double expressions. */

void nes_apu_enable_nonlinear( nes_apu_t* apu )
{
	apu->dmc.nonlinear = 1;
	blip_synth_volume( &apu->square_synth,   8068874, 1 ); /* 1.3*0.25751258/0.742467605*0.25/15 */
	
	blip_synth_volume( &apu->triangle.synth, 5740798, 1 ); /* 3 * (0.48/202*0.75) */
	blip_synth_volume( &apu->noise.synth,    3827199, 1 ); /* 2 * (0.48/202*0.75) */
	blip_synth_volume( &apu->dmc.synth,      1913599, 1 ); /*     (0.48/202*0.75) */
	
	apu->square1.env.osc.last_amp = 0;
	apu->square2.env.osc.last_amp = 0;
	apu->triangle.osc.last_amp = 0;
	apu->noise.env.osc.last_amp = 0;
	apu->dmc.osc.last_amp = 0;
}

void nes_apu_volume( nes_apu_t* apu )
{
	apu->dmc.nonlinear = 0;
	blip_synth_volume( &apu->square_synth,   8074539, 1 ); /* 0.1128  / 15 */
	blip_synth_volume( &apu->triangle.synth, 9137543, 1 ); /* 0.12765 / 15 */
	blip_synth_volume( &apu->noise.synth,    5304285, 1 ); /* 0.0741  / 15 */
	blip_synth_volume( &apu->dmc.synth,      3597035, 1 ); /* 0.42545 / 127 */
}

void nes_apu_output( nes_apu_t* apu, blip_buffer_t* buffer )
{
	int i;
	for ( i = 0; i < nes_apu_osc_count; i++ )
		nes_apu_osc_output( apu, i, buffer );
}

/* The frame counter starts some cycles before the CPU does */
static void start_frame_counter( nes_apu_t* apu, int mode )
{
	enum { head_start = 10 };
	nes_apu_write_register( apu, 0, 0x4017, mode );
	if ( !apu->frame )
	{
		/* mode 1 is already past its first step, which has no lengths to clock */
		apu->frame = 1;
		apu->frame_delay += apu->frame_period;
	}
	apu->frame_delay -= head_start;
	if ( apu->next_irq != NES_APU_NO_IRQ )
		apu->next_irq -= head_start;
	apu_irq_changed( apu );
}

void nes_apu_reset( nes_apu_t* apu, int pal_mode, int initial_dmc_dac )
{
	nes_addr_t addr;
	
	apu->frame_period = pal_mode ? 8314 : 7458;
	apu->dmc.pal_mode   = (uint8_t) (pal_mode != 0);
	apu->noise.pal_mode = apu->dmc.pal_mode;
	
	apu->square1.sweep_delay = 0;
	apu->square1.env.envelope = 0;
	apu->square1.env.env_delay = 0;
	apu->square1.env.osc.delay = 0;
	apu->square1.env.osc.last_amp = 0;
	
	apu->square2.sweep_delay = 0;
	apu->square2.env.envelope = 0;
	apu->square2.env.env_delay = 0;
	apu->square2.env.osc.delay = 0;
	apu->square2.env.osc.last_amp = 0;
	
	apu->triangle.linear_counter = 0;
	apu->triangle.phase = 1;
	apu->triangle.osc.delay = 0;
	apu->triangle.osc.last_amp = 0;
	
	apu->noise.noise = 1 << 14;
	apu->noise.env.envelope = 0;
	apu->noise.env.env_delay = 0;
	apu->noise.env.osc.delay = 0;
	apu->noise.env.osc.last_amp = 0;
	
	dmc_reset( &apu->dmc );
	
	apu->last_time = 0;
	apu->last_dmc_time = 0;
	apu->osc_enables = 0;
	apu->irq_flag = 0;
	apu->earliest_irq = NES_APU_NO_IRQ;
	apu->frame_delay = 1;
	start_frame_counter( apu, 0x00 );
	nes_apu_write_register( apu, 0, 0x4015, 0x00 );
	
	for ( addr = NES_APU_START_ADDR; addr <= 0x4013; addr++ )
		nes_apu_write_register( apu, 0, addr, (addr & 3) ? 0x00 : 0x10 );
	
	apu->dmc.dac = initial_dmc_dac;
	if ( !apu->dmc.nonlinear )
		apu->triangle.osc.last_amp = 15;
}

void nes_apu_soft_reset( nes_apu_t* apu )
{
	int i;
	
	apu->last_time = 0;
	apu->last_dmc_time = 0;
	apu->frame_delay = 1;
	apu->dmc.osc.delay |= 1;
	nes_apu_write_register( apu, 0, 0x4015, 0x00 );
	start_frame_counter( apu, apu->frame_mode );
	apu->irq_flag = 0;
	apu_irq_changed( apu );
	
	apu->triangle.phase = 1;
	apu->dmc.dac &= 1;
	
	/* the sound buffer is cleared along with this */
	for ( i = 0; i < nes_apu_osc_count; i++ )
		apu->oscs [i]->last_amp = 0;
	if ( !apu->dmc.nonlinear )
		apu->triangle.osc.last_amp = 15;
}

/* frames */

void nes_apu_run_until( nes_apu_t* apu, nes_time_t end_time )
{
	if ( end_time > nes_apu_next_dmc_read_time( apu ) )
	{
		nes_time_t start = apu->last_dmc_time;
		apu->last_dmc_time = end_time;
		dmc_run( &apu->dmc, start, end_time );
	}
}

void nes_apu_run_until_( nes_apu_t* apu, nes_time_t end_time )
{
	if ( end_time == apu->last_time )
		return;
	
	if ( apu->last_dmc_time < end_time )
	{
		nes_time_t start = apu->last_dmc_time;
		apu->last_dmc_time = end_time;
		dmc_run( &apu->dmc, start, end_time );
	}
	
	for ( ;; )
	{
		/* earlier of next frame time or end time */
		nes_time_t time = apu->last_time + apu->frame_delay;
		if ( time > end_time )
			time = end_time;
		apu->frame_delay -= time - apu->last_time;
		
		/* run oscs to present */
		square_run( &apu->square1, &apu->square_synth, apu->last_time, time );
		square_run( &apu->square2, &apu->square_synth, apu->last_time, time );
		triangle_run( &apu->triangle, apu->last_time, time );
		noise_run( &apu->noise, apu->last_time, time );
		apu->last_time = time;
		
		if ( time == end_time )
			break; /* no more frames to run */
		
		/* take frame-specific actions */
		apu->frame_delay = apu->frame_period;
		switch ( apu->frame++ )
		{
			case 0:
				if ( !(apu->frame_mode & 0xc0) )
				{
					apu->next_irq = time + apu->frame_period * 4 + 1;
					apu->irq_flag = 1;
				}
				/* fall through */
			case 2:
				/* clock length and sweep on frames 0 and 2 */
				OSC_CLOCK_LENGTH( &apu->square1.env.osc, 0x20 )
				OSC_CLOCK_LENGTH( &apu->square2.env.osc, 0x20 )
				OSC_CLOCK_LENGTH( &apu->noise.env.osc, 0x20 )
				OSC_CLOCK_LENGTH( &apu->triangle.osc, 0x80 ) /* different bit for halt flag on triangle */
				
				square_clock_sweep( &apu->square1, -1 );
				square_clock_sweep( &apu->square2, 0 );
				if ( apu->dmc.pal_mode && apu->frame == 3 )
					apu->frame_delay -= 2;
				break;
			
			case 1:
				/* frame 1 is slightly shorter, or frame 2 with PAL */
				if ( !apu->dmc.pal_mode )
					apu->frame_delay -= 2;
				break;
			
			case 3:
				apu->frame = 0;
				
				/* frame 3 is almost twice as long in mode 1 */
				if ( apu->frame_mode & 0x80 )
					apu->frame_delay += apu->frame_period - (apu->dmc.pal_mode ? 2 : 6);
				break;
		}
		
		/* clock envelopes and linear counter every frame */
		triangle_clock_linear_counter( &apu->triangle );
		clock_envelope( &apu->square1.env );
		clock_envelope( &apu->square2.env );
		clock_envelope( &apu->noise.env );
	}
}

void nes_apu_end_frame( nes_apu_t* apu, nes_time_t end_time )
{
	if ( end_time > apu->last_time )
		nes_apu_run_until_( apu, end_time );
	
	if ( apu->dmc.nonlinear )
	{
		nes_osc_t* osc;
		nes_time_t const time = apu->last_time;
		int last_amp;
		
		osc = &apu->square1.env.osc;
		last_amp = osc->last_amp;
		osc->last_amp = 0;
		if ( osc->output && last_amp )
			blip_synth_offset_good( &apu->square_synth, time, -last_amp, osc->output );
		
		osc = &apu->square2.env.osc;
		last_amp = osc->last_amp;
		osc->last_amp = 0;
		if ( osc->output && last_amp )
			blip_synth_offset_good( &apu->square_synth, time, -last_amp, osc->output );
		
		osc = &apu->triangle.osc;
		last_amp = osc->last_amp;
		osc->last_amp = 0;
		if ( osc->output && last_amp )
			blip_synth_offset_med( &apu->triangle.synth, time, -last_amp, osc->output );
		
		osc = &apu->noise.env.osc;
		last_amp = osc->last_amp;
		osc->last_amp = 0;
		if ( osc->output && last_amp )
			blip_synth_offset_med( &apu->noise.synth, time, -last_amp, osc->output );
		
		osc = &apu->dmc.osc;
		last_amp = osc->last_amp;
		osc->last_amp = 0;
		if ( osc->output && last_amp )
			blip_synth_offset_med( &apu->dmc.synth, time, -last_amp, osc->output );
	}
	
	/* make times relative to new frame */
	apu->last_time -= end_time;
	
	apu->last_dmc_time -= end_time;
	
	if ( apu->next_irq != NES_APU_NO_IRQ )
		apu->next_irq -= end_time;
	if ( apu->dmc.next_irq != NES_APU_NO_IRQ )
		apu->dmc.next_irq -= end_time;
	if ( apu->earliest_irq != NES_APU_NO_IRQ )
	{
		apu->earliest_irq -= end_time;
		if ( apu->earliest_irq < 0 )
			apu->earliest_irq = 0;
	}
}

/* registers */

void nes_apu_write_register( nes_apu_t* apu, nes_time_t time, nes_addr_t addr, int data )
{
	int counted = 0;
	
	/* Ignore addresses outside range */
	if ( addr < NES_APU_START_ADDR || NES_APU_END_ADDR < addr )
		return;
	
	if ( addr < 0x4010 && (addr & 3) == 3 && apu->last_time + apu->frame_delay < time )
	{
		/* the length counter isn't loaded in the cycle it counts in */
		nes_osc_t const* osc = apu->oscs [(addr - NES_APU_START_ADDR) >> 2];
		nes_apu_run_until_( apu, time - 1 );
		counted = osc->length_counter;
		nes_apu_run_until_( apu, time );
		counted -= osc->length_counter;
	}
	nes_apu_run_until_( apu, time );
	
	if ( addr < 0x4014 )
	{
		/* Write to channel */
		int osc_index = (addr - NES_APU_START_ADDR) >> 2;
		nes_osc_t* osc = apu->oscs [osc_index];
		
		int reg = addr & 3;
		osc->regs [reg] = data;
		osc->reg_written [reg] = 1;
		
		if ( osc_index == 4 )
		{
			/* handle DMC specially */
			dmc_write_register( &apu->dmc, reg, data );
		}
		else if ( reg == 3 )
		{
			/* load length counter */
			if ( ((apu->osc_enables >> osc_index) & 1) && !counted )
				osc->length_counter = length_table [(data >> 3) & 0x1f];
			
			/* reset square phase */
			if ( osc_index < 2 )
				((nes_square_t*) osc)->phase = square_phase_range - 1;
		}
	}
	else if ( addr == 0x4015 )
	{
		/* Channel enables */
		int i, recalc_irq, old_enables;
		for ( i = nes_apu_osc_count; i--; )
			if ( !((data >> i) & 1) )
				apu->oscs [i]->length_counter = 0;
		
		recalc_irq = apu->dmc.irq_flag;
		apu->dmc.irq_flag = 0;
		
		old_enables = apu->osc_enables;
		apu->osc_enables = data;
		if ( !(data & 0x10) )
		{
			apu->dmc.next_irq = NES_APU_NO_IRQ;
			recalc_irq = 1;
		}
		else if ( !(old_enables & 0x10) )
		{
			dmc_start( &apu->dmc ); /* dmc just enabled */
		}
		
		if ( recalc_irq )
			apu_irq_changed( apu );
	}
	else if ( addr == 0x4017 )
	{
		/* Frame mode */
		int irq_enabled = !(data & 0x40);
		apu->frame_mode = data;
		apu->irq_flag &= irq_enabled;
		apu->next_irq = NES_APU_NO_IRQ;
		
		/* mode 1 */
		apu->frame_delay = (apu->frame_delay & 1);
		apu->frame = 0;
		
		if ( !(data & 0x80) )
		{
			/* mode 0 */
			apu->frame = 1;
			apu->frame_delay += apu->frame_period;
			if ( irq_enabled )
				apu->next_irq = time + apu->frame_delay + apu->frame_period * 3 + 1;
		}
		
		apu_irq_changed( apu );
	}
}

int nes_apu_read_status( nes_apu_t* apu, nes_time_t time )
{
	int i, result;
	
	nes_apu_run_until_( apu, time - 1 );
	
	result = (apu->dmc.irq_flag << 7) | (apu->irq_flag << 6);
	
	/* The flag is set three cycles in a row, the first just before the lengths */
	if ( !apu->frame_delay && !apu->frame && !(apu->frame_mode & 0xc0) )
		result |= 0x40;
	
	for ( i = 0; i < nes_apu_osc_count; i++ )
		if ( apu->oscs [i]->length_counter )
			result |= 1 << i;
	
	nes_apu_run_until_( apu, time );
	
	/* next_irq is a cycle after the next time it's set, so this is until the last of the three */
	if ( apu->irq_flag && (apu->next_irq == NES_APU_NO_IRQ || time > apu->next_irq - apu->frame_period * 4 + 1) )
	{
		apu->irq_flag = 0;
		apu_irq_changed( apu );
	}
	
	return result;
}

/* State */

/* When the frame counter gets to the step that has the interrupt */
static nes_time_t frame_irq_step( nes_apu_t const* apu )
{
	nes_time_t time = apu->last_time + apu->frame_delay;
	if ( apu->frame )
		time += apu->frame_period * (4 - apu->frame);
	if ( apu->frame == 1 || (apu->frame == 2 && apu->dmc.pal_mode) )
		time -= 2;
	return time;
}

void nes_apu_save_state( const nes_apu_t* apu, apu_state_t* state )
{
	const nes_square_t* sq;
	apu_square_state_t* ss;
	int i;
	
	for ( i = 0; i < nes_apu_osc_count * 4; i++ )
		state->apu.w40xx [i] = apu->oscs [i >> 2]->regs [i & 3];
	state->apu.w40xx [0x11] = apu->dmc.dac;
	
	state->apu.w4015       = apu->osc_enables;
	state->apu.w4017       = apu->frame_mode;
	state->apu.frame_delay = apu->frame_delay;
	state->apu.frame_step  = apu->frame;
	state->apu.irq_flag    = apu->irq_flag;
	
	sq = &apu->square1;
	ss = &state->square1;
	for ( i = 0; i < 2; i++ )
	{
		ss->env [0]        = sq->env.env_delay;
		ss->env [1]        = sq->env.envelope;
		ss->env [2]        = sq->env.osc.reg_written [3];
		ss->delay          = sq->env.osc.delay;
		ss->length_counter = sq->env.osc.length_counter;
		ss->phase          = sq->phase;
		ss->swp_delay      = sq->sweep_delay;
		ss->swp_reset      = sq->env.osc.reg_written [1];
		sq = &apu->square2;
		ss = &state->square2;
	}
	
	state->square1.frame_irq = 0;
	if ( apu->next_irq != NES_APU_NO_IRQ )
	{
		nes_time_t const after = apu->next_irq - frame_irq_step( apu );
		if ( (unsigned) after < 0xFF )
			state->square1.frame_irq = (uint8_t) (after + 1);
	}
	state->square2.frame_irq = (uint8_t) NES_MIN( apu->earliest_irq, 0xFF );
	
	state->triangle.delay          = apu->triangle.osc.delay;
	state->triangle.length_counter = apu->triangle.osc.length_counter;
	state->triangle.linear_counter = apu->triangle.linear_counter;
	state->triangle.phase          = apu->triangle.phase;
	state->triangle.linear_mode    = apu->triangle.osc.reg_written [3];
	
	state->noise.env [0]         = apu->noise.env.env_delay;
	state->noise.env [1]         = apu->noise.env.envelope;
	state->noise.env [2]         = apu->noise.env.osc.reg_written [3];
	state->noise.delay           = apu->noise.env.osc.delay;
	state->noise.length_counter  = apu->noise.env.osc.length_counter;
	state->noise.shift_reg       = apu->noise.noise;
	
	state->dmc.delay       = apu->dmc.osc.delay;
	state->dmc.remain      = apu->dmc.osc.length_counter;
	state->dmc.buf         = apu->dmc.buf;
	state->dmc.bits_remain = apu->dmc.bits_remain;
	state->dmc.bits        = apu->dmc.bits;
	state->dmc.buf_full    = apu->dmc.buf_full;
	state->dmc.silence     = apu->dmc.silence;
	state->dmc.irq_flag    = apu->dmc.irq_flag;
	state->dmc.addr        = apu->dmc.address | 0x8000;
}

void nes_apu_load_state( nes_apu_t* apu, apu_state_t const* state )
{
	nes_square_t* sq;
	const apu_square_state_t* ss;
	int i;
	
	nes_apu_reset( apu, apu->dmc.pal_mode, 0 );
	
	nes_apu_write_register( apu, 0, 0x4017, state->apu.w4017 );
	nes_apu_write_register( apu, 0, 0x4015, state->apu.w4015 );
	apu->osc_enables = state->apu.w4015; /* DMC clears bit 4 */
	
	for ( i = 0; i < nes_apu_osc_count * 4; i++ )
	{
		int n = state->apu.w40xx [i];
		apu->oscs [i >> 2]->regs [i & 3] = n;
		nes_apu_write_register( apu, 0, 0x4000 + i, n );
	}
	
	apu->frame_delay = state->apu.frame_delay;
	apu->frame       = state->apu.frame_step;
	apu->irq_flag    = state->apu.irq_flag != 0;
	
	sq = &apu->square1;
	ss = &state->square1;
	for ( i = 0; i < 2; i++ )
	{
		sq->env.env_delay            = ss->env [0];
		sq->env.envelope             = ss->env [1];
		sq->env.osc.reg_written [3]  = ss->env [2] != 0;
		sq->env.osc.delay            = ss->delay;
		sq->env.osc.length_counter   = ss->length_counter;
		sq->phase                    = ss->phase;
		sq->sweep_delay              = ss->swp_delay;
		sq->env.osc.reg_written [1]  = ss->swp_reset != 0;
		sq = &apu->square2;
		ss = &state->square2;
	}
	
	apu->triangle.osc.delay           = state->triangle.delay;
	apu->triangle.osc.length_counter  = state->triangle.length_counter;
	apu->triangle.linear_counter      = state->triangle.linear_counter;
	apu->triangle.phase               = state->triangle.phase;
	apu->triangle.osc.reg_written [3] = state->triangle.linear_mode != 0;
	
	apu->noise.env.env_delay           = state->noise.env [0];
	apu->noise.env.envelope            = state->noise.env [1];
	apu->noise.env.osc.reg_written [3] = state->noise.env [2] != 0;
	apu->noise.env.osc.delay           = state->noise.delay;
	apu->noise.env.osc.length_counter  = state->noise.length_counter;
	apu->noise.noise                   = state->noise.shift_reg;
	
	apu->dmc.osc.delay          = state->dmc.delay;
	apu->dmc.osc.length_counter = state->dmc.remain;
	apu->dmc.buf                = state->dmc.buf;
	apu->dmc.bits_remain        = state->dmc.bits_remain;
	/* counts 8 down to 1; any other value from a damaged state would never
	reach the next sample fetch and stall the CPU waiting for it */
	if ( (unsigned) (apu->dmc.bits_remain - 1) > 7 )
		apu->dmc.bits_remain = 8;
	apu->dmc.bits               = state->dmc.bits;
	apu->dmc.buf_full           = state->dmc.buf_full != 0;
	apu->dmc.silence            = state->dmc.silence != 0;
	apu->dmc.irq_flag           = state->dmc.irq_flag != 0;
	apu->dmc.address            = state->dmc.addr & 0x7fff;
	
	if ( !(apu->frame_mode & 0xc0) )
		apu->next_irq = frame_irq_step( apu ) + (state->square1.frame_irq ? state->square1.frame_irq - 1 : 2);
	dmc_recalc_irq( &apu->dmc );
	apu_irq_changed( apu );
	if ( apu->irq_flag && state->square2.frame_irq < 4 )
		apu->earliest_irq = state->square2.frame_irq;
	
	/* force channels to have correct last_amp levels after load state */
	square_run( &apu->square1, &apu->square_synth, apu->last_time, apu->last_time );
	square_run( &apu->square2, &apu->square_synth, apu->last_time, apu->last_time );
	triangle_run( &apu->triangle, apu->last_time, apu->last_time );
	noise_run( &apu->noise, apu->last_time, apu->last_time );
	dmc_run( &apu->dmc, apu->last_time, apu->last_time );
}
