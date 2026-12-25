/* Validation for the nonlinearizer DAC bake: recompute the curve in exact
 * 64-bit integer arithmetic and compare against the baked header. Must match.
 *   cc -O2 -I.. -o v verify_nes_nonlin_table.c && ./v
 */
#include <stdio.h>
#include <string.h>
#include "nonlin_curve.h"
#include "nes_nonlin_table.h"

int main(void)
{
	static int16_t ref [table_size];
	nonlin_curve( ref );
	if ( sizeof ref == sizeof baked_nonlin_table &&
			memcmp( ref, baked_nonlin_table, sizeof ref ) == 0 )
	{
		printf( "nonlin bake: IDENTICAL (%d entries)\n", table_size );
		return 0;
	}
	printf( "nonlin bake: MISMATCH\n" );
	return 1;
}
