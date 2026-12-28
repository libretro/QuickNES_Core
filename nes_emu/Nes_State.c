/* NES state snapshots, written to and read from memory in place */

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

/* A snapshot is a group of tagged blocks: an 8-byte header (big-endian tag,
little-endian size) followed by the data. Multi-byte fields of the blocks
are little-endian. */

enum { header_size = 8 };
enum { ram_size = 0x800 };
enum { spr_ram_size = 0x100 };
enum { nametable_half = 0x800 };

/* Byte-order conversion of each block struct; nothing on little-endian */
#if RETRO_IS_BIG_ENDIAN
#define SWAP16( n ) ((void) ((n) = retro_cpu_to_le16( n )))
#define SWAP32( n ) ((void) ((n) = retro_cpu_to_le32( n )))
#else
#define SWAP16( n ) ((void) 0)
#define SWAP32( n ) ((void) 0)
#endif

#define SWAP_NES_STATE( s ) {\
	SWAP16( (s)->timestamp );\
	SWAP32( (s)->frame_count ); }

#define SWAP_CPU_STATE( s ) SWAP16( (s)->pc )

#define SWAP_PPU_STATE( s ) {\
	SWAP16( (s)->vram_addr );\
	SWAP16( (s)->vram_temp );\
	SWAP16( (s)->decay_low );\
	SWAP16( (s)->decay_high ); }

#define SWAP_APU_STATE( s ) {\
	SWAP16( (s)->apu.frame_delay );\
	SWAP16( (s)->square1.delay );\
	SWAP16( (s)->square2.delay );\
	SWAP16( (s)->triangle.delay );\
	SWAP16( (s)->noise.delay );\
	SWAP16( (s)->noise.shift_reg );\
	SWAP16( (s)->dmc.delay );\
	SWAP16( (s)->dmc.remain );\
	SWAP16( (s)->dmc.addr ); }

#define SWAP_JOYPAD_STATE( s ) {\
	SWAP32( (s)->joypad_latches [0] );\
	SWAP32( (s)->joypad_latches [1] ); }

/* Write */

/* How much of its flash ROM is kept: the PRG, but not a chip apart from it, which
is like a save. RAM before that is written with the extra RAM. */
#define FLASH_SIZE( core ) \
	((!(core)->cart->flash || (core)->cart->flash_has_ram) ? 0 :\
			(size_t) (core)->cart->flash_counts_size + (core)->cart->prg_size)

#define PUT_HEADER( p, tag, size ) {\
	retro_set_unaligned_32be( p, tag );\
	retro_set_unaligned_32le( (p) + 4, (uint32_t) (size) );\
	(p) += header_size; }

#define PUT_BLOCK( p, tag, data, size ) {\
	PUT_HEADER( p, tag, size )\
	memcpy( p, data, size );\
	(p) += (size); }

