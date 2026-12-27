/* Picture modes of consoles on a chip (VT02 and later)

What the chips do is from the NESdev wiki. How colors become RGB was worked out by
NewRisingSun, and is as in MAME. */

#include "Nes_Core.h"

#include <retro_endianness.h>

/* This module is free software; you can redistribute it and/or modify it under
the terms of the GNU Lesser General Public License as published by the Free
Software Foundation; either version 2.1 of the License, or (at your option) any
later version. */

/* Pixels are addresses in the palette: bits 0-1 have planes 0 and 1, bits 2-3 the
attributes, bit 4 is set for sprites, and bits 5-6 have planes 2 and 3. */
enum { opaque = 0x63 };
enum { colors_used = 0x80 };

/* Palette */

void nes_vt_capture_palette( nes_ppu_t* ppu )
{
	uint8_t const* const high = ppu->emu->mapper.u.vt.palette;
	int const emph  = ppu->st.w2001 << 1 & 0x1C0;
	int const mono  = (ppu->st.w2001 & 1) ? 0x30 : 0x3F;
	int const begin = (ppu->palette_size + colors_used - 1) & ~(colors_used - 1);
	short colors [colors_used];
	int used, i;
	
	if ( ppu->emu->vt.video.mode & nes_vt369_mode )
	{
		nes_vt369_capture_palette( ppu );
		return;
	}
	
	for ( i = 0; i < colors_used; i++ )
	{
		int const addr = (i & opaque) ? i : 0;
		int const low  = (addr < 0x20) ? ppu->st.palette [addr] : high [addr - 0x20];
		uint8_t rgb [2] = { 0, 0 };
		if ( nes_vt369_has_all( ppu->emu ) )
		{
			/* its palette has 8 bits */
			rgb [0] = ppu->emu->vt.late->s.colors [0x300 + addr];
			rgb [1] = ppu->emu->vt.late->s.colors [0x380 + addr];
		}
		if ( (ppu->emu->vt.video.mode & nes_vt_new_colors) && nes_vt369_has_all( ppu->emu ) )
			colors [i] = (short) (nes_vt_first_rgb +
					(retro_get_unaligned_16le( rgb ) & 0x7FFF));
		else if ( ppu->emu->vt.video.mode & nes_vt_new_colors )
			colors [i] = (short) (nes_vt_first_color + ((high [0x60 + addr] & 0x3F) << 6 | (low & 0x3F)));
		else
			colors [i] = (short) ((low & mono) | emph);
	}
	
	/* there is room for two, so use the same one again if it is there */
	for ( used = 0; used < begin; used += colors_used )
		if ( !memcmp( ppu->host_palette + used, colors, sizeof colors ) )
			break;
	if ( used + colors_used > ppu->max_palette_size )
		return;
	if ( used == begin )
	{
		memcpy( ppu->host_palette + used, colors, sizeof colors );
		ppu->palette_size = used + colors_used;
	}
	ppu->palette_offset = (uint32_t) (ppu->palette_begin + used) * 0x01010101;
}

/* Tiles. One of four planes is two of those of the NES, one after the other, so what
is cached for them can be used. */

typedef struct tile
{
	uint8_t const* low;  /* the first two planes, as they are cached */
	uint8_t const* high; /* the others, or NULL */
	int next;            /* from one tile to that below it, in a sprite of 16 lines */
	uint8_t converted [2] [2] [nes_ppu_bytes_per_tile]; /* if they can't come from there */
} tile_t;

/* bank is -1 if a tile has none */
static int32_t tile_offset( nes_ppu_t const* ppu, unsigned addr, int bank, int planes )
{
	nes_vt_video_t const* const v = &ppu->emu->vt.video;
	int32_t const size = ppu->emu->cart->chr_size;
	int32_t offset = v->pages [bank >= 0] [addr >> 10 & 7];
	if ( bank >= 0 )
		offset |= bank;
	offset = offset << 10 | (addr & 0x3F0);
	if ( planes )
		offset <<= 1;
	offset = ((offset & v->mask) | v->outer) + v->relative;
	return (offset < size) ? offset : offset % size;
}

