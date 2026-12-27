/* NES PPU emulator graphics rendering */

/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Core.h"

#include <retro_endianness.h>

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

enum { image_width = nes_ppu_image_width };
enum { scanline_len = nes_ppu_scanline_len };
enum { max_sprites = 64 };

#define SPRITE_TILE_INDEX( ppu, sprite, tile ) {\
	tile = (sprite) [1] + ((ppu)->st.w2000 << 5 & 0x100);\
	if ( (ppu)->st.w2000 & 0x20 )\
		tile = (tile & 1) * 0x100 + (tile & 0xfe); }

/* Fill */

static void fill_background( nes_ppu_t* ppu, int count )
{
	ptrdiff_t const next_line = ppu->scanline_row_bytes - image_width;
	uint8_t* pixels = ppu->scanline_pixels;
	uint32_t fill = ppu->palette_offset;
	
	if ( (ppu->st.vram_addr & 0x3f00) == 0x3f00 && !(ppu->st.w2001 & 0x18) )
	{
		/* PPU uses current palette entry if addr is within palette ram and nothing is rendered */
		int color = ppu->st.vram_addr & 0x1f;
		if ( !(color & 3) )
			color &= 0x0f;
		fill += color * 0x01010101;
	}
	
	while ( count-- )
	{
		int n;
		for ( n = image_width / 16; n--; )
		{
			retro_unaligned32( pixels      ) = fill;
			retro_unaligned32( pixels +  4 ) = fill;
			retro_unaligned32( pixels +  8 ) = fill;
			retro_unaligned32( pixels + 12 ) = fill;
			pixels += 16;
		}
		pixels += next_line;
	}
}

static void clip_left( nes_ppu_t* ppu, int count )
{
	ptrdiff_t const next_line = ppu->scanline_row_bytes;
	uint8_t* p = ppu->scanline_pixels;
	uint32_t const fill = ppu->palette_offset;
	
	while ( count-- )
	{
		retro_unaligned32( p     ) = fill;
		retro_unaligned32( p + 4 ) = fill;
		p += next_line;
	}
}

static void save_left( nes_ppu_t* ppu, int count )
{
	ptrdiff_t const next_line = ppu->scanline_row_bytes;
	uint8_t const* in = ppu->scanline_pixels;
	uint32_t* out = ppu->scratch.clip_buf;
	
	while ( count-- )
	{
		uint32_t in0 = retro_unaligned32( in     );
		uint32_t in1 = retro_unaligned32( in + 4 );
		in += next_line;
		out [0] = in0;
		out [1] = in1;
		out += 2;
	}
}

static void restore_left( nes_ppu_t* ppu, int count )
{
	ptrdiff_t const next_line = ppu->scanline_row_bytes;
	uint8_t* out = ppu->scanline_pixels;
	uint32_t const* in = ppu->scratch.clip_buf;
	
	while ( count-- )
	{
		uint32_t in0 = in [0];
		uint32_t in1 = in [1];
		in += 2;
		retro_unaligned32( out     ) = in0;
		retro_unaligned32( out + 4 ) = in1;
		out += next_line;
	}
}

/* Shows one of four banks in the first pattern table. The second always has the
last of them. */
static void select_quarter( nes_ppu_t* ppu, int quarter )
{
	enum { bank_size = 0x1000 };
	enum { pages = bank_size / nes_ppu_chr_page_size };
	ptrdiff_t const first = ppu->chr_pages [pages] - 2 * bank_size; /* the last is at $1000 */
	int i;
	for ( i = 0; i < pages; i++ )
		ppu->chr_pages [i] = first + quarter * (ptrdiff_t) bank_size;
}

/* Calls draw with the banks for sprites */
static void draw_first_quarter( nes_ppu_t* ppu, int begin, int end, void (*draw)( nes_ppu_t*, int, int ) )
{
	ptrdiff_t const saved = ppu->chr_pages [0];
	int i;
	select_quarter( ppu, 0 );
	draw( ppu, begin, end );
	for ( i = 0; i < nes_ppu_chr_addr_size / nes_ppu_chr_page_size / 2; i++ )
		ppu->chr_pages [i] = saved;
}

