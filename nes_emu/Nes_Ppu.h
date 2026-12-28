/* NES PPU emulator */

/* Nes_Emu 0.7.0 */

#ifndef NES_PPU_H
#define NES_PPU_H

#include "blargg_common.h"
#include "nes_data.h"

struct nes_core;

typedef int32_t ppu_time_t; /* ppu_time_t = nes_time_t * ppu_overclock */

enum { ppu_overclock = 3 }; /* PPU clocks for each CPU clock */

enum { nes_ppu_image_width = 256 };
enum { nes_ppu_image_height = 240 };
enum { nes_ppu_image_left = 8 };
enum { nes_ppu_buffer_width = nes_ppu_image_width + 16 };
enum { nes_ppu_buffer_height = nes_ppu_image_height };

/* Host palette */
enum { nes_ppu_palette_increment = 64 };

enum { nes_ppu_vaddr_clock_mask = 0x1000 };

/* Nametable and CHR RAM */
enum { nes_ppu_nt_ram_size = 0x1000 };
enum { nes_ppu_chr_addr_size = 0x2000 };
enum { nes_ppu_chr_page_size = 0x400 };
enum { nes_ppu_bytes_per_tile = 16 };
enum { nes_ppu_max_chr_ram = 0x80000 };
enum { nes_ppu_max_ram_tiles = nes_ppu_max_chr_ram / nes_ppu_bytes_per_tile };
enum { nes_ppu_mini_offscreen_height = 16 }; /* double-height sprite */

enum { nes_ppu_scanline_len = 341 };

/* The PPU's time is in dots from 21 lines before the picture, which is where an NTSC
frame begins. On a PAL console that is 50 lines later, and a cycle has 16/5 dots. */
enum { nes_pal_extra_lines = 50 };
enum { nes_pal_extra_dots  = nes_pal_extra_lines * nes_ppu_scanline_len };
#define NES_PAL_DOTS( units )  ((units) / 5 - nes_pal_extra_dots)          /* of 16 in a cycle */
#define NES_PAL_UNITS( dots )  (((dots) + nes_pal_extra_dots) * 5 + 4) /* the last one of a dot */

/* Without the part of a cycle that the frame began with */
#define NES_PPU_DOTS( ppu, t ) \
	((ppu)->is_pal ? NES_PAL_DOTS( (t) * 16 ) : (t) * ppu_overclock)
#define NES_PPU_DOTS_TIME( ppu, dots ) \
	((ppu)->is_pal ? NES_PAL_UNITS( dots ) / 16 : (dots) / ppu_overclock)

/* A tile is cached as its eight rows of two-bit pixels, reordered so that
two rows share each 32-bit word. A cached tile is the same size as a native
tile, so CHR addresses index the cache directly. */
typedef uint32_t ppu_cache_t;

/* What tiles_by_row can be, by bits that drawing goes by */
enum { nes_ppu_rows_select_chr = 1 }; /* for sprites it's the half of the screen */
enum { nes_ppu_one_plane = 2 }; /* tiles use one plane, the second in odd columns */
enum { nes_ppu_quarters_select_chr = 9 }; /* only for the first pattern table, which is
	then 4K of 16K, by eights of rows; for sprites it's the first 4K */
enum { nes_ppu_nametable_selects_chr = 4 }; /* only for the first pattern table, whose
	4K are those with the number of the page of RAM that is shown; for sprites it's what
	is mapped */
enum { nes_ppu_two_sets = 17 }; /* tiles of 8x16 sprites are in the first of two sets of banks,
	and all others in the second; of 8x8 sprites, all tiles are in the first. The set that isn't
	in chr_pages is in chr_pages_ex: the second, or with this it's the first: */
enum { nes_ppu_second_is_mapped = 32 };

