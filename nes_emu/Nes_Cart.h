/* NES cartridge data (PRG, CHR, mapper) */

/* Nes_Emu 0.7.0 */

#ifndef NES_CART_H
#define NES_CART_H

#include "blargg_common.h"
#include "Nes_Vs.h"

typedef struct nes_cart
{
	const uint8_t* prg;
	const uint8_t* chr;
	uint8_t* flash;  /* save memory of a cartridge that writes to its PRG, else NULL */
	int32_t flash_counts_size; /* bytes before the PRG in it */
	const uint8_t* rom_prg; /* with flash, the PRG as it came; prg is then inside flash */
	uint8_t* owned;  /* allocation holding PRG and CHR, NULL when borrowed */
	int32_t prg_size;
	int32_t chr_size;
	unsigned mapper; /* iNES header bytes 7 and 6, and above them the high bits of the number */
	int32_t chr_ram_size;
	unsigned submapper; /* NES 2.0 submapper number, 0 if there is none */
	nes_vs_t vs;
	int gun_port; /* 1 for $4016 or 2 for $4017 if the game is played with a light gun, else 0 */
	
	/* Copiers have RAM in place of ROM: 'owned' isn't NULL then, so PRG can be
	written, and what CHR there is in the file is only what's in RAM at first. */
	int32_t chr_loaded_size;
	const uint8_t* samples; /* another ROM after those, or NULL */
	int32_t samples_size;   /* a power of 2 */
	const uint8_t* trainer; /* nes_trainer_size bytes, or NULL */
	size_t flash_size;     /* of all of 'flash' */
	int flash_has_ram;     /* it is RAM, then a chip apart from PRG */
	int region;       /* of the console: one of those below */
	int region_known; /* 1 if the header says so */
	int console; /* what a NES 2.0 header says of a console on a chip, 0 if nothing */
} nes_cart_t;

/* A PAL console has a CPU that is slower to its PPU, with 16 dots in 5 cycles, and 50
lines more between pictures, before which it interrupts. The clones known as Dendy have
those lines after the picture and are else like an NTSC console. */
enum { nes_region_ntsc, nes_region_pal, nes_region_dendy };

/* submapper of 5: the RAM of its board */
enum { nes_mmc5_ram_8k, nes_mmc5_ram_16k, nes_mmc5_ram_32k, nes_mmc5_ram_64k, nes_mmc5_ram_unknown };

extern const char nes_cart_not_ines_file [];

void nes_cart_init( nes_cart_t* );

enum { nes_trainer_size = 0x200 };

/* Load iNES file image. With 'borrow' set the caller keeps 'data' alive and
unchanged for as long as the cartridge is loaded, and the cartridge reads
PRG and CHR in place whenever the image allows it; otherwise it takes a
copy. */
nes_err_t nes_cart_load_ines( nes_cart_t*, const void* data, size_t size, int borrow );

/* Leave a cartridge for a DualSystem with what is the first half's, and have
'second' be the rest, for as long as the first is loaded */
void nes_cart_split( nes_cart_t*, nes_cart_t* second );

/* Free data */
void nes_cart_clear( nes_cart_t* );

/* Flash save memory, laid out as in FCEUmm.
UNROM 512: how often each 4K sector was erased, as 32-bit little-endian
numbers, then the PRG. A sector whose number is 0 was never written and holds
what the ROM does; so does one with 0xFFFFFFFF, which is what older saves are
filled with.
GTROM: just the PRG.
COOLGIRL: the RAM, then the last part of a chip that also has the PRG. */
enum { nes_flash_sector_size = 0x1000 };
enum { nes_flash_prg_size    = 0x80000 };
enum { nes_flash_counts_size = nes_flash_prg_size / nes_flash_sector_size * 4 };

enum { nes_large_flash_ram_size    = 0x8000 };
enum { nes_large_flash_size        = 0x800000 };
enum { nes_large_flash_sector_size = 0x20000 };

/* Take the sectors that were never written from the ROM; needed after the
save memory was changed from outside */
void nes_cart_restore_flash( nes_cart_t const* );

/* Program a byte, or erase the sector if data is negative */
void nes_cart_write_flash( nes_cart_t const*, int32_t addr, int data );

/* True if data is currently loaded */
#define nes_cart_loaded( c ) ((c)->prg != NULL)

/* True if cartridge claims to have battery-backed memory */
#define nes_cart_has_battery_ram( c ) (((c)->mapper & 0x02) != 0)

/* Size of the serial EEPROM, 0 if it has none. Its contents are at the start of
save RAM. */
int nes_cart_eeprom_size( nes_cart_t const* );

/* Submapper given to a 157 whose header says that the game has no EEPROM */
enum { nes_datach_one_eeprom = 1 };

/* Whether it is what a copier has in its memory */
#define NES_CART_IS_COPIER( code ) \
	((code) == 6 || (code) == 8 || (code) == 17 || (code) == 561 || (code) == 562)

/* Whether it is for a console on a chip, which can have CHR in PRG */
#define NES_CART_IS_CONSOLE_CHIP( code ) \
	((code) == 256 || (code) == 270 || (code) == 408 || (code) == 436)

/* How much at the end of CHR RAM a battery keeps, in place of other RAM */
int nes_cart_saved_chr_size( nes_cart_t const* );

/* Initial mirroring setup */
#define nes_cart_mirroring( c ) ((int) ((c)->mapper & 0x09))

/* iNES mapper code */
#define nes_cart_mapper_code( c ) \
	((int) ((((c)->mapper >> 8) & 0xf00) | (((c)->mapper >> 8) & 0xf0) | (((c)->mapper >> 4) & 0x0f)))

#endif