void nes_ppu_swap_sets( nes_ppu_t* ppu )
{
	int i;
	for ( i = 0; i < nes_ppu_chr_addr_size / nes_ppu_chr_page_size; i++ )
	{
		ptrdiff_t const page  = ppu->chr_pages [i];
		ppu->chr_pages    [i] = ppu->chr_pages_ex [i];
		ppu->chr_pages_ex [i] = page;
	}
}

static void draw_background_( nes_ppu_t*, int );

int nes_ppu_split_row( nes_ppu_t const* ppu, int line )
{
	/* it can begin in the attributes, but isn't scrolled into them */
	int y = ppu->split_scroll + line;
	if ( ppu->split_scroll < nes_ppu_image_height )
		y %= nes_ppu_image_height;
	return y >> 3 & 31;
}

/* Draws over the background what the MMC5 has for some columns of the screen. Those
move with the fine horizontal scroll only. Which line of a tile is drawn is up to the
PPU, as the boards that were made have it. */
static void draw_split( nes_ppu_t* ppu, int start, int count )
{
	enum { columns = nes_ppu_image_width / 8 + 1 }; /* the last is partly visible */
	int const column = ppu->split_mode & 0x1F;
	int const right  = ppu->split_mode & 0x40;
	int const first  = right ? column : 0;
	int const last   = right ? columns : column;
	uint8_t* row     = ppu->scanline_pixels - ppu->st.pixel_x;
	int fine_y       = ppu->st.vram_addr >> 12;
	uint8_t const* const tiles = ppu->tile_cache + ppu->split_chr;
	
	for ( ; count--; start++, fine_y++, row += ppu->scanline_row_bytes )
	{
		int const shift = (fine_y & 1) * 2;
		int const line  = fine_y >> 1 & 3;
		int const y     = nes_ppu_split_row( ppu, start );
		uint8_t const* const names   = ppu->split_nametable + y * 32;
		uint8_t const* const attribs = ppu->split_nametable + 0x3C0 + (y >> 2) * 8;
		int i;
		
		for ( i = first; i < last; i++ )
		{
			int const x = i & 31;
			int const attrib = attribs [x >> 2] >> ((y & 2) * 2 + (x & 2)) & 3;
			uint32_t const offset = attrib * 0x04040404 + ppu->palette_offset;
			uint32_t const bits = ((ppu_cache_t const*)
					(tiles + names [x] * nes_ppu_bytes_per_tile)) [line];
			retro_unaligned32( row + i * 8     ) = (bits >> (4 + shift) & 0x03030303) + offset;
			retro_unaligned32( row + i * 8 + 4 ) = (bits >> shift & 0x03030303) + offset;
		}
	}
}

/* With the banks that are for it, of two sets */
static void draw_background_of_set( nes_ppu_t* ppu, int start, int count )
{
	int const mode = ppu->tiles_by_row;
	int const swap = NES_PPU_NEEDS_OTHER_SET( ppu, 0 );
	if ( swap )
		nes_ppu_swap_sets( ppu );
	ppu->tiles_by_row = 0;
	draw_background_( ppu, count );
	ppu->tiles_by_row = mode;
	if ( swap )
		nes_ppu_swap_sets( ppu );
	if ( ppu->split_nametable )
		draw_split( ppu, start, count );
}

/* Background */

/* A row of tiles, or some lines of one, in the ways that few boards have. Apart
from the rest, so that this has all registers. */
typedef struct row
{
	uint8_t const* nametable;
	uint8_t const* nametable2;
	uint8_t const* attr_table;
	uint8_t* pixels;
	int addr;
	int count;
	int count2;
	int height; /* 8 if all of it */
	int fine_y;
	int bg_bank;
} row_t;

static void draw_other_row( nes_ppu_t* ppu, row_t const* row )
{
	uint8_t const* nametable        = row->nametable;
	uint8_t const* const nametable2 = row->nametable2;
	uint8_t const* attr_table       = row->attr_table;
	uint8_t* pixels = row->pixels;
	int addr        = row->addr;
	int count       = row->count;
	int count2      = row->count2;
	int bg_bank     = row->bg_bank;
	int const height = row->height;
	int const fine_y = row->fine_y;
	ptrdiff_t const row_bytes     = ppu->scanline_row_bytes;
	uint32_t const palette_offset = ppu->palette_offset;
	uint32_t const mask           = 0x03030303;
	uint32_t const attrib_factor  = 0x04040404;
	
	#define CLIPPED 1
	if ( ppu->tiles_by_row == nes_ppu_one_plane )
	{
		#define BG_ONE_PLANE
		#include "Nes_Ppu_Bg.h"
		#undef BG_ONE_PLANE
	}
	else
	{
		#define BG_NAMETABLE_CHR
		#include "Nes_Ppu_Bg.h"
		#undef BG_NAMETABLE_CHR
	}
	#undef CLIPPED
}

