/* Experimental utilities for NES emulator */

/* Nes_Emu 0.7.0 */

#ifndef NES_UTIL_H
#define NES_UTIL_H

#include "blargg_common.h"
#include "Nes_Cart.h"
#include "Nes_Emu.h"

typedef struct game_genie_patch
{
	unsigned addr;    /* always 0x8000 or greater */
	int change_to;
	int compare_with; /* if -1, always change byte */
} game_genie_patch_t;

/* Decode Game Genie code */
nes_err_t game_genie_patch_decode( game_genie_patch_t*, const char* in );

/* Apply patch to cartridge data. Might not work for some codes, since this
really requires emulator support. Returns number of bytes changed, where 0
means patch wasn't for that cartridge. The cartridge must own its data;
nothing is changed in one that borrows the caller's ROM image. */
int game_genie_patch_apply( const game_genie_patch_t*, nes_cart_t* );

enum { cheat_no_match = 0x100 };

typedef struct cheat_value_finder
{
	nes_emu_t* emu;
	int original_value;
	int changed_value;
	int pos;
	uint8_t original [nes_emu_low_mem_size];
	uint8_t changed  [nes_emu_low_mem_size];
} cheat_value_finder_t;

/* Start scanning emulator's memory for values that are constantly changing. */
void cheat_value_finder_start( cheat_value_finder_t*, nes_emu_t* );

/* Rescan memory and eliminate any changed bytes from later matching.
Should be called many times after start() and before search(). */
void cheat_value_finder_rescan( cheat_value_finder_t* );

/* Start search for any bytes which changed by difference between original
and changed values. */
void cheat_value_finder_search( cheat_value_finder_t*, int original, int changed );

/* Get next match and return its delta from changed value (closer to 0
is more likely to be a match), or cheat_no_match if there are no more
matches. Optionally returns address of matched byte. */
int cheat_value_finder_next_match( cheat_value_finder_t*, int* addr );

/* Change current match to new value. Returns previous value. */
int cheat_value_finder_change_value( cheat_value_finder_t*, int new_value );

#endif