static void find_tile( nes_ppu_t const* ppu, tile_t* t, unsigned addr, int bank, int planes, int flipped )
{
	int32_t const offset = tile_offset( ppu, addr, bank, planes );
	uint8_t const* const tiles = flipped ? ppu->flipped_tiles : ppu->tile_cache;
	t->low  = tiles + offset;
	t->high = planes ? t->low + nes_ppu_bytes_per_tile : NULL;
	t->next = planes ? nes_ppu_bytes_per_tile * 2 : nes_ppu_bytes_per_tile;
	if ( planes && (ppu->emu->vt.video.mode & nes_vt_wide_bus) )
	{
		uint8_t const* in = ppu->chr_data + offset;
		int const count   = (ppu->st.w2000 & 0x20) ? 2 : 1;
		int n, plane, i;
		for ( n = 0; n < count; n++ )
		{
			for ( plane = 0; plane < 2; plane++ )
			{
				uint8_t native [nes_ppu_bytes_per_tile];
				uint8_t other  [nes_ppu_bytes_per_tile];
				uint8_t* const out = t->converted [plane] [n];
				for ( i = 0; i < nes_ppu_bytes_per_tile; i++ )
					native [i] = in [i * 2 + plane];
				nes_ppu_decode_tile( native, flipped ? other : out, flipped ? out : other );
			}
			in += nes_ppu_bytes_per_tile * 2;
		}
		t->low  = t->converted [0] [0];
		t->high = t->converted [1] [0];
		t->next = nes_ppu_bytes_per_tile;
	}
}

ptrdiff_t nes_vt_chr_offset( nes_ppu_t const* ppu, unsigned addr )
{
	int const mode   = ppu->emu->vt.video.mode;
	int const planes = mode & (nes_vt_bg_planes | nes_vt_sprite_planes);
	int const banks  = mode & (nes_vt_bg_banks | nes_vt_sprite_banks);
	ptrdiff_t const tile = tile_offset( ppu, addr, banks ? ppu->emu->vt.video.vram_bank : -1, planes );
	int const others = planes ? ppu->emu->mapper.u.vt.s.vram_planes : 0;
	if ( planes && (mode & nes_vt_wide_bus) )
		return tile + (addr & 0x0F) * 2 + others;
	return tile + (addr & 0x0F) + others * nes_ppu_bytes_per_tile;
}

/* Four pixels of a line; those of two lines are in each word */
#define EVEN_FOUR( tile, line, half ) \
	(retro_unaligned32( (tile) + ((line) >> 1) * 4 ) >> ((half) ? 0 : 4) & 0x03030303)

#define ODD_FOUR( tile, line, half ) \
	(retro_unaligned32( (tile) + ((line) >> 1) * 4 ) >> ((half) ? 2 : 6) & 0x03030303)

#define LINE_FOUR( tile, line, half ) \
	(((line) & 1) ? ODD_FOUR( tile, line, half ) : EVEN_FOUR( tile, line, half ))

/* Background */

