/* Picture modes of consoles on a chip (VT02 and later) that the NES doesn't have:
tiles of 16 colors, sprites of 16 pixels, more tiles, and 4096 colors. While a game
uses one, all is drawn here; otherwise nothing is. */

#ifndef NES_VT_H
#define NES_VT_H

#include "blargg_common.h"

struct nes_ppu;

/* Bits of $2010 */
enum {
	nes_vt_wide_sprites = 0x01, /* the two other planes are the right half of a sprite */
	nes_vt_bg_planes    = 0x02, /* the background has four */
	nes_vt_sprite_planes = 0x04,
	nes_vt_sprite_banks = 0x08, /* three bits of each sprite select a bank */
	nes_vt_bg_banks     = 0x10, /* as do two of the attributes, in place of a palette */
	nes_vt_wide_bus     = 0x40, /* the bytes of two planes alternate */
	nes_vt_new_colors   = 0x80,
	nes_vt_modes        = 0xDF
};

/* Kinds of consoles, by their numbers in a NES 2.0 header */
enum {
	nes_vt_console_vt02 = 6,
	nes_vt_console_vt03 = 7,
	nes_vt_console_vt09 = 8,
	nes_vt_console_vt32 = 9
};

typedef struct nes_vt_video
{
	int mode;       /* the bits above, 0 if all is as on the NES */
	int colors;     /* 1 if there are 256 bytes of palette rather than 32 */
	int bg_bank;    /* the third bit of that of the background */
	int vram_bank;  /* what $2007 uses */
	int32_t mask;   /* bits of an address that are the chip's own */
	int32_t outer;  /* what the others are */
	int32_t relative; /* added to that, on a VT369 */
	int32_t pages [2] [8]; /* banks of 1K, or 2K with four planes; then those to which
	                          the bank of a tile is added */
} nes_vt_video_t;

/* mode as for nes_ppu_draw_scanlines, which has set the pixels to draw to */
void nes_vt_draw_scanlines( struct nes_ppu*, int start, int count, int mode );
void nes_vt_capture_palette( struct nes_ppu* );

/* Offset of the CHR byte that $2007 sees at an address */
ptrdiff_t nes_vt_chr_offset( struct nes_ppu const*, unsigned addr );

/* The new colors come after all of the NES in a frame's palette */
enum { nes_vt_first_color = 512 };
enum { nes_vt_color_count = 0x1000 };

/* Those of a VT369 that has 15 bits are negative: this added to the RGB */
enum { nes_vt_first_rgb = -0x8000 };

/* RGB of all of the 12-bit ones. They differ between consoles. */
void nes_vt_colors( int console, uint8_t* out );

/* A gray of the NES about as bright, for those that aren't of it */
#define NES_VT_NEAREST( color ) \
	(((color) >= 0 && (color) < nes_vt_first_color) ? (color) : \
	((color) & 0xC0) == 0xC0 ? 0x30 : ((color) & 0x80) ? 0x10 : 0x0F)

#endif