size_t nes_core_save_state( nes_core_t* core, void* out, size_t out_size )
{
	nes_ppu_t* const ppu = &core->ppu;
	nes_mapper_t* const mapper = &core->mapper;
	
	/* a fourth nametable page in use means all 4K of nametable RAM is; 512 can turn
	that off for a while, and the MMC5 has its own RAM there */
	int const mapper_code = nes_cart_mapper_code( core->cart );
	size_t const nametable_size = (ppu->nt_banks [3] == &ppu->nt_ram [0xC00] ||
			mapper_code == 512 || mapper_code == 5) ? nametable_half * 2 : nametable_half;
	size_t const chr_size = (size_t) (ppu->chr_size - ppu->chr_ram_start);
	size_t const sram_size = core->sram_present ? nes_core_sram_size : 0;
	
	size_t const flash_size = FLASH_SIZE( core );
	
	size_t const total = header_size +
			header_size + sizeof (nes_state_t) +
			header_size + sizeof (cpu_state_t) +
			header_size + sizeof (ppu_state_t) +
			header_size + sizeof (apu_state_t) +
			header_size + sizeof (joypad_state_t) +
			header_size + mapper->state_size +
			header_size + ram_size +
			header_size + spr_ram_size +
			header_size + nametable_size +
			(chr_size  ? header_size + chr_size  : 0) +
			(sram_size ? header_size + sram_size : 0) +
			(flash_size ? header_size + flash_size : 0) +
			(core->extra_ram_size ? header_size + core->extra_ram_size : 0) +
			(core->disk_sound.present ? header_size + fds_apu_state_size : 0) +
			(core->vt.late ? header_size + nes_vt369_state_size( core ) : 0) +
			header_size;
	
	uint8_t* p = (uint8_t*) out;
	
	if ( !p )
		return total;
	
	if ( out_size < total )
		return 0;
	
	PUT_HEADER( p, NES_STATE_FILE_TAG, NES_GROUP_BEGIN_SIZE )
	
	{
		nes_state_t s = core->nes;
		s.pal = (uint8_t) core->ppu.is_pal;
		if ( !s.pal )
			s.timestamp *= 5;
		SWAP_NES_STATE( &s )
		PUT_BLOCK( p, NES_STATE_TAG, &s, sizeof s )
	}
	
	{
		cpu_state_t s;
		s.pc = (uint16_t) core->cpu.r.pc;
		s.s = core->cpu.r.sp;
		s.p = core->cpu.r.status;
		s.a = core->cpu.r.a;
		s.x = core->cpu.r.x;
		s.y = core->cpu.r.y;
		s.unused [0] = 0;
		SWAP_CPU_STATE( &s );
		PUT_BLOCK( p, CPU_STATE_TAG, &s, sizeof s )
	}
	
	PUT_BLOCK( p, PPU_STATE_TAG, &ppu->st, sizeof ppu->st )
#if RETRO_IS_BIG_ENDIAN
	{
		ppu_state_t s = ppu->st;
		SWAP_PPU_STATE( &s )
		memcpy( p - sizeof s, &s, sizeof s );
	}
#endif
	
	{
		apu_state_t s;
		/* the layout has no padding, but clear it so a snapshot never
		depends on what the stack held */
		memset( &s, 0, sizeof s );
		nes_apu_save_state( &core->apu, &s );
		SWAP_APU_STATE( &s )
		PUT_BLOCK( p, APU_STATE_TAG, &s, sizeof s )
	}
	
	{
		joypad_state_t s = core->joypad;
		SWAP_JOYPAD_STATE( &s )
		PUT_BLOCK( p, JOYPAD_STATE_TAG, &s, sizeof s )
	}
	
	PUT_HEADER( p, NES_MAPPER_STATE_TAG, mapper->state_size )
	if ( mapper->save_state )
		mapper->save_state( mapper, p );
	else
		memcpy( p, mapper->state, mapper->state_size );
	p += mapper->state_size;
	
	PUT_BLOCK( p, NES_LOW_RAM_TAG, core->cpu.low_mem, ram_size )
	PUT_BLOCK( p, NES_SPR_RAM_TAG, ppu->spr_ram, spr_ram_size )
	PUT_BLOCK( p, NES_NAMETABLE_TAG, ppu->nt_ram, nametable_size )
	
	if ( chr_size )
		PUT_BLOCK( p, NES_CHR_RAM_TAG, ppu->chr_data + ppu->chr_ram_start, chr_size )
	
	if ( sram_size )
		PUT_BLOCK( p, NES_SRAM_TAG, core->sram, sram_size )
	
	if ( flash_size )
		PUT_BLOCK( p, NES_FLASH_TAG, core->cart->flash, flash_size )
	
	if ( core->extra_ram_size )
		PUT_BLOCK( p, NES_EXTRA_RAM_TAG, nes_core_extra_ram( core ), (size_t) core->extra_ram_size )
	
	if ( core->disk_sound.present )
	{
		PUT_HEADER( p, NES_DISK_SOUND_TAG, fds_apu_state_size )
		nes_fds_apu_save_state( &core->disk_sound.apu, p );
		p += fds_apu_state_size;
	}
	
	if ( core->vt.late )
		PUT_BLOCK( p, NES_LATE_CHIP_TAG, &core->vt.late->s, nes_vt369_state_size( core ) )
	
	PUT_HEADER( p, NES_GROUP_END_TAG, 0 )
	
	return total;
}

/* Read */

/* Where each block of a snapshot lies in the caller's buffer */
typedef struct state_blocks
{
	const uint8_t* nes;       size_t nes_size;
	const uint8_t* cpu;       size_t cpu_size;
	const uint8_t* ppu;       size_t ppu_size;
	const uint8_t* apu;       size_t apu_size;
	const uint8_t* joypad;    size_t joypad_size;
	const uint8_t* mapper;    size_t mapper_size;
	const uint8_t* ram;       size_t ram_size;
	const uint8_t* spr_ram;   size_t spr_ram_size;
	const uint8_t* nametable; size_t nametable_size;
	const uint8_t* chr;       size_t chr_size;
	const uint8_t* sram;      size_t sram_size;
	const uint8_t* flash;     size_t flash_size;
	const uint8_t* extra;     size_t extra_size;
	const uint8_t* late;      size_t late_size;
	const uint8_t* disk_sound; /* fds_apu_state_size of them, or NULL */
} state_blocks_t;

