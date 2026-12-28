/* Timing and behavior of PPU */

/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Ppu.h"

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

/* to do: remove unnecessary run_until() calls */

enum { cache_line_size = 128 }; /* tile cache is kept aligned to this boundary */


/* Timing */

enum { scanline_len = nes_ppu_scanline_len };

enum { indefinite_time = NES_TIME_NEVER };

enum { sprite_max_cpu_offset = 2420 + 3 };

enum { t_to_v_time = 20 * scanline_len + 302 };
enum { even_odd_time = 20 * scanline_len + 339 };

enum { first_scanline_time = 21 * scanline_len + 60 }; /* this can be varied */
enum { first_hblank_time = 21 * scanline_len + 252 };

enum { sprite_max_dot = sprite_max_cpu_offset * ppu_overclock };
enum { earliest_sprite_hit = 21 * scanline_len + 339 };

enum { frame_lines = 262 };
enum { max_frame_length = frame_lines * scanline_len };

/* NES<->PPU time conversion */
#define PPU_TIME( ppu, t ) \
	((ppu)->is_pal ? NES_PAL_DOTS( (t) * 16 + (ppu)->extra_clocks * 8 ) :\
			(t) * ppu_overclock + (ppu)->extra_clocks)
#define NES_TIME( ppu, t ) \
	((ppu)->is_pal ? (NES_PAL_UNITS( t ) - (ppu)->extra_clocks * 8) / 16 :\
			((t) - (ppu)->extra_clocks) / ppu_overclock)

#define SUSPEND_RENDERING( ppu ) {\
	(ppu)->next_bg_time      = indefinite_time;\
	(ppu)->next_sprites_time = indefinite_time;\
	(ppu)->extra_clocks = 0; }

#define ALL_TILES_MODIFIED( ppu ) {\
	(ppu)->any_tiles_modified = 1;\
	memset( (ppu)->modified_tiles, ~0, sizeof (ppu)->modified_tiles ); }

/* Setup */

void nes_ppu_init( nes_ppu_t* ppu, struct nes_core* emu )
{
	memset( ppu, 0, sizeof *ppu );
	ppu->emu = emu;
	ppu->sprite_limit = 8;
	ppu->vram_fill = 0xff;
	nes_ppu_set_region( ppu, nes_region_ntsc );
	SUSPEND_RENDERING( ppu )
}

void nes_ppu_set_region( nes_ppu_t* ppu, int region )
{
	int const lines = frame_lines + (region == nes_region_ntsc ? 0 : nes_pal_extra_lines);
	ppu->region      = region;
	ppu->is_pal      = (region == nes_region_pal);
	ppu->extra_lines = lines - frame_lines;
	ppu->vbl_end_time          = ppu->is_pal ? 70 * scanline_len * 5 / 16 - 1 : 20 * scanline_len / ppu_overclock - 1;
	ppu->earliest_vbl_end_time = (ppu->is_pal ? lines * scanline_len * 5 / 16 : lines * scanline_len / ppu_overclock) - 10;
	ppu->earliest_sprite_max   = NES_PPU_DOTS_TIME( ppu, sprite_max_dot );
}

void nes_ppu_close_chr( nes_ppu_t* ppu )
{
	free( ppu->tile_cache_mem );
	ppu->tile_cache_mem = NULL;
	ppu->tile_cache = NULL;
	ppu->flipped_tiles = NULL;
}

nes_err_t nes_ppu_open_chr( nes_ppu_t* ppu, uint8_t const* rom, int32_t rom_size, int32_t ram_size )
{
	nes_ppu_close_chr( ppu );
	
	ppu->chr_size = rom_size + ram_size;
	ppu->chr_ram_start = rom_size;
	ppu->chr_write_start = rom_size;
	ppu->chr_is_writable = ram_size != 0;
	
	if ( !rom_size && ram_size == sizeof ppu->chr_ram )
	{
		/* the usual CHR RAM, with its cache alongside */
		ppu->chr_data = ppu->chr_ram;
		ppu->tile_cache = (uint8_t*) ppu->chr_ram_cache;
	}
	else
	{
		/* allocate aligned memory for cache, and any RAM with the ROM before it */
		size_t const data_size = ram_size ? (size_t) ppu->chr_size : 0;
		ppu->tile_cache_mem = (uint8_t*) malloc( (size_t) ppu->chr_size * 2 + data_size + cache_line_size );
		if ( !ppu->tile_cache_mem )
			return "Out of memory";
		ppu->tile_cache = ppu->tile_cache_mem + cache_line_size -
				(size_t) ppu->tile_cache_mem % cache_line_size;
		if ( ram_size )
		{
			ppu->chr_data = ppu->tile_cache + (size_t) ppu->chr_size * 2;
			memcpy( ppu->chr_data, rom, (size_t) rom_size );
			memset( ppu->chr_data + rom_size, ppu->vram_fill, (size_t) ram_size );
		}
		else
		{
			ppu->chr_data = (uint8_t*) rom; /* never written */
		}
	}
	ppu->flipped_tiles = ppu->tile_cache + ppu->chr_size;
	
	/* rebuild cache */
	ALL_TILES_MODIFIED( ppu )
	nes_ppu_rebuild_chr( ppu, 0, rom_size );
	
	return 0;
}

void nes_ppu_set_chr_bank( nes_ppu_t* ppu, int addr, int size, int32_t data )
{
	int count = (unsigned) size / nes_ppu_chr_page_size;
	int page = (unsigned) addr / nes_ppu_chr_page_size;
	
	if ( data < 0 || data + size > ppu->chr_size )
	{
		data %= ppu->chr_size;
		if ( data < 0 )
			data += ppu->chr_size;
	}
	
	while ( count-- )
	{
		ppu->chr_pages [page] = data - page * nes_ppu_chr_page_size;
		page++;
		data += nes_ppu_chr_page_size;
	}
}

void nes_ppu_set_nt_chr( nes_ppu_t* ppu, int page, int32_t offset )
{
	offset %= ppu->chr_size;
	if ( page < 4 )
		ppu->nt_banks [page] = ppu->chr_data + offset;
	ppu->nt_reads [page] = ppu->chr_data + offset;
	ppu->nt_writes [page] = (offset >= ppu->chr_ram_start) ? ppu->chr_data + offset : ppu->nt_unused;
}