static void draw_background( nes_ppu_t* ppu, int remain )
{
	/* as in Nes_Ppu_Rendering.c, except that there is always a column more at the left */
	int const mode      = ppu->emu->vt.video.mode;
	int const planes    = mode & nes_vt_bg_planes;
	int const has_banks = mode & nes_vt_bg_banks;
	int const bg_addr   = ppu->st.w2000 << 8 & 0x1000;
	ptrdiff_t const row_bytes = ppu->scanline_row_bytes;
	uint8_t* row_pixels = ppu->scanline_pixels - ppu->st.pixel_x;
	int vram_addr       = ppu->st.vram_addr & 0x7fff;
	tile_t tile;
	
	do
	{
		int height = 8 - (vram_addr >> 12);
		int const hscroll_changed = (vram_addr ^ ppu->st.vram_temp) & 0x41f;
		int const fine_y = vram_addr >> 12;
		int addr         = vram_addr;
		int column;
		
		if ( height > remain )
			height = remain;
		if ( hscroll_changed )
		{
			vram_addr ^= hscroll_changed;
			height = 1;
		}
		remain -= height;
		
		vram_addr += height << 12;
		if ( vram_addr & 0x8000 )
		{
			int y = (vram_addr + 0x20) & 0x3e0;
			vram_addr &= 0x7fff & ~0x3e0;
			if ( y == 30 * 0x20 )
				y = 0x800;
			vram_addr ^= y;
		}
		
		for ( column = 0; column < 33; column++ )
		{
			uint8_t const* const nametable = nes_ppu_get_nametable( ppu, addr );
			int const attrib = nametable [0x3c0 | (addr >> 4 & 0x38) | (addr >> 2 & 7)] >>
					((addr >> 4 & 4) | (addr & 2)) & 3;
			uint32_t const offset = ppu->palette_offset + (has_banks ? 0 : attrib * 0x04040404);
			uint8_t* out = row_pixels + column * 8;
			int line     = fine_y;
			int n;
			find_tile( ppu, &tile, bg_addr + nametable [addr & 0x3ff] * nes_ppu_bytes_per_tile,
					has_banks ? ppu->emu->vt.video.bg_bank | attrib : -1, planes, 0 );
			for ( n = height; n--; line++ )
			{
				uint32_t left  = LINE_FOUR( tile.low, line, 0 );
				uint32_t right = LINE_FOUR( tile.low, line, 1 );
				if ( planes )
				{
					left  |= LINE_FOUR( tile.high, line, 0 ) << 5;
					right |= LINE_FOUR( tile.high, line, 1 ) << 5;
				}
				retro_unaligned32( out     ) = left  + offset;
				retro_unaligned32( out + 4 ) = right + offset;
				out += row_bytes;
			}
			
			if ( (addr & 0x1f) == 0x1f )
				addr ^= 0x41f;
			else
				addr++;
		}
		row_pixels += height * row_bytes;
	}
	while ( remain );
}

static void fill( nes_ppu_t const* ppu, int count, int width, int color )
{
	uint8_t* out = ppu->scanline_pixels;
	while ( count-- )
	{
		memset( out, (int) (ppu->palette_offset & 0xFF) + color, width );
		out += ppu->scanline_row_bytes;
	}
}

/* Sprites */

static void find_sprite( nes_ppu_t const* ppu, tile_t* t, uint8_t const* sprite )
{
	int const mode = ppu->emu->vt.video.mode;
	int tile = sprite [1] + (ppu->st.w2000 << 5 & 0x100);
	if ( ppu->st.w2000 & 0x20 )
		tile = (tile & 1) * 0x100 + (tile & 0xfe);
	find_tile( ppu, t, tile * nes_ppu_bytes_per_tile, (mode & nes_vt_sprite_banks) ? sprite [2] >> 2 & 7 : -1,
			mode & nes_vt_sprite_planes, sprite [2] & 0x40 );
}

#define SPRITES_ARE_WIDE( mode ) \
	(((mode) & (nes_vt_sprite_planes | nes_vt_wide_sprites)) == (nes_vt_sprite_planes | nes_vt_wide_sprites))

/* Pixels of a line of a sprite, 0 if transparent */
static void sprite_line( nes_ppu_t const* ppu, tile_t const* t, uint8_t const* sprite, int line,
		uint8_t out [16] )
{
	uint8_t const* low  = t->low;
	uint8_t const* high = t->high;
	uint32_t left, right;
	if ( sprite [2] & 0x80 )
		line = nes_ppu_sprite_height( ppu ) - 1 - line;
	if ( line & 8 )
	{
		low += t->next;
		if ( high )
			high += t->next;
		line &= 7;
	}
	left  = LINE_FOUR( low, line, 0 );
	right = LINE_FOUR( low, line, 1 );
	if ( high )
	{
		uint32_t const left2  = LINE_FOUR( high, line, 0 );
		uint32_t const right2 = LINE_FOUR( high, line, 1 );
		if ( SPRITES_ARE_WIDE( ppu->emu->vt.video.mode ) )
		{
			int const second = (sprite [2] & 0x40) ? 0 : 8;
			retro_unaligned32( out + second     ) = left2;
			retro_unaligned32( out + second + 4 ) = right2;
			out += second ^ 8;
		}
		else
		{
			left  |= left2 << 5;
			right |= right2 << 5;
		}
	}
	retro_unaligned32( out     ) = left;
	retro_unaligned32( out + 4 ) = right;
}