typedef struct nes_ppu
{
	ppu_state_t st;
	
	struct nes_core* emu;
	
	/* Host palette */
	short* host_palette;
	int palette_begin;
	int max_palette_size;
	int palette_size; /* set after frame is rendered */
	
	/* MMC5 extended-attribute mode (ExGrafix). When exgrafix_exram is
	non-null, the background renderer selects each tile's 4 KiB CHR bank and
	palette from the per-tile ExRAM byte instead of the normal CHR mapping.
	Null for every other game and mode, so their rendering is completely
	unaffected. */
	uint8_t const* exgrafix_exram; /* 1 KiB ExRAM, indexed by nametable offset */
	int32_t exgrafix_chr_base;     /* $5130 upper CHR bits, pre-shifted to bytes */
	int32_t exgrafix_chr_mask;     /* (chr_size - 1), for wrapping the bank */
	
	/* If not 0, the background's pattern table is the one of the nametable row
	rather than of $2000. See below. */
	int tiles_by_row;
	
	/* On a 2C05, 1 and what $2002 has in its low bits; else 0 */
	int registers_swapped;
	int signature;
	int signature_mask;
	
	int addr_inc; /* pre-calculated $2007 increment (based on w2000 & 0x04) */
	
	uint32_t palette_offset;
	int palette_changed;
	int any_tiles_modified;
	int chr_is_writable; /* 1 if any of it is */
	
	/* Mapping. A CHR address plus its page's entry is an offset into the
	CHR data and into the tile cache. */
	ptrdiff_t chr_pages [nes_ppu_chr_addr_size / nes_ppu_chr_page_size];
	ptrdiff_t chr_pages_ex [nes_ppu_chr_addr_size / nes_ppu_chr_page_size];
	uint8_t* nt_banks [4];
	int mmc24_enabled;
	uint8_t mmc24_latched [2];
	
	/* CHR data */
	uint8_t* chr_data;     /* ROM, then RAM; only the RAM may be written */
	int32_t chr_size;      /* of both */
	int32_t chr_ram_start; /* offset of the RAM, chr_size if there is none */
	
	/* CHR cache */
	uint8_t* tile_cache;
	uint8_t* flipped_tiles;
	uint8_t* tile_cache_mem; /* allocation, when chr_ram and chr_ram_cache aren't used */
	uint32_t modified_tiles [nes_ppu_max_ram_tiles / 32]; /* one bit per CHR RAM tile, in byte order */
	
	/* Rendering */
	int sprite_limit;
	uint8_t* host_pixels;
	ptrdiff_t host_row_bytes;
	int32_t sprite_hit_found; /* -1: sprite 0 didn't hit, 0: no hit so far, > 0: y * 341 + x */
	
	/* destination for draw functions; avoids extra parameters */
	uint8_t* scanline_pixels;
	ptrdiff_t scanline_row_bytes;
	
	/* Timing */
	int burst_phase;
	int extra_clocks; /* thirds of a cycle, but halves with PAL */
	
	/* frame */
	nes_time_t nmi_time;
	int end_vbl_mask;
	int frame_length;
	int frame_length_extra;
	int frame_ended;
	
	/* bg rendering */
	nes_time_t next_bg_time;
	ppu_time_t scanline_time;
	ppu_time_t hblank_time;
	int scanline_count;
	int frame_phase;
	
	/* sprite rendering */
	ppu_time_t next_sprites_time;
	int next_sprites_scanline;
	
	/* $2002 status register */
	nes_time_t next_status_event;
	
	/* sprite hit */
	nes_time_t next_sprite_hit_check;
	
	/* sprite max */
	nes_time_t next_sprite_max_run; /* doesn't need to run until this time */
	nes_time_t sprite_max_set_time; /* if 0, needs to be recalculated */
	int next_sprite_max_scanline;
	
	uint8_t spr_ram [0x100];
	uint8_t sprite_scanlines [nes_ppu_image_height]; /* number of sprites on each scanline */
	uint8_t nt_ram [nes_ppu_nt_ram_size];
	uint8_t chr_ram [nes_ppu_chr_addr_size]; /* the usual 8K, when that is all the CHR */
	
	/* tile cache for it: normal tiles, then horizontally flipped ones */
	ppu_cache_t chr_ram_cache [nes_ppu_chr_addr_size / 4 * 2];
	
	union
	{
		uint32_t clip_buf [256 * 2];
		uint8_t mini_offscreen [nes_ppu_buffer_width * nes_ppu_mini_offscreen_height];
	} scratch;
	
	/* $2000-$3FFF as $2007 sees it. The second half nearly always repeats the
	first, which is the same as nt_banks. Kept away from the fields that
	rendering uses, so as not to spread those over more cache lines. */
	uint8_t* nt_reads [8];
	uint8_t* nt_writes [8];    /* same, except where that is ROM */
	uint8_t nt_unused [0x400]; /* takes writes to ROM */
	
	/* If set, called right before the background, or with 'sprites' set the
	sprites, of 'count' scanlines are drawn. Must not change the PPU. */
	void (*record_lines)( struct nes_ppu*, int start, int count, int sprites );
	
	/* If set, called for writes to CHR ROM, which change nothing there */
	void (*chr_rom_written)( struct nes_core*, int addr );
	void (*vram_addressed)( struct nes_core*, int addr, int last ); /* by $2006 */
	
	int32_t chr_write_start; /* chr_ram_start, or above everything if a mapper protects the RAM */
	
	/* What depends on the console, but isn't in the way of an NTSC one */
	int region;
	int is_pal;
	int extra_lines;               /* more than NTSC has between pictures */
	nes_time_t vbl_end_time;
	nes_time_t earliest_vbl_end_time;
	nes_time_t earliest_sprite_max;
	
	int vram_fill; /* what CHR and nametable RAM hold after power-on */
	
	/* Part of each line that the MMC5 has tiles of its own for, or NULL: its nametable */
	uint8_t const* split_nametable;
	int32_t split_chr; /* 4K that the tiles are in */
	int split_mode;    /* $5200: which column it ends at, or with $40 begins at */
	int split_scroll;  /* line of the nametable that is at the top of the screen */
	
	/* See make_palette_room() */
	int packed_colors;
	int packed_lines;
} nes_ppu_t;