void nes_ppu_chr_ram_changed( nes_ppu_t* ppu, int32_t offset, int32_t size )
{
	enum { group = nes_ppu_bytes_per_tile * 8 };
	if ( offset < ppu->chr_ram_start || size > ppu->chr_size - offset )
		return; /* it's ROM */
	ppu->any_tiles_modified = 1;
	memset( (uint8_t*) ppu->modified_tiles + (offset - ppu->chr_ram_start) / group, ~0, (size_t) size / group );
}

void nes_ppu_set_chr_bank_ex( nes_ppu_t* ppu, int addr, int size, int32_t data )
{
	int count = (unsigned) size / nes_ppu_chr_page_size;
	int page  = (unsigned) addr / nes_ppu_chr_page_size;
	
	ppu->mmc24_enabled = 1;
	
	if ( data < 0 || data + size > ppu->chr_size )
	{
		data %= ppu->chr_size;
		if ( data < 0 )
			data += ppu->chr_size;
	}
	
	while ( count-- )
	{
		ppu->chr_pages_ex [page] = data - page * nes_ppu_chr_page_size;
		page++;
		data += nes_ppu_chr_page_size;
	}
}

ptrdiff_t nes_ppu_map_chr_addr_mmc24( nes_ppu_t* ppu, unsigned a )
{
	int page = a >> 12 & 1;
	int newval0 = (a & 0xff0) != 0xfd0;
	int newval1 = (a & 0xff0) == 0xfe0;
	
	ptrdiff_t ret;
	if ( ppu->mmc24_latched [page] )
		ret = ppu->chr_pages_ex [a / nes_ppu_chr_page_size] + a;
	else
		ret = ppu->chr_pages [a / nes_ppu_chr_page_size] + a;
	
	ppu->mmc24_latched [page] &= newval0;
	ppu->mmc24_latched [page] |= newval1;
	
	return ret;
}

static uint8_t const initial_palette [0x20] =
{
	0x0f,0x01,0x00,0x01,0x00,0x02,0x02,0x0D,0x08,0x10,0x08,0x24,0x00,0x00,0x04,0x2C,
	0x00,0x01,0x34,0x03,0x00,0x04,0x00,0x14,0x00,0x3A,0x00,0x02,0x00,0x20,0x2C,0x08
};

void nes_ppu_reset( nes_ppu_t* ppu, int full_reset )
{
	ppu->st.w2000 = 0;
	ppu->st.w2001 = 0;
	ppu->st.r2002 = 0x80;
	ppu->st.r2007 = 0;
	ppu->st.open_bus = 0;
	ppu->st.decay_low = 0;
	ppu->st.decay_high = 0;
	ppu->st.second_write = 0;
	ppu->st.vram_temp = 0;
	ppu->st.pixel_x = 0;
	
	if ( full_reset )
	{
		ppu->st.vram_addr = 0;
		ppu->st.w2003 = 0;
		if ( ppu->chr_is_writable )
			memset( ppu->chr_data + ppu->chr_ram_start, ppu->vram_fill, (size_t) (ppu->chr_size - ppu->chr_ram_start) );
		memset( ppu->nt_ram, ppu->vram_fill, sizeof ppu->nt_ram );
		memcpy( ppu->st.palette, initial_palette, sizeof ppu->st.palette );
	}
	
	nes_ppu_set_nt_banks( ppu, 0, 0, 0, 0 )
	nes_ppu_set_chr_bank( ppu, 0, nes_ppu_chr_addr_size, 0 );
	memset( ppu->spr_ram, 0xff, sizeof ppu->spr_ram );
	ALL_TILES_MODIFIED( ppu )
	if ( ppu->max_palette_size > 0 )
		memset( ppu->host_palette, 0, ppu->max_palette_size * sizeof *ppu->host_palette );
}

/* A frame has room for four palettes, as many as nearly every game changes it to. For
more, those of the lines that are done are replaced with just the colors that these
have. There are 64 of them, unless some have an emphasis. */
static void make_palette_room( nes_ppu_t* ppu, int line )
{
	uint8_t* const pixels = ppu->host_pixels + ppu->host_row_bytes * ppu->packed_lines + nes_ppu_image_left;
	int const lines = line - ppu->packed_lines;
	int count = ppu->packed_colors;
	short colors [256];
	uint8_t used [256];
	uint8_t map [256];
	int x, y, i;
	
	if ( !ppu->host_pixels )
	{
		ppu->palette_size = 0;
		return;
	}
	
	/* sprites are drawn after the background, which has to be as it was */
	if ( ppu->next_sprites_scanline < line )
	{
		int const start = ppu->next_sprites_scanline;
		ppu->next_sprites_scanline = line;
		if ( ppu->record_lines )
			ppu->record_lines( ppu, start, line - start, 1 );
		nes_ppu_draw_sprites( ppu, start, line - start );
	}
	
	memset( used, 0, sizeof used );
	for ( y = 0; y < lines; y++ )
		for ( x = 0; x < nes_ppu_image_width; x++ )
			used [pixels [y * ppu->host_row_bytes + x]] = 1;
	
	memset( map, 0, sizeof map );
	memcpy( colors, ppu->host_palette, count * sizeof *colors );
	for ( i = 0; i < ppu->palette_size; i++ )
	{
		int n = 0;
		if ( !used [ppu->palette_begin + i] )
			continue;
		while ( n < count && colors [n] != ppu->host_palette [i] )
			n++;
		if ( n == count )
			colors [count++] = ppu->host_palette [i];
		map [ppu->palette_begin + i] = (uint8_t) (ppu->palette_begin + n);
	}
	
	i = (count + nes_ppu_palette_increment - 1) & ~(nes_ppu_palette_increment - 1);
	if ( i + nes_ppu_palette_increment > ppu->max_palette_size )
		return; /* the last palette is kept */
	
	for ( y = 0; y < lines; y++ )
		for ( x = 0; x < nes_ppu_image_width; x++ )
			pixels [y * ppu->host_row_bytes + x] = map [pixels [y * ppu->host_row_bytes + x]];
	memcpy( ppu->host_palette, colors, count * sizeof *colors );
	ppu->palette_size  = i;
	ppu->packed_colors = count;
	ppu->packed_lines  = line;
}