static void draw_sprites( nes_ppu_t* ppu, int start, int count )
{
	enum { max_sprites = 64 };
	enum { row_size = nes_ppu_image_width / 8 };
	int const height = nes_ppu_sprite_height( ppu );
	int const width  = SPRITES_ARE_WIDE( ppu->emu->vt.video.mode ) ? 16 : 8;
	int const first  = (ppu->st.w2001 & 4) ? 0 : 8;
	uint8_t taken [nes_ppu_image_height] [row_size]; /* a bit for each pixel with a sprite, seen or not */
	int index;
	
	memset( taken, 0, count * row_size );
	for ( index = 0; index < 0x100; index += 4 )
	{
		uint8_t const* const sprite = &ppu->spr_ram [index];
		int const top     = sprite [0] + 1;
		int const end     = NES_MIN( top + height, start + count );
		int const attrib  = 0x10 | (sprite [2] & 3) << 2 | (int) (ppu->palette_offset & 0xFF);
		int y             = NES_MAX( top, start );
		tile_t tile;
		if ( y >= end )
			continue;
		find_sprite( ppu, &tile, sprite );
		for ( ; y < end; y++ )
		{
			uint8_t* const pixels = ppu->scanline_pixels + (y - start) * ppu->scanline_row_bytes;
			uint8_t line [16];
			int i;
			if ( ppu->sprite_scanlines [y]++ >= max_sprites )
				continue;
			sprite_line( ppu, &tile, sprite, y - top, line );
			for ( i = 0; i < width; i++ )
			{
				int const x = sprite [3] + i;
				uint8_t* const bits = &taken [y - start] [x >> 3 & (row_size - 1)];
				if ( !line [i] || x < first || x >= nes_ppu_image_width || (*bits >> (x & 7) & 1) )
					continue;
				*bits |= 1 << (x & 7);
				if ( !(sprite [2] & 0x20) || !(pixels [x] & opaque) )
					pixels [x] = (uint8_t) (line [i] | attrib);
			}
		}
	}
}

static void check_sprite_hit( nes_ppu_t* ppu, int start, int count )
{
	uint8_t const* const sprite = ppu->spr_ram;
	int const top    = sprite [0] + 1;
	int const height = nes_ppu_sprite_height( ppu );
	int const width  = SPRITES_ARE_WIDE( ppu->emu->vt.video.mode ) ? 16 : 8;
	int const first  = ((ppu->st.w2001 & 0x1e) == 0x1e) ? 0 : 8;
	int const end    = NES_MIN( top + height, start + count );
	int y            = NES_MAX( top, start );
	tile_t tile;
	if ( y >= end )
		return;
	find_sprite( ppu, &tile, sprite );
	for ( ; y < end; y++ )
	{
		uint8_t const* const pixels = ppu->scanline_pixels + (y - start) * ppu->scanline_row_bytes;
		uint8_t line [16];
		int i;
		sprite_line( ppu, &tile, sprite, y - top, line );
		for ( i = 0; i < width; i++ )
		{
			int const x = sprite [3] + i;
			if ( x >= first && x < 255 && line [i] && (pixels [x] & opaque) )
			{
				ppu->sprite_hit_found = y * nes_ppu_scanline_len + x;
				return;
			}
		}
	}
	if ( end == top + height )
		ppu->sprite_hit_found = -1; /* it won't */
}