static void draw_background_( nes_ppu_t* ppu, int remain )
{
	/* Draws 'remain' background scanlines. Does not modify vram_addr. */
	
	int vram_addr = ppu->st.vram_addr & 0x7fff;
	int const left_clip = (ppu->st.w2001 >> 1 & 1) ^ 1;
	uint8_t* row_pixels = ppu->scanline_pixels - ppu->st.pixel_x + left_clip * 8;
	ptrdiff_t const row_bytes = ppu->scanline_row_bytes;
	uint32_t const palette_offset = ppu->palette_offset;
	uint32_t const mask = 0x03030303;
	uint32_t const attrib_factor = 0x04040404;
	int const tiles_by_row = ppu->tiles_by_row;
	int bg_bank = (ppu->st.w2000 << 4) & 0x100;
	
	do
	{
		/* scanlines until next row */
		int height = 8 - (vram_addr >> 12);
		
		/* handle hscroll change before next scanline */
		int const hscroll_changed = (vram_addr ^ ppu->st.vram_temp) & 0x41f;
		int addr = vram_addr;
		
		uint8_t const* nametable;
		uint8_t const* nametable2;
		uint8_t const* attr_table;
		int count, count2;
		uint8_t* pixels;
		
		if ( height > remain )
			height = remain;
		
		if ( hscroll_changed )
		{
			vram_addr ^= hscroll_changed;
			height = 1; /* hscroll will change after first line */
		}
		remain -= height;
		
		/* increment address for next row */
		vram_addr += height << 12;
		if ( vram_addr & 0x8000 )
		{
			int y = (vram_addr + 0x20) & 0x3e0;
			vram_addr &= 0x7fff & ~0x3e0;
			if ( y == 30 * 0x20 )
				y = 0x800; /* toggle vertical nametable */
			vram_addr ^= y;
		}
		
		/* nametable change usually occurs in middle of row */
		nametable = nes_ppu_get_nametable( ppu, addr );
		nametable2 = nes_ppu_get_nametable( ppu, addr ^ 0x400 );
		count2 = addr & 31;
		count = 32 - count2 - left_clip;
		count2++;
		
		attr_table = &nametable [0x3c0 | (addr >> 4 & 0x38)];
		addr += left_clip;
		if ( tiles_by_row == nes_ppu_quarters_select_chr )
			select_quarter( ppu, addr >> 8 & 3 );
		else if ( tiles_by_row )
			bg_bank = addr >> 1 & 0x100; /* one of them ignores it */
		
		/* output pixels */
		pixels = row_pixels;
		row_pixels += height * row_bytes;
		
		if ( height == 8 )
		{
			/* unclipped */
			addr &= 0x03ff;
			#define CLIPPED 0
			if ( ppu->exgrafix_exram )
			{
				#define BG_EXGRAFIX
				#include "Nes_Ppu_Bg.h"
				#undef BG_EXGRAFIX
			}
			else if ( tiles_by_row & (nes_ppu_one_plane | nes_ppu_nametable_selects_chr) )
			{
				row_t row;
				row.nametable  = nametable;
				row.nametable2 = nametable2;
				row.attr_table = attr_table;
				row.addr       = addr;
				row.count      = count;
				row.count2     = count2;
				row.pixels     = pixels;
				row.height     = height;
				row.fine_y     = 0;
				row.bg_bank    = bg_bank;
				draw_other_row( ppu, &row );
			}
			else
			{
				#include "Nes_Ppu_Bg.h"
			}
			#undef CLIPPED
		}
		else
		{
			/* clipped */
			int const fine_y = addr >> 12;
			addr &= 0x03ff;
			height -= fine_y & 1;
			#define CLIPPED 1
			if ( ppu->exgrafix_exram )
			{
				#define BG_EXGRAFIX
				#include "Nes_Ppu_Bg.h"
				#undef BG_EXGRAFIX
			}
			else if ( tiles_by_row & (nes_ppu_one_plane | nes_ppu_nametable_selects_chr) )
			{
				row_t row;
				row.nametable  = nametable;
				row.nametable2 = nametable2;
				row.attr_table = attr_table;
				row.addr       = addr;
				row.count      = count;
				row.count2     = count2;
				row.pixels     = pixels;
				row.height     = height;
				row.fine_y     = fine_y;
				row.bg_bank    = bg_bank;
				draw_other_row( ppu, &row );
			}
			else
			{
				#include "Nes_Ppu_Bg.h"
			}
			#undef CLIPPED
		}
	}
	while ( remain );
}