void nes_ppu_capture_palette( nes_ppu_t* ppu, int line )
{
	if ( ppu->emu->vt.video.mode )
	{
		nes_vt_capture_palette( ppu );
		return;
	}
	
	if ( ppu->palette_size + nes_ppu_palette_increment > ppu->max_palette_size )
		make_palette_room( ppu, line );
	
	if ( ppu->palette_size + nes_ppu_palette_increment <= ppu->max_palette_size )
	{
		short* out = ppu->host_palette + ppu->palette_size;
		int emph = ppu->st.w2001 << 1 & 0x1C0;
		int mono = (ppu->st.w2001 & 1 ? 0x30 : 0x3F);
		int i, bg;
		
		ppu->palette_offset = (uint32_t) (ppu->palette_begin + ppu->palette_size) * 0x01010101;
		ppu->palette_size += nes_ppu_palette_increment;
		
		for ( i = 0; i < 32; i++ )
			out [i] = (short) ((ppu->st.palette [i] & mono) | emph);
		
		bg = out [0];
		for ( i = 4; i < 32; i += 4 )
			out [i] = (short) bg;
		
		memcpy( out + 32, out, 32 * sizeof *out );
	}
}

void nes_ppu_run_hblank( nes_ppu_t* ppu, int count )
{
	int32_t addr = (ppu->st.vram_addr & 0x7be0) + (ppu->st.vram_temp & 0x41f) + (count * 0x1000);
	if ( ppu->st.w2001 & 0x18 )
	{
		while ( addr >= 0x8000 )
		{
			int y = (addr + 0x20) & 0x3e0;
			addr = (addr - 0x8000) & ~0x3e0;
			if ( y == 30 * 0x20 )
				y = 0x800;
			addr ^= y;
		}
		ppu->st.vram_addr = (uint16_t) addr;
	}
}

/* Tile cache */

#define REORDER( n ) ((((n) | (n) << 7) << 14) | ((n) | (n) << 7))

static INLINE void decode_tile( uint8_t const* in, uint8_t* out, uint8_t* flipped_out )
{
	uint32_t const bit_mask = 0x11111111;
	int n;
	
	for ( n = 4; n--; )
	{
		/* Reorder two lines of two-bit pixels. No bits are wasted, so
		reordered version is also four bytes.
		
		12345678 to A0E4B1F5C2G6D3H7
		ABCDEFGH */
		uint32_t const in0 = in [0];
		uint32_t const in8 = in [8];
		uint32_t const in1 = in [1];
		uint32_t const in9 = in [9];
		uint32_t c =
				((REORDER( in0 ) & bit_mask) << 0) |
				((REORDER( in8 ) & bit_mask) << 1) |
				((REORDER( in1 ) & bit_mask) << 2) |
				((REORDER( in9 ) & bit_mask) << 3);
		in += 2;
		
		retro_set_unaligned_32be( out, c );
		out += 4;
		
		/* make horizontally-flipped version */
		c =     ((c >> 28) & 0x000f) |
				((c >> 20) & 0x00f0) |
				((c >> 12) & 0x0f00) |
				((c >>  4) & 0xf000) |
				((c & 0xf000) <<  4) |
				((c & 0x0f00) << 12) |
				((c & 0x00f0) << 20) |
				((c & 0x000f) << 28);
		retro_set_unaligned_32be( flipped_out, c );
		flipped_out += 4;
	}
}

static void update_tile( nes_ppu_t* ppu, int index )
{
	decode_tile( ppu->chr_data + index * nes_ppu_bytes_per_tile,
			ppu->tile_cache + index * nes_ppu_bytes_per_tile,
			ppu->flipped_tiles + index * nes_ppu_bytes_per_tile );
}

void nes_ppu_decode_tile( uint8_t const* in, uint8_t* out, uint8_t* flipped_out )
{
	decode_tile( in, out, flipped_out );
}

void nes_ppu_rebuild_chr( nes_ppu_t* ppu, uint32_t begin, uint32_t end )
{
	unsigned end_index = (end + nes_ppu_bytes_per_tile - 1) / nes_ppu_bytes_per_tile;
	unsigned index;
	for ( index = begin / nes_ppu_bytes_per_tile; index < end_index; index++ )
		update_tile( ppu, index );
}

void nes_ppu_update_tiles( nes_ppu_t* ppu )
{
	uint8_t* const modified_tiles = (uint8_t*) ppu->modified_tiles;
	int const first_tile = ppu->chr_ram_start / nes_ppu_bytes_per_tile;
	int const end = (ppu->chr_size - ppu->chr_ram_start) / (nes_ppu_bytes_per_tile * 8);
	int chunk = 0;
	do
	{
		if ( !ppu->modified_tiles [chunk >> 2] )
		{
			chunk += 4;
		}
		else
		{
			do
			{
				int modified = modified_tiles [chunk];
				if ( modified )
				{
					int index = first_tile + chunk * 8;
					modified_tiles [chunk] = 0;
					do
					{
						if ( modified & 1 )
							update_tile( ppu, index );
						index++;
					}
					while ( (modified >>= 1) != 0 );
				}
			}
			while ( ++chunk & 3 );
		}
	}
	while ( chunk < end );
}

/* Sprite max */

static uint32_t calc_sprite_max_scanlines( uint8_t const* sprites, uint8_t* scanlines,
		int begin, int height )
{
	uint32_t any_hits = 0;
	uint32_t const offset = 0x01010101;
	unsigned limit = 239 + height - begin;
	int n;
	
	for ( n = 64; n; --n )
	{
		int top = *sprites;
		uint8_t* p = scanlines + top;
		sprites += 4;
		if ( (unsigned) (239 - top) < limit )
		{
			uint32_t p0 = retro_unaligned32( p     ) + offset;
			uint32_t p4 = retro_unaligned32( p + 4 ) + offset;
			retro_unaligned32( p     ) = p0;
			any_hits |= p0;
			retro_unaligned32( p + 4 ) = p4;
			any_hits |= p4;
			if ( height > 8 )
			{
				p0 = retro_unaligned32( p +  8 ) + offset;
				p4 = retro_unaligned32( p + 12 ) + offset;
				retro_unaligned32( p +  8 ) = p0;
				any_hits |= p0;
				retro_unaligned32( p + 12 ) = p4;
				any_hits |= p4;
			}
		}
	}
	
	return any_hits;
}