void nes_ppu_set_region( nes_ppu_t*, int region ); /* while there is no frame */
void nes_ppu_init( nes_ppu_t*, struct nes_core* );
void nes_ppu_reset( nes_ppu_t*, int full_reset );

/* Setup */
nes_err_t nes_ppu_open_chr( nes_ppu_t*, uint8_t const* rom, int32_t rom_size, int32_t ram_size );
void nes_ppu_rebuild_chr( nes_ppu_t*, uint32_t begin, uint32_t end );
void nes_ppu_close_chr( nes_ppu_t* );

/* Mapping */
void nes_ppu_set_chr_bank( nes_ppu_t*, int addr, int size, int32_t data );
void nes_ppu_set_chr_bank_ex( nes_ppu_t*, int addr, int size, int32_t data );

/* Begin PPU frame and return beginning CPU timestamp */
nes_time_t nes_ppu_begin_frame( nes_ppu_t*, ppu_time_t );

int nes_ppu_read_2002( nes_ppu_t*, nes_time_t );
int nes_ppu_read( nes_ppu_t*, unsigned addr, nes_time_t );
void nes_ppu_write( nes_ppu_t*, nes_time_t, unsigned addr, int );

void nes_ppu_render_bg_until_( nes_ppu_t*, nes_time_t );
void nes_ppu_render_until_( nes_ppu_t*, nes_time_t );

/* End frame rendering and return PPU timestamp for next frame */
ppu_time_t nes_ppu_end_frame( nes_ppu_t*, nes_time_t );

/* Do direct memory copy to sprite RAM */
void nes_ppu_dma_sprites( nes_ppu_t*, nes_time_t, void const* in );

