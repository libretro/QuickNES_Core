/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Cart.h"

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

const char nes_cart_not_ines_file [] = "Not an iNES file";

/* The CPU always reads the operand bytes of an instruction, which for the
last instruction of the PRG lie this far past its end. */
enum { prg_padding = 2 };

/* iNES header: signature [4], prg_count (16K banks), chr_count (8K banks),
flags (MMMM FTBV: mapper low, four-screen, trainer, battery, V mirror),
flags2 (MMMM --XX: mapper high 4 bits), zero [8] (if zero [7] is non-zero,
treat flags2 as zero) */
enum { ines_header_size = 16 };

void nes_cart_init( nes_cart_t* cart )
{
	cart->prg = NULL;
	cart->chr = NULL;
	cart->owned = NULL;
	cart->flash = NULL;
	cart->flash_counts_size = 0;
	cart->flash_size = 0;
	cart->flash_has_ram = 0;
	cart->rom_prg = NULL;
	cart->prg_size = 0;
	cart->chr_size = 0;
	cart->chr_ram_size = 0;
	cart->mapper = 0;
	cart->submapper = 0;
	memset( &cart->vs, 0, sizeof cart->vs );
	cart->gun_port = 0;
	cart->chr_loaded_size = 0;
	cart->samples = NULL;
	cart->samples_size = 0;
	cart->trainer = NULL;
}

void nes_cart_clear( nes_cart_t* cart )
{
	free( cart->owned );
	free( cart->flash );
	nes_cart_init( cart );
}

/* Size of the CHR RAM, from a NES 2.0 header or else by board */
/* NES 2.0, from 8K to 256K */
static int32_t header_chr_ram_size( uint8_t const* in )
{
	int const volatile_shift = in [11] & 0x0F;
	int const battery_shift  = in [11] >> 4;
	int const shift = (volatile_shift > battery_shift) ? volatile_shift : battery_shift;
	return (shift <= 7) ? 0x2000 : (shift >= 12) ? 0x40000 : 0x40 << shift;
}

static int32_t chr_ram_size( nes_cart_t const* cart, uint8_t const* in )
{
	int const mapper = nes_cart_mapper_code( cart );
	
	if ( mapper == 270 || mapper == 408 )
		return 0x2000;
	if ( cart->chr_size )
	{
		switch ( mapper ) /* boards with both */
		{
		case 74:
		case 191:
		case 194:
		case 252:
		case 253:
		case 544: return 0x800;
		case 192:
		case 195:
		case 165: return 0x1000;
		case 176: /* some have it, of any size */
			return ((in [7] & 0x0C) == 0x08 && in [11]) ? header_chr_ram_size( in ) : 0;
		case 52: /* and some of these, always 8K */
			return ((in [7] & 0x0C) == 0x08 && in [11]) ? 0x2000 : 0;
		case 77:  return 0x1800;
		case 119: return 0x2000;
		case 181:
		case 185: return 0x2000; /* stands in for the disabled ROM */
		case 438: return (cart->submapper == 1) ? 0x2000 : 0;
		case 262:
		case 327:
		case 353:
		case 372:
		case 393:
		case 460:
		case 512:
		case 599:
		case 616:
		case 356:
		case 392:
		case 555:
		case 410: return 0x2000; /* for one of the games */
		case 480: return (cart->submapper == 1) ? 0x2000 : 0;
		case 542: return 0x800; /* that of a nametable */
		case 351:
		case 268:
			return ((in [7] & 0x0C) == 0x08 && in [11]) ? header_chr_ram_size( in ) : 0;
		}
		return 0;
	}
	
	switch ( mapper ) /* whatever the header says */
	{
	case 6:
	case 8:
	case 17:  return 0x40000;
	case 561:
	case 562: /* as much as there is to load */
		if ( cart->chr_loaded_size )
			return cart->chr_loaded_size;
		break;
	case 168: return 0x10000;
	case 218: return 0x800; /* that of the nametables */
	}
	
	if ( (in [7] & 0x0C) == 0x08 && in [11] )
	{
		int32_t const size = header_chr_ram_size( in );
		if ( mapper == 342 && (in [11] & 0x0F) > 12 )
			return 0x80000;
		return (mapper == 342 || mapper == 176 || mapper == 268 || size <= 0x8000) ? size : 0x8000;
	}
	
	switch ( mapper )
	{
	case 342: return 0x40000;
	case 111:
	case 543:
		return 0x8000;
	case 13: return 0x4000;
	case 28:
	case 29:
	case 30:
	case 96:
	case 310: return 0x8000;
	}
	return 0x2000;
}