/* Copy a block into fixed-size memory; a short block leaves the rest zero */
#define GET_MEM( dst, dst_size, src, size ) {\
	size_t n_ = (size) < (size_t) (dst_size) ? (size) : (size_t) (dst_size);\
	memcpy( dst, src, n_ );\
	memset( (uint8_t*) (dst) + n_, 0, (size_t) (dst_size) - n_ ); }

/* Copy a block into its struct; a short block leaves the rest zero */
#define GET_STRUCT( dst, src, size ) {\
	size_t n_ = (size) < sizeof *(dst) ? (size) : sizeof *(dst);\
	memset( dst, 0, sizeof *(dst) );\
	memcpy( dst, src, n_ ); }

static nes_err_t find_blocks( state_blocks_t* b, const uint8_t* in, size_t size )
{
	size_t pos = header_size;
	int depth = 0; /* nesting inside groups this reader skips */
	
	memset( b, 0, sizeof *b );
	
	if ( size < header_size )
		return "Truncated file";
	if ( retro_get_unaligned_32le( in + 4 ) != NES_GROUP_BEGIN_SIZE )
		return "File is wrong type";
	if ( retro_get_unaligned_32be( in ) != NES_STATE_FILE_TAG )
		return "Not a state snapshot file";
	
	for ( ;; )
	{
		uint32_t tag, block_size;
		const uint8_t* data;
		
		if ( size - pos < header_size )
			return "Truncated file";
		tag = retro_get_unaligned_32be( in + pos );
		block_size = retro_get_unaligned_32le( in + pos + 4 );
		pos += header_size;
		
		if ( block_size == NES_GROUP_BEGIN_SIZE )
		{
			depth++;
			continue;
		}
		
		if ( tag == NES_GROUP_END_TAG )
		{
			if ( !depth-- )
				return 0;
			continue;
		}
		
		if ( block_size > size - pos )
			return "Truncated file";
		data = in + pos;
		pos += block_size;
		
		if ( depth )
			continue;
		
		switch ( tag )
		{
		case NES_STATE_TAG:        b->nes = data;     b->nes_size = block_size;     break;
		case CPU_STATE_TAG:        b->cpu = data;     b->cpu_size = block_size;     break;
		case PPU_STATE_TAG:        b->ppu = data;     b->ppu_size = block_size;     break;
		case APU_STATE_TAG:        b->apu = data;     b->apu_size = block_size;     break;
		case JOYPAD_STATE_TAG:     b->joypad = data;  b->joypad_size = block_size;  break;
		case NES_MAPPER_STATE_TAG: b->mapper = data;  b->mapper_size = block_size;  break;
		case NES_LOW_RAM_TAG:      b->ram = data;     b->ram_size = block_size;     break;
		case NES_SPR_RAM_TAG:      b->spr_ram = data; b->spr_ram_size = block_size; break;
		case NES_CHR_RAM_TAG:      b->chr = data;     b->chr_size = block_size;     break;
		case NES_SRAM_TAG:         b->sram = data;    b->sram_size = block_size;    break;
		case NES_FLASH_TAG:        b->flash = data;   b->flash_size = block_size;   break;
		case NES_EXTRA_RAM_TAG:    b->extra = data;   b->extra_size = block_size;   break;
		
		case NES_LATE_CHIP_TAG:    b->late = data;    b->late_size = block_size;    break;
		
		case NES_DISK_SOUND_TAG:
			if ( block_size >= fds_apu_state_size )
				b->disk_sound = data;
			break;
		
		case NES_NAMETABLE_TAG:
			/* holds either two or all four nametable pages */
			if ( block_size < nametable_half ||
					(block_size > nametable_half && block_size < nametable_half * 2) )
				return "Truncated file";
			b->nametable = data;
			b->nametable_size = block_size;
			break;
		}
	}
}

nes_err_t nes_core_check_state( const void* in, size_t size )
{
	state_blocks_t b;
	return find_blocks( &b, (const uint8_t*) in, size );
}

