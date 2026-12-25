/* The Nes_Nonlinearizer DAC curve in exact 64-bit integer arithmetic, shared
 * by gen_nes_nonlin_table.c and verify_nes_nonlin_table.c.
 *
 *   d = gain * 163.67 / (24329/n + 100),  n = 202*j/(range-1),
 *   gain = 32767 * 1.3,  range = table_size * 3/4
 * =>  d = 32767*13*16367*202*j / (1000 * (24329*(range-1) + 20200*j))
 */
#ifndef NONLIN_CURVE_H
#define NONLIN_CURVE_H

#include <stdint.h>

enum { table_bits = 11 };
enum { table_size = 1 << table_bits };

static void nonlin_curve( int16_t* table )
{
	int const range = table_size * 3 / 4;               /* table_size * 0.75, exact */
	int64_t const knum = (int64_t) 32767 * 13 * 16367 * 202;
	int i;
	for ( i = 0; i < table_size; i++ )
	{
		int const offset = table_size - range;
		int j = i - offset;
		int64_t out = 0;
		if ( j != 0 )
		{
			int64_t num = knum * j;
			int64_t den = (int64_t) 1000 * ((int64_t) 24329 * (range - 1) + (int64_t) 20200 * j);
			out = num / den;                            /* trunc toward zero, matching (int)d */
		}
		table [j & (table_size - 1)] = (int16_t) out;
	}
}

#endif