static int32_t recalc_sprite_max( nes_ppu_t* ppu, int scanline )
{
	enum { max_scanline_count = nes_ppu_image_height };
	
	uint8_t sprite_max_scanlines [256 + 16];
	uint32_t any_hits;
	
	/* recalculate sprites per scanline. Sprites that start above 'scanline'
	or reach past the last line are counted into the entries around the ones
	searched, so every entry starts out defined. */
	memset( sprite_max_scanlines, 0x78, sizeof sprite_max_scanlines );
	any_hits = calc_sprite_max_scanlines( ppu->spr_ram, sprite_max_scanlines, scanline,
			(ppu->st.w2000 & 0x20) ? 16 : 8 );
	
	/* cause search to terminate past max_scanline_count if none have 8 or more sprites */
	retro_unaligned32( &sprite_max_scanlines [max_scanline_count] ) = 0;
	sprite_max_scanlines [max_scanline_count + 3] = 0x80;
	
	/* avoid scan if no possible hits */
	if ( !(any_hits & 0x80808080) )
		return 0;
	
	/* find soonest scanline with 8 or more sprites */
	for ( ;; )
	{
		uint32_t const mask = 0x80808080;
		
		/* check four at a time */
		uint8_t* pos = &sprite_max_scanlines [scanline];
		uint32_t n = retro_unaligned32( pos );
		int height, remain, i;
		for ( ;; )
		{
			uint32_t x = n & mask;
			pos += 4;
			n = retro_unaligned32( pos );
			if ( x )
				break;
		}
		
		height = nes_ppu_sprite_height( ppu );
		remain = 8;
		i = 0;
		
		/* find which of the four */
		pos -= 3 + (pos [-4] >> 7 & 1);
		pos += 1 - (*pos >> 7 & 1);
		pos += 1 - (*pos >> 7 & 1);
		
		scanline = (int) (pos - sprite_max_scanlines);
		if ( scanline >= max_scanline_count )
			break;
		
		/* find time that max sprites flag is set (or that it won't be set) */
		do
		{
			int relative = scanline - ppu->spr_ram [i];
			i += 4;
			if ( (unsigned) relative < (unsigned) height && !--remain )
			{
				/* now use screwey search for 9th sprite */
				int offset = 0;
				while ( i < 0x100 )
				{
					relative = scanline - ppu->spr_ram [i + offset];
					i += 4;
					offset = (offset + 1) & 3;
					if ( (unsigned) relative < (unsigned) height )
						return scanline * scanline_len + (unsigned) i / 2;
				}
				break;
			}
		}
		while ( i < 0x100 );
		scanline++;
	}
	
	return 0;
}

/* Scanline rendering */

void nes_ppu_render_bg_until_( nes_ppu_t* ppu, nes_time_t cpu_time )
{
	enum { frame_duration = scanline_len * 261 };
	ppu_time_t time = PPU_TIME( ppu, cpu_time );
	ppu_time_t next_ppu_time;
	
	if ( time > frame_duration )
		time = frame_duration;
	
	/* one-time events */
	if ( ppu->frame_phase <= 1 )
	{
		if ( ppu->frame_phase < 1 )
		{
			/* vtemp->vaddr */
			ppu->frame_phase = 1;
			if ( ppu->st.w2001 & 0x18 )
				ppu->st.vram_addr = ppu->st.vram_temp;
		}
		
		/* variable-length scanline */
		if ( time <= even_odd_time )
		{
			ppu->next_bg_time = NES_TIME( ppu, even_odd_time );
			return;
		}
		ppu->frame_phase = 2;
		if ( (!(ppu->st.w2001 & 0x18) || ppu->emu->nes.frame_count & 1) && ppu->region == nes_region_ntsc )
		{
			if ( --ppu->frame_length_extra < 0 )
			{
				ppu->frame_length_extra = 2;
				ppu->frame_length++;
			}
			ppu->burst_phase--;
		}
		ppu->burst_phase = (ppu->burst_phase + 2) % 3;
	}
	
	/* scanlines */
	if ( ppu->scanline_time < time )
	{
		int count = (time - ppu->scanline_time + scanline_len) / scanline_len;
		int saved_vaddr, start;
		
		/* hblank before next scanline */
		if ( ppu->hblank_time < ppu->scanline_time )
		{
			ppu->hblank_time += scanline_len;
			nes_ppu_run_hblank( ppu, 1 );
		}
		
		ppu->scanline_time += count * scanline_len;
		
		ppu->hblank_time += scanline_len * (count - 1);
		saved_vaddr = ppu->st.vram_addr;
		
		start = ppu->scanline_count;
		ppu->scanline_count += count;
		nes_ppu_draw_background( ppu, start, count );
		
		ppu->st.vram_addr = (uint16_t) saved_vaddr; /* to do: this is cheap */
		nes_ppu_run_hblank( ppu, count - 1 );
	}
	
	/* hblank after current scanline */
	next_ppu_time = ppu->hblank_time;
	if ( ppu->hblank_time < time )
	{
		ppu->hblank_time += scanline_len;
		nes_ppu_run_hblank( ppu, 1 );
		next_ppu_time = ppu->scanline_time; /* scanline will run next */
	}
	
	/* either hblank or scanline comes next */
	ppu->next_bg_time = NES_TIME( ppu, next_ppu_time );
}

void nes_ppu_render_until_( nes_ppu_t* ppu, nes_time_t time )
{
	/* render bg scanlines then render sprite scanlines up to wherever bg was rendered to */
	
	nes_ppu_render_bg_until( ppu, time )
	ppu->next_sprites_time = NES_TIME( ppu, ppu->scanline_time );
	if ( ppu->host_pixels )
	{
		int start = ppu->next_sprites_scanline;
		int count = ppu->scanline_count - start;
		if ( count > 0 )
		{
			ppu->next_sprites_scanline += count;
			if ( ppu->record_lines )
				ppu->record_lines( ppu, start, count, 1 );
			nes_ppu_draw_sprites( ppu, start, count );
		}
	}
}

/* Frame events */

/* clear VBL, sprite hit, and max sprites flags first time after 20 scanlines */
#define END_VBLANK( ppu ) {\
	(ppu)->st.r2002 &= (ppu)->end_vbl_mask;\
	(ppu)->end_vbl_mask = ~0; }