nes_err_t nes_core_load_state( nes_core_t* core, const void* in, size_t size )
{
	nes_ppu_t* const ppu = &core->ppu;
	state_blocks_t b;
	nes_err_t err = find_blocks( &b, (const uint8_t*) in, size );
	if ( err )
		return err;
	
	/* disable rendering */
	core->clock_ = 0;
	core->error_count = 0;
	
	if ( b.nes )
	{
		GET_STRUCT( &core->nes, b.nes, b.nes_size )
		SWAP_NES_STATE( &core->nes )
		if ( core->nes.pal != core->ppu.is_pal )
			core->nes.timestamp = 0; /* from the other kind of console */
		else if ( !core->nes.pal )
			core->nes.timestamp /= 5;
	}
	else
	{
		core->nes.frame_count = 0;
	}
	
	ppu->burst_phase = 0; /* avoids shimmer when seeking to same time over and over */
	
	if ( b.cpu )
	{
		cpu_state_t s;
		GET_STRUCT( &s, b.cpu, b.cpu_size )
		SWAP_CPU_STATE( &s );
		core->cpu.r.pc = s.pc;
		core->cpu.r.sp = s.s;
		core->cpu.r.a = s.a;
		core->cpu.r.x = s.x;
		core->cpu.r.y = s.y;
		core->cpu.r.status = s.p;
	}
	
	if ( b.joypad )
	{
		GET_STRUCT( &core->joypad, b.joypad, b.joypad_size )
		SWAP_JOYPAD_STATE( &core->joypad )
	}
	
	if ( b.apu )
	{
		apu_state_t s;
		GET_STRUCT( &s, b.apu, b.apu_size )
		SWAP_APU_STATE( &s )
		nes_apu_load_state( &core->apu, &s );
		/* prevent apu from running extra at beginning of frame */
		nes_apu_end_frame( &core->apu, -(int) core->nes.timestamp / (ppu->is_pal ? 16 : ppu_overclock) );
	}
	else
	{
		nes_apu_reset( &core->apu, ppu->is_pal, 0 );
	}
	
	/* PPU */
	nes_ppu_set_nt_banks( ppu, 0, 0, 0, 0 )
	nes_ppu_set_chr_bank( ppu, 0, 0x2000, 0 );
	
	if ( b.ppu )
	{
		GET_STRUCT( &ppu->st, b.ppu, b.ppu_size )
		SWAP_PPU_STATE( &ppu->st )
	}
	
	if ( b.spr_ram )
		GET_MEM( ppu->spr_ram, spr_ram_size, b.spr_ram, b.spr_ram_size )
	
	if ( b.nametable )
		memcpy( ppu->nt_ram, b.nametable, NES_MIN( b.nametable_size, sizeof ppu->nt_ram ) );
	
	if ( ppu->chr_is_writable && b.chr_size )
	{
		size_t const chr_size = (size_t) (ppu->chr_size - ppu->chr_ram_start);
		memcpy( ppu->chr_data + ppu->chr_ram_start, b.chr, NES_MIN( b.chr_size, chr_size ) );
		ppu->any_tiles_modified = 1;
		memset( ppu->modified_tiles, ~0, sizeof ppu->modified_tiles );
	}
	
	if ( b.ram )
		GET_MEM( core->cpu.low_mem, ram_size, b.ram, b.ram_size )
	
	core->sram_present = 0;
	if ( b.sram_size )
	{
		core->sram_present = 1;
		memcpy( core->sram, b.sram, NES_MIN( b.sram_size, sizeof core->sram ) );
	}
	
	if ( b.flash_size && b.flash_size == FLASH_SIZE( core ) )
		memcpy( core->cart->flash, b.flash, b.flash_size );
	
	if ( b.extra )
		memcpy( nes_core_extra_ram( core ), b.extra, NES_MIN( b.extra_size, (size_t) core->extra_ram_size ) );
	else if ( nes_cart_mapper_code( core->cart ) == 5 && core->extra_ram_size )
		memcpy( core->extra_ram, core->sram, nes_core_sram_size ); /* older ones only had this */
	
	if ( core->disk_sound.present )
	{
		if ( b.disk_sound )
			nes_fds_apu_load_state( &core->disk_sound.apu, b.disk_sound );
		else
			nes_fds_apu_reset( &core->disk_sound.apu );
	}
	
	if ( core->vt.late )
	{
		size_t const late_size = nes_vt369_state_size( core );
		if ( b.late )
			GET_MEM( &core->vt.late->s, late_size, b.late, b.late_size )
		else
			memset( &core->vt.late->s, 0, late_size );
		nes_vt369_state_loaded( core );
	}
	
	if ( b.mapper ) /* restore last since it might reconfigure things */
		nes_mapper_load_state( &core->mapper, b.mapper, (unsigned) b.mapper_size );
	
	return 0;
}