/* Scanline drawing, implemented in Nes_Ppu_Rendering.c */
void nes_ppu_draw_background( nes_ppu_t*, int start, int count );
/* Of the nametable for part of a line that the MMC5 has */
int nes_ppu_split_row( nes_ppu_t const*, int line );
NES_ALIGN_HOT void nes_ppu_draw_scanlines( nes_ppu_t*, int start, int count, uint8_t* pixels, ptrdiff_t pitch, int mode );
void nes_ppu_run_hblank( nes_ppu_t*, int count );
void nes_ppu_capture_palette( nes_ppu_t*, int line );
void nes_ppu_update_tiles( nes_ppu_t* );

/* Use a page of CHR for the nametable at $2000 + page * $400; page is 0 to 7 */
void nes_ppu_set_nt_chr( nes_ppu_t*, int page, int32_t offset );

/* Write to the palette from $3F20, which nearly always repeats what is below */
void nes_ppu_write_high_palette( nes_ppu_t*, int addr, int data );

/* Convert a tile to the form that is in the cache, and to a mirrored one */
void nes_ppu_decode_tile( uint8_t const* in, uint8_t* out, uint8_t* flipped_out );

/* Must be called when CHR RAM was changed other than through $0000-$1FFF */
void nes_ppu_chr_ram_changed( nes_ppu_t*, int32_t offset, int32_t size );

#define nes_ppu_render_until( ppu, t ) \
	{ if ( (t) > (ppu)->next_sprites_time ) nes_ppu_render_until_( ppu, t ); }

#define nes_ppu_render_bg_until( ppu, t ) \
	{ if ( (t) > (ppu)->next_bg_time ) nes_ppu_render_bg_until_( ppu, t ); }

#define nes_ppu_draw_sprites( ppu, start, count ) \
	nes_ppu_draw_scanlines( ppu, start, count, \
			(ppu)->host_pixels + (ppu)->host_row_bytes * (start), (ppu)->host_row_bytes, 2 )

/* In r2002 between frames: the NMI of the blanking was taken in the one before */
enum { nes_ppu_nmi_done = 0x01 };

#define nes_ppu_acknowledge_nmi( ppu ) ((void) ((ppu)->nmi_time = NES_TIME_NEVER))

#define nes_ppu_sprite_height( ppu ) (((ppu)->st.w2000 >> 2 & 8) + 8)

#define nes_ppu_get_nametable( ppu, addr ) ((ppu)->nt_banks [(addr) >> 10 & 3])

#define nes_ppu_set_nt_banks( ppu, bank0, bank1, bank2, bank3 ) {\
	nes_ppu_set_nt_bank( ppu, 0, bank0 );\
	nes_ppu_set_nt_bank( ppu, 1, bank1 );\
	nes_ppu_set_nt_bank( ppu, 2, bank2 );\
	nes_ppu_set_nt_bank( ppu, 3, bank3 ); }

/* Use a page of nametable RAM at $2000 + page * $400, and at $3000 */
#define nes_ppu_set_nt_bank( ppu, page, bank ) \
	((ppu)->nt_banks [page] =\
	(ppu)->nt_reads [page] = (ppu)->nt_reads [(page) + 4] =\
	(ppu)->nt_writes [page] = (ppu)->nt_writes [(page) + 4] = &(ppu)->nt_ram [(bank) * 0x400])

/* Enable/disable MMC5 extended-attribute (ExGrafix) background rendering.
exram is the 1 KiB ExRAM buffer (null disables); chr_high supplies the
$5130 upper CHR address bits. Only the MMC5 mapper uses this. */
#define nes_ppu_set_exgrafix( ppu, exram, chr_high ) {\
	(ppu)->exgrafix_exram = (exram);\
	(ppu)->exgrafix_chr_base = (int32_t) (chr_high) << 18;\
	(ppu)->exgrafix_chr_mask = (ppu)->chr_size ? (ppu)->chr_size - 1 : 0; }

