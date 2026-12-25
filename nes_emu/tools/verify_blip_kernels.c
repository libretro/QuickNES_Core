/* Validation of the baked runtime kernel path.
 * blip_synth_treble_eq() borrows baked kernels; the float reference is
 * gen_blip_kernels.c. The FNV over every synth's impulses across all 48
 * combos -- after treble_eq and again after a volume() rescale -- must match
 * the value the reference produced.
 *
 *   cc -O2 -I.. -I../../libretro/libretro-common/include -o v \
 *      verify_blip_kernels.c ../Blip_Buffer.c && ./v
 *
 * Expected:
 *   impulses_fnv=bf87116b0323ec00
 */
#include <stdio.h>
#include "Blip_Buffer.h"
#include "fnv64.h"

struct eq { int treble; int32_t rolloff; };
static const struct eq eqs [6] = { {-1,80},{-15,80},{-12,180},{0,1},{5,1},{-47,2000} };
static const int32_t rates [4] = { 32000, 44100, 48000, 96000 };

static void sweep( fnv64_t* h, int quality )
{
	int const size = BLIP_RES / 2 * quality + 1;
	int e, r;
	for ( e = 0; e < 6; e++ )
	for ( r = 0; r < 4; r++ )
	{
		blip_synth_t s1, s2;
		blip_eq_t eq;
		eq.treble = eqs [e].treble;
		eq.rolloff_freq = eqs [e].rolloff;
		eq.sample_rate = rates [r];
		eq.cutoff_freq = 0;

		blip_synth_init( &s1, quality );
		blip_synth_treble_eq( &s1, &eq );
		fnv64_add( h, s1.impulses, size * sizeof (short) );

		/* Exercise the shared volume rescale path. 32768 in Q30 gives
		 * new_unit = 1/32768 -> factor 1.0 -> one kernel-shift + adjust_impulse. */
		blip_synth_init( &s2, quality );
		blip_synth_volume( &s2, 32768, 1 );
		blip_synth_treble_eq( &s2, &eq );
		fnv64_add( h, s2.impulses, size * sizeof (short) );
	}
}

int main(void)
{
	fnv64_t h;
	fnv64_init( &h );
	sweep( &h, 8 );
	sweep( &h, 12 );
	printf( "impulses_fnv=%08lx%08lx\n", h.hi, h.lo );
	return 0;
}