static void run_end_frame( nes_ppu_t* ppu, nes_time_t time )
{
	if ( !ppu->frame_ended )
	{
		nes_time_t len;
		
		/* update frame_length */
		nes_ppu_render_bg_until( ppu, time )
		
		/* set VBL when end of frame is reached */
		len = ppu->frame_length;
		if ( time >= len )
		{
			ppu->st.r2002 |= 0x80;
			ppu->frame_ended = 1;
			if ( ppu->st.w2000 & 0x80 )
				ppu->nmi_time = len + 2 - (ppu->frame_length_extra >> 1);
		}
	}
}

/* Sprite max */

#define INVALIDATE_SPRITE_MAX_( ppu ) {\
	(ppu)->next_sprite_max_run = (ppu)->earliest_sprite_max;\
	(ppu)->sprite_max_set_time = 0; }

static void run_sprite_max_( nes_ppu_t* ppu, nes_time_t cpu_time )
{
	/* 577.0 / 0x10000 ~= 1.0 / 113.581, close enough to accurately calculate which scanline it is */
	int start_scanline = ppu->next_sprite_max_scanline;
	
	END_VBLANK( ppu ) /* might get run outside $2002 handler */
	
	ppu->next_sprite_max_scanline = ppu->is_pal ?
			(unsigned) NES_MAX( PPU_TIME( ppu, cpu_time ) - sprite_max_dot, 0 ) / scanline_len :
			(unsigned) ((cpu_time - sprite_max_cpu_offset) * 577) / 0x10000u;
	
	if ( !ppu->sprite_max_set_time )
	{
		int32_t t;
		if ( !(ppu->st.w2001 & 0x18) )
			return;
		
		t = recalc_sprite_max( ppu, start_scanline );
		ppu->sprite_max_set_time = indefinite_time;
		if ( t > 0 )
			ppu->sprite_max_set_time = NES_PPU_DOTS_TIME( ppu, t + sprite_max_dot );
		ppu->next_sprite_max_run = ppu->sprite_max_set_time;
	}
	
	if ( cpu_time > ppu->sprite_max_set_time )
	{
		ppu->st.r2002 |= 0x20;
		ppu->next_sprite_max_run = indefinite_time;
	}
}

#define RUN_SPRITE_MAX( ppu, t ) \
	{ if ( (t) > (ppu)->next_sprite_max_run ) run_sprite_max_( ppu, t ); }

#define INVALIDATE_SPRITE_MAX( ppu, t ) {\
	if ( !((ppu)->st.r2002 & 0x20) ) {\
		RUN_SPRITE_MAX( ppu, t )\
		INVALIDATE_SPRITE_MAX_( ppu ) } }

/* Sprite 0 hit */

#define SPRITE_TILE_INDEX( ppu, sprite, tile ) {\
	tile = (sprite) [1] + ((ppu)->st.w2000 << 5 & 0x100);\
	if ( (ppu)->st.w2000 & 0x20 )\
		tile = (tile & 1) * 0x100 + (tile & 0xfe); }

static int first_opaque_sprite_line( nes_ppu_t* ppu )
{
	/* advance earliest time if sprite has blank lines at beginning */
	uint8_t const* p;
	ptrdiff_t offset;
	int twice = ppu->st.w2000 >> 5 & 1; /* loop twice if double height is set */
	int line = 0;
	int tile;
	
	if ( ppu->emu->vt.video.mode )
		return 0; /* not worth finding out */
	
	SPRITE_TILE_INDEX( ppu, ppu->spr_ram, tile )
	NES_PPU_MAP_CHR_ADDR( ppu, tile * 16, offset )
	p = ppu->chr_data + offset;
	do
	{
		int n;
		for ( n = 8; n--; p++ )
		{
			if ( p [0] | p [8] )
				return line;
			line++;
		}
		
		p += 8;
	}
	while ( !--twice );
	return line;
}

static void update_sprite_hit( nes_ppu_t* ppu, nes_time_t cpu_time )
{
	ppu_time_t earliest = earliest_sprite_hit + ppu->spr_ram [0] * scanline_len + ppu->spr_ram [3];
	ppu_time_t time = PPU_TIME( ppu, cpu_time );
	int count_needed;
	
	earliest += first_opaque_sprite_line( ppu ) * scanline_len;
	
	ppu->next_sprite_hit_check = indefinite_time;
	
	if ( time < earliest )
	{
		ppu->next_sprite_hit_check = NES_TIME( ppu, earliest );
		return;
	}
	
	/* within possible range; render scanline and compare pixels */
	count_needed = 2 + (time - earliest_sprite_hit - ppu->spr_ram [3]) / scanline_len;
	if ( count_needed > 240 )
		count_needed = 240;
	while ( ppu->scanline_count < count_needed )
	{
		nes_time_t t = NES_MAX( cpu_time, ppu->next_bg_time + 1 );
		nes_ppu_render_bg_until( ppu, t )
	}
	
	if ( ppu->sprite_hit_found < 0 )
		return; /* sprite won't hit */
	
	if ( !ppu->sprite_hit_found )
	{
		/* check again next scanline */
		ppu->next_sprite_hit_check = NES_TIME( ppu, earliest_sprite_hit + ppu->spr_ram [3] +
				(ppu->scanline_count - 1) * scanline_len );
	}
	else
	{
		/* hit found */
		ppu_time_t hit_time = earliest_sprite_hit + ppu->sprite_hit_found - scanline_len;
		
		if ( time < hit_time )
		{
			ppu->next_sprite_hit_check = NES_TIME( ppu, hit_time );
			return;
		}
		
		ppu->st.r2002 |= 0x40;
	}
}

/* $2002 */

#define QUERY_UNTIL( ppu, time ) {\
	END_VBLANK( ppu )\
	/* sprite hit */\
	if ( (time) > (ppu)->next_sprite_hit_check )\
		update_sprite_hit( ppu, time );\
	/* sprite max */\
	RUN_SPRITE_MAX( ppu, time ) }

#define POKE_OPEN_BUS( ppu, time, data, mask ) {\
	(ppu)->st.open_bus = (uint8_t) (((ppu)->st.open_bus & ~(mask)) | ((data) & (mask)));\
	if ( (mask) & 0x1F ) (ppu)->st.decay_low = (uint16_t) ((time) + scanline_len * 100 / ppu_overclock);\
	if ( (mask) & 0xE0 ) (ppu)->st.decay_high = (uint16_t) ((time) + scanline_len * 100 / ppu_overclock); }