void nes_vt_draw_scanlines( nes_ppu_t* ppu, int start, int count, int mode )
{
	enum { bg_mask = 1, sprites_mask = 2 };
	int const shown = ppu->st.w2001 >> 3 & mode;
	
	if ( (mode & bg_mask) && !start )
		memset( ppu->sprite_scanlines, 64 - ppu->sprite_limit, sizeof ppu->sprite_scanlines );
	
	if ( ppu->emu->vt.video.mode & nes_vt369_mode )
	{
		nes_vt369_draw_scanlines( ppu, start, count, mode );
		return;
	}
	
	if ( shown && ppu->any_tiles_modified && ppu->chr_is_writable )
	{
		ppu->any_tiles_modified = 0;
		nes_ppu_update_tiles( ppu );
	}
	
	if ( shown & bg_mask )
	{
		draw_background( ppu, count );
		if ( !(ppu->st.w2001 & 2) )
			fill( ppu, count, 8, 0 );
		if ( !ppu->sprite_hit_found && (ppu->st.w2001 & 0x10) )
			check_sprite_hit( ppu, start, count );
	}
	else if ( mode & bg_mask )
	{
		/* a palette address is shown as its color */
		int color = 0;
		if ( (ppu->st.vram_addr & 0x3f00) == 0x3f00 && !(ppu->st.w2001 & 0x18) )
			color = ppu->st.vram_addr & (colors_used - 1);
		fill( ppu, count, nes_ppu_image_width, color );
	}
	
	if ( shown & sprites_mask )
		draw_sprites( ppu, start, count );
	
	ppu->scanline_pixels = NULL;
}

/* Colors */

static int clamp( int32_t n )
{
	return (n < 0) ? 0 : (n > 0xFFFF) ? 0xFF : (int) (n >> 8);
}

void nes_vt_colors( int console, uint8_t* out )
{
	/* sine and cosine of each hue, times 1.05, as 16.16 */
	static int32_t const hues [2] [12] [2] = {
		{ { -45145, 51934 }, { -13130, 67549 }, { 22403, 65064 }, { 51934, 45145 },
		  { 67549, 13130 }, { 65064, -22403 }, { 45145, -51934 }, { 13130, -67549 },
		  { -22403, -65064 }, { -51934, -45145 }, { -67549, -13130 }, { -65064, 22403 } },
		{ { 49500, -47801 }, { 18967, -66147 }, { -16647, -66769 }, { -47801, -49500 },
		  { -66147, -18967 }, { -66769, 16647 }, { -49500, 47801 }, { -18967, 66147 },
		  { 16647, 66769 }, { 47801, 49500 }, { 66147, 18967 }, { 65064, -22403 } }
	};
	int i;
	for ( i = 0; i < nes_vt_color_count; i++, out += 3 )
	{
		int hue        = i & 0x0F;
		int luma       = i >> 4 & 0x0F;
		int saturation = i >> 8;
		int other      = 0;
		int32_t y, c, u = 0, v = 0;
		if ( console == nes_vt_console_vt32 )
		{
			out [0] = (uint8_t) (hue * 0x11);
			out [1] = (uint8_t) (luma * 0x11);
			out [2] = (uint8_t) (saturation * 0x11);
			continue;
		}
		
		/* where a signal would go too low or too high, it's the opposite color */
		if ( luma < (saturation + 1) >> 1 || luma > 15 - (saturation >> 1) )
		{
			other      = 1;
			saturation = 16 - saturation;
			luma       = (luma - 8) & 0x0F;
		}
		y = (int32_t) (luma - 4) * 524288 / 77;      /* / 9.625 */
		c = (int32_t) saturation * 2621440 / 759;    /* / 18.975 */
		if ( hue >= 14 )
			y = 0;
		else if ( hue == (other ? 13 : 0) )
			y += c;
		else if ( hue == (other ? 0 : 13) )
			y -= c;
		else
		{
			v = (hues [other] [hue - 1] [0] >> 4) * (c >> 4) >> 8;
			u = (hues [other] [hue - 1] [1] >> 4) * (c >> 4) >> 8;
		}
		out [0] = (uint8_t) clamp( y + v * 1167 / 1024 );
		out [1] = (uint8_t) clamp( y - v * 595 / 1024 - u * 403 / 1024 );
		out [2] = (uint8_t) clamp( y + u * 2078 / 1024 );
	}
}