/* 0x10, 0x14, 0x18, 0x1c map to 0x00, 0x04, 0x08, 0x0c */
#define NES_PPU_MAP_PALETTE( addr ) \
	((((addr) & 3) == 0 ? (addr) & 0x0f : (addr)) & 0x1f)

#define nes_ppu_update_open_bus( ppu, time ) {\
	if ( (time) >= (ppu)->st.decay_low ) (ppu)->st.open_bus &= ~0x1F;\
	if ( (time) >= (ppu)->st.decay_high ) (ppu)->st.open_bus &= ~0xE0; }

/* Offset of the CHR byte, and of the cached tile, mapped at a CHR address.
Updates the MMC2/MMC4 latches, so it must be evaluated once per fetch. */
#define NES_PPU_MAP_CHR_ADDR( ppu, a, result ) {\
	if ( !(ppu)->mmc24_enabled )\
		result = (ppu)->chr_pages [(unsigned) (a) / nes_ppu_chr_page_size] + (a);\
	else\
		result = nes_ppu_map_chr_addr_mmc24( ppu, a ); }

ptrdiff_t nes_ppu_map_chr_addr_mmc24( nes_ppu_t*, unsigned a );

/* Whether the other of two sets of banks is for sprites, or for the background. While
those are looked at, the sets have to be swapped. */
#define NES_PPU_NEEDS_OTHER_SET( ppu, sprites ) \
	((ppu)->tiles_by_row >= nes_ppu_two_sets &&\
	!((ppu)->tiles_by_row & nes_ppu_second_is_mapped) != ((sprites) || !((ppu)->st.w2000 & 0x20)))

void nes_ppu_swap_sets( nes_ppu_t* );

/* Whether a light gun that points at x, y sees light at a time: whether the beam
has drawn a color near there, no more than the scanlines ago that are in
'light' for it. Needs host_pixels. */
int nes_ppu_light_seen( nes_ppu_t*, nes_time_t, int x, int y, uint8_t const* light );

/* Write to $2007; returns the bits of the VRAM address that changed */
static INLINE int nes_ppu_write_2007( nes_ppu_t* ppu, nes_time_t time, int data )
{
	int addr = ppu->st.vram_addr;
	int changed;
	if ( (addr & 0x3f00) == 0x3f00 )
	{
		/* the colors of the lines before this don't change */
		nes_ppu_render_until( ppu, time )
		addr = ppu->st.vram_addr;
	}
	changed = addr + ppu->addr_inc;
	ppu->st.vram_addr = (uint16_t) changed;
	changed ^= addr;
	addr &= 0x3fff;
	
	if ( addr < 0x2000 )
	{
		ptrdiff_t const offset = ppu->chr_pages [addr / nes_ppu_chr_page_size] + addr;
		ptrdiff_t const ram_offset = offset - ppu->chr_ram_start;
		if ( offset >= ppu->chr_write_start ) /* ROM ignores it */
		{
			unsigned const tile = (unsigned) ram_offset / nes_ppu_bytes_per_tile;
			ppu->chr_data [offset] = (uint8_t) data;
			ppu->any_tiles_modified = 1;
			((uint8_t*) ppu->modified_tiles) [tile / 8] |= 1 << (tile % 8);
		}
		else if ( ppu->chr_rom_written )
		{
			ppu->chr_rom_written( ppu->emu, addr );
		}
	}
	else if ( addr < 0x3f00 )
	{
		ppu->nt_writes [addr >> 10 & 7] [addr & 0x3ff] = (uint8_t) data;
	}
	else if ( addr >= 0x3f20 )
	{
		nes_ppu_write_high_palette( ppu, addr, data & 0x3f );
	}
	else
	{
		uint8_t* entry = &ppu->st.palette [NES_PPU_MAP_PALETTE( addr )];
		data &= 0x3f;
		if ( *entry != data )
		{
			*entry = (uint8_t) data;
			ppu->palette_changed = 0x18;
		}
	}
	
	return changed;
}

#endif
