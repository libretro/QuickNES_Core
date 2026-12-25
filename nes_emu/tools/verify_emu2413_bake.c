/* Validation harness for the emu2413 table bake.
 *
 * Runtime consistency check for the baked path: fingerprints every baked
 * table and checksums a calc sweep that exercises the FM, EG, PM/AM and key
 * on/off paths. The float reference that produced the baked tables lives in
 * gen_emu2413_tables.c; a byte-diff of its output against emu2413_tables.h is
 * the bake check.
 *
 *   cc -O2 -I.. -I../../libretro/libretro-common/include -o v \
 *      verify_emu2413_bake.c ../emu2413.c && ./v
 *
 * Expected:
 *   tables_fnv=455e75dea38c0d76
 *   output_fnv=cf3174b9d9e311db
 */
#include <stdio.h>
#include <string.h>
#include "emu2413.h"
#include "emu2413_tables.h"
#include "fnv64.h"

int main(void)
{
	static OPLL o;
	fnv64_t h, oh;
	int inst, ch, s;

	OPLL_init(&o, 3579545);

	/* (1) Fingerprint every baked table directly. */
	fnv64_init(&h);
	fnv64_add(&h, baked_AR_ADJUST_TABLE, sizeof baked_AR_ADJUST_TABLE);
	fnv64_add(&h, baked_DB2LIN_TABLE,    sizeof baked_DB2LIN_TABLE);
	fnv64_add(&h, baked_fullsintable,    sizeof baked_fullsintable);
	fnv64_add(&h, baked_halfsintable,    sizeof baked_halfsintable);
	fnv64_add(&h, baked_pmtable,         sizeof baked_pmtable);
	fnv64_add(&h, baked_amtable,         sizeof baked_amtable);
	fnv64_add(&h, baked_tllTable,        sizeof baked_tllTable);
	fnv64_add(&h, baked_dphaseARTable,   sizeof baked_dphaseARTable);
	fnv64_add(&h, baked_dphaseDRTable,   sizeof baked_dphaseDRTable);
	fnv64_add(&h, &baked_pm_dphase,      sizeof baked_pm_dphase);
	fnv64_add(&h, &baked_am_dphase,      sizeof baked_am_dphase);
	printf("tables_fnv=%08lx%08lx\n", h.hi, h.lo);

	/* (2) Output sweep: program a spread of instruments / fnums / blocks /
	 * volumes across all 9 channels, key on, run the synth, key off, run more.
	 * Checksum the full int16 stream so any divergence in the calc path (not
	 * just the tables) is caught. */
	fnv64_init(&oh);
	for (inst = 0; inst < 16; inst++)
	{
		OPLL_reset(&o);
		for (ch = 0; ch < 9; ch++)
		{
			int fnum  = 100 + ch * 97 + inst * 13;
			int block = (ch + inst) & 7;
			OPLL_writeReg(&o, 0x10 + ch, fnum & 0xff);
			OPLL_writeReg(&o, 0x20 + ch, 0x10 | ((block & 7) << 1) | ((fnum >> 8) & 1)); /* key on */
			OPLL_writeReg(&o, 0x30 + ch, ((inst & 0xf) << 4) | (ch & 0xf));              /* inst|vol */
		}
		for (s = 0; s < 4096; s++)
		{
			e_int16 v = OPLL_calc(&o);
			fnv64_add(&oh, &v, sizeof v);
		}
		/* Key off all channels and run the release tail. */
		for (ch = 0; ch < 9; ch++)
		{
			int fnum  = 100 + ch * 97 + inst * 13;
			int block = (ch + inst) & 7;
			OPLL_writeReg(&o, 0x20 + ch, ((block & 7) << 1) | ((fnum >> 8) & 1)); /* key off */
		}
		for (s = 0; s < 2048; s++)
		{
			e_int16 v = OPLL_calc(&o);
			fnv64_add(&oh, &v, sizeof v);
		}
	}
	printf("output_fnv=%08lx%08lx\n", oh.hi, oh.lo);
	return 0;
}