/* Sprites */

static void draw_sprites_( nes_ppu_t* ppu, int begin, int end )
{
	/* Draws sprites on scanlines begin through end - 1. Handles clipping. */
	
	int const sprite_height = nes_ppu_sprite_height( ppu );
	int end_minus_one = end - 1;
	int begin_minus_one = begin - 1;
	int index = 0;
	do
	{
		uint8_t const* sprite = &ppu->spr_ram [index];
		
		/* find if sprite is visible */
		int top_minus_one = sprite [0];
		int visible = end_minus_one - top_minus_one;
		int neg_vis, neg_skip;
		
		index += 4;
		if ( visible <= 0 )
			continue; /* off bottom */
		
		/* quickly determine whether sprite is unclipped */
		neg_vis = visible - sprite_height;
		neg_skip = top_minus_one - begin_minus_one;
		if ( (neg_skip | neg_vis) >= 0 ) /* neg_skip >= 0 && neg_vis >= 0 */
		{
			enum { skip = 0 };
			visible = sprite_height;
			
			#define CLIPPED 0
			#include "Nes_Ppu_Sprites.h"
		}
		else
		{
			/* clipped */
			int skip;
			if ( neg_vis > 0 )
				visible -= neg_vis;
			
			if ( neg_skip > 0 )
				neg_skip = 0;
			visible += neg_skip;
			
			if ( visible <= 0 )
				continue; /* off top */
			
			skip = -neg_skip;
			
			#define CLIPPED 1
			#include "Nes_Ppu_Sprites.h"
		}
	}
	while ( index < 0x100 );
}

static void check_sprite_hit( nes_ppu_t* ppu, int begin, int end )
{
	/* Checks for sprite 0 hit on scanlines begin through end - 1.
	Updates sprite_hit_found. Background (but not sprites) must have
	already been rendered for the scanlines. */
	
	uint8_t const* const spr_ram = ppu->spr_ram;
	uint32_t const mask = 0x01010101;
	ptrdiff_t next_row;
	uint8_t const* bg;
	ppu_cache_t const* lines;
	int height, start_x, final;
	
	/* clip */
	int top = spr_ram [0] + 1;
	int skip = begin - top;
	int visible;
	if ( ppu->sprite_hit_found )
		return; /* in the other half of the screen */
	if ( skip < 0 )
		skip = 0;
	top += skip;
	visible = end - top;
	if ( visible <= 0 )
		return; /* not visible */
	
	height = nes_ppu_sprite_height( ppu ) - skip;
	if ( visible >= height )
	{
		ppu->sprite_hit_found = -1; /* signal that no more hit checking will take place */
		if ( height <= 0 )
			return; /* lines above these had the last of it */
		visible = height;
	}
	height += skip;
	
	/* pixels */
	next_row = ppu->scanline_row_bytes;
	bg = ppu->scanline_pixels + spr_ram [3] + (top - begin) * next_row;
	{
		uint8_t const* tiles = (spr_ram [2] & 0x40) ? ppu->flipped_tiles : ppu->tile_cache;
		ptrdiff_t tile_offset;
		int tile;
		SPRITE_TILE_INDEX( ppu, spr_ram, tile )
		NES_PPU_MAP_CHR_ADDR( ppu, tile * nes_ppu_bytes_per_tile, tile_offset )
		lines = (ppu_cache_t const*) (tiles + tile_offset);
	}
	
	/* left edge clipping */
	start_x = 0;
	if ( spr_ram [3] < 8 && (ppu->st.w2001 & 0x01e) != 0x1e )
	{
		if ( spr_ram [3] == 0 )
			return; /* won't hit */
		start_x = 8 - spr_ram [3];
	}
	
	/* vertical flip */
	final = skip + visible;
	if ( spr_ram [2] & 0x80 )
	{
		skip = height - 1 - skip;
		final = skip - visible;
	}
	
	/* check each line */
	do
	{
		/* get pixels for line */
		uint32_t line = lines [skip >> 1];
		uint32_t hit0 = retro_unaligned32( bg     );
		uint32_t hit1 = retro_unaligned32( bg + 4 );
		bg += next_row;
		line >>= skip << 1 & 2;
		line |= line >> 1;
		
		/* check for hits */
		hit0 = ((hit0 >> 1) | hit0) & (line >> 4);
		hit1 = ((hit1 >> 1) | hit1) & line;
		if ( (hit0 | hit1) & mask )
		{
			/* write to memory to avoid endian issues */
			uint32_t quads [3];
			int x = start_x;
			quads [0] = hit0;
			quads [1] = hit1;
			
			/* find which pixel hit */
			do
			{
				if ( ((uint8_t*) quads) [x] & 1 )
				{
					x += spr_ram [3];
					if ( x >= 255 )
						break; /* ignore right edge */
					
					if ( spr_ram [2] & 0x80 )
						skip = height - 1 - skip; /* vertical flip */
					ppu->sprite_hit_found = (spr_ram [0] + 1 + skip) * scanline_len + x;
					
					return;
				}
			}
			while ( x++ < 7 );
		}
		if ( skip > final )
			skip -= 2;
		skip++;
	}
	while ( skip != final );
}