int nes_cart_eeprom_size( nes_cart_t const* cart )
{
	switch ( nes_cart_mapper_code( cart ) )
	{
	case 16:  return (cart->submapper == 4) ? 0 : 0x100;
	case 157: return 0x200;
	case 159: return 0x80;
	case 164: return 0x200;
	case 529: return nes_cart_has_battery_ram( cart ) ? 0x100 : 0;
	case 558: return cart->submapper ? 0x200 : 0;
	case 636: return 0x100;
	}
	return 0;
}

int nes_cart_saved_chr_size( nes_cart_t const* cart )
{
	return (nes_cart_mapper_code( cart ) == 168 && nes_cart_has_battery_ram( cart )) ? 0x8000 : 0;
}

/* Boards with a battery bit that write to their own PRG */
static nes_err_t open_flash( nes_cart_t* cart )
{
	int const mapper = nes_cart_mapper_code( cart );
	int32_t const rom_size = cart->prg_size;
	
	if ( !nes_cart_has_battery_ram( cart ) )
		return 0;
	if ( mapper == 342 )
	{
		cart->flash_size = nes_large_flash_ram_size + nes_large_flash_size;
		cart->flash = (uint8_t*) malloc( cart->flash_size + prg_padding );
		if ( !cart->flash )
			return "Out of memory";
		memset( cart->flash, 0xFF, cart->flash_size + prg_padding );
		cart->flash_has_ram = 1;
		return 0;
	}
	if ( rom_size > nes_flash_prg_size )
		return 0;
	if ( mapper != 111 && mapper != 595 && mapper != 406 && mapper != 451 && (mapper != 30 || cart->submapper == 2 || cart->submapper == 3) )
		return 0;
	
	if ( mapper != 111 )
		cart->flash_counts_size = nes_flash_counts_size;
	cart->flash_size = (size_t) cart->flash_counts_size + nes_flash_prg_size;
	cart->flash = (uint8_t*) calloc( 1, cart->flash_size + prg_padding );
	if ( !cart->flash )
		return "Out of memory";
	cart->rom_prg = cart->prg;
	cart->prg = cart->flash + cart->flash_counts_size;
	
	if ( mapper != 111 )
	{
		nes_cart_restore_flash( cart );
	}
	else
	{
		/* a smaller ROM repeats, but its copies can be written separately */
		int32_t pos;
		for ( pos = 0; pos < nes_flash_prg_size; pos += rom_size )
			memcpy( cart->flash + pos, cart->rom_prg, NES_MIN( rom_size, nes_flash_prg_size - pos ) );
		cart->prg_size = nes_flash_prg_size;
	}
	return 0;
}

/* Whether a game is one of those with a light gun, by the CRC of PRG and CHR.
A NES 2.0 header has it. */
static int has_gun( nes_cart_t const* cart, uint8_t const* header )
{
	static uint32_t const games [] = {
		0xD26EFD78,
		0x19B0A9F1, 0x23D17F5E, 0x24598791, 0x2A6559A1,
		0x3E58A87E, 0x4318A2F8, 0x4E959173, 0x5112DC21,
		0x5EE6008E, 0x74BEA652, 0x851EB9BE, 0xB8B9ACA3,
		0xBEB8AB01, 0xDE8FD935, 0xEDC3662B, 0xFF24D794
	};
	uint32_t table [256];
	uint32_t crc = 0xFFFFFFFF;
	unsigned i;
	int part;
	if ( (header [7] & 0x0C) == 0x08 && header [15] )
		return header [15] == 0x08 || header [15] == 0x2A;
	
	for ( i = 0; i < 256; i++ )
	{
		uint32_t n = i;
		int bit;
		for ( bit = 0; bit < 8; bit++ )
			n = n >> 1 ^ (0xEDB88320 & (0 - (n & 1)));
		table [i] = n;
	}
	for ( part = 0; part < 2; part++ )
	{
		uint8_t const* p = part ? cart->chr : cart->prg;
		int32_t n = part ? cart->chr_size : cart->prg_size;
		while ( n-- )
			crc = crc >> 8 ^ table [(crc ^ *p++) & 0xFF];
	}
	for ( i = 0; i < sizeof games / sizeof games [0]; i++ )
		if ( games [i] == ~crc )
			return 1;
	return 0;
}

