/* Makes vrc7_fm_tables.h, which the VRC7's FM synthesis reads in place. Only this needs
floating point. */

#include <math.h>
#include <stdio.h>

#define PI 3.14159265358979323846

enum { quarter = 256, silent = 2816 };

static void print( char const* name, int const* in, int count )
{
	int i;
	printf( "static const uint16_t %s [%d] =\n{", name, count );
	for ( i = 0; i < count; i++ )
		printf( "%s0x%04X%s", i % 12 ? " " : "\n\t", (unsigned) in [i], i < count - 1 ? "," : "" );
	printf( "\n};\n\n" );
}

int main( void )
{
	static int wave [2048];
	static int linear [4864];
	int i;
	
	/* minus the logarithm of a sine, 256 steps for each 6 dB, with the sign in the top
	bit; and then with nothing instead of its lower half */
	for ( i = 0; i < 1024; i++ )
	{
		int const at = (i & quarter) ? quarter - 1 - (i & (quarter - 1)) : (i & (quarter - 1));
		int const n  = (int) floor( -log( sin( (at + 0.5) * PI / 2 / quarter ) ) / log( 2.0 ) * 256 + 0.5 );
		wave [i]        = i < 512 ? n : n | 0x8000;
		wave [i + 1024] = i < 512 ? n : silent;
	}
	
	/* back from that */
	for ( i = 0; i < 4864; i++ )
	{
		int const mantissa = (int) floor( (pow( 2.0, (255 - (i & 255)) / 256.0 ) - 1) * 1024 + 0.5 );
		linear [i] = (i >> 8) > 11 ? 0 : ((mantissa + 1024) >> (i >> 8)) * 2;
	}
	
	printf( "/* Made by tools/gen_vrc7_fm_tables.c */\n\n" );
	print( "fm_waves", wave, 2048 );
	print( "fm_linear", linear, 4864 );
	return 0;
}