/* Calls draw with the pattern tables that are for each half of the screen, or
the banks that are for sprites */
static void draw_halves( nes_ppu_t* ppu, int begin, int end, void (*draw)( nes_ppu_t*, int, int ) )
{
	enum { pages = nes_ppu_chr_addr_size / nes_ppu_chr_page_size };
	enum { middle = 128 };
	uint8_t* const pixels = ppu->scanline_pixels;
	ptrdiff_t saved [pages];
	int half;
	if ( ppu->tiles_by_row == nes_ppu_quarters_select_chr )
	{
		draw_first_quarter( ppu, begin, end, draw );
		return;
	}
	if ( ppu->tiles_by_row >= nes_ppu_two_sets )
	{
		int const swap = NES_PPU_NEEDS_OTHER_SET( ppu, 1 );
		if ( swap )
			nes_ppu_swap_sets( ppu );
		draw( ppu, begin, end );
		if ( swap )
			nes_ppu_swap_sets( ppu );
		return;
	}
	memcpy( saved, ppu->chr_pages, sizeof saved );
	for ( half = 0; half < 2; half++ )
	{
		int const first = (half && begin < middle) ? middle : begin;
		int const last  = (!half && end > middle) ? middle : end;
		int i;
		if ( first >= last )
			continue;
		for ( i = 0; i < pages; i++ )
		{
			int const from = (i & (pages / 2 - 1)) + half * (pages / 2);
			ppu->chr_pages [i] = saved [from] + (from - i) * nes_ppu_chr_page_size;
		}
		ppu->scanline_pixels = pixels + (first - begin) * ppu->scanline_row_bytes;
		draw( ppu, first, last );
	}
	ppu->scanline_pixels = pixels;
	memcpy( ppu->chr_pages, saved, sizeof saved );
}

/* Draw scanlines */

#define SPRITE_HIT_POSSIBLE( ppu, scanline ) \
	(!(ppu)->sprite_hit_found && (ppu)->spr_ram [0] <= (scanline) && ((ppu)->st.w2001 & 0x18) == 0x18)

