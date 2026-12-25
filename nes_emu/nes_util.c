/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "nes_util.h"

/* Copyright (C) 2004-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

/* game_genie_patch_t */

nes_err_t game_genie_patch_decode( game_genie_patch_t* patch, const char* in )
{
	enum { code_len = 8 };
	static char const letters [17] = "AEPOZXLUGKISTVYN";
	unsigned char result [code_len];
	size_t const in_len = strlen( in );
	int i;
	
	if ( in_len != 6 && in_len != 8 )
		return "Game Genie code is wrong length";
	
	memset( result, 0, sizeof result );
	for ( i = 0; i < code_len; i++ )
	{
		int c = 'A';
		int n;
		if ( (size_t) i < in_len )
		{
			c = (unsigned char) in [i];
			if ( c >= 'a' && c <= 'z' )
				c -= 'a' - 'A';
		}
		
		for ( n = 0; letters [n] != c; n++ )
			if ( n == 15 )
				return "Game Genie code had invalid character";
		
		result [i] |= n >> 1;
		result [(i + 1) % code_len] |= (n << 3) & 0x0f;
	}
	
	patch->addr = (unsigned) (result [3]<<12 | result [5]<<8 | result [2]<<4 | result [4]);
	patch->change_to = result [1]<<4 | result [0];
	patch->compare_with = -1;
	if ( patch->addr & 0x8000 )
		patch->compare_with = result [7]<<4 | result [6];
	patch->addr |= 0x8000;
	
	return 0;
}

int game_genie_patch_apply( const game_genie_patch_t* patch, nes_cart_t* cart )
{
	int32_t bank_size = 32 * 1024L; /* mappers 0, 2, 3, 7, 11, 34, 71, 87 */
	int const mask = (patch->compare_with >= 0 ? ~0 : 0);
	uint8_t* p;
	int32_t n;
	int count = 0;
	
	if ( !cart->owned )
		return 0;
	
	/* determine bank size */
	switch ( nes_cart_mapper_code( cart ) )
	{
	case 1:   /* MMC1 */
	case 71:  /* Camerica */
	case 232: /* Quattro */
		bank_size = 16 * 1024L;
		break;
	
	case 4:  /* MMC3 */
	case 5:  /* MMC5 */
	case 24: /* VRC6 */
	case 26: /* VRC6 */
	case 69: /* FME7 */
		bank_size = 8 * 1024L;
		break;
	}
	
	/* patch each bank (not very good, since it might patch banks that never
	occupy that address) */
	p = cart->owned + (cart->prg - (const uint8_t*) cart->owned) + patch->addr % bank_size;
	for ( n = cart->prg_size / bank_size; n--; p += bank_size )
	{
		if ( !((*p ^ patch->compare_with) & mask) )
		{
			*p = (uint8_t) patch->change_to;
			count++;
		}
	}
	return count;
}

/* cheat_value_finder_t */

void cheat_value_finder_start( cheat_value_finder_t* f, nes_emu_t* new_emu )
{
	f->emu = new_emu;
	f->pos = 0;
	memcpy( f->original, nes_emu_low_mem( new_emu ), nes_emu_low_mem_size );
	memset( f->changed, 0, nes_emu_low_mem_size );
}

void cheat_value_finder_rescan( cheat_value_finder_t* f )
{
	uint8_t const* low_mem = nes_emu_low_mem( f->emu );
	int i;
	for ( i = 0; i < nes_emu_low_mem_size; i++ )
	{
		f->changed [i] |= f->original [i] ^ low_mem [i];
		f->original [i] = low_mem [i];
	}
}

void cheat_value_finder_search( cheat_value_finder_t* f, int new_original, int new_changed )
{
	f->original_value = new_original;
	f->changed_value = new_changed;
	f->pos = -1;
}

int cheat_value_finder_next_match( cheat_value_finder_t* f, int* addr )
{
	uint8_t const* low_mem = nes_emu_low_mem( f->emu );
	while ( ++f->pos < nes_emu_low_mem_size )
	{
		if ( !f->changed [f->pos] )
		{
			int old = (f->original [f->pos] - f->original_value) & 0xff;
			int cur = (low_mem [f->pos] - f->changed_value) & 0xff;
			
			if ( old == cur )
			{
				if ( addr )
					*addr = f->pos;
				return (old ^ 0x80) - 0x80; /* sign-extend */
			}
		}
	}
	
	return cheat_no_match;
}

int cheat_value_finder_change_value( cheat_value_finder_t* f, int new_value )
{
	uint8_t* low_mem = nes_emu_low_mem( f->emu );
	int result = low_mem [f->pos];
	low_mem [f->pos] = (uint8_t) new_value;
	return result;
}