nes_err_t nes_cart_load_ines( nes_cart_t* cart, const void* data, size_t size, int borrow )
{
	const uint8_t* in = (const uint8_t*) data;
	size_t pos = ines_header_size;
	size_t prg_size, chr_size;
	size_t odd_size = 0;
	size_t samples_size = 0;
	unsigned flags, flags2;
	int is_copier, is_twice;
	
	nes_cart_clear( cart );
	
	if ( size < ines_header_size )
		return "Truncated file";
	
	if ( 0 != memcmp( in, "NES\x1A", 4 ) )
		return nes_cart_not_ines_file;
	
	flags  = in [6];
	flags2 = in [7];
	prg_size = in [4];
	chr_size = in [5];
	if ( (flags2 & 0x0C) == 0x08 )
	{
		/* NES 2.0: bytes 8 to 15 are part of the format, and byte 15 names
		the default input device, so it says nothing about the mapper
		number. Byte 8 holds the mapper number's bits above 7, and byte 9
		the bits above 7 of the two bank counts; a count of 0xF00 and up has
		a size as an exponent and a multiplier, which only a PRG of 40K comes
		in here. */
		int const is_40k = (in [9] & 0x0F) == 0x0F && in [4] == (13 << 2 | 2);
		if ( ((in [9] & 0x0F) == 0x0F && !is_40k) || (in [9] & 0xF0) == 0xF0 )
			return "Unsupported mapper";
		if ( is_40k )
			odd_size = 0xA000;
		prg_size |= (in [9] & 0x0F) << 8;
		chr_size |= (in [9] & 0xF0) << 4;
	}
	else if ( in [15] ) /* handle header defaced by a ROM tool's signature */
	{
		flags2 = 0;
	}
	
	if ( flags & 0x04 )
		pos += nes_trainer_size;
	
	prg_size *= 16 * 1024;
	if ( odd_size )
		prg_size = odd_size;
	chr_size *= 8 * 1024;
	if ( !prg_size )
		return nes_cart_not_ines_file;
	if ( pos > size || prg_size + chr_size > size - pos )
		return "Truncated file";
	
	cart->mapper = flags2 * 0x100 + flags;
	if ( (flags2 & 0x0C) == 0x08 )
		cart->mapper |= (in [8] & 0x0Fu) << 16;
	cart->submapper = ((flags2 & 0x0C) == 0x08) ? in [8] >> 4 : 0;
	cart->region       = nes_region_ntsc;
	cart->region_known = 0;
	if ( (flags2 & 0x0C) == 0x08 )
	{
		int const timing = in [12] & 3;
		cart->region       = (timing == 1) ? nes_region_pal : (timing == 3) ? nes_region_dendy : nes_region_ntsc;
		cart->region_known = 1;
	}
	cart->console   = ((flags2 & 0x0F) == 0x0B) ? in [13] & 0x0F : 0;
	
	if ( nes_cart_mapper_code( cart ) == 413 && size - pos > prg_size + chr_size )
	{
		size_t const rest = size - pos - prg_size - chr_size;
		for ( samples_size = 1; samples_size <= rest / 2 && samples_size < 0x1000000; )
			samples_size *= 2;
	}
	
	/* bits for a game to ask for */
	if ( nes_cart_mapper_code( cart ) == 408 && (flags2 & 0x0C) == 0x08 && (in [14] & 3) &&
			size - pos - prg_size - chr_size >= 0x100 )
		samples_size = 0x100;
	
	/* that of a microcontroller */
	if ( nes_cart_mapper_code( cart ) == 355 && (flags2 & 0x0C) == 0x08 && (in [14] & 3) &&
			size - pos - prg_size - chr_size >= 0x400 )
		samples_size = 0x400;
	
	/* the ROM in a VT369 */
	if ( cart->console == 10 && (in [14] & 3) && nes_cart_mapper_code( cart ) != 408 &&
			size - pos - prg_size - chr_size >= 0x1000 )
		samples_size = 0x1000;
	
	/* a program that is loaded before the game */
	if ( nes_cart_mapper_code( cart ) == 561 || nes_cart_mapper_code( cart ) == 562 )
		samples_size = NES_MIN( size - pos - prg_size - chr_size, 0x2004 );
	
	is_copier = NES_CART_IS_COPIER( nes_cart_mapper_code( cart ) );
	is_twice  = nes_cart_mapper_code( cart ) == 269 && !chr_size;
	/* 351 can run its CHR, so that needs padding as well */
	if ( borrow && !is_copier && !is_twice && nes_cart_mapper_code( cart ) != 351 &&
			size - pos - prg_size >= prg_padding )
	{
		/* enough of the image follows the PRG to stand in for its padding */
		cart->prg = in + pos;
		cart->chr = in + pos + prg_size;
		cart->samples = in + pos + prg_size + chr_size;
	}
	else
	{
		/* 561 has as much again of nothing after 128K in one mode */
		size_t const loaded = prg_size;
		uint8_t* p;
		if ( nes_cart_mapper_code( cart ) == 561 && cart->submapper == 3 && prg_size == 0x20000 )
			prg_size *= 2;
		p = (uint8_t*) malloc( prg_size * (is_twice + 1) + prg_padding + chr_size + samples_size + nes_trainer_size );
		if ( !p )
			return "Out of memory";
		memcpy( p, in + pos, loaded );
		memset( p + loaded, 0xFF, prg_size - loaded );
		memset( p + prg_size, 0, prg_padding );
		memcpy( p + prg_size + prg_padding, in + pos + loaded, chr_size + samples_size );
		memset( p + prg_size * (is_twice + 1) + prg_padding + chr_size + samples_size, 0, nes_trainer_size );
		cart->owned = p;
		cart->prg = p;
		cart->chr = p + prg_size + prg_padding;
		cart->samples = cart->chr + chr_size;
		if ( flags & 0x04 )
		{
			p += prg_size * (is_twice + 1) + prg_padding + chr_size + samples_size;
			memcpy( p, in + pos - nes_trainer_size, nes_trainer_size );
			cart->trainer = p;
		}
	}
	if ( is_twice )
	{
		/* its CHR is the PRG, with other data lines */
		uint8_t* const chr = cart->owned + prg_size + prg_padding;
		size_t i;
		for ( i = 0; i < prg_size; i++ )
		{
			int const n = cart->prg [i];
			chr [i] = (uint8_t) ((n & 0x84) | (n << 6 & 0x40) | (n << 3 & 0x10) | (n >> 3 & 3) |
					(n >> 2 & 8) | (n >> 1 & 0x20));
		}
		cart->chr = chr;
		chr_size  = prg_size;
	}
	cart->prg_size = (int32_t) prg_size;
	cart->chr_size = (int32_t) chr_size;
	cart->samples_size = (int32_t) samples_size;
	if ( is_copier )
	{
		cart->chr_loaded_size = cart->chr_size;
		cart->chr_size = 0;
		if ( (flags2 & 0x0C) != 0x08 )
			cart->submapper = (nes_cart_mapper_code( cart ) == 6);
	}
	
	if ( flags2 ) /* not if it was garbage */
		nes_vs_identify( &cart->vs, in, &cart->mapper, cart->prg, cart->prg_size, cart->chr, cart->chr_size );
	
	cart->gun_port = cart->vs.ppu ? cart->vs.gun : has_gun( cart, in ) * 2;
	
	if ( (flags2 & 0x0C) == 0x08 && nes_cart_mapper_code( cart ) == 157 )
		cart->submapper = (in [10] & 0xF0) ? 0 : nes_datach_one_eeprom;
	
	/* 5 has up to 64K of RAM. Games with more than 8K have a battery, but an iNES header
	doesn't say how much. */
	if ( nes_cart_mapper_code( cart ) == 5 )
	{
		int32_t const banks = (((in [10] & 0x0F) ? 64L << (in [10] & 0x0F) : 0) +
				((in [10] >> 4) ? 64L << (in [10] >> 4) : 0)) >> 13;
		if ( (flags2 & 0x0C) != 0x08 )
			cart->submapper = nes_cart_has_battery_ram( cart ) ? nes_mmc5_ram_unknown : nes_mmc5_ram_8k;
		else
			cart->submapper = (banks < 2) ? nes_mmc5_ram_8k : (banks < 4) ? nes_mmc5_ram_16k :
					(banks < 8) ? nes_mmc5_ram_32k : nes_mmc5_ram_64k;
	}
	
	/* 523 is one of 176's */
	if ( nes_cart_mapper_code( cart ) == 523 )
		cart->submapper = 1;
	
	/* 529 has an EEPROM if there is something to save */
	if ( nes_cart_mapper_code( cart ) == 529 )
		cart->mapper = (cart->mapper & ~2u) | ((in [10] & 0xF0) ? 2 : 0);
	
	/* 558 can have an EEPROM and RAM */
	if ( nes_cart_mapper_code( cart ) == 558 )
		cart->submapper = (in [10] >> 4 == 3);
	
	/* 191 has a register if there is CHR ROM for it to select */
	if ( (flags2 & 0x0C) != 0x08 && nes_cart_mapper_code( cart ) == 191 )
		cart->submapper = (cart->chr_size > 0x20000);
	
	/* 83 has variants for more of either */
	if ( (flags2 & 0x0C) != 0x08 && nes_cart_mapper_code( cart ) == 83 )
		cart->submapper = (chr_size == 0x80000) ? 1 : (prg_size == 0x100000) ? 2 : (prg_size == 0x80000) ? 3 : 0;
	
	/* 176 is one of several boards. Those with a battery are 2, and just some
	sizes are 0. */
	if ( (flags2 & 0x0C) != 0x08 && nes_cart_mapper_code( cart ) == 176 )
	{
		cart->submapper = 1;
		if ( nes_cart_has_battery_ram( cart ) )
			cart->submapper = 2;
		else if ( (prg_size == 0x200000 && (chr_size == 0 || chr_size >= 0x80000)) ||
				(prg_size == 0x100000 && chr_size == 0x80000) )
			cart->submapper = 0;
	}
	
	/* consoles on a chip have one ROM for both */
	if ( !cart->chr_size && NES_CART_IS_CONSOLE_CHIP( nes_cart_mapper_code( cart ) ) )
	{
		cart->chr      = cart->prg;
		cart->chr_size = cart->prg_size;
	}
	
	cart->chr_ram_size = chr_ram_size( cart, in );
	
	return open_flash( cart );
}

