/* The curves of the 2A03's two DACs in exact 64-bit integer arithmetic, shared by
 * gen_nes_nonlin_table.c and verify_nes_nonlin_table.c.
 *
 *   squares:                   95.88  / (8128 / (s1 + s2) + 100)
 *   triangle, noise and DMC:  159.79 / (1 / (t / 8227 + n / 12241 + d / 22638) + 100)
 *
 * times gain. Entry i is for a sum of i * 8 in the units that a channel's level has in
 * the sound buffer: square_unit for one of a square, triangle_unit for one of the
 * triangle. Those of the noise and the DMC are in the ratio of the formula. The last
 * entries are for sums below 0. These and what is above the highest sums of 30 for the
 * squares and 11760 / 165 for the others are only for the overshoot of the synthesis.
 */
#ifndef NONLIN_CURVE_H
#define NONLIN_CURVE_H

#include <stdint.h>

enum { table_bits = 11 };
enum { table_size = 1 << table_bits };
enum { below_0 = 384 };
enum { square_unit = 365, triangle_unit = 165 };

/* gain is 32767 * 1.3 */
#define GAIN_10 ((int64_t) 32767 * 13)

static void nonlin_curves( int16_t* square, int16_t* tnd )
{
	int i;
	for ( i = 0; i < table_size; i++ )
	{
		int64_t const j = (i < table_size - below_0) ? i : i - table_size;
		/* s = 8 * j / square_unit: 95.88 * s / (8128 + 100 * s) */
		square [i] = (int16_t) (GAIN_10 * 9588 * 8 * j /
				(1000 * (8128 * square_unit + 100 * 8 * j)));
		/* x = 8 * j / (triangle_unit * 8227): 159.79 * x / (1 + 100 * x) */
		tnd [i] = (int16_t) (GAIN_10 * 15979 * 8 * j /
				(1000 * ((int64_t) triangle_unit * 8227 + 100 * 8 * j)));
	}
}

#endif