void nes_ppu_draw_scanlines( nes_ppu_t* ppu, int start, int count,
		uint8_t* pixels, ptrdiff_t pitch, int mode )
{
	enum { obj_mask = 2 };
	enum { bg_mask = 1 };
	int draw_mode = (ppu->st.w2001 >> 3) & 3;
	int clip_mode = (~ppu->st.w2001 >> 1) & draw_mode;
	
	ppu->scanline_pixels = pixels + nes_ppu_image_left;
	ppu->scanline_row_bytes = pitch;
	
	if ( ppu->emu->vt.video.mode )
	{
		nes_vt_draw_scanlines( ppu, start, count, mode );
		return;
	}
	
	if ( !(draw_mode & bg_mask) )
	{
		/* no background */
		clip_mode |= bg_mask; /* avoid unnecessary save/restore */
		if ( mode & bg_mask )
			fill_background( ppu, count );
	}
	
	if ( start == 0 && mode & 1 )
		memset( ppu->sprite_scanlines, max_sprites - ppu->sprite_limit, 240 );
	
	if ( (draw_mode &= mode) )
	{
		/* sprites and/or background are being rendered */
		
		if ( ppu->any_tiles_modified && ppu->chr_is_writable )
		{
			ppu->any_tiles_modified = 0;
			nes_ppu_update_tiles( ppu );
		}
		
		if ( draw_mode & bg_mask )
		{
			if ( ppu->tiles_by_row >= nes_ppu_two_sets )
			{
				draw_background_of_set( ppu, start, count );
			}
			else if ( ppu->tiles_by_row >= nes_ppu_nametable_selects_chr ) /* or quarters do */
			{
				enum { half = nes_ppu_chr_addr_size / nes_ppu_chr_page_size / 2 };
				ptrdiff_t const saved = ppu->chr_pages [0];
				int i;
				if ( ppu->tiles_by_row == nes_ppu_nametable_selects_chr )
					for ( i = 0; i < half; i++ )
						ppu->chr_pages [i] = ppu->chr_pages [half]; /* the first 8K, in order */
				draw_background_( ppu, count );
				for ( i = 0; i < half; i++ )
					ppu->chr_pages [i] = saved;
			}
			else
			{
				draw_background_( ppu, count );
			}
			
			if ( clip_mode == bg_mask )
				clip_left( ppu, count );
			
			if ( SPRITE_HIT_POSSIBLE( ppu, start + count ) )
			{
				if ( ppu->tiles_by_row & nes_ppu_rows_select_chr )
					draw_halves( ppu, start, start + count, check_sprite_hit );
				else
					check_sprite_hit( ppu, start, start + count );
			}
		}
		
		if ( draw_mode & obj_mask )
		{
			/* when clipping just sprites, save left strip then restore after drawing them */
			if ( clip_mode == obj_mask )
				save_left( ppu, count );
			
			if ( ppu->tiles_by_row & nes_ppu_rows_select_chr )
				draw_halves( ppu, start, start + count, draw_sprites_ );
			else
				draw_sprites_( ppu, start, start + count );
			
			if ( clip_mode == obj_mask )
				restore_left( ppu, count );
			
			if ( clip_mode == (obj_mask | bg_mask) )
				clip_left( ppu, count );
		}
	}
	
	ppu->scanline_pixels = NULL;
}

void nes_ppu_draw_background( nes_ppu_t* ppu, int start, int count )
{
	/* always capture palette at least once per frame */
	if ( (start + count >= 240 && !ppu->palette_size) ||
			(ppu->palette_changed && ((ppu->st.w2001 & 0x18) || !ppu->emu->vt.video.mode)) )
	{
		ppu->palette_changed = 0;
		nes_ppu_capture_palette( ppu, start );
	}
	
	if ( ppu->host_pixels )
	{
		if ( ppu->record_lines )
			ppu->record_lines( ppu, start, count, 0 );
		nes_ppu_draw_scanlines( ppu, start, count,
				ppu->host_pixels + ppu->host_row_bytes * start, ppu->host_row_bytes, 1 );
	}
	else if ( SPRITE_HIT_POSSIBLE( ppu, start + count ) )
	{
		/* not rendering, but still handle sprite hit using mini graphics buffer */
		int y = ppu->spr_ram [0] + 1;
		int skip = y - start;
		int visible;
		if ( skip < 0 )
			skip = 0;
		if ( skip > count )
			skip = count;
		visible = count - skip;
		if ( visible > nes_ppu_sprite_height( ppu ) )
			visible = nes_ppu_sprite_height( ppu );
		
		if ( visible > 0 )
		{
			nes_ppu_run_hblank( ppu, skip );
			nes_ppu_draw_scanlines( ppu, start + skip, visible, ppu->scratch.mini_offscreen,
					nes_ppu_buffer_width, 3 );
		}
	}
}