void nes_cart_split( nes_cart_t* cart, nes_cart_t* second )
{
	int32_t const first_size = (cart->vs.dual == nes_vs_helper) ? 0x8000 : cart->prg_size / 2;
	*second = *cart;
	second->owned    = NULL;
	second->prg      = cart->prg + first_size;
	second->prg_size = cart->prg_size - first_size;
	if ( cart->vs.dual == nes_vs_helper )
		second->prg_size = 0x2000;
	cart->prg_size   = first_size;
	if ( cart->chr_size > 0x4000 )
	{
		cart->chr_size  /= 2;
		second->chr_size = cart->chr_size;
		second->chr      = cart->chr + cart->chr_size;
	}
}

void nes_cart_restore_flash( nes_cart_t const* cart )
{
	int32_t pos;
	if ( !cart->flash_counts_size )
		return;
	for ( pos = 0; pos < cart->prg_size; pos += nes_flash_sector_size )
	{
		uint8_t* const count = cart->flash + pos / nes_flash_sector_size * 4;
		uint32_t const n = retro_get_unaligned_32le( count );
		if ( n == 0 || n == 0xFFFFFFFF )
		{
			retro_set_unaligned_32le( count, 0 );
			memcpy( cart->flash + nes_flash_counts_size + pos, cart->rom_prg + pos, nes_flash_sector_size );
		}
	}
}

void nes_cart_write_flash( nes_cart_t const* cart, int32_t addr, int data )
{
	uint8_t* const byte = cart->flash + cart->flash_counts_size + addr;
	
	if ( data < 0 )
		memset( byte - addr % nes_flash_sector_size, 0xFF, nes_flash_sector_size );
	else
		*byte &= data; /* only erasing sets bits */
	
	if ( cart->flash_counts_size )
	{
		uint8_t* const count = cart->flash + addr / nes_flash_sector_size * 4;
		uint32_t n = retro_get_unaligned_32le( count );
		if ( data < 0 )
			n++;
		if ( n == 0 || n == 0xFFFFFFFF )
			n = 1;
		retro_set_unaligned_32le( count, n );
	}
}