#define EARLIEST_OPEN_BUS_DECAY( ppu ) \
	(((ppu)->st.decay_low < (ppu)->st.decay_high) ? (ppu)->st.decay_low : (ppu)->st.decay_high)

int nes_ppu_read_2002( nes_ppu_t* ppu, nes_time_t time )
{
	nes_time_t next = ppu->next_status_event;
	int result;
	
	ppu->next_status_event = ppu->vbl_end_time;
	if ( time > next && time > ppu->vbl_end_time + !ppu->extra_clocks )
	{
		QUERY_UNTIL( ppu, time )
		
		ppu->next_status_event = ppu->next_sprite_hit_check;
		if ( ppu->next_status_event > ppu->next_sprite_max_run )
			ppu->next_status_event = ppu->next_sprite_max_run;
		
		if ( time > EARLIEST_OPEN_BUS_DECAY( ppu ) )
		{
			ppu->next_status_event = EARLIEST_OPEN_BUS_DECAY( ppu );
			nes_ppu_update_open_bus( ppu, time )
		}
		
		if ( time > ppu->earliest_vbl_end_time )
		{
			if ( ppu->next_status_event > ppu->earliest_vbl_end_time )
				ppu->next_status_event = ppu->earliest_vbl_end_time;
			run_end_frame( ppu, time );
			
			/* special vbl behavior when read is just before or at clock when it's set */
			if ( ppu->extra_clocks != 1 )
			{
				if ( time == ppu->frame_length ) /* Suppressed NMI */
					ppu->nmi_time = indefinite_time;
			}
			else if ( time == ppu->frame_length - 1 ) /* Suppressed NMI */
			{
				ppu->st.r2002 &= ~0x80;
				ppu->frame_ended = 1;
				ppu->nmi_time = indefinite_time;
			}
		}
	}
	nes_core_set_ppu_2002_time( ppu->emu, ppu->next_status_event );
	
	result = ppu->st.r2002;
	ppu->st.second_write = 0;
	ppu->st.r2002 = result & ~0x80;
	POKE_OPEN_BUS( ppu, time, result, 0xE0 )
	nes_ppu_update_open_bus( ppu, time )
	if ( ppu->signature_mask )
	{
		/* the CPU has to come here every time */
		nes_core_set_ppu_2002_time( ppu->emu, 0 );
		return (result & ~ppu->signature_mask) | ppu->signature;
	}
	return ( result & 0xE0 ) | ( ppu->st.open_bus & 0x1F );
}

void nes_ppu_dma_sprites( nes_ppu_t* ppu, nes_time_t time, void const* in )
{
	nes_ppu_render_until( ppu, time )
	
	INVALIDATE_SPRITE_MAX( ppu, time )
	
	memcpy( ppu->spr_ram + ppu->st.w2003, in, 0x100 - ppu->st.w2003 );
	memcpy( ppu->spr_ram, (char const*) in + 0x100 - ppu->st.w2003, ppu->st.w2003 );
}

void nes_ppu_write_high_palette( nes_ppu_t* ppu, int addr, int data )
{
	uint8_t* entry = &ppu->st.palette [NES_PPU_MAP_PALETTE( addr )];
	if ( ppu->emu->vt.video.colors )
		entry = &ppu->emu->mapper.u.vt.palette [addr - 0x3f20];
	if ( *entry != data )
	{
		*entry = (uint8_t) data;
		ppu->palette_changed = 0x18;
	}
}

/* Read */

static int read_2007( nes_ppu_t* ppu, int addr )
{
	int result = ppu->st.r2007;
	if ( addr < 0x2000 )
	{
		ptrdiff_t offset;
		NES_PPU_MAP_CHR_ADDR( ppu, addr, offset )
		if ( ppu->emu->vt.video.mode )
			offset = nes_vt_chr_offset( ppu, addr );
		ppu->st.r2007 = ppu->chr_data [offset];
	}
	else
	{
		ppu->st.r2007 = ppu->nt_reads [addr >> 10 & 7] [addr & 0x3ff];
		if ( addr >= 0x3f20 && ppu->emu->vt.video.colors )
			return ppu->emu->mapper.u.vt.palette [addr - 0x3f20] | ( ppu->st.open_bus & 0xC0 );
		if ( addr >= 0x3f00 )
			return ppu->st.palette [NES_PPU_MAP_PALETTE( addr )] | ( ppu->st.open_bus & 0xC0 );
	}
	return result;
}

/* What $2004 reads while a line is drawn: where the PPU is looking for the sprites of
the next one, which it copies out of OAM eight at a time and then fetches the tiles of.
Starts over for each read, as next to nothing reads it then. */
static int sprites_bus( uint8_t const* oam, int line, int height, int dot )
{
	uint8_t copy [32 + 4];
	int addr  = 0;
	int count = 0; /* of bytes copied */
	int done  = 0;
	int value = 0xFF;
	int i;
	
	if ( dot <= 64 )
		return dot ? 0xFF : oam [0]; /* the copies are cleared */
	
	memset( copy, 0xFF, sizeof copy );
	for ( i = 65; i <= NES_MIN( dot, 256 ); i += 2 )
	{
		int const byte = addr & 3;
		value = oam [addr];
		if ( byte == 2 )
			value &= 0xE3;
		if ( done )
		{
			addr = (addr + 4) & 0xFC;
			continue;
		}
		if ( count < 32 )
			copy [count] = (uint8_t) value;
		
		if ( (count < 32 && byte) || (unsigned) (line - value) < (unsigned) height )
		{
			count += (count < 32);
			addr++;
		}
		else
		{
			/* once there are eight, it goes to the next byte as well by mistake */
			addr += (count < 32) ? 4 : (byte == 3) ? 1 : 5;
		}
		done = addr >> 8;
		addr &= 0xFF;
	}
	
	if ( dot > 320 )
		return copy [0];
	if ( dot > 256 )
		return copy [((dot - 257) >> 3) * 4 + NES_MIN( (dot - 257) & 7, 3 )];
	return value;
}

