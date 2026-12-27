/* What the later consoles on a chip have: from the VT09 on more RAM, and the VT369
a CPU three times as fast, one more for sound, arithmetic, tiles and sprites of 8
bits, and 32768 colors. Allocated for games of these only. */

#ifndef NES_VT369_H
#define NES_VT369_H

#include "blargg_common.h"

struct nes_core;
struct nes_ppu;

enum { nes_vt_console_vt369 = 10 };
enum { nes_vt369_mode       = 0x100 }; /* in nes_vt_video_t: the new kinds of pictures */
enum { nes_vt369_rom_size   = 0x1000 };

/* The CPU for sound, as of the last instruction */
typedef struct nes_vt369_cpu
{
	uint8_t a, x, y, s, p;
	uint8_t bank;    /* the highest byte of what it reads from the cartridge */
	uint8_t irq;     /* 1 if one waits */
	uint8_t running;
	uint8_t pc [2];
} nes_vt369_cpu_t;

/* All that a state has. Just bytes, so it is the same everywhere. */
typedef struct nes_vt369_state
{
	uint8_t ram [0x800];     /* at $0800 of the main CPU */
	/* the rest is only on the VT369 */
	uint8_t mem [0x2000];    /* RAM of the sound CPU; the last 2K are at $4800 of the other */
	uint8_t colors [0x400];  /* $3C00-$3FFF of the PPU; the last 256 always have the palette */
	uint8_t oam [0x200];
	uint8_t io [0x100];      /* $4100-$41FF, for those that can just be read back */
	uint8_t alu [8];
	uint8_t bases [4];       /* $2020-$2023 */
	uint8_t oam_high;        /* 1 for the upper half */
	uint8_t dma_low;
	uint8_t left;            /* cycles of the faster CPU, less than a usual one */
	nes_vt369_cpu_t cpu;
	uint8_t timer [3];       /* what it starts from, and whether it is on */
	uint8_t timer_left [4];  /* cycles of the sound CPU */
	uint8_t adder [4];       /* address, result */
	uint8_t adpcm [4];
	uint8_t dac [4];
} nes_vt369_state_t;

typedef struct nes_vt369
{
	nes_vt369_state_t s;
	uint8_t rom [nes_vt369_rom_size + 8]; /* in the chip; 0 if an image doesn't have it */
	int32_t relative;    /* added to every address in the cartridge */
	nes_time_t time;     /* of the main CPU, up to which the other has run */
	int timer_set;       /* during a run, 1 if the program started the timer */
	uint8_t cycles [0x100];
	short slots [2] [0x100]; /* the pixel that has each color, or -1; of tiles, and sprites */
	uint8_t covered [240] [256]; /* bit 1 if there is a tile, bit 0 if a sprite */
	
	/* The lines of the last frame that were drawn here, as RGB of 15 bits. What the
	frame itself has is the same as long as there are no more than 252 colors. */
	uint8_t has_rgb [240];
	uint16_t rgb [240] [256];
} nes_vt369_t;

#define nes_vt369_has_all( core ) ((core)->cart->console == nes_vt_console_vt369)

/* How much of nes_vt369_state_t a console has */
#define nes_vt369_state_size( core ) \
	(nes_vt369_has_all( core ) ? sizeof (nes_vt369_state_t) : (size_t) 0x800)

void nes_vt369_reset( struct nes_core*, int full_reset );

/* After a change of the above by a state */
void nes_vt369_state_loaded( struct nes_core* );

/* Memory and registers of the main CPU. Reads give -1 and writes 0 for what isn't
handled here. */
void nes_vt369_write_low( struct nes_core*, nes_addr_t, int data );
int nes_vt369_read_ppu( struct nes_core*, nes_time_t, nes_addr_t );
int nes_vt369_write_ppu( struct nes_core*, nes_time_t, nes_addr_t, int data );
int nes_vt369_write_2007( struct nes_core*, nes_time_t, int data );
int nes_vt369_read_io( struct nes_core*, nes_time_t, nes_addr_t );
int nes_vt369_write_io( struct nes_core*, nes_time_t, nes_addr_t, int data );
void nes_vt369_copy_sprites( struct nes_core*, nes_time_t, nes_addr_t from, int count );

/* Called before each */
void nes_vt369_begin_frame( struct nes_core* );

void nes_vt369_run_until( struct nes_core*, nes_time_t );

/* When pictures become of another kind, once what is before was drawn */
void nes_vt369_change_pictures( struct nes_core* );

/* As those of Nes_Vt.h, for the new kinds of pictures */
void nes_vt369_draw_scanlines( struct nes_ppu*, int start, int count, int mode );
void nes_vt369_capture_palette( struct nes_ppu* );

#endif
