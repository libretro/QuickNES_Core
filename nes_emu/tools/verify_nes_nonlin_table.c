/* Validation for the bake of the DACs' curves: recompute them in exact 64-bit
 * integer arithmetic and compare against the baked header. Must match.
 *   cc -O2 -I.. -o v verify_nes_nonlin_table.c && ./v
 */
#include <stdio.h>
#include <string.h>
#include "nonlin_curve.h"
#include "nes_nonlin_table.h"

int main(void)
{
	static int16_t square [table_size];
	static int16_t tnd [table_size];
	nonlin_curves( square, tnd );
	if ( sizeof square == sizeof baked_square_table && sizeof tnd == sizeof baked_tnd_table &&
			memcmp( square, baked_square_table, sizeof square ) == 0 &&
			memcmp( tnd, baked_tnd_table, sizeof tnd ) == 0 )
	{
		printf( "nonlin bake: IDENTICAL (2 * %d entries)\n", table_size );
		return 0;
	}
	printf( "nonlin bake: MISMATCH\n" );
	return 1;
}
