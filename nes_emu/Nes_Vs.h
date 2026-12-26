/* Nintendo Vs. System: an arcade board that games were made or changed for. It
has a PPU with a palette of its own, coin slots, and eight switches. */

#ifndef NES_VS_H
#define NES_VS_H

#include "blargg_common.h"

/* PPUs. Those with other colors than the 2C03 keep games from running with the
wrong one; the 2C05s have $2000 and $2001 the other way round as well. */
enum {
	nes_vs_none, /* not a game for it */
	nes_vs_2c03,
	nes_vs_2c04_1,
	nes_vs_2c04_2,
	nes_vs_2c04_3,
	nes_vs_2c04_4,
	nes_vs_2c05_1,
	nes_vs_2c05_2,
	nes_vs_2c05_3,
	nes_vs_2c05_4,
	nes_vs_ppu_count
};

/* Chips that games check for, by the numbers they have in a NES 2.0 header */
enum { nes_vs_protected_1 = 1, nes_vs_protected_2, nes_vs_protected_3 };

typedef struct nes_vs
{
	uint8_t ppu;
	uint8_t protection;
	uint8_t reversed; /* the first player has the stick at $4017 */
	uint8_t switches; /* as they have to be for the game to work */
	uint8_t gun;      /* it has a light gun in place of the stick at $4016 */
	uint8_t dual;     /* one of those below */
} nes_vs_t;

/* A DualSystem is two of them in one cabinet, which share some RAM and can
interrupt each other. PRG has the programs of both. */
enum {
	nes_vs_single,
	nes_vs_two_screens,
	nes_vs_helper /* the second has nothing to show; it is for protection */
};

/* The bit of $4016 that says which of the two a program runs on, and the one that
is written: while it is 0 the other has an interrupt, and if the first writes it, it
is also 1 to have the RAM */
enum { nes_vs_is_second = 0x80, nes_vs_signal = 0x02 };
enum { nes_vs_ram_size = 0x800 };

/* What $4016 and $4017 have besides the sticks */
enum {
	nes_vs_service  = 0x04, /* $4016 */
	nes_vs_coin_1   = 0x20,
	nes_vs_coin_2   = 0x40
};
#define NES_VS_SWITCHES_4016( switches ) (((switches) & 0x03) << 3)
#define NES_VS_SWITCHES_4017( switches ) ((switches) & 0xFC)

/* Find out whether an iNES file is for the Vs. System, from the header and from
what is known of games. 'mapper' has header bytes 7 and 6, and is corrected for
games that are known to have the wrong ones. */
void nes_vs_identify( nes_vs_t*, uint8_t const* header, unsigned* mapper,
		uint8_t const* prg, int32_t prg_size, uint8_t const* chr, int32_t chr_size );

/* The colors of a PPU, for the 8 combinations of emphasis bits, as RGB bytes */
enum { nes_vs_palette_size = 64 * 8 * 3 };
void nes_vs_palette( int ppu, uint8_t* out );

/* What the low bits of $2002 are on a 2C05; returns which of them */
int nes_vs_signature( int ppu, int* bits );

/* Read from a chip that games check for; -1 if it isn't there. 'state' is two
bytes that it keeps. */
int nes_vs_read( int protection, uint8_t* state, unsigned addr );

#endif
