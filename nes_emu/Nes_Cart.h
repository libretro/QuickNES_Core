/* NES cartridge data (PRG, CHR, mapper) */

/* Nes_Emu 0.7.0 */

#ifndef NES_CART_H
#define NES_CART_H

#include "blargg_common.h"

typedef struct nes_cart
{
	const uint8_t* prg;
	const uint8_t* chr;
	uint8_t* owned;  /* allocation holding PRG and CHR, NULL when borrowed */
	int32_t prg_size;
	int32_t chr_size;
	unsigned mapper; /* iNES header bytes 7 and 6 */
	int32_t chr_ram_size;
	unsigned submapper; /* NES 2.0 submapper number, 0 if there is none */
} nes_cart_t;

extern const char nes_cart_not_ines_file [];

void nes_cart_init( nes_cart_t* );

/* Load iNES file image. With 'borrow' set the caller keeps 'data' alive and
unchanged for as long as the cartridge is loaded, and the cartridge reads
PRG and CHR in place whenever the image allows it; otherwise it takes a
copy. */
nes_err_t nes_cart_load_ines( nes_cart_t*, const void* data, size_t size, int borrow );

/* Free data */
void nes_cart_clear( nes_cart_t* );

/* True if data is currently loaded */
#define nes_cart_loaded( c ) ((c)->prg != NULL)

/* True if cartridge claims to have battery-backed memory */
#define nes_cart_has_battery_ram( c ) (((c)->mapper & 0x02) != 0)

/* Initial mirroring setup */
#define nes_cart_mirroring( c ) ((int) ((c)->mapper & 0x09))

/* iNES mapper code */
#define nes_cart_mapper_code( c ) \
	((int) ((((c)->mapper >> 8) & 0xf0) | (((c)->mapper >> 4) & 0x0f)))

#endif