int nes_ppu_read( nes_ppu_t* ppu, unsigned addr, nes_time_t time )
{
	switch ( addr & 7 )
	{
		/* status */
		case 2: /* handled inline */
			return nes_ppu_read_2002( ppu, time );
		
		/* sprite ram */
		case 4: {
			int const dot = NES_PPU_DOTS( ppu, time ) + 1 - 21 * scanline_len;
			int result = ppu->spr_ram [ppu->st.w2003];
			if ( dot >= 0 && dot < 240 * scanline_len && (ppu->st.w2001 & 0x18) )
				return sprites_bus( ppu->spr_ram, dot / scanline_len, nes_ppu_sprite_height( ppu ), dot % scanline_len );
			if ( (ppu->st.w2003 & 3) == 2 )
				result &= 0xe3;
			POKE_OPEN_BUS( ppu, time, result, ~0 )
			return result;
		}
		
		/* video ram */
		case 7: {
			int vaddr, new_addr, result, mask;
			nes_ppu_render_bg_until( ppu, time )
			vaddr = ppu->st.vram_addr;
			new_addr = vaddr + ppu->addr_inc;
			ppu->st.vram_addr = (uint16_t) new_addr;
			if ( ~vaddr & new_addr & nes_ppu_vaddr_clock_mask )
			{
				if ( ppu->emu->mapper.a12_clocked )
					ppu->emu->mapper.a12_clocked( &ppu->emu->mapper );
				vaddr = ppu->st.vram_addr - ppu->addr_inc; /* avoid having to save across func call */
			}
			result = read_2007( ppu, vaddr & 0x3fff );
			mask = ( ( vaddr & 0x3fff ) >= 0x3f00 ) ? 0x3F : ~0;
			POKE_OPEN_BUS( ppu, time, result, mask )
			return result;
		}
		
		default:
			/* Read from unimplemented PPU register */
			break;
	}
	
	nes_ppu_update_open_bus( ppu, time )
	
	return ppu->st.open_bus;
}

/* Write */

void nes_ppu_write( nes_ppu_t* ppu, nes_time_t time, unsigned addr, int data )
{
	if ( ppu->registers_swapped && !(addr & 6) )
		addr ^= 1;
	switch ( addr & 7 )
	{
		case 0:{/* control */
			int changed = ppu->st.w2000 ^ data;
			
			if ( changed & 0x28 )
			{
				nes_ppu_render_until( ppu, time ) /* obj height or pattern addr changed */
			}
			else if ( changed & 0x10 )
			{
				nes_ppu_render_bg_until( ppu, time ) /* bg pattern addr changed */
			}
			else if ( ((data << 10) ^ ppu->st.vram_temp) & 0x0C00 )
			{
				nes_ppu_render_bg_until( ppu, time ) /* nametable changed */
			}
			
			if ( changed & 0x80 )
			{
				if ( time > ppu->vbl_end_time )
					END_VBLANK( ppu ) /* to do: clean this up */
				
				if ( data & 0x80 & ppu->st.r2002 )
				{
					ppu->nmi_time = time + 2;
					nes_core_event_changed( ppu->emu );
				}
				if ( time >= ppu->earliest_vbl_end_time )
					run_end_frame( ppu, time - 1 + (ppu->extra_clocks & 1) );
			}
			
			/* nametable select */
			ppu->st.vram_temp = (uint16_t) ((ppu->st.vram_temp & ~0x0C00) | ((data & 3) * 0x400));
			
			if ( changed & 0x20 ) /* sprite height changed */
				INVALIDATE_SPRITE_MAX( ppu, time )
			ppu->st.w2000 = (uint8_t) data;
			ppu->addr_inc = data & 4 ? 32 : 1;
			
			break;
		}
		
		case 1:{/* sprites, bg enable */
			int changed = ppu->st.w2001 ^ data;
			
			if ( changed & 0xE1 )
			{
				nes_ppu_render_until( ppu, time + 1 ) /* emphasis/monochrome bits changed */
				ppu->palette_changed = 0x18;
			}
			
			if ( changed & 0x14 )
			{
				nes_ppu_render_until( ppu, time + 1 ) /* sprite enable/clipping changed */
			}
			else if ( changed & 0x0A )
			{
				nes_ppu_render_bg_until( ppu, time + 1 ) /* bg enable/clipping changed */
			}
			
			changed = !(ppu->st.w2001 & 0x18) != !(data & 0x18); /* all rendering just turned on or off */
			if ( changed )
			{
				if ( ppu->emu->mapper.run_until )
					ppu->emu->mapper.run_until( &ppu->emu->mapper, time );
				INVALIDATE_SPRITE_MAX( ppu, time )
			}
			
			ppu->st.w2001 = (uint8_t) data;
			
			if ( changed )
				nes_core_irq_changed( ppu->emu );
			
			break;
		}
		
		case 3: /* spr addr */
			ppu->st.w2003 = (uint8_t) data;
			POKE_OPEN_BUS( ppu, time, ppu->st.w2003, ~0 )
			break;
		
		case 4:
			if ( time > NES_PPU_DOTS_TIME( ppu, first_scanline_time ) )
			{
				nes_ppu_render_until( ppu, time )
				INVALIDATE_SPRITE_MAX( ppu, time )
			}
			ppu->spr_ram [ppu->st.w2003] = (uint8_t) data;
			ppu->st.w2003 = (ppu->st.w2003 + 1) & 0xff;
			break;
		
		case 5:
			nes_ppu_render_bg_until( ppu, time )
			if ( (ppu->st.second_write ^= 1) )
			{
				ppu->st.pixel_x = data & 7;
				ppu->st.vram_temp = (uint16_t) ((ppu->st.vram_temp & ~0x1f) | (data >> 3));
			}
			else
			{
				ppu->st.vram_temp = (uint16_t) ((ppu->st.vram_temp & ~0x73e0) |
						(data << 12 & 0x7000) | (data << 2 & 0x03e0));
			}
			break;
		
		case 6:
			nes_ppu_render_bg_until( ppu, time )
			if ( (ppu->st.second_write ^= 1) )
			{
				ppu->st.vram_temp = (uint16_t) ((ppu->st.vram_temp & 0xff) | (data << 8 & 0x3f00));
			}
			else
			{
				int changed = ~ppu->st.vram_addr & ppu->st.vram_temp;
				if ( ppu->vram_addressed )
				{
					ppu->emu->clock_ = time;
					ppu->vram_addressed( ppu->emu, (ppu->st.vram_temp & 0xff00) | data, ppu->st.vram_addr );
				}
				ppu->st.vram_addr = ppu->st.vram_temp = (uint16_t) ((ppu->st.vram_temp & 0xff00) | data);
				if ( (changed & nes_ppu_vaddr_clock_mask) && ppu->emu->mapper.a12_clocked )
					ppu->emu->mapper.a12_clocked( &ppu->emu->mapper );
			}
			break;
		
		default:
			/* Wrote to unimplemented PPU register */
			if ( ppu->emu->unmapped_write )
				ppu->emu->unmapped_write( addr, data );
			break;
	}
	
	POKE_OPEN_BUS( ppu, time, data, ~0 )
}

/* Light gun */

int nes_ppu_light_seen( nes_ppu_t* ppu, nes_time_t cpu_time, int x, int y, uint8_t const* light )
{
	enum { radius = 6 };
	ppu_time_t const frame_duration = max_frame_length + ppu->extra_lines * scanline_len;
	static uint8_t const widths [radius + 1] = { 6, 5, 5, 5, 4, 3, 0 };
	ppu_time_t const beam = PPU_TIME( ppu, cpu_time ) - 21 * scanline_len;
	int line;
	
	if ( !ppu->host_pixels || x < 0 || y < 0 )
		return 0;
	nes_ppu_render_until( ppu, cpu_time )
	
	for ( line = NES_MAX( y - radius, 0 ); line <= NES_MIN( y + radius, 239 ); line++ )
	{
		int const width = widths [(line < y) ? y - line : line - y];
		int blank = 0;
		uint8_t const* const pixels = ppu->host_pixels + ppu->host_row_bytes * line + nes_ppu_image_left;
		ppu_time_t age = beam - line * scanline_len - x;
		int i;
		if ( age < 0 )
			age += frame_duration; /* in the last frame */
		else if ( line >= ppu->next_sprites_scanline )
			continue;
		else
			blank = !ppu->palette_size; /* no palette is captured until something is shown */
		age /= scanline_len;
		if ( blank )
		{
			if ( age < light [(ppu->st.palette [0] & (ppu->st.w2001 & 1 ? 0x30 : 0x3F)) |
					(ppu->st.w2001 << 1 & 0x1C0)] )
				return 1;
			continue;
		}
		for ( i = NES_MAX( x - width, 0 ); i <= NES_MIN( x + width, 255 ); i++ )
			if ( age < light [NES_VT_NEAREST( ppu->host_palette [pixels [i] - ppu->palette_begin] )] )
				return 1;
	}
	return 0;
}

/* Frame begin/end */

nes_time_t nes_ppu_begin_frame( nes_ppu_t* ppu, ppu_time_t timestamp )
{
	/* current time */
	int cpu_timestamp;
	ppu_time_t frame_end;
	
	if ( ppu->is_pal )
	{
		/* 33247.5 cycles */
		cpu_timestamp     = timestamp / 16;
		ppu->extra_clocks = timestamp >> 3 & 1;
		ppu->frame_length       = 33248 - ppu->extra_clocks;
		ppu->frame_length_extra = 1 - ppu->extra_clocks;
	}
	else
	{
		cpu_timestamp     = timestamp / ppu_overclock;
		ppu->extra_clocks = timestamp - cpu_timestamp * ppu_overclock;
		
		/* frame end */
		frame_end = max_frame_length - 1 - ppu->extra_clocks;
		if ( ppu->region != nes_region_ntsc )
			frame_end += ppu->extra_lines * scanline_len + 1; /* never a dot less */
		ppu->frame_length = (frame_end + (ppu_overclock - 1)) / ppu_overclock;
		ppu->frame_length_extra = ppu->frame_length * ppu_overclock - frame_end;
	}
	
	/* nmi */
	ppu->nmi_time = indefinite_time;
	if ( (ppu->st.w2000 & 0x80 & ppu->st.r2002) && !(ppu->st.r2002 & nes_ppu_nmi_done) )
		ppu->nmi_time = 2 - (ppu->extra_clocks >> 1);
	ppu->st.r2002 &= ~nes_ppu_nmi_done;
	
	/* bg rendering */
	ppu->frame_phase = 0;
	ppu->scanline_count = 0;
	ppu->hblank_time = first_hblank_time;
	ppu->scanline_time = first_scanline_time;
	ppu->next_bg_time = NES_TIME( ppu, t_to_v_time );
	
	/* sprite rendering */
	ppu->next_sprites_scanline = 0;
	ppu->next_sprites_time = 0;
	
	/* status register */
	ppu->frame_ended = 0;
	ppu->end_vbl_mask = ~0xE0;
	ppu->next_status_event = 0;
	ppu->sprite_hit_found = 0;
	ppu->next_sprite_hit_check = 0;
	
	ppu->next_sprite_max_scanline = 0;
	INVALIDATE_SPRITE_MAX_( ppu )
	
	ppu->st.decay_low += cpu_timestamp;
	ppu->st.decay_high += cpu_timestamp;
	
	ppu->palette_changed = 0x18;
	ppu->palette_size = 0;
	ppu->packed_colors = 0;
	ppu->packed_lines = 0;
	ppu->palette_offset = (uint32_t) ppu->palette_begin * 0x01010101;
	ppu->addr_inc = ppu->st.w2000 & 4 ? 32 : 1;
	
	return cpu_timestamp;
}

ppu_time_t nes_ppu_end_frame( nes_ppu_t* ppu, nes_time_t end_time )
{
	nes_ppu_render_bg_until( ppu, end_time )
	nes_ppu_render_until( ppu, end_time )
	QUERY_UNTIL( ppu, end_time )
	run_end_frame( ppu, end_time );
	
	nes_ppu_update_open_bus( ppu, end_time )
	ppu->st.decay_low -= end_time;
	ppu->st.decay_high -= end_time;
	
	/* to do: do more PPU RE to get exact behavior */
	if ( ppu->st.w2001 & 0x18 )
	{
		unsigned a = ppu->st.vram_addr + 2;
		if ( (ppu->st.vram_addr & 0xff) >= 0xfe )
			a = (ppu->st.vram_addr ^ 0x400) - 0x1e;
		ppu->st.vram_addr = (uint16_t) a;
	}
	
	if ( ppu->st.w2001 & 0x18 )
		ppu->st.w2003 = 0;
	
	SUSPEND_RENDERING( ppu )
	
	if ( ppu->is_pal )
		return (end_time - ppu->frame_length) * 16 + ppu->frame_length_extra * 8;
	return (end_time - ppu->frame_length) * ppu_overclock + ppu->frame_length_extra;
}
