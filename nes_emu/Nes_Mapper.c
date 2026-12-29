/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Mapper.h"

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

/* Mappers 15, 21, 22, 23, 25, 30, 32, 33, 60, 70, 73, 75, 79, 86, 88, 89,
93, 94, 97, 113, 140, 152, 154, 180, 184, 193, 206, 207, 240, 241, 244 and
246 were added by retrowertz for the Libretro port of QuickNES. The VRC2/VRC4
general code (21, 22, 23, 25) is from FCEUX
https://sourceforge.net/p/fceultra/code/HEAD/tree/fceu/trunk/src/boards/vrc2and4.cpp
with the IRQ portion from the existing VRC6/VRC7 by Shay Green. Those
mappers carry this notice:

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA */

/* Services provided for mappers */

#define NO_IRQ NES_MAPPER_NO_IRQ

/* Register state data to automatically save and load. */
#define REGISTER_STATE( m, p, s ) ((void) ((m)->state = (p), (m)->state_size = (s)))

/* Enable 8K of RAM at 0x6000-0x7FFF, optionally read-only. */
#define ENABLE_SRAM( m, enabled, read_only ) \
	nes_core_enable_sram( (m)->emu, enabled, read_only )

/* Cause CPU writes within given address range to call mapper's
write_intercepted function. Might map a larger address range, which the
mapper must ignore. The range 0x8000-0xffff always goes to the mapper. */
#define INTERCEPT_WRITES( m, addr, size ) \
	nes_core_add_mapper_intercept( (m)->emu, addr, size, 0, 1 )

/* Cause CPU reads within given address range to call mapper's read
function. CPU opcode/operand reads and low-memory reads always go directly
to memory and cannot be intercepted. */
#define INTERCEPT_READS( m, addr, size ) \
	nes_core_add_mapper_intercept( (m)->emu, addr, size, 1, 0 )

/* Have intercepted reads above $8000 come to read as well. Only data does:
opcodes and operands are still taken from memory. */
#define WATCH_PRG( m ) ((void) (\
	(m)->emu->cpu.io_size   = 0x10000 - 0x2000,\
	(m)->emu->lrom_readable = 0x10000))

/* Must be called when next_irq's return value is earlier than previous, so
the current CPU run can be stopped earlier. */
#define IRQ_CHANGED( m ) nes_core_irq_changed( (m)->emu )

/* True if PPU rendering is enabled. Some mappers watch PPU memory accesses
to determine when scanlines occur, and can only do this when rendering is
enabled. */
#define PPU_ENABLED( m ) (((m)->emu->ppu.st.w2001 & 0x18) != 0)

/* Handle data written to mapper that doesn't handle bus conflict arising
due to PRG also reading data. */
#define HANDLE_BUS_CONFLICT( addr, data ) (data)

/* Map 'size' bytes from 'PRG + bank * size' to CPU address space starting
at 'addr'. A bank past the end of PRG wraps around. */
static void set_prg_bank( nes_mapper_t* m, nes_addr_t addr, int bs, int bank )
{
	nes_cpu_t* const cpu = &m->emu->cpu;
	uint8_t const* const prg = m->cart->prg;
	int32_t const prg_size = m->cart->prg_size;
	int const bank_size = 1 << bs;
	int const bank_count = prg_size >> bs;
	
	if ( bank_count )
	{
		if ( bank < 0 )
			bank += bank_count;
		
		if ( bank >= bank_count )
			bank %= bank_count;
		
		if ( bank < 0 )
		{
			bank %= bank_count;
			if ( bank < 0 )
				bank += bank_count;
		}
		
		nes_cpu_map_code( cpu, addr, bank_size, prg + ((int32_t) bank << bs) );
	}
	else
	{
		/* PRG is smaller than the bank, so mirror it to fill the range */
		int32_t offset;
		for ( offset = 0; offset < bank_size; offset += nes_cpu_page_size )
			nes_cpu_map_code( cpu, addr + offset, nes_cpu_page_size, prg + offset % prg_size );
	}
	
	if ( (unsigned) (addr - 0x6000) < 0x2000 )
		nes_core_enable_prg_6000( m->emu );
}

/* Map 'size' bytes from 'CHR + bank * size' to PPU address space starting at 'addr' */
static void set_chr_bank( nes_mapper_t* m, nes_addr_t addr, int bs, int bank )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	nes_ppu_set_chr_bank( ppu, addr, 1 << bs, (int32_t) bank << bs );
}

static void set_chr_bank_ex( nes_mapper_t* m, nes_addr_t addr, int bs, int bank )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	nes_ppu_set_chr_bank_ex( ppu, addr, 1 << bs, (int32_t) bank << bs );
}

/* Set PPU mirroring. All mappings implemented using mirror_manual. */
static void mirror_manual( nes_mapper_t* m, int page0, int page1, int page2, int page3 )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	nes_ppu_render_bg_until( ppu, nes_core_clock( m->emu ) )
	/* the pages can come straight out of a loaded state */
	nes_ppu_set_nt_banks( ppu, page0 & 3, page1 & 3, page2 & 3, page3 & 3 )
}

/* Use a 1K page of CHR for the nametable at $2000 + page * $400; page is 0 to 7 */
static void set_nt_chr( nes_mapper_t* m, int page, int bank )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	nes_ppu_render_bg_until( ppu, nes_core_clock( m->emu ) )
	nes_ppu_set_nt_chr( ppu, page, (int32_t) bank * 0x400 );
}

/* Have the row of the nametable select which tiles are shown */
static void set_tiles_by_row( nes_mapper_t* m, int mode )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	if ( ppu->tiles_by_row != mode )
	{
		nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
		ppu->tiles_by_row = mode;
	}
}

#define mirror_horiz_page( m, p ) mirror_manual( m, p, p, (p) ^ 1, (p) ^ 1 )
#define mirror_vert_page( m, p )  mirror_manual( m, p, (p) ^ 1, p, (p) ^ 1 )
#define mirror_horiz( m )         mirror_manual( m, 0, 0, 1, 1 )
#define mirror_vert( m )          mirror_manual( m, 0, 1, 0, 1 )
#define mirror_single( m, p )     mirror_manual( m, p, p, p, p )
#define mirror_full( m )          mirror_manual( m, 0, 1, 2, 3 )

static void protect_chr_ram( nes_mapper_t* m, int b )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	ppu->chr_write_start = b ? 0x7FFFFFFF : ppu->chr_ram_start;
}

/* Sets mirroring, maps first 8K CHR in, first and last 16K of PRG,
intercepts writes to upper half of memory, and clears registered state. */
static void default_mapping( nes_mapper_t* m )
{
	int mirroring = nes_cart_mirroring( m->cart );
	if ( mirroring & 8 )
		mirror_full( m );
	else if ( mirroring & 1 )
		mirror_vert( m );
	else
		mirror_horiz( m );
	
	set_chr_bank( m, 0, bank_8k, 0 );
	
	set_prg_bank( m, 0x8000, bank_16k, 0 );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	
	INTERCEPT_WRITES( m, 0x8000, 0x8000 );
	
	m->emu->cpu.io_size         = nes_cpu_io_size;
	m->emu->ppu.tiles_by_row    = 0;
	m->emu->ppu.chr_write_start = m->emu->ppu.chr_ram_start;
}

static void default_reset_state( nes_mapper_t* m )
{
	default_mapping( m );
	memset( m->state, 0, m->state_size );
}

void nes_mapper_reset( nes_mapper_t* m, int full_reset )
{
	/* one kind of 116 goes to its next game; the first takes two numbers */
	int const mapper = nes_cart_mapper_code( m->cart );
	int const games  = m->cart->prg_size / 0x20000;
	int game = (mapper == 116 && m->cart->submapper == 3 && !full_reset) ? m->u.mmc3.outer [3] + 1 : 0;
	if ( game == 1 )
		game = 2;
	if ( game >= games )
		game = 0;
	
	/* loading a state doesn't come here, so what reset_state has set stays */
	m->emu->extra_ram_size      = 0;
	m->emu->ppu.chr_rom_written = NULL;
	m->emu->ppu.vram_addressed  = NULL;
	
	m->full_reset = full_reset;
	default_reset_state( m );
	if ( m->reset_state )
		m->reset_state( m );
	if ( game )
		m->u.mmc3.outer [3] = (uint8_t) game;
	if ( m->apply_mapping )
		m->apply_mapping( m );
}

static void default_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	memset( m->state, 0, m->state_size );
	if ( size > m->state_size )
		size = m->state_size;
	memcpy( m->state, data, size );
	if ( m->apply_mapping )
		m->apply_mapping( m );
}

void nes_mapper_load_state( nes_mapper_t* m, const void* data, unsigned size )
{
	default_reset_state( m );
	if ( m->read_state )
		m->read_state( m, data, size );
	else
		default_read_state( m, data, size );
	if ( m->apply_mapping )
		m->apply_mapping( m );
	if ( m->state_loaded )
		m->state_loaded( m );
}

/* Snapshots store 16-bit fields little-endian. These convert a field of a
snapshot written to 'out' in host order, and a field of state read in file
order; both do nothing on a little-endian host. */
#if RETRO_IS_BIG_ENDIAN
#define STATE_OUT_LE16( out, type, field ) \
	retro_bswap16_buffer( (uint8_t*) (out) + offsetof( type, field ), sizeof ((type*) 0)->field )
#define STATE_IN_LE16( field ) \
	retro_bswap16_buffer( &(field), sizeof (field) )
#define STATE_OUT_LE32( out, type, field ) \
	retro_bswap32_buffer( (uint8_t*) (out) + offsetof( type, field ), sizeof ((type*) 0)->field )
#define STATE_IN_LE32( field ) \
	retro_bswap32_buffer( &(field), sizeof (field) )
#else
#define STATE_OUT_LE16( out, type, field ) ((void) 0)
#define STATE_IN_LE16( field ) ((void) 0)
#define STATE_OUT_LE32( out, type, field ) ((void) 0)
#define STATE_IN_LE32( field ) ((void) 0)
#endif

/* NROM */

static void mapper000_init( nes_mapper_t* m )
{
	(void) m;
}

/* MMC1 */

static void mmc1_register_changed( nes_mapper_t* m, int reg )
{
	mmc1_state_t* const s = &m->u.mmc1;
	int bank;
	
	/* Mirroring */
	if ( reg == 0 )
	{
		int mode = s->regs [0] & 3;
		if ( mode < 2 )
			mirror_single( m, mode & 1 );
		else if ( mode == 2 )
			mirror_vert( m );
		else
			mirror_horiz( m );
	}
	
	/* CHR */
	if ( reg < 3 && m->cart->chr_size > 0 )
	{
		if ( s->regs [0] & 0x10 )
		{
			set_chr_bank( m, 0x0000, bank_4k, s->regs [1] );
			set_chr_bank( m, 0x1000, bank_4k, s->regs [2] );
		}
		else
		{
			set_chr_bank( m, 0, bank_8k, s->regs [1] >> 1 );
		}
	}
	
	/* PRG */
	bank = (s->regs [1] & 0x10) | (s->regs [3] & 0x0f);
	if ( !(s->regs [0] & 0x08) )
	{
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	}
	else if ( s->regs [0] & 0x04 )
	{
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, bank | 0x0f );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, bank & ~0x0f );
		set_prg_bank( m, 0xC000, bank_16k, bank );
	}
}

static void mmc1_reset_state( nes_mapper_t* m )
{
	mmc1_state_t* const s = &m->u.mmc1;
	s->regs [0] = 0x0f;
	s->regs [1] = 0x00;
	s->regs [2] = 0x01;
	s->regs [3] = 0x00;
}

static void mmc1_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 ); /* early MMC1 always had SRAM enabled */
	mmc1_register_changed( m, 0 );
}

static void mmc1_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc1_state_t* const s = &m->u.mmc1;
	(void) time;
	if ( !(data & 0x80) )
	{
		s->buf |= (data & 1) << (s->bit & 7); /* a loaded state can hold any count */
		s->bit++;
		
		if ( s->bit >= 5 )
		{
			int reg = addr >> 13 & 3;
			s->regs [reg] = s->buf & 0x1f;
			
			s->bit = 0;
			s->buf = 0;
			
			mmc1_register_changed( m, reg );
		}
	}
	else
	{
		s->bit = 0;
		s->buf = 0;
		s->regs [0] |= 0x0c;
		mmc1_register_changed( m, 0 );
	}
}

static void mapper001_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.mmc1, sizeof m->u.mmc1 );
	m->reset_state   = mmc1_reset_state;
	m->apply_mapping = mmc1_apply_mapping;
	m->write         = mmc1_write;
}

/* UNROM */

static void mapper002_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 ); /* at least one UNROM game needs sram (Bomberman 2) */
	set_prg_bank( m, 0x8000, bank_16k, m->u.bank );
}

static void mapper002_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) HANDLE_BUS_CONFLICT( addr, data );
	set_prg_bank( m, 0x8000, bank_16k, m->u.bank );
}

static void mapper002_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper002_apply_mapping;
	m->write         = mapper002_write;
}

/* CNROM */

static void mapper003_apply_mapping( nes_mapper_t* m )
{
	set_chr_bank( m, 0, bank_8k, m->u.bank & 7 );
}

static void mapper003_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) HANDLE_BUS_CONFLICT( addr, data );
	set_chr_bank( m, 0, bank_8k, m->u.bank & 7 );
}

static void mapper003_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper003_apply_mapping;
	m->write         = mapper003_write;
}

/* MMC3 */

/* 264 or less breaks Gargoyle's Quest II
   267 or less breaks Magician */
enum { mmc3_irq_fine_tune = 268 };
#define PPU_DOTS( m, t )     NES_PPU_DOTS( &(m)->emu->ppu, t )
#define DOTS_TIME( m, dots ) NES_PPU_DOTS_TIME( &(m)->emu->ppu, dots )
enum { mmc3_first_scanline = 20 * nes_ppu_scanline_len + mmc3_irq_fine_tune };
enum { mmc3_last_scanline = mmc3_first_scanline + 240 * nes_ppu_scanline_len };

static void mmc3_write( nes_mapper_t*, nes_time_t, nes_addr_t, int );

static void mmc3_reset_state( nes_mapper_t* m )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	memcpy( s->s.banks, "\0\2\4\5\6\7\0\1", sizeof s->s.banks );
	
	s->counter_just_clocked = 0;
	s->next_time = 0;
	s->s.mirror = 1;
	s->s.sram_mode = 0x80; /* readable and writable until $A001 says otherwise */
	
	/* Cart specified vertical mirroring */
	if ( nes_cart_mirroring( m->cart ) & 1 )
		s->s.mirror = 0;
}

static void mmc3_update_chr_banks( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int chr_xor = (s->mode >> 7 & 1) * 0x1000;
	set_chr_bank( m, 0x0000 ^ chr_xor, bank_2k, s->banks [0] >> 1 );
	set_chr_bank( m, 0x0800 ^ chr_xor, bank_2k, s->banks [1] >> 1 );
	set_chr_bank( m, 0x1000 ^ chr_xor, bank_1k, s->banks [2] );
	set_chr_bank( m, 0x1400 ^ chr_xor, bank_1k, s->banks [3] );
	set_chr_bank( m, 0x1800 ^ chr_xor, bank_1k, s->banks [4] );
	set_chr_bank( m, 0x1c00 ^ chr_xor, bank_1k, s->banks [5] );
}

static void mmc3_update_prg_banks( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	nes_addr_t addr = 0x8000 + 0x4000 * (s->mode >> 6 & 1);
	set_prg_bank( m, 0xA000, bank_8k, s->banks [7] );
	set_prg_bank( m, addr, bank_8k, s->banks [6] );
	set_prg_bank( m, addr ^ 0x4000, bank_8k, last_bank - 1 );
}

static void mmc3_apply_mapping( nes_mapper_t* m )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	mmc3_write( m, 0, 0xA000, s->s.mirror );
	mmc3_write( m, 0, 0xA001, s->s.sram_mode );
	mmc3_update_chr_banks( m );
	mmc3_update_prg_banks( m );
	s->next_time = mmc3_first_scanline;
}

#define MMC3_CLOCK_COUNTER( s ) {\
	if ( (s)->counter_just_clocked )\
		(s)->counter_just_clocked--;\
	if ( !(s)->s.irq_ctr-- )\
		(s)->s.irq_ctr = (s)->s.irq_latch;\
	if ( (s)->s.irq_ctr == 0 )\
		(s)->s.irq_flag = (s)->s.irq_enabled; }

/* The MMC6 and NEC's MMC3 don't interrupt again when a counter that got to 0 is
reloaded with 0, unless that was asked for with $C001. Then irq_enabled has this bit. */
enum { mmc3_reload = 2 };

static void mmc3_clock_old( mmc3_mapper_t* s )
{
	int const had = s->s.irq_ctr | (s->s.irq_enabled & mmc3_reload);
	s->s.irq_ctr = s->s.irq_ctr ? s->s.irq_ctr - 1 : s->s.irq_latch;
	s->s.irq_enabled &= 1;
	if ( had && !s->s.irq_ctr )
		s->s.irq_flag = s->s.irq_enabled;
}

static void mmc3_a12_clocked( nes_mapper_t* m )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	if ( s->old_irq )
		mmc3_clock_old( s );
	else
		MMC3_CLOCK_COUNTER( s )
	if ( s->s.irq_enabled )
		IRQ_CHANGED( m );
}

static void mmc3_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	
	/* The MMC3 IRQ counter is clocked by rising edges on PPU A12. During
	normal rendering, A12 transitions once per scanline IFF the background
	and sprite pattern tables are in different halves of CHR (controlled by
	PPUCTRL bits 3-4). If both use the same pattern table half, A12 doesn't
	transition during visible rendering and the IRQ counter doesn't clock.
	
	8x16 sprite mode (PPUCTRL bit 5) uses per-tile pattern table selection so
	A12 may still transition regardless of bits 3-4; in that mode the
	per-scanline clocking is conservatively kept. */
	int const ctrl               = m->emu->ppu.st.w2000;
	int const sprite_8x16        = (ctrl & 0x20) != 0;
	int const same_pattern_table = ((ctrl & 0x18) == 0x00) || ((ctrl & 0x18) == 0x18);
	int const clock_per_scanline = PPU_ENABLED( m ) && (!same_pattern_table || sprite_8x16);
	
	if ( s->next_time < 0 )
		s->next_time = 0;
	
	end_time = PPU_DOTS( m, end_time );
	if ( s->old_irq )
	{
		for ( ; s->next_time < end_time && s->next_time <= mmc3_last_scanline; s->next_time += nes_ppu_scanline_len )
			if ( clock_per_scanline )
				mmc3_clock_old( s );
		return;
	}
	
	while ( s->next_time < end_time && s->next_time <= mmc3_last_scanline )
	{
		if ( clock_per_scanline )
			MMC3_CLOCK_COUNTER( s )
		s->next_time += nes_ppu_scanline_len;
	}
}

static void mmc3_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	mmc3_run_until( m, end_time );
	m->u.mmc3.next_time = mmc3_first_scanline;
}

static nes_time_t mmc3_next_irq( nes_mapper_t* m, nes_time_t present )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	int remain;
	int32_t time;
	
	mmc3_run_until( m, present );
	
	if ( !(s->s.irq_enabled & 1) )
		return NO_IRQ;
	
	if ( s->s.irq_flag )
		return 0;
	
	if ( !PPU_ENABLED( m ) )
		return NO_IRQ;
	
	remain = s->s.irq_ctr - 1;
	if ( remain < 0 )
	{
		remain = s->s.irq_latch;
		if ( !remain && s->old_irq && !(s->s.irq_enabled & mmc3_reload) )
			return NO_IRQ;
	}
	
	time = remain * 341 + s->next_time;
	if ( time > mmc3_last_scanline )
		return NO_IRQ;
	
	return DOTS_TIME( m, time ) + 1;
}

static void mmc3_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_mapper_t* const s = &m->u.mmc3;
	switch ( addr & 0xE001 )
	{
	case 0x8000: {
		int changed = s->s.mode ^ data;
		s->s.mode = (uint8_t) data;
		/* avoid unnecessary bank updates */
		if ( changed & 0x80 )
			mmc3_update_chr_banks( m );
		if ( changed & 0x40 )
			mmc3_update_prg_banks( m );
		break;
	}
	
	case 0x8001: {
		int bank = s->s.mode & 7;
		s->s.banks [bank] = (uint8_t) data;
		if ( bank < 6 )
			mmc3_update_chr_banks( m );
		else
			mmc3_update_prg_banks( m );
		break;
	}
	
	case 0xA000:
		s->s.mirror = (uint8_t) data;
		if ( !(nes_cart_mirroring( m->cart ) & 0x08) )
		{
			if ( s->s.mirror & 1 )
				mirror_horiz( m );
			else
				mirror_vert( m );
		}
		break;
	
	case 0xA001:
		s->s.sram_mode = (uint8_t) data;
		
		/* Startropics 1 & 2 use MMC6 and always enable low 512 bytes of SRAM */
		if ( (data & 0x3F) == 0x30 )
			ENABLE_SRAM( m, 1, 0 );
		else
			ENABLE_SRAM( m, data & 0x80, data & 0x40 );
		break;
	
	default:
		mmc3_run_until( m, time );
		switch ( addr & 0xE001 )
		{
		case 0xC000:
			s->s.irq_latch = (uint8_t) data;
			break;
		
		case 0xC001:
			/* MMC3 IRQ counter pathological behavior triggered if
			counter_just_clocked is 1 */
			s->counter_just_clocked = 2;
			s->s.irq_ctr = 0;
			if ( s->old_irq )
				s->s.irq_enabled |= mmc3_reload;
			break;
		
		case 0xE000:
			s->s.irq_flag = 0;
			s->s.irq_enabled &= mmc3_reload;
			break;
		
		case 0xE001:
			s->s.irq_enabled |= 1;
			break;
		}
		if ( s->s.irq_enabled )
			IRQ_CHANGED( m );
		break;
	}
}

static void mapper004_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s );
	m->u.mmc3.old_irq = nes_cart_mapper_code( m->cart ) == 4 && (m->cart->submapper == 1 || m->cart->submapper == 4);
	m->reset_state   = mmc3_reset_state;
	m->apply_mapping = mmc3_apply_mapping;
	m->write         = mmc3_write;
	m->next_irq      = mmc3_next_irq;
	m->run_until     = mmc3_run_until;
	m->end_frame     = mmc3_end_frame;
	m->a12_clocked   = mmc3_a12_clocked;
}

/* MMC5

Its own 1K of RAM and a page that is all one tile can be nametables. The PPU has
room for four, of which this uses two, so they are the other two: then they are
drawn as any, and are in states.

Of samples that the chip takes from what the CPU reads, not done are those from
instructions in $8000-$BFFF. A game that means it to has its code elsewhere. */

enum { mmc5_regs_addr = 0x5100 };

/* $5102 must hold %10 and $5103 must hold %01 to allow PRG-RAM writes. */
#define MMC5_RAM_WRITE_PROTECTED( s ) \
	(!((s)->s.ram_protect1 == 2 && (s)->s.ram_protect2 == 1))

/* The MMC5 sees a line begin at its fourth dot, by what the PPU reads */
enum { mmc5_first_scanline = 341 * 21 + 9 };

/* CPU time at which the scanline IRQ counter reaches compare scanline 'sl'.
NO_IRQ for compares that never occur within visible rendering. */
#define MMC5_IRQ_COMPARE_TIME( m, sl ) \
	(((sl) && (sl) < 240) ? DOTS_TIME( m, mmc5_first_scanline + (sl) * 341 ) : NO_IRQ)

#define MMC5_EXRAM( m )     ((m)->emu->ppu.nt_ram + 0x800)
#define MMC5_FILL_PAGE( m ) ((m)->emu->ppu.nt_ram + 0xC00)
#define MMC5_RAM_SIZE( m ) \
	((m)->cart->submapper == nes_mmc5_ram_8k ? 0 :\
	(m)->cart->submapper == nes_mmc5_ram_64k ? 0x10000 : nes_core_large_ram_size)

static void mmc5_reset_state( nes_mapper_t* m )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	int i;
	
	s->irq_time = NO_IRQ;
	s->s.prg_mode = 3;          /* power-on: four 8K banks, last fixed */
	s->s.chr_mode = 0;
	s->s.ram_protect1 = 0;
	s->s.ram_protect2 = 0;
	s->s.exram_mode = 0;
	s->s.nametable_mode = 0;
	s->s.fill_tile = 0;
	s->s.fill_attr = 0;
	s->s.chr_upper = 0;
	s->s.mul_a = s->s.mul_b = 0xff;
	s->s.irq_enabled = 0;
	s->s.irq_scanline = 0;
	s->s.second_set   = 0;
	s->s.split_mode   = 0;
	s->s.split_scroll = 0;
	s->s.split_bank   = 0;
	
	s->s.prg_banks [0] = 0;      /* $5113 */
	s->s.prg_banks [1] = 0x80;   /* $5114 (ROM) */
	s->s.prg_banks [2] = 0x80;   /* $5115 (ROM) */
	s->s.prg_banks [3] = 0x80;   /* $5116 (ROM) */
	s->s.prg_banks [4] = 0x7f;   /* $5117 (ROM, last bank) */
	
	for ( i = 0; i < 12; i++ )
	{
		s->s.chr_banks [i] = 0;
		s->s.chr_banks_hi [i] = 0;
	}
	
	memset( MMC5_EXRAM( m ), 0, 0x400 );
	nes_mmc5_apu_reset( &s->sound );
	m->emu->extra_ram_size = MMC5_RAM_SIZE( m );
	if ( MMC5_RAM_SIZE( m ) )
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void default_read_state( nes_mapper_t*, const void*, unsigned );

static void mmc5_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	default_read_state( m, data, size );
	m->u.mmc5.irq_time = MMC5_IRQ_COMPARE_TIME( m, m->u.mmc5.s.irq_scanline );
	nes_mmc5_apu_reset( &m->u.mmc5.sound );
}

static void mmc5_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_mmc5_apu_osc_output( &m->u.mmc5.sound, i, b );
}

static void mmc5_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_mmc5_apu_treble_eq( &m->u.mmc5.sound, eq );
}

/* Reads of PRG only get to the mapper while the chip takes samples from them */
#define mmc5_sync_reads( m ) \
	((void) ((m)->emu->cpu.io_size = nes_mmc5_apu_reads( &(m)->u.mmc5.sound ) ? 0xC000 - 0x2000 : nes_cpu_io_size))

static nes_time_t mmc5_next_irq( nes_mapper_t* m, nes_time_t present )
{
	if ( nes_mmc5_apu_irq( &m->u.mmc5.sound ) )
		return present;
	if ( m->u.mmc5.s.irq_enabled & 0x80 )
		return m->u.mmc5.irq_time;
	
	return NO_IRQ;
}

/* Re-arm the scanline IRQ for the next frame. The MMC5 counter runs every
frame and re-asserts at the compare scanline; a $5204 read acknowledges
(de-asserts) the current assertion but does not stop the counter. */
static void mmc5_end_frame( nes_mapper_t* m, nes_time_t length )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	nes_mmc5_apu_end_frame( &s->sound, length );
	s->irq_time = MMC5_IRQ_COMPARE_TIME( m, s->s.irq_scanline );
	m->emu->ppu.split_scroll = s->s.split_scroll;
	IRQ_CHANGED( m );
}

/* The bank of RAM that a number is for, or NULL. There are two chips, that bit 2
selects one of; the smaller ones ignore more bits. If it isn't known, the usual
numbers of both kinds are for different ones. */
static uint8_t* mmc5_ram_bank( nes_mapper_t* m, int bank )
{
	uint8_t* const ram = m->emu->extra_ram;
	int const chip = bank >> 2 & 1;
	switch ( m->cart->submapper )
	{
	case nes_mmc5_ram_16k:     return ram + chip * 0x2000;
	case nes_mmc5_ram_32k:     return chip ? NULL : ram + (bank & 3) * 0x2000L;
	case nes_mmc5_ram_64k:     return ram + (bank & 7) * 0x2000L;
	case nes_mmc5_ram_unknown: return ram + (chip ? 1 : bank & 3) * 0x2000L;
	}
	return m->emu->sram;
}

static void mmc5_map_ram( nes_mapper_t* m, nes_addr_t addr, int bank )
{
	uint8_t const* const ram = mmc5_ram_bank( m, bank );
	nes_cpu_map_code( &m->emu->cpu, addr, 0x2000, ram ? ram : m->emu->open_bus + 0x2000 );
}

/* What $5113 to $5117 say of the 8K at $6000 + slot * $2000: bit 7 is set if it's ROM */
static int mmc5_prg_bank( mmc5_state_t const* s, int slot )
{
	int const n    = slot - 1;
	int const last = s->prg_banks [4] | 0x80;
	if ( !slot )
		return s->prg_banks [0] & 7;
	switch ( s->prg_mode )
	{
	case 0: return (last & ~3) | n;
	case 1: return (n < 2) ? (s->prg_banks [2] & ~1) | n : (last & ~1) | (n & 1);
	case 2:
		if ( n < 2 )
			return (s->prg_banks [2] & ~1) | n;
		break;
	}
	return (n < 3) ? s->prg_banks [slot] : last;
}

static void mmc5_sync_prg( nes_mapper_t* m )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	int i;
	if ( MMC5_RAM_SIZE( m ) )
	{
		/* written by way of the mapper */
		nes_core_enable_prg_6000( m->emu );
		mmc5_map_ram( m, 0x6000, s->s.prg_banks [0] );
	}
	else
	{
		ENABLE_SRAM( m, 1, MMC5_RAM_WRITE_PROTECTED( s ) );
	}
	for ( i = 1; i < 5; i++ )
	{
		int const bank = mmc5_prg_bank( &s->s, i );
		if ( bank & 0x80 )
			set_prg_bank( m, 0x6000 + i * 0x2000, bank_8k, bank & 0x7F );
		else
			mmc5_map_ram( m, 0x6000 + i * 0x2000, bank );
	}
}

static void mmc5_write_ram( nes_mapper_t* m, nes_addr_t addr, int data )
{
	mmc5_mapper_t const* const s = &m->u.mmc5;
	int const bank = mmc5_prg_bank( &s->s, (addr - 0x6000) >> 13 );
	uint8_t* const ram = (bank & 0x80) ? NULL : mmc5_ram_bank( m, bank );
	if ( ram && !MMC5_RAM_WRITE_PROTECTED( s ) )
		ram [addr & 0x1FFF] = (uint8_t) data;
}

static void mmc5_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	mmc5_write_ram( m, addr, data );
}

/* CHR banking. A bank number is ten bits wide: the eight written to $5120-$512B,
with $5130 bits 0-1 above them as they were at the time of that write. Changing
$5130 afterwards moves no bank. The numbers are in units of the bank size. Of the
second set there are only 4K, which are in both pattern tables. */

static void mmc5_map_set( nes_mapper_t* m, int set, ptrdiff_t* pages )
{
	mmc5_state_t const* const s = &m->u.mmc5.s;
	int const shift = 3 - s->chr_mode; /* log2 of 1K pages in a bank */
	int const in_bank = (1 << shift) - 1;
	int i;
	for ( i = 0; i < 8; i++ )
	{
		int const reg  = set ? 8 + ((i | in_bank) & 3) : i | in_bank;
		int const bank = s->chr_banks [reg] | s->chr_banks_hi [reg] << 8;
		int32_t const page = ((int32_t) bank << shift) | (i & in_bank);
		pages [i] = page * 0x400 % m->emu->ppu.chr_size - i * 0x400;
	}
}

static void mmc5_sync_chr( nes_mapper_t* m )
{
	nes_ppu_t* const ppu = &m->emu->ppu;
	int const second = m->u.mmc5.s.second_set;
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	mmc5_map_set( m, second,  ppu->chr_pages );
	mmc5_map_set( m, !second, ppu->chr_pages_ex );
	ppu->tiles_by_row = nes_ppu_two_sets | (second ? nes_ppu_second_is_mapped : 0);
}

/* Enable ExGrafix (extended-attribute) background rendering in the PPU
when the MMC5 is in ExRAM mode 1; otherwise leave normal rendering in force. */
#define MMC5_APPLY_EXGRAFIX( m, s ) {\
	if ( (s)->s.exram_mode == 1 )\
		nes_ppu_set_exgrafix( &(m)->emu->ppu, MMC5_EXRAM( m ), (s)->s.chr_upper )\
	else\
		nes_ppu_set_exgrafix( &(m)->emu->ppu, NULL, 0 ) }

/* $5200 and $5202. The nametable for the split is that RAM, in the modes in which the
CPU doesn't have it. */
static void mmc5_sync_split( nes_mapper_t* m )
{
	mmc5_state_t const* const s = &m->u.mmc5.s;
	nes_ppu_t* const ppu = &m->emu->ppu;
	nes_ppu_render_bg_until( ppu, nes_core_clock( m->emu ) )
	ppu->split_nametable = ((s->split_mode & 0x80) && s->exram_mode < 2) ? MMC5_EXRAM( m ) : NULL;
	ppu->split_mode      = s->split_mode;
	ppu->split_chr       = s->split_bank * 0x1000L % ppu->chr_size;
}

static void mmc5_sync_exgrafix( nes_mapper_t* m )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	/* flush pending rendering first, so mid-frame mode changes are honoured */
	nes_ppu_render_until( &m->emu->ppu, nes_core_clock( m->emu ) )
	MMC5_APPLY_EXGRAFIX( m, s )
}

/* $5105 has two bits for each: the two of the PPU, that RAM, and all one tile */
static void mmc5_sync_mirror( nes_mapper_t* m )
{
	mmc5_state_t const* const s = &m->u.mmc5.s;
	nes_ppu_t* const ppu = &m->emu->ppu;
	int const mode = s->nametable_mode;
	int i;
	mirror_manual( m, mode, mode >> 2, mode >> 4, mode >> 6 ); /* this draws what is before */
	for ( i = 0; i < 8; i++ )
		if ( (mode >> (i & 3) * 2 & 3) == 3 )
			ppu->nt_writes [i] = ppu->nt_unused;
	memset( MMC5_FILL_PAGE( m ), s->fill_tile, 0x3C0 );
	memset( MMC5_FILL_PAGE( m ) + 0x3C0, s->fill_attr * 0x55, 0x40 );
}

static int mmc5_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	unsigned reg = addr - mmc5_regs_addr;
	if ( reg <= 0x30 )
	{
		switch ( reg )
		{
		case 0x00: s->s.prg_mode     = data & 3; mmc5_sync_prg( m );      break; /* $5100 */
		case 0x01: s->s.chr_mode     = data & 3; mmc5_sync_chr( m );      break; /* $5101 */
		case 0x02: s->s.ram_protect1 = data & 3; mmc5_sync_prg( m );      break; /* $5102 */
		case 0x03: s->s.ram_protect2 = data & 3; mmc5_sync_prg( m );      break; /* $5103 */
		case 0x04: s->s.exram_mode   = data & 3;               /* $5104 */
			mmc5_sync_exgrafix( m );
			mmc5_sync_split( m );
			break;
		case 0x05: s->s.nametable_mode = (uint8_t) data; mmc5_sync_mirror( m ); break; /* $5105 */
		case 0x06: s->s.fill_tile    = (uint8_t) data; mmc5_sync_mirror( m ); break; /* $5106 */
		case 0x07: s->s.fill_attr    = data & 3; mmc5_sync_mirror( m );   break; /* $5107 */
		
		case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: /* $5113-$5117 */
			s->s.prg_banks [reg - 0x13] = (uint8_t) data;
			mmc5_sync_prg( m );
			break;
		
		case 0x20: case 0x21: case 0x22: case 0x23:
		case 0x24: case 0x25: case 0x26: case 0x27:
			s->s.chr_banks [reg - 0x20] = (uint8_t) data;
			s->s.chr_banks_hi [reg - 0x20] = s->s.chr_upper;
			s->s.second_set = 0;
			mmc5_sync_chr( m );
			break;
		
		case 0x28: case 0x29: case 0x2a: case 0x2b:
			s->s.chr_banks [8 + (reg - 0x28)] = (uint8_t) data;
			s->s.chr_banks_hi [8 + (reg - 0x28)] = s->s.chr_upper;
			s->s.second_set = 1;
			mmc5_sync_chr( m );
			break;
		
		case 0x30: /* $5130: taken up by the next bank write, and used as it
		           is by the extended attribute mode */
			s->s.chr_upper = data & 3;
			mmc5_sync_exgrafix( m );
			break;
		}
	}
	else if ( addr == 0x5200 )
	{
		s->s.split_mode = (uint8_t) data;
		mmc5_sync_split( m );
	}
	else if ( addr == 0x5201 ) /* taken up before the next picture */
	{
		s->s.split_scroll = (uint8_t) data;
		if ( time < DOTS_TIME( m, nes_ppu_scanline_len * 21 ) )
			m->emu->ppu.split_scroll = data;
	}
	else if ( addr == 0x5202 )
	{
		s->s.split_bank = (uint8_t) data;
		mmc5_sync_split( m );
	}
	else if ( addr == 0x5203 ) /* IRQ scanline compare */
	{
		s->s.irq_scanline = (uint8_t) data;
		s->irq_time = NO_IRQ;
		if ( data && data < 240 )
		{
			s->irq_time = MMC5_IRQ_COMPARE_TIME( m, data );
			if ( s->irq_time < time )
				s->irq_time = NO_IRQ;
		}
		IRQ_CHANGED( m );
	}
	else if ( addr == 0x5204 ) /* IRQ enable */
	{
		s->s.irq_enabled = (uint8_t) data;
		IRQ_CHANGED( m );
	}
	else if ( addr == 0x5205 ) /* multiplicand */
	{
		s->s.mul_a = (uint8_t) data;
	}
	else if ( addr == 0x5206 ) /* multiplier */
	{
		s->s.mul_b = (uint8_t) data;
	}
	else if ( (unsigned) (addr - 0x5c00) < 0x400 ) /* ExRAM */
	{
		if ( s->s.exram_mode != 3 )
		{
			nes_ppu_render_bg_until( &m->emu->ppu, time )
			MMC5_EXRAM( m ) [addr - 0x5c00] = (uint8_t) data;
		}
	}
	else if ( addr >= 0x6000 )
	{
		mmc5_write_ram( m, addr, data );
	}
	else if ( addr <= 0x5015 )
	{
		nes_mmc5_apu_write( &s->sound, time, addr, data );
		mmc5_sync_reads( m );
		IRQ_CHANGED( m );
	}
	else
	{
		return 0;
	}
	
	return 1;
}

static int mmc5_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	
	if ( addr >= 0x8000 )
	{
		int const data    = *nes_cpu_get_code( &m->emu->cpu, addr );
		int const tripped = s->s.sound_state.pcm_tripped;
		nes_mmc5_apu_sample( &s->sound, time, data );
		if ( s->s.sound_state.pcm_tripped != tripped )
			IRQ_CHANGED( m );
		return data;
	}
	
	if ( addr == 0x5204 )
	{
		/* MMC5 IRQ/status. bit 7 = scanline IRQ pending, bit 6 = "in frame"
		(PPU currently rendering a visible scanline). This core has no
		per-scanline hook, so both bits are derived from the current time:
		the visible-render window runs from scanline 0 to 239, and the IRQ is
		pending once that window has reached the compare scanline programmed
		at $5203 (while enabled). */
		int status = 0;
		
		/* Mapper time is in CPU cycles, and visible rendering starts after the
		pre-render/vblank lines. */
		if ( PPU_ENABLED( m ) && time >= DOTS_TIME( m, mmc5_first_scanline ) &&
				time < DOTS_TIME( m, mmc5_first_scanline + 240 * 341 ) )
			status |= 0x40; /* in frame */
		
		/* Report the pending flag and acknowledge it: clearing irq_time
		de-asserts the IRQ line for the rest of this frame, while end_frame
		re-arms the counter for the next frame. */
		if ( (s->s.irq_enabled & 0x80) && s->irq_time != NO_IRQ && time >= s->irq_time )
		{
			status |= 0x80;
			s->irq_time = NO_IRQ;
			IRQ_CHANGED( m );
		}
		return status;
	}
	
	if ( addr == 0x5010 )
	{
		int const result = nes_mmc5_apu_irq( &s->sound ) ? 0x80 : 0;
		s->s.sound_state.pcm_tripped = 0;
		IRQ_CHANGED( m );
		return result;
	}
	
	if ( addr == 0x5015 )
		return nes_mmc5_apu_read_status( &s->sound, time );
	
	if ( addr == 0x5205 )
		return (s->s.mul_a * s->s.mul_b) & 0xff;
	
	if ( addr == 0x5206 )
		return (s->s.mul_a * s->s.mul_b) >> 8;
	
	if ( (unsigned) (addr - 0x5c00) < 0x400 )
		return MMC5_EXRAM( m ) [addr - 0x5c00];
	
	return -1; /* not handled / open bus */
}

static void mmc5_apply_mapping( nes_mapper_t* m )
{
	mmc5_mapper_t* const s = &m->u.mmc5;
	
	/* Intercept the whole $5000-$5FFF register space so PRG-RAM control, the
	multiplier, IRQ, and ExRAM all reach the mapper (reads too, for the
	multiplier and ExRAM). */
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x8000, 0x4000 );
	mmc5_sync_reads( m );
	nes_cpu_map_code( &m->emu->cpu, 0x5800, 0x0800, MMC5_EXRAM( m ) - 0x400 ); /* for code at $5C00 */
	
	mmc5_sync_prg( m );
	mmc5_sync_chr( m );
	mmc5_sync_mirror( m );
	/* Set ExGrafix state directly (no mid-frame render flush needed here). */
	MMC5_APPLY_EXGRAFIX( m, s )
	mmc5_sync_split( m );
	m->emu->ppu.split_scroll = s->s.split_scroll;
}

static void mapper005_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.mmc5.s, sizeof m->u.mmc5.s );
	nes_mmc5_apu_init( &m->u.mmc5.sound, &m->u.mmc5.s.sound_state );
	m->channel_count     = mmc5_osc_count;
	m->set_channel_buf   = mmc5_set_channel_buf;
	m->set_treble        = mmc5_set_treble;
	m->reset_state       = mmc5_reset_state;
	m->apply_mapping     = mmc5_apply_mapping;
	m->read              = mmc5_read;
	m->write             = mmc5_write;
	m->write_intercepted = mmc5_write_intercepted;
	m->next_irq          = mmc5_next_irq;
	m->end_frame         = mmc5_end_frame;
	m->read_state        = mmc5_read_state;
}

/* AOROM */

static void mapper007_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int changed = m->u.bank ^ data;
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	
	if ( changed & 0x10 )
		mirror_single( m, m->u.bank >> 4 & 1 );
	
	if ( changed & 0x0f )
		set_prg_bank( m, 0x8000, bank_32k, m->u.bank & 7 );
}

static void mapper007_apply_mapping( nes_mapper_t* m )
{
	int b = m->u.bank;
	m->u.bank = (uint8_t) ~b; /* force update */
	mapper007_write( m, 0, 0, b );
}

static void mapper007_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper007_apply_mapping;
	m->write         = mapper007_write;
}

/* MMC2 and MMC4. regs: A,B,C,D,E,F */

#define MMC24_MIRROR( m, val ) {\
	if ( (val) & 1 )\
		mirror_horiz( m );\
	else\
		mirror_vert( m ); }

static void mmc24_reset_state( nes_mapper_t* m )
{
	memset( m->u.regs, 0, 6 );
}

static void mapper009_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	MMC24_MIRROR( m, regs [5] )
	set_prg_bank( m, 0x8000, bank_8k, regs [0] );
	set_prg_bank( m, 0xa000, bank_8k, last_bank - 2 );
	set_prg_bank( m, 0xc000, bank_8k, last_bank - 1 );
	set_prg_bank( m, 0xe000, bank_8k, last_bank );
	
	set_chr_bank( m, 0x0000, bank_4k, regs [1] );
	set_chr_bank( m, 0x1000, bank_4k, regs [3] );
	
	set_chr_bank_ex( m, 0x0000, bank_4k, regs [2] );
	set_chr_bank_ex( m, 0x1000, bank_4k, regs [4] );
}

static void mapper010_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	ENABLE_SRAM( m, 1, 0 );
	
	MMC24_MIRROR( m, regs [5] )
	set_prg_bank( m, 0x8000, bank_16k, regs [0] );
	
	set_chr_bank( m, 0x0000, bank_4k, regs [1] );
	set_chr_bank( m, 0x1000, bank_4k, regs [3] );
	
	set_chr_bank_ex( m, 0x0000, bank_4k, regs [2] );
	set_chr_bank_ex( m, 0x1000, bank_4k, regs [4] );
}

static void mmc24_write_chr( nes_mapper_t* m, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	switch ( addr >> 12 )
	{
	case 0xb: regs [1] = (uint8_t) data; set_chr_bank( m, 0x0000, bank_4k, data ); break;
	case 0xc: regs [2] = (uint8_t) data; set_chr_bank_ex( m, 0x0000, bank_4k, data ); break;
	case 0xd: regs [3] = (uint8_t) data; set_chr_bank( m, 0x1000, bank_4k, data ); break;
	case 0xe: regs [4] = (uint8_t) data; set_chr_bank_ex( m, 0x1000, bank_4k, data ); break;
	case 0xf: regs [5] = (uint8_t) data; MMC24_MIRROR( m, data ) break;
	}
}

static void mapper009_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr >> 12) == 0xa )
	{
		m->u.regs [0] = (uint8_t) data;
		set_prg_bank( m, 0x8000, bank_8k, data );
	}
	else
	{
		mmc24_write_chr( m, addr, data );
	}
}

static void mapper010_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr >> 12) == 0xa )
	{
		m->u.regs [0] = (uint8_t) data;
		set_prg_bank( m, 0x8000, bank_16k, data );
	}
	else
	{
		mmc24_write_chr( m, addr, data );
	}
}

/* 495: the tile that selects the first of two banks is the last. The chip has the
nametables with a bank of tiles; those of the first are used here for both. */
static void mapper495_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int i;
	for ( i = 0; i < 3; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [i] );
	set_prg_bank( m, 0xE000, bank_8k, last_bank );
	for ( i = 0; i < 2; i++ )
	{
		set_chr_bank( m, i * 0x1000, bank_4k, regs [4 + i * 2] );
		set_chr_bank_ex( m, i * 0x1000, bank_4k, regs [3 + i * 2] );
	}
	switch ( regs [3] >> 6 )
	{
	case 0: mirror_manual( m, 0, 0, 0, 1 ); break;
	case 1: mirror_horiz( m ); break;
	case 2: mirror_vert( m ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static void mapper495_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [(addr < 0xE000) ? addr >> 13 & 3 : 3 + (addr >> 10 & 3)] = (uint8_t) data;
	mapper495_apply_mapping( m );
}

static void mapper495_reset_state( nes_mapper_t* m )
{
	memset( m->emu->ppu.mmc24_latched, 1, sizeof m->emu->ppu.mmc24_latched );
}

static void mapper495_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 7 );
	m->reset_state   = mapper495_reset_state;
	m->apply_mapping = mapper495_apply_mapping;
	m->write         = mapper495_write;
}

static void mapper009_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 6 );
	m->reset_state   = mmc24_reset_state;
	m->apply_mapping = mapper009_apply_mapping;
	m->write         = mapper009_write;
}

static void mapper010_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 6 );
	m->reset_state   = mmc24_reset_state;
	m->apply_mapping = mapper010_apply_mapping;
	m->write         = mapper010_write;
}

/* Color Dreams */

static void mapper011_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int changed = m->u.bank ^ data;
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	
	if ( changed & 0x0f )
		set_prg_bank( m, 0x8000, bank_32k, m->u.bank & 0x0f );
	
	if ( changed & 0xf0 )
		set_chr_bank( m, 0, bank_8k, m->u.bank >> 4 );
}

static void mapper011_apply_mapping( nes_mapper_t* m )
{
	int b = m->u.bank;
	m->u.bank = (uint8_t) ~b;
	mapper011_write( m, 0, 0, b );
}

static void mapper011_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper011_apply_mapping;
	m->write         = mapper011_write;
}

/* K-1029, K-1030P: 100-in-1 Contra Function 16 */

static void mapper015_apply_mapping( nes_mapper_t* m )
{
	mapper015_state_t const* const s = &m->u.m015;
	unsigned i;
	
	ENABLE_SRAM( m, 1, 0 );
	set_chr_bank( m, 0, bank_8k, 0 );
	for ( i = 0; i < sizeof s->prg_bank; i++ )
		set_prg_bank( m, 0x8000 + ( i * 0x2000 ), bank_8k, s->prg_bank [i] );
	switch ( s->mirroring )
	{
	case 0: mirror_vert( m );  break;
	case 1: mirror_horiz( m ); break;
	}
}

static void mapper015_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mapper015_state_t* const s = &m->u.m015;
	uint8_t bank  = ( data & 0x3F ) << 1;
	uint8_t sbank = ( data >> 7 ) & 1;
	unsigned i;
	(void) time;
	
	s->mirroring = ( data >> 6 ) & 1;
	switch ( addr & 3 )
	{
	case 0:
		for ( i = 0; i < sizeof s->prg_bank; i++ )
			s->prg_bank [ i ] = bank + i;
		mapper015_apply_mapping( m );
		break;
	case 2:
		for ( i = 0; i < sizeof s->prg_bank; i++ )
			s->prg_bank [ i ] = bank | sbank;
		mapper015_apply_mapping( m );
		break;
	case 1:
	case 3:
		for ( i = 0; i < sizeof s->prg_bank; i++ )
		{
			if ( i >= 2 && !( addr & 2 ) )
				bank |= 0x0E; /* last 16K of the 128K selected */
			s->prg_bank [ i ] = bank + ( i & 1 );
		}
		mapper015_apply_mapping( m );
		break;
	}
}

static void mapper015_reset_state( nes_mapper_t* m )
{
	mapper015_write( m, 0, 0x8000, 0 );
}

static void mapper015_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m015, sizeof m->u.m015 );
	m->reset_state   = mapper015_reset_state;
	m->apply_mapping = mapper015_apply_mapping;
	m->write         = mapper015_write;
}

/* Namco 106 */

/* to do: CHR mapping and nametable handling needs work */

static void namco106_write( nes_mapper_t*, nes_time_t, nes_addr_t, int );

static void namco106_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_namco_apu_osc_output( &m->u.namco106.sound, i, b );
}

static void namco106_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_namco_apu_treble_eq( &m->u.namco106.sound, eq );
}

static void namco106_reset_state( nes_mapper_t* m )
{
	namco106_mapper_t* const s = &m->u.namco106;
	s->s.regs [12] = 0;
	s->s.regs [13] = 1;
	s->s.regs [14] = (uint8_t) (last_bank - 1);
	nes_namco_apu_reset( &s->sound );
}

static void namco106_apply_mapping( nes_mapper_t* m )
{
	namco106_mapper_t* const s = &m->u.namco106;
	int i;
	
	s->last_time = 0;
	ENABLE_SRAM( m, 1, 0 );
	INTERCEPT_WRITES( m, 0x4800, 1 );
	INTERCEPT_READS ( m, 0x4800, 1 );
	
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS ( m, 0x5000, 0x1000 );
	
	for ( i = 0; i < (int) sizeof s->s.regs; i++ )
		namco106_write( m, 0, 0x8000 + i * 0x800, s->s.regs [i] );
}

static nes_time_t namco106_next_irq( nes_mapper_t* m, nes_time_t time )
{
	namco106_mapper_t const* const s = &m->u.namco106;
	if ( s->s.irq_pending )
		return time;
	
	if ( !(s->s.irq_ctr & 0x8000) )
		return NO_IRQ;
	
	return 0x10000 - s->s.irq_ctr + s->last_time;
}

static void namco106_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	namco106_mapper_t* const s = &m->u.namco106;
	int32_t count = s->s.irq_ctr + (end_time - s->last_time);
	if ( s->s.irq_ctr & 0x8000 )
	{
		if ( count > 0xffff )
		{
			count = 0xffff;
			s->s.irq_pending = 1;
		}
	}
	else if ( count > 0x7fff )
	{
		count = 0x7fff;
	}
	
	s->s.irq_ctr = (uint16_t) count;
	s->last_time = end_time;
}

static void namco106_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	namco106_mapper_t* const s = &m->u.namco106;
	if ( end_time > s->last_time )
		namco106_run_until( m, end_time );
	s->last_time -= end_time;
	nes_namco_apu_end_frame( &s->sound, end_time );
}

static int namco106_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	namco106_mapper_t* const s = &m->u.namco106;
	
	if ( addr == 0x4800 )
		return nes_namco_apu_read_data( &s->sound, time );
	
	if ( addr == 0x5000 )
	{
		s->s.irq_pending = 0;
		return s->s.irq_ctr & 0xff;
	}
	
	if ( addr == 0x5800 )
	{
		s->s.irq_pending = 0;
		return s->s.irq_ctr >> 8;
	}
	
	return -1;
}

static int namco106_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	namco106_mapper_t* const s = &m->u.namco106;
	
	if ( addr == 0x4800 )
	{
		nes_namco_apu_write_data( &s->sound, time, data );
	}
	else if ( addr == 0x5000 )
	{
		s->s.irq_ctr = (uint16_t) ((s->s.irq_ctr & 0xff00) | data);
		s->s.irq_pending = 0;
		IRQ_CHANGED( m );
	}
	else if ( addr == 0x5800 )
	{
		s->s.irq_ctr = (uint16_t) ((data << 8) | (s->s.irq_ctr & 0xff));
		s->s.irq_pending = 0;
		IRQ_CHANGED( m );
	}
	else
	{
		return 0;
	}
	
	return 1;
}

static void namco106_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	namco106_mapper_t* const s = &m->u.namco106;
	int reg = addr >> 11 & 0x0F;
	int prg_bank = reg - 0x0c;
	
	s->s.regs [reg] = (uint8_t) data;
	
	if ( (unsigned) prg_bank < 3 )
	{
		/* Here that turns the sound off. It is mirroring on the 340, whose games
		are often said to have this chip, but they don't use its nametables. */
		if ( prg_bank == 0 )
			nes_namco_apu_enable( &s->sound, time, !(data & 0x40) );
		if ( prg_bank == 0 && (data & 0x40) &&
				!(s->s.regs [8] | s->s.regs [9] | s->s.regs [10] | s->s.regs [11]) )
			mirror_vert( m );
		set_prg_bank( m, 0x8000 | (prg_bank << bank_8k), bank_8k, data & 0x3F );
	}
	else if ( reg < 8 )
	{
		set_chr_bank( m, reg * 0x400, bank_1k, data );
	}
	else if ( reg < 0x0c )
	{
		mirror_manual( m, s->s.regs [8] & 1, s->s.regs [9] & 1, s->s.regs [10] & 1, s->s.regs [11] & 1 );
	}
	else
	{
		nes_namco_apu_write_addr( &s->sound, data );
	}
}

static void namco106_save_state( nes_mapper_t* m, uint8_t* out )
{
	namco106_mapper_t* const s = &m->u.namco106;
	nes_namco_apu_save_state( &s->sound, &s->s.sound_state );
	memcpy( out, &s->s, sizeof s->s );
	STATE_OUT_LE16( out, namco106_state_t, irq_ctr );
#if RETRO_IS_BIG_ENDIAN
	retro_bswap32_buffer( out + offsetof( namco106_state_t, sound_state.delays ),
			sizeof s->s.sound_state.delays );
#endif
}

static void namco106_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	namco106_mapper_t* const s = &m->u.namco106;
	default_read_state( m, data, size );
	STATE_IN_LE16( s->s.irq_ctr );
#if RETRO_IS_BIG_ENDIAN
	retro_bswap32_buffer( s->s.sound_state.delays, sizeof s->s.sound_state.delays );
#endif
	nes_namco_apu_load_state( &s->sound, &s->s.sound_state );
}

static void mapper019_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.namco106.s, sizeof m->u.namco106.s );
	nes_namco_apu_init( &m->u.namco106.sound, (int) m->cart->submapper );
	m->channel_count     = namco_osc_count;
	m->set_channel_buf   = namco106_set_channel_buf;
	m->set_treble        = namco106_set_treble;
	m->reset_state       = namco106_reset_state;
	m->apply_mapping     = namco106_apply_mapping;
	m->write             = namco106_write;
	m->read              = namco106_read;
	m->write_intercepted = namco106_write_intercepted;
	m->next_irq          = namco106_next_irq;
	m->run_until         = namco106_run_until;
	m->end_frame         = namco106_end_frame;
	m->save_state        = namco106_save_state;
	m->read_state        = namco106_read_state;
}

/* VRC-2/VRC-4 Konami */

enum { vrc_timer_period = 113 * 4 + 3 };

#define VRC24_RESET_TIMER( s, present ) \
	((void) ((s)->s.next_time = (uint16_t) ((present) + (unsigned) ((0x100 - (s)->s.irq_latch) *\
			(((s)->s.irq_control & 4) ? 4 : vrc_timer_period)) / 4)))

#define VRC24_CHR_BANK( s, i ) \
	((s)->chr_banks [i] | ((s)->chr_high >> (i) & 1) << 8)

static void vrc24_set_mirroring( nes_mapper_t* m )
{
	int const mirroring = m->u.vrc2.s.mirroring;
	switch ( mirroring & ( m->u.vrc2.is22 ? 1 : 3 ) )
	{
	case 0: mirror_vert( m ); break;
	case 1: mirror_horiz( m ); break;
	case 2:
	case 3: mirror_single( m, mirroring & 1 ); break;
	}
}

static void vrc24_update_prg( nes_mapper_t* m )
{
	vrc2_state_t const* const s = &m->u.vrc2.s;
	if ( s->prg_swap & 2 )
	{
		set_prg_bank( m, 0x8000, bank_8k, ( 0xFE ) );
		set_prg_bank( m, 0xC000, bank_8k, s->prg_banks [ 0 ] );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_8k, s->prg_banks [ 0 ] );
		set_prg_bank( m, 0xC000, bank_8k, ( 0xFE ) );
	}
	
	set_prg_bank( m, 0xA000, bank_8k, s->prg_banks [ 1 ] );
	set_prg_bank( m, 0xE000, bank_8k, ( 0xFF ) );
}

static void vrc24_update_chr( nes_mapper_t* m )
{
	vrc2_mapper_t const* const s = &m->u.vrc2;
	int i;
	for ( i = 0; i < (int) sizeof s->s.chr_banks; i++ )
	{
		int bank = VRC24_CHR_BANK( &s->s, i ) >> s->is22;
		if ( m->cart->chr_ram_size && m->cart->chr_size ) /* 252 and 253 */
		{
			int const rom = m->cart->chr_size / 0x400;
			bank = ((bank & s->extra [0]) == s->extra [1]) ? rom + (bank & 1) : bank % rom;
		}
		set_chr_bank( m, i * 0x400, bank_1k, bank );
	}
}

static void vrc24_apply_mapping( nes_mapper_t* m )
{
	if ( !m->u.vrc2.is22 )
		ENABLE_SRAM( m, 1, 0 );
	vrc24_update_prg( m );
	vrc24_update_chr( m );
	vrc24_set_mirroring( m );
}

static void vrc24_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	vrc2_mapper_t* const s = &m->u.vrc2;
	if ( s->s.irq_control & 2 )
	{
		while ( s->s.next_time < end_time )
		{
			s->s.irq_pending = 1;
			VRC24_RESET_TIMER( s, s->s.next_time );
		}
	}
}

static void vrc24_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	vrc24_run_until( m, end_time );
	
	/* to do: next_time might go negative if IRQ is disabled */
	m->u.vrc2.s.next_time -= end_time;
}

static nes_time_t vrc24_next_irq( nes_mapper_t* m, nes_time_t present )
{
	vrc2_state_t const* const s = &m->u.vrc2.s;
	if ( s->irq_pending )
		return present;
	
	if ( s->irq_control & 2 )
		return s->next_time + 1;
	
	return NO_IRQ;
}

static void vrc24_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc2_mapper_t* const s = &m->u.vrc2;
	
	addr = ( addr & 0xF000 ) | !!( addr & s->reg2mask ) << 1 | !!( addr & s->reg1mask );
	if ( s->is22 && ( addr & 0xF000 ) == 0x9000 )
		addr = 0x9000; /* VRC2 only has mirroring there */
	
	if ( addr >= 0xB000 && addr <= 0xE003 )
	{
		unsigned banknumber = ( ( addr >> 1 ) & 1 ) | ( ( addr - 0xB000 ) >> 11 );
		unsigned offset = ( addr & 1 ) << 2;
		
		s->s.chr_banks [ banknumber ] &= ( 0xF0 ) >> offset;
		s->s.chr_banks [ banknumber ] |= ( data & 0xF ) << offset;
		if ( offset && !s->is22 )
			s->s.chr_high = (uint8_t) ( ( s->s.chr_high & ~( 1 << banknumber ) ) | ( data >> 4 & 1 ) << banknumber );
		vrc24_update_chr( m );
	}
	else
	{
		switch ( addr & 0xF003 )
		{
			case 0x8000:
			case 0x8001:
			case 0x8002:
			case 0x8003:
				s->s.prg_banks [ 0 ] = data & 0x1F;
				vrc24_update_prg( m );
				break;
			case 0xA000:
			case 0xA001:
			case 0xA002:
			case 0xA003:
				s->s.prg_banks [ 1 ] = data & 0x1F;
				vrc24_update_prg( m );
				break;
			case 0x9000:
			case 0x9001:
				s->s.mirroring = (uint8_t) data;
				vrc24_set_mirroring( m );
				break;
			case 0x9002:
			case 0x9003:
				s->s.prg_swap = (uint8_t) data;
				vrc24_update_prg( m );
				break;
			case 0xF000:
			case 0xF001:
			case 0xF002:
			case 0xF003:
				/* IRQ */
				vrc24_run_until( m, time );
				switch ( addr & 3 )
				{
					case 0:
						s->s.irq_latch = ( s->s.irq_latch & 0xF0 ) | ( data & 0xF );
						break;
					case 1:
						s->s.irq_latch = ( s->s.irq_latch & 0x0F ) | ( ( data & 0xF ) << 4 );
						break;
					case 2:
						s->s.irq_pending = 0;
						s->s.irq_control = data & 7;
						if ( data & 2 )
							VRC24_RESET_TIMER( s, time );
						break;
					case 3:
						s->s.irq_pending = 0;
						s->s.irq_control = ( s->s.irq_control & ~2 ) | ( ( s->s.irq_control << 1 ) & 2 );
						break;
				}
				IRQ_CHANGED( m );
				break;
		}
	}
}

static void vrc24_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, m->state, m->state_size ); /* some have more after it */
	STATE_OUT_LE16( out, vrc2_state_t, next_time );
}

static void vrc24_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.vrc2.s.next_time );
	(void) m;
}

static void vrc24_init( nes_mapper_t* m, unsigned is22, unsigned reg1mask, unsigned reg2mask )
{
	m->u.vrc2.is22 = is22;
	m->u.vrc2.reg1mask = reg1mask;
	m->u.vrc2.reg2mask = reg2mask;
	REGISTER_STATE( m, &m->u.vrc2.s, sizeof m->u.vrc2.s );
	m->apply_mapping = vrc24_apply_mapping;
	m->write         = vrc24_write;
	m->next_irq      = vrc24_next_irq;
	m->run_until     = vrc24_run_until;
	m->end_frame     = vrc24_end_frame;
	m->save_state    = vrc24_save_state;
	m->state_loaded  = vrc24_state_loaded;
}

static void mapper021_init( nes_mapper_t* m ) { vrc24_init( m, 0, 0x42, 0x84 ); }
static void mapper022_init( nes_mapper_t* m ) { vrc24_init( m, 1, 2, 1 ); }
static void mapper023_init( nes_mapper_t* m ) { vrc24_init( m, 0, 0x15, 0x2a ); }
static void mapper025_init( nes_mapper_t* m ) { vrc24_init( m, 0, 0xa, 0x5 ); }

/* 27 is two boards. The one with 32K of PRG has a bit for both CHR and the
nametable, from data at $8000 and from the address above. The other is a VRC4. */

static void cc21_apply_mapping( nes_mapper_t* m )
{
	int const bank = m->u.bank & 1;
	set_prg_bank( m, 0x8000, bank_32k, 0 );
	if ( m->cart->chr_size > 0x2000 )
	{
		set_chr_bank( m, 0, bank_8k, bank );
	}
	else
	{
		set_chr_bank( m, 0x0000, bank_4k, bank );
		set_chr_bank( m, 0x1000, bank_4k, bank );
	}
	mirror_single( m, bank );
}

static void cc21_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.bank = (uint8_t) ((addr == 0x8000) ? data : (int) addr);
	cc21_apply_mapping( m );
}

static void mapper027_init( nes_mapper_t* m )
{
	if ( m->cart->prg_size > 0x8000 )
	{
		mapper023_init( m );
		return;
	}
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = cc21_apply_mapping;
	m->write         = cc21_write;
}

/* Clones of the VRC4. 183 has a PRG bank at $6000, that writes there select by
their address. Two of the 1K CHR banks of 252 and 253 are RAM; as on 195,
writing to CHR ROM selects which. extra is that bank, or a mask and what a
masked bank must be. */

static void mapper183_apply_mapping( nes_mapper_t* m )
{
	vrc24_apply_mapping( m );
	set_prg_bank( m, 0x6000, bank_8k, m->u.vrc2.extra [0] & 0x0F );
}

static int mapper183_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	if ( (addr & 0xE000) != 0x6000 )
		return 0;
	m->u.vrc2.extra [0] = addr & 0x0F;
	set_prg_bank( m, 0x6000, bank_8k, addr & 0x0F );
	return 1;
}

static void vrc4_clone_reset_state( nes_mapper_t* m )
{
	int i;
	for ( i = 0; i < 8; i++ )
		m->u.vrc2.s.chr_banks [i] = (uint8_t) i;
}

static void mapper183_reset_state( nes_mapper_t* m )
{
	vrc4_clone_reset_state( m );
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void vrc4_clone_init( nes_mapper_t* m )
{
	vrc24_init( m, 0, 4, 8 );
	m->state_size = sizeof m->u.vrc2.s + 2;
}

static void mapper183_init( nes_mapper_t* m )
{
	vrc4_clone_init( m );
	m->apply_mapping     = mapper183_apply_mapping;
	m->write_intercepted = mapper183_write_intercepted;
	m->reset_state       = mapper183_reset_state;
}

static void mapper252_chr_rom_written( nes_core_t* core, int addr )
{
	static uint8_t const selects [3] [3] = {
		{ 0x88, 0xFC, 0x4C }, { 0xC2, 0xFE, 0x7C }, { 0xC8, 0xFE, 0x04 }
	};
	nes_mapper_t* const m = &core->mapper;
	int const bank = VRC24_CHR_BANK( &m->u.vrc2.s, addr >> 10 & 7 );
	int i;
	for ( i = 0; i < 3; i++ )
	{
		if ( bank == selects [i] [0] && m->u.vrc2.extra [1] != selects [i] [2] )
		{
			m->u.vrc2.extra [0] = selects [i] [1];
			m->u.vrc2.extra [1] = selects [i] [2];
			vrc24_update_chr( m );
		}
	}
}

static void mapper252_reset_state( nes_mapper_t* m )
{
	vrc4_clone_reset_state( m );
	m->u.vrc2.extra [0] = 0xFE;
	m->u.vrc2.extra [1] = (nes_cart_mapper_code( m->cart ) == 252) ? 6 : 4;
	m->emu->ppu.chr_rom_written = mapper252_chr_rom_written;
}

static void mapper252_state_loaded( nes_mapper_t* m )
{
	vrc24_state_loaded( m );
	if ( !m->u.vrc2.extra [0] )
	{
		/* an older state, that didn't have it */
		m->u.vrc2.extra [0] = 0xFE;
		m->u.vrc2.extra [1] = (nes_cart_mapper_code( m->cart ) == 252) ? 6 : 4;
		vrc24_update_chr( m );
	}
}

static void mapper252_init( nes_mapper_t* m )
{
	vrc4_clone_init( m );
	m->reset_state  = mapper252_reset_state;
	m->state_loaded = mapper252_state_loaded;
}

/* Konami VRC6 */

#define VRC6_RESET_TIMER( s, present ) \
	((void) ((s)->s.next_time = (uint16_t) ((present) + (unsigned) ((0x100 - (s)->s.irq_reload) *\
			(((s)->s.irq_mode & 4) ? 4 : vrc_timer_period)) / 4)))

static void vrc6_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_vrc6_apu_osc_output( &m->u.vrc6.sound, i, b );
}

static void vrc6_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_vrc6_apu_treble_eq( &m->u.vrc6.sound, eq );
}

static void vrc6_reset_state( nes_mapper_t* m )
{
	m->u.vrc6.s.prg_8k_bank = (uint8_t) (last_bank - 1);
	nes_vrc6_apu_reset( &m->u.vrc6.sound );
}

static void vrc6_save_state( nes_mapper_t* m, uint8_t* out )
{
	vrc6_mapper_t* const s = &m->u.vrc6;
	nes_vrc6_apu_save_state( &s->sound, &s->s.sound_state );
	memcpy( out, &s->s, sizeof s->s );
	STATE_OUT_LE16( out, vrc6_state_t, next_time );
	STATE_OUT_LE16( out, vrc6_state_t, sound_state.delays );
}

static void vrc6_write_bank( nes_mapper_t* m, nes_addr_t addr, int data )
{
	vrc6_state_t* const s = &m->u.vrc6.s;
	switch ( addr & 0xf003 )
	{
	case 0x8000: case 0x8001: case 0x8002: case 0x8003:
		s->prg_16k_bank = (uint8_t) data;
		set_prg_bank( m, 0x8000, bank_16k, data );
		break;
	
	case 0xb003: {
		int page = data >> 5 & 1;
		s->mirroring = (uint8_t) data;
		
		if ( data & 8 )
			mirror_single( m, ((data >> 2) ^ page) & 1 );
		else if ( data & 4 )
			mirror_horiz_page( m, page );
		else
			mirror_vert_page( m, page );
		break;
	}
	
	case 0xc000: case 0xc001: case 0xc002: case 0xc003:
		s->prg_8k_bank = (uint8_t) data;
		set_prg_bank( m, 0xC000, bank_8k, data );
		break;
	
	default:
		if ( addr >= 0xd000 )
		{
			int bank = (addr >> 11 & 4) | (addr & 3);
			s->chr_banks [bank] = (uint8_t) data;
			set_chr_bank( m, bank * 0x400, bank_1k, data );
		}
		break;
	}
}

static void vrc6_apply_mapping( nes_mapper_t* m )
{
	vrc6_state_t const* const s = &m->u.vrc6.s;
	int i;
	
	ENABLE_SRAM( m, 1, 0 );
	set_prg_bank( m, 0x8000, bank_16k, s->prg_16k_bank );
	set_prg_bank( m, 0xC000, bank_8k, s->prg_8k_bank );
	
	for ( i = 0; i < (int) sizeof s->chr_banks; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, s->chr_banks [i] );
	
	vrc6_write_bank( m, 0xb003, s->mirroring );
}

static void vrc6_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	vrc6_mapper_t* const s = &m->u.vrc6;
	if ( s->s.irq_mode & 2 )
	{
		while ( s->s.next_time < end_time )
		{
			s->s.irq_pending = 1;
			VRC6_RESET_TIMER( s, s->s.next_time );
		}
	}
}

static void vrc6_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	vrc6_mapper_t* const s = &m->u.vrc6;
	vrc6_run_until( m, end_time );
	
	/* to do: next_time might go negative if IRQ is disabled */
	s->s.next_time -= end_time;
	
	nes_vrc6_apu_end_frame( &s->sound, end_time );
}

static nes_time_t vrc6_next_irq( nes_mapper_t* m, nes_time_t present )
{
	vrc6_state_t const* const s = &m->u.vrc6.s;
	if ( s->irq_pending )
		return present;
	
	if ( s->irq_mode & 2 )
		return s->next_time + 1;
	
	return NO_IRQ;
}

static void vrc6_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc6_mapper_t* const s = &m->u.vrc6;
	int osc = (unsigned) (addr - VRC6_BASE_ADDR) / VRC6_ADDR_STEP;
	int reg;
	
	if ( (addr + 1) & 2 ) /* optionally swap 1 and 2 */
		addr ^= s->swap_mask;
	
	reg = addr & 3;
	if ( (unsigned) osc < vrc6_osc_count && reg < vrc6_reg_count )
	{
		nes_vrc6_apu_write_osc( &s->sound, time, osc, reg, data );
	}
	else if ( addr < 0xf000 )
	{
		vrc6_write_bank( m, addr, data );
	}
	else
	{
		/* IRQ */
		vrc6_run_until( m, time );
		switch ( addr & 3 )
		{
		case 0:
			s->s.irq_reload = (uint8_t) data;
			break;
		
		case 1:
			s->s.irq_pending = 0;
			s->s.irq_mode = (uint8_t) data;
			if ( data & 2 )
				VRC6_RESET_TIMER( s, time );
			break;
		
		case 2:
			s->s.irq_pending = 0;
			s->s.irq_mode = (s->s.irq_mode & ~2) | ((s->s.irq_mode << 1) & 2);
			break;
		}
		
		IRQ_CHANGED( m );
	}
}

static void vrc6_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	static const uint8_t zero [sizeof ((vrc6_state_t*) 0)->old_sound_regs] = { 0 };
	vrc6_mapper_t* const s = &m->u.vrc6;
	
	default_read_state( m, data, size );
	STATE_IN_LE16( s->s.next_time );
	STATE_IN_LE16( s->s.sound_state.delays );
	
	/* to do: eliminate when format is updated */
	/* old-style registers */
	if ( 0 != memcmp( s->s.old_sound_regs, zero, sizeof zero ) )
	{
		/* Using old VRC6 sound register format */
		memcpy( s->s.sound_state.regs, s->s.old_sound_regs, sizeof s->s.sound_state.regs );
		memset( s->s.old_sound_regs, 0, sizeof s->s.old_sound_regs );
	}
	
	nes_vrc6_apu_load_state( &s->sound, &s->s.sound_state );
}

static void vrc6_init( nes_mapper_t* m, int swap_mask )
{
	m->u.vrc6.swap_mask = swap_mask;
	REGISTER_STATE( m, &m->u.vrc6.s, sizeof m->u.vrc6.s );
	nes_vrc6_apu_init( &m->u.vrc6.sound );
	m->channel_count   = vrc6_osc_count;
	m->set_channel_buf = vrc6_set_channel_buf;
	m->set_treble      = vrc6_set_treble;
	m->reset_state     = vrc6_reset_state;
	m->apply_mapping   = vrc6_apply_mapping;
	m->write           = vrc6_write;
	m->next_irq        = vrc6_next_irq;
	m->run_until       = vrc6_run_until;
	m->end_frame       = vrc6_end_frame;
	m->save_state      = vrc6_save_state;
	m->read_state      = vrc6_read_state;
}

static void mapper024_init( nes_mapper_t* m ) { vrc6_init( m, 0 ); }
static void mapper026_init( nes_mapper_t* m ) { vrc6_init( m, 3 ); }

enum { flash_idle, flash_unlock1, flash_unlock2, flash_erase, flash_erase_unlock1, flash_erase_unlock2,
		flash_program, flash_identify };

/* Chips that can be asked what they are and that have sectors of 64K */
#define FLASH_IS_LARGE( cart ) (nes_cart_mapper_code( cart ) == 406 || nes_cart_mapper_code( cart ) == 451)

/* The commands of the SST39SF040, less the one that identifies it. A command
is the byte that ends a sequence of writes, all but the last of them to fixed
addresses in the chip. *flash_step is how far one has come. */
static void flash_command( nes_mapper_t* m, uint8_t* flash_step, int32_t chip_addr, int data )
{
	nes_cart_t const* const cart = m->cart;
	int const is_451     = (nes_cart_mapper_code( cart ) == 451);
	int const is_unlock1 = is_451 ? (chip_addr & 0x0FFF) == 0x0555 : (chip_addr & 0x7FFF) == 0x5555;
	int const is_unlock2 = is_451 ? (chip_addr & 0x0FFF) == 0x02AA : (chip_addr & 0x7FFF) == 0x2AAA;
	int const step = *flash_step;
	
	*flash_step = flash_idle;
	switch ( step )
	{
	case flash_program:
		nes_cart_write_flash( cart, chip_addr % cart->prg_size, data );
		break;
	
	case flash_identify: /* until told otherwise */
		if ( data != 0xF0 )
			*flash_step = flash_identify;
		return;
	
	case flash_unlock1:
	case flash_erase_unlock1:
		if ( is_unlock2 && data == 0x55 )
			*flash_step = (uint8_t) (step + 1);
		return;
	
	case flash_unlock2:
		if ( is_unlock1 && data == 0x80 )
			*flash_step = flash_erase;
		if ( is_unlock1 && data == 0xA0 )
			*flash_step = flash_program;
		if ( is_unlock1 && data == 0x90 && FLASH_IS_LARGE( cart ) )
			*flash_step = flash_identify;
		return;
	
	case flash_erase_unlock2:
		if ( data == 0x30 )
		{
			int32_t const size = FLASH_IS_LARGE( cart ) ? 0x10000 : nes_flash_sector_size;
			int32_t pos        = chip_addr % cart->prg_size & ~(size - 1);
			int32_t const end  = pos + size;
			for ( ; pos < end; pos += nes_flash_sector_size )
				nes_cart_write_flash( cart, pos, -1 );
		}
		else if ( is_unlock1 && data == 0x10 )
		{
			int32_t pos;
			for ( pos = 0; pos < cart->prg_size; pos += nes_flash_sector_size )
				nes_cart_write_flash( cart, pos, -1 );
		}
		break;
	
	default: /* idle or erase */
		if ( is_unlock1 && data == 0xAA )
			*flash_step = (uint8_t) (step == flash_erase ? flash_erase_unlock1 : flash_unlock1);
		return;
	}
	m->apply_mapping( m ); /* cheats have copies of the PRG */
}

/* UNROM 512, and 595, which takes its bank a bit at a time. Boards that can write to their flash take its commands at
$8000-$BFFF. */

static void mapper030_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.unrom512.bank;
	set_prg_bank( m, 0x8000, bank_16k, data & 0x1F );
	if ( nes_cart_mapper_code( m->cart ) == 595 )
	{
		ENABLE_SRAM( m, 1, 0 );
		return;
	}
	set_chr_bank( m, 0, bank_8k, data >> 5 & 3 );
	if ( m->cart->submapper == 3 )
	{
		if ( data & 0x80 )
			mirror_vert( m );
		else
			mirror_horiz( m );
	}
	else if ( (nes_cart_mirroring( m->cart ) & 9) == 8 )
	{
		mirror_single( m, data >> 7 );
	}
	else if ( (nes_cart_mirroring( m->cart ) & 9) == 9 && m->cart->chr_ram_size )
	{
		/* the last 8K of CHR RAM is at $2000-$3EFF */
		int32_t const nt = m->cart->chr_ram_size - 0x2000;
		int page;
		for ( page = 0; page < 8; page++ )
			set_nt_chr( m, page, nt / 0x400 + page );
		
		/* they can be drawn as tiles too */
		if ( (data >> 5 & 3) * 0x2000 % m->cart->chr_ram_size == nt )
			nes_ppu_chr_ram_changed( &m->emu->ppu, nt, 0x2000 );
	}
}

static void mapper030_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int const submapper = m->cart->submapper;
	(void) time;
	if ( addr < 0xC000 && submapper != 2 && (submapper || nes_cart_has_battery_ram( m->cart )) )
	{
		if ( m->cart->flash )
		{
			unrom512_state_t* const s = &m->u.unrom512;
			flash_command( m, &s->flash_step, (int32_t) (s->bank & 0x1F) << 14 | (addr & 0x3FFF), data );
		}
		return;
	}
	if ( nes_cart_mapper_code( m->cart ) == 595 )
		data = m->u.unrom512.bank >> 1 | (data << 4 & 0x10);
	m->u.unrom512.bank = (uint8_t) data;
	mapper030_apply_mapping( m );
}

static void mapper030_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.unrom512, sizeof m->u.unrom512 );
	m->apply_mapping = mapper030_apply_mapping;
	m->write         = mapper030_write;
}

/* GTROM (111). The four nametables are in CHR RAM, as is another 4K at $3000,
part of which the palette hides. */

static void mapper111_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.unrom512.bank;
	int page;
	set_prg_bank( m, 0x8000, bank_32k, data & 0x0F );
	set_chr_bank( m, 0, bank_8k, data >> 4 & 1 );
	for ( page = 0; page < 8; page++ )
		set_nt_chr( m, page, 16 + (data >> 2 & 8) + page );
}

static void mapper111_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	unrom512_state_t* const s = &m->u.unrom512;
	(void) time;
	if ( m->cart->flash )
		flash_command( m, &s->flash_step, (int32_t) (s->bank & 0x0F) << 15 | (addr & 0x7FFF), data );
}

static int mapper111_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xD000) != 0x5000 )
		return 0;
	m->u.unrom512.bank = (uint8_t) data;
	mapper111_apply_mapping( m );
	return 1;
}

static void mapper111_reset_state( nes_mapper_t* m )
{
	m->u.unrom512.bank = 0xFF;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_WRITES( m, 0x7000, 0x1000 );
}

static void mapper111_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.unrom512, sizeof m->u.unrom512 );
	m->reset_state       = mapper111_reset_state;
	m->apply_mapping     = mapper111_apply_mapping;
	m->write             = mapper111_write;
	m->write_intercepted = mapper111_write_intercepted;
}

/* CPROM (13): the upper 4K of CHR RAM is banked */

static void mapper013_apply_mapping( nes_mapper_t* m )
{
	set_chr_bank( m, 0x0000, bank_4k, 0 );
	set_chr_bank( m, 0x1000, bank_4k, m->u.bank & 3 );
}

static void mapper013_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	mapper013_apply_mapping( m );
}

static void mapper013_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper013_apply_mapping;
	m->write         = mapper013_write;
}

/* Sealie RET-CUFROM (29) */

static void mapper029_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	set_prg_bank( m, 0x8000, bank_16k, m->u.bank >> 2 & 7 );
	set_chr_bank( m, 0, bank_8k, m->u.bank & 3 );
}

static void mapper029_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	mapper029_apply_mapping( m );
}

static void mapper029_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper029_apply_mapping;
	m->write         = mapper029_write;
}

/* Action 53 (28) */

static void mapper028_apply_mapping( nes_mapper_t* m )
{
	action53_state_t const* const s = &m->u.action53;
	int const mode = s->mode;
	int const outer = s->outer << 1;
	int const mask = (2 << (mode >> 4 & 3)) - 1; /* 16K bank bits not from outer */
	int low, high;
	
	if ( mode & 0x08 )
	{
		int const bank = (outer & ~mask) | (s->inner & mask);
		low  = (mode & 0x04) ? bank : outer;
		high = (mode & 0x04) ? outer | 1 : bank;
	}
	else
	{
		low  = (outer & ~mask) | (s->inner << 1 & mask);
		high = low | 1;
	}
	set_prg_bank( m, 0x8000, bank_16k, low );
	set_prg_bank( m, 0xC000, bank_16k, high );
	set_chr_bank( m, 0, bank_8k, s->chr & 3 );
	
	switch ( mode & 3 )
	{
	case 0: mirror_single( m, 0 ); break;
	case 1: mirror_single( m, 1 ); break;
	case 2: mirror_vert( m );      break;
	case 3: mirror_horiz( m );     break;
	}
}

static void mapper028_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	action53_state_t* const s = &m->u.action53;
	(void) time;
	(void) addr;
	switch ( s->select )
	{
	case 0x00: s->chr   = (uint8_t) data; break;
	case 0x01: s->inner = (uint8_t) data; break;
	case 0x80: s->mode  = (uint8_t) data; break;
	case 0x81: s->outer = (uint8_t) data; break;
	}
	/* the first two also choose the page of one-screen mirroring */
	if ( !(s->select & 0x80) && !(s->mode & 2) )
		s->mode = (uint8_t) ((s->mode & ~1) | (data >> 4 & 1));
	mapper028_apply_mapping( m );
}

static int mapper028_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->u.action53.select = data & 0x81;
	return 1;
}

static void mapper028_reset_state( nes_mapper_t* m )
{
	m->u.action53.outer = 0xFF; /* starts in the last bank */
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static void mapper028_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.action53, sizeof m->u.action53 );
	m->reset_state       = mapper028_reset_state;
	m->apply_mapping     = mapper028_apply_mapping;
	m->write             = mapper028_write;
	m->write_intercepted = mapper028_write_intercepted;
}

/* Irem G-101 */

static void mapper032_reset_state( nes_mapper_t* m )
{
	m->u.m032.prg_bank [ 0 ] = (uint8_t) ~1;
	m->u.m032.prg_bank [ 1 ] = (uint8_t) ~0;
	ENABLE_SRAM( m, 1, 0 );
}

static void mapper032_apply_mapping( nes_mapper_t* m )
{
	mapper32_state_t const* const s = &m->u.m032;
	unsigned i;
	
	if ( s->prg_mode == 0 )
	{
		set_prg_bank( m, 0x8000, bank_8k, s->prg_bank [ 0 ] );
		set_prg_bank( m, 0xA000, bank_8k, s->prg_bank [ 1 ] );
		set_prg_bank( m, 0xC000, bank_8k, ~1 );
		set_prg_bank( m, 0xE000, bank_8k, ~0 );
	}
	else
	{
		set_prg_bank( m, 0xC000, bank_8k, s->prg_bank [ 0 ] );
		set_prg_bank( m, 0xA000, bank_8k, s->prg_bank [ 1 ] );
		set_prg_bank( m, 0x8000, bank_8k, ~1 );
		set_prg_bank( m, 0xE000, bank_8k, ~0 );
	}
	
	for ( i = 0; i < sizeof s->chr_bank; i++ )
		set_chr_bank( m, ( i << 10 ), bank_1k, s->chr_bank [ i ] );
	
	switch ( s->mirr )
	{
	case 0: mirror_vert( m ); break;
	case 1: mirror_horiz( m ); break;
	}
}

static void mapper032_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mapper32_state_t* const s = &m->u.m032;
	(void) time;
	
	switch ( addr & 0xF000 )
	{
	case 0x8000:
		s->prg_bank [ 0 ] = (uint8_t) data;
		switch ( s->prg_mode )
		{
		case 0: set_prg_bank( m, 0x8000, bank_8k, data ); break;
		case 1: set_prg_bank( m, 0xC000, bank_8k, data ); break;
		}
		break;
	case 0x9000:
		s->mirr = data & 1;
		s->prg_mode = ( data >> 1 ) & 1;
		mapper032_apply_mapping( m );
		break;
	case 0xA000:
		s->prg_bank [ 1 ] = (uint8_t) data;
		set_prg_bank( m, 0xA000, bank_8k, data );
		break;
	case 0xB000:
		s->chr_bank [ addr & 0x07 ] = (uint8_t) data;
		set_chr_bank( m, ( addr & 0x07 ) << 10, bank_1k, data );
		break;
	}
}

static void mapper032_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m032, sizeof m->u.m032 );
	m->reset_state   = mapper032_reset_state;
	m->apply_mapping = mapper032_apply_mapping;
	m->write         = mapper032_write;
}

/* Taito TC0190 */

#define TC0190_MIRROR( m, mirr ) {\
	if ( mirr ) mirror_horiz( m );\
	else mirror_vert( m ); }

static void mapper033_apply_mapping( nes_mapper_t* m )
{
	tc0190_state_t const* const s = &m->u.tc0190;
	int i;
	for ( i = 0; i < 2; i++ )
	{
		set_prg_bank( m, 0x8000 + ( i << 13 ), bank_8k, s->preg [ i ] );
		set_chr_bank( m, 0x0000 + ( i << 11 ), bank_2k, s->creg [ i ] );
	}
	
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + ( i << 10 ), bank_1k, s->creg [ 2 + i ] );
	
	TC0190_MIRROR( m, s->mirr )
}

static void mapper033_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	tc0190_state_t* const s = &m->u.tc0190;
	(void) time;
	
	switch ( addr & 0xA003 )
	{
	case 0x8000:
		s->preg [ 0 ] = data & 0x3F;
		s->mirr = data >> 6 & 1;
		set_prg_bank( m, 0x8000, bank_8k, s->preg [ 0 ] );
		TC0190_MIRROR( m, s->mirr )
		break;
	case 0x8001:
		s->preg [ 1 ] = data & 0x3F;
		set_prg_bank( m, 0xA000, bank_8k, s->preg [ 1 ] );
		break;
	case 0x8002: case 0x8003:
		addr &= 0x01;
		s->creg [ addr ] = (uint8_t) data;
		set_chr_bank( m, addr << 11, bank_2k, s->creg [ addr ] );
		break;
	case 0xA000: case 0xA001:
	case 0xA002: case 0xA003:
		addr &= 0x03;
		s->creg [ 2 + addr ] = (uint8_t) data;
		set_chr_bank( m, 0x1000 | ( addr << 10 ), bank_1k, s->creg [ 2 + addr ] );
		break;
	}
}

static void mapper033_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.tc0190, sizeof m->u.tc0190 );
	m->apply_mapping = mapper033_apply_mapping;
	m->write         = mapper033_write;
}

/* Nina-1 (Deadly Towers only) */

static void mapper034_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	set_prg_bank( m, 0x8000, bank_32k, m->u.bank );
}

static void mapper034_apply_mapping( nes_mapper_t* m )
{
	mapper034_write( m, 0, 0, m->u.bank );
}

static void mapper034_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper034_apply_mapping;
	m->write         = mapper034_write;
}

/* NROM-128 4-in-1 multicart ( reset-based ) */

static void mapper060_reset_state( nes_mapper_t* m )
{
	m->u.m060.game_sel = m->u.m060.last_game;
	m->u.m060.game_sel++;
	m->u.m060.game_sel &= 3;
}

static void mapper060_apply_mapping( nes_mapper_t* m )
{
	int const game_sel = m->u.m060.game_sel;
	set_prg_bank( m, 0x8000, bank_16k, game_sel );
	set_prg_bank( m, 0xC000, bank_16k, game_sel );
	set_chr_bank( m, 0, bank_8k, game_sel );
	m->u.m060.last_game = (uint8_t) game_sel;
}

static void mapper060_init( nes_mapper_t* m )
{
	m->u.m060.last_game = 2;
	REGISTER_STATE( m, &m->u.m060.game_sel, 1 );
	m->reset_state   = mapper060_reset_state;
	m->apply_mapping = mapper060_apply_mapping;
}

/* GNROM */

static void mapper066_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int changed = m->u.bank ^ data;
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	
	if ( changed & 0x30 )
		set_prg_bank( m, 0x8000, bank_32k, m->u.bank >> 4 & 3 );
	
	if ( changed & 0x03 )
		set_chr_bank( m, 0, bank_8k, m->u.bank & 3 );
}

static void mapper066_apply_mapping( nes_mapper_t* m )
{
	int b = m->u.bank;
	m->u.bank = (uint8_t) ~b;
	mapper066_write( m, 0, 0, b );
}

static void mapper066_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper066_apply_mapping;
	m->write         = mapper066_write;
}

/* Sunsoft FME-7 */

static void fme7_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_fme7_apu_osc_output( &m->u.fme7.sound, i, b );
}

static void fme7_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_fme7_apu_treble_eq( &m->u.fme7.sound, eq );
}

static void fme7_reset_state( nes_mapper_t* m )
{
	fme7_mapper_t* const s = &m->u.fme7;
	s->s.regs [8] = 0x40; /* wram disabled */
	s->s.irq_count = 0xFFFF;
	nes_fme7_apu_reset( &s->sound );
}

static void fme7_save_state( nes_mapper_t* m, uint8_t* out )
{
	fme7_mapper_t* const s = &m->u.fme7;
	nes_fme7_apu_save_state( &s->sound, &s->s.sound_state );
	memcpy( out, &s->s, sizeof s->s );
	STATE_OUT_LE16( out, fme7_state_t, irq_count );
	STATE_OUT_LE16( out, fme7_state_t, sound_state.delays );
	STATE_OUT_LE16( out, fme7_state_t, sound_state.noise );
	STATE_OUT_LE16( out, fme7_state_t, sound_state.noise_delay );
	STATE_OUT_LE16( out, fme7_state_t, sound_state.env_delay );
	STATE_OUT_LE16( out, fme7_state_t, sound_state.middle );
}

static void fme7_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	fme7_mapper_t* const s = &m->u.fme7;
	default_read_state( m, data, size );
	STATE_IN_LE16( s->s.irq_count );
	STATE_IN_LE16( s->s.sound_state.delays );
	STATE_IN_LE16( s->s.sound_state.noise );
	STATE_IN_LE16( s->s.sound_state.noise_delay );
	STATE_IN_LE16( s->s.sound_state.env_delay );
	STATE_IN_LE16( s->s.sound_state.middle );
	nes_fme7_apu_load_state( &s->sound, &s->s.sound_state );
}

static void fme7_write_register( nes_mapper_t* m, int index, int data )
{
	int prg_bank = index - 0x09;
	m->u.fme7.s.regs [index] = (uint8_t) data;
	
	if ( (unsigned) prg_bank < 3 ) /* most common */
	{
		set_prg_bank( m, 0x8000 | (prg_bank << bank_8k), bank_8k, data );
	}
	else if ( index == 0x08 )
	{
		ENABLE_SRAM( m, (data & 0xC0) == 0xC0, 0 );
		if ( !(data & 0xC0) )
			set_prg_bank( m, 0x6000, bank_8k, data & 0x3F );
	}
	else if ( index < 0x08 )
	{
		set_chr_bank( m, index * 0x400, bank_1k, data );
	}
	else
	{
		if ( data & 2 )
			mirror_single( m, data & 1 );
		else if ( data & 1 )
			mirror_horiz( m );
		else
			mirror_vert( m );
	}
}

static void fme7_apply_mapping( nes_mapper_t* m )
{
	fme7_mapper_t* const s = &m->u.fme7;
	int i;
	s->last_time = 0;
	for ( i = 0; i < (int) sizeof s->s.regs; i++ )
		fme7_write_register( m, i, s->s.regs [i] );
}

static void fme7_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	fme7_mapper_t* const s = &m->u.fme7;
	int new_count = s->s.irq_count - (end_time - s->last_time);
	s->last_time = end_time;
	
	if ( new_count <= 0 && (s->s.irq_mode & 0x81) == 0x81 )
		s->s.irq_pending = 1;
	
	if ( s->s.irq_mode & 0x01 )
		s->s.irq_count = new_count & 0xFFFF;
}

static nes_time_t fme7_next_irq( nes_mapper_t* m, nes_time_t present )
{
	fme7_mapper_t const* const s = &m->u.fme7;
	(void) present;
	if ( s->s.irq_pending )
		return 0;
	
	if ( (s->s.irq_mode & 0x81) == 0x81 )
		return s->last_time + s->s.irq_count + 1;
	
	return NO_IRQ;
}

static void fme7_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	fme7_mapper_t* const s = &m->u.fme7;
	if ( end_time > s->last_time )
		fme7_run_until( m, end_time );
	
	s->last_time -= end_time;
	
	nes_fme7_apu_end_frame( &s->sound, end_time )
}

static void fme7_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	fme7_mapper_t* const s = &m->u.fme7;
	switch ( addr & 0xE000 )
	{
	case 0x8000:
		s->s.command = data & 0x0F;
		break;
	
	case 0xA000:
		if ( s->s.command < 0x0D )
		{
			fme7_write_register( m, s->s.command, data );
		}
		else
		{
			fme7_run_until( m, time );
			switch ( s->s.command )
			{
			case 0x0D:
				s->s.irq_mode = (uint8_t) data;
				s->s.irq_pending = 0;
				IRQ_CHANGED( m );
				break;
			
			case 0x0E:
				s->s.irq_count = (uint16_t) ((s->s.irq_count & 0xFF00) | data);
				break;
			
			case 0x0F:
				s->s.irq_count = (uint16_t) (data << 8 | (s->s.irq_count & 0xFF));
				break;
			}
		}
		break;
	
	case 0xC000:
		nes_fme7_apu_write_latch( &s->sound, data );
		break;
	
	case 0xE000:
		nes_fme7_apu_write_data( &s->sound, time, data );
		break;
	}
}

static void mapper069_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.fme7.s, sizeof m->u.fme7.s );
	nes_fme7_apu_init( &m->u.fme7.sound );
	m->channel_count   = fme7_osc_count;
	m->set_channel_buf = fme7_set_channel_buf;
	m->set_treble      = fme7_set_treble;
	m->reset_state     = fme7_reset_state;
	m->apply_mapping   = fme7_apply_mapping;
	m->write           = fme7_write;
	m->next_irq        = fme7_next_irq;
	m->run_until       = fme7_run_until;
	m->end_frame       = fme7_end_frame;
	m->save_state      = fme7_save_state;
	m->read_state      = fme7_read_state;
}

/* 74x161x162x32: mappers 70 and 152 */

static void mapper070_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int bank;
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) HANDLE_BUS_CONFLICT( addr, data );
	bank = m->u.bank;
	set_prg_bank( m, 0x8000, bank_16k, ( bank >> 4 ) & 0x07 );
	set_chr_bank( m, 0x0000, bank_8k, bank & 0x0F );
	/* only mapper 152 controls mirroring; older dumps of it are marked as
	mapper 70 with four-screen mirroring */
	if ( nes_cart_mapper_code( m->cart ) == 152 || ( nes_cart_mirroring( m->cart ) & 8 ) )
		mirror_single( m, ( bank >> 7 ) & 0x01 );
}

static void mapper070_apply_mapping( nes_mapper_t* m )
{
	mapper070_write( m, 0, 0, m->u.bank );
}

static void mapper070_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper070_apply_mapping;
	m->write         = mapper070_write;
}

/* 74x161x162x32: mapper 86 */

static int mapper086_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int bank;
	(void) time;
	if ( addr != 0x6000 )
		return 0;
	
	m->u.bank = (uint8_t) data;
	bank = m->u.bank;
	set_prg_bank( m, 0x8000, bank_32k, ( bank >> 4 ) & 0x03 );
	set_chr_bank( m, 0x0000, bank_8k, ( ( bank >> 4 ) & 0x04 ) | ( bank & 0x03 ) );
	
	return 1;
}

static void mapper086_reset_state( nes_mapper_t* m )
{
	m->u.bank = (uint8_t) ~0;
}

static void mapper086_apply_mapping( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x6000, 1 );
	mapper086_write_intercepted( m, 0, 0x6000, m->u.bank );
}

static void mapper086_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = mapper086_reset_state;
	m->apply_mapping     = mapper086_apply_mapping;
	m->write_intercepted = mapper086_write_intercepted;
}

/* Camerica */

static void mapper071_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr >= 0xc000 )
	{
		m->u.regs [0] = (uint8_t) data;
		set_prg_bank( m, 0x8000, bank_16k, data );
	}
	else if ( (addr & 0xf000) == 0x9000 )
	{
		m->u.regs [1] = (uint8_t) (0x80 | data);
		mirror_single( m, (data >> 4) & 1 );
	}
}

static void mapper071_apply_mapping( nes_mapper_t* m )
{
	mapper071_write( m, 0, 0xc000, m->u.regs [0] );
	if ( m->u.regs [1] & 0x80 )
		mapper071_write( m, 0, 0x9000, m->u.regs [1] );
}

static void mapper071_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 3 );
	m->apply_mapping = mapper071_apply_mapping;
	m->write         = mapper071_write;
}

/* VRC-3 Konami, Salamander */

static void mapper073_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	set_prg_bank( m, 0x8000, bank_16k, m->u.vrc3.prg_bank );
}

/* The counter counts up, as 16 bits or, with irq_mode set, as 8 */
#define VRC3_IRQ_MASK( s ) ((s)->irq_mode ? 0xFF : 0xFFFF)

static void mapper073_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	vrc3_state_t* const s = &m->u.vrc3;
	if ( s->irq_enable )
	{
		int const mask = VRC3_IRQ_MASK( s );
		int32_t const counter = ( s->irq_counter & mask ) + ( end_time - s->next_time );
		
		if ( counter > mask )
		{
			s->irq_pending = 1;
			s->irq_enable  = s->irq_awk;
			s->irq_counter = (uint16_t) (( s->irq_counter & ~mask ) | ( s->irq_latch & mask ));
		}
		else
			s->irq_counter = (uint16_t) (( s->irq_counter & ~mask ) | counter);
	}
	
	s->next_time = (uint16_t) end_time;
}

static void mapper073_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	vrc3_state_t* const s = &m->u.vrc3;
	if ( end_time > s->next_time )
		mapper073_run_until( m, end_time );
	
	s->next_time -= end_time;
}

static nes_time_t mapper073_next_irq( nes_mapper_t* m, nes_time_t present )
{
	vrc3_state_t const* const s = &m->u.vrc3;
	if ( s->irq_pending )
		return present;
	
	if ( !s->irq_enable )
		return NO_IRQ;
	
	return VRC3_IRQ_MASK( s ) + 1 - ( s->irq_counter & VRC3_IRQ_MASK( s ) ) + s->next_time;
}

#define VRC3_WRITE_IRQ_COUNTER( s, shift, data ) {\
	(s)->irq_latch &= ~( 0xF << (shift) );\
	(s)->irq_latch |= (data) << (shift); }

static void mapper073_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc3_state_t* const s = &m->u.vrc3;
	
	data &= 0xF;
	if ( time > s->next_time )
		mapper073_run_until( m, time );
	
	switch ( addr >> 12 )
	{
		case 0xF:
			s->prg_bank = (uint8_t) data;
			set_prg_bank( m, 0x8000, bank_16k, data );
			break;
		case 0x8: VRC3_WRITE_IRQ_COUNTER( s,  0, data ) break;
		case 0x9: VRC3_WRITE_IRQ_COUNTER( s,  4, data ) break;
		case 0xA: VRC3_WRITE_IRQ_COUNTER( s,  8, data ) break;
		case 0xB: VRC3_WRITE_IRQ_COUNTER( s, 12, data ) break;
		case 0xC:
			s->irq_pending = 0;
			s->irq_awk     = ( data & 1 ) != 0;
			s->irq_enable  = ( data & 2 ) != 0;
			s->irq_mode    = ( data & 4 ) != 0;
			
			if ( s->irq_enable )
				s->irq_counter = s->irq_latch;
			break;
		case 0xD:
			s->irq_pending = 0;
			s->irq_enable  = s->irq_awk;
			break;
	}
	
	IRQ_CHANGED( m );
}

static void mapper073_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.vrc3, sizeof m->u.vrc3 );
	STATE_OUT_LE16( out, vrc3_state_t, irq_latch );
	STATE_OUT_LE16( out, vrc3_state_t, irq_counter );
	STATE_OUT_LE16( out, vrc3_state_t, next_time );
}

static void mapper073_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.vrc3.irq_latch );
	STATE_IN_LE16( m->u.vrc3.irq_counter );
	STATE_IN_LE16( m->u.vrc3.next_time );
	(void) m;
}

static void mapper073_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.vrc3, sizeof m->u.vrc3 );
	m->apply_mapping = mapper073_apply_mapping;
	m->write         = mapper073_write;
	m->next_irq      = mapper073_next_irq;
	m->run_until     = mapper073_run_until;
	m->end_frame     = mapper073_end_frame;
	m->save_state    = mapper073_save_state;
	m->state_loaded  = mapper073_state_loaded;
}

/* VRC-1 Konami */

static void mapper075_update_prg_banks( nes_mapper_t* m )
{
	vrc1_state_t const* const s = &m->u.vrc1;
	set_prg_bank( m, 0x8000, bank_8k, s->prg_banks [ 0 ] );
	set_prg_bank( m, 0xa000, bank_8k, s->prg_banks [ 1 ] );
	set_prg_bank( m, 0xc000, bank_8k, s->prg_banks [ 2 ] );
}

static void mapper075_update_chr_banks( nes_mapper_t* m )
{
	vrc1_state_t const* const s = &m->u.vrc1;
	set_chr_bank( m, 0x0000, bank_4k, s->chr_banks [ 0 ] | s->chr_banks_hi [ 0 ] );
	set_chr_bank( m, 0x1000, bank_4k, s->chr_banks [ 1 ] | s->chr_banks_hi [ 1 ] );
}

static void mapper075_update_mirroring( nes_mapper_t* m )
{
	if ( nes_cart_mapper_code( m->cart ) == 151 )
		return; /* the Vs. System has RAM for all of the nametables */
	if ( m->u.vrc1.mirroring & 1 )
		mirror_horiz( m );
	else
		mirror_vert( m );
}

static void mapper075_apply_mapping( nes_mapper_t* m )
{
	mapper075_update_prg_banks( m );
	mapper075_update_chr_banks( m );
	mapper075_update_mirroring( m );
}

static void mapper075_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc1_state_t* const s = &m->u.vrc1;
	(void) time;
	
	switch ( addr & 0xF000 )
	{
		case 0x8000:
			s->prg_banks [ 0 ] = data & 0xF;
			mapper075_update_prg_banks( m );
			break;
		case 0x9000:
			s->mirroring = data & 1;
			s->chr_banks_hi [ 0 ] = ( data & 2 ) << 3;
			s->chr_banks_hi [ 1 ] = ( data & 4 ) << 2;
			mapper075_update_chr_banks( m );
			mapper075_update_mirroring( m );
			break;
		case 0xa000:
			s->prg_banks [ 1 ] = data & 0xF;
			mapper075_update_prg_banks( m );
			break;
		case 0xc000:
			s->prg_banks [ 2 ] = data & 0xF;
			mapper075_update_prg_banks( m );
			break;
		case 0xe000:
			s->chr_banks [ 0 ] = data & 0xF;
			mapper075_update_chr_banks( m );
			break;
		case 0xf000:
			s->chr_banks [ 1 ] = data & 0xF;
			mapper075_update_chr_banks( m );
			break;
	}
}

static void mapper075_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.vrc1, sizeof m->u.vrc1 );
	m->apply_mapping = mapper075_apply_mapping;
	m->write         = mapper075_write;
}

/* Holy Diver and Uchuusen - Cosmo Carrier.

The lower 8 bits of reg32 are the reg at 8000:ffff; the next two bits are
the autodetected board type: 0 = unknown, 1 = cosmo carrier, 2 = holy diver */

static void mapper078_writeinternal( nes_mapper_t* m, int data, int changed )
{
	int reg = m->u.reg32;
	reg &= 0x300;
	reg |= data;
	m->u.reg32 = reg;
	
	if ( changed & 0x07 )
		set_prg_bank( m, 0x8000, bank_16k, reg & 0x07 );
	if ( changed & 0xf0 )
		set_chr_bank( m, 0x0000, bank_8k, (reg >> 4) & 0x0f );
	if ( changed & 0x08 )
	{
		/* set mirroring based on memorized board type */
		if ( reg & 0x100 )
		{
			mirror_single( m, (reg >> 3) & 1 );
		}
		else if ( reg & 0x200 )
		{
			if ( reg & 0x08 )
				mirror_vert( m );
			else
				mirror_horiz( m );
		}
		else
		{
			/* if you don't set something here, holy diver dumps with 4sc set will
			savestate as 4k NTRAM.  then when you later set H\V mapping, state size mismatch. */
			mirror_single( m, 1 );
		}
	}
}

static void mapper078_reset_state( nes_mapper_t* m )
{
	m->u.reg32 = 0;
}

static void mapper078_apply_mapping( nes_mapper_t* m )
{
	mapper078_writeinternal( m, m->u.reg32, 0xff );
}

static void mapper078_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	/* heuristic: if the first write ever to the register is 0,
	we're on holy diver, otherwise, carrier.  it works for these two games... */
	if ( !(m->u.reg32 & 0x300) )
	{
		m->u.reg32 |= data ? 0x100 : 0x200;
		mapper078_writeinternal( m, data, 0xff );
	}
	else
	{
		mapper078_writeinternal( m, data, m->u.reg32 ^ data );
	}
}

static void mapper078_save_state( nes_mapper_t* m, uint8_t* out )
{
	retro_set_unaligned_32le( out, (uint32_t) m->u.reg32 );
}

static void mapper078_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	m->u.reg32 = (size >= 4) ? (int32_t) (retro_get_unaligned_32le( data ) & 0x3FF) : 0;
	mapper078_apply_mapping( m );
}

static void mapper078_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.reg32, 4 );
	m->reset_state   = mapper078_reset_state;
	m->apply_mapping = mapper078_apply_mapping;
	m->write         = mapper078_write;
	m->save_state    = mapper078_save_state;
	m->read_state    = mapper078_read_state;
}

/* Nina-03 / Nina-06: mappers 79 and 113 */

static void mapper079_write_regs( nes_mapper_t* m )
{
	int const regs = m->u.bank;
	set_prg_bank( m, 0x8000, bank_32k, ( regs >> 3 ) & 0x01 );
	set_chr_bank( m, 0, bank_8k, regs & 0x07 );
}

static void mapper113_write_regs( nes_mapper_t* m )
{
	int const regs = m->u.bank;
	set_prg_bank( m, 0x8000, bank_32k, ( regs >> 3 ) & 0x07 );
	set_chr_bank( m, 0x0000, bank_8k, ( ( regs >> 3 ) & 0x08 ) | ( regs & 0x07 ) );
	if ( regs & 0x80 )
		mirror_vert( m );
	else
		mirror_horiz( m );
}

static void avenina_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x4000, 0x1000 );
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static int mapper079_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x4100 || addr > 0x5FFF )
		return 0;
	
	if ( addr & 0x100 )
		m->u.bank = (uint8_t) data;
	
	mapper079_write_regs( m );
	return 1;
}

static int mapper113_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x4100 || addr > 0x5FFF )
		return 0;
	
	if ( addr & 0x100 )
		m->u.bank = (uint8_t) data;
	
	mapper113_write_regs( m );
	return 1;
}

static void mapper079_apply_mapping( nes_mapper_t* m )
{
	mapper079_write_intercepted( m, 0, 0x4100, m->u.bank );
}

static void mapper113_apply_mapping( nes_mapper_t* m )
{
	mapper113_write_intercepted( m, 0, 0x4100, m->u.bank );
}

static void mapper079_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( ( addr == 0x8000 ) || ( addr & 0xFCB0 ) == 0xFCB0 )
		set_chr_bank( m, 0, bank_8k, data & 0x07 );
}

static void mapper079_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = avenina_reset_state;
	m->apply_mapping     = mapper079_apply_mapping;
	m->write             = mapper079_write;
	m->write_intercepted = mapper079_write_intercepted;
}

static void mapper113_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = avenina_reset_state;
	m->apply_mapping     = mapper113_apply_mapping;
	m->write_intercepted = mapper113_write_intercepted;
}

/* Konami VRC7 */

#define VRC7_RESET_TIMER( s, present ) \
	((void) ((s)->s.next_time = (uint16_t) ((present) + (unsigned) ((0x100 - (s)->s.irq_reload) *\
			(((s)->s.irq_mode & 4) ? 4 : vrc_timer_period)) / 4)))

static void vrc7_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_vrc7_osc_output( &m->u.vrc7.sound, i, b );
}

static void vrc7_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_vrc7_treble_eq( &m->u.vrc7.sound, eq );
}

static void vrc7_save_state( nes_mapper_t* m, uint8_t* out )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	nes_vrc7_save_snapshot( &s->sound, &s->s.sound_state );
	memcpy( out, &s->s, sizeof s->s );
	STATE_OUT_LE16( out, vrc7_state_t, next_time );
}

static void vrc7_state_loaded( nes_mapper_t* m )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	STATE_IN_LE16( s->s.next_time );
	nes_vrc7_load_snapshot( &s->sound, &s->s.sound_state );
}

#define VRC7_WRITE_PRG_BANK( m, bank, data ) {\
	(m)->u.vrc7.s.prg_banks [bank] = (uint8_t) (data);\
	set_prg_bank( m, 0x8000 | ( (bank) << bank_8k ), bank_8k, data ); }

#define VRC7_WRITE_CHR_BANK( m, bank, data ) {\
	(m)->u.vrc7.s.chr_banks [bank] = (uint8_t) (data);\
	set_chr_bank( m, (bank) * 0x400, bank_1k, data ); }

static void vrc7_write_mirroring( nes_mapper_t* m, int data )
{
	m->u.vrc7.s.mirroring = (uint8_t) data;
	
	ENABLE_SRAM( m, data & 128, data & 64 );
	
	if ( data & 2 )
		mirror_single( m, data & 1 );
	else if ( data & 1 )
		mirror_horiz( m );
	else
		mirror_vert( m );
}

static void vrc7_apply_mapping( nes_mapper_t* m )
{
	vrc7_state_t* const s = &m->u.vrc7.s;
	unsigned i;
	
	for ( i = 0; i < sizeof s->prg_banks; i++ )
		VRC7_WRITE_PRG_BANK( m, i, s->prg_banks [i] )
	
	for ( i = 0; i < sizeof s->chr_banks; i++ )
		VRC7_WRITE_CHR_BANK( m, i, s->chr_banks [i] )
	
	vrc7_write_mirroring( m, s->mirroring );
}

static void vrc7_reset_state( nes_mapper_t* m )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	s->s.mirroring = 0;
	
	memset( s->s.prg_banks, 0, sizeof s->s.prg_banks );
	memset( s->s.chr_banks, 0, sizeof s->s.chr_banks );
	memset( &s->s.sound_state, 0, sizeof s->s.sound_state );
	
	s->s.irq_reload = 0;
	s->s.irq_mode = 0;
	
	s->s.irq_pending = 0;
	
	s->s.next_time = 0;
	nes_vrc7_reset( &s->sound );
	
	set_prg_bank( m, 0xE000, bank_8k, last_bank );
	vrc7_apply_mapping( m );
}

static void vrc7_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	if ( s->s.irq_mode & 2 )
	{
		while ( s->s.next_time < end_time )
		{
			s->s.irq_pending = 1;
			VRC7_RESET_TIMER( s, s->s.next_time );
		}
	}
}

static void vrc7_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	vrc7_run_until( m, end_time );
	
	s->s.next_time -= end_time;
	
	nes_vrc7_end_frame( &s->sound, end_time );
}

static nes_time_t vrc7_next_irq( nes_mapper_t* m, nes_time_t present )
{
	vrc7_state_t const* const s = &m->u.vrc7.s;
	if ( s->irq_pending )
		return present;
	
	if ( s->irq_mode & 2 )
		return s->next_time + 1;
	
	return NO_IRQ;
}

static void vrc7_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc7_mapper_t* const s = &m->u.vrc7;
	
	addr |= ( addr & 8 ) << 1;
	
	if ( addr >= 0xe010 )
	{
		/* IRQ */
		vrc7_run_until( m, time );
		switch ( addr & 0xf010 )
		{
			case 0xe010:
				s->s.irq_reload = (uint8_t) data;
				break;
			
			case 0xf000:
				s->s.irq_pending = 0;
				s->s.irq_mode = (uint8_t) data;
				if ( data & 2 )
					VRC7_RESET_TIMER( s, time );
				break;
			
			case 0xf010:
				s->s.irq_pending = 0;
				s->s.irq_mode = (s->s.irq_mode & ~2) | ((s->s.irq_mode << 1) & 2);
				break;
		}
		
		IRQ_CHANGED( m );
	}
	else if ( ( unsigned ) ( addr - 0xa000 ) < 0x4000 )
	{
		int const bank = ((addr >> 4) & 1) | (((addr - 0xa000) >> 11) & ~1);
		VRC7_WRITE_CHR_BANK( m, bank, data )
	}
	else switch ( addr & 0xf010 )
	{
		case 0x8000: VRC7_WRITE_PRG_BANK( m, 0, data ) break;
		case 0x8010: VRC7_WRITE_PRG_BANK( m, 1, data ) break;
		case 0x9000: VRC7_WRITE_PRG_BANK( m, 2, data ) break;
		
		case 0xe000:
			vrc7_write_mirroring( m, data );
			nes_vrc7_enable( &s->sound, time, !(data & 0x40) );
			break;
		
		case 0x9010:
			if ( addr & 0x20 )
				nes_vrc7_write_data( &s->sound, time, data );
			else
				nes_vrc7_write_reg( &s->sound, data );
			break;
	}
}

static void mapper085_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.vrc7.s, sizeof m->u.vrc7.s );
	nes_vrc7_init( &m->u.vrc7.sound );
	m->channel_count   = vrc7_osc_count;
	m->set_channel_buf = vrc7_set_channel_buf;
	m->set_treble      = vrc7_set_treble;
	m->reset_state     = vrc7_reset_state;
	m->apply_mapping   = vrc7_apply_mapping;
	m->write           = vrc7_write;
	m->next_irq        = vrc7_next_irq;
	m->run_until       = vrc7_run_until;
	m->end_frame       = vrc7_end_frame;
	m->save_state      = vrc7_save_state;
	m->state_loaded    = vrc7_state_loaded;
}

/* Jaleco/Konami/Taito */

static int mapper087_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	
	m->u.bank = (uint8_t) data;
	/* the two bits are wired in reverse order */
	set_chr_bank( m, 0, bank_8k, ( data >> 1 & 1 ) | ( data << 1 & 2 ) );
	return 1;
}

static void mapper087_apply_mapping( nes_mapper_t* m )
{
	mapper087_write_intercepted( m, 0, 0x6000, m->u.bank );
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper087_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping     = mapper087_apply_mapping;
	m->write_intercepted = mapper087_write_intercepted;
}

/* Namco 34x3: mappers 88 and 154 */

static void namco_34x3_apply_banks( nes_mapper_t* m )
{
	namco_34x3_state_t const* const s = &m->u.namco_34x3;
	int i;
	set_chr_bank( m, 0x0000, bank_2k, s->bank [ 0 ] );
	set_chr_bank( m, 0x0800, bank_2k, s->bank [ 1 ] );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + ( i << 10 ), bank_1k, s->bank [ i + 2 ] );
	
	set_prg_bank( m, 0x8000, bank_8k, s->bank [ 6 ] );
	set_prg_bank( m, 0xA000, bank_8k, s->bank [ 7 ] );
	set_prg_bank( m, 0xC000, bank_8k, ~1 );
	set_prg_bank( m, 0xE000, bank_8k, ~0 );
}

static void mapper154_apply_mapping( nes_mapper_t* m )
{
	namco_34x3_apply_banks( m );
	mirror_single( m, m->u.namco_34x3.mirr );
}

/* Bank data write at $8001; 'chr_or' is set in the 1K CHR bank numbers */
static void namco_34x3_write_bank( nes_mapper_t* m, int data, int chr_or )
{
	namco_34x3_state_t* const s = &m->u.namco_34x3;
	int mode;
	
	s->mode &= 0x07;
	mode = s->mode;
	switch ( mode )
	{
	case 0: case 1:
		s->bank [ mode ] = (uint8_t) (data >> 1);
		set_chr_bank( m, 0x0000 + ( mode << 11 ), bank_2k, s->bank [ mode ] );
		break;
	case 2: case 3: case 4: case 5:
		s->bank [ mode ] = (uint8_t) (data | chr_or);
		set_chr_bank( m, 0x1000 + ( ( mode - 2 ) << 10 ), bank_1k, s->bank [ mode ] );
		break;
	case 6: case 7:
		s->bank [ mode ] = (uint8_t) data;
		set_prg_bank( m, 0x8000 + ( ( mode - 6 ) << 13 ), bank_8k, s->bank [ mode ] );
		break;
	}
}

static void mapper088_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	namco_34x3_state_t* const s = &m->u.namco_34x3;
	(void) time;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		s->mode = (uint8_t) data;
		s->mirr = ( data >> 6 ) & 0x01;
		break;
	case 0x8001:
		namco_34x3_write_bank( m, data, 0x40 );
		break;
	case 0xC000:
		s->mirr = ( data >> 6 ) & 0x01;
		break;
	}
}

static void mapper154_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mapper088_write( m, time, addr, data );
	switch ( addr & 0xE001 )
	{
	case 0x8000:
	case 0xC000:
		mirror_single( m, m->u.namco_34x3.mirr );
		break;
	}
}

static void mapper088_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.namco_34x3, sizeof m->u.namco_34x3 );
	m->apply_mapping = namco_34x3_apply_banks;
	m->write         = mapper088_write;
}

static void mapper154_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.namco_34x3, sizeof m->u.namco_34x3 );
	m->apply_mapping = mapper154_apply_mapping;
	m->write         = mapper154_write;
}

/* Namco 34xx */

static void mapper206_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		m->u.namco_34x3.mode = (uint8_t) data;
		break;
	case 0x8001:
		namco_34x3_write_bank( m, data, 0 );
		break;
	}
}

static void mapper206_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.namco_34x3, sizeof m->u.namco_34x3 );
	m->apply_mapping = namco_34x3_apply_banks;
	m->write         = mapper206_write;
}

/* Sunsoft-2b */

static void mapper089_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) HANDLE_BUS_CONFLICT( addr, data );
	set_chr_bank( m, 0x0000, bank_8k, ( ( data >> 4 ) & 0x08 ) | ( data & 0x07 ) );
	set_prg_bank( m, 0x8000, bank_16k, ( data >> 4 ) & 0x07 );
	mirror_single( m, ( data >> 3 ) & 1 );
}

static void mapper089_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	mapper089_write( m, 0, 0x8000, m->u.bank );
}

static void mapper089_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper089_apply_mapping;
	m->write         = mapper089_write;
}

/* Sunsoft-2a */

static void mapper093_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) HANDLE_BUS_CONFLICT( addr, data );
	set_chr_bank( m, 0x0000, bank_8k, data & 0x0F );
	set_prg_bank( m, 0x8000, bank_16k, ( data >> 4 ) & 0x07 );
}

static void mapper093_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	mapper093_write( m, 0, 0x8000, m->u.bank );
}

static void mapper093_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper093_apply_mapping;
	m->write         = mapper093_write;
}

/* HVC-UN1ROM */

static void mapper094_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	set_prg_bank( m, 0x8000, bank_16k, m->u.bank >> 2 );
}

static void mapper094_apply_mapping( nes_mapper_t* m )
{
	mapper094_write( m, 0, 0, m->u.bank );
}

static void mapper094_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper094_apply_mapping;
	m->write         = mapper094_write;
}

/* Irem TAM-S1 */

static void mapper097_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int bank;
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	bank = m->u.bank;
	set_prg_bank( m, 0x8000, bank_16k, ~0 );
	set_prg_bank( m, 0xC000, bank_16k, bank & 0x1F );
	
	if ( bank & 0x80 )
		mirror_vert( m );
	else
		mirror_horiz( m );
}

static void mapper097_reset_state( nes_mapper_t* m )
{
	m->u.bank = (uint8_t) ~0;
}

static void mapper097_apply_mapping( nes_mapper_t* m )
{
	mapper097_write( m, 0, 0, m->u.bank );
}

static void mapper097_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state   = mapper097_reset_state;
	m->apply_mapping = mapper097_apply_mapping;
	m->write         = mapper097_write;
}

/* Jaleco JF-11 and JF-14 */

static int mapper140_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	
	m->u.bank = (uint8_t) data;
	set_prg_bank( m, 0x8000, bank_32k, data >> 4 );
	set_chr_bank( m, 0, bank_8k, data );
	
	return 1;
}

static void mapper140_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x6000, 1 );
}

static void mapper140_apply_mapping( nes_mapper_t* m )
{
	mapper140_write_intercepted( m, 0, 0x6000, m->u.bank );
}

static void mapper140_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = mapper140_reset_state;
	m->apply_mapping     = mapper140_apply_mapping;
	m->write_intercepted = mapper140_write_intercepted;
}

/* DIS23C01 DAOU ROM CONTROLLER */

static void mapper156_apply_mapping( nes_mapper_t* m )
{
	m156_state_t const* const s = &m->u.m156;
	int i;
	mirror_single( m, 0 );
	set_prg_bank( m, 0x8000, bank_16k, s->prg_bank );
	
	for ( i = 0; i < (int) sizeof s->chr_banks; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, s->chr_banks [i] );
}

static void mapper156_reset_state( nes_mapper_t* m )
{
	m156_state_t* const s = &m->u.m156;
	unsigned i;
	s->prg_bank = 0;
	for ( i = 0; i < 8; i++ )
		s->chr_banks [i] = (uint8_t) i;
	ENABLE_SRAM( m, 1, 0 );
	mapper156_apply_mapping( m );
}

static void mapper156_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	m156_state_t* const s = &m->u.m156;
	unsigned reg = addr - 0xC000;
	(void) time;
	
	if ( addr == 0xC010 )
	{
		s->prg_bank = (uint8_t) data;
		set_prg_bank( m, 0x8000, bank_16k, data );
	}
	else if ( reg < 4 )
	{
		s->chr_banks [reg] = (uint8_t) data;
		set_chr_bank( m, reg * 0x400, bank_1k, data );
	}
	else if ( ( reg - 8 ) < 4 )
	{
		reg -= 4;
		s->chr_banks [reg] = (uint8_t) data;
		set_chr_bank( m, reg * 0x400, bank_1k, data );
	}
}

static void mapper156_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m156, sizeof m->u.m156 );
	m->reset_state   = mapper156_reset_state;
	m->apply_mapping = mapper156_apply_mapping;
	m->write         = mapper156_write;
}

/* UxROM (inverted) */

static void mapper180_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	set_prg_bank( m, 0xC000, bank_16k, data );
}

static void mapper180_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_16k, 0 );
	mapper180_write( m, 0, 0, m->u.bank );
}

static void mapper180_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper180_apply_mapping;
	m->write         = mapper180_write;
}

/* Sunsoft-1 */

static int mapper184_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr != 0x6000 )
		return 0;
	
	m->u.bank = (uint8_t) data;
	set_chr_bank( m, 0x0000, bank_4k, data & 0x07 );
	set_chr_bank( m, 0x1000, bank_4k, ( data >> 4 ) & 0x07 );
	
	return 1;
}

static void mapper184_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, 0 );
	INTERCEPT_WRITES( m, 0x6000, 1 );
	mapper184_write_intercepted( m, 0, 0x6000, m->u.bank );
}

static void mapper184_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping     = mapper184_apply_mapping;
	m->write_intercepted = mapper184_write_intercepted;
}

/* Magic Kid Googoo */

static void mapper190_apply_mapping( nes_mapper_t* m )
{
	mirror_vert( m );
	ENABLE_SRAM( m, 1, 0 );
	set_prg_bank( m, 0xc000, bank_16k, 0 );
}

static void mapper190_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	switch ( addr >> 12 )
	{
		case 0x8:
		case 0x9:
		case 0xc:
		case 0xd:
			set_prg_bank( m, 0x8000, bank_16k, ( ( ( addr >> 11 ) & 8 ) | ( data & 7 ) ) );
			break;
		case 0xa:
		case 0xb:
			set_chr_bank( m, ( addr & 3 ) * 0x800, bank_2k, data );
			break;
	}
}

static void mapper190_init( nes_mapper_t* m )
{
	m->apply_mapping = mapper190_apply_mapping;
	m->write         = mapper190_write;
}

/* NTDEC TC-112 */

static int mapper193_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	if ( addr < 0x6000 || addr > 0x6003 )
		return 0;
	
	regs [ addr & 0x03 ] = (uint8_t) data;
	switch ( addr & 0x03 )
	{
	case 0: set_chr_bank( m, 0x0000, bank_4k, regs [ 0 ] >> 2 ); break;
	case 1: set_chr_bank( m, 0x1000, bank_2k, regs [ 1 ] >> 1 ); break;
	case 2: set_chr_bank( m, 0x1800, bank_2k, regs [ 2 ] >> 1 ); break;
	case 3: set_prg_bank( m, 0x8000, bank_8k, regs [ 3 ] ); break;
	}
	
	return 1;
}

static void mapper193_apply_mapping( nes_mapper_t* m )
{
	unsigned i;
	for ( i = 0; i < 4; i++ )
		mapper193_write_intercepted( m, 0, 0x6000 + i, m->u.regs [ i ] );
	
	set_prg_bank( m, 0xA000, bank_8k, ~2 );
	set_prg_bank( m, 0xC000, bank_8k, ~1 );
	set_prg_bank( m, 0xE000, bank_8k, ~0 );
	
	INTERCEPT_WRITES( m, 0x6000, 0x03 );
}

static void mapper193_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 4 );
	m->apply_mapping     = mapper193_apply_mapping;
	m->write_intercepted = mapper193_write_intercepted;
}

/* Taito X1-005 ( Rev. B ) */

#define X1005_MIRROR( m, s ) \
	mirror_manual( m, (s)->nametable [ 0 ], (s)->nametable [ 0 ], (s)->nametable [ 1 ], (s)->nametable [ 1 ] )

static void mapper207_apply_mapping( nes_mapper_t* m )
{
	taito_x1005_state_t const* const s = &m->u.x1005;
	int i;
	INTERCEPT_WRITES( m, 0x7EF0, 1 );
	
	for ( i = 0; i < 3; i++ )
		set_prg_bank( m, 0x8000 + ( i << 13 ), bank_8k, s->preg [ i ] );
	for ( i = 0; i < 2; i++ )
		set_chr_bank( m, 0x0000 + ( i << 11 ), bank_2k, s->creg [ i ] >> 1 );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + ( i << 10 ), bank_1k, s->creg [ 2 + i ] );
	X1005_MIRROR( m, s );
}

static int mapper207_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	taito_x1005_state_t* const s = &m->u.x1005;
	(void) time;
	
	if ( addr < 0x7EF0 || addr > 0x7EFF )
		return 0;
	
	if ( ( addr & 0x0F ) < 6 )
	{
		s->creg [ addr & 0x07 ] = (uint8_t) data;
		if ( ( addr & 0x0F ) < 2 )
		{
			s->nametable [ addr & 0x01 ] = (uint8_t) (data >> 7);
			X1005_MIRROR( m, s );
			set_chr_bank( m, ( addr << 11 ) & 0x800, bank_2k, s->creg [ addr & 0x01 ] >> 1 );
			return 1;
		}
		
		set_chr_bank( m, 0x1000 | ( ( addr - 0x7EF2 ) << 10 ), bank_1k, s->creg [ addr & 0x07 ] );
		return 1;
	}
	
	if ( addr < 0x7EFA )
		return 1; /* RAM enable and the like */
	
	addr = ( addr - 0x7EFA ) >> 1;
	s->preg [ addr ] = (uint8_t) data;
	set_prg_bank( m, 0x8000 | ( addr << 13 ), bank_8k, s->preg [ addr ] );
	
	return 1;
}

static void mapper207_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.x1005, sizeof m->u.x1005 );
	m->apply_mapping     = mapper207_apply_mapping;
	m->write_intercepted = mapper207_write_intercepted;
}

/* Quattro */

static void mapper232_apply_mapping( nes_mapper_t* m )
{
	int bank = m->u.regs [0] >> 1 & 0x0c;
	set_prg_bank( m, 0x8000, bank_16k, bank + (m->u.regs [1] & 3) );
	set_prg_bank( m, 0xC000, bank_16k, bank + 3 );
}

static void mapper232_reset_state( nes_mapper_t* m )
{
	m->u.regs [0] = 0;
	m->u.regs [1] = 3;
}

static void mapper232_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0xc000 )
		m->u.regs [0] = (uint8_t) data;
	else
		m->u.regs [1] = (uint8_t) data;
	mapper232_apply_mapping( m );
}

static void mapper232_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 2 );
	m->reset_state   = mapper232_reset_state;
	m->apply_mapping = mapper232_apply_mapping;
	m->write         = mapper232_write;
}

/* https://www.nesdev.org/wiki/INES_Mapper240 */

static int mapper240_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x4020 || addr > 0x5FFF )
		return 0;
	
	m->u.bank = (uint8_t) data;
	set_chr_bank( m, 0x0000, bank_8k, data & 0x0F );
	set_prg_bank( m, 0x8000, bank_32k, data >> 4 );
	
	return 1;
}

static void mapper240_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	INTERCEPT_WRITES( m, 0x4020, 1 );
	mapper240_write_intercepted( m, 0, 0x4120, m->u.bank );
}

static void mapper240_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping     = mapper240_apply_mapping;
	m->write_intercepted = mapper240_write_intercepted;
}

/* https://www.nesdev.org/wiki/INES_Mapper241 */

static void mapper241_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	set_prg_bank( m, 0x8000, bank_32k, m->u.bank );
}

static void mapper241_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	mapper241_write( m, 0, 0, m->u.bank );
}

static void mapper241_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper241_apply_mapping;
	m->write         = mapper241_write;
}

/* https://www.nesdev.org/wiki/INES_Mapper244 */

static void mapper244_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, m->u.m244.preg );
	set_chr_bank( m, 0x0000, bank_8k, m->u.m244.creg );
}

static void mapper244_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	if ( addr >= 0x8065 && addr <= 0x80A4 )
	{
		m->u.m244.preg = ( addr - 0x8065 ) & 0x03;
		set_prg_bank( m, 0x8000, bank_32k, m->u.m244.preg );
	}
	
	if ( addr >= 0x80A5 && addr <= 0x80E4 )
	{
		m->u.m244.creg = ( addr - 0x80A5 ) & 0x07;
		set_chr_bank( m, 0x0000, bank_8k, m->u.m244.creg );
	}
}

static void mapper244_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m244, sizeof m->u.m244 );
	m->apply_mapping = mapper244_apply_mapping;
	m->write         = mapper244_write;
}

/* https://www.nesdev.org/wiki/INES_Mapper246 */

static int mapper246_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int bank = addr & 0x07;
	(void) time;
	
	if ( addr < 0x6000 || addr > 0x67FF )
		return 0;
	
	m->u.regs [ bank ] = (uint8_t) data;
	if ( bank < 4 )
	{
		set_prg_bank( m, 0x8000 + ( bank << 13 ), bank_8k, data );
		return 1;
	}
	
	set_chr_bank( m, 0x0000 + ( ( bank & 0x03 ) << 11 ), bank_2k, data );
	
	return 1;
}

static void mapper246_reset_state( nes_mapper_t* m )
{
	m->u.regs [ 3 ] = (uint8_t) ~0;
}

static void mapper246_apply_mapping( nes_mapper_t* m )
{
	unsigned i;
	ENABLE_SRAM( m, 1, 0 );
	INTERCEPT_WRITES( m, 0x6000, 0x07 );
	for ( i = 0; i < 8; i++ )
		mapper246_write_intercepted( m, 0, 0x6000 + i, m->u.regs [ i ] );
}

static void mapper246_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 8 );
	m->reset_state       = mapper246_reset_state;
	m->apply_mapping     = mapper246_apply_mapping;
	m->write_intercepted = mapper246_write_intercepted;
}

/* Boards with a single latch, mostly multicarts. The address of the last
write to $8000-$FFFF is in the low 16 bits of reg32 and its data above. */

#define LATCH_ADDR( m ) ((m)->u.reg32 & 0xFFFF)
#define LATCH_DATA( m ) ((m)->u.reg32 >> 16 & 0xFF)

/* Map the same 16K at $8000 and $C000 */
#define SET_PRG_16K_TWICE( m, bank ) {\
	set_prg_bank( m, 0x8000, bank_16k, bank );\
	set_prg_bank( m, 0xC000, bank_16k, bank ); }

#define MIRROR_HV( m, horiz ) {\
	if ( horiz ) mirror_horiz( m );\
	else mirror_vert( m ); }

static void latch_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.reg32 = (int32_t) (addr & 0xFFFF) | (int32_t) (data & 0xFF) << 16;
	m->apply_mapping( m );
}

static void latch_save_state( nes_mapper_t* m, uint8_t* out )
{
	retro_set_unaligned_32le( out, (uint32_t) m->u.reg32 );
}

static void latch_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	m->u.reg32 = (size >= 4) ? (int32_t) (retro_get_unaligned_32le( data ) & 0xFFFFFF) : 0;
	m->apply_mapping( m );
}

static void latch_init( nes_mapper_t* m, void (*apply_mapping)( nes_mapper_t* ) )
{
	REGISTER_STATE( m, &m->u.reg32, 4 );
	m->apply_mapping = apply_mapping;
	m->write         = latch_write;
	m->save_state    = latch_save_state;
	m->read_state    = latch_read_state;
}

static void mapper200_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	SET_PRG_16K_TWICE( m, addr & 7 )
	set_chr_bank( m, 0, bank_8k, addr & 7 );
	MIRROR_HV( m, addr & 8 )
}

static void mapper201_apply_mapping( nes_mapper_t* m )
{
	int const bank = LATCH_ADDR( m ) & 0xFF;
	set_prg_bank( m, 0x8000, bank_32k, bank );
	set_chr_bank( m, 0, bank_8k, bank );
}

static void mapper202_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int const bank = addr >> 1 & 7;
	if ( (addr & 9) == 9 )
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	else
		SET_PRG_16K_TWICE( m, bank )
	set_chr_bank( m, 0, bank_8k, bank );
	MIRROR_HV( m, addr & 1 )
}

static void mapper203_apply_mapping( nes_mapper_t* m )
{
	int const data = LATCH_DATA( m );
	SET_PRG_16K_TWICE( m, data >> 2 )
	set_chr_bank( m, 0, bank_8k, data & 3 );
}

static void mapper212_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	if ( addr & 0x4000 )
		set_prg_bank( m, 0x8000, bank_32k, addr >> 1 & 3 );
	else
		SET_PRG_16K_TWICE( m, addr & 7 )
	set_chr_bank( m, 0, bank_8k, addr & 7 );
	MIRROR_HV( m, addr & 8 )
}

/* 213 is another number for the same board */
static void mapper058_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	if ( addr & 0x40 )
		SET_PRG_16K_TWICE( m, addr & 7 )
	else
		set_prg_bank( m, 0x8000, bank_32k, addr >> 1 & 3 );
	set_chr_bank( m, 0, bank_8k, addr >> 3 & 7 );
	MIRROR_HV( m, addr & 0x80 )
}

/* Mappers 227 and 242 differ only in that the latter has fewer PRG lines */
static void latch_227_map( nes_mapper_t* m, int bank )
{
	int const addr = LATCH_ADDR( m );
	if ( addr & 0x80 )
	{
		if ( addr & 1 )
			set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
		else
			SET_PRG_16K_TWICE( m, bank )
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, (addr & 0x200) ? bank | 7 : bank & ~7 );
	}
	set_chr_bank( m, 0, bank_8k, 0 );
	MIRROR_HV( m, addr & 2 )
}

static void mapper227_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int bank = (addr >> 2 & 0x1F) | (addr >> 3 & 0x20);
	if ( (addr & 0x81) == 1 )
		bank &= ~1;
	latch_227_map( m, bank );
}

static void mapper242_apply_mapping( nes_mapper_t* m )
{
	latch_227_map( m, LATCH_ADDR( m ) >> 2 & 0x1F );
}

static void mapper228_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int bank = addr >> 6 & 0x7F; /* in 16K; the top two bits select a chip */
	if ( bank >= 0x60 )
		bank -= 0x20; /* there is no chip 2, and chip 3 follows chip 1 in the file */
	if ( addr & 0x20 )
		SET_PRG_16K_TWICE( m, bank )
	else
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	set_chr_bank( m, 0, bank_8k, (addr & 0x0F) << 2 | (LATCH_DATA( m ) & 3) );
	MIRROR_HV( m, addr & 0x2000 )
}

static void mapper229_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	if ( addr & 0x1E )
		SET_PRG_16K_TWICE( m, addr & 0x1F )
	else
		set_prg_bank( m, 0x8000, bank_32k, 0 );
	set_chr_bank( m, 0, bank_8k, addr & 0xFF );
	MIRROR_HV( m, addr & 0x20 )
}

static void mapper231_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int const bank = addr & 0x1E;
	set_prg_bank( m, 0x8000, bank_16k, bank );
	set_prg_bank( m, 0xC000, bank_16k, bank | (addr >> 5 & 1) );
	set_chr_bank( m, 0, bank_8k, 0 );
	MIRROR_HV( m, addr & 0x80 )
}

static void mapper058_init( nes_mapper_t* m ) { latch_init( m, mapper058_apply_mapping ); }
static void mapper200_init( nes_mapper_t* m ) { latch_init( m, mapper200_apply_mapping ); }
static void mapper201_init( nes_mapper_t* m ) { latch_init( m, mapper201_apply_mapping ); }
static void mapper202_init( nes_mapper_t* m ) { latch_init( m, mapper202_apply_mapping ); }
static void mapper203_init( nes_mapper_t* m ) { latch_init( m, mapper203_apply_mapping ); }
static void mapper212_init( nes_mapper_t* m ) { latch_init( m, mapper212_apply_mapping ); }
static void mapper227_init( nes_mapper_t* m ) { latch_init( m, mapper227_apply_mapping ); }
static void mapper228_init( nes_mapper_t* m ) { latch_init( m, mapper228_apply_mapping ); }
static void mapper229_init( nes_mapper_t* m ) { latch_init( m, mapper229_apply_mapping ); }
static void mapper231_init( nes_mapper_t* m ) { latch_init( m, mapper231_apply_mapping ); }
static void mapper242_init( nes_mapper_t* m ) { latch_init( m, mapper242_apply_mapping ); }

/* Multicart 226: two data latches. A 1.5M cartridge has its three 512K chips
at positions 0, 2 and 3. */

static void mapper226_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int chip = (regs [0] >> 7) | (regs [1] & 1) << 1;
	int bank;
	if ( chip && m->cart->prg_size == 0x180000 )
		chip--;
	bank = chip << 5 | (regs [0] & 0x1F);
	if ( regs [0] & 0x20 )
		SET_PRG_16K_TWICE( m, bank )
	else
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	set_chr_bank( m, 0, bank_8k, 0 );
	MIRROR_HV( m, !(regs [0] & 0x40) )
}

static void mapper226_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [addr & 1] = (uint8_t) data;
	mapper226_apply_mapping( m );
}

static void mapper226_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 2 );
	m->apply_mapping = mapper226_apply_mapping;
	m->write         = mapper226_write;
}

/* Multicart 225: address latch and four nybbles of RAM at $5800-$5FFF */

static void mapper225_apply_mapping( nes_mapper_t* m )
{
	int const addr = m->u.regs [0] | m->u.regs [1] << 8;
	int const high = addr >> 8 & 0x40;
	int const bank = high | (addr >> 6 & 0x3F);
	if ( addr & 0x1000 )
		SET_PRG_16K_TWICE( m, bank )
	else
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	set_chr_bank( m, 0, bank_8k, high | (addr & 0x3F) );
	MIRROR_HV( m, addr & 0x2000 )
}

static void mapper225_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( nes_cart_mapper_code( m->cart ) == 255 ) /* has two CHR bits in the data */
		addr = (addr & ~3) | (data & 3);
	m->u.regs [0] = (uint8_t) addr;
	m->u.regs [1] = (uint8_t) (addr >> 8);
	mapper225_apply_mapping( m );
}

static int mapper225_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF800) != 0x5800 )
		return 0;
	m->u.regs [4 + (addr & 3)] = data & 0x0F;
	return 1;
}

static int mapper225_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( (addr & 0xF800) != 0x5800 )
		return -1;
	return m->u.regs [4 + (addr & 3)];
}

static void mapper225_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x5800, 0x800 );
	INTERCEPT_READS( m, 0x5800, 0x800 );
}

static void mapper225_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 8 );
	m->reset_state       = mapper225_reset_state;
	m->apply_mapping     = mapper225_apply_mapping;
	m->write             = mapper225_write;
	m->write_intercepted = mapper225_write_intercepted;
	m->read              = mapper225_read;
}

/* Boards of banks alone, which have no interrupts or RAM of their own */

static void nrom_map( nes_mapper_t* m, int bank, int is_32k )
{
	if ( is_32k )
		set_prg_bank( m, 0x8000, bank_32k, bank >> 1 );
	else
		SET_PRG_16K_TWICE( m, bank )
}

/* Have $8000-$FFFF read as something else than PRG. Costs other games nothing,
unlike a read function there would. */
static uint8_t* map_prg_image( nes_mapper_t* m )
{
	nes_cpu_map_code( &m->emu->cpu, 0x8000, 0x8000, m->emu->extra_ram );
	return m->emu->extra_ram;
}

static void map_open_bus( nes_mapper_t* m )
{
	uint8_t* const image = map_prg_image( m );
	int i;
	for ( i = 0; i < 0x80; i++ )
		memset( image + i * 0x100, 0x80 + i, 0x100 );
}

/* PRG as mapped now, with the address bits of mask read as those of jumpers */
static uint8_t* map_jumpers( nes_mapper_t* m, int mask, int jumpers )
{
	uint8_t* const image = m->emu->extra_ram;
	int i;
	for ( i = 0; i < 0x8000; i++ )
		image [i] = nes_cpu_get_code( &m->emu->cpu, 0x8000 + ((i & ~mask) | jumpers) ) [0];
	return map_prg_image( m );
}

#define map_masked_prg( m, mask ) map_jumpers( m, mask, 0 )

/* One register, of data */

static void register_board_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.bank;
	int prg = 0; /* 32K */
	int chr = 0; /* 8K */
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 101: chr = data; break;
	case 107: prg = data >> 1; chr = data; break;
	case 133: prg = data >> 2 & 1; chr = data & 3; break;
	case 144: prg = data & 0x0F; chr = data >> 4; break;
	case 145:
	case 149: chr = data >> 7; break;
	case 146:
	case 148: prg = data >> 3 & 1; chr = data & 7; break;
	case 160: chr = data & 1; break;
	case 177:
		prg = data & 0x1F;
		ENABLE_SRAM( m, 1, 0 );
		MIRROR_HV( m, data & 0x20 )
		break;
	}
	set_prg_bank( m, 0x8000, bank_32k, prg );
	set_chr_bank( m, 0, bank_8k, chr );
}

static void register_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( nes_cart_mapper_code( m->cart ) == 144 ) /* the ROM wins; its low bit always */
		data = nes_cpu_get_code( &m->emu->cpu, addr ) [0] & (data | 1);
	m->u.bank = (uint8_t) data;
	register_board_apply_mapping( m );
}

/* 101 has it at $6000, others at $4100 */
static int register_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (nes_cart_mapper_code( m->cart ) == 101) ? (addr & 0xE000) != 0x6000 : (addr & 0xE100) != 0x4100 )
		return 0;
	m->u.bank = (uint8_t) data;
	register_board_apply_mapping( m );
	return 1;
}

static void register_board_reset_state( nes_mapper_t* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 101:
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		/* fall through */
	case 107:
		m->u.bank = 0xFF;
		break;
	}
}

static void register_board_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state   = register_board_reset_state;
	m->apply_mapping = register_board_apply_mapping;
	m->write         = register_board_write;
}

static void mapper101_init( nes_mapper_t* m )
{
	register_board_init( m );
	m->write             = NULL;
	m->write_intercepted = register_board_write_intercepted;
}

static void sachen_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x4000, 0x4000 );
	INTERCEPT_READS( m, 0x4000, 0x4000 );
}

static void sachen_register_init( nes_mapper_t* m )
{
	mapper101_init( m );
	m->reset_state = sachen_reset_state;
}

/* 143: PRG and CHR as in NROM, and something to read at $4100 */
static int mapper143_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return ((addr & 0xE100) == 0x4100) ? (int) (0x40 | (~addr & 0x3F)) : -1;
}

static void mapper143_init( nes_mapper_t* m )
{
	m->reset_state = sachen_reset_state;
	m->read        = mapper143_read;
}

/* One latch of the address, of the data too on some */

static void mapper059_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	nrom_map( m, addr >> 4 & 7, !(addr & 0x80) );
	set_chr_bank( m, 0, bank_8k, addr & 7 );
	MIRROR_HV( m, addr & 8 )
	if ( addr & 0x100 ) /* jumpers, which are at 0 */
		memset( map_prg_image( m ), 0, 0x8000 );
}

static void mapper059_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( !(LATCH_ADDR( m ) & 0x200) ) /* locked */
		latch_write( m, time, addr, data );
}

static void mapper061_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	nrom_map( m, (addr << 1 & 0x1E) | (addr >> 5 & 1), !(addr & 0x10) );
	if ( m->cart->submapper == 1 )
		set_chr_bank( m, 0, bank_8k, (addr >> 7 & 0xFE) | (addr >> 6 & 1) );
	else
		set_chr_bank( m, 0, bank_8k, addr >> 8 );
	MIRROR_HV( m, addr & 0x80 )
}

static void mapper062_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	nrom_map( m, (addr & 0x40) | (addr >> 8 & 0x3F), !(addr & 0x20) );
	set_chr_bank( m, 0, bank_8k, (addr & 0x1F) << 2 | (LATCH_DATA( m ) & 3) );
	MIRROR_HV( m, addr & 0x80 )
}

/* its menu counts games by which banks are open bus */
static void mapper063_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int const is_1 = (m->cart->submapper == 1);
	int const bank = addr >> 2 & (is_1 ? 0x7F : 0xFF);
	if ( bank >= m->cart->prg_size / 0x4000 )
		map_open_bus( m );
	else
		nrom_map( m, bank, addr & 2 );
	set_chr_bank( m, 0, bank_8k, 0 );
	MIRROR_HV( m, addr & 1 )
	protect_chr_ram( m, addr & (is_1 ? 0x200 : 0x400) );
}

static void mapper081_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_16k, LATCH_ADDR( m ) >> 2 & 3 );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	set_chr_bank( m, 0, bank_8k, LATCH_DATA( m ) & 3 );
}

static void mapper174_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	nrom_map( m, addr >> 4 & 7, addr & 0x80 );
	set_chr_bank( m, 0, bank_8k, addr >> 1 & 7 );
	MIRROR_HV( m, addr & 1 )
}

static void mapper204_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	int const bank = (addr & 6) | ((addr & 6) == 6 ? 0 : addr & 1);
	nrom_map( m, bank, (addr & 6) == 6 );
	set_chr_bank( m, 0, bank_8k, bank );
	MIRROR_HV( m, addr & 0x10 )
	if ( (addr & 8) && m->cart->prg_size != 0x10000 )
	{
		/* jumpers, which are at 0, select the first of every 32 bytes */
		uint8_t* const image = map_masked_prg( m, 0 );
		int i;
		for ( i = 0; i < 0x8000; i += 0x20 )
			image [i + 0x10] = image [i];
	}
}

static void mapper204_reset_state( nes_mapper_t* m )
{
	m->u.reg32 = 0xFFFF;
}

static void mapper214_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	SET_PRG_16K_TWICE( m, addr >> 2 & 3 )
	set_chr_bank( m, 0, bank_8k, addr & 3 );
}

static void mapper217_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m );
	set_prg_bank( m, 0x8000, bank_32k, addr >> 2 & 3 );
	set_chr_bank( m, 0, bank_8k, addr & 0x0F );
}

static void mapper239_apply_mapping( nes_mapper_t* m )
{
	int const addr = LATCH_ADDR( m ) & 0x7FFF;
	nrom_map( m, addr, addr & 4 );
	set_chr_bank( m, 0, bank_8k, addr );
	MIRROR_HV( m, addr & 0x10 )
}

static void mapper061_init( nes_mapper_t* m ) { latch_init( m, mapper061_apply_mapping ); }
static void mapper062_init( nes_mapper_t* m ) { latch_init( m, mapper062_apply_mapping ); }
static void mapper063_init( nes_mapper_t* m ) { latch_init( m, mapper063_apply_mapping ); }
static void mapper081_init( nes_mapper_t* m ) { latch_init( m, mapper081_apply_mapping ); }
static void mapper174_init( nes_mapper_t* m ) { latch_init( m, mapper174_apply_mapping ); }
static void mapper214_init( nes_mapper_t* m ) { latch_init( m, mapper214_apply_mapping ); }
static void mapper217_init( nes_mapper_t* m ) { latch_init( m, mapper217_apply_mapping ); }
static void mapper239_init( nes_mapper_t* m ) { latch_init( m, mapper239_apply_mapping ); }

static void mapper059_init( nes_mapper_t* m )
{
	latch_init( m, mapper059_apply_mapping );
	m->write = mapper059_write;
}

static void mapper204_init( nes_mapper_t* m )
{
	latch_init( m, mapper204_apply_mapping );
	m->reset_state = mapper204_reset_state;
}

/* Several registers */

static void regs_board_init( nes_mapper_t* m, int count, void (*apply_mapping)( nes_mapper_t* ),
		void (*write)( nes_mapper_t*, nes_time_t, nes_addr_t, int ) )
{
	REGISTER_STATE( m, m->u.regs, count );
	m->apply_mapping = apply_mapping;
	m->write         = write;
}

/* 51: ROM at $6000 as well, whose writes set the mode */
static void mapper051_apply_mapping( nes_mapper_t* m )
{
	int const bank = m->u.regs [0];
	int const mode = m->u.regs [1];
	if ( mode & 2 )
	{
		set_prg_bank( m, 0x6000, bank_8k, (bank & 7) << 2 | 0x23 );
		set_prg_bank( m, 0x8000, bank_32k, bank );
		MIRROR_HV( m, mode & 0x10 )
	}
	else
	{
		set_prg_bank( m, 0x6000, bank_8k, (bank & 4) << 2 | 0x2F );
		set_prg_bank( m, 0x8000, bank_16k, bank << 1 | mode >> 4 );
		set_prg_bank( m, 0xC000, bank_16k, (bank & 0x0C) << 1 | 7 );
		MIRROR_HV( m, !(nes_cart_mirroring( m->cart ) & 1) )
	}
	set_chr_bank( m, 0, bank_8k, 0 );
}

static void mapper051_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [0] = data & 0x0F;
	if ( addr & 0x4000 )
		m->u.regs [1] = (uint8_t) ((m->u.regs [1] & 2) | (data & 0x10));
	mapper051_apply_mapping( m );
}

static int mapper051_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xE000) != 0x6000 )
		return 0;
	m->u.regs [1] = data & 0x12;
	mapper051_apply_mapping( m );
	return 1;
}

static void mapper051_reset_state( nes_mapper_t* m )
{
	m->u.regs [1] = 2;
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper051_init( nes_mapper_t* m )
{
	regs_board_init( m, 2, mapper051_apply_mapping, mapper051_write );
	m->write_intercepted = mapper051_write_intercepted;
	m->reset_state       = mapper051_reset_state;
}

/* 57 */
static void mapper057_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	if ( regs [1] & 0x10 )
		set_prg_bank( m, 0x8000, bank_32k, regs [1] >> 6 );
	else
		SET_PRG_16K_TWICE( m, regs [1] >> 5 )
	set_chr_bank( m, 0, bank_8k, (regs [0] >> 3 & 8) | (regs [1] & 4) |
			(((regs [0] & 0x80) ? regs [1] : regs [0]) & 3) );
	MIRROR_HV( m, regs [1] & 8 )
}

static void mapper057_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [addr >> 11 & 1] = (uint8_t) data;
	mapper057_apply_mapping( m );
}

/* jumpers; some carts show their menu just once at others */
static int mapper057_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return (addr == 0x6000) ? 1 : -1;
}

static void read_6000_reset_state( nes_mapper_t* m )
{
	INTERCEPT_READS( m, 0x6000, 0x2000 );
}

static void mapper057_init( nes_mapper_t* m )
{
	regs_board_init( m, 2, mapper057_apply_mapping, mapper057_write );
	m->read        = mapper057_read;
	m->reset_state = read_6000_reset_state;
}

/* 104 */
static void mapper104_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	set_prg_bank( m, 0x8000, bank_16k, m->u.regs [0] );
	set_prg_bank( m, 0xC000, bank_16k, m->u.regs [0] | 0x0F );
	mirror_vert( m );
}

static void mapper104_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const bank = m->u.regs;
	(void) time;
	if ( addr >= 0xC000 )
		*bank = (uint8_t) ((*bank & 0x70) | (data & 0x0F));
	else if ( addr < 0xA000 && (data & 8) )
		*bank = (uint8_t) ((data << 4 & 0x70) | (*bank & 0x0F));
	mapper104_apply_mapping( m );
}

static void mapper104_init( nes_mapper_t* m )
{
	regs_board_init( m, 1, mapper104_apply_mapping, mapper104_write );
}

/* 120: just the ROM at $6000 is banked */
static void mapper120_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x6000, bank_8k, m->u.regs [0] );
	set_prg_bank( m, 0x8000, bank_32k, 2 );
}

static int mapper120_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr != 0x41FF )
		return 0;
	m->u.regs [0] = data & 7;
	mapper120_apply_mapping( m );
	return 1;
}

static void mapper120_init( nes_mapper_t* m )
{
	regs_board_init( m, 1, mapper120_apply_mapping, NULL );
	m->write_intercepted = mapper120_write_intercepted;
	m->reset_state       = sachen_reset_state;
}

/* 128: the address selects a game, until it is above $F000 */
static void mapper128_apply_mapping( nes_mapper_t* m )
{
	int const addr = m->u.regs [0] | m->u.regs [1] << 8;
	set_prg_bank( m, 0x8000, bank_16k, addr >> 2 | (m->u.regs [2] & 7) );
	set_prg_bank( m, 0xC000, bank_16k, addr >> 2 | 7 );
	MIRROR_HV( m, addr & 2 )
}

static void mapper128_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	if ( regs [1] < 0xF0 )
	{
		regs [0] = (uint8_t) addr;
		regs [1] = (uint8_t) (addr >> 8);
	}
	regs [2] = (uint8_t) data;
	mapper128_apply_mapping( m );
}

static void mapper128_init( nes_mapper_t* m )
{
	regs_board_init( m, 3, mapper128_apply_mapping, mapper128_write );
}

/* 166 and 167: the latter has its halves of 32K the other way round, and
another last bank */
static void mapper166_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int const is_167 = (nes_cart_mapper_code( m->cart ) == 167);
	int const bank = ((regs [0] ^ regs [1]) << 1 & 0x20) | ((regs [2] ^ regs [3]) & 0x1F);
	ENABLE_SRAM( m, 1, 0 );
	if ( regs [1] & 8 )
	{
		set_prg_bank( m, 0x8000, bank_16k, (bank & ~1) | is_167 );
		set_prg_bank( m, 0xC000, bank_16k, (bank & ~1) | !is_167 );
	}
	else if ( regs [1] & 4 )
	{
		set_prg_bank( m, 0x8000, bank_16k, 0x1F );
		set_prg_bank( m, 0xC000, bank_16k, bank );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, is_167 ? 0x20 : 7 );
	}
	MIRROR_HV( m, regs [0] & 1 )
}

static void mapper166_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [addr >> 13 & 3] = (uint8_t) data;
	mapper166_apply_mapping( m );
}

static void mapper166_init( nes_mapper_t* m )
{
	regs_board_init( m, 4, mapper166_apply_mapping, mapper166_write );
}

/* 170: NROM, and protection that gives back one bit */
static int mapper170_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr != 0x6502 && addr != 0x7000 )
		return 0;
	m->u.regs [0] = data << 1 & 0x80;
	return 1;
}

static int mapper170_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( addr != 0x7001 && addr != 0x7777 )
		return -1;
	return m->u.regs [0] | addr >> 8;
}

static void mapper170_init( nes_mapper_t* m )
{
	regs_board_init( m, 1, NULL, NULL );
	m->write_intercepted = mapper170_write_intercepted;
	m->read              = mapper170_read;
	m->reset_state       = sachen_reset_state;
}

/* 188: a ROM of 128K, and another that plugs into it and may be missing */
static void mapper188_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.regs [0];
	int bank = data & 7;
	if ( !(data & 0x10) )
		bank = (m->cart->prg_size > 0x20000) ? bank | 8 : 7;
	set_prg_bank( m, 0x8000, bank_16k, bank );
	set_prg_bank( m, 0xC000, bank_16k, 7 );
	MIRROR_HV( m, data & 0x20 )
}

static void mapper188_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.regs [0] = (uint8_t) data;
	mapper188_apply_mapping( m );
}

/* the microphone, silent, and its two buttons, not pressed */
static int mapper188_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return ((addr & 0xE000) == 0x6000) ? (int) ((addr >> 8 & 0xF8) | 3) : -1;
}

static void mapper188_init( nes_mapper_t* m )
{
	regs_board_init( m, 1, mapper188_apply_mapping, mapper188_write );
	m->read        = mapper188_read;
	m->reset_state = read_6000_reset_state;
}

/* 221 and 236 have two latches of the address, by A14. */
static void address_latches_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = &m->u.regs [addr >> 13 & 2];
	(void) time;
	(void) data;
	regs [0] = (uint8_t) addr;
	regs [1] = (uint8_t) (addr >> 8);
	m->apply_mapping( m );
}

static void mapper221_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int const is_1 = (m->cart->submapper == 1);
	int const mode = regs [0] | regs [1] << 8;
	int const bank = (mode >> (is_1 ? 2 : 3) & 0x40) | (mode >> 2 & 0x38) | (regs [2] & 7);
	if ( bank >= m->cart->prg_size / 0x4000 )
	{
		map_open_bus( m );
	}
	else if ( is_1 ? mode & 0x200 : (mode & 0x102) == 0x102 ) /* UNROM */
	{
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, bank | 7 );
	}
	else
	{
		nrom_map( m, bank, mode & 2 );
	}
	MIRROR_HV( m, mode & 1 )
	protect_chr_ram( m, is_1 ? mode & 0x400 : regs [2] & 8 );
}

/* pads, which are open */
static int mapper221_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return ((addr & 0xE000) == 0x6000) ? 0 : -1;
}

static void mapper221_init( nes_mapper_t* m )
{
	regs_board_init( m, 4, mapper221_apply_mapping, address_latches_write );
	m->read        = mapper221_read;
	m->reset_state = read_6000_reset_state;
}

static void mapper236_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.regs [0];
	int const inner = m->u.regs [2];
	int const mode  = inner >> 4 & 3;
	int bank = inner & 0x0F;
	int chr  = outer & 0x0F;
	if ( !m->cart->chr_size )
	{
		bank = (inner & 7) | outer << 3;
		chr  = 0;
	}
	set_chr_bank( m, 0, bank_8k, chr );
	MIRROR_HV( m, outer & 0x20 )
	if ( mode & 2 )
	{
		nrom_map( m, bank, mode == 2 );
		return;
	}
	set_prg_bank( m, 0x8000, bank_16k, bank );
	set_prg_bank( m, 0xC000, bank_16k, bank | 7 );
	if ( mode == 1 ) /* jumpers, which are at 0, are the low address bits */
		map_masked_prg( m, 0x0F );
}

static void mapper236_init( nes_mapper_t* m )
{
	regs_board_init( m, 4, mapper236_apply_mapping, address_latches_write );
}

/* 230, 233 and 235: a reset selects between two halves, or 235's other mode.
Which it is comes after the latch in regs, and as it was in the last one,
which a reset doesn't clear. */
enum { reset_boards_state_size = 4 };

static void reset_boards_reset_state( nes_mapper_t* m )
{
	int const has_half = (nes_cart_mapper_code( m->cart ) != 235 || (m->cart->prg_size & 0x20000));
	m->u.regs [3] = (has_half && !m->full_reset) ? m->u.regs [reset_boards_state_size] ^ 1 : 0;
}

static void reset_boards_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [0] = (uint8_t) addr;
	m->u.regs [1] = (uint8_t) (addr >> 8);
	m->u.regs [2] = (uint8_t) data;
	m->apply_mapping( m );
}

static void mapper230_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.regs [2];
	m->u.regs [reset_boards_state_size] = m->u.regs [3] & 1;
	if ( m->u.regs [3] & 1 )
	{
		set_prg_bank( m, 0x8000, bank_16k, data & 7 );
		set_prg_bank( m, 0xC000, bank_16k, 7 );
		mirror_vert( m );
		return;
	}
	nrom_map( m, (data & 0x1F) + 8, !(data & 0x20) );
	MIRROR_HV( m, !(data & 0x40) )
}

static void mapper233_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.regs [2];
	m->u.regs [reset_boards_state_size] = m->u.regs [3] & 1;
	nrom_map( m, (m->u.regs [3] & 1) << 5 | (data & 0x1F), !(data & 0x20) );
	switch ( data >> 6 )
	{
	case 0: mirror_manual( m, 0, 0, 0, 1 ); break;
	case 1: mirror_vert( m ); break;
	case 2: mirror_horiz( m ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static void mapper235_apply_mapping( nes_mapper_t* m )
{
	int const addr = m->u.regs [0] | m->u.regs [1] << 8;
	int const bank = (addr >> 2 & 0xC0) | (addr << 1 & 0x3E) | (addr >> 12 & 1); /* in 16K */
	m->u.regs [reset_boards_state_size] = m->u.regs [3] & 1;
	if ( m->u.regs [3] & 1 )
	{
		int const last = m->cart->prg_size / 0x4000 & 0xC0;
		set_prg_bank( m, 0x8000, bank_16k, last | (m->u.regs [2] & 7) );
		set_prg_bank( m, 0xC000, bank_16k, last | 7 );
		mirror_vert( m );
		return;
	}
	if ( bank >> 1 >= m->cart->prg_size / 0x8000 )
	{
		map_open_bus( m );
	}
	else
	{
		nrom_map( m, bank, !(addr & 0x800) );
		if ( m->cart->submapper == 1 && (bank & 0x30) == 0x30 )
			set_prg_bank( m, 0xC000, bank_16k, bank & ~7 );
	}
	if ( addr & 0x400 )
		mirror_single( m, 0 );
	else
		MIRROR_HV( m, addr & 0x2000 )
}

static void reset_boards_init( nes_mapper_t* m )
{
	regs_board_init( m, reset_boards_state_size, mapper230_apply_mapping, reset_boards_write );
	m->reset_state = reset_boards_reset_state;
	if ( nes_cart_mapper_code( m->cart ) == 233 )
		m->apply_mapping = mapper233_apply_mapping;
	if ( nes_cart_mapper_code( m->cart ) == 235 )
		m->apply_mapping = mapper235_apply_mapping;
}

/* 237 */
static void mapper237_apply_mapping( nes_mapper_t* m )
{
	int const addr = m->u.regs [0];
	int const data = m->u.regs [1];
	int const high = (data & 0x18) | (addr << 3 & 0x20);
	int const low  = data & 7;
	int const odd  = data >> 6 & 1;
	set_prg_bank( m, 0x8000, bank_16k, high | (low & ~odd) );
	set_prg_bank( m, 0xC000, bank_16k, high | ((data & 0x80) ? low | odd : 7) );
	MIRROR_HV( m, data & 0x20 )
	if ( (addr & 3) == 1 ) /* jumpers, which are at 0 */
		memset( map_prg_image( m ), 0, 0x8000 );
}

static void mapper237_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	if ( !(regs [0] & 2) )
	{
		regs [0] = addr & 0x0F;
		regs [1] = (uint8_t) data;
	}
	regs [1] = (uint8_t) ((regs [1] & 0xF8) | (data & 7));
	mapper237_apply_mapping( m );
}

static void mapper237_init( nes_mapper_t* m )
{
	regs_board_init( m, 2, mapper237_apply_mapping, mapper237_write );
}

/* Sachen boards with eight registers, by an index at $4100 */
enum { sachen_index = 8 };

/* 137, 138, 139 and 141: one chip, with other wires to CHR */
static void sachen8259_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int const mapper = nes_cart_mapper_code( m->cart );
	int const simple = regs [7] & 1;
	int i;
	set_prg_bank( m, 0x8000, bank_32k, regs [5] );
	if ( !m->cart->chr_size )
		set_chr_bank( m, 0, bank_8k, 0 );
	else for ( i = 0; i < 4; i++ )
	{
		int bank = regs [simple ? 0 : i];
		if ( mapper == 137 )
		{
			bank |= (i ? regs [4] >> (i - 1) & 1 : 0) << 4;
			if ( i == 3 )
				bank |= (regs [6] & 1) << 3;
			set_chr_bank( m, i * 0x400, bank_1k, bank );
			continue;
		}
		bank |= regs [4] << 3;
		if ( mapper == 141 )
			bank = bank << 1 | (i & 1);
		if ( mapper == 139 )
			bank = bank << 2 | i;
		set_chr_bank( m, i * 0x800, bank_2k, bank );
	}
	if ( mapper == 137 )
		set_chr_bank( m, 0x1000, bank_4k, m->cart->chr_size ? m->cart->chr_size / 0x1000 - 1 : 1 );
	
	switch ( simple ? 0 : regs [7] >> 1 )
	{
	case 0: MIRROR_HV( m, mapper == 137 ) break;
	case 1: MIRROR_HV( m, mapper != 137 ) break;
	case 2: mirror_manual( m, 0, 1, 1, 1 ); break;
	case 3: mirror_single( m, 0 ); break;
	}
}

/* 150 and 243: another chip, with CHR bits in another order on the latter */
static void sachen374_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	if ( nes_cart_mapper_code( m->cart ) == 150 )
	{
		set_prg_bank( m, 0x8000, bank_32k, regs [5] & 3 );
		set_chr_bank( m, 0, bank_8k, (regs [6] & 3) | (regs [4] & 1) << 2 | (regs [2] & 1) << 3 );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_32k, regs [5] | (regs [2] & 1) );
		set_chr_bank( m, 0, bank_8k, (regs [2] & 1) | (regs [4] & 1) << 1 | regs [6] << 2 );
	}
	switch ( regs [7] >> 1 )
	{
	case 0: mirror_manual( m, 0, 0, 0, 1 ); break;
	case 1: mirror_horiz( m ); break;
	case 2: mirror_vert( m ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static int sachen_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	if ( (addr & 0xC100) != 0x4100 )
		return 0;
	if ( addr & 1 )
	{
		regs [regs [sachen_index] & 7] = data & 7;
		m->apply_mapping( m );
	}
	else
	{
		regs [sachen_index] = data & 7;
	}
	return 1;
}

static int sachen_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( (addr & 0xC101) != 0x4101 )
		return -1;
	return (addr >> 8 & 0xF8) | (m->u.regs [m->u.regs [sachen_index] & 7] & 7);
}

static void sachen_init( nes_mapper_t* m )
{
	regs_board_init( m, sachen_index + 1, sachen8259_apply_mapping, NULL );
	m->write_intercepted = sachen_write_intercepted;
	m->reset_state       = sachen_reset_state;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 150:
		m->read = sachen_read;
		/* fall through */
	case 243:
		m->apply_mapping = sachen374_apply_mapping;
		break;
	}
}

/* TXC's protection chip and a similar one (136, 147, 172): what is written to
an accumulator, or counted by it, gets to the banks by a write to $8000, and
can be read. Boards differ in how data and output lines are wired. */
enum { txc_accumulator, txc_inverter, txc_staging, txc_output, txc_increase, txc_y, txc_invert,
		txc_chr };

static int txc_is_other( nes_mapper_t const* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	return mapper == 136 || mapper == 147 || mapper == 172;
}

static int txc_reverse( int data )
{
	return (data << 5 & 0x20) | (data << 3 & 0x10) | (data << 1 & 0x08) |
			(data >> 1 & 0x04) | (data >> 3 & 0x02) | (data >> 5 & 0x01);
}

static void txc_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int const out = regs [txc_output];
	int prg = 0;
	int chr = 0;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 36:  prg = out & 3; chr = regs [txc_chr] & 0x0F; break;
	case 132: prg = out >> 2 & 1; chr = out & 3; break;
	case 136: prg = out >> 4 & 1; chr = out & 7; break;
	case 147: prg = (out >> 4 & 2) | (out & 1); chr = out >> 1 & 0x0F; break;
	case 172:
		chr = out;
		MIRROR_HV( m, !regs [txc_invert] )
		break;
	case 173:
		if ( m->cart->chr_size > 0x2000 )
			chr = (out & 1) | (regs [txc_y] ? 2 : 0) | (out & 2) << 1;
		break;
	}
	set_prg_bank( m, 0x8000, bank_32k, prg );
	set_chr_bank( m, 0, bank_8k, chr );
}

static void txc_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	int const mask = txc_is_other( m ) ? 0x0F : 0x07;
	(void) time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 36:
		if ( (addr & 0xF200) == 0x4200 )
			regs [txc_chr] = (uint8_t) data;
		data = data >> 4 & 3;
		break;
	case 136: data &= 0x3F; break;
	case 147: data = (data >> 2 & 0x3F) | (data << 6 & 0xC0); break;
	case 172: data = txc_reverse( data ); break;
	default:  data &= 0x0F; break;
	}
	
	if ( addr & 0x8000 )
	{
		regs [txc_output] = (uint8_t) ((regs [txc_accumulator] & 0x0F) |
				(txc_is_other( m ) ? regs [txc_inverter] & 0xF0 : regs [txc_inverter] << 1 & 0x10));
	}
	else switch ( addr & 0x103 )
	{
	case 0x100:
		if ( regs [txc_increase] )
			regs [txc_accumulator]++;
		else
			regs [txc_accumulator] = (uint8_t) ((regs [txc_accumulator] & ~mask) |
					((regs [txc_staging] ^ regs [txc_invert]) & mask));
		break;
	case 0x101: regs [txc_invert] = (data & 1) ? 0xFF : 0; break;
	case 0x102:
		regs [txc_staging]  = (uint8_t) (data & mask);
		regs [txc_inverter] = (uint8_t) (data & ~mask);
		break;
	case 0x103: regs [txc_increase] = data & 1; break;
	}
	regs [txc_y] = !regs [txc_invert] || (data & 0x10);
	txc_apply_mapping( m );
}

static int txc_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr < 0x4100 || addr > 0x7FFF )
		return 0;
	txc_write( m, time, addr, data );
	return 1;
}

static int txc_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	uint8_t* const regs = m->u.regs;
	int const mask = txc_is_other( m ) ? 0x0F : 0x07;
	int const bus  = addr >> 8;
	int data;
	(void) time;
	if ( (addr & 0xE100) != 0x4100 )
		return -1;
	data = (regs [txc_accumulator] & mask) | ((regs [txc_inverter] ^ regs [txc_invert]) & ~mask);
	regs [txc_y] = !regs [txc_invert] || (data & 0x10);
	txc_apply_mapping( m );
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 36:  return (bus & 0xCF) | (data << 4 & 0x30);
	case 136: return (bus & 0xC0) | (data & 0x3F);
	case 147: return (data << 2 & 0xFC) | (data >> 6 & 3);
	case 172: return (bus & 0xC0) | txc_reverse( data );
	}
	return (bus & 0xF0) | (data & 0x0F);
}

static void txc_reset_state( nes_mapper_t* m )
{
	if ( txc_is_other( m ) )
		m->u.regs [txc_invert] = 0xFF;
	sachen_reset_state( m );
}

static void txc_init( nes_mapper_t* m )
{
	regs_board_init( m, txc_chr + 1, txc_apply_mapping, txc_write );
	m->write_intercepted = txc_write_intercepted;
	m->read              = txc_read;
	m->reset_state       = txc_reset_state;
}

/* Bit Corp. 38: register at $7000-$7FFF */

static void mapper038_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, m->u.bank & 3 );
	set_chr_bank( m, 0, bank_8k, m->u.bank >> 2 & 3 );
}

static int mapper038_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x7000 )
		return 0;
	m->u.bank = (uint8_t) data;
	mapper038_apply_mapping( m );
	return 1;
}

static void mapper038_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x7000, 0x1000 );
}

static void mapper038_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = mapper038_reset_state;
	m->apply_mapping     = mapper038_apply_mapping;
	m->write_intercepted = mapper038_write_intercepted;
}

/* Caltron 6-in-1 (41): address latch at $6000-$67FF; the inner CHR bank at
$8000 can be changed only while a game with PRG bank 4 or above is selected */

static void mapper041_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.regs [0];
	set_prg_bank( m, 0x8000, bank_32k, outer & 7 );
	set_chr_bank( m, 0, bank_8k, (outer >> 1 & 0x0C) | m->u.regs [1] );
	MIRROR_HV( m, outer & 0x20 )
}

static void mapper041_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	if ( m->u.regs [0] & 4 )
	{
		m->u.regs [1] = addr & 3;
		mapper041_apply_mapping( m );
	}
}

static int mapper041_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	if ( (addr & 0xF800) != 0x6000 )
		return 0;
	m->u.regs [0] = (uint8_t) addr;
	mapper041_apply_mapping( m );
	return 1;
}

static void mapper041_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x6000, 0x800 );
}

static void mapper041_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 2 );
	m->reset_state       = mapper041_reset_state;
	m->apply_mapping     = mapper041_apply_mapping;
	m->write             = mapper041_write;
	m->write_intercepted = mapper041_write_intercepted;
}

/* Rumble Station (46): outer bank at $6000-$7FFF, inner bank above */

static void mapper046_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.regs [0];
	int const inner = m->u.regs [1];
	set_prg_bank( m, 0x8000, bank_32k, (outer & 0x0F) << 1 | (inner & 1) );
	set_chr_bank( m, 0, bank_8k, (outer & 0xF0) >> 1 | (inner >> 4 & 7) );
}

static void mapper046_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.regs [1] = (uint8_t) data;
	mapper046_apply_mapping( m );
}

static int mapper046_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	m->u.regs [0] = (uint8_t) data;
	mapper046_apply_mapping( m );
	return 1;
}

static void mapper046_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper046_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 2 );
	m->reset_state       = mapper046_reset_state;
	m->apply_mapping     = mapper046_apply_mapping;
	m->write             = mapper046_write;
	m->write_intercepted = mapper046_write_intercepted;
}

/* NSF-style 4K PRG banks (31): registers at $5000-$5FFF */

static void mapper031_apply_mapping( nes_mapper_t* m )
{
	int i;
	for ( i = 0; i < 8; i++ )
		set_prg_bank( m, 0x8000 + i * 0x1000, bank_4k, m->u.regs [i] );
}

static int mapper031_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->u.regs [addr & 7] = (uint8_t) data;
	set_prg_bank( m, 0x8000 + (addr & 7) * 0x1000, bank_4k, data );
	return 1;
}

static void mapper031_reset_state( nes_mapper_t* m )
{
	m->u.regs [7] = 0xFF;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static void mapper031_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 8 );
	m->reset_state       = mapper031_reset_state;
	m->apply_mapping     = mapper031_apply_mapping;
	m->write_intercepted = mapper031_write_intercepted;
}

/* Jaleco JF-17 (72) and JF-19 (92). Bits 7 and 6 of a write clock the PRG and
CHR latches as they go from 0 to 1. The sampled sound of some of the
cartridges isn't emulated. */

static void jaleco_jf17_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs; /* control, PRG, CHR */
	if ( nes_cart_mapper_code( m->cart ) == 72 )
	{
		set_prg_bank( m, 0x8000, bank_16k, regs [1] & 0x0F );
		set_prg_bank( m, 0xC000, bank_16k, last_bank );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, 0 );
		set_prg_bank( m, 0xC000, bank_16k, regs [1] );
	}
	set_chr_bank( m, 0, bank_8k, regs [2] );
}

static void jaleco_jf17_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	int const risen = data & ~regs [0];
	(void) time;
	(void) addr;
	regs [0] = (uint8_t) data;
	if ( risen & 0x80 )
		regs [1] = data & 0x1F;
	if ( risen & 0x40 )
		regs [2] = data & 0x0F;
	if ( risen & 0xC0 )
		jaleco_jf17_apply_mapping( m );
}

static void jaleco_jf17_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 3 );
	m->apply_mapping = jaleco_jf17_apply_mapping;
	m->write         = jaleco_jf17_write;
}

/* Namco 108 boards that wire the chip in their own way */

static void namco_108_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	namco_34x3_state_t* const s = &m->u.namco_34x3;
	(void) time;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		s->mode = data & 7;
		break;
	case 0x8001:
		s->bank [s->mode & 7] = data & 0x3F;
		m->apply_mapping( m );
		break;
	}
}

#define NAMCO_108_MAP_PRG( m ) {\
	set_prg_bank( m, 0x8000, bank_8k, (m)->u.namco_34x3.bank [6] );\
	set_prg_bank( m, 0xA000, bank_8k, (m)->u.namco_34x3.bank [7] );\
	set_prg_bank( m, 0xC000, bank_16k, last_bank ); }

static void namco_108_init( nes_mapper_t* m, void (*apply_mapping)( nes_mapper_t* ) )
{
	REGISTER_STATE( m, &m->u.namco_34x3, sizeof m->u.namco_34x3 );
	m->apply_mapping = apply_mapping;
	m->write         = namco_108_write;
}

/* 76: four 2K CHR banks */
static void mapper076_apply_mapping( nes_mapper_t* m )
{
	int i;
	NAMCO_108_MAP_PRG( m )
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, i * 0x800, bank_2k, m->u.namco_34x3.bank [2 + i] );
}

/* 95: bit 5 of the first two CHR banks selects the nametables */
static void mapper095_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const bank = m->u.namco_34x3.bank;
	int const nt0 = bank [0] >> 5 & 1;
	int const nt1 = bank [1] >> 5 & 1;
	int i;
	NAMCO_108_MAP_PRG( m )
	set_chr_bank( m, 0x0000, bank_2k, (bank [0] & 0x1F) >> 1 );
	set_chr_bank( m, 0x0800, bank_2k, (bank [1] & 0x1F) >> 1 );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + i * 0x400, bank_1k, bank [2 + i] & 0x1F );
	mirror_manual( m, nt0, nt0, nt1, nt1 );
}

static void mapper076_init( nes_mapper_t* m ) { namco_108_init( m, mapper076_apply_mapping ); }
static void mapper095_init( nes_mapper_t* m ) { namco_108_init( m, mapper095_apply_mapping ); }

/* TxSROM (118): MMC3 with bit 7 of the CHR banks at $0000-$0FFF selecting the
nametables instead of $A000 */

static void mapper118_mirror( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const b = s->banks;
	if ( s->mode & 0x80 )
		mirror_manual( m, b [2] >> 7, b [3] >> 7, b [4] >> 7, b [5] >> 7 );
	else
		mirror_manual( m, b [0] >> 7, b [0] >> 7, b [1] >> 7, b [1] >> 7 );
}

static void mapper118_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mapper118_mirror( m );
}

static void mapper118_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xE001) == 0xA000 )
		return;
	mmc3_write( m, time, addr, data );
	if ( addr < 0xA000 )
		mapper118_mirror( m );
}

static void mapper118_init( nes_mapper_t* m )
{
	mapper004_init( m );
	m->apply_mapping = mapper118_apply_mapping;
	m->write         = mapper118_write;
}

static int mapper249_scramble( uint8_t const* lines, int count, int bank )
{
	int out = 0;
	while ( count-- )
		out = out << 1 | (bank >> lines [count] & 1);
	return out;
}

/* MMC3 boards that change what its banks select: some CHR banks are RAM, which
follows the ROM, or registers of their own (outer) select a game */

/* 182 is 114 again, and a multicart with its scrambling and other registers */
#define MAPPER182_IS_MULTICART( m ) ((m)->cart->prg_size > 0x40000)

/* slot is 0 to 7 for each 1K */
static int mmc3_board_chr( nes_mapper_t const* m, int slot, int bank )
{
	int const rom = m->cart->chr_size / 0x400;
	uint8_t const* const outer = m->u.mmc3.outer;
	int ram_bank = -1;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 74:  if ( (bank & ~1) == 8 ) ram_bank = bank & 1; break;
	case 192: if ( (bank & ~3) == 8 ) ram_bank = bank & 3; break;
	case 194: if ( (bank & ~1) == 0 ) ram_bank = bank & 1; break;
	
	case 119: /* TQROM */
		if ( bank & 0x40 )
			ram_bank = bank & 7;
		bank &= 0x3F;
		break;
	
	case 12:
		bank |= (outer [1] >> slot & 1) << 8;
		break;
	
	case 37:
		bank = (bank & 0x7F) | (outer [0] << 5 & 0x80);
		break;
	
	case 44: {
		int const block = outer [0] & 7;
		bank = (block < 6) ? (bank & 0x7F) | block << 7 : bank | 0x300;
		break;
	}
	
	case 45: {
		int const mask = 0xFF >> (~outer [2] & 0x0F);
		bank = (bank & mask) | ((outer [0] | (outer [2] << 4 & 0xF00)) & ~mask);
		break;
	}
	
	case 47:
		bank = (bank & 0x7F) | (outer [0] << 7 & 0x80);
		break;
	
	case 49:
		bank = (bank & 0x7F) | (outer [0] << 1 & 0x180);
		break;
	
	case 52: {
		int const reg = outer [0];
		int const mask = (reg & 0x40) ? 0x7F : 0xFF;
		if ( m->cart->chr_ram_size && ((m->cart->submapper == 14) ? (reg & 0x20) : (reg & 3) == 3) )
			ram_bank = bank & 7;
		if ( m->cart->submapper == 14 )
			bank = (bank & mask) | (((reg << 3 & 0x80) | (reg << 7 & 0x300)) & ~mask);
		else
			bank = (bank & mask) | (reg << 7 & 0x200) | (reg << 3 & 0x100) |
					((reg & 0x40) ? reg << 3 & 0x80 : 0);
		break;
	}
	
	case 182:
		if ( MAPPER182_IS_MULTICART( m ) )
		{
			int const mask = (outer [1] & 0x40) ? 0xFF : 0x7F;
			bank = (bank & mask) | (((outer [1] << 6 & 0x80) | (outer [1] << 4 & 0x100)) & ~mask);
			break;
		}
		/* fall through */
	case 114:
	case 115:
		bank |= (outer [1] & 1) << 8;
		break;
	
	case 121:
	case 187:
		if ( m->cart->chr_size == m->cart->prg_size && nes_cart_mapper_code( m->cart ) == 121 )
			bank |= outer [3] << 1 & 0x100;
		else
			bank |= (slot & 4) << 6;
		break;
	
	case 126: {
		int const mask = (outer [0] & 0x80) ? 0x7F : 0xFF;
		int const high = ((outer [0] << 4 & 0x80) | ((outer [0] ^ 0x20) << 3 & 0x100) |
				(outer [0] << 5 & 0x200)) & ~mask;
		if ( outer [3] & 0x10 ) /* CNROM */
			bank = (outer [2] << 3 & 0xFF) | slot;
		bank = (bank & mask) | high;
		break;
	}
	
	case 134:
		if ( outer [0] & 8 ) /* CNROM */
			bank = (outer [2] << 3 & 0xFF) | slot;
		if ( outer [1] & 0x40 )
			bank = (bank & 0x7F) | (outer [1] << 3 & 0x80);
		bank |= (outer [1] << 3 & 0x100) | (outer [0] << 4 & 0x200);
		break;
	
	case 191:
		if ( (outer [0] & 3) != 3 )
			bank |= 0x80;
		else if ( bank & 0x80 )
			ram_bank = bank & 1;
		break;
	
	case 195: {
		/* first RAM bank, by bits 6, 3 and 1 of the selector */
		static uint8_t const first [8] = { 0x28, 0x00, 0x4C, 0x64, 0x46, 0x7C, 0x0A, 0xFF };
		int const select = outer [0];
		int const size = (select & 0x40) ? 2 : 4;
		if ( !(select & 0x10) && (bank & ~(size - 1)) ==
				first [(select >> 4 & 4) | (select >> 2 & 2) | (select >> 1 & 1)] )
			ram_bank = bank & 3;
		break;
	}
	
	case 205:
		if ( outer [0] & 2 )
			bank = (bank & 0x7F) | 0x100;
		bank |= outer [0] << 7 & 0x80;
		break;
	
	case 215:
		if ( outer [0] & 0x40 )
			bank = (bank & 0x7F) | (outer [1] << 2 & 0x80);
		bank |= (m->cart->submapper == 1) ? outer [1] << 7 & 0x700 : outer [1] << 6 & 0x300;
		break;
	
	case 219: {
		int const mask = (outer [0] & 0x80) ? 0x7F : 0xFF;
		bank = (bank & mask) | (((outer [0] << 4 & 0x80) | (outer [1] << 3 & 0x100)) & ~mask);
		break;
	}
	
	case 224: {
		int const nrom = outer [3] & 0x10;
		int const mask = nrom ? 0 : (outer [0] & 0x80) ? 0x7F : 0xFF;
		int const high = (outer [0] << 9 & 0xC00) | (outer [0] << 4 & 0x380) | (outer [2] << 3 & 0x78);
		bank = (bank & mask) | (high & ~mask) | (nrom ? slot : 0);
		break;
	}
	
	case 199: /* RAM isn't banked */
	case 245: /* the bank goes to PRG */
		if ( !rom )
			bank = slot;
		break;
	
	case 249: {
		/* where bits 2 to 7 come from */
		static uint8_t const lines [8] [6] = {
			{ 2, 3, 4, 5, 6, 7 }, { 5, 6, 7, 4, 3, 2 }, { 3, 7, 6, 2, 4, 5 }, { 4, 5, 7, 6, 2, 3 },
			{ 3, 4, 2, 5, 7, 6 }, { 2, 3, 7, 4, 5, 6 }, { 6, 7, 2, 3, 4, 5 }, { 5, 4, 3, 2, 6, 7 }
		};
		bank = (bank & 3) | mapper249_scramble( lines [outer [0] & 7], 6, bank ) << 2;
		break;
	}
	}
	if ( !rom )
		return bank;
	return (ram_bank >= 0) ? rom + ram_bank : bank % rom;
}

/* 126: some modes make the MMC3 see other addresses, and shift what it gives */
static int mapper126_prg( nes_mapper_t const* m, int slot )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const mode = outer [3];
	int const mask = (outer [0] & 0x40) ? 0x0F : 0x1F;
	int high = ((outer [0] << 4 & 0x70) | ((outer [0] ^ 0x20) << 3 & 0x180)) & ~mask;
	int seen = slot & (((mode & 0x0D) == 0x0D) ? 2 : (mode & 1) ? 0 : 3);
	int bank;
	
	if ( !(seen & 1) && (s->mode & 0x40) )
		seen ^= 2;
	bank = (seen & 2) ? 0xFC | seen : s->banks [6 | seen];
	
	if ( mode & 8 )
	{
		int const shift = (mode & 2) ? 2 : 1;
		int const low   = (mode & 1) ? slot : bank & 3;
		bank = low | (bank << shift & ((mode & 3) == 1 ? ~1 : ~3));
	}
	else if ( mode & 1 ) /* NROM, of 16K or 32K */
	{
		int const inner = (mode & 2) ? 3 : 1;
		bank = (slot & inner) | (bank & ~inner);
	}
	
	/* two chips of 1M */
	if ( m->cart->submapper == 1 )
		high = (high & 0x7F) | (high >> 1 & 0x80);
	if ( m->cart->submapper == 2 )
		high = (high & 0x7F) | (outer [1] << 5 & 0x80);
	
	return (bank & mask) | high;
}

/* slot is 0 to 3 for $8000 to $E000 */
static int mmc3_board_prg( nes_mapper_t const* m, int slot, int bank )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	int const reg = outer [0];
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 37:
		if ( (reg & 3) == 3 )
			bank |= 8;
		else if ( !(reg & 4) )
			bank &= ~8;
		return (bank & 0x0F) | (reg << 2 & 0x10);
	
	case 44:
		return ((reg & 7) < 6) ? (bank & 0x0F) | (reg & 7) << 4 : (bank & 0x1F) | 0x60;
	
	case 45: {
		int const mask = ~outer [3] & 0x3F;
		return (bank & mask) | ((outer [1] | (outer [2] << 2 & 0x300)) & ~mask);
	}
	
	case 47:
		return (bank & 0x0F) | (reg << 4 & 0x10);
	
	case 49:
		if ( reg & 1 )
			return (bank & 0x0F) | (reg >> 2 & 0x30);
		return (reg >> 4) << 2 | slot;
	
	case 52:
		return (reg << 4 & 0x60) | ((reg & 8) ? (bank & 0x0F) | (reg << 4 & 0x10) : bank & 0x1F);
	
	case 182:
		if ( MAPPER182_IS_MULTICART( m ) && !(reg & 0x80) )
		{
			int const mask = (outer [1] & 0x20) ? 0x1F : 0x0F;
			return (bank & mask) | (((outer [1] << 3 & 0x10) | (outer [1] << 1 & 0x20)) & ~mask);
		}
		if ( MAPPER182_IS_MULTICART( m ) )
			return (reg & 0x20) ? (reg >> 1 & 0x3F) << 2 | slot : (reg & 0x7F) << 1 | (slot & 1);
		/* fall through */
	case 114:
	case 115: {
		int const a18 = (nes_cart_mapper_code( m->cart ) == 115) ? reg >> 2 & 0x10 : 0;
		if ( !(reg & 0x80) )
			return (nes_cart_mapper_code( m->cart ) == 115) ? (bank & 0x1F) | a18 << 1 : bank;
		if ( reg & 0x20 )
			return (a18 | (reg & 0x0E)) << 1 | slot;
		return (a18 | (reg & 0x0F)) << 1 | (slot & 1);
	}
	
	case 121:
		if ( slot && (outer [5] & 0x3F) )
			bank = outer [3 - slot];
		else
			bank &= 0x1F;
		return bank | (outer [3] >> 2 & 0x20);
	
	case 123:
		if ( reg & 0x40 ) /* NROM, of 16K or 32K */
		{
			int const nrom = (reg & 5) | (reg >> 2 & 0x0A);
			return (reg & 2) ? (nrom & ~1) << 1 | slot : nrom << 1 | (slot & 1);
		}
		return bank;
	
	case 126:
		return mapper126_prg( m, slot );
	
	case 134: {
		int const mask = (outer [1] & 4) ? 0x0F : 0x1F;
		if ( outer [1] & 0x80 ) /* NROM, of 16K or 32K */
		{
			int const inner = (outer [1] & 8) ? 1 : 3;
			bank = (m->u.mmc3.s.banks [6] & ~inner) | (slot & inner);
		}
		return (bank & mask) | (((outer [1] << 4 & 0x30) | (reg << 2 & 0x40)) & ~mask);
	}
	
	case 187:
		if ( !(reg & 0x80) )
			break;
		if ( reg & 0x40 )
			return (reg & 0x20) ? (reg & 0x1C) | slot : (reg & 0x1E) | (slot & 1);
		/* some dumps have banks of twice the size here */
		return (reg & 0x20) ? (reg & 0x1E) << 1 | slot : (reg & 0x1F) << 1 | (slot & 1);
	
	case 189:
		return (reg & 7) << 2 | slot;
	
	case 191:
		if ( slot & 2 )
			return (bank & 0x19) | (reg << 1 & 6);
		break;
	
	case 196:
		if ( m->cart->submapper == 3 )
			return (reg >> 4) << 2 | slot;
		if ( outer [1] )
			return ((reg | reg >> 4) & 0x0F) << 2 | slot;
		break;
	
	case 197:
		if ( reg & 8 )
			return (bank & 0x0F) | (reg << 4 & 0x10);
		break;
	
	case 198:
		if ( m->cart->prg_size > 0x80000 )
			return (bank & 0x40) ? bank & 0x4F : bank & 0x3F;
		break;
	
	case 205:
		return (bank & ((reg & 2) ? 0x0F : 0x1F)) | (reg << 4 & 0x30);
	
	case 208: {
		int const select = outer [5];
		if ( m->cart->submapper == 1 )
			return (m->u.mmc3.s.banks [6] & ~3) | slot;
		return (select & 1) << 2 | (select >> 1 & 8) | slot;
	}
	
	case 215: {
		int high = outer [1] << 5 & 0x60;
		int mask = 0x1F;
		if ( m->cart->submapper == 1 )
			high |= outer [1] << 4 & 0x80;
		if ( reg & 0x40 )
		{
			high |= outer [1] & 0x10;
			mask = 0x0F;
		}
		if ( reg & 0x80 ) /* NROM, of 16K or 32K */
			bank = (reg & 0x20) ? (reg << 1 & 0x1C) | slot : (reg << 1 & 0x1E) | (slot & 1);
		return high | (bank & mask);
	}
	
	case 219: {
		int const mask = (reg & 0x40) ? 0x0F : 0x1F;
		return (bank & mask) | (((reg << 4 & 0x10) | (outer [1] & 0x20)) & ~mask);
	}
	
	case 224: {
		int const nrom = !(outer [3] & 0x10) ? 0 : (outer [1] & 2) ? 3 : 1;
		int const mask = (nrom ? 0 : 0x0F) | ((reg & 0x40) ? 0 : 0x10) | ((outer [1] & 0x80) ? 0 : 0x20) |
				(outer [1] & 0x40) | (outer [1] << 2 & 0x80);
		int const high = (outer [3] & 0x0E) | (reg << 4 & 0x70) | (outer [1] << 3 & 0x80) |
				(outer [1] << 6 & 0x300) | (reg << 6 & 0xC00);
		return (bank & mask) | (high & ~(mask | nrom)) | (slot & nrom);
	}
	
	case 245: {
		uint8_t const* const banks = m->u.mmc3.s.banks;
		int const chr = (m->u.mmc3.s.mode & 0x80) ? banks [2] : banks [0];
		return (bank & 0x3F) | (chr << 5 & 0x40);
	}
	
	case 249: {
		/* where bits 1 to 4 come from */
		static uint8_t const lines [4] [4] = {
			{ 1, 2, 3, 4 }, { 2, 1, 4, 3 }, { 4, 3, 1, 2 }, { 3, 4, 2, 1 }
		};
		bank &= 0xFF;
		if ( (reg & 3) == 2 && bank >= 0x20 )
		{
			/* PRG of 512K is scrambled as CHR is */
			static uint8_t const large [6] = { 3, 7, 6, 2, 4, 5 };
			bank -= 0x20;
			return (bank & 3) | mapper249_scramble( large, 6, bank ) << 2;
		}
		return (bank & 0xE1) | mapper249_scramble( lines [reg & 3], 4, bank ) << 1;
	}
	}
	return bank;
}

/* 197: CHR banks are twice as large, with half of the MMC3's used */
static void mapper197_map_chr( nes_mapper_t* m )
{
	static uint8_t const used [4] [4] = {
		{ 0, 1, 4, 5 }, { 2, 3, 6, 7 }, { 0, 3, 4, 7 }, { 0, 1, 4, 5 }
	};
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const chr_xor = (s->mode & 0x80) ? 4 : 0;
	int i;
	for ( i = 0; i < 4; i++ )
	{
		int const from = used [m->cart->submapper & 3] [i] ^ chr_xor;
		int bank = (from < 4) ? (s->banks [from >> 1] & ~1) | (from & 1) : s->banks [from - 2];
		if ( m->cart->submapper == 3 )
			bank |= m->u.mmc3.outer [0] << 7 & 0x100;
		set_chr_bank( m, i * 0x800, bank_2k, bank );
	}
}

static void mmc3_board_map( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const chr_xor = (s->mode & 0x80) ? 4 : 0;
	int const prg_xor = (s->mode & 0x40) ? 2 : 0;
	int prg [4];
	int i;
	for ( i = 0; i < 8; i++ )
	{
		int const bank = (i < 4) ? (s->banks [i >> 1] & ~1) | (i & 1) : s->banks [i - 2];
		int const slot = i ^ chr_xor;
		set_chr_bank( m, slot * 0x400, bank_1k, mmc3_board_chr( m, slot, bank ) );
	}
	prg [prg_xor]     = s->banks [6];
	prg [1]           = s->banks [7];
	prg [2 - prg_xor] = ~1;
	prg [3]           = ~0;
	for ( i = 0; i < 4; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, mmc3_board_prg( m, i, prg [i] ) );
	
	if ( nes_cart_mapper_code( m->cart ) == 197 )
		mapper197_map_chr( m );
	
	/* 126: a jumper, which is at 0, in place of A0 */
	if ( nes_cart_mapper_code( m->cart ) == 126 && (m->u.mmc3.outer [1] & 1) )
		map_masked_prg( m, 1 );
	
	/* 134: pads, which are open, in place of PRG */
	if ( nes_cart_mapper_code( m->cart ) == 134 && (m->u.mmc3.outer [0] & 0x40) )
		for ( i = 0x8000; i < 0x10000; i += 0x1000 )
			nes_cpu_map_code( &m->emu->cpu, i, 0x1000, m->emu->extra_ram );
}

static void mmc3_board_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mmc3_board_map( m );
}

static void mmc3_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_write( m, time, addr, data );
	if ( addr < 0xA000 )
		mmc3_board_map( m );
}

static int mmc3_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 45: /* four registers in turn; when locked, there is RAM */
		if ( outer [3] & 0x40 )
			return 0;
		if ( addr & 1 )
		{
			memset( outer, 0, 5 );
			outer [2] = 0x0F;
		}
		else
		{
			outer [outer [4] & 3] = (uint8_t) data;
			outer [4] = (outer [4] + 1) & 3;
		}
		break;
	
	case 182:
		if ( MAPPER182_IS_MULTICART( m ) )
		{
			if ( !(outer [1] & 1) ) /* locks them */
				outer [addr & 3] = (uint8_t) data;
			break;
		}
		/* fall through */
	case 114:
		outer [addr & 1] = (uint8_t) data;
		break;
	
	case 196:
		if ( m->cart->submapper == 1 || m->cart->submapper == 2 )
			return 0; /* without the register */
		outer [0] = (uint8_t) data;
		outer [1] = 1;
		break;
	
	case 205:
		outer [0] = (uint8_t) data;
		break;
	
	case 115:
		outer [addr & 3] = (uint8_t) data;
		break;
	
	default:
		/* takes the place of writable RAM */
		if ( (m->u.mmc3.s.sram_mode & 0xC0) != 0x80 )
			return 1;
		if ( nes_cart_mapper_code( m->cart ) == 52 && (outer [0] & 0x80) )
			return 0; /* locked; there is RAM */
		if ( nes_cart_mapper_code( m->cart ) == 49 && m->cart->submapper == 1 && (addr & 0x800) )
			data = (outer [0] & 0xC1) | (data & ~0xC1);
		outer [0] = (uint8_t) data;
		break;
	}
	mmc3_board_map( m );
	return 1;
}

static void mmc3_board_init( nes_mapper_t* m )
{
	mapper004_init( m );
	m->apply_mapping = mmc3_board_apply_mapping;
	m->write         = mmc3_board_write;
}

static void mmc3_multicart_reset_state( nes_mapper_t* m )
{
	uint8_t* const outer = m->u.mmc3.outer;
	mmc3_reset_state( m );
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 44:  return; /* its register is part of $A001 */
	case 245: return; /* its register is a CHR bank */
	case 197: /* just this one has a register */
		if ( m->cart->submapper != 3 )
			return;
		break;
	case 45:  outer [2] = 0x0F; INTERCEPT_READS( m, 0x5000, 0x1000 ); break;
	case 115: INTERCEPT_READS( m, 0x6000, 0x2000 ); break;
	case 49:  outer [0] = (m->cart->submapper == 1) ? 0x41 : 0; break;
	}
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

/* What games look at to choose a menu: switches for 45, which are at 0, and pads
for 115, which are open */
static int mmc3_multicart_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 45:
		if ( (addr & 0xF000) == 0x5000 && (addr & 0x1F) )
			return addr >> 8 | 1;
		break;
	
	case 115:
		if ( (addr & 0xE003) == 0x6002 )
			return 0;
		break;
	}
	return -1;
}

/* State has outer after that of the MMC3; 37 and 47 save just the first */
static void mmc3_multicart_init( nes_mapper_t* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	mmc3_board_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s +
			((mapper == 37 || mapper == 47) ? 1 : sizeof m->u.mmc3.outer) );
	m->reset_state       = mmc3_multicart_reset_state;
	m->write_intercepted = mmc3_board_write_intercepted;
	m->read              = mmc3_multicart_read;
}

static void mapper044_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_board_write( m, time, addr, data );
	if ( (addr & 0xE001) == 0xA001 )
	{
		m->u.mmc3.outer [0] = data & 7;
		mmc3_board_map( m );
	}
}

static void mapper044_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write = mapper044_write;
}

/* MMC3A: with a latch of 0 its counter stops at 0, where others go on giving
interrupts. outer [2] is whether they are enabled. */
static void mmc3a_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const enabled = &m->u.mmc3.outer [2];
	mmc3_board_write( m, time, addr, data );
	if ( addr >= 0xE000 )
		*enabled = addr & 1;
	if ( *enabled && addr >= 0xC000 )
	{
		mmc3_state_t* const s = &m->u.mmc3.s;
		s->irq_enabled = (s->irq_latch | s->irq_ctr | s->irq_flag) != 0;
		IRQ_CHANGED( m );
	}
}

/* 114: the MMC3's registers are at other addresses, and its banks in another
order */
static nes_addr_t mapper114_unscramble( int type, nes_addr_t addr, int* data )
{
	/* by address bits 14, 13 and 0 */
	static uint16_t const regs [2] [8] = {
		{ 0xA001, 0xA000, 0x8000, 0xC000, 0x8001, 0xC001, 0xE000, 0xE001 },
		{ 0xA001, 0x8001, 0x8000, 0xC001, 0xA000, 0xC000, 0xE000, 0xE001 }
	};
	static uint8_t const banks [2] [8] = {
		{ 0, 3, 1, 5, 6, 7, 2, 4 },
		{ 0, 2, 5, 3, 6, 1, 7, 4 }
	};
	addr = regs [type] [(addr >> 12 & 6) | (addr & 1)];
	if ( addr == 0x8000 )
		*data = (*data & 0xC0) | banks [type] [*data & 7];
	return addr;
}

static void mapper114_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	addr = mapper114_unscramble( m->cart->submapper == 1, addr, &data );
	mmc3a_board_write( m, time, addr, data );
}

static void mapper114_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write = mapper114_write;
}

/* 123: the banks are in the order of the first 114, but no address is moved */
static void mapper123_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xE001) == 0x8000 )
		mapper114_unscramble( 0, 0xA000, &data );
	mmc3_board_write( m, time, addr, data );
}

static int mapper123_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF800) != 0x5800 )
		return 0;
	if ( !(addr & 1) )
	{
		m->u.mmc3.outer [0] = (uint8_t) data;
		mmc3_board_map( m );
	}
	return 1;
}

static void mapper123_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x5800, 0x0800 );
}

static void mapper123_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->reset_state       = mapper123_reset_state;
	m->write             = mapper123_write;
	m->write_intercepted = mapper123_write_intercepted;
}

/* 165: in each half of CHR a bank of 4K is selected by tiles as on the MMC2.
Bank 0 is RAM. */
static int mapper165_bank( nes_mapper_t const* m, int reg )
{
	int const rom  = m->cart->chr_size / 0x1000;
	int const bank = m->u.mmc3.s.banks [reg] >> 2;
	return m->u.mmc3.s.banks [reg] ? bank % NES_MAX( rom, 1 ) : rom;
}

static void mapper165_map_chr( nes_mapper_t* m )
{
	set_chr_bank( m, 0x0000, bank_4k, mapper165_bank( m, 0 ) );
	set_chr_bank( m, 0x1000, bank_4k, mapper165_bank( m, 2 ) );
	set_chr_bank_ex( m, 0x0000, bank_4k, mapper165_bank( m, 1 ) );
	set_chr_bank_ex( m, 0x1000, bank_4k, mapper165_bank( m, 4 ) );
}

static void mapper165_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mapper165_map_chr( m );
}

static void mapper165_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_write( m, time, addr, data );
	if ( addr < 0xA000 )
		mapper165_map_chr( m );
}

static void mapper165_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	memset( m->emu->ppu.mmc24_latched, 0, sizeof m->emu->ppu.mmc24_latched );
}

static void mapper165_init( nes_mapper_t* m )
{
	mapper004_init( m );
	m->reset_state   = mapper165_reset_state;
	m->apply_mapping = mapper165_apply_mapping;
	m->write         = mapper165_write;
}

/* 52: one of its games counts on an MMC3A */
static void mapper052_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write = mmc3a_board_write;
}

/* 191: a register at $90AA selects half of the CHR and what the last 16K of
PRG are */
static void mapper191_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xF0FF) == 0x90AA && m->cart->submapper == 1 )
	{
		m->u.mmc3.outer [0] = (uint8_t) data;
		mmc3_board_map( m );
		return;
	}
	mmc3_board_write( m, time, addr, data );
}

static void mapper191_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	/* without the register, it's as if it were 3 */
	m->u.mmc3.outer [0] = (m->cart->submapper == 1) ? 0 : 3;
}

static void mapper191_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper191_write;
	m->write_intercepted = NULL;
	m->read              = NULL;
	m->reset_state       = mapper191_reset_state;
}

/* 195: writing to CHR ROM selects which banks are RAM, by the number of the
bank written to. There is another 4K of RAM. */
static void mapper195_chr_rom_written( nes_core_t* core, int addr )
{
	nes_mapper_t* const m = &core->mapper;
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const page = (addr >> 10 & 7) ^ ((s->mode & 0x80) ? 4 : 0);
	int const bank = s->banks [(page < 4) ? page >> 1 : page - 2];
	if ( (bank & 0x80) && bank != m->u.mmc3.outer [0] )
	{
		m->u.mmc3.outer [0] = (uint8_t) bank;
		mmc3_board_map( m );
	}
}

/* 4K of RAM at $5000 */
static void mmc3_add_extra_ram( nes_mapper_t* m )
{
	m->emu->extra_ram_size = 0x1000;
	nes_cpu_map_code( &m->emu->cpu, 0x5000, 0x1000, m->emu->extra_ram );
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static int extra_ram_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->emu->extra_ram [addr & 0xFFF] = (uint8_t) data;
	return 1;
}

/* what is mapped there, for code to run in too */
static int extra_ram_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	return ((addr & 0xF000) == 0x5000) ? *nes_cpu_get_code( &m->emu->cpu, addr ) : -1;
}

static void mapper195_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.outer [0] = 0x82; /* some dumps don't select, and need this */
	m->emu->ppu.chr_rom_written = mapper195_chr_rom_written;
	mmc3_add_extra_ram( m );
}

static void mapper195_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = extra_ram_write_intercepted;
	m->read              = extra_ram_read;
	m->reset_state       = mapper195_reset_state;
}

/* 12: a register for bit 8 of the CHR banks in each half. A bank gets it when
it is next set, which some games made for emulators count on. */
static void mapper012_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const mode = m->u.mmc3.s.mode;
	int slots = 0;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		if ( (mode ^ data) & 0x80 )
			slots = 0xFF;
		break;
	
	case 0x8001:
		if ( (mode & 7) < 6 )
			slots = ((mode & 7) < 2) ? 3 << (mode & 7) * 2 : 4 << (mode & 7);
		if ( mode & 0x80 )
			slots = (slots << 4 | slots >> 4) & 0xFF;
		break;
	}
	if ( slots )
	{
		int const bits = ((outer [0] & 0x01) ? 0x0F : 0) | ((outer [0] & 0x10) ? 0xF0 : 0);
		outer [1] = (uint8_t) ((outer [1] & ~slots) | (bits & slots));
	}
	mmc3a_board_write( m, time, addr, data );
}

static int mapper012_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xE100) != 0x4100 )
		return 0;
	m->u.mmc3.outer [0] = (uint8_t) data;
	return 1;
}

/* language, of which just this one is known */
static int mapper012_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return ((addr & 0xE100) == 0x4100) ? 1 : -1;
}

static void mapper012_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x4000, 0x2000 );
	INTERCEPT_READS( m, 0x4000, 0x2000 );
}

static void mapper012_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper012_write;
	m->write_intercepted = mapper012_write_intercepted;
	m->read              = mapper012_read;
	m->reset_state       = mapper012_reset_state;
}

/* 134: once locked, just the low bits of the CNROM bank can change */
static int mapper134_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	if ( !(outer [0] & 0x80) )
		outer [addr & 3] = (uint8_t) data;
	else if ( (addr & 3) == 2 )
		outer [2] = (uint8_t) ((outer [2] & ~3) | (data & 3));
	mmc3_board_map( m );
	return 0; /* RAM is written too */
}

static void mapper134_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	memset( m->emu->extra_ram, 0, 0x1000 ); /* what pads read as */
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper134_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = mapper134_write_intercepted;
	m->reset_state       = mapper134_reset_state;
}

/* 189: boards differ in where the register is and which bits it has; no game
minds if it has them all */
static int mapper189_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x4020 || addr > 0x7FFF )
		return 0;
	m->u.mmc3.outer [0] = (uint8_t) (data | data >> 4);
	mmc3_board_map( m );
	return 1;
}

static void mapper189_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x4000, 0x4000 );
}

static void mapper189_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = mapper189_write_intercepted;
	m->reset_state       = mapper189_reset_state;
}

/* 198: PRG in two chips, and 4K more RAM, which 199 has as well */
static void mapper198_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	mmc3_add_extra_ram( m );
}

static void mapper198_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = extra_ram_write_intercepted;
	m->read              = extra_ram_read;
	m->reset_state       = mapper198_reset_state;
}

/* 249: a register at $5000 selects how address lines are scrambled */
static int mapper249_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->u.mmc3.outer [0] = (uint8_t) data;
	mmc3_board_map( m );
	return 1;
}

static void mapper249_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static void mapper249_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = mapper249_write_intercepted;
	m->reset_state       = mapper249_reset_state;
}

/* 250: an MMC3 with A10 as A0, and A7-A0 as the data */
static void mapper250_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) data;
	mmc3_write( m, time, (addr & 0xE000) | (addr >> 10 & 1), addr & 0xFF );
}

static void mapper250_init( nes_mapper_t* m )
{
	mapper004_init( m );
	m->write = mapper250_write;
}

/* 254: RAM reads back wrong until $8000 is written */
static void mapper254_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xE001) == 0x8000 )
		m->u.mmc3.outer [0] = 1;
	if ( (addr & 0xE001) == 0xA001 )
		m->u.mmc3.outer [1] = (uint8_t) data;
	mmc3_write( m, time, addr, data );
}

static int mapper254_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF || m->u.mmc3.outer [0] || !(m->u.mmc3.s.sram_mode & 0x80) )
		return -1;
	return m->emu->sram [addr & 0x1FFF] ^ m->u.mmc3.outer [1];
}

static void mapper254_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_READS( m, 0x6000, 0x2000 );
}

static void mapper254_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer );
	m->write       = mapper254_write;
	m->read        = mapper254_read;
	m->reset_state = mapper254_reset_state;
}

/* 121: a value written to $8001 can go to one of three registers, by an index at
$8003, that take the place of the last three PRG banks */
static void mapper121_set_bank( nes_mapper_t* m )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const bank = outer [6];
	switch ( outer [5] & 0x3F )
	{
	case 0x2C:
		if ( !bank )
			break;
		/* fall through */
	case 0x20: case 0x26: case 0x29: case 0x2B: case 0x3C: case 0x3F:
		outer [0] = (uint8_t) bank;
		break;
	
	case 0x28: outer [1] = (uint8_t) bank; break;
	case 0x2A: outer [2] = (uint8_t) bank; break;
	case 0x2F: break;
	default:   outer [5] = 0; break;
	}
}

static void mapper121_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const index = outer [5] & 0x3F;
	if ( (addr & 0xE001) == 0x8001 )
	{
		if ( addr & 2 )
		{
			outer [5] = (uint8_t) data;
			addr = 0x8000;
		}
		else
		{
			outer [6] = (uint8_t) ((data << 5 & 0x20) | (data << 3 & 0x10) | (data << 1 & 0x08) |
					(data >> 1 & 0x04) | (data >> 3 & 0x02) | (data >> 5 & 0x01));
		}
		if ( addr == 0x8000 || index == 0x26 || index == 0x28 || index == 0x2A )
			mapper121_set_bank( m );
	}
	mmc3_board_write( m, time, addr, data );
}

static int mapper121_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->u.mmc3.outer [4] = (uint8_t) data;
	if ( (addr & 0x180) == 0x180 )
	{
		m->u.mmc3.outer [3] = (uint8_t) data;
		mmc3_board_map( m );
	}
	return 1;
}

/* protection of 121, 187 and 196 */
static int mapper121_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	static uint8_t const values [4] = { 0x83, 0x83, 0x42, 0x00 };
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return -1;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 121: return values [m->u.mmc3.outer [4] & 3];
	case 187: return values [0];
	}
	return 0; /* a pad, which is open */
}

static void mapper121_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.outer [3] = 0x80;
	m->u.mmc3.outer [4] = 3;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper121_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper121_write;
	m->write_intercepted = mapper121_write_intercepted;
	m->read              = mapper121_read;
	m->reset_state       = mapper121_reset_state;
}

/* 126: an MMC3 with modes that do what most simple boards do */
static void mapper126_mirror( nes_mapper_t* m )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	int const mirror = m->u.mmc3.s.mirror;
	if ( outer [3] & 0x20 )
		mirror_single( m, m->u.mmc3.s.banks [6] >> 4 & 1 );
	else if ( (outer [1] & 2) && (mirror & 2) )
		mirror_single( m, mirror & 1 );
	else if ( mirror & 1 )
		mirror_horiz( m );
	else
		mirror_vert( m );
}

static void mapper126_apply_mapping( nes_mapper_t* m )
{
	mmc3_board_apply_mapping( m );
	mapper126_mirror( m );
}

static void mapper126_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (m->u.mmc3.outer [3] & 9) == 9 )
		addr = 0x8001; /* as boards with one register have it */
	mmc3_board_write( m, time, addr, data );
	if ( addr < 0xC000 )
		mapper126_mirror( m );
}

static int mapper126_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF || (m->u.mmc3.s.sram_mode & 0xC0) != 0x80 )
		return 0;
	if ( (addr & 3) == 2 ) /* bits of this one are locked by others of it */
	{
		int const locked = ((outer [2] & 0x80) ? 0xF0 : 0) | (outer [2] >> 3 & 0x0E);
		outer [2] = (uint8_t) ((outer [2] & locked) | (data & ~locked));
	}
	else if ( !(outer [3] & 0x80) )
	{
		outer [addr & 3] = (uint8_t) data;
	}
	mmc3_board_map( m );
	mapper126_mirror( m );
	return 0; /* RAM is written too */
}

static void mapper126_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper126_write;
	m->write_intercepted = mapper126_write_intercepted;
	m->read              = NULL;
	m->apply_mapping     = mapper126_apply_mapping;
}

/* 182 */
static void mapper182_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	addr = mapper114_unscramble( 0, addr, &data );
	mmc3_board_write( m, time, addr, data );
}

static void mapper182_init( nes_mapper_t* m )
{
	mapper114_init( m );
	if ( MAPPER182_IS_MULTICART( m ) )
		m->write = mapper182_write;
}

/* 187 */
static int mapper187_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF001) != 0x5000 && addr != 0x6000 )
		return 0;
	m->u.mmc3.outer [0] = (uint8_t) data;
	mmc3_board_map( m );
	return 1;
}

static void mapper187_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x5000, 0x1800 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper187_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = mapper187_write_intercepted;
	m->read              = mapper121_read;
	m->reset_state       = mapper187_reset_state;
}

/* 196: other address lines as A0 */
static void mapper196_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int a0;
	switch ( m->cart->submapper )
	{
	case 1:
	case 3:  a0 = addr >> 1 & 1; break;
	case 2:  a0 = addr >> 2 & 1; break;
	default: a0 = (addr & 1) ^ ((addr & 0x0E) != 0); break;
	}
	mmc3_board_write( m, time, (addr & 0xF000) | a0, data );
}

static void mapper196_reset_state( nes_mapper_t* m )
{
	mmc3_multicart_reset_state( m );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper196_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write       = mapper196_write;
	m->read        = mapper121_read;
	m->reset_state = mapper196_reset_state;
}

/* 208: PRG and mirroring have a register, and there are four more that give back
what is written to them after an exclusive or by a table. Games run what
they put in those. */
static void mapper208_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	uint8_t* const regs = m->emu->extra_ram + 0x800;
	int i;
	mmc3_board_apply_mapping( m );
	if ( m->cart->submapper == 1 )
		return;
	
	for ( i = 0; i < 0x800; i++ )
		regs [i] = outer [i & 3];
	nes_cpu_map_code( &m->emu->cpu, 0x5800, 0x800, regs );
	
	if ( outer [5] & 0x20 )
		mirror_horiz( m );
	else
		mirror_vert( m );
}

static void mapper208_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xE001) != 0xA000 || m->cart->submapper == 1 )
		mmc3_board_write( m, time, addr, data );
}

static int mapper208_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	static uint8_t const table [0x100] = {
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x49, 0x19, 0x09, 0x59, 0x49, 0x19, 0x09,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x51, 0x41, 0x11, 0x01, 0x51, 0x41, 0x11, 0x01,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x49, 0x19, 0x09, 0x59, 0x49, 0x19, 0x09,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x51, 0x41, 0x11, 0x01, 0x51, 0x41, 0x11, 0x01,
		0x00, 0x10, 0x40, 0x50, 0x00, 0x10, 0x40, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x08, 0x18, 0x48, 0x58, 0x08, 0x18, 0x48, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x10, 0x40, 0x50, 0x00, 0x10, 0x40, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x08, 0x18, 0x48, 0x58, 0x08, 0x18, 0x48, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x58, 0x48, 0x18, 0x08, 0x58, 0x48, 0x18, 0x08,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x50, 0x40, 0x10, 0x00, 0x50, 0x40, 0x10, 0x00,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x58, 0x48, 0x18, 0x08, 0x58, 0x48, 0x18, 0x08,
		0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x50, 0x40, 0x10, 0x00, 0x50, 0x40, 0x10, 0x00,
		0x01, 0x11, 0x41, 0x51, 0x01, 0x11, 0x41, 0x51, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x09, 0x19, 0x49, 0x59, 0x09, 0x19, 0x49, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x01, 0x11, 0x41, 0x51, 0x01, 0x11, 0x41, 0x51, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x09, 0x19, 0x49, 0x59, 0x09, 0x19, 0x49, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
	};
	uint8_t* const outer = m->u.mmc3.outer;
	(void) time;
	if ( (addr & 0xD800) == 0x4800 )
	{
		outer [5] = (uint8_t) data;
		mmc3_board_map( m );
		if ( data & 0x20 )
			mirror_horiz( m );
		else
			mirror_vert( m );
	}
	else if ( (addr & 0xF800) == 0x5000 )
	{
		outer [4] = (uint8_t) data;
	}
	else if ( (addr & 0xF800) == 0x5800 )
	{
		int i;
		data ^= table [outer [4]];
		outer [addr & 3] = (uint8_t) data;
		for ( i = addr & 3; i < 0x800; i += 4 )
			m->emu->extra_ram [0x800 + i] = (uint8_t) data;
	}
	else
	{
		return 0;
	}
	return 1;
}

static void mapper208_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.outer [5] = 0x11;
	if ( m->cart->submapper != 1 )
	{
		INTERCEPT_WRITES( m, 0x4800, 0x2800 );
		INTERCEPT_READS( m, 0x5800, 0x800 );
	}
}

static void mapper208_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper208_write;
	m->write_intercepted = mapper208_write_intercepted;
	m->read              = extra_ram_read;
	m->apply_mapping     = mapper208_apply_mapping;
	m->reset_state       = mapper208_reset_state;
}

/* 215: how addresses and banks are scrambled is up to a register */
static void mapper215_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	/* registers as address bits 14, 13 and 0 */
	static uint8_t const regs [8] [8] = {
		{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 3, 2, 0, 4, 1, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		{ 5, 0, 1, 2, 3, 7, 6, 4 }, { 3, 1, 0, 5, 2, 4, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }
	};
	static uint8_t const banks [8] [8] = {
		{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 2, 6, 1, 7, 3, 4, 5 }, { 0, 5, 4, 1, 7, 2, 6, 3 },
		{ 0, 6, 3, 7, 5, 2, 4, 1 }, { 0, 2, 5, 3, 6, 1, 7, 4 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }
	};
	int const mode = m->u.mmc3.outer [2] & 7;
	int const reg  = regs [mode] [(addr >> 12 & 6) | (addr & 1)];
	if ( !reg )
		data = (data & 0xC0) | banks [mode] [data & 7];
	mmc3_board_write( m, time, 0x8000 | (reg & 6) << 12 | (reg & 1), data );
}

static int mapper215_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	(void) time;
	switch ( addr & 0xF007 )
	{
	case 0x5000: outer [0] = (uint8_t) data; break;
	case 0x5001: outer [1] = (uint8_t) data; break;
	case 0x5002: outer [3] = (uint8_t) data; break;
	case 0x5007: outer [2] = (uint8_t) data; break;
	default: return 0;
	}
	mmc3_board_map( m );
	return 1;
}

static int mapper215_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	static uint8_t const values [8] [8] = {
		{ 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 3, 0 }, { 0, 0, 0, 0, 3, 4, 0, 0 },
		{ 0, 0, 0, 1, 0, 4, 5, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0 },
		{ 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 1, 2, 4, 15, 0 }
	};
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return -1;
	return 0x50 | values [m->u.mmc3.outer [3] & 7] [addr & 7];
}

static void mapper215_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.outer [1] = 0x0F;
	m->u.mmc3.outer [3] = 7;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper215_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper215_write;
	m->write_intercepted = mapper215_write_intercepted;
	m->read              = mapper215_read;
	m->reset_state       = mapper215_reset_state;
}

/* 219: another set of bank numbers, with the banks' bits in other places */
static void mapper219_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	uint8_t* const banks = m->u.mmc3.s.banks;
	int const index = m->u.mmc3.s.mode;
	if ( (addr & 0xE003) == 0x8002 )
		outer [2] = (uint8_t) data;
	
	if ( (addr & 0xE001) != 0x8001 || !(outer [2] & 0x20) )
	{
		mmc3_board_write( m, time, addr, data );
		return;
	}
	
	if ( index >= 0x08 && index <= 0x1F )
	{
		uint8_t* const bank = &banks [(index - 8) >> 2];
		if ( index & 1 )
			*bank = (uint8_t) ((*bank & 0xF0) | (data >> 1 & 0x0F));
		else
			*bank = (uint8_t) ((*bank & 0x0F) | (data << 4 & 0xF0));
	}
	else if ( index == 0x25 || index == 0x26 )
	{
		banks [6 | (index & 1)] = (uint8_t) ((data >> 5 & 1) | (data >> 3 & 2) | (data >> 1 & 4) |
				(data << 1 & 8));
	}
	mmc3_board_map( m );
}

static int mapper219_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	m->u.mmc3.outer [addr & 1] = (uint8_t) data;
	mmc3_board_map( m );
	return 1;
}

static void mapper219_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.outer [1] = 0x20;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static void mapper219_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write             = mapper219_write;
	m->write_intercepted = mapper219_write_intercepted;
	m->read              = NULL;
	m->reset_state       = mapper219_reset_state;
}

/* 224 */
static int mapper224_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const index = addr & 7;
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	if ( index == 2 ) /* bits of this one are locked by others of it */
	{
		if ( outer [2] & 0x80 )
			data = (data & 0x0F) | (outer [2] & 0xF0);
		data &= (~outer [2] >> 3 & 0x0E) | 0xF1;
	}
	else if ( outer [3] & 0x80 )
	{
		return 1;
	}
	outer [index] = (uint8_t) data;
	mmc3_board_map( m );
	return 1;
}

static void mapper224_init( nes_mapper_t* m )
{
	mmc3_multicart_init( m );
	m->write_intercepted = mapper224_write_intercepted;
	m->read              = NULL;
	m->reset_state       = mapper249_reset_state; /* its register is there too */
}

/* 238: an MMC3 and a register that reads back as something else */
static int mapper238_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	static uint8_t const values [4] = { 0, 2, 2, 3 };
	(void) time;
	if ( addr < 0x4020 || addr > 0x7FFF )
		return 0;
	m->u.mmc3.outer [0] = values [data & 3];
	return 1;
}

static int mapper238_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	return (addr >= 0x4020 && addr <= 0x7FFF) ? m->u.mmc3.outer [0] : -1;
}

static void mapper238_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_WRITES( m, 0x4000, 0x4000 );
	INTERCEPT_READS( m, 0x4000, 0x4000 );
}

static void mapper238_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer );
	m->write_intercepted = mapper238_write_intercepted;
	m->read              = mapper238_read;
	m->reset_state       = mapper238_reset_state;
}

/* 14 and 116: a VRC2, an MMC3 and, on 116, an MMC1 in one. Each keeps its
registers while another is in use. */
enum { chip_vrc2_chr = 0, chip_vrc2_prg = 8, chip_vrc2_mirror = 10, chip_mmc1 = 11, chip_mmc1_buf = 15,
		chip_mmc1_bit = 16 };

/* Which it is: 0 for VRC2, 1 for MMC3 and 2 for MMC1 */
static int multichip_mode( nes_mapper_t const* m )
{
	int const reg = m->u.mmc3.outer [0];
	if ( nes_cart_mapper_code( m->cart ) == 14 )
		return reg >> 1 & 1;
	return (reg & 2) ? 2 : reg & 1;
}

static void multichip_map( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const chips = m->u.mmc3.chips;
	int const reg    = m->u.mmc3.outer [0];
	int const game   = m->u.mmc3.outer [3];
	int const is_116 = (nes_cart_mapper_code( m->cart ) == 116);
	int const mode   = multichip_mode( m );
	int prg_mask = 0x3F;
	int prg_high = 0;
	int chr_mask = 0xFF;
	int chr_high = (is_116 && m->cart->submapper != 3) ? reg << 6 & 0x100 : 0;
	int mirror;
	int i;
	
	if ( is_116 && m->cart->submapper == 3 ) /* the first game is twice as large */
	{
		prg_mask = game ? 0x0F : 0x1F;
		prg_high = game ? game << 4 : 0;
		chr_mask = game ? 0x7F : 0xFF;
		chr_high = game ? game << 7 : 0;
	}
	
	if ( mode == 2 )
	{
		uint8_t const* const regs = chips + chip_mmc1;
		for ( i = 0; i < 2; i++ )
		{
			int bank = (regs [3] & ~1) | i;
			if ( regs [0] & 8 )
				bank = (regs [0] & 4) ? regs [3] | (i ? 0x0F : 0) : regs [3] & (i ? 0x0F : 0);
			bank &= 0x0F;
			if ( m->cart->submapper == 2 )
				bank >>= 1;
			set_prg_bank( m, 0x8000 + i * 0x4000, bank_16k, (bank & prg_mask >> 1) | prg_high >> 1 );
			
			bank = (regs [0] & 0x10) ? regs [1 + i] : (regs [1] & ~1) | i;
			set_chr_bank( m, i * 0x1000, bank_4k, (bank & chr_mask >> 2) | chr_high >> 2 );
		}
		mirror = regs [0] & 3;
		if ( mirror < 2 )
			mirror_single( m, mirror );
		mirror = (mirror < 2) ? -1 : mirror & 1;
	}
	else
	{
		int const chr_xor = (s->mode & 0x80) ? 4 : 0;
		int const prg_xor = (s->mode & 0x40) ? 2 : 0;
		for ( i = 0; i < 4; i++ )
		{
			int bank = 0xFC | i;
			if ( mode && !(i & 1) && (i ^ prg_xor) == 0 )
				bank = s->banks [6];
			else if ( mode && !(i & 1) )
				bank = 0xFE;
			else if ( i < 2 )
				bank = mode ? s->banks [7] : chips [chip_vrc2_prg + i];
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (bank & prg_mask) | prg_high );
		}
		for ( i = 0; i < 8; i++ )
		{
			int const from = i ^ chr_xor;
			int bank = chips [chip_vrc2_chr + i];
			if ( mode )
				bank = (from < 4) ? (s->banks [from >> 1] & ~1) | (from & 1) : s->banks [from - 2];
			if ( !is_116 )
				chr_high = reg << ((i < 4) ? 5 : (i < 6) ? 3 : 1) & 0x100;
			set_chr_bank( m, i * 0x400, bank_1k, (bank & chr_mask) | chr_high );
		}
		mirror = (mode ? s->mirror : chips [chip_vrc2_mirror]) & 1;
	}
	
	if ( mirror == 1 )
		mirror_horiz( m );
	else if ( mirror == 0 )
		mirror_vert( m );
}

static void multichip_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	multichip_map( m );
}

/* The MMC3 doesn't count while another is in use. */
static void multichip_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	mmc3_state_t const saved = m->u.mmc3.s;
	mmc3_run_until( m, end_time );
	if ( multichip_mode( m ) != 1 )
		m->u.mmc3.s = saved;
}

static void multichip_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	multichip_run_until( m, end_time );
	m->u.mmc3.next_time = mmc3_first_scanline;
}

static nes_time_t multichip_next_irq( nes_mapper_t* m, nes_time_t present )
{
	if ( multichip_mode( m ) == 1 )
		return mmc3_next_irq( m, present );
	multichip_run_until( m, present );
	return NO_IRQ;
}

static void multichip_a12_clocked( nes_mapper_t* m )
{
	if ( multichip_mode( m ) == 1 )
		mmc3_a12_clocked( m );
}

static void multichip_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const chips = m->u.mmc3.chips;
	switch ( multichip_mode( m ) )
	{
	case 0:
		switch ( addr & 0xF000 )
		{
		case 0x8000:
		case 0xA000:
			chips [chip_vrc2_prg + (addr >> 13 & 1)] = (uint8_t) data;
			break;
		
		case 0x9000:
			chips [chip_vrc2_mirror] = (uint8_t) data;
			break;
		
		case 0xF000:
			return;
		
		default: {
			uint8_t* const bank = &chips [chip_vrc2_chr + ((((addr & 0xF000) - 0xB000) >> 11) | (addr >> 1 & 1))];
			if ( addr & 1 )
				*bank = (uint8_t) ((*bank & 0x0F) | (data << 4 & 0xF0));
			else
				*bank = (uint8_t) ((*bank & 0xF0) | (data & 0x0F));
		}
		}
		break;
	
	case 1:
		mmc3_write( m, time, addr, data );
		if ( addr >= 0xC000 )
			return;
		break;
	
	default:
		if ( data & 0x80 )
		{
			chips [chip_mmc1] |= 0x0C;
			chips [chip_mmc1_buf] = 0;
			chips [chip_mmc1_bit] = 0;
			break;
		}
		chips [chip_mmc1_buf] |= (data & 1) << (chips [chip_mmc1_bit] & 7);
		if ( ++chips [chip_mmc1_bit] < 5 )
			return;
		chips [chip_mmc1 + (addr >> 13 & 3)] = chips [chip_mmc1_buf] & 0x1F;
		chips [chip_mmc1_buf] = 0;
		chips [chip_mmc1_bit] = 0;
		break;
	}
	multichip_map( m );
}

static int multichip_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const chips = m->u.mmc3.chips;
	int const is_116 = (nes_cart_mapper_code( m->cart ) == 116);
	int const changed = m->u.mmc3.outer [0] ^ data;
	if ( is_116 ? (addr & 0xE100) != 0x4100 : addr != 0xA131 )
		return 0;
	
	multichip_run_until( m, time );
	m->u.mmc3.outer [0] = (uint8_t) data;
	if ( is_116 && (changed & 3) && (data & 2) && m->cart->submapper != 1 )
	{
		chips [chip_mmc1] |= 0x0C;
		chips [chip_mmc1_buf] = 0;
		chips [chip_mmc1_bit] = 0;
	}
	multichip_map( m );
	IRQ_CHANGED( m );
	return 1;
}

static void multichip_reset_state( nes_mapper_t* m )
{
	uint8_t* const chips = m->u.mmc3.chips;
	int i;
	mmc3_reset_state( m );
	chips [chip_mmc1] = 0x0C;
	if ( nes_cart_mapper_code( m->cart ) == 116 )
	{
		m->u.mmc3.outer [0] = 1;
		memset( chips + chip_vrc2_chr, 0xFF, 8 );
		INTERCEPT_WRITES( m, 0x4000, 0x2000 );
		return;
	}
	for ( i = 0; i < 8; i++ )
		chips [chip_vrc2_chr + i] = (uint8_t) i;
}

static void multichip_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer + sizeof m->u.mmc3.chips );
	m->reset_state       = multichip_reset_state;
	m->apply_mapping     = multichip_apply_mapping;
	m->write             = multichip_write;
	m->write_intercepted = multichip_write_intercepted;
	m->run_until         = multichip_run_until;
	m->end_frame         = multichip_end_frame;
	m->next_irq          = multichip_next_irq;
	m->a12_clocked       = multichip_a12_clocked;
}

/* 176: an MMC3 with modes and high bits of banks at $5000. Submappers are its
variants; 1 and 2 can have four more bank registers, as the RAMBO-1 has, and 2
has 32K of RAM. */
enum { chip_more_banks = 0, chip_latch = 4 };

#define MAPPER176_EXTENDED( m ) (((m)->cart->submapper == 1 || (m)->cart->submapper == 2) &&\
		((m)->u.mmc3.outer [3] & 2))

/* $A001 of 2 selects RAM banks */
#define MAPPER176_RAM_BANKS( m ) ((m)->cart->submapper == 2 && ((m)->u.mmc3.s.sram_mode & 0x20))

static void mapper176_map_prg( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const outer = m->u.mmc3.outer;
	uint8_t const* const chips = m->u.mmc3.chips;
	int const mode = outer [0] & 7;
	int const type = m->cart->submapper;
	int mask = 0x3F >> mode;
	int high = outer [1] & 0x7F; /* in 16K */
	int i;
	
	switch ( type )
	{
	case 2:
		high |= (outer [0] << 4 & 0x80) | (outer [0] << 1 & 0x100) | (outer [2] << 3 & 0x600) |
				(outer [2] << 6 & 0x800);
		break;
	case 3: high |= outer [5] << 7; break;
	case 4: high |= outer [2] & 0x80; break;
	case 5: high = (high & 0x1F) | outer [5] << 5; break;
	}
	if ( mode == 0 && (type == 3 || (type == 1 && MAPPER176_EXTENDED( m ))) )
		mask = 0xFF;
	
	for ( i = 0; i < 4; i++ )
	{
		int const from = (s->mode & 0x40) && !(i & 1) ? i ^ 2 : i;
		int bank;
		switch ( mode )
		{
		case 0:
		case 1:
		case 2: /* MMC3 */
			bank = (from < 2) ? s->banks [6 + from] :
					MAPPER176_EXTENDED( m ) ? chips [chip_more_banks + from - 2] : 0xFC | from;
			bank = (bank & mask) | (high << 1 & ~mask);
			break;
		
		case 3: /* NROM, of 16K */
			bank = high << 1 | (i & 1);
			break;
		
		case 4: /* and of 32K */
			bank = (high & ~1) << 1 | i;
			break;
		
		default: /* UNROM */
			bank = (i < 2) ? (high & ~7) | (chips [chip_latch] & 7) : high | 7;
			bank = bank << 1 | (i & 1);
			break;
		}
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, bank );
	}
}

static void mapper176_map_chr( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const outer = m->u.mmc3.outer;
	uint8_t const* const chips = m->u.mmc3.chips;
	int const type = m->cart->submapper;
	int const rom  = m->cart->chr_size / 0x400;
	int const ram  = rom ? m->cart->chr_ram_size : 0;
	int const all_ram   = ram && (outer [0] & 0x60) == 0x20;
	int const some_ram  = ram && MAPPER176_RAM_BANKS( m ) && (s->sram_mode & 4);
	int const high = outer [2] | ((type == 3) ? outer [6] << 8 : 0); /* in 8K */
	int i;
	for ( i = 0; i < 8; i++ )
	{
		int bank;
		if ( outer [0] & 0x40 ) /* 8K, with a latch on some */
		{
			int const mask = (type != 1 && type != 5) || (outer [0] & 0x20) ? 0 : (outer [0] & 0x10) ? 1 : 3;
			bank = ((type == 5) ? high : high & ~mask) | (chips [chip_latch] & mask);
			bank = bank << 3 | i;
		}
		else
		{
			int const mask = (outer [0] & 0x10) ? 0x7F : 0xFF;
			int const from = (s->mode & 0x80) ? i ^ 4 : i;
			if ( from >= 4 )
				bank = s->banks [from - 2];
			else if ( !MAPPER176_EXTENDED( m ) )
				bank = (s->banks [from >> 1] & ~1) | (from & 1);
			else
				bank = (from & 1) ? chips [chip_more_banks + 2 + (from >> 1)] : s->banks [from >> 1];
			bank = (bank & mask) | (high << 3 & ~mask);
		}
		if ( all_ram || (some_ram && bank < 8) )
			bank = rom + bank % (ram / 0x400);
		else if ( rom )
			bank %= rom;
		if ( nes_cart_mapper_code( m->cart ) != 523 )
			set_chr_bank( m, i * 0x400, bank_1k, bank );
		else if ( !(i & 1) )
			set_chr_bank( m, i * 0x400, bank_2k, bank );
	}
}

static void mapper176_map( nes_mapper_t* m )
{
	int const mirror = m->u.mmc3.s.mirror & ((m->cart->submapper == 2) ? 3 : 1);
	mapper176_map_prg( m );
	mapper176_map_chr( m );
	if ( nes_cart_mapper_code( m->cart ) == 523 )
		MIRROR_HV( m, !(nes_cart_mirroring( m->cart ) & 1) )
	else if ( mirror & 2 )
		mirror_single( m, mirror & 1 );
	else if ( mirror )
		mirror_horiz( m );
	else
		mirror_vert( m );
	
	if ( m->cart->submapper == 2 )
	{
		int const ram_mode = MAPPER176_RAM_BANKS( m ) ? m->u.mmc3.s.sram_mode : 0x40;
		nes_cpu_t* const cpu = &m->emu->cpu;
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( cpu, 0x6000, 0x2000, m->emu->extra_ram + (ram_mode & 3) * 0x2000 );
		nes_cpu_map_code( cpu, 0x5000, 0x1000,
				(ram_mode & 0x40) ? m->emu->open_bus + 0x1000 : m->emu->extra_ram + 0x5000 );
	}
	else
	{
		ENABLE_SRAM( m, 1, 0 );
	}
}

static void mapper176_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mapper176_map( m );
}

static void mapper176_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_state_t* const s = &m->u.mmc3.s;
	uint8_t* const chips = m->u.mmc3.chips;
	chips [chip_latch] = (uint8_t) data;
	switch ( addr & 0xE003 )
	{
	case 0x8000:
		if ( m->cart->submapper == 2 && (data == 0x46 || data == 0x47) )
			data ^= 1;
		s->mode = (uint8_t) data;
		break;
	
	case 0x8001: {
		int const index = s->mode & (MAPPER176_EXTENDED( m ) ? 15 : 7);
		if ( index < 8 )
			s->banks [index] = (uint8_t) data;
		else if ( index < 12 )
			chips [chip_more_banks + index - 8] = (uint8_t) data;
		break;
	}
	
	case 0x8002:
	case 0x8003:
		break;
	
	case 0xA000:
	case 0xA002:
		s->mirror = (uint8_t) data;
		break;
	
	case 0xA001:
	case 0xA003:
		s->sram_mode = (uint8_t) ((data & 0x20) ? data : data & 0xC0);
		break;
	
	default:
		mmc3_write( m, time, addr, data );
		if ( !(m->u.mmc3.outer [0] & 0x40) && (m->u.mmc3.outer [0] & 7) < 5 )
			return; /* the latch isn't in use */
	}
	mapper176_map( m );
}

static int mapper176_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const type = m->cart->submapper;
	(void) time;
	if ( addr < 0x4800 || addr > 0x7FFF )
		return 0;
	
	if ( addr >= 0x6000 )
	{
		int const bank = MAPPER176_RAM_BANKS( m ) ? m->u.mmc3.s.sram_mode & 3 : 0;
		if ( type != 2 )
			return 0;
		m->emu->extra_ram [bank * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
		return 1;
	}
	
	if ( addr < 0x5000 )
	{
		if ( type != 5 )
			return 0;
		outer [5] = (uint8_t) data;
	}
	else if ( MAPPER176_RAM_BANKS( m ) && !(m->u.mmc3.s.sram_mode & 0x40) )
	{
		m->emu->extra_ram [0x5000 + (addr & 0xFFF)] = (uint8_t) data;
		return 1;
	}
	else if ( addr & 0x10 ) /* others with other jumpers, which are at 0 */
	{
		outer [addr & ((type == 3) ? 7 : 3)] = (uint8_t) data;
	}
	mapper176_map( m );
	return 1;
}

static void mapper176_reset_state( nes_mapper_t* m )
{
	uint8_t* const chips = m->u.mmc3.chips;
	mmc3_reset_state( m );
	m->u.mmc3.s.mirror = 0;
	memset( chips + chip_more_banks, 0xFF, 4 );
	chips [chip_more_banks] = 0xFE;
	/* carts of this size have their menu at the end of the second 512K */
	if ( m->cart->prg_size == 0x100000 && m->cart->chr_size == 0x100000 )
		m->u.mmc3.outer [1] = 0x20;
	if ( m->cart->submapper == 1 )
		m->u.mmc3.outer [1] = 0xFF;
	INTERCEPT_WRITES( m, 0x4800, 0x1800 );
	if ( m->cart->submapper == 2 )
	{
		m->emu->extra_ram_size = nes_core_large_ram_size;
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		INTERCEPT_READS( m, 0x5000, 0x1000 );
	}
}

static void mapper176_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer + sizeof m->u.mmc3.chips );
	m->reset_state       = mapper176_reset_state;
	m->apply_mapping     = mapper176_apply_mapping;
	m->write             = mapper176_write;
	m->write_intercepted = mapper176_write_intercepted;
	m->read              = extra_ram_read;
}

/* Sunsoft-4 (68): nametables can come from the last 128K of CHR ROM. The extra
ROM that one game has on a cartridge of its own isn't supported. */

static void sunsoft4_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs; /* CHR [4], nametables [2], control, PRG */
	int const mode = regs [6] & 3;
	int page;
	
	ENABLE_SRAM( m, regs [7] >> 4 & 1, 0 );
	set_prg_bank( m, 0x8000, bank_16k, regs [7] & 0x0F );
	for ( page = 0; page < 4; page++ )
		set_chr_bank( m, page * 0x800, bank_2k, regs [page] );
	
	switch ( mode )
	{
	case 0: mirror_vert( m );      break;
	case 1: mirror_horiz( m );     break;
	case 2: mirror_single( m, 0 ); break;
	case 3: mirror_single( m, 1 ); break;
	}
	if ( regs [6] & 0x10 )
	{
		for ( page = 0; page < 8; page++ )
		{
			int const nt = (mode & 2) ? mode & 1 : page >> mode & 1;
			set_nt_chr( m, page, regs [4 + nt] | 0x80 );
		}
	}
}

static void sunsoft4_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [addr >> 12 & 7] = (uint8_t) data;
	sunsoft4_apply_mapping( m );
}

static void mapper068_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 8 );
	m->apply_mapping = sunsoft4_apply_mapping;
	m->write         = sunsoft4_write;
}

/* Irem board with 2K of banked CHR ROM, the rest RAM, and four nametables (77) */

static void mapper077_apply_mapping( nes_mapper_t* m )
{
	int const rom = m->cart->chr_size / 0x800;
	int page;
	set_prg_bank( m, 0x8000, bank_32k, m->u.bank & 0x0F );
	set_chr_bank( m, 0, bank_2k, rom ? (m->u.bank >> 4) % rom : 3 );
	for ( page = 0; page < 3; page++ )
		set_chr_bank( m, 0x800 + page * 0x800, bank_2k, rom + page );
	mirror_full( m );
}

static void mapper077_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	mapper077_apply_mapping( m );
}

static void mapper077_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper077_apply_mapping;
	m->write         = mapper077_write;
}

/* CNROM whose bank bits enable the CHR ROM as copy protection (185). Without a
submapper number the right value isn't known; this rule fits the known games. */

static void mapper185_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.bank;
	int const submapper = m->cart->submapper;
	int enabled = (data & 3) != 0 && data != 0x13;
	if ( nes_cart_mapper_code( m->cart ) == 181 ) /* the same with one game's value */
		enabled = !(data & 1);
	if ( submapper >= 4 && submapper <= 7 )
		enabled = (data & 3) == submapper - 4;
	set_chr_bank( m, 0, bank_8k, enabled ? 0 : m->cart->chr_size / 0x2000 );
	protect_chr_ram( m, 1 ); /* what stands in for it isn't there */
}

static void mapper185_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.bank = (uint8_t) data;
	mapper185_apply_mapping( m );
}

static void mapper185_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper185_apply_mapping;
	m->write         = mapper185_write;
}

/* Taito TC0690 (48): the banks of mapper 33 with the interrupt counter of the
MMC3, loaded with the inverted value */

static void mapper048_apply_mapping( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const b = s->banks;
	int i;
	set_prg_bank( m, 0x8000, bank_8k, b [0] & 0x3F );
	set_prg_bank( m, 0xA000, bank_8k, b [1] & 0x3F );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	set_chr_bank( m, 0x0000, bank_2k, b [2] );
	set_chr_bank( m, 0x0800, bank_2k, b [3] );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + i * 0x400, bank_1k, b [4 + i] );
	MIRROR_HV( m, s->mirror )
}

static void mapper048_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_state_t* const s = &m->u.mmc3.s;
	switch ( addr & 0xE003 )
	{
	case 0x8000: case 0x8001: case 0x8002: case 0x8003:
	case 0xA000: case 0xA001: case 0xA002: case 0xA003:
		s->banks [(addr >> 11 & 4) | (addr & 3)] = (uint8_t) data;
		mapper048_apply_mapping( m );
		break;
	case 0xC000: mmc3_write( m, time, 0xC000, data ^ 0xFF ); break;
	case 0xC001: mmc3_write( m, time, 0xC001, 0 );           break;
	case 0xC002: mmc3_write( m, time, 0xE001, 0 );           break;
	case 0xC003: mmc3_write( m, time, 0xE000, 0 );           break;
	case 0xE000:
		s->mirror = data >> 6 & 1;
		mapper048_apply_mapping( m );
		break;
	}
}

static void mapper048_reset_state( nes_mapper_t* m )
{
	m->u.mmc3.counter_just_clocked = 0;
	m->u.mmc3.next_time = 0;
}

/* The interrupt comes about four cycles later than an MMC3's */
static nes_time_t mapper048_next_irq( nes_mapper_t* m, nes_time_t present )
{
	enum { delay = 4 };
	mmc3_mapper_t const* const s = &m->u.mmc3;
	nes_time_t const time = mmc3_next_irq( m, present );
	if ( time == NO_IRQ )
		return time;
	if ( time )
		return time + delay;
	/* already flagged, perhaps by the latest clock */
	return s->s.irq_ctr ? 0 : DOTS_TIME( m, s->next_time - nes_ppu_scanline_len ) + 1 + delay;
}

static void mapper048_init( nes_mapper_t* m )
{
	mapper004_init( m );
	m->next_irq      = mapper048_next_irq;
	m->reset_state   = mapper048_reset_state;
	m->apply_mapping = mapper048_apply_mapping;
	m->write         = mapper048_write;
}

/* Interrupt counters that count CPU cycles down. 'last_time' is when the
counter was last brought up to date; it is always 0 between frames. */

#define CPU_IRQ_SYNC( m, s ) {\
	if ( time > (s)->last_time )\
		(m)->run_until( m, time ); }

/* Boards with a counter of CPU cycles or scanlines */

#define TIMER_SYNC( m ) CPU_IRQ_SYNC( m, &(m)->u.timer )

/* Until the time of 105 is up: 5 to 10 minutes, by the switches of the board. At the
contest it was 6 minutes and 15 seconds. */
enum { m105_longest = 0x3E000000 };
#define M105_TIME( m ) ((uint32_t) (0x10 | (m)->emu->contest_switches) << 25)

static uint32_t timer_board_period( nes_mapper_t const* );

/* What a counter does at its end: irq_remain is how much it has to go, and is 0
if it stopped. */
static void timer_expired( nes_mapper_t* m )
{
	timer_state_t* const s = &m->u.timer.s;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 105: /* starts over */
		s->irq_pending = 1;
		s->irq_remain  = M105_TIME( m );
		break;
	
	case 168: /* the high bit of a counter that goes on */
		s->irq_pending ^= 1;
		s->irq_remain = 0x400;
		break;
	
	case 40: /* here too */
		s->irq_pending ^= 1;
		s->irq_remain = 0x1000;
		break;
	
	case 42: /* the high two bits */
		s->irq_pending ^= 1;
		s->irq_remain = s->irq_pending ? 0x2000 : 0x6000;
		break;
	
	case 56:
	case 142:
		s->irq_pending = 1;
		s->irq_remain  = 0x10000 - s->irq_latch;
		break;
	
	case 272: /* they go on */
	case 471:
		s->irq_pending = 1;
		s->irq_remain  = timer_board_period( m );
		break;
	
	case 330:
		s->irq_pending = 1;
		s->irq_enabled = 0;
		s->irq_remain  = 0x8000;
		break;
	
	case 357: /* the count stays at its end */
	case 368:
	case 416:
		s->irq_pending = 1;
		s->irq_enabled = 0;
		s->irq_remain  = 1;
		break;
	
	case 548: /* the output is two bits of the count */
		s->irq_pending ^= 1;
		s->irq_remain = s->irq_pending ? 640 : 0x10000 - 640;
		break;
	
	case 359:
	case 540:
		s->irq_pending = s->irq_enabled;
		if ( s->regs [16] & 2 )
			s->irq_remain = (s->irq_latch >> 8) + 1;
		break;
	
	case 106: /* counts even if it can't interrupt */
		s->irq_pending = s->irq_enabled;
		break;
	
	case 117:
		s->irq_pending = 1;
		s->irq_enabled &= 1;
		break;
	
	default:
		s->irq_pending = 1;
		s->irq_enabled = 0;
		break;
	}
}

static int timer_is_counting( nes_mapper_t const* m )
{
	timer_state_t const* const s = &m->u.timer.s;
	int const mapper = nes_cart_mapper_code( m->cart );
	if ( !s->irq_remain )
		return 0;
	if ( (mapper == 359 || mapper == 540) && (s->regs [16] & 2) )
		return 1;
	return mapper == 106 || ((mapper == 117) ? s->irq_enabled == 3 : s->irq_enabled);
}

/* Clocks per scanline, or 0 if it counts CPU cycles */
static int timer_scanline_clocks( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 83:  return (m->u.timer.s.irq_latch & 0x40) ? 8 : 0;
	case 91:  return (m->cart->submapper == 1) ? 0 : 1;
	case 264: return (m->u.timer.s.irq_latch & 0x40) ? 8 : 0;
	case 359:
	case 540: return m->u.timer.s.regs [16] >> 1 & 1;
	case 117:
	case 272:
	case 471: return 1;
	}
	return 0;
}

/* Scanlines of the frame whose clock is before a time */
static int timer_scanlines( nes_mapper_t const* m, nes_time_t time )
{
	int32_t const n = PPU_DOTS( m, time ) - mmc3_first_scanline;
	if ( n <= 0 )
		return 0;
	return NES_MIN( (int) ((n + nes_ppu_scanline_len - 1) / nes_ppu_scanline_len), 241 );
}

static void timer_run_until( nes_mapper_t* m, nes_time_t time )
{
	timer_mapper_t* const t = &m->u.timer;
	int const per_scanline = timer_scanline_clocks( m );
	int32_t clocks = time - t->last_time;
	if ( per_scanline )
		clocks = PPU_ENABLED( m ) ?
				(timer_scanlines( m, time ) - timer_scanlines( m, t->last_time )) * per_scanline : 0;
	t->last_time = time;
	while ( clocks > 0 && timer_is_counting( m ) )
	{
		if ( (uint32_t) clocks < t->s.irq_remain )
		{
			t->s.irq_remain -= clocks;
			break;
		}
		clocks -= (int32_t) t->s.irq_remain;
		t->s.irq_remain = 0;
		timer_expired( m );
	}
}

static nes_time_t timer_next_irq( nes_mapper_t* m, nes_time_t present )
{
	timer_mapper_t const* const t = &m->u.timer;
	int const per_scanline = timer_scanline_clocks( m );
	int32_t line;
	(void) present;
	if ( t->s.irq_pending )
		return 0;
	if ( !timer_is_counting( m ) || !t->s.irq_enabled )
		return NO_IRQ;
	if ( !per_scanline )
		return t->last_time + (nes_time_t) t->s.irq_remain;
	line = timer_scanlines( m, t->last_time ) + (int32_t) (t->s.irq_remain + per_scanline - 1) / per_scanline - 1;
	if ( line > 240 || !PPU_ENABLED( m ) )
		return NO_IRQ;
	return DOTS_TIME( m, mmc3_first_scanline + line * nes_ppu_scanline_len ) + 1;
}

static void timer_end_frame( nes_mapper_t* m, nes_time_t time )
{
	TIMER_SYNC( m )
	m->u.timer.last_time -= time;
}

/* Stops and acknowledges, to go on from a count */
static void timer_stop( nes_mapper_t* m, nes_time_t time, uint32_t remain )
{
	timer_state_t* const s = &m->u.timer.s;
	TIMER_SYNC( m )
	s->irq_enabled = 0;
	s->irq_pending = 0;
	s->irq_remain  = remain;
	IRQ_CHANGED( m );
}

static void timer_start( nes_mapper_t* m, nes_time_t time )
{
	TIMER_SYNC( m )
	m->u.timer.s.irq_enabled = 1;
	IRQ_CHANGED( m );
}

static void timer_acknowledge( nes_mapper_t* m, nes_time_t time )
{
	TIMER_SYNC( m )
	m->u.timer.s.irq_pending = 0;
	IRQ_CHANGED( m );
}

static void timer_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.timer.s, sizeof m->u.timer.s );
	STATE_OUT_LE32( out, timer_state_t, irq_remain );
	STATE_OUT_LE16( out, timer_state_t, irq_latch );
}

static void timer_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE32( m->u.timer.s.irq_remain );
	STATE_IN_LE16( m->u.timer.s.irq_latch );
	{
		uint32_t const limit = (nes_cart_mapper_code( m->cart ) == 105) ? m105_longest : 0x10000;
		if ( m->u.timer.s.irq_remain > limit )
			m->u.timer.s.irq_remain = limit;
	}
	m->u.timer.last_time = 0;
}

static void timer_init( nes_mapper_t* m, void (*reset_state)( nes_mapper_t* ),
		void (*apply_mapping)( nes_mapper_t* ), void (*write)( nes_mapper_t*, nes_time_t, nes_addr_t, int ),
		int (*write_intercepted)( nes_mapper_t*, nes_time_t, nes_addr_t, int ) )
{
	REGISTER_STATE( m, &m->u.timer.s, sizeof m->u.timer.s );
	m->reset_state       = reset_state;
	m->apply_mapping     = apply_mapping;
	m->write             = write;
	m->write_intercepted = write_intercepted;
	m->run_until         = timer_run_until;
	m->next_irq          = timer_next_irq;
	m->end_frame         = timer_end_frame;
	m->save_state        = timer_save_state;
	m->state_loaded      = timer_state_loaded;
}

/* 40: one variant is a multicart */
static void mapper040_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int const outer = regs [1];
	set_prg_bank( m, 0x6000, bank_8k, 6 );
	if ( outer & 8 )
	{
		if ( outer & 0x10 )
			set_prg_bank( m, 0x8000, bank_32k, 2 | outer >> 6 );
		else
			SET_PRG_16K_TWICE( m, 4 | outer >> 5 )
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, 2 );
		set_prg_bank( m, 0xC000, bank_8k, regs [0] & 7 );
		set_prg_bank( m, 0xE000, bank_8k, 7 );
	}
	if ( m->cart->submapper == 1 )
	{
		set_chr_bank( m, 0, bank_8k, outer >> 1 & 3 );
		MIRROR_HV( m, outer & 1 )
	}
}

static void mapper040_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	switch ( addr & 0xE000 )
	{
	case 0x8000: timer_stop( m, time, 0x1000 ); return;
	case 0xA000: timer_start( m, time ); return;
	case 0xC000:
		if ( m->cart->submapper == 1 )
			m->u.timer.s.regs [1] = (uint8_t) addr;
		break;
	case 0xE000: m->u.timer.s.regs [0] = data & 7; break;
	}
	mapper040_apply_mapping( m );
}

static void mapper040_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time    = 0;
	m->u.timer.s.irq_remain = 0x1000;
}

static void mapper040_init( nes_mapper_t* m )
{
	timer_init( m, mapper040_reset_state, mapper040_apply_mapping, mapper040_write, NULL );
}

/* 42 */
static void mapper042_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	set_prg_bank( m, 0x6000, bank_8k, regs [0] );
	set_prg_bank( m, 0x8000, bank_32k, last_bank );
	set_chr_bank( m, 0, bank_8k, regs [1] & 0x0F );
	MIRROR_HV( m, regs [2] & 8 )
}

static void mapper042_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.timer.s.regs;
	switch ( addr & 0xE003 )
	{
	case 0x8000: regs [1] = (uint8_t) data; break;
	case 0xE000: regs [0] = data & 0x0F; break;
	case 0xE001: regs [2] = (uint8_t) data; break;
	case 0xE002:
		if ( data & 2 )
			timer_start( m, time );
		else
			timer_stop( m, time, 0x6000 );
		return;
	default: return;
	}
	mapper042_apply_mapping( m );
}

static void mapper042_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time    = 0;
	m->u.timer.s.irq_remain = 0x6000;
}

static void mapper042_init( nes_mapper_t* m )
{
	timer_init( m, mapper042_reset_state, mapper042_apply_mapping, mapper042_write, NULL );
}

/* 43: has ROM at $5000 too. Images have its small one after the first 64K. */
static void mapper043_apply_mapping( nes_mapper_t* m )
{
	static uint8_t const banks [8] = { 4, 3, 5, 3, 6, 3, 7, 3 };
	uint8_t const* const regs = m->u.timer.s.regs;
	int const swap = regs [1] & 1;
	if ( m->cart->prg_size > 0x10000 )
		nes_cpu_map_code( &m->emu->cpu, 0x5000, 0x1000, m->cart->prg + 0x10000 );
	set_prg_bank( m, 0x6000, bank_8k, swap ? 0 : 2 );
	set_prg_bank( m, 0x8000, bank_8k, 1 );
	set_prg_bank( m, 0xA000, bank_8k, 0 );
	set_prg_bank( m, 0xC000, bank_8k, regs [2] ? banks [regs [0] & 7] : 0 );
	set_prg_bank( m, 0xE000, bank_8k, swap ? 8 : 9 );
}

static void mapper043_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.timer.s.regs;
	switch ( addr & 0xF1FF )
	{
	case 0x4022:
		regs [0] = data & 7;
		regs [2] = 1; /* until then, it's bank 0 */
		break;
	case 0x4120: regs [1] = data & 1; break;
	case 0x4122:
	case 0x8122:
		timer_stop( m, time, 0x1000 );
		if ( data & 1 )
			timer_start( m, time );
		return;
	default: return;
	}
	mapper043_apply_mapping( m );
}

static int mapper043_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr < 0x4020 || addr > 0x5FFF )
		return 0;
	m->write( m, time, addr, data );
	return 1;
}

static void mapper043_reset_state( nes_mapper_t* m )
{
	mapper040_reset_state( m );
	INTERCEPT_WRITES( m, 0x4000, 0x2000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper043_init( nes_mapper_t* m )
{
	timer_init( m, mapper043_reset_state, mapper043_apply_mapping, mapper043_write,
			mapper043_write_intercepted );
	m->read = extra_ram_read;
}

/* 50 */
static void mapper050_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.timer.s.regs [0];
	set_prg_bank( m, 0x6000, bank_8k, 0x0F );
	set_prg_bank( m, 0x8000, bank_16k, 4 );
	set_prg_bank( m, 0xC000, bank_8k, (data & 8) | (data << 2 & 4) | (data >> 1 & 3) );
	set_prg_bank( m, 0xE000, bank_8k, 0x0B );
}

static int mapper050_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr < 0x4020 || addr > 0x5FFF )
		return 0;
	switch ( addr & 0x4120 )
	{
	case 0x4020:
		m->u.timer.s.regs [0] = (uint8_t) data;
		mapper050_apply_mapping( m );
		break;
	
	case 0x4120:
		if ( data & 1 )
			timer_start( m, time );
		else
			timer_stop( m, time, 0x1000 );
		break;
	}
	return 1;
}

static void mapper050_reset_state( nes_mapper_t* m )
{
	mapper040_reset_state( m );
	INTERCEPT_WRITES( m, 0x4000, 0x2000 );
}

static void mapper050_init( nes_mapper_t* m )
{
	timer_init( m, mapper050_reset_state, mapper050_apply_mapping, NULL, mapper050_write_intercepted );
}

/* 56 and 142: the latter is just the chip of the former, whose board has CHR,
mirroring, and a high bit for each PRG bank */
enum { ks202_prg = 0, ks202_index = 4, ks202_mirror = 5, ks202_high = 6, ks202_chr = 10 };

static void ks202_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int const is_56 = (nes_cart_mapper_code( m->cart ) == 56);
	int i;
	for ( i = 0; i < 4; i++ )
	{
		int bank = (i < 3) ? regs [ks202_prg + i] : 0x0F;
		if ( is_56 ? regs [ks202_high + i] : i == 3 )
			bank |= is_56 ? 0x10 : 0xF0;
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, bank );
	}
	if ( !is_56 )
	{
		set_prg_bank( m, 0x6000, bank_8k, regs [ks202_prg + 3] );
		return;
	}
	ENABLE_SRAM( m, 1, 0 );
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, regs [ks202_chr + i] );
	MIRROR_HV( m, !(regs [ks202_mirror] & 1) )
}

static void ks202_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	int const shift = addr >> 10 & 0x0C; /* for $8000 to $B000 */
	int bank;
	switch ( addr & 0xF000 )
	{
	default:
		TIMER_SYNC( m )
		s->irq_latch = (uint16_t) ((s->irq_latch & ~(0x0F << shift)) | (data & 0x0F) << shift);
		return;
	
	case 0xC000:
		timer_stop( m, time, (uint32_t) 0x10000 - s->irq_latch );
		if ( data & 0x0F )
			timer_start( m, time );
		return;
	
	case 0xD000: timer_acknowledge( m, time ); return;
	case 0xE000: s->regs [ks202_index] = data & 7; return;
	case 0xF000: break;
	}
	bank = s->regs [ks202_index] - 1;
	if ( bank >= 0 && bank < 4 )
		s->regs [ks202_prg + bank] = data & 0x0F;
	if ( nes_cart_mapper_code( m->cart ) == 56 ) switch ( addr & 0xFC00 )
	{
	case 0xF000: s->regs [ks202_high + (addr & 3)] = data >> 4 & 1; break;
	case 0xF800: s->regs [ks202_mirror] = (uint8_t) data; break;
	case 0xFC00: s->regs [ks202_chr + (addr & 7)] = (uint8_t) data; break;
	}
	ks202_apply_mapping( m );
}

static void ks202_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time = 0;
	memset( &m->u.timer.s.regs [ks202_high], 1, 4 );
}

static void ks202_init( nes_mapper_t* m )
{
	timer_init( m, ks202_reset_state, ks202_apply_mapping, ks202_write, NULL );
}

/* Boards with numbers above 255 and a counter, or that switch PRG by 8K. Those
with a sound chip of a disk system lack it here. */

enum { tb_prg = 0, tb_chr = 4, tb_nt = 12, tb_mode = 16, tb_resets = 19 };

static void timer_board_apply_mapping( nes_mapper_t* m )
{
	static uint8_t const banks [8] = { 4, 3, 5, 3, 6, 3, 7, 3 }; /* at $C000 for a converted disk */
	uint8_t const* const regs = m->u.timer.s.regs;
	uint8_t const* const chr  = regs + tb_chr;
	uint8_t const* const nt   = regs + tb_nt;
	int const mapper    = nes_cart_mapper_code( m->cart );
	int const jumpers   = regs [tb_resets];
	int i;
	switch ( mapper )
	{
	case 272:
		for ( i = 0; i < 2; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [i] );
		set_prg_bank( m, 0xC000, bank_16k, last_bank );
		for ( i = 0; i < 8; i++ )
			set_chr_bank( m, i * 0x400, bank_1k, chr [i] );
		if ( nt [1] & 2 )
			mirror_single( m, nt [1] & 1 );
		else
			MIRROR_HV( m, nt [0] & 1 )
		break;
	
	case 286:
		for ( i = 0; i < 4; i++ )
		{
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [i] );
			set_chr_bank( m, i * 0x800, bank_2k, chr [i] );
		}
		mirror_vert( m );
		break;
	
	case 303:
		set_prg_bank( m, 0x8000, bank_16k, regs [0] );
		set_prg_bank( m, 0xC000, bank_16k, 2 );
		ENABLE_SRAM( m, 1, 0 );
		MIRROR_HV( m, regs [tb_mode] & 8 )
		break;
	
	case 304:
		set_prg_bank( m, 0x6000, bank_8k, 4 | regs [0] );
		set_prg_bank( m, 0x8000, bank_32k, 0 );
		break;
	
	case 326:
	case 330:
	case 417:
		for ( i = 0; i < 3; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [i] );
		set_prg_bank( m, 0xE000, bank_8k, last_bank );
		for ( i = 0; i < 8; i++ )
			set_chr_bank( m, i * 0x400, bank_1k, chr [i] );
		mirror_manual( m, nt [0] & 1, nt [1] & 1, nt [2] & 1, nt [3] & 1 );
		break;
	
	case 357: {
		int const game = jumpers & 3;
		if ( game )
		{
			set_prg_bank( m, 0x8000, bank_16k, game << 3 | regs [2] );
			set_prg_bank( m, 0xC000, bank_16k, game << 3 | 7 );
		}
		else
		{
			if ( m->cart->prg_size > 0x10000 )
				nes_cpu_map_code( &m->emu->cpu, 0x5000, 0x1000, m->cart->prg + 0x10000 );
			set_prg_bank( m, 0x6000, bank_8k, regs [1] ? 0 : 2 );
			set_prg_bank( m, 0x8000, bank_8k, 1 );
			set_prg_bank( m, 0xA000, bank_8k, 0 );
			set_prg_bank( m, 0xC000, bank_8k, banks [regs [0] & 7] );
			set_prg_bank( m, 0xE000, bank_8k, regs [1] ? 8 : 10 );
		}
		MIRROR_HV( m, game == 3 )
		break;
	}
	
	case 359:
	case 540: {
		uint8_t const* const extra = nt;
		int const mask  = ((extra [1] & 1) ? 0x1F : 0x3F) & ((extra [1] & 2) ? 0x2F : 0x3F);
		int const outer = extra [0] << 1 & 0x70;
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, ((i == 3 ? 0xFF : regs [i]) & mask) | outer );
		set_prg_bank( m, 0x6000, bank_8k, (regs [3] & mask) | outer );
		if ( !m->cart->chr_size )
			;
		else if ( mapper == 540 )
			for ( i = 0; i < 4; i++ )
				set_chr_bank( m, i * 0x800, bank_2k, chr [(i & 1) | (i & 2) * 3] );
		else
			for ( i = 0; i < 8; i++ )
				set_chr_bank( m, i * 0x400, bank_1k,
						(chr [i] & ((extra [1] & 0x40) ? 0xFF : 0x7F)) | extra [3] << 7 );
		if ( extra [2] & 2 )
			mirror_single( m, extra [2] & 1 );
		else
			MIRROR_HV( m, extra [2] & 1 )
		break;
	}
	
	case 368:
		set_prg_bank( m, 0x6000, bank_8k, 2 );
		set_prg_bank( m, 0x8000, bank_8k, 1 );
		set_prg_bank( m, 0xA000, bank_8k, 0 );
		set_prg_bank( m, 0xC000, bank_8k, banks [regs [0] & 7] );
		set_prg_bank( m, 0xE000, bank_8k, 8 );
		break;
	
	case 416: {
		int const mode = regs [0];
		int const prg  = (mode >> 5 & 1) | (mode >> 6 & 2) | (mode >> 1 & 4);
		if ( !(mode & 8) )
		{
			set_prg_bank( m, 0x8000, bank_32k, 0 );
			set_prg_bank( m, 0xC000, bank_8k, regs [1] );
		}
		else if ( mode & 0x80 )
			set_prg_bank( m, 0x8000, bank_32k, prg >> 1 );
		else if ( mode & 0x40 )
			SET_PRG_16K_TWICE( m, prg )
		else
			for ( i = 0; i < 4; i++ )
				set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, prg << 1 );
		set_prg_bank( m, 0x6000, bank_8k, 7 );
		set_chr_bank( m, 0, bank_8k, mode >> 1 & 3 );
		MIRROR_HV( m, mode & 4 )
		break;
	}
	
	case 471:
		set_prg_bank( m, 0x8000, bank_32k, regs [0] );
		set_chr_bank( m, 0, bank_8k, regs [0] );
		break;
	
	case 486:
		for ( i = 0; i < 2; i++ )
		{
			set_chr_bank( m, i * 0x800, bank_2k, chr [i] >> 1 );
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, chr [6 + i] );
		}
		for ( i = 0; i < 4; i++ )
			set_chr_bank( m, 0x1000 + i * 0x400, bank_1k, chr [2 + i] );
		set_prg_bank( m, 0xC000, bank_16k, last_bank );
		break;
	
	case 526:
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [i] );
		for ( i = 0; i < 8; i++ )
			set_chr_bank( m, i * 0x400, bank_1k, chr [i] );
		ENABLE_SRAM( m, 1, 0 );
		mirror_vert( m );
		break;
	
	case 535: /* RAM is within PRG */
		set_prg_bank( m, 0x6000, bank_8k, regs [0] );
		set_prg_bank( m, 0x8000, bank_32k, 3 );
		nes_cpu_map_code( &m->emu->cpu, 0xB800, 0x2000, m->emu->extra_ram );
		break;
	
	case 548:
		set_prg_bank( m, 0x8000, bank_16k, regs [0] );
		set_prg_bank( m, 0xC000, bank_16k, 3 );
		ENABLE_SRAM( m, 1, 0 );
		break;
	}
}

/* What a counter that starts over has to go: of CPU cycles, or for 272 and 471 of
scanlines */
static uint32_t timer_board_period( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 272: return 2;
	case 304: return 5750;
	case 330: return 0x8000;
	case 471: return 1;
	case 417: return (m->cart->submapper == 1) ? 0x1001 : 0x401;
	case 535: return 7561;
	case 548: return 23680;
	}
	return 0x1000; /* 357, 368, 416, 526 */
}

/* The counters of 359 and 540: of 16 bits, or as that of an MMC3 */
static void mapper359_write_irq( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	uint8_t* const mode    = &s->regs [tb_mode];
	int const mmc3         = *mode & 2;
	TIMER_SYNC( m )
	s->irq_pending = 0;
	switch ( addr & 3 )
	{
	case 0:
		if ( *mode & 4 )
			s->irq_enabled = 0;
		if ( !mmc3 )
			s->irq_latch = (uint16_t) s->irq_remain;
		s->irq_latch = (uint16_t) ((s->irq_latch & 0xFF00) | data);
		s->irq_remain = mmc3 ? (s->irq_latch >> 8) + 1 : s->irq_latch;
		break;
	
	case 1: {
		int const reloads = s->irq_remain == (uint32_t) (s->irq_latch >> 8) + 1;
		if ( *mode & 4 )
			s->irq_enabled = 1;
		if ( !mmc3 )
			s->irq_latch = (uint16_t) s->irq_remain;
		s->irq_latch = (uint16_t) ((s->irq_latch & 0x00FF) | data << 8);
		if ( !mmc3 )
			s->irq_remain = s->irq_latch;
		else if ( reloads )
			s->irq_remain = data + 1;
		break;
	}
	
	case 2:
		s->irq_enabled = data & 1;
		*mode = (uint8_t) data;
		if ( mmc3 != (data & 2) )
		{
			if ( !mmc3 )
				s->irq_latch = (uint16_t) s->irq_remain;
			s->irq_remain = mmc3 ? s->irq_latch : (s->irq_latch >> 8) + 1;
		}
		break;
	
	case 3: s->irq_enabled = data & 1; break;
	}
	IRQ_CHANGED( m );
}

/* Start, or stop and set back */
static void timer_board_switch( nes_mapper_t* m, nes_time_t time, int on )
{
	if ( on )
		timer_start( m, time );
	else
		timer_stop( m, time, timer_board_period( m ) );
}

static void timer_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	uint8_t* const regs    = s->regs;
	uint8_t* const chr     = regs + tb_chr;
	uint8_t* const nt      = regs + tb_nt;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 272:
		switch ( addr & 0xF000 )
		{
		case 0x8000: regs [0] = (uint8_t) data; break;
		case 0x9000: nt [0] = (uint8_t) data; break;
		case 0xA000: regs [1] = (uint8_t) data; break;
		case 0xF000: break;
		default: {
			uint8_t* const bank = &chr [((addr >> 12) - 0x0B) * 2 | (addr >> 1 & 1)];
			*bank = (uint8_t) ((addr & 1) ? (*bank & 0x0F) | data << 4 : (*bank & 0xF0) | (data & 0x0F));
			break;
		}
		}
		switch ( addr & 0xC00C )
		{
		case 0x8004: nt [1] = data & 3; break;
		case 0x800C:
			TIMER_SYNC( m )
			s->irq_pending = 1;
			IRQ_CHANGED( m );
			break;
		case 0xC004: timer_acknowledge( m, time ); break;
		case 0xC008: timer_board_switch( m, time, 1 ); break;
		case 0xC00C: timer_board_switch( m, time, 0 ); break;
		}
		break;
	
	case 286: {
		int const i = addr >> 10 & 3;
		if ( (addr & 0xF000) == 0x8000 )
			chr [i] = addr & 0x1F;
		if ( (addr & 0xF000) == 0xA000 && (addr & 0x10 << (regs [tb_resets] & 3)) )
			regs [i] = addr & 0x0F;
		break;
	}
	
	case 326:
		if ( !(addr & 0x10) )
		{
			if ( addr >= 0xE000 )
				return;
			regs [addr >> 13 & 3] = (uint8_t) data;
		}
		else if ( (addr & 0x0F) < 0x0C )
			chr [addr & 0x0F] = (uint8_t) data; /* nametables are after CHR */
		break;
	
	case 330:
		if ( !(addr & 0x400) )
		{
			int const i = addr >> 11 & 0x0F;
			if ( i < 0x0C )
				chr [i] = (uint8_t) data;
			else if ( i < 0x0F )
				regs [i - 0x0C] = (uint8_t) data;
			break;
		}
		if ( addr < 0xC000 )
		{
			int count;
			TIMER_SYNC( m )
			count = 0x8000 - (int) s->irq_remain;
			if ( addr & 0x2000 )
			{
				count = (count & 0xFF) | (data << 8 & 0x7F00);
				s->irq_enabled = data >> 7;
				s->irq_pending = 0;
			}
			else
			{
				count = (count & 0x7F00) | data;
			}
			s->irq_remain = 0x8000 - count;
			IRQ_CHANGED( m );
		}
		return;
	
	case 357: regs [2] = data & 7; break;
	
	case 359:
	case 540:
		switch ( addr >> 12 )
		{
		case 0x8: regs [addr & 3] = (uint8_t) data; break;
		case 0x9: nt [addr & 3] = (uint8_t) data; break;
		case 0xA:
		case 0xB: chr [(addr >> 10 & 4) | (addr & 3)] = (uint8_t) data; break;
		case 0xC:
			if ( !(addr & 0x0FFC) )
				mapper359_write_irq( m, time, addr, data );
			return;
		default: return;
		}
		break;
	
	case 416:
		if ( addr != 0x8000 )
			return;
		regs [0] = (uint8_t) data;
		break;
	
	case 417:
		switch ( addr >> 4 & 7 )
		{
		case 0: regs [addr & 3] = (uint8_t) data; break;
		case 1:
			chr [addr & 3] = (uint8_t) data;
			if ( m->cart->submapper == 1 )
				nt [addr & 3] = (uint8_t) (data >> 7);
			break;
		case 2: chr [4 | (addr & 3)] = (uint8_t) data; break;
		case 3:
			TIMER_SYNC( m )
			s->irq_enabled = 1;
			s->irq_remain  = timer_board_period( m );
			IRQ_CHANGED( m );
			return;
		case 4: timer_board_switch( m, time, 0 ); return;
		case 5:
			if ( m->cart->submapper == 0 )
				nt [addr & 3] = (uint8_t) data;
			break;
		default: return;
		}
		break;
	
	case 471:
		timer_acknowledge( m, time );
		regs [0] = (uint8_t) addr;
		break;
	
	case 486:
		if ( addr >= 0xA000 )
			return;
		chr [addr & 7] = (uint8_t) data;
		break;
	
	case 526:
		if ( addr > 0x800F )
			return;
		if ( addr < 0x8008 )
			chr [addr & 7] = (uint8_t) data;
		else if ( addr < 0x800C )
			regs [addr & 3] = (uint8_t) data;
		else
		{
			if ( addr & 1 )
			{
				timer_board_switch( m, time, 0 );
				timer_board_switch( m, time, 1 );
			}
			return;
		}
		break;
	
	case 535:
		if ( addr >= 0xF000 )
		{
			regs [0] = (uint8_t) data;
			break;
		}
		if ( addr >= 0xE000 )
		{
			TIMER_SYNC( m )
			s->irq_enabled = data >> 1 & 1;
			s->irq_remain  = timer_board_period( m );
			if ( !(data & 2) )
				s->irq_pending = 0;
			IRQ_CHANGED( m );
		}
		else if ( addr >= 0xB800 && addr < 0xD800 )
		{
			m->emu->extra_ram [addr - 0xB800] = (uint8_t) data;
		}
		return;
	
	default: return;
	}
	timer_board_apply_mapping( m );
}

static int timer_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	uint8_t* const regs    = s->regs;
	if ( addr < 0x4020 || addr > 0x5FFF )
		return 0;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 303:
		if ( (addr & 0xFF00) == 0x4A00 )
		{
			regs [1] = (uint8_t) ((addr >> 2 & 3) | (addr >> 4 & 4));
			return 1;
		}
		if ( (addr & 0xFF00) == 0x5100 )
			regs [0] = regs [1];
		else if ( addr == 0x4025 )
			regs [tb_mode] = (uint8_t) data;
		else
		{
			if ( addr > 0x4021 )
				return 1;
			TIMER_SYNC( m )
			s->irq_pending = 0;
			if ( s->irq_enabled )
				s->irq_latch = (uint16_t) s->irq_remain;
			if ( addr & 1 )
			{
				s->irq_latch   = (uint16_t) ((s->irq_latch & 0x00FF) | data << 8);
				s->irq_enabled = 1;
			}
			else
			{
				s->irq_latch = (uint16_t) ((s->irq_latch & 0xFF00) | data);
			}
			s->irq_remain = NES_MAX( s->irq_latch, 1 );
			IRQ_CHANGED( m );
			return 1;
		}
		break;
	
	case 304:
		if ( addr == 0x4068 )
		{
			timer_board_switch( m, time, 0 );
			if ( data & 1 )
				timer_board_switch( m, time, 1 );
			return 1;
		}
		if ( addr != 0x4027 )
			return 0;
		regs [0] = data & 1;
		break;
	
	case 357:
	case 368:
		if ( addr == 0x4122 )
		{
			regs [tb_mode] = data & 0x53;
			timer_board_switch( m, time, data & 1 );
			return 1;
		}
		if ( addr != 0x4022 && addr != 0x4120 )
			return 0;
		if ( addr == 0x4022 || nes_cart_mapper_code( m->cart ) == 368 )
			regs [0] = data & 7;
		else
			regs [1] = data & 1;
		break;
	
	case 416:
		if ( (addr & 0xD160) == 0x4120 )
		{
			timer_acknowledge( m, time );
			timer_board_switch( m, time, data & 1 );
			return 1;
		}
		if ( (addr & 0xD160) != 0x4020 )
			return 0;
		regs [1] = (uint8_t) ((data << 2 & 4) | (data >> 1 & 3));
		break;
	
	case 548:
		if ( (addr & 0xF800) == 0x4800 )
		{
			regs [1] = (uint8_t) ((addr >> 2 & 3) | (addr >> 3 & 4));
			timer_board_switch( m, time, !(addr & 4) );
			return 1;
		}
		if ( (addr & 0xF800) != 0x5000 )
			return 0;
		regs [0] = regs [1] ^ 5;
		break;
	
	default: return 0;
	}
	timer_board_apply_mapping( m );
	return 1;
}

static int timer_board_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 303:
		if ( addr == 0x4030 )
		{
			int pending;
			TIMER_SYNC( m )
			pending = m->u.timer.s.irq_pending;
			timer_acknowledge( m, time );
			return pending;
		}
		break;
	
	case 304:
		if ( addr >= 0x4042 && addr <= 0x4055 )
			return 0xFF;
		break;
	
	case 357: return extra_ram_read( m, time, addr );
	
	case 368:
		if ( addr == 0x4122 )
			return m->u.timer.s.regs [tb_mode] | 0xBA;
		break;
	}
	return -1;
}

static void timer_board_reset_state( nes_mapper_t* m )
{
	timer_state_t* const s = &m->u.timer.s;
	uint8_t* const regs    = s->regs;
	int const mapper       = nes_cart_mapper_code( m->cart );
	int i;
	m->u.timer.last_time = 0;
	m->u.timer.resets    = m->full_reset ? 0 : (uint8_t) (m->u.timer.resets + 1);
	regs [tb_resets]     = m->u.timer.resets;
	s->irq_remain        = timer_board_period( m );
	
	switch ( mapper )
	{
	case 286: memset( regs, 0xFF, 4 ); break;
	
	case 330:
		for ( i = 0; i < 8; i++ )
			regs [tb_chr + i] = (uint8_t) i;
		memset( regs + tb_nt, 1, 4 );
		break;
	
	case 303: regs [tb_mode] = 8; break;
	case 359:
	case 540: s->irq_remain = 0; break;
	case 471: s->irq_enabled = 1; break;
	case 486: regs [tb_chr + 7] = 1; break;
	
	case 526:
		for ( i = 0; i < 4; i++ )
			regs [i] = (uint8_t) (0xFC + i);
		s->irq_enabled = 1;
		break;
	
	case 535: m->emu->extra_ram_size = 0x2000; break;
	
	case 416: m->emu->cpu.low_mem [0x163] = 0; break; /* its menu looks at it */
	
	case 548:
		regs [0] = 2;
		regs [1] = 7;
		break;
	}
	
	switch ( mapper )
	{
	case 303:
	case 304:
	case 357:
	case 368:
		INTERCEPT_READS( m, 0x4000, 0x2000 );
		/* fall through */
	case 416:
	case 548: INTERCEPT_WRITES( m, 0x4000, 0x2000 ); break;
	}
}

static void timer_board_state_loaded( nes_mapper_t* m )
{
	timer_state_loaded( m );
	m->u.timer.resets = m->u.timer.s.regs [tb_resets];
}

static void timer_board_init( nes_mapper_t* m )
{
	timer_init( m, timer_board_reset_state, timer_board_apply_mapping, timer_board_write,
			timer_board_write_intercepted );
	m->read         = timer_board_read;
	m->state_loaded = timer_board_state_loaded;
}

/* 83 and 264: irq_latch has where its clocks come from, as last written */
enum { m083_prg = 0, m083_mode = 1, m083_banks = 4, m083_chr = 8, m083_scratch = 16 };

static void mapper083_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int const is_264 = (nes_cart_mapper_code( m->cart ) == 264);
	int const type = is_264 ? 1 : m->cart->submapper;
	int const mode = regs [m083_mode];
	int const mask = (type == 3 || is_264) ? 0x0F : 0x1F;
	int const base = regs [m083_prg];
	int const high = base << 1 & ~mask;
	int i;
	if ( mode & 0x10 )
	{
		for ( i = 0; i < 3; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, high | (regs [m083_banks + i] & mask) );
		set_prg_bank( m, 0xE000, bank_8k, high | mask );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, base );
		set_prg_bank( m, 0xC000, bank_16k, (mode & 8) ? base : base | mask >> 1 );
	}
	
	if ( type == 2 )
	{
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, m->emu->extra_ram + (base >> 6) * 0x2000 );
	}
	else if ( mode & 0x20 )
	{
		set_prg_bank( m, 0x6000, bank_8k, high | (regs [m083_banks + 3] & mask) );
	}
	else
	{
		m->emu->lrom_readable = 0;
		ENABLE_SRAM( m, 0, 0 );
	}
	
	if ( type == 1 )
	{
		for ( i = 0; i < 4; i++ )
			set_chr_bank( m, i * 0x800, bank_2k, regs [m083_chr + ((i < 2) ? i : i + 4)] );
	}
	else
	{
		int const chr_high = (type == 2) ? base << 4 & 0x300 : (type == 3) ? base << 2 & 0x300 : 0;
		for ( i = 0; i < 8; i++ )
			set_chr_bank( m, i * 0x400, bank_1k, chr_high | regs [m083_chr + i] );
	}
	if ( mode & 2 )
		mirror_single( m, mode & 1 );
	else
		MIRROR_HV( m, mode & 1 )
}

/* The counter, that counts to 0 either way */
static int mapper083_count( nes_mapper_t const* m )
{
	timer_state_t const* const s = &m->u.timer.s;
	return (int) (((s->regs [m083_mode] & 0x40) ? s->irq_remain : 0x10000 - s->irq_remain) & 0xFFFF);
}

static void mapper083_set_count( nes_mapper_t* m, int count )
{
	timer_state_t* const s = &m->u.timer.s;
	s->irq_remain = (!count || (s->regs [m083_mode] & 0x40)) ? count : 0x10000 - count;
}

static void mapper083_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	int count;
	if ( nes_cart_mapper_code( m->cart ) == 264 ) /* it is on other lines */
		addr = (addr >> 2 & ~0x3Fu) | (addr & 0x3F);
	switch ( addr >> 8 & 3 )
	{
	case 0: s->regs [m083_prg] = (uint8_t) data; break;
	
	case 1:
		TIMER_SYNC( m )
		count = mapper083_count( m );
		s->regs [m083_mode] = (uint8_t) data;
		mapper083_set_count( m, count );
		IRQ_CHANGED( m );
		break;
	
	case 2:
		TIMER_SYNC( m )
		count = mapper083_count( m );
		if ( addr & 1 )
		{
			mapper083_set_count( m, (count & 0x00FF) | data << 8 );
			s->irq_enabled = s->regs [m083_mode] >> 7;
		}
		else
		{
			mapper083_set_count( m, (count & 0xFF00) | data );
			s->irq_pending = 0;
		}
		IRQ_CHANGED( m );
		return;
	
	case 3:
		switch ( addr & 0x18 )
		{
		case 0x10: s->regs [m083_chr + (addr & 7)] = (uint8_t) data; break;
		case 0x18:
			TIMER_SYNC( m )
			s->irq_latch = (uint16_t) data;
			IRQ_CHANGED( m );
			return;
		default: s->regs [m083_banks + (addr & 3)] = (uint8_t) data; break;
		}
		break;
	}
	mapper083_apply_mapping( m );
}

static int mapper083_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x5000 || addr > 0x7FFF )
		return 0;
	if ( addr < 0x6000 )
		m->u.timer.s.regs [m083_scratch + (addr & 3)] = (uint8_t) data;
	else if ( m->cart->submapper == 2 && nes_cart_mapper_code( m->cart ) == 83 )
		m->emu->extra_ram [(m->u.timer.s.regs [m083_prg] >> 6) * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
	return 1;
}

/* a pad, which is open, and four bytes of RAM */
static int mapper083_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return -1;
	return (addr & (nes_cart_mapper_code( m->cart ) == 264 ? 0x400 : 0x100)) ? m->u.timer.s.regs [m083_scratch + (addr & 3)] : 0;
}

static void mapper083_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time = 0;
	if ( m->cart->submapper == 2 && nes_cart_mapper_code( m->cart ) == 83 )
		m->emu->extra_ram_size = nes_core_large_ram_size;
	INTERCEPT_WRITES( m, 0x5000, 0x3000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper083_init( nes_mapper_t* m )
{
	timer_init( m, mapper083_reset_state, mapper083_apply_mapping, mapper083_write,
			mapper083_write_intercepted );
	m->read = mapper083_read;
}

/* 91: its counter is fixed to eight scanlines on one variant. The other has a
register, and counts down by five in every four CPU cycles. */
enum { m091_chr = 0, m091_prg = 4, m091_mirror = 6, m091_outer = 7 };

static void mapper091_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int const is_1  = (m->cart->submapper == 1);
	int const outer = regs [m091_outer] << 3 & 0x30;
	int i;
	set_prg_bank( m, 0x8000, bank_8k, regs [m091_prg + 0] | outer );
	set_prg_bank( m, 0xA000, bank_8k, regs [m091_prg + 1] | outer );
	set_prg_bank( m, 0xC000, bank_16k, is_1 ? last_bank : 7 | outer >> 1 );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, i * 0x800, bank_2k, regs [m091_chr + i] | (regs [m091_outer] & 1) << 8 );
	if ( is_1 )
		MIRROR_HV( m, regs [m091_mirror] == 4 )
}

static void mapper091_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	if ( addr > 0x9FFF || m->cart->submapper == 1 )
		return;
	m->u.timer.s.regs [m091_outer] = addr & 7;
	mapper091_apply_mapping( m );
}

static int mapper091_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	int const is_1 = (m->cart->submapper == 1);
	int reg = addr & 7;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	if ( addr < 0x7000 )
	{
		if ( reg < 4 )
			s->regs [m091_chr + reg] = (uint8_t) data;
		else if ( reg < 6 )
			s->regs [m091_mirror] = (uint8_t) reg;
		else if ( reg == 6 )
			s->irq_latch = (uint16_t) ((s->irq_latch & 0xFF00) | data);
		else
			s->irq_latch = (uint16_t) ((s->irq_latch & 0x00FF) | data << 8);
	}
	else
	{
		if ( !is_1 )
			reg = (reg & 3) | (reg << 1 & 4);
		if ( reg < 2 )
			s->regs [m091_prg + reg] = (uint8_t) data;
		if ( reg >= 6 )
		{
			timer_stop( m, time, is_1 ? ((uint32_t) s->irq_latch * 4 + 4) / 5 : 8 );
			if ( reg == 7 )
				timer_start( m, time );
			return 1;
		}
	}
	mapper091_apply_mapping( m );
	return 1;
}

static void timer_6000_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time = 0;
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper091_init( nes_mapper_t* m )
{
	timer_init( m, timer_6000_reset_state, mapper091_apply_mapping, mapper091_write,
			mapper091_write_intercepted );
}

/* 106: chr, then prg */
static void mapper106_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int i;
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, (i < 4) ? (regs [i] & ~1) | (i & 1) : regs [i] );
	for ( i = 0; i < 4; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k,
				(i == 0 || i == 3) ? (regs [8 + i] & 0x0F) | 0x10 : regs [8 + i] & 0x1F );
	ENABLE_SRAM( m, 1, 0 );
	MIRROR_HV( m, regs [12] & 1 )
}

static void mapper106_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	int const reg = addr & 0x0F;
	if ( reg < 13 )
	{
		s->regs [reg] = (uint8_t) data;
		mapper106_apply_mapping( m );
		return;
	}
	if ( reg == 13 )
	{
		timer_stop( m, time, 0xFFFF );
		return;
	}
	/* counts up, to $FFFF */
	TIMER_SYNC( m )
	if ( reg == 14 )
	{
		s->irq_remain = (s->irq_remain & 0xFF00) | (~data & 0xFF);
	}
	else
	{
		s->irq_remain  = (s->irq_remain & 0x00FF) | (uint32_t) (~data & 0xFF) << 8;
		s->irq_enabled = 1;
	}
	s->irq_pending = s->irq_enabled && !s->irq_remain;
	IRQ_CHANGED( m );
}

static void mapper106_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time    = 0;
	m->u.timer.s.irq_remain = 0xFFFF;
	memset( &m->u.timer.s.regs [8], 0xFF, 4 );
}

static void mapper106_init( nes_mapper_t* m )
{
	timer_init( m, mapper106_reset_state, mapper106_apply_mapping, mapper106_write, NULL );
}

/* 112: has no counter. regs are the banks, then their index, bit 8 of the last
four, and mirroring. */
static void mapper112_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int i;
	set_prg_bank( m, 0x8000, bank_8k, regs [0] );
	set_prg_bank( m, 0xA000, bank_8k, regs [1] );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	set_chr_bank( m, 0x0000, bank_2k, regs [2] >> 1 );
	set_chr_bank( m, 0x0800, bank_2k, regs [3] >> 1 );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, 0x1000 + i * 0x400, bank_1k, regs [4 + i] | (regs [9] << (4 - i) & 0x100) );
	ENABLE_SRAM( m, 1, 0 );
	MIRROR_HV( m, regs [10] & 1 )
}

static void mapper112_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	switch ( addr & 0xE001 )
	{
	case 0x8000: regs [8] = data & 7; return;
	case 0xA000: regs [regs [8] & 7] = (uint8_t) data; break;
	case 0xC000: regs [9] = (uint8_t) data; break;
	case 0xE000: regs [10] = (uint8_t) data; break;
	default: return;
	}
	mapper112_apply_mapping( m );
}

static void mapper112_init( nes_mapper_t* m )
{
	regs_board_init( m, 11, mapper112_apply_mapping, mapper112_write );
}

/* 117: chr, then prg */
static void mapper117_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int i;
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, regs [i] );
	for ( i = 0; i < 4; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, regs [8 + i] );
	MIRROR_HV( m, regs [12] & 1 )
}

static void mapper117_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	if ( addr < 0x8004 )
		s->regs [8 + (addr & 3)] = (uint8_t) data;
	else if ( addr >= 0xA000 && addr < 0xA008 )
		s->regs [addr & 7] = (uint8_t) data;
	else switch ( addr )
	{
	case 0xC001: s->irq_latch = (uint16_t) data; return;
	case 0xC002: timer_acknowledge( m, time ); return;
	case 0xC003:
		TIMER_SYNC( m )
		s->irq_remain = s->irq_latch;
		s->irq_enabled |= 2;
		IRQ_CHANGED( m );
		return;
	
	case 0xD000: s->regs [12] = (uint8_t) data; break;
	case 0xE000:
		TIMER_SYNC( m )
		s->irq_enabled = (uint8_t) ((s->irq_enabled & 2) | (data & 1));
		s->irq_pending = 0;
		IRQ_CHANGED( m );
		return;
	default: return;
	}
	mapper117_apply_mapping( m );
}

static void mapper117_reset_state( nes_mapper_t* m )
{
	int i;
	m->u.timer.last_time = 0;
	for ( i = 0; i < 4; i++ )
		m->u.timer.s.regs [8 + i] = (uint8_t) (0xFC + i);
}

static void mapper117_init( nes_mapper_t* m )
{
	timer_init( m, mapper117_reset_state, mapper117_apply_mapping, mapper117_write, NULL );
}

/* 222: a VRC2 with CHR banks written at once, and a counter of two nibbles that
bit 6 of a prescaler clocks. irq_remain is in those clocks, and irq_latch is
the prescaler. */
enum { m222_period = 128, m222_phase = 64 };

static void mapper222_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int i;
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, regs [i] );
	set_prg_bank( m, 0x8000, bank_8k, regs [8] & 0x1F );
	set_prg_bank( m, 0xA000, bank_8k, regs [9] & 0x1F );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	MIRROR_HV( m, regs [10] & 1 )
}

static void mapper222_run_until( nes_mapper_t* m, nes_time_t time )
{
	timer_mapper_t* const t = &m->u.timer;
	int32_t const phase = t->s.irq_latch % m222_period + time - t->last_time;
	t->last_time = time;
	if ( t->s.irq_pending )
		return; /* the prescaler is held at 0 */
	if ( t->s.irq_enabled )
	{
		/* irq_latch starts right after a clock, so a period is up at each */
		uint32_t const clocks = (uint32_t) (phase / m222_period);
		if ( clocks >= t->s.irq_remain )
		{
			t->s.irq_pending = 1;
			t->s.irq_remain  = 0x100;
			t->s.irq_latch   = m222_phase;
			return;
		}
		t->s.irq_remain -= clocks;
	}
	t->s.irq_latch = (uint16_t) (phase % m222_period);
}

static nes_time_t mapper222_next_irq( nes_mapper_t* m, nes_time_t present )
{
	timer_mapper_t const* const t = &m->u.timer;
	(void) present;
	if ( t->s.irq_pending )
		return 0;
	if ( !t->s.irq_enabled )
		return NO_IRQ;
	return t->last_time + (nes_time_t) t->s.irq_remain * m222_period - t->s.irq_latch % m222_period;
}

static void mapper222_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	timer_state_t* const s = &m->u.timer.s;
	switch ( addr & 0xF000 )
	{
	case 0x8000: s->regs [8] = (uint8_t) data; break;
	case 0x9000: s->regs [10] = (uint8_t) data; break;
	case 0xA000: s->regs [9] = (uint8_t) data; break;
	
	case 0xF000:
		TIMER_SYNC( m )
		switch ( addr & 3 )
		{
		case 0: s->irq_enabled = 0; break;
		case 1:
			s->irq_pending = 0;
			if ( !s->irq_enabled )
				/* each nibble has its end at 15, and takes 16 to get there from it */
				s->irq_remain = (((0x0E - data) & 0x0F) + 1) + ((0x0E - (data >> 4)) & 0x0F) * 0x10;
			break;
		case 2: s->irq_enabled = 1; break;
		}
		IRQ_CHANGED( m );
		return;
	
	default:
		if ( addr & 1 )
			return;
		s->regs [((addr & 0xF000) - 0xB000) >> 11 | (addr >> 1 & 1)] = (uint8_t) data;
		break;
	}
	mapper222_apply_mapping( m );
}

static void mapper222_reset_state( nes_mapper_t* m )
{
	int i;
	m->u.timer.last_time    = 0;
	m->u.timer.s.irq_remain = 0xEF; /* both nibbles at 0 */
	m->u.timer.s.irq_latch  = m222_phase;
	for ( i = 0; i < 8; i++ )
		m->u.timer.s.regs [i] = (uint8_t) i;
}

static void mapper222_init( nes_mapper_t* m )
{
	timer_init( m, mapper222_reset_state, mapper222_apply_mapping, mapper222_write, NULL );
	m->run_until = mapper222_run_until;
	m->next_irq  = mapper222_next_irq;
}

/* Have the CPU that is compiled apart, with 'fetch' called before each instruction */
static void use_other_cpu( nes_mapper_t* m, void (*fetch)( nes_mapper_t*, nes_addr_t ) )
{
	nes_core_t* const core = m->emu;
	int i;
	for ( i = 0; i < 0x100; i++ )
		core->vt.opcodes [i] = (uint8_t) i;
	core->vt.present   = 1;
	core->vt.write_ppu = NULL;
	core->vt.fetch     = fetch;
	core->vt.bus       = 0;
	core->vt.writes    = 0;
}


/* J.Y. Company's ASIC (35, 90, 209, 211 and multicarts above 255). Its counter can
be clocked by all writes of the CPU, zero page and stack included. While it is, the
CPU that counts them runs. */

enum { jy_reads_per_scanline = 170 };

/* How often the PPU clocked the counter in the frame by a time */
static int32_t jy_ppu_clocks( nes_mapper_t const* m, int control, nes_time_t time )
{
	int32_t n;
	if ( (control & 3) == 1 )
		return timer_scanlines( m, time ) * 8;
	n = PPU_DOTS( m, time ) - 20 * nes_ppu_scanline_len;
	if ( n <= 0 )
		return 0;
	if ( n >= 241 * nes_ppu_scanline_len )
		return 241 * jy_reads_per_scanline;
	return n / nes_ppu_scanline_len * jy_reads_per_scanline + n % nes_ppu_scanline_len / 2;
}

static void jy_run_until( nes_mapper_t* m, nes_time_t time )
{
	jy_state_t* const s = &m->u.jy.s;
	int const mask    = (s->irq_control & 4) ? 0x07 : 0xFF;
	int const fixed   = s->irq_control & 8; /* the counter is only compared */
	int const source  = s->irq_control & 3;
	int const before  = s->irq_prescaler & mask;
	int32_t clocks    = time - m->u.jy.last_time;
	int32_t steps;
	
	if ( source == 1 || source == 2 )
		clocks = PPU_ENABLED( m ) ?
				jy_ppu_clocks( m, source, time ) - jy_ppu_clocks( m, source, m->u.jy.last_time ) : 0;
	else if ( source == 3 )
		clocks = m->emu->vt.writes;
	m->u.jy.last_time  = time;
	m->emu->vt.writes = 0;
	if ( !s->irq_enabled || clocks <= 0 )
		return;
	
	switch ( s->irq_control & 0xC0 )
	{
	case 0x40:
		steps = (before + clocks) / (mask + 1);
		s->irq_prescaler = (uint8_t) ((s->irq_prescaler & ~mask) | ((before + clocks) & mask));
		if ( fixed ? steps && !s->irq_counter : s->irq_counter + steps >= 0x100 )
			s->irq_pending = 1;
		if ( !fixed )
			s->irq_counter = (uint8_t) (s->irq_counter + steps);
		break;
	
	case 0x80:
		steps = (clocks > before) ? (clocks - before - 1) / (mask + 1) + 1 : 0;
		s->irq_prescaler = (uint8_t) ((s->irq_prescaler & ~mask) | ((before - clocks) & mask));
		if ( fixed ? steps && s->irq_counter == 0xFF : steps > s->irq_counter )
			s->irq_pending = 1;
		if ( !fixed )
			s->irq_counter = (uint8_t) (s->irq_counter - steps);
		break;
	}
}

static void jy_fetch( nes_mapper_t* m, nes_addr_t addr )
{
	jy_state_t const* s;
	(void) addr;
	if ( nes_cart_mapper_code( m->cart ) == 394 )
		m = &m->emu->chips [1]; /* this is called with the board that has it */
	s = &m->u.jy.s;
	if ( (s->irq_control & 3) != 3 )
		return;
	jy_run_until( m, nes_core_clock( m->emu ) );
	if ( s->irq_pending )
		IRQ_CHANGED( m );
}

static void jy_pick_cpu( nes_mapper_t* m )
{
	nes_core_use_other_cpu( m->emu, (m->u.jy.s.irq_control & 3) == 3 );
}

static nes_time_t jy_next_irq( nes_mapper_t* m, nes_time_t present )
{
	jy_state_t const* const s = &m->u.jy.s;
	int const mask   = (s->irq_control & 4) ? 0x07 : 0xFF;
	int const before = s->irq_prescaler & mask;
	int const source = s->irq_control & 3;
	int32_t clocks;
	(void) present;
	
	if ( s->irq_pending )
		return 0;
	if ( !s->irq_enabled )
		return NO_IRQ;
	
	switch ( s->irq_control & 0xC8 )
	{
	case 0x40: clocks = (0x100 - s->irq_counter) * (mask + 1) - before; break;
	case 0x80: clocks = s->irq_counter * (mask + 1) + before + 1; break;
	case 0x48:
		if ( s->irq_counter )
			return NO_IRQ;
		clocks = mask + 1 - before;
		break;
	case 0x88:
		if ( s->irq_counter != 0xFF )
			return NO_IRQ;
		clocks = before + 1;
		break;
	default: return NO_IRQ;
	}
	
	if ( source == 0 )
		return m->u.jy.last_time + (nes_time_t) clocks;
	if ( source == 3 || !PPU_ENABLED( m ) )
		return NO_IRQ;
	
	clocks += jy_ppu_clocks( m, source, m->u.jy.last_time );
	if ( source == 1 )
	{
		int const line = (clocks + 7) / 8 - 1;
		if ( line > 240 )
			return NO_IRQ;
		return DOTS_TIME( m, mmc3_first_scanline + line * nes_ppu_scanline_len ) + 1;
	}
	if ( clocks > 241 * jy_reads_per_scanline )
		return NO_IRQ;
	clocks--;
	return DOTS_TIME( m, (20 + clocks / jy_reads_per_scanline) * nes_ppu_scanline_len +
			(clocks % jy_reads_per_scanline + 1) * 2 - 1 ) + 1;
}

static void jy_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.jy )
	m->u.jy.last_time -= time;
}

/* 90 and 388 have a jumper that keeps nametables simple */
#define JY_NT_ENABLED( m ) (nes_cart_mapper_code( (m)->cart ) != 90 && nes_cart_mapper_code( (m)->cart ) != 388)

static int jy_reversed( int bank )
{
	int out = 0;
	int i;
	for ( i = 0; i < 7; i++ )
		out |= (bank >> i & 1) << (6 - i);
	return out;
}

/* Outer banks, of PRG in 8K and CHR in 1K: how much the ASIC selects, and what
the last of its modes adds */
typedef struct jy_outer
{
	int prg_and;
	int prg_or;
	int chr_and;
	int chr_or;
} jy_outer_t;

static jy_outer_t jy_outer( nes_mapper_t const* m )
{
	int const mode = m->u.jy.s.mode [3];
	jy_outer_t o;
	o.prg_and = 0x1F;
	o.prg_or  = mode << 4 & 0x60;
	o.chr_and = (mode & 0x20) ? 0x1FF : 0xFF;
	o.chr_or  = (mode << 7 & 0x600) | ((mode & 0x20) ? 0 : mode << 8 & 0x100);
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 281:
		o.prg_or  = mode << 5;
		o.chr_and = 0xFF;
		o.chr_or  = mode << 8;
		break;
	case 282:
		o.prg_or  = mode << 4 & 0xFE0;
		o.chr_or  = (mode << 6 & 0x600) | (o.chr_or & 0x100);
		break;
	case 394: {
		uint8_t const* const regs = m->emu->mapper.u.two.regs;
		o.prg_or  = (regs [3] << 1 & 0x10) | (regs [1] << 5 & 0x60);
		o.chr_and = 0xFF;
		o.chr_or  = (regs [3] << 1 & 0x80) | (regs [1] << 6 & 0x100) | (regs [1] << 8 & 0x200);
		break;
	}
	
	case 295:
		o.prg_and = 0x0F;
		o.prg_or  = mode << 4;
		o.chr_and = 0x7F;
		o.chr_or  = mode << 7;
		break;
	case 358: o.prg_or = mode << 4 & 0xFE0; break;
	case 386: o.prg_or = (mode << 4 & 0x20) | (mode << 3 & 0x40); break;
	case 387:
		o.prg_and = 0x0F;
		o.prg_or  = (mode << 3 & 0x10) | (mode << 2 & 0x20);
		break;
	case 388:
		o.prg_or = mode << 3 & 0x60;
		o.chr_or = (mode << 8 & 0x200) | (o.chr_or & 0x100);
		break;
	case 397:
		o.prg_or  = mode << 4 & 0xFE0;
		o.chr_and = 0x7F;
		o.chr_or  = mode << 7;
		break;
	case 421:
		if ( mode & 4 )
			o.prg_and = 0x3F;
		o.prg_or  = mode << 4 & 0xFFF & ~o.prg_and;
		o.chr_and = 0x1FF;
		o.chr_or  = mode << 8 & 0x300;
		break;
	default:
		o.prg_and = 0x3F;
		o.prg_or  = mode << 5 & 0xC0;
		o.chr_or  = (mode << 6 & 0x600) | (o.chr_or & 0x100);
		break;
	}
	return o;
}

static void jy_apply_prg( nes_mapper_t* m )
{
	jy_state_t const* const s = &m->u.jy.s;
	jy_outer_t const o = jy_outer( m );
	int const last  = (s->mode [0] & 4) ? s->prg [3] : 0xFF;
	int bank_6000 = s->prg [3];
	int i;
	
	switch ( s->mode [0] & 3 )
	{
	case 0:
		set_prg_bank( m, 0x8000, bank_32k, (last & o.prg_and >> 2) | o.prg_or >> 2 );
		bank_6000 = bank_6000 << 2 | 3;
		break;
	
	case 1:
		set_prg_bank( m, 0x8000, bank_16k, (s->prg [1] & o.prg_and >> 1) | o.prg_or >> 1 );
		set_prg_bank( m, 0xC000, bank_16k, (last & o.prg_and >> 1) | o.prg_or >> 1 );
		bank_6000 = bank_6000 << 1 | 1;
		break;
	
	default:
		for ( i = 0; i < 4; i++ )
		{
			int bank = (i < 3) ? s->prg [i] : last;
			if ( s->mode [0] & 1 )
				bank = jy_reversed( bank );
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (bank & o.prg_and) | o.prg_or );
		}
		if ( s->mode [0] & 1 )
			bank_6000 = jy_reversed( bank_6000 );
		break;
	}
	
	if ( s->mode [0] & 0x80 )
	{
		set_prg_bank( m, 0x6000, bank_8k, (bank_6000 & o.prg_and) | o.prg_or );
	}
	else
	{
		int const has_ram = (nes_cart_mapper_code( m->cart ) == 35);
		m->emu->lrom_readable = 0;
		ENABLE_SRAM( m, has_ram, 0 );
	}
}

static void jy_apply_chr( nes_mapper_t* m )
{
	jy_state_t const* const s = &m->u.jy.s;
	nes_ppu_t* const ppu = &m->emu->ppu;
	int const shift = 3 - (s->mode [0] >> 3 & 3); /* of the bank size, from 1K */
	jy_outer_t const o = jy_outer( m );
	int const mask  = o.chr_and >> shift;
	int const outer = o.chr_or;
	int i;
	
	for ( i = 0; i < 8; i += 1 << shift )
		set_chr_bank( m, i * 0x400, bank_1k + shift, (s->chr [i] & mask) | outer >> shift );
	
	/* like an MMC4, with the banks of the second tile in the registers between */
	ppu->mmc24_enabled = 0;
	if ( shift == 2 && (s->mode [3] & 0x80) )
	{
		for ( i = 0; i < 8; i += 4 )
			set_chr_bank_ex( m, i * 0x400, bank_4k, (s->chr [i + 2] & mask) | outer >> 2 );
	}
	protect_chr_ram( m, !(s->mode [2] & 0x40) );
}

static void jy_apply_nt( nes_mapper_t* m )
{
	jy_state_t const* const s = &m->u.jy.s;
	int const enabled = JY_NT_ENABLED( m );
	int const rom     = enabled && (s->mode [0] & 0x20);
	int i;
	
	if ( rom || (enabled && (s->mode [1] & 8)) )
		mirror_manual( m, s->nt [0] & 1, s->nt [1] & 1, s->nt [2] & 1, s->nt [3] & 1 );
	else switch ( s->mode [1] & 3 )
	{
	case 0: mirror_vert( m );      break;
	case 1: mirror_horiz( m );     break;
	case 2: mirror_single( m, 0 ); break;
	case 3: mirror_single( m, 1 ); break;
	}
	
	if ( rom )
	{
		jy_outer_t const o = jy_outer( m );
		for ( i = 0; i < 8; i++ )
		{
			int const nt = s->nt [i & 3];
			if ( (s->mode [0] & 0x40) || ((nt ^ s->mode [2]) & 0x80) )
				set_nt_chr( m, i, (nt & o.chr_and) | o.chr_or );
		}
	}
}

static void jy_apply_mapping( nes_mapper_t* m )
{
	jy_apply_prg( m );
	jy_apply_chr( m );
	jy_apply_nt( m );
}

static void jy_write_irq( nes_mapper_t* m, nes_time_t time, int reg, int data )
{
	jy_state_t* const s = &m->u.jy.s;
	jy_run_until( m, time );
	if ( reg == 0 )
		reg = (data & 1) ? 3 : 2;
	switch ( reg )
	{
	case 1:
		s->irq_control = (uint8_t) data;
		jy_pick_cpu( m );
		break;
	case 2:
		s->irq_enabled   = 0;
		s->irq_prescaler = 0;
		s->irq_pending   = 0;
		break;
	case 3: s->irq_enabled   = 1; break;
	case 4: s->irq_prescaler = (uint8_t) (data ^ s->irq_xor); break;
	case 5: s->irq_counter   = (uint8_t) (data ^ s->irq_xor); break;
	case 6: s->irq_xor       = (uint8_t) data; break;
	}
	IRQ_CHANGED( m );
}

static void jy_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	jy_state_t* const s = &m->u.jy.s;
	int const reg = addr & 7;
	if ( (addr & 0xF000) == 0xC000 )
	{
		jy_write_irq( m, time, reg, data );
		return;
	}
	switch ( addr & 0xF800 )
	{
	case 0x8000:
		s->prg [reg & 3] = (uint8_t) data;
		jy_apply_prg( m );
		break;
	case 0x9000:
		s->chr [reg] = (uint16_t) ((s->chr [reg] & 0xFF00) | data);
		jy_apply_chr( m );
		break;
	case 0xA000:
		s->chr [reg] = (uint16_t) ((s->chr [reg] & 0x00FF) | data << 8);
		jy_apply_chr( m );
		break;
	case 0xB000:
		if ( reg & 4 )
			s->nt [reg & 3] = (uint16_t) ((s->nt [reg & 3] & 0x00FF) | data << 8);
		else
			s->nt [reg] = (uint16_t) ((s->nt [reg] & 0xFF00) | data);
		jy_apply_nt( m );
		break;
	case 0xD000:
		s->mode [reg & 3] = (uint8_t) data;
		jy_apply_mapping( m );
		break;
	}
}

static int jy_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	jy_state_t* const s = &m->u.jy.s;
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	if ( addr & 0x800 ) switch ( addr & 3 )
	{
	case 0:
	case 1: s->factors [addr & 1] = (uint8_t) data; break;
	case 2: s->sum = (uint8_t) (s->sum + data); break;
	case 3:
		s->test = (uint8_t) data;
		s->sum  = 0;
		break;
	}
	return 1;
}

static int jy_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	jy_state_t const* const s = &m->u.jy.s;
	int const product = s->factors [0] * s->factors [1];
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return -1;
	if ( !(addr & 0x3FF) && addr != 0x5800 )
		return m->u.jy.pads | (addr >> 8 & 0x3F);
	if ( addr & 0x800 ) switch ( addr & 3 )
	{
	case 0: return product & 0xFF;
	case 1: return product >> 8;
	case 2: return s->sum;
	case 3: return s->test;
	}
	return -1;
}

/* Some games let the solder pads choose what they are. Each reset takes the
next, as there is nothing else to set them with. */
static void jy_reset_state( nes_mapper_t* m )
{
	m->u.jy.pads      = m->full_reset ? 0 : (uint8_t) (m->u.jy.pads + 0x40);
	m->u.jy.last_time = 0;
	m->emu->vt.present = 0;
	memset( m->emu->ppu.mmc24_latched, 0, sizeof m->emu->ppu.mmc24_latched );
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void jy_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.jy.s, sizeof m->u.jy.s );
	STATE_OUT_LE16( out, jy_state_t, chr );
	STATE_OUT_LE16( out, jy_state_t, nt );
}

static void jy_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.jy.s.chr );
	STATE_IN_LE16( m->u.jy.s.nt );
	jy_apply_mapping( m ); /* it was with banks in the state's byte order */
	jy_pick_cpu( m );
	m->u.jy.last_time = 0;
}

static void jy_init( nes_mapper_t* m )
{
	use_other_cpu( m, jy_fetch );
	m->emu->vt.present = 0; /* not yet */
	REGISTER_STATE( m, &m->u.jy.s, sizeof m->u.jy.s );
	m->reset_state       = jy_reset_state;
	m->apply_mapping     = jy_apply_mapping;
	m->write             = jy_write;
	m->write_intercepted = jy_write_intercepted;
	m->read              = jy_read;
	m->run_until         = jy_run_until;
	m->next_irq          = jy_next_irq;
	m->end_frame         = jy_end_frame;
	m->save_state        = jy_save_state;
	m->state_loaded      = jy_state_loaded;
}

/* Nanjing's boards (162, 163). Every line of 8K of CHR RAM can be shown at once:
its halves are for the nametable rows of the upper and of the lower half. */

static void nanjing_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	int const mode = regs [3];
	int bank = regs [2] << 4;
	if ( nes_cart_mapper_code( m->cart ) == 163 )
	{
		bank |= (regs [0] & 0x0F) | ((mode & 4) ? 0 : 3);
	}
	else
	{
		int const a15 = !(mode & 1) ? regs [1] >> 1 & 1 : (mode & 4) ? regs [0] & 1 : 1;
		bank |= (regs [0] & 0x0C) | ((mode & 4) ? regs [0] & 2 : 2) | a15;
	}
	set_prg_bank( m, 0x8000, bank_32k, bank );
	ENABLE_SRAM( m, 1, 0 );
	set_tiles_by_row( m, (regs [0] & 0x80) ? nes_ppu_rows_select_chr : 0 );
}

static int nanjing_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	int const i = addr >> 8 & 3;
	(void) time;
	if ( (addr & 0xF800) != 0x5000 )
		return 0;
	if ( nes_cart_mapper_code( m->cart ) == 163 )
	{
		/* the two low data lines can be swapped */
		if ( (regs [3] & 1) && i <= ((m->cart->prg_size == 0x100000) ? 1 : 2) )
			data = (data & ~3) | (data >> 1 & 1) | (data << 1 & 2);
		if ( addr & 1 )
		{
			/* what is read back changes when bit 0 falls */
			if ( regs [1] & ~data & 1 )
				regs [1] ^= 4;
			return 1;
		}
	}
	regs [i] = (uint8_t) data;
	nanjing_apply_mapping( m );
	return 1;
}

static int nanjing_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( (addr & 0xF800) != 0x5000 )
		return -1;
	return (nes_cart_mapper_code( m->cart ) == 163) ? ~m->u.regs [1] & 4 : 0;
}

static void nanjing_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x5000, 0x0800 );
	INTERCEPT_READS( m, 0x5000, 0x0800 );
}

static void nanjing_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 4 );
	m->reset_state       = nanjing_reset_state;
	m->apply_mapping     = nanjing_apply_mapping;
	m->write_intercepted = nanjing_write_intercepted;
	m->read              = nanjing_read;
}

/* Serial EEPROM with a clock, a select and separate data lines: 512 bytes (93C66),
or 128 words with the high byte first (93C56). It needs no time to write. */

enum { microwire_idle, microwire_command, microwire_read, microwire_write };

static void microwire_store( microwire_state_t const* s, uint8_t* bytes, int size, int step, int address, int data )
{
	int i;
	if ( s->command [1] & 6 )
		bytes [address] = (uint8_t) data;
	else
		for ( i = address & 1; i < size; i += step )
			bytes [i] = (uint8_t) data;
}

static void microwire_write_lines( microwire_state_t* s, uint8_t* bytes, int words, int select, int clock, int in )
{
	int const size  = words ? 0x100 : 0x200;
	int const rises = clock && !s->clock;
	int address;
	s->clock = (uint8_t) clock;
	if ( !select )
		s->mode = microwire_idle;
	if ( !select || !rises )
		return;
	
	s->bits++;
	switch ( s->mode )
	{
	case microwire_idle:
		s->out = 1; /* ready */
		s->bits = 0;
		s->command [0] = 0;
		s->command [1] = 0;
		if ( in )
			s->mode = microwire_command;
		return;
	
	case microwire_read:
		s->out = s->data >> 7;
		s->data = (uint8_t) (s->data << 1);
		if ( s->bits < 8 )
			return;
		s->bits = 0;
		if ( !++s->command [0] )
			s->command [1] ^= 1;
		s->data = bytes [((s->command [1] << 8 | s->command [0]) & (size - 1)) ^ words];
		return;
	
	case microwire_command: /* two bits, then nine of address, or eight for words */
		s->command [1] = (uint8_t) (s->command [1] << 1 | s->command [0] >> 7);
		s->command [0] = (uint8_t) (s->command [0] << 1 | in);
		if ( s->bits < 11 - words )
			return;
		if ( words ) /* of bytes from here on */
		{
			s->command [1] = (uint8_t) (s->command [1] << 1 | s->command [0] >> 7);
			s->command [0] = (uint8_t) (s->command [0] << 1);
		}
		s->bits = 0;
		s->out = 0;
		address = (s->command [1] << 8 | s->command [0]) & (size - 1);
		switch ( s->command [1] >> 1 & 3 )
		{
		case 1:
			s->mode = microwire_write;
			return;
		
		case 2:
			s->mode = microwire_read;
			s->data = bytes [address ^ words];
			return;
		
		case 3:
			if ( s->enabled )
			{
				bytes [address] = 0xFF;
				bytes [address | words] = 0xFF;
			}
			break;
		
		default: /* the two high bits of the address say what */
			switch ( (s->command [1] << 1 & 2) | s->command [0] >> 7 )
			{
			case 0: s->enabled = 0; break;
			case 1: s->mode = microwire_write; return; /* to all */
			case 2:
				if ( s->enabled )
					memset( bytes, 0xFF, size );
				break;
			case 3: s->enabled = 1; break;
			}
			break;
		}
		s->mode = microwire_idle;
		return;
	
	default:
		s->data = (uint8_t) (s->data << 1 | in);
		if ( words && s->bits == 8 )
			bytes [size] = s->data; /* until there is all of the word */
		if ( s->bits < (words ? 16 : 8) )
			return;
		s->mode = microwire_idle;
		s->out = 0;
		if ( !s->enabled )
			return;
		address = (s->command [1] << 8 | s->command [0]) & (size - 1);
		microwire_store( s, bytes, size, words + 1, address, s->data );
		if ( words )
			microwire_store( s, bytes, size, 2, address | 1, bytes [size] );
		return;
	}
}

/* 164, computers with a keyboard and an EEPROM, which is what is saved. Its
8K of RAM isn't. One mode shows tiles of one bit per pixel: a tile is then
two, the left one for even columns. */

static void mapper164_apply_mapping( nes_mapper_t* m )
{
	m164_state_t* const s = &m->u.m164;
	int const mode = s->regs [0];
	int const low  = (mode & 0x0F) | (mode >> 1 & 0x10);
	int const high = s->regs [1] << 5 & 0xFF; /* in 16K */
	switch ( mode >> 4 & 5 )
	{
	case 0:
		s->prg [0] = (uint8_t) (high | low);
		s->prg [1] = (uint8_t) (high | 0x1F);
		break;
	case 1: /* a second cartridge; none is there, so leave them as they were */
		break;
	case 4:
		s->prg [0] = (uint8_t) (high | low);
		s->prg [1] = (uint8_t) (high | ((low >= 0x1C) ? 0x1C : 0x1E));
		break;
	default:
		if ( low & 0x10 )
		{
			int const bank = high | (low << 1 & 0x10);
			s->prg [0] = (uint8_t) (bank | (low & 0x0F));
			s->prg [1] = (uint8_t) (bank | 0x0F);
		}
		else
		{
			s->prg [0] = (uint8_t) (high | low << 1);
			s->prg [1] = (uint8_t) (s->prg [0] | 1);
		}
		break;
	}
	set_prg_bank( m, 0x8000, bank_16k, s->prg [0] );
	set_prg_bank( m, 0xC000, bank_16k, s->prg [1] );
	MIRROR_HV( m, (mode & 0x10) && !(s->regs [3] & 0x80) )
	ENABLE_SRAM( m, 1, 0 );
	set_tiles_by_row( m, (mode & 0x80) ? nes_ppu_one_plane : 0 );
}

static int mapper164_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	m164_state_t* const s = &m->u.m164;
	int const i = addr >> 8 & 7;
	(void) time;
	if ( (addr & 0xF800) != 0x5000 )
		return 0;
	s->regs [i] = (uint8_t) data;
	if ( i == 2 )
		microwire_write_lines( &s->eeprom, m->emu->extra_ram, 0, data >> 4 & 1, data >> 2 & 1, data & 1 );
	else
		mapper164_apply_mapping( m );
	return 1;
}

static int mapper164_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	return ((addr & 0xFC00) == 0x5400) ? (m->u.m164.eeprom.out ? 0 : 4) : -1;
}

static void mapper164_reset_state( nes_mapper_t* m )
{
	m->emu->extra_ram_size = nes_core_eeprom_size;
	INTERCEPT_WRITES( m, 0x5000, 0x0800 );
	INTERCEPT_READS( m, 0x5000, 0x0800 );
}

static void mapper164_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m164, sizeof m->u.m164 );
	m->reset_state       = mapper164_reset_state;
	m->apply_mapping     = mapper164_apply_mapping;
	m->write_intercepted = mapper164_write_intercepted;
	m->read              = mapper164_read;
}

/* 558: like 163, and can have an EEPROM and RAM. The two low lines of data are
swapped on the way to the chip, which can swap them again. */

static void mapper558_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.m164.regs;
	set_prg_bank( m, 0x8000, bank_32k, regs [1] << 4 | (regs [0] & 0x0F) | ((regs [3] & 4) ? 0 : 3) );
	ENABLE_SRAM( m, 1, 0 );
	set_tiles_by_row( m, (regs [0] & 0x80) ? nes_ppu_rows_select_chr : 0 );
}

static int mapper558_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	m164_state_t* const s = &m->u.m164;
	int const i = addr >> 8 & 3;
	(void) time;
	if ( (addr & 0xF800) != 0x5000 )
		return 0;
	if ( !(s->regs [3] & 2) || i > (m->cart->prg_size == 0x100000 ? 1 : 2) )
		data = (data & ~3) | (data >> 1 & 1) | (data << 1 & 2);
	s->regs [i] = (uint8_t) data;
	if ( nes_cart_eeprom_size( m->cart ) )
		microwire_write_lines( &s->eeprom, m->emu->extra_ram, 0, s->regs [2] >> 2 & 1, s->regs [2] >> 1 & 1, s->regs [2] & 1 );
	mapper558_apply_mapping( m );
	return 1;
}

static int mapper558_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	m164_state_t const* const s = &m->u.m164;
	(void) time;
	if ( (addr & 0xF800) != 0x5000 )
		return -1;
	return nes_cart_eeprom_size( m->cart ) ? s->eeprom.out << 2 : s->regs [2] & 4;
}

static void mapper558_reset_state( nes_mapper_t* m )
{
	if ( nes_cart_eeprom_size( m->cart ) )
		m->emu->extra_ram_size = nes_core_eeprom_size;
	INTERCEPT_WRITES( m, 0x5000, 0x0800 );
	INTERCEPT_READS( m, 0x5000, 0x0800 );
}

static void mapper558_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m164, sizeof m->u.m164 );
	m->reset_state       = mapper558_reset_state;
	m->apply_mapping     = mapper558_apply_mapping;
	m->write_intercepted = mapper558_write_intercepted;
	m->read              = mapper558_read;
}

/* 178: some carts have 32K of RAM, some solder pads to read in place of the two
low bits of PRG, and some a decoder of 4-bit ADPCM */

static void mapper178_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.m178.s.regs;
	int const high = regs [2] << 3;
	int const bank = high | (regs [1] & 7);
	switch ( regs [0] >> 1 & 3 )
	{
	case 0: set_prg_bank( m, 0x8000, bank_32k, bank >> 1 ); break;
	case 2: SET_PRG_16K_TWICE( m, bank ) break;
	default:
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, (regs [0] & 4) ? bank | 6 : high | 7 );
		break;
	}
	if ( nes_cart_mapper_code( m->cart ) == 551 )
	{
		set_chr_bank( m, 0, bank_8k, regs [3] );
		ENABLE_SRAM( m, 1, 0 );
		return;
	}
	MIRROR_HV( m, regs [0] & 1 )
	if ( m->cart->submapper != 3 )
	{
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, m->emu->extra_ram + (regs [3] & 3) * 0x2000 );
	}
	else if ( m->u.m178.s.read_pads )
	{
		uint8_t* const image = m->emu->extra_ram;
		int i;
		for ( i = 0; i < 0x8000; i++ )
			image [i] = nes_cpu_get_code( &m->emu->cpu, 0x8000 + ((i & ~3) | m->u.m178.pads) ) [0];
		map_prg_image( m );
	}
}

static uint16_t const adpcm_steps [49] = {
	  16,   17,   19,   21,   23,   25,   28,   31,   34,   37,
	  41,   45,   50,   55,   60,   66,   73,   80,   88,   97,
	 107,  118,  130,  143,  157,  173,  190,  209,  230,  253,
	 279,  307,  337,  371,  408,  449,  494,  544,  598,  658,
	 724,  796,  876,  963, 1060, 1166, 1282, 1411, 1552
};

/* Adds a code to the 12-bit level, which wraps, and returns it as the DAC of
the DMC takes it: 0 to 127, with silence in the middle */
static int mapper178_decode( m178_state_t* s, int code )
{
	static uint8_t const faster [4] = { 2, 5, 7, 9 };
	int const change = (2 * (code & 7) + 1) * adpcm_steps [s->step] / 8;
	int level = (s->level [0] | s->level [1] << 8) + ((code & 8) ? -change : change);
	int step  = s->step;
	level &= 0xFFF;
	s->level [0] = (uint8_t) level;
	s->level [1] = (uint8_t) (level >> 8);
	step += (code & 4) ? faster [code & 3] : -1;
	s->step = (uint8_t) ((step < 0) ? 0 : (step > 48) ? 48 : step);
	return (level ^ 0x800) >> 5;
}

static int mapper178_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	m178_mapper_t* const s = &m->u.m178;
	if ( addr >= 0x6000 )
	{
		if ( addr > 0x7FFF || nes_cart_mapper_code( m->cart ) == 551 )
			return 0;
		if ( m->cart->submapper != 3 )
		{
			m->emu->extra_ram [(s->s.regs [3] & 3) * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
			return 1;
		}
		s->s.read_pads = (uint8_t) (data & 1);
	}
	else if ( addr == 0x5800 )
	{
		/* it is busy for the time a code is played */
		if ( !(data & 0xF0) )
		{
			s->busy_until = time;
			return 1;
		}
		if ( time >= s->busy_until )
			s->busy_until = time + 0x3F6;
		nes_apu_write_register( &m->emu->apu, time, 0x4011, mapper178_decode( &s->s, data & 0x0F ) );
		return 1;
	}
	else if ( (addr & 0xF800) == 0x4800 )
	{
		s->s.regs [addr & 3] = (uint8_t) data;
	}
	else
	{
		return 0;
	}
	mapper178_apply_mapping( m );
	return 1;
}

static int mapper178_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	return (addr == 0x5800) ? 0x18 | (time >= m->u.m178.busy_until) << 6 : -1;
}

static void mapper178_end_frame( nes_mapper_t* m, nes_time_t time )
{
	m178_mapper_t* const s = &m->u.m178;
	s->busy_until = (s->busy_until > time) ? s->busy_until - time : 0;
}

static void mapper178_reset_state( nes_mapper_t* m )
{
	m->u.m178.busy_until = 0;
	m->u.m178.pads = m->full_reset ? 0 : (uint8_t) ((m->u.m178.pads + 1) & 3);
	INTERCEPT_WRITES( m, 0x4800, 0x0800 );
	INTERCEPT_WRITES( m, 0x5800, 0x2800 );
	INTERCEPT_READS( m, 0x5800, 0x0800 );
	if ( m->cart->submapper != 3 && nes_cart_mapper_code( m->cart ) == 178 )
		m->emu->extra_ram_size = nes_core_large_ram_size;
}

static void mapper178_state_loaded( nes_mapper_t* m )
{
	m->u.m178.busy_until = 0;
	m->u.m178.s.level [1] &= 0x0F;
	if ( m->u.m178.s.step > 48 )
		m->u.m178.s.step = 48;
}

static void mapper178_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m178.s, sizeof m->u.m178.s );
	m->reset_state       = mapper178_reset_state;
	m->apply_mapping     = mapper178_apply_mapping;
	m->write_intercepted = mapper178_write_intercepted;
	m->read              = mapper178_read;
	m->end_frame         = mapper178_end_frame;
	m->state_loaded      = mapper178_state_loaded;
}

/* 186, a tape player with a cartridge port. Without the tape only its own
program runs. Its 3K of RAM is where others have 8K. */

static void mapper186_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 ); /* have it saved, but not mapped */
	nes_core_enable_prg_6000( m->emu );
	nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, m->emu->extra_ram + (m->u.regs [0] >> 6) * 0x2000 );
	set_prg_bank( m, 0x8000, bank_16k, m->u.regs [1] );
	set_prg_bank( m, 0xC000, bank_16k, 0 );
}

static int mapper186_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x4200 || addr > 0x7FFF || (addr & 0xF000) == 0x5000 )
		return 0;
	if ( addr >= 0x6000 )
	{
		m->emu->extra_ram [(m->u.regs [0] >> 6) * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
	}
	else if ( addr >= 0x4400 )
	{
		m->emu->sram [addr - 0x4400] = (uint8_t) data;
	}
	else
	{
		m->u.regs [addr & 3] = (uint8_t) data;
		mapper186_apply_mapping( m );
	}
	return 1;
}

static int mapper186_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( addr < 0x4200 || addr > 0x4FFF )
		return -1;
	if ( addr >= 0x4400 )
		return m->emu->sram [addr - 0x4400];
	return (addr > 0x4203) ? 0xFF : (addr == 0x4202) ? 0x40 : 0;
}

static void mapper186_reset_state( nes_mapper_t* m )
{
	m->emu->extra_ram_size = nes_core_large_ram_size;
	INTERCEPT_WRITES( m, 0x4000, 0x1000 );
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
	INTERCEPT_READS( m, 0x4000, 0x1000 );
}

static void mapper186_init( nes_mapper_t* m )
{
	regs_board_init( m, 4, mapper186_apply_mapping, NULL );
	m->reset_state       = mapper186_reset_state;
	m->write_intercepted = mapper186_write_intercepted;
	m->read              = mapper186_read;
}

/* 105, a contest: an MMC1 whose CHR register selects PRG, and runs a clock
while its bit 4 is 0. PRG is locked until that has been 1. */
enum { m105_bits = 4, m105_count = 5, m105_unlocked = 6 }; /* after the four of the MMC1 */

static void mapper105_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.timer.s.regs;
	int const control = regs [0];
	int const select  = regs [1];
	int const bank    = regs [3] & 7;
	ENABLE_SRAM( m, !(regs [3] & 0x10), 0 );
	switch ( control & 3 )
	{
	case 0: mirror_single( m, 0 ); break;
	case 1: mirror_single( m, 1 ); break;
	case 2: mirror_vert( m );      break;
	case 3: mirror_horiz( m );     break;
	}
	if ( !regs [m105_unlocked] )
	{
		set_prg_bank( m, 0x8000, bank_32k, 0 );
	}
	else if ( !(select & 8) ) /* the first 128K */
	{
		set_prg_bank( m, 0x8000, bank_32k, select >> 1 & 3 );
	}
	else if ( !(control & 8) )
	{
		set_prg_bank( m, 0x8000, bank_32k, 4 | bank >> 1 );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, (control & 4) ? 8 | bank : 8 );
		set_prg_bank( m, 0xC000, bank_16k, (control & 4) ? 15 : 8 | bank );
	}
}

static void mapper105_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.timer.s.regs;
	int const reg = addr >> 13 & 3;
	if ( data & 0x80 )
	{
		regs [m105_bits]  = 0;
		regs [m105_count] = 0;
		regs [0] |= 0x0C;
	}
	else
	{
		regs [m105_bits] |= (data & 1) << (regs [m105_count] & 7);
		if ( ++regs [m105_count] < 5 )
			return;
		regs [reg] = regs [m105_bits] & 0x1F;
		regs [m105_bits]  = 0;
		regs [m105_count] = 0;
		if ( reg == 1 )
		{
			if ( regs [1] & 0x10 )
			{
				regs [m105_unlocked] = 1;
				timer_stop( m, time, M105_TIME( m ) );
			}
			else
			{
				timer_start( m, time );
			}
		}
	}
	mapper105_apply_mapping( m );
}

static void mapper105_reset_state( nes_mapper_t* m )
{
	timer_mapper_t* const t = &m->u.timer;
	t->last_time     = 0;
	t->s.irq_remain  = M105_TIME( m );
	t->s.irq_enabled = 1;
	t->s.regs [0]    = 0x0C;
}

static void mapper105_init( nes_mapper_t* m )
{
	timer_init( m, mapper105_reset_state, mapper105_apply_mapping, mapper105_write, NULL );
}

/* 168, an exercise bicycle: 64K of CHR RAM, of which a battery keeps the second
half, and an interrupt every 1024 cycles that a write holds back */

static void mapper168_apply_mapping( nes_mapper_t* m )
{
	int const data = m->u.timer.s.regs [0];
	set_prg_bank( m, 0x8000, bank_16k, data >> 6 );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	set_chr_bank( m, 0x0000, bank_4k, 0 );
	set_chr_bank( m, 0x1000, bank_4k, data & 0x0F );
}

static void mapper168_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr >= 0xC000 )
	{
		if ( data & 4 )
			timer_stop( m, time, 0x400 );
		else
			timer_start( m, time );
		return;
	}
	m->u.timer.s.regs [0] = (uint8_t) data;
	mapper168_apply_mapping( m );
}

/* The interrupt ends by itself as well */
static nes_time_t mapper168_next_irq( nes_mapper_t* m, nes_time_t present )
{
	nes_time_t const time = present;
	TIMER_SYNC( m )
	return timer_next_irq( m, present );
}

static void mapper168_reset_state( nes_mapper_t* m )
{
	m->u.timer.last_time     = 0;
	m->u.timer.s.irq_remain  = 0x400;
	m->u.timer.s.irq_enabled = 1;
}

static void mapper168_init( nes_mapper_t* m )
{
	timer_init( m, mapper168_reset_state, mapper168_apply_mapping, mapper168_write, NULL );
	m->next_irq = mapper168_next_irq;
}

/* Conversions of disks (103, 108, 125). What games had in the RAM of the disk
system is ROM or RAM at $6000 and in the middle of PRG. */

/* 8K of RAM that isn't at $6000 */
#define SPARE_RAM( m ) ((m)->emu->extra_ram)
enum { spare_ram_size = 0x2000 };

static void mapper103_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs; /* PRG, mirroring, control */
	set_prg_bank( m, 0x8000, bank_32k, 3 );
	ENABLE_SRAM( m, 1, 0 );
	if ( regs [2] & 0x10 )
		set_prg_bank( m, 0x6000, bank_8k, regs [0] & 0x0F );
	else
		nes_cpu_map_code( &m->emu->cpu, 0xB800, spare_ram_size, SPARE_RAM( m ) );
	MIRROR_HV( m, regs [1] & 8 )
}

static void mapper103_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr >= 0xB800 && addr < 0xD800 )
	{
		SPARE_RAM( m ) [addr - 0xB800] = (uint8_t) data;
		return;
	}
	switch ( addr >> 12 )
	{
	case 0x8: m->u.regs [0] = (uint8_t) data; break;
	case 0xE: m->u.regs [1] = (uint8_t) data; break;
	case 0xF: m->u.regs [2] = (uint8_t) data; break;
	default: return;
	}
	mapper103_apply_mapping( m );
}

/* RAM is written even where ROM is read */
static int mapper103_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	m->emu->sram [addr & 0x1FFF] = (uint8_t) data;
	return 1;
}

static void mapper103_reset_state( nes_mapper_t* m )
{
	m->emu->extra_ram_size = spare_ram_size;
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper103_init( nes_mapper_t* m )
{
	regs_board_init( m, 3, mapper103_apply_mapping, mapper103_write );
	m->reset_state       = mapper103_reset_state;
	m->write_intercepted = mapper103_write_intercepted;
}

/* There are four: 1 and 3 have CHR RAM, 2 and 4 bank ROM; 4 only that. An iNES
header leaves them to be told by the CHR and the mirroring. */
static int mapper108_type( nes_mapper_t const* m )
{
	int const submapper = m->cart->submapper;
	if ( submapper >= 1 && submapper <= 4 )
		return submapper;
	if ( m->cart->chr_size )
		return (m->cart->chr_size > 0x4000) ? 2 : 4;
	return (nes_cart_mirroring( m->cart ) & 1) ? 3 : 1;
}

static void mapper108_apply_mapping( nes_mapper_t* m )
{
	int const type = mapper108_type( m );
	set_prg_bank( m, 0x6000, bank_8k, (type == 4) ? last_bank : (int) m->u.bank );
	set_prg_bank( m, 0x8000, bank_32k, last_bank );
	set_chr_bank( m, 0, bank_8k, (type & 1) ? 0 : m->u.bank );
}

static void mapper108_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	static uint16_t const first [4] = { 0xF000, 0xE000, 0x8000, 0x8000 };
	(void) time;
	if ( addr < first [mapper108_type( m ) - 1] )
		return;
	m->u.bank = (uint8_t) data;
	mapper108_apply_mapping( m );
}

static void mapper108_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper108_apply_mapping;
	m->write         = mapper108_write;
}

static void mapper125_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x6000, bank_8k, m->u.bank );
	set_prg_bank( m, 0x8000, bank_32k, last_bank );
	nes_cpu_map_code( &m->emu->cpu, 0xC000, spare_ram_size, SPARE_RAM( m ) );
}

static void mapper125_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xE000) == 0xC000 )
		SPARE_RAM( m ) [addr & 0x1FFF] = (uint8_t) data;
}

static int mapper125_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	m->u.bank = (uint8_t) data;
	mapper125_apply_mapping( m );
	return 1;
}

static void mapper125_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = mapper103_reset_state;
	m->apply_mapping     = mapper125_apply_mapping;
	m->write             = mapper125_write;
	m->write_intercepted = mapper125_write_intercepted;
}

/* 53: the 32K of a menu come first, then up to 2M of games */

static void mapper053_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.regs [0] << 3 & 0x78; /* in 16K */
	set_prg_bank( m, 0x6000, bank_8k, (outer << 1 | 0x0F) + 4 );
	if ( m->u.regs [0] & 0x10 )
	{
		set_prg_bank( m, 0x8000, bank_16k, (outer | (m->u.regs [1] & 7)) + 2 );
		set_prg_bank( m, 0xC000, bank_16k, (outer | 7) + 2 );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_32k, 0 );
	}
	MIRROR_HV( m, m->u.regs [0] & 0x20 )
}

static void mapper053_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.regs [1] = (uint8_t) data;
	mapper053_apply_mapping( m );
}

static int mapper053_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	if ( !(m->u.regs [0] & 0x10) ) /* selecting a game locks it */
	{
		m->u.regs [0] = (uint8_t) data;
		mapper053_apply_mapping( m );
	}
	return 1;
}

static void mapper053_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x6000, 0x2000 );
}

static void mapper053_init( nes_mapper_t* m )
{
	regs_board_init( m, 2, mapper053_apply_mapping, mapper053_write );
	m->reset_state       = mapper053_reset_state;
	m->write_intercepted = mapper053_write_intercepted;
}

/* 122: two banks of CHR */

static void mapper122_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, 0 );
	set_chr_bank( m, 0x0000, bank_4k, m->u.regs [0] );
	set_chr_bank( m, 0x1000, bank_4k, m->u.regs [1] );
}

static void mapper122_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	m->u.regs [addr & 1] = (uint8_t) data;
	mapper122_apply_mapping( m );
}

static void mapper122_init( nes_mapper_t* m )
{
	regs_board_init( m, 2, mapper122_apply_mapping, mapper122_write );
}

/* 175: a game is selected in the last 8K at once, but in the rest only when the
CPU looks for where to start it */

static void mapper175_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs; /* bank, mirroring, the bank in effect */
	set_prg_bank( m, 0x8000, bank_16k, regs [2] );
	set_prg_bank( m, 0xC000, bank_8k, regs [2] << 1 );
	set_prg_bank( m, 0xE000, bank_8k, regs [0] << 1 | 1 );
	set_chr_bank( m, 0, bank_8k, regs [0] );
	MIRROR_HV( m, regs [1] & 4 )
	WATCH_PRG( m );
}

static void mapper175_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	switch ( addr )
	{
	case 0x8000: m->u.regs [1] = (uint8_t) data; break;
	case 0xA000: m->u.regs [0] = data & 0x0F; break;
	default: return;
	}
	mapper175_apply_mapping( m );
}

static int mapper175_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( addr == 0xFFFC )
	{
		m->u.regs [2] = m->u.regs [0];
		mapper175_apply_mapping( m );
	}
	return -1;
}

static void mapper175_reset_state( nes_mapper_t* m )
{
	INTERCEPT_READS( m, 0xF800, 0x0800 );
}

static void mapper175_init( nes_mapper_t* m )
{
	regs_board_init( m, 3, mapper175_apply_mapping, mapper175_write );
	m->read        = mapper175_read;
	m->reset_state = mapper175_reset_state;
}

/* 234: what is read at the end of PRG selects banks. The first of the two
registers locks once it has selected a game. */

static void mapper234_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.regs [0];
	int const inner = m->u.regs [1];
	int prg, chr;
	if ( outer & 0x40 )
	{
		prg = (outer & 0x0E) | (inner & 1);
		chr = (outer << 2 & 0x38) | (inner >> 4 & 7);
	}
	else
	{
		prg = outer & 0x0F;
		chr = (outer << 2 & 0x3C) | (inner >> 4 & 3);
	}
	if ( (outer & 0x30) != 0x20 ) /* the second of two pairs of chips */
	{
		prg |= 0x10;
		chr |= 0x40;
	}
	set_prg_bank( m, 0x8000, bank_32k, prg );
	set_chr_bank( m, 0, bank_8k, chr );
	MIRROR_HV( m, outer & 0x80 )
	WATCH_PRG( m );
}

static int mapper234_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	int const data = *nes_cpu_get_code( &m->emu->cpu, addr );
	int const is_outer = addr >= 0xFF80 && addr < 0xFFA0 && !(m->u.regs [0] & 0x3F);
	(void) time;
	if ( is_outer || (addr >= 0xFFE8 && addr < 0xFFF8) )
	{
		m->u.regs [!is_outer] = (uint8_t) data;
		mapper234_apply_mapping( m );
	}
	return data;
}

/* Another kind takes what comes from PRG in the 5 cycles after a read of $41xx,
4 times at most. Its address says which register. */

enum { m234_which = 2, m234_cycles = 3, m234_count = 4, m234_none = 0xC0 }; /* after the two */

static int mapper234_read_1( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	uint8_t* const regs = m->u.regs;
	(void) time;
	if ( addr < 0x8000 )
	{
		if ( (addr & 0xFF00) == 0x4100 )
		{
			regs [m234_which]  = addr & 0xC0;
			regs [m234_cycles] = 5;
			regs [m234_count]  = 4;
		}
	}
	else if ( regs [m234_cycles] && regs [m234_count] )
	{
		int const which = regs [m234_which];
		regs [m234_count]--;
		if ( !(which & 0x40) )
		{
			regs [!which] = *nes_cpu_get_code( &m->emu->cpu, addr );
			if ( which )
				regs [m234_which] = m234_none;
			mapper234_apply_mapping( m );
		}
	}
	return -1;
}

static void mapper234_fetch( nes_mapper_t* m, nes_addr_t addr )
{
	uint8_t* const regs = m->u.regs;
	int opcode, length, cycles, i;
	if ( !regs [m234_cycles] )
		return;
	opcode = *nes_cpu_get_code( &m->emu->cpu, addr );
	length = nes_cpu_opcode_length( opcode );
	cycles = nes_cpu_opcode_cycles( opcode );
	mapper234_read_1( m, 0, addr );
	regs [m234_cycles] = (uint8_t) ((regs [m234_cycles] > cycles) ? regs [m234_cycles] - cycles : 0);
	for ( i = 1; i < length; i++ )
		mapper234_read_1( m, 0, addr + i );
}

/* A single game has no place to take the first register from */
static void mapper234_reset_state( nes_mapper_t* m )
{
	if ( m->cart->prg_size <= 0x10000 )
	{
		m->u.regs [0] = 0x3F;
		if ( !(nes_cart_mirroring( m->cart ) & 1) )
			m->u.regs [0] |= 0x80;
		if ( m->cart->prg_size > 0x8000 || m->cart->chr_size >= 0x10000 )
			m->u.regs [0] |= 0x40;
	}
	if ( m->cart->submapper == 1 )
	{
		m->u.regs [m234_which] = m234_none;
		INTERCEPT_READS( m, 0x4000, 0x0800 );
		INTERCEPT_READS( m, 0x8000, 0x8000 );
	}
	else
	{
		mapper175_reset_state( m );
	}
}

/* Writing has the same effect, as what is in PRG wins */
static void mapper234_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) data;
	mapper234_read( m, time, addr );
}

static void mapper234_init( nes_mapper_t* m )
{
	int const watched = m->cart->submapper == 1;
	regs_board_init( m, watched ? 5 : 2, mapper234_apply_mapping, watched ? NULL : mapper234_write );
	m->read        = watched ? mapper234_read_1 : mapper234_read;
	m->reset_state = mapper234_reset_state;
	if ( watched )
		use_other_cpu( m, mapper234_fetch );
}

/* 216: the address selects both banks */

static void mapper216_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, m->u.bank & 1 );
	set_chr_bank( m, 0, bank_8k, m->u.bank >> 1 & 7 );
}

static void mapper216_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) data;
	m->u.bank = addr & 0x0F;
	mapper216_apply_mapping( m );
}

/* a card reader without a card */
static int mapper216_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	return (addr == 0x5000) ? 0 : -1;
}

static void mapper216_reset_state( nes_mapper_t* m )
{
	INTERCEPT_READS( m, 0x5000, 0x0800 );
}

static void mapper216_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state   = mapper216_reset_state;
	m->apply_mapping = mapper216_apply_mapping;
	m->write         = mapper216_write;
	m->read          = mapper216_read;
}

/* 218: there is no CHR. Tiles come from the RAM of the nametables, whose 1K
halves are selected by a line from A10 to A13. */

static void mapper218_apply_mapping( nes_mapper_t* m )
{
	int const mirroring = nes_cart_mirroring( m->cart );
	int const line = (mirroring & 8) ? 2 + (mirroring & 1) : ~mirroring & 1;
	int i;
	for ( i = 0; i < 8; i++ )
	{
		set_chr_bank( m, i * 0x400, bank_1k, i >> line & 1 );
		set_nt_chr( m, i, (i | 8) >> line & 1 );
	}
	nes_ppu_chr_ram_changed( &m->emu->ppu, 0, 0x800 );
}

/* Writes to nametables don't tell that they change tiles */
static void mapper218_end_frame( nes_mapper_t* m, nes_time_t time )
{
	(void) time;
	nes_ppu_chr_ram_changed( &m->emu->ppu, 0, 0x800 );
}

static void mapper218_init( nes_mapper_t* m )
{
	m->apply_mapping = mapper218_apply_mapping;
	m->end_frame     = mapper218_end_frame;
}

/* 99, the Vs. System without anything on the cartridge: a line of $4016 selects
CHR, and PRG if there is more than 32K. Two of them can share 2K of RAM, which
the first gives to either with another line, and interrupt each other with that. */

#define VS_HAS_RAM( core, first ) \
	(((first)->mapper.u.bank & nes_vs_signal) ? !(core)->dual.is_second : (core)->dual.is_second)

static void mapper099_map_shared( nes_mapper_t* m )
{
	nes_core_t* const core  = m->emu;
	nes_core_t* const first = core->dual.is_second ? core->dual.other : core;
	int const has_it = VS_HAS_RAM( core, first );
	int i;
	nes_core_enable_prg_6000( core );
	for ( i = 0; i < 4; i++ )
		nes_cpu_map_code( &core->cpu, 0x6000 + i * nes_vs_ram_size, nes_vs_ram_size,
				has_it ? first->sram : core->open_bus + 0x2000 + i * nes_vs_ram_size );
}

static void mapper099_apply_mapping( nes_mapper_t* m )
{
	int const line = m->u.bank >> 2 & 1;
	if ( m->cart->prg_size == 0x6000 ) /* the first of four sockets is empty */
	{
		int i;
		nes_cpu_map_code( &m->emu->cpu, 0x8000, 0x2000, m->emu->open_bus + 0x2000 );
		for ( i = 0; i < 3; i++ )
			set_prg_bank( m, 0xA000 + i * 0x2000, bank_8k, i );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_32k, 0 );
	}
	if ( line && m->cart->prg_size > 0x8000 )
		set_prg_bank( m, 0x8000, bank_8k, 4 );
	set_chr_bank( m, 0, bank_8k, line );
	if ( m->emu->dual.other )
		mapper099_map_shared( m );
	else
		ENABLE_SRAM( m, 1, 0 );
	mirror_full( m );
}

/* While the other half has the line low, there's an interrupt */
static nes_time_t mapper099_next_irq( nes_mapper_t* m, nes_time_t present )
{
	(void) present;
	return (m->emu->dual.other->mapper.u.bank & nes_vs_signal) ? NO_IRQ : 0;
}

static int mapper099_write_shared( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	nes_core_t* const core  = m->emu;
	nes_core_t* const other = core->dual.other;
	(void) time;
	if ( (addr & 0xE000) == 0x6000 )
	{
		nes_core_t* const first = core->dual.is_second ? other : core;
		if ( VS_HAS_RAM( core, first ) )
			first->sram [addr & (nes_vs_ram_size - 1)] = (uint8_t) data;
		return 1;
	}
	if ( addr == 0x4016 )
	{
		int const changed = m->u.bank ^ data;
		if ( changed & nes_vs_signal )
			nes_core_catch_up( core );
		m->u.bank = (uint8_t) data;
		if ( changed & 4 )
			mapper099_apply_mapping( m );
		if ( changed & nes_vs_signal )
		{
			nes_core_irq_changed( other );
			if ( !core->dual.is_second )
			{
				mapper099_map_shared( m );
				mapper099_map_shared( &other->mapper );
			}
		}
	}
	return 0; /* it strobes the sticks as well */
}

static int mapper099_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( addr == 0x4016 && ((m->u.bank ^ data) & 4) )
	{
		m->u.bank = (uint8_t) data;
		mapper099_apply_mapping( m );
	}
	return 0; /* it strobes the sticks as well */
}

static void mapper099_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x4000, 0x0800 );
	if ( m->emu->dual.other )
	{
		m->write_intercepted = mapper099_write_shared;
		m->next_irq          = mapper099_next_irq;
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		if ( m->emu->dual.is_second )
			m->emu->sram_present = 0; /* nor is there any in its states */
	}
}

static void mapper099_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->reset_state       = mapper099_reset_state;
	m->apply_mapping     = mapper099_apply_mapping;
	m->write_intercepted = mapper099_write_intercepted;
}

/* Super Magic Card and its predecessors, which are copiers (6, 8, 17). Files
have what was on a disk for them, and start as it did. All of PRG and CHR is
RAM. Of 32K of RAM at $6000 the games can use 8K, and there's 4K at $5000.
Those of Bung and Venus (561, 562) are alike, but have other extensions, and
registers of the CHR modes keep what they need. */

enum { smc_chr_8k = 10, smc_target = 8 }; /* in chr: 561 and 562, and 562, of two bytes */

#define SMC_IS_BUNG( m )  (nes_cart_mapper_code( (m)->cart ) == 561)
#define SMC_IS_VENUS( m ) (nes_cart_mapper_code( (m)->cart ) == 562)
#define SMC_IS_FFE( m )   (nes_cart_mapper_code( (m)->cart ) < 561)

#define SMC_PRG_WRITABLE( s ) (!((s)->mode & 2)) /* then there's no latch */

static void smc_map_latched_prg( nes_mapper_t* m )
{
	smc_state_t const* const s = &m->u.smc.s;
	int const latch = s->latch;
	int low  = -1;
	int high = 7;
	switch ( s->mode >> 5 )
	{
	case 0: low = latch & 7; break;
	case 1: low = latch >> 2 & 0x0F; break;
	case 2: low = latch & 0x0F; high = 0x0F; break;
	case 3: low = 0x0F; high = latch & 0x0F; break;
	case 6:
	case 7:
		if ( SMC_IS_FFE( m ) )
			break;
		low = s->mode >> 5 & 1; /* that is for an even bank and an odd one */
		set_prg_bank( m, 0x8000, bank_8k, latch & 0x0F & ~low );
		set_prg_bank( m, 0xA000, bank_8k, latch >> 4 | low );
		set_prg_bank( m, 0xC000, bank_16k, 7 );
		return;
	}
	if ( low < 0 )
	{
		set_prg_bank( m, 0x8000, bank_32k, (s->mode >> 5 == 4) ? latch >> 4 & 3 : 3 );
		return;
	}
	set_prg_bank( m, 0x8000, bank_16k, low );
	set_prg_bank( m, 0xC000, bank_16k, high );
}

static int smc_latched_chr( smc_state_t const* s )
{
	switch ( s->mode >> 5 )
	{
	case 1:
	case 4:
	case 5: return s->latch & 3;
	case 3: return s->latch >> 4 & 3;
	case 6: return s->latch & 1;
	case 7: return 3;
	}
	return 0;
}

static void smc_apply_mapping( nes_mapper_t* m )
{
	smc_state_t const* const s = &m->u.smc.s;
	nes_ppu_t* const ppu = &m->emu->ppu;
	int const page = s->mode >> 4 & 1;
	int i;
	
	ENABLE_SRAM( m, 1, 0 );
	if ( SMC_IS_FFE( m ) )
		nes_cpu_map_code( &m->emu->cpu, 0x5000, 0x1000, m->emu->extra_ram );
	
	if ( SMC_IS_VENUS( m ) && !(s->chr_mode & 0x80) && !(s->prg_mode & 1) )
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (s->prg [i] & 0x0F) | ((i < 2) ? s->prg_mode >> 2 & 0x10 : 0) );
	else if ( SMC_IS_VENUS( m ) ? !(s->chr_mode & 0x80) : s->prg_mode & 1 )
		smc_map_latched_prg( m );
	else
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, s->prg [i] );
	
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	ppu->mmc24_enabled = 0;
	if ( !SMC_IS_FFE( m ) && !(SMC_IS_VENUS( m ) && (s->chr_mode & 0x40)) )
	{
		set_chr_bank( m, 0, bank_8k, s->chr [smc_chr_8k] );
	}
	else if ( SMC_IS_FFE( m ) && !(s->chr_mode & 1) )
	{
		set_chr_bank( m, 0, bank_8k, smc_latched_chr( s ) );
	}
	else if ( (s->chr_mode & 4) || SMC_IS_VENUS( m ) )
	{
		for ( i = 0; i < 8; i++ )
			set_chr_bank( m, i * 0x400, bank_1k, s->chr [i] );
	}
	else /* banks are selected by tiles as on the MMC4 */
	{
		for ( i = 0; i < 8; i += 4 )
		{
			set_chr_bank( m, i * 0x400, bank_4k, s->chr [i] >> 2 );
			set_chr_bank_ex( m, i * 0x400, bank_4k, s->chr [i + 2] >> 2 );
		}
	}
	protect_chr_ram( m, (SMC_IS_FFE( m ) ? (s->mode & 0xE1) > 0x80 : s->mode >= 0x80) || s->chr_locked );
	
	if ( SMC_IS_FFE( m ) && !(s->chr_mode & 2) )
	{
		for ( i = 0; i < 8; i++ )
		{
			set_nt_chr( m, i, s->chr [8 + (i & 3)] );
			ppu->nt_writes [i] = ppu->nt_unused;
		}
	}
	else if ( s->mode & 1 )
	{
		MIRROR_HV( m, page )
	}
	else
	{
		mirror_single( m, page );
	}
}

/* Writing to protected CHR in some modes changes whether it is in the others */
static void smc_chr_written( nes_core_t* core, int addr )
{
	smc_state_t* const s = &core->mapper.u.smc.s;
	(void) addr;
	if ( s->mode >= 0xA0 && !(s->mode & 1) && !SMC_IS_BUNG( &core->mapper ) )
		s->chr_locked = s->mode >> 4 & 1;
}

/* Two counters: one of cycles or of scanlines, up to its end, and one that
gives an interrupt for each byte of a disk */
enum { smc_disk_period = 448 };

/* Until the first gives one */
static int32_t smc_clocks( smc_state_t const* s )
{
	return 0x10000 - s->irq_count;
}

/* That of 562 counts up to a number, and stays there. Cycles until then */
static int32_t smc_venus_clocks( smc_state_t const* s )
{
	int const target = s->chr [smc_target + 1] << 8 | s->chr [smc_target];
	if ( !(target & 0x8000) )
		return NO_IRQ;
	if ( target == 0xFFFF && s->irq_count == 0xFFFF )
		return 0x10000;
	return (target - s->irq_count) & 0xFFFF;
}

static void smc_run_until( nes_mapper_t* m, nes_time_t time )
{
	smc_state_t* const s = &m->u.smc.s;
	int32_t const cycles = time - m->u.smc.last_time;
	int32_t clocks = cycles;
	int32_t disk;
	if ( cycles <= 0 )
		return;
	if ( (s->chr_mode & 8) && SMC_IS_FFE( m ) )
		clocks = PPU_ENABLED( m ) ? (timer_scanlines( m, time ) - timer_scanlines( m, m->u.smc.last_time )) * 8 : 0;
	m->u.smc.last_time = time;
	
	if ( SMC_IS_VENUS( m ) )
	{
		int32_t const until = smc_venus_clocks( s );
		if ( until != NO_IRQ )
			s->irq_count = (uint16_t) (s->irq_count + NES_MIN( until, cycles ));
		if ( until < cycles )
			s->irq_pending = 1;
	}
	else if ( s->irq_enabled )
	{
		if ( clocks >= smc_clocks( s ) )
		{
			s->irq_enabled = 0;
			s->irq_pending = 1;
			s->irq_count   = SMC_IS_BUNG( m ) ? 0 : 0xFFFF;
		}
		else
		{
			s->irq_count = (uint16_t) (s->irq_count + clocks);
		}
	}
	
	disk = s->disk_count + cycles * ppu_overclock;
	if ( disk >= smc_disk_period )
	{
		if ( s->disk_control & 0x80 )
		{
			s->irq_pending = 1;
			disk %= smc_disk_period;
		}
		else
		{
			disk = smc_disk_period;
		}
	}
	s->disk_count = (uint16_t) disk;
}

static nes_time_t smc_next_irq( nes_mapper_t* m, nes_time_t present )
{
	smc_state_t const* const s = &m->u.smc.s;
	nes_time_t const last = m->u.smc.last_time;
	nes_time_t next = NO_IRQ;
	(void) present;
	if ( s->irq_pending )
		return 0;
	if ( SMC_IS_VENUS( m ) )
	{
		int32_t const until = smc_venus_clocks( s );
		if ( until != NO_IRQ )
			next = last + until + 1;
	}
	else if ( s->irq_enabled && (!(s->chr_mode & 8) || !SMC_IS_FFE( m )) )
	{
		next = last + (nes_time_t) smc_clocks( s );
	}
	else if ( s->irq_enabled && PPU_ENABLED( m ) )
	{
		int32_t const line = timer_scanlines( m, last ) + (smc_clocks( s ) + 7) / 8 - 1;
		if ( line <= 240 )
			next = DOTS_TIME( m, mmc3_first_scanline + line * nes_ppu_scanline_len ) + 1;
	}
	if ( s->disk_control & 0x80 )
	{
		nes_time_t const disk = last + (smc_disk_period - s->disk_count + ppu_overclock - 1) / ppu_overclock;
		next = NES_MIN( next, disk );
	}
	return next;
}

static void smc_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.smc )
	m->u.smc.last_time -= time;
}

static void smc_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	smc_state_t* const s = &m->u.smc.s;
	(void) time;
	if ( SMC_PRG_WRITABLE( s ) )
	{
		*nes_cpu_get_code( &m->emu->cpu, addr ) = (uint8_t) data;
		return;
	}
	s->latch = (uint8_t) data;
	if ( (s->prg_mode & 3) || !SMC_IS_FFE( m ) )
		s->prg [addr >> 13 & 3] = (uint8_t) (data >> 2);
	if ( !SMC_IS_FFE( m ) )
	{
		int const mode = s->mode >> 5;
		if ( mode == 1 || mode == 4 || mode == 5 )
			s->chr [smc_chr_8k] = data & 3;
		else if ( mode == 3 )
			s->chr [smc_chr_8k] = data >> 4 & 3;
	}
	smc_apply_mapping( m );
}

/* What 561 and 562 have more */
static void smc_write_extension( nes_mapper_t* m, nes_addr_t addr, int data )
{
	smc_state_t* const s = &m->u.smc.s;
	if ( SMC_IS_BUNG( m ) )
	{
		if ( addr != 0x4100 && addr != 0x4101 )
			return;
		if ( addr & 1 )
			s->irq_count = (uint16_t) ((s->irq_count & 0x00FF) | data << 8);
		else
			s->irq_count = (uint16_t) (data ? (s->irq_count & 0xFF00) | data : 0);
		s->irq_enabled = s->irq_count >> 15;
		s->irq_pending = 0;
	}
	else if ( (addr & ~7u) == 0x4400 )
	{
		s->chr [addr & 7] = (uint8_t) data;
	}
	else if ( addr == 0x440C || addr == 0x440D )
	{
		s->irq_pending = 0;
		s->chr [smc_target + (~addr & 1)] = (uint8_t) data;
		if ( addr == 0x440C && !(data & 0x80) )
			s->irq_count = 0x8000;
	}
	else if ( addr == 0x4411 )
	{
		s->chr_mode = (uint8_t) data;
	}
}

static int smc_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	smc_state_t* const s = &m->u.smc.s;
	int const low = addr & 0x1F;
	if ( (addr & 0xF000) == 0x5000 && SMC_IS_FFE( m ) )
	{
		m->emu->extra_ram [addr & 0xFFF] = (uint8_t) data;
		return 1;
	}
	if ( addr < 0x4020 || addr > 0x47FF )
		return 0;
	
	CPU_IRQ_SYNC( m, &m->u.smc )
	switch ( addr )
	{
	case 0x4024:
	case 0x4025:
		s->irq_pending = 0;
		if ( addr == 0x4025 && !s->irq_enabled )
		{
			s->disk_control = (uint8_t) data;
			if ( data & 0x42 )
				s->disk_count = 0;
		}
		break;
	
	case 0x42FC:
	case 0x42FD:
	case 0x42FE:
	case 0x42FF:
		s->mode = (uint8_t) ((data & 0xF0) | (addr & 3));
		if ( s->mode & 0x80 )
			s->chr_locked = 0;
		break;
	
	case 0x43FC:
	case 0x43FD:
	case 0x43FE:
	case 0x43FF:
		s->prg_mode = (uint8_t) ((data & 0xF0) | (addr & 3));
		s->latch    = (uint8_t) data;
		if ( !SMC_IS_FFE( m ) )
			s->chr [smc_chr_8k] = data & 3;
		break;
	
	default:
		if ( !SMC_IS_FFE( m ) )
		{
			smc_write_extension( m, addr, data );
			break;
		}
		if ( addr < 0x4500 || addr > 0x451F )
			return 1;
		m->emu->extra_ram [0x500 | low] = (uint8_t) data; /* the BIOS keeps a copy */
		if ( low == 0 )
		{
			s->chr_mode = (uint8_t) data;
		}
		else if ( low <= 3 )
		{
			s->irq_pending = 0;
			if ( low == 1 )
				s->irq_enabled = 0;
			else if ( low == 2 )
				s->irq_count = (uint16_t) ((s->irq_count & 0xFF00) | data);
			else
				s->irq_count = (uint16_t) ((s->irq_count & 0x00FF) | data << 8);
			if ( low == 3 )
				s->irq_enabled = 1;
			IRQ_CHANGED( m );
			return 1;
		}
		else if ( low < 8 )
		{
			s->prg [low & 3] = (uint8_t) ((s->prg_mode & 2) ? data >> 2 : data);
		}
		else if ( low >= 0x10 && low < 0x1C )
		{
			s->chr [low & 0x0F] = (uint8_t) data;
		}
		break;
	}
	IRQ_CHANGED( m );
	smc_apply_mapping( m );
	return 1;
}

static int smc_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	if ( SMC_IS_VENUS( m ) )
	{
		/* jumps into its BIOS that some games look at */
		static uint8_t const bios [32] = {
			0xFE, 0x60, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
			0xFF, 0x4C, 0xD9, 0x48, 0x4C, 0x18, 0x49, 0x4C, 0x23, 0x4F, 0x4C, 0x3F, 0x4F, 0x4C, 0x78, 0x4F
		};
		smc_state_t const* const s = &m->u.smc.s;
		if ( (addr & 0xF800) == 0x4800 )
			return bios [addr & 0x1F];
		if ( (addr & ~7u) == 0x4400 )
			return s->chr [addr & 7];
		if ( (addr & ~3u) == 0x4408 )
			return (s->prg [addr & 3] << 2 | (s->latch & 3)) & 0xFF;
		switch ( addr )
		{
		case 0x440C:
		case 0x440D:
			CPU_IRQ_SYNC( m, &m->u.smc )
			return s->irq_count >> ((addr & 1) ? 0 : 8) & 0xFF;
		case 0x4411: return s->chr_mode;
		case 0x4415: return s->mode;
		case 0x4420: return s->chr [m->emu->ppu.st.vram_addr >> 10 & 7]; /* of the bank last read */
		}
		return -1;
	}
	if ( !SMC_IS_FFE( m ) )
		return -1;
	if ( addr == 0x4500 )
		return m->u.smc.s.chr_mode;
	return ((addr & 0xF000) == 0x5000) ? (int) m->emu->extra_ram [addr & 0xFFF] : -1;
}

/* Puts the program of a trainer in RAM, to run before the game */
static void smc_load_trainer( nes_mapper_t* m )
{
	int const type = (nes_cart_mapper_code( m->cart ) == 17) ? m->cart->submapper & 3 : 0;
	int entry      = 0x7003;
	m->start = 0;
	if ( !SMC_IS_FFE( m ) && !m->cart->trainer && m->cart->samples_size > 4 )
	{
		/* one that says where it goes and starts */
		uint8_t const* const in = m->cart->samples;
		int32_t const to  = in [0] | in [1] << 8;
		int32_t size      = m->cart->samples_size - 4;
		int32_t const at  = (to < 0x2000) ? to & 0x7FF : to & 0x1FFF;
		if ( to < 0x2000 )
			memcpy( &m->emu->cpu.low_mem [at], in + 4, (size_t) NES_MIN( size, 0x800 - at ) );
		else if ( to >= 0x6000 && to < 0x8000 )
			memcpy( &m->emu->sram [at], in + 4, (size_t) NES_MIN( size, 0x2000 - at ) );
		else
			return;
		entry = in [2] | in [3] << 8;
	}
	else if ( !m->cart->trainer )
	{
		return;
	}
	else
	if ( type )
		memcpy( &m->emu->extra_ram [0xC00 | type << 8], m->cart->trainer, nes_trainer_size - (type == 3) * 0x100 );
	else
		memcpy( &m->emu->sram [0x1000], m->cart->trainer, nes_trainer_size );
	
	if ( nes_cart_mapper_code( m->cart ) == 17 )
	{
		m->start = type ? 0x5C00 | type << 8 : 0x7000;
	}
	else
	{
		static uint8_t const call [6] = { 0x20, 0x03, 0x70, 0x6C, 0xFC, 0xFF }; /* jsr $7003, jmp ($FFFC) */
		memcpy( &m->emu->cpu.low_mem [0x500], call, sizeof call );
		m->emu->cpu.low_mem [0x501] = (uint8_t) entry;
		m->emu->cpu.low_mem [0x502] = (uint8_t) (entry >> 8);
		m->start = 0x500;
	}
}

static void smc_reset_state( nes_mapper_t* m )
{
	smc_state_t* const s    = &m->u.smc.s;
	nes_cart_t const* const cart = m->cart;
	nes_core_t* const core  = m->emu;
	int const is_super      = nes_cart_mapper_code( cart ) == 17;
	int const latch_mode    = is_super ? 1 : (nes_cart_mapper_code( cart ) == 8) ? 4 : (int) (cart->submapper & 7);
	int const vertical      = nes_cart_mirroring( cart ) & 1;
	int32_t const loaded    = NES_MIN( cart->chr_loaded_size, core->ppu.chr_size );
	int i;
	
	s->mode     = (uint8_t) (latch_mode << 5 | (vertical ? 0x01 : 0x11) | 2);
	s->prg_mode = is_super ? 0x00 : 0x03;
	s->chr_mode = is_super ? 0x47 : 0x42;
	for ( i = 0; i < 4; i++ )
		s->prg [i] = (uint8_t) (SMC_IS_FFE( m ) ? cart->prg_size / 0x2000 - 4 + i : 0x1C + i);
	for ( i = 0; i < 12; i++ )
		s->chr [i] = (uint8_t) (i & 7);
	if ( !SMC_IS_FFE( m ) )
	{
		s->chr_mode = 3;
		memset( s->chr + 8, 0, 4 );
		if ( SMC_IS_VENUS( m ) )
			s->irq_count = 0xFFFF;
	}
	m->u.smc.last_time = 0;
	memset( core->ppu.mmc24_latched, 0, sizeof core->ppu.mmc24_latched );
	
	/* all of it is put there again */
	core->extra_ram_size = SMC_IS_FFE( m ) ? 0x1000 : 0;
	memset( core->extra_ram, 0, 0x1000 );
	ENABLE_SRAM( m, 1, 0 );
	memset( core->sram, 0, nes_core_sram_size );
	memcpy( core->ppu.chr_data, cart->chr, (size_t) loaded );
	if ( loaded == 0x2000 && SMC_IS_FFE( m ) ) /* modes differ in which of these they show */
		for ( i = 1; i < 4; i++ )
			memcpy( core->ppu.chr_data + i * 0x2000, cart->chr, 0x2000 );
	
	/* some have their NMI vector here, at a jump to the one of the game */
	core->extra_ram [0x32] = 0x4C;
	memcpy( &core->extra_ram [0x33], cart->prg + cart->prg_size - 6, 2 );
	
	smc_load_trainer( m );
	nes_apu_write_register( &core->apu, 0, 0x4017, 0x40 );
	
	INTERCEPT_WRITES( m, 0x4000, 0x0800 );
	INTERCEPT_READS( m, 0x4000, 0x1000 );
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
	core->ppu.chr_rom_written = smc_chr_written;
}

static void smc_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.smc.s, sizeof m->u.smc.s );
	STATE_OUT_LE16( out, smc_state_t, irq_count );
	STATE_OUT_LE16( out, smc_state_t, disk_count );
}

static void smc_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.smc.s.irq_count );
	STATE_IN_LE16( m->u.smc.s.disk_count );
	if ( m->u.smc.s.disk_count > smc_disk_period )
		m->u.smc.s.disk_count = smc_disk_period;
	m->u.smc.last_time = 0;
}

static void smc_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.smc.s, sizeof m->u.smc.s );
	m->reset_state       = smc_reset_state;
	m->apply_mapping     = smc_apply_mapping;
	m->write             = smc_write;
	m->write_intercepted = smc_write_intercepted;
	m->read              = smc_read;
	m->run_until         = smc_run_until;
	m->next_irq          = smc_next_irq;
	m->end_frame         = smc_end_frame;
	m->save_state        = smc_save_state;
	m->state_loaded      = smc_state_loaded;
}

/* 96, which has a drawing tablet. The first half of CHR is one of four banks, by
the quarter of the nametable that the PPU last read from, or that $2006 was set
to. The other half is the last of them. */

static void mapper096_apply_mapping( nes_mapper_t* m )
{
	int const outer = m->u.m096.bank & 4;
	set_prg_bank( m, 0x8000, bank_32k, m->u.m096.bank & 3 );
	set_chr_bank( m, 0x0000, bank_4k, outer | (m->u.m096.quarter & 3) );
	set_chr_bank( m, 0x1000, bank_4k, outer | 3 );
	set_tiles_by_row( m, nes_ppu_quarters_select_chr );
	mirror_vert( m );
}

static void mapper096_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	m->u.m096.bank = (uint8_t) data;
	mapper096_apply_mapping( m );
}

static void mapper096_vram_addressed( nes_core_t* core, int addr, int last )
{
	nes_mapper_t* const m = &core->mapper;
	(void) last;
	if ( (addr & 0x3000) == 0x2000 && m->u.m096.quarter != (addr >> 8 & 3) )
	{
		m->u.m096.quarter = (uint8_t) (addr >> 8 & 3);
		mapper096_apply_mapping( m );
	}
}

/* 514 and 518, keyboards: the first 4K of CHR RAM become those with the number of
the page that a nametable was last read from, so each has tiles of its own */

enum { keyboard_prg, keyboard_control, keyboard_page };
enum { keyboard_horiz = 1, keyboard_split = 2, keyboard_32k = 4 };

static int keyboard_mode( nes_mapper_t const* m )
{
	int const latch = m->u.regs [keyboard_prg];
	if ( nes_cart_mapper_code( m->cart ) == 518 )
		return m->u.regs [keyboard_control];
	return keyboard_32k | (latch >> 6 & keyboard_split) | (latch >> 6 & keyboard_horiz);
}

static void keyboard_apply_mapping( nes_mapper_t* m )
{
	int const mode  = keyboard_mode( m );
	int const split = mode & keyboard_split;
	int const bank  = m->u.regs [keyboard_prg];
	ENABLE_SRAM( m, 1, 0 );
	if ( mode & keyboard_32k )
	{
		set_prg_bank( m, 0x8000, bank_32k, bank );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, bank );
		set_prg_bank( m, 0xC000, bank_16k, 0 );
	}
	set_chr_bank( m, 0x0000, bank_4k, split ? m->u.regs [keyboard_page] & 1 : 0 );
	set_chr_bank( m, 0x1000, bank_4k, 1 );
	set_tiles_by_row( m, split ? nes_ppu_nametable_selects_chr : 0 );
	MIRROR_HV( m, mode & keyboard_horiz )
}

/* Addresses of attributes don't count */
static void keyboard_vram_addressed( nes_core_t* core, int addr, int last )
{
	nes_mapper_t* const m = &core->mapper;
	uint8_t* const page   = &m->u.regs [keyboard_page];
	int const line        = 10 + (keyboard_mode( m ) & keyboard_horiz);
	int const before      = *page;
	if ( last & 0x2000 ) /* $2007 has gone on to there */
		*page = last >> line & 1;
	if ( (addr & 0x2000) && (addr & 0x3C0) < 0x3C0 )
		*page = addr >> line & 1;
	if ( *page != before )
		keyboard_apply_mapping( m );
}

static void keyboard_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	(void) addr;
	if ( nes_cart_mapper_code( m->cart ) == 518 )
		return;
	m->u.regs [keyboard_prg] = (uint8_t) data;
	keyboard_apply_mapping( m );
}

static int keyboard_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	if ( !(addr & 0x500) )
	{
		m->u.regs [addr >> 9 & 1] = (uint8_t) data;
		keyboard_apply_mapping( m );
	}
	return 1;
}

/* a floppy drive and a speech chip, which aren't here */
static int keyboard_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) m;
	(void) time;
	switch ( addr & 0xF700 )
	{
	case 0x5300: return 0x8F;
	case 0x5600: return 0x00;
	}
	return -1;
}

static void keyboard_reset_state( nes_mapper_t* m )
{
	m->emu->ppu.vram_addressed = keyboard_vram_addressed;
	if ( nes_cart_mapper_code( m->cart ) == 518 )
	{
		INTERCEPT_WRITES( m, 0x5000, 0x1000 );
		INTERCEPT_READS( m, 0x5000, 0x1000 );
	}
}

static void keyboard_init( nes_mapper_t* m )
{
	regs_board_init( m, 3, keyboard_apply_mapping, keyboard_write );
	m->reset_state       = keyboard_reset_state;
	m->write_intercepted = keyboard_write_intercepted;
	m->read              = keyboard_read;
}

/* The tablet gives 18 bits: 8 each for where the pen is, whether it touches, and
whether it's pressed. It puts them on $4017, inverted, one for each time that
bit 1 of $4016 rises. */
static int mapper096_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	enum { ready = 0x04, bit_is_0 = 0x08 };
	m096_state_t* const s    = &m->u.m096;
	uint8_t const* const pen = m->emu->tablet;
	uint8_t* const line      = &m->emu->port_lines [1];
	(void) time;
	if ( addr != 0x4016 )
		return 0;
	if ( !(data & 1) )
	{
		s->bits [0] = pen [0];
		s->bits [1] = pen [1];
		s->bits [2] = pen [2];
		s->next = 0;
		*line   = 0;
	}
	else if ( !(data & 2) )
	{
		*line = ready;
	}
	else
	{
		int const current = (s->control & 2) ? s->next - 1 : s->next;
		int bit = 0;
		if ( current >= 0 && current < 18 )
			bit = s->bits [current >> 3] << (current & 7) & 0x80;
		*line   = bit ? 0 : bit_is_0;
		s->next = (uint8_t) NES_MIN( current + 1, 19 );
	}
	s->control = (uint8_t) data;
	return 0; /* the pads are there as well */
}

static void mapper096_reset_state( nes_mapper_t* m )
{
	m->emu->ppu.vram_addressed = mapper096_vram_addressed;
	INTERCEPT_WRITES( m, 0x4000, 0x0800 );
}

static void mapper096_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.m096, sizeof m->u.m096 );
	m->reset_state       = mapper096_reset_state;
	m->apply_mapping     = mapper096_apply_mapping;
	m->write             = mapper096_write;
	m->write_intercepted = mapper096_write_intercepted;
}

/* Irem H3001 (65) */

static void h3001_apply_mapping( nes_mapper_t* m )
{
	h3001_state_t const* const s = &m->u.h3001.s;
	int i;
	set_prg_bank( m, 0x8000, bank_8k, (s->layout & 0x80) ? ~1 : s->prg [0] );
	set_prg_bank( m, 0xA000, bank_8k, s->prg [1] );
	set_prg_bank( m, 0xC000, bank_8k, (s->layout & 0x80) ? s->prg [0] : ~1 );
	set_prg_bank( m, 0xE000, bank_8k, ~0 );
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, s->chr [i] );
	switch ( s->mirroring >> 6 )
	{
	case 0:  mirror_vert( m );      break;
	case 2:  mirror_horiz( m );     break;
	default: mirror_single( m, 0 ); break;
	}
}

static void h3001_run_until( nes_mapper_t* m, nes_time_t time )
{
	h3001_mapper_t* const h = &m->u.h3001;
	int32_t const elapsed = time - h->last_time;
	h->last_time = time;
	if ( h->s.irq_enabled && h->s.irq_count )
	{
		if ( elapsed >= h->s.irq_count )
		{
			h->s.irq_count = 0; /* stops there */
			h->s.irq_pending = 1;
		}
		else
			h->s.irq_count = (uint16_t) (h->s.irq_count - elapsed);
	}
}

static nes_time_t h3001_next_irq( nes_mapper_t* m, nes_time_t present )
{
	h3001_mapper_t const* const h = &m->u.h3001;
	(void) present;
	if ( h->s.irq_pending )
		return 0;
	if ( h->s.irq_enabled && h->s.irq_count )
		return h->last_time + h->s.irq_count;
	return NO_IRQ;
}

static void h3001_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.h3001 )
	m->u.h3001.last_time -= time;
}

static void h3001_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	h3001_state_t* const s = &m->u.h3001.s;
	switch ( addr & 0xF000 )
	{
	case 0x8000: s->prg [0] = (uint8_t) data; break;
	case 0xA000: s->prg [1] = (uint8_t) data; break;
	case 0xB000: s->chr [addr & 7] = (uint8_t) data; break;
	case 0x9000:
		switch ( addr & 7 )
		{
		case 0: s->layout = (uint8_t) data; break;
		case 1: s->mirroring = (uint8_t) data; break;
		case 5: s->irq_latch = (uint16_t) ((s->irq_latch & 0x00FF) | data << 8); return;
		case 6: s->irq_latch = (uint16_t) ((s->irq_latch & 0xFF00) | data); return;
		case 3: case 4:
			CPU_IRQ_SYNC( m, &m->u.h3001 )
			if ( addr & 4 )
				s->irq_count = s->irq_latch;
			else
				s->irq_enabled = data >> 7 & 1;
			s->irq_pending = 0;
			IRQ_CHANGED( m );
			return;
		default: return;
		}
		break;
	default: return;
	}
	h3001_apply_mapping( m );
}

static void h3001_reset_state( nes_mapper_t* m )
{
	m->u.h3001.s.prg [1] = 1;
	m->u.h3001.last_time = 0;
}

static void h3001_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.h3001.s, sizeof m->u.h3001.s );
	STATE_OUT_LE16( out, h3001_state_t, irq_latch );
	STATE_OUT_LE16( out, h3001_state_t, irq_count );
}

static void h3001_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.h3001.s.irq_latch );
	STATE_IN_LE16( m->u.h3001.s.irq_count );
	m->u.h3001.last_time = 0;
}

static void mapper065_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.h3001.s, sizeof m->u.h3001.s );
	m->reset_state   = h3001_reset_state;
	m->apply_mapping = h3001_apply_mapping;
	m->write         = h3001_write;
	m->next_irq      = h3001_next_irq;
	m->run_until     = h3001_run_until;
	m->end_frame     = h3001_end_frame;
	m->save_state    = h3001_save_state;
	m->state_loaded  = h3001_state_loaded;
}

/* Sunsoft-3 (67) */

static void sunsoft3_apply_mapping( nes_mapper_t* m )
{
	sunsoft3_state_t const* const s = &m->u.sunsoft3.s;
	int i;
	set_prg_bank( m, 0x8000, bank_16k, s->prg );
	set_prg_bank( m, 0xC000, bank_16k, last_bank );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, i * 0x800, bank_2k, s->chr [i] );
	switch ( s->mirroring & 3 )
	{
	case 0: mirror_vert( m );      break;
	case 1: mirror_horiz( m );     break;
	case 2: mirror_single( m, 0 ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static void sunsoft3_run_until( nes_mapper_t* m, nes_time_t time )
{
	sunsoft3_mapper_t* const h = &m->u.sunsoft3;
	int32_t const elapsed = time - h->last_time;
	h->last_time = time;
	if ( h->s.irq_enabled )
	{
		if ( elapsed > h->s.irq_count )
		{
			h->s.irq_count = 0xFFFF;
			h->s.irq_enabled = 0; /* pauses itself */
			h->s.irq_pending = 1;
		}
		else
			h->s.irq_count = (uint16_t) (h->s.irq_count - elapsed);
	}
}

static nes_time_t sunsoft3_next_irq( nes_mapper_t* m, nes_time_t present )
{
	sunsoft3_mapper_t const* const h = &m->u.sunsoft3;
	(void) present;
	if ( h->s.irq_pending )
		return 0;
	if ( h->s.irq_enabled )
		return h->last_time + h->s.irq_count + 1;
	return NO_IRQ;
}

static void sunsoft3_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.sunsoft3 )
	m->u.sunsoft3.last_time -= time;
}

static void sunsoft3_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	sunsoft3_state_t* const s = &m->u.sunsoft3.s;
	
	if ( !(addr & 0x0800) )
	{
		if ( addr < 0xC000 )
		{
			s->irq_pending = 0;
			IRQ_CHANGED( m );
		}
		return;
	}
	
	switch ( addr & 0xF800 )
	{
	case 0x8800: case 0x9800: case 0xA800: case 0xB800:
		s->chr [addr >> 12 & 3] = (uint8_t) data;
		break;
	case 0xE800: s->mirroring = (uint8_t) data; break;
	case 0xF800: s->prg = data & 0x0F; break;
	case 0xC800:
		CPU_IRQ_SYNC( m, &m->u.sunsoft3 )
		if ( s->toggle )
			s->irq_count = (uint16_t) ((s->irq_count & 0xFF00) | data);
		else
			s->irq_count = (uint16_t) ((s->irq_count & 0x00FF) | data << 8);
		s->toggle = !s->toggle;
		IRQ_CHANGED( m );
		return;
	case 0xD800:
		CPU_IRQ_SYNC( m, &m->u.sunsoft3 )
		s->toggle = 0;
		s->irq_enabled = data >> 4 & 1;
		IRQ_CHANGED( m );
		return;
	}
	sunsoft3_apply_mapping( m );
}

static void sunsoft3_reset_state( nes_mapper_t* m )
{
	m->u.sunsoft3.last_time = 0;
}

static void sunsoft3_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.sunsoft3.s, sizeof m->u.sunsoft3.s );
	STATE_OUT_LE16( out, sunsoft3_state_t, irq_count );
}

static void sunsoft3_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.sunsoft3.s.irq_count );
	m->u.sunsoft3.last_time = 0;
}

static void mapper067_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.sunsoft3.s, sizeof m->u.sunsoft3.s );
	m->reset_state   = sunsoft3_reset_state;
	m->apply_mapping = sunsoft3_apply_mapping;
	m->write         = sunsoft3_write;
	m->next_irq      = sunsoft3_next_irq;
	m->run_until     = sunsoft3_run_until;
	m->end_frame     = sunsoft3_end_frame;
	m->save_state    = sunsoft3_save_state;
	m->state_loaded  = sunsoft3_state_loaded;
}

/* Jaleco SS88006 (18). The sampled sound of some of the cartridges isn't
emulated. */

/* Bits of the counter that count */
#define SS88006_IRQ_MASK( s ) \
	(((s)->irq_control & 8) ? 0x000F : ((s)->irq_control & 4) ? 0x00FF : \
	((s)->irq_control & 2) ? 0x0FFF : 0xFFFF)

static void ss88006_apply_mapping( nes_mapper_t* m )
{
	ss88006_state_t const* const s = &m->u.ss88006.s;
	int i;
	ENABLE_SRAM( m, s->ram & 1, !(s->ram & 2) );
	for ( i = 0; i < 3; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, s->prg [i] );
	set_prg_bank( m, 0xE000, bank_8k, ~0 );
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, s->chr [i] );
	switch ( s->mirroring & 3 )
	{
	case 0: mirror_horiz( m );     break;
	case 1: mirror_vert( m );      break;
	case 2: mirror_single( m, 0 ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static void ss88006_run_until( nes_mapper_t* m, nes_time_t time )
{
	ss88006_mapper_t* const h = &m->u.ss88006;
	int32_t const elapsed = time - h->last_time;
	h->last_time = time;
	if ( h->s.irq_control & 1 )
	{
		int const mask = SS88006_IRQ_MASK( &h->s );
		int const count = h->s.irq_count & mask;
		if ( elapsed > count )
			h->s.irq_pending = 1;
		h->s.irq_count = (uint16_t) ((h->s.irq_count & ~mask) | ((count - elapsed) & mask));
	}
}

static nes_time_t ss88006_next_irq( nes_mapper_t* m, nes_time_t present )
{
	ss88006_mapper_t const* const h = &m->u.ss88006;
	(void) present;
	if ( h->s.irq_pending )
		return 0;
	if ( h->s.irq_control & 1 )
		return h->last_time + (h->s.irq_count & SS88006_IRQ_MASK( &h->s )) + 1;
	return NO_IRQ;
}

static void ss88006_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.ss88006 )
	m->u.ss88006.last_time -= time;
}

static void ss88006_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	ss88006_state_t* const s = &m->u.ss88006.s;
	int const shift = (addr & 1) * 4;
	int const nybble = (data & 0x0F) << shift;
	int const kept = 0xF0 >> shift;
	int const reg = (int) (addr >> 11 & 0x0E) | (int) (addr >> 1 & 1); /* pairs from $8000 */
	
	if ( reg < 3 )
	{
		s->prg [reg] = (uint8_t) ((s->prg [reg] & kept) | nybble);
	}
	else if ( reg == 3 )
	{
		if ( addr & 1 )
			return;
		s->ram = data & 3;
	}
	else if ( reg < 12 )
	{
		s->chr [reg - 4] = (uint8_t) ((s->chr [reg - 4] & kept) | nybble);
	}
	else if ( reg < 14 )
	{
		int const n = (addr & 3) * 4;
		s->irq_latch = (uint16_t) ((s->irq_latch & ~(0x0F << n)) | (data & 0x0F) << n);
		return;
	}
	else if ( (addr & 3) < 2 )
	{
		CPU_IRQ_SYNC( m, &m->u.ss88006 )
		if ( addr & 1 )
			s->irq_control = data & 0x0F;
		else
			s->irq_count = s->irq_latch;
		s->irq_pending = 0;
		IRQ_CHANGED( m );
		return;
	}
	else if ( !(addr & 1) )
	{
		s->mirroring = data & 3;
	}
	else
	{
		return;
	}
	ss88006_apply_mapping( m );
}

static void ss88006_reset_state( nes_mapper_t* m )
{
	m->u.ss88006.s.prg [1] = 1;
	m->u.ss88006.s.prg [2] = 0xFE;
	m->u.ss88006.s.ram = 3;
	m->u.ss88006.last_time = 0;
}

static void ss88006_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.ss88006.s, sizeof m->u.ss88006.s );
	STATE_OUT_LE16( out, ss88006_state_t, irq_latch );
	STATE_OUT_LE16( out, ss88006_state_t, irq_count );
}

static void ss88006_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.ss88006.s.irq_latch );
	STATE_IN_LE16( m->u.ss88006.s.irq_count );
	m->u.ss88006.last_time = 0;
}

static void mapper018_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.ss88006.s, sizeof m->u.ss88006.s );
	m->reset_state   = ss88006_reset_state;
	m->apply_mapping = ss88006_apply_mapping;
	m->write         = ss88006_write;
	m->next_irq      = ss88006_next_irq;
	m->run_until     = ss88006_run_until;
	m->end_frame     = ss88006_end_frame;
	m->save_state    = ss88006_save_state;
	m->state_loaded  = ss88006_state_loaded;
}

/* Namco 175 and 340 (210). Only the 340 controls mirroring; NES 2.0 submapper
1 says that a cartridge has the 175. */

static void mapper210_apply_mapping( nes_mapper_t* m )
{
	namco340_state_t const* const s = &m->u.namco340;
	int i;
	ENABLE_SRAM( m, 1, 0 );
	for ( i = 0; i < 3; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, s->prg [i] & 0x3F );
	set_prg_bank( m, 0xE000, bank_8k, ~0 );
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, i * 0x400, bank_1k, s->chr [i] );
	if ( s->mirroring_set && m->cart->submapper != 1 )
	{
		switch ( s->prg [0] >> 6 )
		{
		case 0: mirror_single( m, 0 ); break;
		case 1: mirror_vert( m );      break;
		case 2: mirror_single( m, 1 ); break;
		case 3: mirror_horiz( m );     break;
		}
	}
}

static void mapper210_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	namco340_state_t* const s = &m->u.namco340;
	int const reg = (addr - 0x8000) >> 11;
	(void) time;
	if ( reg < 8 )
		s->chr [reg] = (uint8_t) data;
	else if ( reg >= 12 && reg < 15 )
	{
		s->prg [reg - 12] = (uint8_t) data;
		if ( reg == 12 )
			s->mirroring_set = 1;
	}
	else
		return;
	mapper210_apply_mapping( m );
}

static void mapper210_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.namco340, sizeof m->u.namco340 );
	m->apply_mapping = mapper210_apply_mapping;
	m->write         = mapper210_write;
}

/* Taito X1-005 (80): mapper 207 with a mirroring register. The 128 bytes of
RAM in the chip, which some cartridges keep powered, are part of the 8K. */

static void mapper080_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	mapper207_apply_mapping( m );
	MIRROR_HV( m, !m->u.x1005.nametable [0] )
}

static int mapper080_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	int const nametable = m->u.x1005.nametable [0];
	if ( addr < 0x7EF0 || addr > 0x7EFF )
		return 0;
	if ( (addr & 0x0E) == 6 )
	{
		m->u.x1005.nametable [0] = data & 1;
		MIRROR_HV( m, !(data & 1) )
		return 1;
	}
	mapper207_write_intercepted( m, time, addr, data );
	if ( (addr & 0x0F) < 2 )
	{
		m->u.x1005.nametable [0] = (uint8_t) nametable;
		m->u.x1005.nametable [1] = 0;
		MIRROR_HV( m, !nametable )
	}
	return 1;
}

static void mapper080_init( nes_mapper_t* m )
{
	mapper207_init( m );
	m->apply_mapping     = mapper080_apply_mapping;
	m->write_intercepted = mapper080_write_intercepted;
}

/* Serial EEPROM, 256 bytes (X24C02) or 128 (X24C01), kept in save RAM. The
smaller one takes its address in place of the device address. A write takes
no time here, and addresses aren't confined to a page of a few bytes. */

enum { eeprom_idle, eeprom_device, eeprom_address, eeprom_write_data, eeprom_read_data };

static void eeprom_write( eeprom_state_t* s, uint8_t* data, int size, int scl, int sda )
{
	int const old_scl = s->scl;
	int const old_sda = s->sda;
	s->scl = (uint8_t) scl;
	s->sda = (uint8_t) sda;
	
	if ( scl && old_scl )
	{
		if ( sda != old_sda ) /* start or stop */
		{
			s->mode = sda ? eeprom_idle : eeprom_device;
			s->bits = 0;
			s->shift = 0;
			s->out = 1;
		}
	}
	else if ( s->mode == eeprom_idle || scl == old_scl )
	{
	}
	else if ( scl )
	{
		/* bits 0 to 7, then the clock of the acknowledge */
		if ( s->bits < 8 && s->mode != eeprom_read_data )
			s->shift = (uint8_t) (s->shift << 1 | sda);
		s->bits++;
	}
	else
	{
		if ( s->bits == 8 )
		{
			int const byte = s->shift;
			s->out = 0; /* acknowledge */
			switch ( s->mode )
			{
			case eeprom_device:
				if ( size == 0x80 )
					s->address = (uint8_t) (byte >> 1);
				s->mode = (byte & 1) ? eeprom_read_data :
						(size == 0x80) ? eeprom_write_data : eeprom_address;
				break;
			
			case eeprom_address:
				s->address = (uint8_t) byte;
				s->mode = eeprom_write_data;
				break;
			
			case eeprom_write_data:
				data [s->address++ & (size - 1)] = (uint8_t) byte;
				break;
			
			default:
				s->out = 1; /* the reader acknowledges */
				break;
			}
			return;
		}
		
		if ( s->bits > 8 )
		{
			s->bits = 0;
			s->shift = 0;
			s->out = 1;
			if ( s->mode == eeprom_read_data )
				s->shift = data [s->address++ & (size - 1)];
		}
		
		if ( s->mode == eeprom_read_data )
		{
			s->out = s->shift >> 7;
			s->shift = (uint8_t) (s->shift << 1);
		}
	}
}

/* Bandai FCG and LZ93D50 (16, 153, 159). The first is at $6000 and writes to
its counter directly; the other is at $8000, writes to a latch, and has an
EEPROM (16, 159) or RAM and a second 256K of PRG (153). */

#define BANDAI_HAS_FCG( m ) \
	(nes_cart_mapper_code( (m)->cart ) == 16 && (m)->cart->submapper != 5)
#define BANDAI_HAS_LZ( m ) \
	(nes_cart_mapper_code( (m)->cart ) != 16 || (m)->cart->submapper != 4)

static void bandai_apply_mapping( nes_mapper_t* m )
{
	bandai_state_t const* const s = &m->u.bandai.s;
	if ( nes_cart_mapper_code( m->cart ) == 153 )
	{
		int const outer = (s->chr [0] & 1) << 4;
		ENABLE_SRAM( m, s->control >> 5 & 1, 0 );
		set_prg_bank( m, 0x8000, bank_16k, outer | (s->prg & 0x0F) );
		set_prg_bank( m, 0xC000, bank_16k, outer | 0x0F );
	}
	else
	{
		int i;
		set_prg_bank( m, 0x8000, bank_16k, s->prg & 0x0F );
		if ( nes_cart_mapper_code( m->cart ) != 157 ) /* CHR isn't banked there */
			for ( i = 0; i < 8; i++ )
				set_chr_bank( m, i * 0x400, bank_1k, s->chr [i] );
	}
	switch ( s->mirroring & 3 )
	{
	case 0: mirror_vert( m );      break;
	case 1: mirror_horiz( m );     break;
	case 2: mirror_single( m, 0 ); break;
	case 3: mirror_single( m, 1 ); break;
	}
}

static void bandai_run_until( nes_mapper_t* m, nes_time_t time )
{
	bandai_mapper_t* const h = &m->u.bandai;
	int32_t const elapsed = time - h->last_time;
	h->last_time = time;
	if ( h->s.irq_enabled )
	{
		if ( elapsed > h->s.irq_count )
			h->s.irq_pending = 1;
		h->s.irq_count = (uint16_t) (h->s.irq_count - elapsed);
	}
}

static nes_time_t bandai_next_irq( nes_mapper_t* m, nes_time_t present )
{
	bandai_mapper_t const* const h = &m->u.bandai;
	(void) present;
	if ( h->s.irq_pending )
		return 0;
	if ( h->s.irq_enabled )
		return h->last_time + h->s.irq_count + 1;
	return NO_IRQ;
}

static void bandai_end_frame( nes_mapper_t* m, nes_time_t time )
{
	CPU_IRQ_SYNC( m, &m->u.bandai )
	m->u.bandai.last_time -= time;
}

static void bandai_register( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	bandai_state_t* const s = &m->u.bandai.s;
	int const reg = addr & 0x0F;
	int const fcg = addr < 0x8000;
	
	if ( reg < 8 )
	{
		/* the outer PRG bank of 153 is in any of the first four */
		if ( nes_cart_mapper_code( m->cart ) != 153 )
			s->chr [reg] = (uint8_t) data;
		else if ( reg < 4 )
			s->chr [0] = (uint8_t) data;
		else
			return;
	}
	else switch ( reg )
	{
	case 0x08: s->prg = (uint8_t) data; break;
	case 0x09: s->mirroring = (uint8_t) data; break;
	
	case 0x0A:
		CPU_IRQ_SYNC( m, &m->u.bandai )
		s->irq_enabled = data & 1;
		s->irq_pending = 0;
		if ( !fcg )
			s->irq_count = s->irq_latch;
		IRQ_CHANGED( m );
		return;
	
	case 0x0B:
	case 0x0C: {
		uint16_t* const word = fcg ? &s->irq_count : &s->irq_latch;
		CPU_IRQ_SYNC( m, &m->u.bandai )
		if ( reg == 0x0B )
			*word = (uint16_t) ((*word & 0xFF00) | data);
		else
			*word = (uint16_t) ((*word & 0x00FF) | data << 8);
		if ( fcg )
			IRQ_CHANGED( m );
		return;
	}
	
	case 0x0D:
		if ( fcg )
			return;
		s->control = (uint8_t) data;
		if ( nes_cart_mapper_code( m->cart ) == 153 )
			break;
		eeprom_write( &s->eeprom, m->emu->sram, nes_cart_eeprom_size( m->cart ),
				data >> 5 & 1, data >> 6 & 1 );
		return;
	
	default:
		return;
	}
	bandai_apply_mapping( m );
}

static void bandai_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( BANDAI_HAS_LZ( m ) )
		bandai_register( m, time, addr, data );
}

static int bandai_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	bandai_register( m, time, addr, data );
	return 1;
}

static int bandai_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	if ( addr < 0x6000 || addr > 0x7FFF )
		return -1;
	return (int) (addr >> 8 & 0xEF) | m->u.bandai.s.eeprom.out << 4;
}

static void bandai_reset_state( nes_mapper_t* m )
{
	m->u.bandai.last_time = 0;
	if ( BANDAI_HAS_FCG( m ) )
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
	if ( nes_cart_eeprom_size( m->cart ) )
	{
		/* have it filled and saved, but not mapped */
		ENABLE_SRAM( m, 1, 0 );
		ENABLE_SRAM( m, 0, 0 );
		m->u.bandai.s.eeprom.out = 1;
		INTERCEPT_READS( m, 0x6000, 0x2000 );
	}
}

static void bandai_save_state( nes_mapper_t* m, uint8_t* out )
{
	memcpy( out, &m->u.bandai.s, sizeof m->u.bandai.s );
	STATE_OUT_LE16( out, bandai_state_t, irq_latch );
	STATE_OUT_LE16( out, bandai_state_t, irq_count );
}

static void bandai_state_loaded( nes_mapper_t* m )
{
	STATE_IN_LE16( m->u.bandai.s.irq_latch );
	STATE_IN_LE16( m->u.bandai.s.irq_count );
	m->u.bandai.s.eeprom.out &= 1;
	if ( nes_cart_eeprom_size( m->cart ) )
		ENABLE_SRAM( m, 0, 0 ); /* loading mapped it */
	m->u.bandai.last_time = 0;
}

static void bandai_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bandai.s, sizeof m->u.bandai.s );
	m->reset_state   = bandai_reset_state;
	m->apply_mapping = bandai_apply_mapping;
	m->write         = bandai_write;
	m->next_irq      = bandai_next_irq;
	m->run_until     = bandai_run_until;
	m->end_frame     = bandai_end_frame;
	m->save_state    = bandai_save_state;
	m->state_loaded  = bandai_state_loaded;
	if ( nes_cart_eeprom_size( m->cart ) )
		m->read = bandai_read;
	if ( BANDAI_HAS_FCG( m ) )
		m->write_intercepted = bandai_write_intercepted;
}

/* 157, small cartridges that go in a barcode reader. That has an EEPROM of its
own for all of them, and one of them has another, with a clock from a line of
the CHR banks. Save RAM is as in FCEUmm: the second, then at $100 the first. */

typedef struct datach
{
	eeprom_state_t eeprom; /* the second */
	uint8_t elapsed [4];   /* cycles since the card was put in, low byte first */
	uint8_t length;        /* of the code, in bars and gaps as wide as the narrowest */
	uint8_t bars [24];     /* a bit for each, 1 for a bar */
} datach_t;

/* It's in a part of extra_ram, for states */
#define DATACH( m ) ((datach_t*) (m)->emu->extra_ram)
enum { datach_size = sizeof (datach_t) };
enum { datach_bar_time = 1000 };

static int32_t datach_elapsed( datach_t const* d )
{
	return retro_get_unaligned_32le( d->elapsed ) & 0x7FFFFFFF;
}

static int datach_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	datach_t const* const d = DATACH( m );
	int32_t const bar = (datach_elapsed( d ) + time) / datach_bar_time;
	int light = 0; /* there is no card */
	if ( addr < 0x6000 || addr > 0x7FFF )
		return -1;
	if ( bar < d->length )
		light = ~d->bars [bar >> 3] >> (bar & 7) & 1;
	return (int) (addr >> 8 & 0xE7) | light << 3 | (m->u.bandai.s.eeprom.out & d->eeprom.out) << 4;
}

static void datach_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	bandai_state_t* const s = &m->u.bandai.s;
	datach_t* const d       = DATACH( m );
	int const reg = addr & 0x0F;
	if ( reg < 4 )
	{
		s->chr [0] = (uint8_t) data;
	}
	else if ( reg == 0x0D )
	{
		s->control = (uint8_t) data;
		eeprom_write( &s->eeprom, m->emu->sram + 0x100, 0x100, data >> 5 & 1, data >> 6 & 1 );
	}
	else
	{
		if ( reg >= 8 )
			bandai_register( m, time, addr, data );
		return;
	}
	if ( m->cart->submapper != nes_datach_one_eeprom )
		eeprom_write( &d->eeprom, m->emu->sram, 0x80, s->chr [0] >> 3 & 1, s->control >> 6 & 1 );
}

static void datach_end_frame( nes_mapper_t* m, nes_time_t time )
{
	datach_t* const d = DATACH( m );
	bandai_end_frame( m, time );
	if ( d->length )
	{
		int32_t const elapsed = datach_elapsed( d ) + time;
		retro_set_unaligned_32le( d->elapsed, (uint32_t) elapsed );
		if ( elapsed >= 0x100 * datach_bar_time )
			d->length = 0;
	}
}

static void datach_reset_state( nes_mapper_t* m )
{
	m->emu->extra_ram_size = datach_size;
	memset( m->emu->extra_ram, 0, datach_size );
	DATACH( m )->eeprom.out = 1;
	bandai_reset_state( m );
}

static void datach_state_loaded( nes_mapper_t* m )
{
	datach_t* const d = DATACH( m );
	bandai_state_loaded( m );
	d->eeprom.out &= 1;
	if ( d->length > sizeof d->bars * 8 )
		d->length = 0;
}

static void datach_init( nes_mapper_t* m )
{
	bandai_init( m );
	m->reset_state  = datach_reset_state;
	m->write        = datach_write;
	m->read         = datach_read;
	m->end_frame    = datach_end_frame;
	m->state_loaded = datach_state_loaded;
}

static void add_bars( datach_t* d, unsigned bars, int count )
{
	while ( count-- )
	{
		d->bars [d->length >> 3] |= (bars >> count & 1) << (d->length & 7);
		d->length++;
	}
}

int nes_mapper_scan_barcode( nes_mapper_t* m, char const* digits )
{
	/* seven narrow bars or gaps for each digit, in the left half; the right one
	has them inverted, and a variant of the left one has that backwards */
	static uint8_t const codes [10] = { 0x0D, 0x19, 0x13, 0x3D, 0x23, 0x31, 0x2F, 0x3B, 0x37, 0x0B };
	static uint8_t const variants [10] = { 0x00, 0x0B, 0x0D, 0x0E, 0x13, 0x19, 0x1C, 0x15, 0x16, 0x1A };
	enum { quiet = 32 }; /* before and after it */
	datach_t* const d = DATACH( m );
	int const given = (int) strlen( digits );
	int const count = (given > 8) ? 13 : 8;
	int const half  = count / 2;
	int const left  = count - half * 2; /* 1 if the first digit is in the variants */
	uint8_t code [13];
	int sum = 0;
	int i, variant;
	
	if ( nes_cart_mapper_code( m->cart ) != 157 || (given != count && given != count - 1) )
		return 0;
	for ( i = 0; i < given; i++ )
	{
		if ( digits [i] < '0' || digits [i] > '9' )
			return 0;
		code [i] = (uint8_t) (digits [i] - '0');
	}
	if ( given < count ) /* the last one is a check, by 3 and 1 in turns from it */
	{
		for ( i = 0; i < given; i++ )
			sum += code [i] * (((given - i) & 1) ? 3 : 1);
		code [given] = (uint8_t) ((10 - sum % 10) % 10);
	}
	
	memset( d->elapsed, 0, sizeof d->elapsed );
	memset( d->bars, 0, sizeof d->bars );
	d->length = quiet;
	variant = left ? variants [code [0]] : 0;
	add_bars( d, 5, 3 );
	for ( i = 0; i < half; i++ )
	{
		int const bars = codes [code [left + i]];
		if ( variant >> (half - 1 - i) & 1 )
		{
			int bit;
			for ( bit = 0; bit < 7; bit++ )
				add_bars( d, ~bars >> bit & 1, 1 );
		}
		else
		{
			add_bars( d, bars, 7 );
		}
	}
	add_bars( d, 0x0A, 5 );
	for ( ; i < half * 2; i++ )
		add_bars( d, ~codes [code [left + i]] & 0x7F, 7 );
	add_bars( d, 5, 3 );
	d->length = (uint8_t) (d->length + quiet);
	return 1;
}

/* Tengen RAMBO-1 (64), and with nametables selected by the CHR banks (158).
Like an MMC3 with more banks, and a counter that can also be clocked by the
CPU, every four cycles. */

static void rambo1_apply_mapping( nes_mapper_t* m )
{
	rambo1_state_t const* const s = &m->u.rambo1.s;
	int const prg_xor = (s->select & 0x40) ? 0x4000 : 0;
	int const chr_xor = (s->select & 0x80) ? 4 : 0;
	uint8_t page_bank [8];
	int i;
	
	if ( s->select & 0x20 )
	{
		page_bank [0] = s->banks [0];
		page_bank [1] = s->banks [8];
		page_bank [2] = s->banks [1];
		page_bank [3] = s->banks [9];
	}
	else
	{
		for ( i = 0; i < 4; i++ )
			page_bank [i] = (uint8_t) ((s->banks [i >> 1] & ~1) | (i & 1));
	}
	memcpy( page_bank + 4, s->banks + 2, 4 );
	
	for ( i = 0; i < 8; i++ )
		set_chr_bank( m, (i ^ chr_xor) * 0x400, bank_1k, page_bank [i] );
	
	set_prg_bank( m, 0x8000 ^ prg_xor, bank_8k, s->banks [6] );
	set_prg_bank( m, 0xA000,           bank_8k, s->banks [7] );
	set_prg_bank( m, 0xC000 ^ prg_xor, bank_8k, s->banks [15] );
	set_prg_bank( m, 0xE000,           bank_8k, last_bank );
	
	if ( nes_cart_mapper_code( m->cart ) == 158 )
	{
		uint8_t const* const p = page_bank + chr_xor;
		mirror_manual( m, p [0] >> 7, p [1] >> 7, p [2] >> 7, p [3] >> 7 );
	}
	else if ( !(nes_cart_mirroring( m->cart ) & 8) )
	{
		if ( s->mirroring & 1 )
			mirror_horiz( m );
		else
			mirror_vert( m );
	}
}

/* Clocks until the counter gets to 0 */
static int rambo1_clocks_left( rambo1_state_t const* s )
{
	if ( s->irq_reload )
		return 1 + (s->irq_latch ? s->irq_latch | 1 : 0);
	return s->irq_count ? s->irq_count : 1 + s->irq_latch;
}

enum { rambo1_scanline_delay = 4 };
enum { rambo1_cycle_delay = 1 };

static void rambo1_clock( rambo1_mapper_t* h, nes_time_t irq_time )
{
	rambo1_state_t* const s = &h->s;
	if ( s->irq_reload )
		s->irq_count = s->irq_latch ? s->irq_latch | 1 : 0;
	else if ( !s->irq_count )
		s->irq_count = s->irq_latch;
	else
		s->irq_count--;
	s->irq_reload = 0;
	
	if ( !s->irq_count && s->irq_enabled && !s->irq_pending )
	{
		s->irq_pending = 1;
		h->irq_time = irq_time;
	}
}

static int rambo1_scanlines_clock( nes_mapper_t* m )
{
	/* see mmc3_run_until */
	int const ctrl = m->emu->ppu.st.w2000;
	return PPU_ENABLED( m ) && ((ctrl & 0x20) || (ctrl >> 3 & 1) != (ctrl >> 4 & 1));
}

static void rambo1_run_until( nes_mapper_t* m, nes_time_t end_time )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	int const clocked = !(h->s.irq_mode & 1) && rambo1_scanlines_clock( m );
	int32_t const end_dots = PPU_DOTS( m, end_time );
	
	while ( h->next_scanline < end_dots && h->next_scanline <= mmc3_last_scanline )
	{
		if ( clocked )
			rambo1_clock( h, DOTS_TIME( m, h->next_scanline ) + 1 + rambo1_scanline_delay );
		h->next_scanline += nes_ppu_scanline_len;
	}
	
	if ( h->s.irq_mode & 1 )
	{
		while ( h->last_time + 4 <= end_time )
		{
			h->last_time += 4;
			rambo1_clock( h, h->last_time + rambo1_cycle_delay );
		}
	}
	else if ( end_time > h->last_time )
	{
		h->last_time = end_time;
	}
}

static nes_time_t rambo1_next_irq( nes_mapper_t* m, nes_time_t present )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	int clocks;
	int32_t time;
	
	rambo1_run_until( m, present );
	
	if ( h->s.irq_pending )
		return h->irq_time;
	if ( !h->s.irq_enabled )
		return NO_IRQ;
	
	clocks = rambo1_clocks_left( &h->s );
	if ( h->s.irq_mode & 1 )
		return h->last_time + clocks * 4 + rambo1_cycle_delay;
	
	time = h->next_scanline + (clocks - 1) * nes_ppu_scanline_len;
	if ( !rambo1_scanlines_clock( m ) || time > mmc3_last_scanline )
		return NO_IRQ;
	return DOTS_TIME( m, time ) + 1 + rambo1_scanline_delay;
}

static void rambo1_a12_clocked( nes_mapper_t* m )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	if ( !(h->s.irq_mode & 1) )
	{
		rambo1_clock( h, nes_core_clock( m->emu ) + rambo1_scanline_delay );
		if ( h->s.irq_enabled )
			IRQ_CHANGED( m );
	}
}

static void rambo1_end_frame( nes_mapper_t* m, nes_time_t end_time )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	rambo1_run_until( m, end_time );
	h->next_scanline = mmc3_first_scanline;
	h->last_time -= end_time;
	h->irq_time = NES_MAX( h->irq_time - end_time, 0 );
}

static void rambo1_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	rambo1_state_t* const s = &h->s;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		s->select = (uint8_t) data;
		rambo1_apply_mapping( m );
		return;
	case 0x8001:
		s->banks [s->select & 0x0F] = (uint8_t) data;
		rambo1_apply_mapping( m );
		return;
	case 0xA000:
		s->mirroring = (uint8_t) data;
		rambo1_apply_mapping( m );
		return;
	case 0xA001:
		return;
	}
	
	rambo1_run_until( m, time );
	switch ( addr & 0xE001 )
	{
	case 0xC000:
		s->irq_latch = (uint8_t) data;
		break;
	case 0xC001:
		s->irq_mode = data & 1;
		s->irq_reload = 1;
		h->last_time = time;
		break;
	case 0xE000:
		s->irq_enabled = 0;
		s->irq_pending = 0;
		break;
	case 0xE001:
		s->irq_enabled = 1;
		break;
	}
	IRQ_CHANGED( m );
}

static void rambo1_state_loaded( nes_mapper_t* m )
{
	rambo1_mapper_t* const h = &m->u.rambo1;
	h->next_scanline = mmc3_first_scanline;
	h->last_time = 0;
	h->irq_time = 0;
}

static void rambo1_reset_state( nes_mapper_t* m )
{
	static uint8_t const banks [16] = { 0,2,4,5,6,7,0,1,1,3,0,0,0,0,0,0xFE };
	memcpy( m->u.rambo1.s.banks, banks, sizeof banks );
	m->u.rambo1.s.mirroring = !(nes_cart_mirroring( m->cart ) & 1);
	rambo1_state_loaded( m );
}

static void rambo1_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.rambo1.s, sizeof m->u.rambo1.s );
	m->reset_state   = rambo1_reset_state;
	m->apply_mapping = rambo1_apply_mapping;
	m->write         = rambo1_write;
	m->next_irq      = rambo1_next_irq;
	m->run_until     = rambo1_run_until;
	m->end_frame     = rambo1_end_frame;
	m->a12_clocked   = rambo1_a12_clocked;
	m->state_loaded  = rambo1_state_loaded;
}

/* Taito X1-017 (82, and 552 with the lines in their order). Its RAM is always enabled here, and its interrupt
counter, which no game is known to use, is missing. */

static void x1017_apply_mapping( nes_mapper_t* m )
{
	x1017_state_t const* const s = &m->u.x1017;
	int const chr_xor = (s->control & 2) ? 0x1000 : 0;
	int i;
	ENABLE_SRAM( m, 1, 0 );
	for ( i = 0; i < 2; i++ )
		set_chr_bank( m, (i * 0x800) ^ chr_xor, bank_2k, s->chr [i] >> 1 );
	for ( i = 0; i < 4; i++ )
		set_chr_bank( m, (0x1000 + i * 0x400) ^ chr_xor, bank_1k, s->chr [2 + i] );
	for ( i = 0; i < 3; i++ )
	{
		int const data = s->prg [i];
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (nes_cart_mapper_code( m->cart ) == 82) ? data >> 2 :
				(data >> 5 & 1) | (data >> 3 & 2) | (data >> 1 & 4) |
				(data << 1 & 8) | (data << 3 & 0x10) | (data << 5 & 0x20) );
	}
	set_prg_bank( m, 0xE000, bank_8k, last_bank );
	if ( s->control & 1 )
		mirror_vert( m );
	else
		mirror_horiz( m );
}

static int x1017_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	x1017_state_t* const s = &m->u.x1017;
	int const reg = addr & 0x0F;
	(void) time;
	if ( addr < 0x7EF0 || addr > 0x7EFF )
		return 0;
	if ( reg < 6 )
		s->chr [reg] = (uint8_t) data;
	else if ( reg == 6 )
		s->control = (uint8_t) data;
	else if ( reg >= 10 && reg < 13 )
		s->prg [reg - 10] = (uint8_t) data;
	else
		return 1;
	x1017_apply_mapping( m );
	return 1;
}

static void x1017_reset_state( nes_mapper_t* m )
{
	INTERCEPT_WRITES( m, 0x7EF0, 0x10 );
}

static void x1017_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.x1017, sizeof m->u.x1017 );
	m->reset_state       = x1017_reset_state;
	m->apply_mapping     = x1017_apply_mapping;
	m->write_intercepted = x1017_write_intercepted;
}

/* Multicarts and pirates with numbers above 255 that have a latch: a write to
$8000-$FFFF gives an address and data, which select everything. Some have one
or more registers below that as well, and jumpers, which stand for the number of
resets here: with each one, a menu can show other games. */

enum { nt_keep, nt_vert, nt_horiz, nt_zero, nt_one, nt_header, nt_mostly_zero, nt_four, nt_chr_ram };

typedef struct latch_map
{
	int low, high;      /* 16K of PRG at $8000 and $C000 */
	int chr;            /* 8K, or -1 for the RAM of a board that also has ROM */
	int nametables;
	int chr_locked;
	int open;           /* nothing is mapped as PRG; 2 if just from $C000 */
	int jumper_mask;    /* address lines that go to jumpers in place of PRG, */
	int jumpers;        /* and what these are at */
	int prg_6000;       /* 8K, or -1 */
	int prg_8k;         /* 8K four times, in place of the above, or -1 */
} latch_map_t;

#define PRG_32K( bank )         ((void) (map.low = (int) (bank) * 2, map.high = map.low + 1))
#define PRG_16K( bank )         ((void) (map.low = map.high = (bank)))
#define PRG_16K_16K( b1, b2 )   ((void) (map.low = (b1), map.high = (b2)))
#define HORIZ_IF( x )           (map.nametables = (x) ? nt_horiz : nt_vert)
#define ONE_IF( x )             (map.nametables = (x) ? nt_one : nt_zero)

static void latch_map_init( latch_map_t* map )
{
	memset( map, 0, sizeof *map );
	map->prg_6000 = -1;
	map->prg_8k   = -1;
}

static void latch_map_set( nes_mapper_t* m, latch_map_t const* map )
{
	int chr = map->chr;
	int i;
	if ( map->prg_8k >= 0 )
	{
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, map->prg_8k );
	}
	else
	{
		set_prg_bank( m, 0x8000, bank_16k, map->low );
		set_prg_bank( m, 0xC000, bank_16k, map->high );
	}
	if ( m->cart->chr_size > 0x2000 && chr >= 0 )
		chr %= m->cart->chr_size / 0x2000;
	set_chr_bank( m, 0, bank_8k, (chr < 0) ? m->cart->chr_size / 0x2000 : chr );
	protect_chr_ram( m, map->chr_locked );
	switch ( map->nametables )
	{
	case nt_vert:        mirror_vert( m ); break;
	case nt_horiz:       mirror_horiz( m ); break;
	case nt_zero:        mirror_single( m, 0 ); break;
	case nt_one:         mirror_single( m, 1 ); break;
	case nt_mostly_zero: mirror_manual( m, 0, 0, 0, 1 ); break;
	case nt_header:      MIRROR_HV( m, !(nes_cart_mirroring( m->cart ) & 1) ) break;
	}
	if ( map->prg_6000 >= 0 )
		set_prg_bank( m, 0x6000, bank_8k, map->prg_6000 );
}

/* What isn't PRG as it is, once that is mapped */
static void latch_map_finish( nes_mapper_t* m, latch_map_t const* map )
{
	if ( map->open == 2 )
	{
		uint8_t* const image = map_jumpers( m, 0, 0 );
		int i;
		for ( i = 0x40; i < 0x80; i++ )
			memset( image + i * 0x100, 0x80 + i, 0x100 );
	}
	else if ( map->open )
		map_open_bus( m );
	else if ( map->jumper_mask | map->jumpers )
		map_jumpers( m, map->jumper_mask, map->jumpers );
}

static void latch_board_apply_mapping( nes_mapper_t* m )
{
	latch_board_state_t const* const s = &m->u.latch_board.s;
	int const addr      = (s->addr [1] & 0x7F) << 8 | s->addr [0];
	int const data      = s->data;
	int const reg       = s->regs [0];
	int const jumpers   = s->resets;
	int const submapper = m->cart->submapper;
	int const prg_count = m->cart->prg_size / 0x4000;
	int prg = 0;
	latch_map_t map;
	latch_map_init( &map );
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 261:
		if ( addr & 0x40 )
			PRG_32K( addr >> 7 );
		else
			PRG_16K( (addr >> 6 & ~1) | (addr >> 5 & 1) );
		map.chr = addr & 0x0F;
		HORIZ_IF( addr & 0x10 );
		break;
	
	case 265:
		prg = (addr >> 3 & 0x60) | (addr >> 2 & 0x18) | (data & 7);
		if ( !(addr & 0x80) )
			PRG_16K_16K( prg, prg | 7 );
		else if ( prg )
			PRG_16K( prg );
		else
			PRG_32K( 0 );
		HORIZ_IF( addr & 2 );
		break;
	
	case 271:
		PRG_32K( data >> 4 );
		map.chr = data & 0x0F;
		HORIZ_IF( !(data & 0x20) );
		break;
	
	case 277:
		map.nametables = nt_header;
		if ( !(data & 8) )
			PRG_16K_16K( data, data | 7 );
		else
		{
			if ( data & 1 )
				PRG_16K( data );
			else
				PRG_32K( data >> 1 );
			HORIZ_IF( data & 0x10 );
		}
		break;
	
	case 285:
		if ( submapper == 1 )
		{
			prg = data >> 1 & ~7;
			if ( data & 0x40 )
				PRG_32K( prg >> 1 | (data >> 1 & 3) );
			else
				PRG_16K_16K( prg | (data & 7), prg | 7 );
			HORIZ_IF( data & 8 );
		}
		else
		{
			if ( data & 0x40 )
				PRG_32K( data >> 1 );
			else
				PRG_16K_16K( data, data | 7 );
			HORIZ_IF( data & 0x20 );
		}
		if ( data & 0x80 )
			ONE_IF( data & 0x20 );
		break;
	
	case 288:
		PRG_32K( addr >> 3 );
		map.chr = addr;
		HORIZ_IF( addr & 0x20 );
		if ( (addr & 0x120) && !(addr & 0x10) )
			map.jumpers = jumpers & 0x0F; /* or-ed with the address */
		break;
	
	case 290:
		prg = addr >> 10 & 0x1E;
		if ( addr & 0x80 )
			PRG_16K( prg | (addr >> 6 & 1) );
		else
			PRG_32K( prg >> 1 );
		map.chr = (addr >> 5 & 0x18) | (addr & 7);
		HORIZ_IF( addr & 0x400 );
		break;
	
	case 299:
		PRG_32K( data >> 4 & 7 );
		map.chr = (data >> 2 & 0x1C) | (data & 3);
		HORIZ_IF( !(data & 0x80) );
		break;
	
	case 300:
		PRG_16K( addr >> 2 & 7 );
		map.chr = addr >> 2 & 7;
		HORIZ_IF( addr & 1 );
		break;
	
	case 301:
		prg = (jumpers << 5 & 0x20) | (reg << 3 & 0x18);
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		HORIZ_IF( reg & 4 );
		break;
	
	case 336:
		PRG_16K_16K( data, data | 7 );
		HORIZ_IF( data & (submapper == 2 ? 8 : 0x20) );
		break;
	
	case 338:
		PRG_16K( addr & 0x0F );
		map.chr = addr & 0x0F;
		HORIZ_IF( !(addr & 8) );
		break;
	
	case 340:
		prg = (addr >> 2 & 0x20) | (addr & 0x1F);
		if ( addr & 0x20 )
		{
			PRG_32K( prg >> 1 );
			HORIZ_IF( addr & 4 );
		}
		else
		{
			PRG_16K_16K( prg, prg | 7 );
			HORIZ_IF( (submapper == 1) ? (addr & 0x18) == 0x10 : addr & 0x40 );
		}
		map.chr_locked = addr & 0x20;
		break;
	
	case 341:
		PRG_32K( addr >> 8 );
		map.chr = addr >> 8;
		HORIZ_IF( addr & (submapper == 1 ? 0x800 : 0x200) );
		break;
	
	case 343:
		if ( submapper == 0 && !(reg & 7) )
			PRG_32K( reg << 2 | (data & 3) );
		else
			PRG_16K_16K( reg << 3 | (data & 7), reg << 3 | 7 );
		HORIZ_IF( reg & 8 );
		break;
	
	case 349:
		prg = addr & 0x1F;
		if ( addr & 0x800 )
			PRG_16K_16K( prg | (addr >> 6 & addr & 1), (prg & 0x18) | 7 );
		else if ( addr & 0x40 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		HORIZ_IF( addr & 0x80 );
		break;
	
	case 363:
		PRG_16K_16K( addr << 3 | (data & 7), addr << 3 | 7 );
		HORIZ_IF( addr & 0x20 );
		break;
	
	case 378:
		if ( data & 0x20 )
		{
			prg = 0x10 | (data << 1 & 0x0E);
			PRG_16K_16K( prg | (data >> 3 & 1), prg | 7 );
			HORIZ_IF( data & 4 );
		}
		else
		{
			PRG_32K( data & 7 );
			ONE_IF( data & 0x10 );
		}
		break;
	
	case 379:
		PRG_32K( data & 3 );
		map.chr = data >> 2;
		break;
	
	case 381:
		prg = jumpers << 4 & 0x10;
		PRG_16K_16K( prg | (data << 1 & 0x0E) | (data >> 4 & 1), prg | 0x0F );
		break;
	
	case 385:
		PRG_16K( addr >> 1 & 7 );
		HORIZ_IF( addr & 1 );
		break;
	
	case 400:
		PRG_16K_16K( (s->regs [2] & ~7) | (data & 7), s->regs [3] | 7 );
		map.chr = data >> 5;
		HORIZ_IF( s->regs [3] & 0x20 );
		break;
	
	case 402:
		if ( addr & 0x40 )
			PRG_16K( addr & 0x1F );
		else
			PRG_32K( addr >> 1 & 0x1F );
		map.prg_6000 = reg - 1;
		HORIZ_IF( addr & 0x80 );
		break;
	
	case 409:
		PRG_16K_16K( addr & 0xFFF, -1 );
		break;
	
	case 415:
		PRG_32K( -1 );
		map.prg_6000 = data & 0x0F;
		HORIZ_IF( data & 0x10 );
		break;
	
	case 429:
		PRG_32K( data >> 2 );
		map.chr = (submapper != 2) ? data : (data & 3) | ((data & 0x0C) == 0x0C ? 4 : 0);
		break;
	
	case 435:
	case 449: {
		int const is_435 = (nes_cart_mapper_code( m->cart ) == 435);
		int const nrom   = addr & (is_435 ? 0x200 : 0x80);
		prg = (addr >> 2 & 0x1F) | (addr >> 3 & 0x20) | (addr >> 4 & 0x40);
		if ( !nrom )
			PRG_16K_16K( prg, prg | 7 );
		else if ( is_435 == (addr & 1) )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		HORIZ_IF( addr & 2 );
		if ( is_435 )
		{
			map.chr_locked = nrom;
			map.open       = !nrom && (addr & (submapper == 1 ? 1 : 0x400)) && (jumpers & 1);
			break;
		}
		map.chr        = data;
		map.chr_locked = nrom && submapper == 0;
		map.jumper_mask = (submapper == 0 && (addr & 0x200)) ? 0x0F : (submapper == 2 && (reg & 1)) ? 3 : 0;
		map.jumpers     = jumpers & map.jumper_mask;
		break;
	}
	
	case 438: {
		int const mask = (submapper == 1) ? prg_count - 9 : ~0;
		if ( submapper == 1 && (jumpers & 1) ) /* the UNROM game at the end, with RAM */
		{
			PRG_16K_16K( prg_count - 8 + (data & 7), -1 );
			map.chr        = -1;
			map.nametables = nt_vert;
			break;
		}
		if ( addr & 1 )
			PRG_32K( addr >> 2 & mask >> 1 );
		else
			PRG_16K( addr >> 1 & mask );
		map.chr  = data >> 1;
		map.open = submapper == 0 && (addr & 0x1A0) == 0x80 && (jumpers & 1);
		HORIZ_IF( data & 1 );
		break;
	}
	
	case 439:
		prg = reg >> 1 & ~7;
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		HORIZ_IF( data & 0x80 );
		break;
	
	case 453:
		if ( data & 0x40 )
		{
			PRG_32K( (data >> 3 & 0x18) | (data & 7) );
			ONE_IF( !(data & 0x10) );
		}
		else
		{
			prg = data >> 2 & 0x38;
			PRG_16K_16K( prg | (data & 7), prg | 7 );
			HORIZ_IF( data & 0x10 );
		}
		break;
	
	case 454:
		prg = (addr >> 3 & 0x20) | (addr >> 2 & 0x1F);
		if ( addr & 0x100 )
			PRG_16K_16K( (prg & ~(addr & 1) & ~7) | data, prg | 7 );
		else
			PRG_16K_16K( prg & ~(addr & 1), (prg | (addr & 1)) & ((addr & 0x80) ? ~0 : 0x20) );
		map.chr_locked = addr & 0x80;
		HORIZ_IF( addr & 2 );
		break;
	
	case 459:
		if ( addr & 4 )
			PRG_32K( addr >> 5 );
		else
			PRG_16K_16K( addr >> 4 & ~1, addr >> 4 | 7 );
		map.chr = ((addr & 3) | (addr >> 2 & 4) | (addr >> 4 & 8)) & ((addr & 8) ? 0x0F : 8);
		HORIZ_IF( addr & 0x100 );
		break;
	
	case 462:
		if ( reg & 0x40 )
		{
			PRG_32K( (reg >> 3 & ~7) | (data & 7) );
			ONE_IF( data & 0x10 );
		}
		else
		{
			prg = reg >> 2 & ~7;
			PRG_16K_16K( prg | (data & 7), prg | 7 );
			HORIZ_IF( !(reg & 0x10) );
		}
		break;
	
	case 464:
		if ( addr & 0x40 )
			PRG_32K( addr >> 8 );
		else
			PRG_16K( addr >> 7 );
		map.chr = addr & 0x1F;
		HORIZ_IF( addr & 0x20 );
		break;
	
	case 477:
		if ( data & 0x0E )
			PRG_16K_16K( -1, data );
		else
			PRG_32K( data >> 1 );
		map.chr = data;
		break;
	
	case 481:
		prg = data >> 4 & ~7;
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		break;
	
	case 482:
		if ( data & 0x80 )
			PRG_16K( data & 0x3F );
		else
			PRG_32K( data >> 1 & 0x1F );
		HORIZ_IF( data & 0x40 );
		break;
	
	case 485:
		if ( data & 0x20 )
			PRG_16K( reg << 5 | (data & 0x1F) );
		else
			PRG_32K( reg << 4 | (data >> 1 & 0x0F) );
		if ( data & 0x40 )
			map.nametables = (data & 0x80) ? nt_one : nt_vert;
		else
			map.nametables = (data & 0x80) ? nt_horiz : nt_zero;
		break;
	
	case 488:
		if ( addr & 4 )
			PRG_32K( addr );
		else
			PRG_16K( addr << 1 | (addr >> 4 & 1) );
		map.chr = addr;
		if ( addr & 0x100 )
		{
			map.jumper_mask = 0x0F;
			map.jumpers     = jumpers & 0x0F;
		}
		break;
	
	case 489: {
		static uint8_t const nametables [4] = { nt_mostly_zero, nt_vert, nt_horiz, nt_one };
		if ( (data & 0x1F) == 2 )
			PRG_32K( data >> 1 );
		else
			PRG_16K( data );
		map.chr        = data;
		map.nametables = nametables [data >> 6];
		break;
	}
	
	case 491:
		if ( addr & 8 )
			PRG_16K( addr );
		else
			PRG_32K( addr >> 1 );
		map.chr = data;
		HORIZ_IF( addr & 0x10 );
		break;
	
	case 492:
		if ( addr & 0x20 )
			PRG_32K( addr >> 4 );
		else
			PRG_16K( addr >> 3 );
		map.chr = (addr >> 1 & 3) | (addr >> 2 & 0x0C);
		HORIZ_IF( addr & 1 );
		break;
	
	case 494:
	case 628:
		prg = addr >> 2;
		if ( !(addr & (nes_cart_mapper_code( m->cart ) == 494 ? 0x100 : 0x200)) )
		{
			PRG_16K_16K( prg, prg | 7 );
			map.open = nes_cart_mapper_code( m->cart ) == 494 && (addr & jumpers & 1);
		}
		else if ( addr & 1 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		map.chr = (nes_cart_mapper_code( m->cart ) == 494) ? (addr >> 5 & 7) | (addr >> 1 & 8) :
				(addr >> 6 & 4) | (addr >> 5 & 3);
		HORIZ_IF( addr & 2 );
		break;
	
	case 500:
		PRG_16K_16K( reg << 3 | (data & 7), reg << 3 | 7 );
		HORIZ_IF( !(s->regs [1] & 1) );
		break;
	
	case 501:
		PRG_32K( (reg << 2) + (data & 7) );
		ONE_IF( data & 0x10 );
		break;
	
	case 502: {
		int const mode = s->regs [1];
		int const mask = (8 << (mode >> 4 & 3)) - 1;
		if ( mode & 6 )
			PRG_32K( (reg << 2) + (data & mask >> 1) );
		else
			PRG_16K_16K( (reg << 3) + (data & mask), (reg << 3) + mask );
		HORIZ_IF( !(mode & 1) );
		if ( mode & 2 )
			ONE_IF( data & 0x10 );
		break;
	}
	
	case 541:
		if ( addr & 2 )
			PRG_16K( addr >> 2 );
		else
			PRG_32K( addr >> 3 );
		HORIZ_IF( !(addr & 1) );
		break;
	
	case 549:
		PRG_32K( 2 );
		map.prg_6000 = addr >> 2 | (addr >> 3 & 4);
		break;
	
	case 564:
		PRG_32K( data );
		HORIZ_IF( data & 0x10 );
		if ( data & 0x20 )
			ONE_IF( data & 0x10 );
		break;
	
	case 573: {
		int const mask = (addr & 2) ? 0x0F : 7;
		prg = addr << 3 & 0x18 & ~mask;
		PRG_16K_16K( prg | (data & mask), prg | mask );
		map.open = (addr & 0x10) && prg_count > 8;
		break;
	}
	
	case 574:
		prg = addr >> 2;
		if ( addr & 0x40 )
			PRG_32K( (prg & ~7) | (data & 7) );
		else
			PRG_32K( (prg & ~3) | (((addr & 0x20) ? data : addr) & 3) );
		HORIZ_IF( data & 0x10 );
		if ( addr & 0x60 )
			ONE_IF( data & 0x10 );
		break;
	
	case 575:
		if ( (addr & 6) == 6 )
			PRG_32K( addr >> 1 );
		else
			PRG_16K( addr );
		map.chr = addr;
		HORIZ_IF( addr & 8 );
		break;
	
	case 576:
		if ( addr & 0x100 )
			PRG_16K( addr >> 4 );
		else
			PRG_32K( addr >> 5 );
		map.chr = addr;
		HORIZ_IF( addr & 0x200 );
		break;
	
	case 577:
		PRG_16K( addr );
		map.chr  = addr >> 1;
		map.open = addr & jumpers << 4 & 0x30;
		break;
	
	case 579:
		prg = addr >> 2 & 0x1F;
		if ( addr & 0x200 )
			PRG_16K_16K( prg, prg | 7 );
		else if ( addr & 1 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		map.chr_locked = addr & 0x80;
		HORIZ_IF( addr & 2 );
		break;
	
	case 580:
		if ( addr & 1 )
		{
			PRG_32K( addr >> 5 );
			map.chr = (addr >> 3 & ~3) | (addr >> 2 & 3);
		}
		else
		{
			PRG_16K( addr >> 4 );
			map.chr = (addr >> 3 & ~1) | (addr >> 2 & 1);
		}
		HORIZ_IF( addr & 2 );
		break;
	
	case 581:
		prg = (addr >> 1 & 0x20) | (addr & 0x1F);
		if ( addr & 0x20 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K_16K( prg, prg | 7 );
		map.chr_locked = addr & 0x20;
		HORIZ_IF( addr & 0x80 );
		break;
	
	case 583:
		prg = (addr & ~0x0F) | (addr << 3 & 8);
		if ( addr & 0x20 )
		{
			PRG_32K( (prg >> 1 & ~7) | (data & 7) );
			ONE_IF( data & 0x10 );
		}
		else
		{
			int const half = (addr & 0x18) == 0x18;
			int const mask = half ? 3 : 7;
			PRG_16K_16K( prg | (data & mask), prg | mask );
			HORIZ_IF( half );
		}
		break;
	
	case 585:
	case 624:
		if ( (addr & 1) == (nes_cart_mapper_code( m->cart ) == 585) )
			PRG_32K( addr >> 2 );
		else
			PRG_16K( addr >> 1 );
		map.chr = addr >> 1;
		HORIZ_IF( !(addr & 0x10) );
		if ( nes_cart_mapper_code( m->cart ) == 585 )
			map.open = addr & jumpers << 5 & 0x60;
		else if ( addr & 0x20 )
		{
			map.jumper_mask = 0x0F;
			map.jumpers     = jumpers & 0x0F;
		}
		break;
	
	case 586:
		if ( addr & 8 )
			PRG_16K( addr );
		else
			PRG_32K( addr >> 1 );
		map.chr = addr;
		HORIZ_IF( !(addr & 8) );
		break;
	
	case 589:
		if ( addr & 0x20 )
			PRG_16K_16K( (addr >> 1 & 8) | (data & 7), (addr >> 1 & 8) | 7 );
		else
			PRG_16K( 0x10 | (addr >> 1 & 7) );
		HORIZ_IF( addr & 1 );
		break;
	
	case 590:
		if ( data & 8 )
			PRG_32K( data >> 1 );
		else
			PRG_16K( data );
		map.chr = data;
		break;
	
	case 591:
		if ( (addr & 0x0C) == 0x0C )
			PRG_32K( addr >> 2 );
		else
			PRG_16K( addr >> 1 );
		map.chr = addr;
		HORIZ_IF( !(addr & 8) );
		break;
	
	case 592:
		if ( submapper == 1 )
			PRG_32K( data );
		else
			PRG_16K( data );
		map.chr = data;
		HORIZ_IF( data & 8 );
		break;
	
	case 599: {
		int const large = prg_count >= 32;
		int const cnrom = addr & 0x400;
		int const high  = !cnrom ? 0 : large ? 0x20 : 0x10;
		prg = high | (addr >> 2 & (cnrom ? 7 : large ? 0x1F : 0x0F));
		if ( !(addr & 0x80) )
			PRG_16K_16K( prg, high );
		else if ( addr & 1 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		map.chr  = cnrom ? (addr >> 6 & ~3) | (data & 3) : -1;
		map.open = large && (addr & 0x600) == 0x200 && (jumpers & 1);
		HORIZ_IF( addr & 2 );
		break;
	}
	
	case 603:
		PRG_16K( addr >> 2 );
		map.chr = addr;
		break;
	
	case 606:
		if ( reg & 0x80 )
		{
			PRG_32K( (reg >> 2 & 8) | (reg >> 4 & 4) | (data & 3) );
			ONE_IF( data & 0x10 );
		}
		else
		{
			prg = (reg >> 1 & 0x10) | (reg >> 3 & 8);
			PRG_16K_16K( prg | (data & 7), prg | 7 );
			HORIZ_IF( data & 0x10 );
		}
		break;
	
	case 607:
		if ( reg & 0x10 )
			PRG_16K_16K( (reg << 3 & ~7) | (data & 7), reg << 3 | 7 );
		else
			PRG_32K( (reg << 3 & 4) | (data >> 1 & 3) );
		map.open = reg & 0x0C;
		HORIZ_IF( reg & 0x20 );
		break;
	
	case 608:
		PRG_16K_16K( addr << 3 | (data & 7), addr << 3 | 7 );
		HORIZ_IF( !(addr & 4) );
		break;
	
	case 610:
		if ( reg & 0x10 )
			PRG_16K( reg << 1 );
		else
			PRG_32K( reg );
		map.chr = reg << 2 | (data & 3);
		HORIZ_IF( reg & 8 );
		break;
	
	case 611:
		if ( (addr & 0x0C) == 0x0C )
			PRG_32K( addr >> 3 );
		else
			PRG_16K( addr >> 2 );
		map.chr = (addr >> 1 & 4) | (addr & 3);
		break;
	
	case 612:
		PRG_16K_16K( jumpers << 3 | (data & 7), jumpers << 3 | 7 );
		break;
	
	case 619:
		if ( addr & 0x1000 )
			PRG_16K( addr >> 6 );
		else
			PRG_32K( addr >> 7 );
		map.chr = addr;
		HORIZ_IF( addr & 0x2000 );
		break;
	
	case 622:
		prg = (addr >> 2 & 8) | (addr & 7);
		if ( addr & 0x10 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		map.chr = prg;
		HORIZ_IF( addr & 8 );
		break;
	
	case 623:
		if ( reg & 8 )
			PRG_16K_16K( data & 0x0F, (data & 0x0F) | 7 );
		else
			PRG_32K( data >> 1 );
		break;
	
	case 625:
		prg = (data >> 1 & 0x40) | (addr << 5 & 0x20) | (data & 0x1F);
		if ( prg & 0x40 )
			prg ^= 0x20;
		if ( addr & 8 )
			PRG_16K_16K( prg, prg | 7 );
		else if ( data & 0x20 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		HORIZ_IF( !(data & 0x40) );
		break;
	
	case 626:
		if ( addr & 0x200 )
			PRG_32K( addr );
		else
			PRG_16K( addr << 1 | (addr >> 8 & 1) );
		HORIZ_IF( addr & 0x80 );
		break;
	
	case 627:
		if ( addr & 0x40 )
			PRG_32K( addr >> 3 );
		else
			PRG_16K( addr >> 2 );
		map.chr = (addr >> 1 & 0x1C) | (addr & 3);
		HORIZ_IF( addr & 0x80 );
		break;
	
	case 632:
		prg = addr >> 1 & ~7;
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		break;
	
	case 633: {
		int const mask = (data == 0x32) ? 3 : 7;
		prg = data >> 1 & ~mask;
		PRG_16K_16K( prg | (data & mask), prg | mask );
		HORIZ_IF( data & 0x20 );
		break;
	}
	
	case 634:
		if ( data & 0x80 )
			PRG_32K( data >> 4 );
		else
			PRG_16K( data >> 4 );
		map.chr = data;
		HORIZ_IF( data & 1 );
		break;
	
	case 636:
		PRG_32K( (data >> 1 & 0x0F) | (data >> 3 & 0x10) );
		break;
	
	case 639:
		PRG_32K( addr << 2 | (data >> 4 & 3) );
		map.chr = addr << 2 | (data & 3);
		HORIZ_IF( addr & 4 );
		break;
	}
	
	latch_map_set( m, &map );
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 381:
	case 435:
	case 459:
	case 464:
	case 481:
	case 627:
		ENABLE_SRAM( m, 1, 0 );
		break;
	
	case 482: /* all of PRG gives what the jumpers are at */
		if ( (addr & 3) == 3 )
			memset( map_prg_image( m ), jumpers & 7, 0x8000 );
		break;
	
	case 500:
	case 501:
	case 502:
		set_prg_bank( m, 0x7000, bank_4k, 0 );
		break;
	}
	
	latch_map_finish( m, &map );
}

static void latch_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t new_addr, int new_data )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	int const addr = s->addr [1] << 8 | s->addr [0];
	int const data = s->data;
	int const rom  = nes_cpu_get_code( &m->emu->cpu, new_addr ) [0];
	int locked = 0; /* address stays */
	(void) time;
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 265: locked = addr & 0x2000; break;
	case 277:
		if ( data & 0x20 )
			return;
		break;
	
	case 336:
		if ( m->cart->submapper == 1 )
			new_data = rom & (new_data | 8);
		break;
	
	case 341: locked = m->cart->submapper == 1 && (new_addr & 0xF0) != 0xA0; break;
	case 343: new_data &= rom; break;
	
	case 363:
		locked = (addr & 0x10) || !(new_addr & 0x10);
		new_data &= rom;
		break;
	
	case 400:
	case 541:
		if ( new_addr < 0xC000 )
			return;
		break;
	
	case 402: /* the bank at $6000 is kept */
		if ( (new_addr & 0x840) == 0x800 )
			s->regs [0] = (uint8_t) (((new_addr << 1 & 0x3F) | 3) + 1);
		break;
	
	case 409:
		if ( (new_addr & 0xF000) != 0xC000 )
			return;
		break;
	
	case 439:
		if ( !(s->regs [0] & 0x80) )
			new_data = (data & ~7) | (new_data & 7);
		break;
	
	case 453:
		if ( data & 0xE0 )
			new_data = (data & 0xE0) | (new_data & 0x1F);
		break;
	
	case 454:
		locked = addr & 0x100;
		if ( locked )
			new_data &= 7;
		break;
	
	case 462:
		if ( (new_addr & 0xE000) == 0xA000 )
		{
			s->regs [0] = (uint8_t) new_data;
			latch_board_apply_mapping( m );
			return;
		}
		break;
	
	case 477: new_data = rom & (new_data | ((data & 8) ? 0x0F : 0)); break;
	
	case 564:
		if ( data & 0x20 )
		{
			int const kept = (data & 8) ? 0x28 : 0x2C;
			new_data = (data & kept) | (new_data & ~kept);
		}
		break;
	
	case 573:
		locked = addr & 0x20;
		new_data &= rom;
		break;
	
	case 574:
		if ( addr & 0x80 )
			new_addr = (addr & ~3) | (new_addr & 3);
		break;
	
	case 579:
		if ( addr & 0x200 )
			new_addr = (addr & ~0x1C) | (new_addr & 0x1C);
		break;
	
	case 581:
		if ( !(addr & 0x20) || (new_addr & 0x20) )
			new_addr = (new_addr & ~0xC0) | (addr & 0xC0);
		break;
	
	case 583: locked = (addr & 0x80) || !(new_addr & 0x80); break;
	case 589: locked = !(data & 8) || (new_data & 8); break;
	case 599: locked = addr & 0x4000; break;
	case 608: locked = (new_addr & 0x18) != 8; break;
	
	case 625:
		locked = addr & 8;
		if ( locked )
			new_data = (data & ~7) | (new_data & 7);
		break;
	
	case 632:
		locked = (addr & 0x40) || !(new_addr & 0x40);
		new_data &= rom;
		break;
	
	case 639: locked = (addr & 0x20) || !(new_addr & 0x20); break;
	}
	
	if ( !locked )
	{
		s->addr [0] = (uint8_t) new_addr;
		s->addr [1] = (uint8_t) (new_addr >> 8);
	}
	s->data = (uint8_t) new_data;
	latch_board_apply_mapping( m );
}

/* Where the registers below $8000 are, or 0 */
static nes_addr_t latch_board_registers( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 301:
	case 343:
	case 485:
	case 610:
	case 623: return 0x5000;
	
	case 400:
	case 439:
	case 500:
	case 501:
	case 502:
	case 606:
	case 607:
	case 636: return 0x6000;
	case 449: return (m->cart->submapper == 2) ? 0x6000 : 0;
	}
	return 0;
}

static int latch_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	nes_addr_t const registers = latch_board_registers( m );
	int reg = 0;
	(void) time;
	if ( !registers || addr < registers || addr > (registers | 0x0FFF | (registers >> 1 & 0x1000)) )
		return 0;
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 400:
		if ( addr & 0x7FF )
			return 1;
		reg = addr >> 11 & 3;
		break;
	
	case 439: reg = addr & 1; break;
	
	case 500:
	case 501:
	case 502:
		if ( addr >= 0x7000 || (s->regs [1] & 0x80) )
			return 1;
		reg = addr & 1;
		break;
	
	case 606:
		if ( s->regs [0] & 0x10 )
			return 1;
		break;
	
	case 636:
		eeprom_write( &m->u.latch_board.s.eeprom, m->emu->sram, 0x100, data >> 2 & 1, data & 1 );
		return 1;
	}
	s->regs [reg] = (uint8_t) data;
	latch_board_apply_mapping( m );
	return 1;
}

static int latch_board_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	int const jumpers = m->u.latch_board.s.resets;
	(void) time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 285:
		if ( (addr & 0xF000) == 0x5000 )
		{
			/* which of the address bits is set shows how many games there are */
			int const n     = jumpers % 24;
			int const games = (addr & 0x80) ? 20 : (addr & 0x40) ? 16 : (addr & 0x20) ? 12 : (addr & 0x10) ? 8 : 0;
			if ( !games )
				return (n < 8) ? n : 0;
			return (n >= games) ? 4 | n % games : 0;
		}
		break;
	
	case 439:
		if ( (addr & 0xE000) == 0x6000 )
			return jumpers;
		break;
	
	case 449:
		if ( (addr & 0xF000) == 0x5000 )
			return jumpers;
		break;
	
	case 636:
		if ( (addr & 0xE000) == 0x6000 )
			return m->u.latch_board.s.eeprom.out;
		break;
	}
	return -1;
}

static void latch_board_reset_state( nes_mapper_t* m )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	nes_addr_t const registers = latch_board_registers( m );
	m->u.latch_board.resets = m->full_reset ? 0 : (uint8_t) (m->u.latch_board.resets + 1);
	s->resets = m->u.latch_board.resets;
	
	if ( registers )
		INTERCEPT_WRITES( m, registers, (registers == 0x5000) ? 0x1000 : 0x2000 );
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 277: s->data = 8; break;
	case 400: s->regs [3] = 0x80; break;
	case 429: s->data = m->full_reset ? 0 : 4; break;
	case 439: s->regs [0] = s->regs [1] = 0xFF; /* fall through */
	case 636: INTERCEPT_READS( m, 0x6000, 0x2000 ); break;
	case 634: s->data = 0x80; break;
	case 285: INTERCEPT_READS( m, 0x5000, 0x1000 ); break;
	case 449:
		if ( m->cart->submapper == 1 )
			INTERCEPT_READS( m, 0x5000, 0x1000 );
		break;
	}
}

static void latch_board_state_loaded( nes_mapper_t* m )
{
	m->u.latch_board.resets = m->u.latch_board.s.resets;
}

static void latch_board_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.latch_board.s, sizeof m->u.latch_board.s );
	m->reset_state       = latch_board_reset_state;
	m->apply_mapping     = latch_board_apply_mapping;
	m->write             = latch_board_write;
	m->write_intercepted = latch_board_write_intercepted;
	m->read              = latch_board_read;
	m->state_loaded      = latch_board_state_loaded;
}

/* Boards with numbers above 255 that have registers, at addresses that say which
one is written, and maybe a latch at $8000. The state is that of a latch board. */

/* Where registers below $8000 start, or 0 if there are none */
static nes_addr_t reg_board_registers( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 360: return (m->cart->submapper == 1) ? 0x4000 : 0;
	case 294:
	case 403:
	case 487:
	case 521:
	case 584:
	case 609: return 0x4000;
	case 314:
	case 437:
	case 463:
	case 466:
	case 470:
	case 476:
	case 640: return 0x5000;
	case 289:
	case 312:
	case 319:
	case 329:
	case 332:
	case 428:
	case 434:
	case 493:
	case 615: return 0x6000;
	}
	return 0;
}

static void reg_board_apply_mapping( nes_mapper_t* m )
{
	latch_board_state_t const* const s = &m->u.latch_board.s;
	uint8_t const* const regs = s->regs;
	int const addr      = (s->addr [1] & 0x7F) << 8 | s->addr [0];
	int const data      = s->data;
	int const jumpers   = s->resets;
	int const submapper = m->cart->submapper;
	int const prg_count = m->cart->prg_size / 0x4000;
	int const mapper    = nes_cart_mapper_code( m->cart );
	int prg = 0;
	latch_map_t map;
	latch_map_init( &map );
	
	switch ( mapper )
	{
	case 274:
		PRG_16K_16K( (regs [2] & 2) ? (regs [0] & 0x0F) | (regs [1] & 0x70) :
				(regs [0] & (prg_count - 1) & 0x0F) | 0x80, regs [1] );
		HORIZ_IF( regs [0] & 0x10 );
		break;
	
	case 280:
		if ( prg_count > 32 && (jumpers & 1) )
		{
			PRG_16K_16K( 0x20 | ((submapper == 1 ? addr >> 2 : data) & 7), 0x27 );
			map.nametables = nt_vert;
			break;
		}
		if ( addr & 1 )
			PRG_32K( addr >> 3 & 0x0F );
		else
			PRG_16K( addr >> 2 & 0x1F );
		if ( !(addr & 0x80) )
			map.high = 0;
		map.chr_locked = addr & 0x80;
		HORIZ_IF( addr & 2 );
		break;
	
	case 283:
		PRG_32K( data );
		map.prg_6000 = (prg_count == 17) ? 32 : 31;
		break;
	
	case 289:
		if ( regs [0] & 2 )
			PRG_16K_16K( (regs [1] & ~7) | (data & 7), regs [1] | 7 );
		else if ( regs [0] & 1 )
			PRG_32K( regs [1] >> 1 );
		else
			PRG_16K( regs [1] );
		map.chr_locked = regs [0] & 4;
		HORIZ_IF( regs [0] & 8 );
		break;
	
	case 293: {
		int const high = (regs [1] << 5 & 0x20) | (regs [1] >> 1 & 0x18);
		prg = high | (regs [0] & 7);
		if ( !(regs [0] & 8) )
			PRG_16K_16K( (regs [1] & 0x40) ? prg & ~1 : prg, high | 7 );
		else if ( regs [1] & 0x40 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		HORIZ_IF( regs [1] & 0x80 );
		break;
	}
	
	case 294:
		PRG_16K_16K( regs [0], regs [0] | 7 );
		HORIZ_IF( regs [0] & 0x80 );
		break;
	
	case 310:
		prg = (regs [0] & 0x3F) | (regs [2] << 4 & 0xFC0);
		switch ( regs [2] & 3 )
		{
		case 0: PRG_32K( prg >> 1 ); break;
		case 1: PRG_16K_16K( prg, prg | 7 ); break;
		case 2: map.prg_8k = prg << 1 | regs [0] >> 7; break;
		case 3: PRG_16K( prg ); break;
		}
		map.chr        = regs [1];
		map.chr_locked = !(regs [2] & 3) || (regs [2] & 3) == 3;
		HORIZ_IF( regs [0] & 0x40 );
		break;
	
	case 312:
		PRG_16K_16K( regs [0], -1 );
		HORIZ_IF( regs [1] & 1 );
		break;
	
	case 314:
		prg = (regs [0] << 7 & 0x80) | (regs [1] << 1 & 0x7E) | (regs [1] >> 6 & 1);
		if ( !(regs [0] & 0x80) )
			PRG_16K_16K( (prg & ~7) | (regs [3] & 7), prg | 7 );
		else if ( regs [1] & 0x80 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		map.chr = regs [2] << 2 | (regs [0] >> 1 & 3);
		HORIZ_IF( regs [0] & 0x20 );
		break;
	
	case 319: {
		int const mask = regs [0] << 2 & 4;
		if ( regs [1] & 0x40 )
			PRG_32K( regs [1] >> 3 & 3 );
		else
			PRG_16K( (regs [1] >> 2 & 6) | (regs [1] >> 5 & 1) );
		map.chr = (regs [0] >> 4 & ~mask) | (data << 2 & mask);
		HORIZ_IF( !(regs [1] & 0x80) );
		break;
	}
	
	case 320:
		PRG_16K_16K( regs [0] << 3 | (data & regs [1]), regs [0] << 3 | regs [1] );
		HORIZ_IF( regs [0] & 8 );
		break;
	
	case 324:
		prg = data >> 1 & 0x38;
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		break;
	
	case 329:
		PRG_32K( data & 0x1F );
		map.nametables = nt_zero;
		break;
	
	case 331:
		prg = regs [2] << 3 & 0x18;
		if ( regs [2] & 8 )
			PRG_32K( (prg | (regs [0] & 6)) >> 1 );
		else
			PRG_16K_16K( prg | (regs [0] & 7), prg | 7 );
		HORIZ_IF( regs [2] & 4 );
		break;
	
	case 332: {
		int const high = regs [0] >> 3 & 8;
		int const mask = (regs [1] & 0x10) ? 0 : (regs [1] & 0x20) ? 1 : 3;
		prg = high | (regs [0] & 7);
		if ( regs [0] & 8 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		map.chr  = ((high | (regs [1] & 7)) & ~mask) | (data & mask);
		map.open = regs [1] >> 6 & jumpers % 3;
		HORIZ_IF( regs [0] & 0x10 );
		break;
	}
	
	case 335:
		if ( regs [0] & 0x10 )
			PRG_16K( (regs [0] << 1 & 0x0E) | (regs [0] >> 3 & 1) );
		else
			PRG_32K( regs [0] & 7 );
		map.chr = regs [1] & 0x0F;
		HORIZ_IF( regs [0] & 0x20 );
		break;
	
	case 337:
	case 350: {
		int const shift = (mapper == 350) ? 5 : 6;
		prg = regs [0] & 0x1F;
		if ( mapper == 350 && (regs [0] & 0x40) )
			prg |= regs [0] & 0x20;
		PRG_16K_16K( prg, prg | ((regs [0] >> shift & 2) ? 7 : regs [0] >> shift & 1) );
		map.prg_6000 = 1;
		HORIZ_IF( regs [0] & (mapper == 350 ? 0x80 : 0x20) );
		break;
	}
	
	case 352:
		prg = jumpers % NES_MAX( prg_count / 2, 1 );
		PRG_32K( prg );
		map.chr = prg;
		break;
	
	case 354:
		prg = data & 0x3F;
		if ( submapper == 1 )
			prg |= (addr << 2 & 0x40) | (addr >> 5 & 0x80);
		else
			prg |= addr << 4 & 0x40;
		switch ( addr & 7 )
		{
		case 1: PRG_16K_16K( prg, prg | 7 ); break;
		case 2:
		case 6: map.prg_8k = prg << 1 | data >> 7; break;
		case 3:
		case 7: PRG_16K( prg ); break;
		case 5: PRG_32K( prg >> 1 | 3 ); break;
		default: PRG_32K( prg >> 1 ); break;
		}
		if ( regs [2] ) /* the last one selected with mode 5 */
			map.prg_6000 = regs [1] << 8 | regs [0];
		map.chr_locked = addr & 8;
		HORIZ_IF( data & 0x40 );
		break;
	
	case 360:
		prg = (submapper == 1) ? regs [0] : jumpers & 0x1F;
		if ( submapper == 1 && !(prg & 0x20) )
			map.prg_8k = 0x40;
		else if ( (prg & 0x1F) < 2 )
			PRG_32K( 0 );
		else
			PRG_16K( prg & 0x1F );
		map.chr = prg;
		HORIZ_IF( prg & 0x10 );
		break;
	
	case 375: {
		int low;
		prg = (addr >> 2 & 0x1F) | (addr >> 3 & 0x20) | (addr >> 4 & 0x40);
		low = (addr & 0x800) ? (prg & ~1) | (data & 7) : prg;
		if ( addr & 0x80 )
		{
			if ( addr & 1 )
				PRG_32K( prg >> 1 );
			else
				PRG_16K_16K( low, prg );
		}
		else
		{
			PRG_16K_16K( (addr & 1) ? low & ~1 : low, (addr & 0x200) ? prg | 7 : prg & ~7 );
		}
		map.chr_locked = addr & 0x80;
		HORIZ_IF( addr & 2 );
		break;
	}
	
	case 380:
		prg = addr >> 2;
		if ( !(addr & 0x200) )
			PRG_16K_16K( prg, prg | 7 | (submapper == 1 ? addr >> 5 & 8 : 0) );
		else if ( addr & 1 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		if ( (addr & 0x100) && submapper != 1 )
		{
			map.jumper_mask = 0x0F;
			map.jumpers     = jumpers & 0x0F;
		}
		HORIZ_IF( addr & (submapper == 2 ? 0x40 : 2) );
		break;
	
	case 382:
		prg = regs [1] << 3 & 0x38;
		if ( regs [1] & 8 )
			PRG_32K( prg >> 1 | (regs [0] & 3) );
		else
			PRG_16K_16K( prg | (regs [0] & 7), prg | 7 );
		HORIZ_IF( regs [1] & 0x10 );
		break;
	
	case 389:
		if ( regs [1] & 2 )
			PRG_16K_16K( regs [0] >> 2 | (regs [2] >> 2 & 3), regs [0] >> 2 | 3 );
		else
			PRG_32K( regs [0] >> 3 );
		map.chr = (regs [1] >> 1 & 0x1C) | (regs [2] & 3);
		HORIZ_IF( regs [0] & 1 );
		break;
	
	case 390:
		switch ( regs [1] >> 4 & 3 )
		{
		case 2:  PRG_32K( regs [1] >> 1 ); break;
		case 3:  PRG_16K( regs [1] ); break;
		default: PRG_16K_16K( regs [1], regs [1] | 7 ); break;
		}
		map.chr = regs [0];
		HORIZ_IF( regs [0] & 0x20 );
		break;
	
	case 396:
		PRG_16K_16K( regs [0] << 3 | (regs [1] & 7), regs [0] << 3 | 7 );
		HORIZ_IF( regs [0] & (submapper == 1 ? 0x40 : (submapper & 2) ? 0x20 : 0x60) );
		break;
	
	case 403:
		if ( regs [2] & 1 )
			PRG_16K( regs [0] >> 1 );
		else
			PRG_32K( regs [0] >> 2 );
		map.chr = regs [1];
		HORIZ_IF( regs [2] & 0x10 );
		break;
	
	case 414:
		if ( addr & 0x2000 )
			PRG_32K( addr >> 2 );
		else
			PRG_16K( addr >> 1 );
		map.chr = data;
		if ( !(addr & 0x100) && (addr & ((1 << jumpers % 5) - 1) << 4) )
			map.open = 2;
		HORIZ_IF( addr & 1 );
		break;
	
	case 428: {
		int const mask = regs [2] >> 6;
		if ( regs [1] & 0x10 )
			PRG_32K( regs [1] >> 6 );
		else
			PRG_16K( regs [1] >> 5 );
		map.chr = (regs [1] & 7 & ~mask) | (data & mask);
		HORIZ_IF( regs [1] & 8 );
		break;
	}
	
	case 431:
		prg = regs [0] >> 2 & ~7;
		PRG_16K_16K( prg | (regs [1] & 7), prg | 7 );
		HORIZ_IF( regs [0] & 1 );
		break;
	
	case 433:
		if ( data & 0x20 )
			PRG_16K( data & 0x1F );
		else
			PRG_32K( data >> 1 & 0x0F );
		HORIZ_IF( data & 0x40 );
		break;
	
	case 434:
	case 437:
		prg = regs [0] << 3;
		PRG_16K_16K( prg | (data & 7), prg | 7 );
		HORIZ_IF( (mapper == 434) ? !(prg & 0x100) : prg & 0x40 );
		break;
	
	case 463:
		if ( regs [0] & 4 )
			PRG_16K( regs [1] );
		else
			PRG_32K( regs [1] >> 1 );
		map.chr = regs [2];
		HORIZ_IF( regs [0] & 1 );
		break;
	
	case 465:
		prg = (addr >> 2 & 0x1F) | (addr >> 5 & 0x20);
		if ( addr & 0x200 )
			PRG_16K_16K( (prg & ~7) | (data & 7), prg | 7 );
		else if ( addr & 1 )
			PRG_32K( prg >> 1 );
		else
			PRG_16K( prg );
		HORIZ_IF( addr & 2 );
		break;
	
	case 466:
		prg = regs [1] << 5 | (regs [0] << 1 & 0x1E) | (regs [0] >> 5 & 1);
		if ( !(regs [0] & 0x40) )
			PRG_16K_16K( (prg & ~7) | (data & 7), prg | 7 );
		else if ( regs [0] & 0x10 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		map.open = prg_count < 64 && (regs [1] & 1);
		HORIZ_IF( regs [0] & 0x80 );
		break;
	
	case 470:
		PRG_32K( regs [0] << 3 | (data & 7) );
		ONE_IF( data & 0x10 );
		break;
	
	case 476:
		if ( regs [2] & 4 )
			PRG_32K( regs [0] );
		else
			PRG_16K( regs [0] );
		HORIZ_IF( regs [2] & 1 );
		break;
	
	case 487: {
		int const color_dreams = regs [1] & 0x40;
		prg = (regs [1] & 0x3E) | (color_dreams ? regs [0] >> 3 & 1 : regs [1] & 1);
		map.chr = (regs [1] << 2 & 0xF8) | (color_dreams ? regs [0] & 4 : regs [1] << 2 & 4) | (regs [0] & 3);
		PRG_32K( (prg & 0x30) ? prg - 0x10 : prg );
		if ( map.chr & 0xC0 )
			map.chr -= 0x40;
		HORIZ_IF( regs [1] & 0x80 );
		break;
	}
	
	case 493:
		PRG_32K( regs [0] << 1 | (regs [1] & 1) );
		map.chr = regs [0] << 3 | (regs [1] >> 4 & 7);
		break;
	
	case 519:
		prg = regs [0] & 0x3F;
		if ( regs [0] & 0x80 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		map.chr = data;
		if ( regs [0] & 0x40 )
		{
			map.jumper_mask = 0x0F;
			map.jumpers     = jumpers & 0x0F;
		}
		HORIZ_IF( data & 0x80 );
		break;
	
	case 521: PRG_16K_16K( regs [0] & 7, 8 ); break;
	
	case 533:
		PRG_32K( 0 );
		map.chr = data >> 4 & 1;
		break;
	
	case 582:
		PRG_16K_16K( regs [1] << 3 | (regs [0] & 7), regs [3] << 3 | (regs [2] & 7) );
		break;
	
	case 584:
		if ( regs [0] & 0x20 )
			PRG_32K( regs [0] >> 1 );
		else
			PRG_16K( regs [0] );
		map.chr = regs [1];
		HORIZ_IF( !(regs [1] & 0x20) );
		break;
	
	case 587:
		prg = (regs [0] & ~7) | (regs [1] & 7);
		if ( regs [0] & 2 )
			PRG_16K_16K( prg, regs [0] | 7 );
		else if ( regs [0] & 0x80 )
			PRG_32K( (regs [0] >> 1 & ~3) | (regs [1] & 3) );
		else
			PRG_16K( prg );
		HORIZ_IF( regs [0] & 1 );
		if ( regs [0] & 4 )
			ONE_IF( regs [1] & 0x10 );
		break;
	
	case 588:
		PRG_32K( regs [0] >> 4 & 7 );
		map.chr      = regs [0] & 0x0F;
		map.prg_6000 = (regs [1] & 7) | 8;
		HORIZ_IF( regs [0] & 0x80 );
		break;
	
	case 598: {
		static uint8_t const nametables [4] = { nt_zero, nt_vert, nt_horiz, nt_one };
		prg = regs [1] & 0x18;
		PRG_16K_16K( prg | (regs [0] & 7), prg | 7 );
		map.nametables = nametables [regs [1] & 3];
		break;
	}
	
	case 605:
		prg = regs [2] >> 3 & ~7;
		if ( !(regs [3] & 1) )
			PRG_32K( (prg | regs [1]) >> 1 );
		else if ( regs [2] & 0x20 )
			PRG_16K_16K( prg | (regs [1] & 7), prg | 7 );
		else
		{
			prg = regs [2] >> 3 & ~3;
			PRG_16K_16K( prg | (regs [1] & 7), prg | (regs [1] & 4) | 3 );
		}
		HORIZ_IF( regs [0] & 1 );
		break;
	
	case 614:
		prg = (regs [0] & 0x30) | (regs [1] << 3 & 8);
		if ( !(regs [0] & 8) )
			PRG_16K_16K( prg | (regs [2] & 7), prg | 7 );
		else if ( regs [0] & 0x40 )
			PRG_32K( prg >> 1 | (regs [0] >> 1 & 3) );
		else
			PRG_16K( prg | (regs [2] & 7) );
		HORIZ_IF( regs [0] & 0x80 );
		break;
	
	case 615:
		prg = (regs [0] & 0x34) | (regs [1] << 3 & 8);
		if ( !(regs [0] & 8) )
			PRG_32K( (prg >> 1 & 0x1C) | (regs [0] >> 1 & 3) );
		else if ( (regs [0] & 0x20) && (regs [1] & 1) )
			PRG_16K_16K( prg | (data & 3), prg | 3 );
		else
			PRG_16K_16K( (prg & ~7) | (data & 7), prg | 7 );
		HORIZ_IF( regs [0] & 0x80 );
		break;
	
	case 640:
		prg = regs [0];
		if ( !(regs [1] & 8) )
			PRG_16K_16K( prg, prg | 7 );
		else if ( regs [1] & 4 )
			PRG_16K( prg );
		else
			PRG_32K( prg >> 1 );
		HORIZ_IF( regs [1] & 1 );
		break;
	}
	
	latch_map_set( m, &map );
	
	switch ( mapper )
	{
	case 329:
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, m->emu->extra_ram + (data >> 6) * 0x2000 );
		break;
	
	case 331:
		set_chr_bank( m, 0x0000, bank_4k, regs [0] >> 3 | (regs [2] << 5 & 0x60) );
		set_chr_bank( m, 0x1000, bank_4k, regs [1] >> 3 | (regs [2] << 5 & 0x60) );
		break;
	
	case 375:
	case 466: ENABLE_SRAM( m, 1, 0 ); break;
	
	case 390: /* the lines of what the board can be told are high */
		if ( (regs [1] & 0x30) == 0x10 )
		{
			uint8_t* const image = map_jumpers( m, 0, 0 );
			int i;
			for ( i = 0; i < 0x8000; i++ )
				image [i] |= 0x0B;
		}
		break;
	
	case 533: { /* part of PRG gives back the latch */
		uint8_t* const image = map_jumpers( m, 0, 0 );
		int i;
		for ( i = 0x6000; i < 0x7000; i++ )
			image [i] = (uint8_t) ((image [i] & 0xF0) | data >> 4);
		break;
	}
	
	case 609: { /* two lines of PRG can come from the address */
		int i;
		prg = regs [0];
		for ( i = 0; i < 4; i++ )
		{
			int const mask = prg >> 5 & 3;
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (prg & ~mask) | (i & mask) );
		}
		MIRROR_HV( m, prg & 0x80 )
		break;
	}
	}
	latch_map_finish( m, &map );
	
	if ( mapper == 328 )
	{
		PRG_16K( 0 );
		latch_map_set( m, &map );
		for ( prg = 0; prg < 4; prg++ )
			set_chr_bank( m, prg * 0x800, bank_2k, 0 );
		WATCH_PRG( m );
	}
}

/* Returns 0 for an address that has no register */
static int reg_board_write_reg( nes_mapper_t* m, nes_addr_t addr, int data )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	uint8_t* const regs = s->regs;
	int const high      = addr >= 0x8000;
	int const rom       = high ? nes_cpu_get_code( &m->emu->cpu, addr ) [0] : 0xFF;
	int const submapper = m->cart->submapper;
	int reg = -1; /* the one that data goes to */
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 274:
		reg  = (addr >> 13 & 3) != 0;
		data &= 0x7F;
		if ( reg )
			regs [2] = (uint8_t) (addr >> 13 & 3);
		break;
	
	case 289:
	case 332:
		if ( high )
			break;
		if ( nes_cart_mapper_code( m->cart ) == 332 && (regs [0] & 0x20) )
			return 1;
		reg = addr & 1;
		break;
	
	case 293:
		if ( addr >= 0xE000 )
			return 1;
		reg = (addr < 0xC000);
		if ( addr < 0xA000 )
			regs [0] = (uint8_t) data;
		break;
	
	case 294:
		reg = 0;
		if ( high )
			data = (regs [0] & ~7) | (data & 7);
		else if ( addr & 0x100 )
			data = (regs [0] & 7) | data << 3;
		else
			return 0;
		break;
	
	case 310:
		reg = addr >> 14 & 1;
		if ( reg )
			regs [2] = (uint8_t) addr;
		break;
	
	case 312: reg = high; break;
	
	case 314:
		if ( !high && addr >= 0x6000 )
			return 0;
		reg = high ? 3 : addr & (m->cart->chr_size ? 3 : 1);
		break;
	
	case 319:
		if ( !high )
			reg = addr >> 2 & 1;
		break;
	
	case 320:
		if ( (addr & 0xFFE0) == 0xF0E0 )
		{
			regs [0] = addr & 0x0F;
			regs [1] = (addr & 0x10) ? 7 : 0x0F;
		}
		break;
	
	case 324:
		data &= rom;
		data = (data & 0x87) | (((data & 0x80) && !(s->data & 0x88)) ? data & 0x78 : s->data & 0x78);
		break;
	
	case 329:
		if ( !high )
		{
			m->emu->extra_ram [(s->data >> 6) * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
			return 1;
		}
		break;
	
	case 331:
		if ( addr < 0xA000 )
			return 1;
		reg = (addr >> 13 & 3) - 1;
		break;
	
	case 335:
		if ( regs [0] & 0x40 )
			return 1;
		reg = !(addr & 0x4000);
		break;
	
	case 337:
	case 350: {
		int const mask = (addr & 0x4000) ? 7 : 0xF8;
		reg  = 0;
		data = (regs [0] & ~mask) | (data & mask);
		break;
	}
	
	case 354:
		if ( addr < (submapper == 1 ? 0xE000u : 0xF000u) )
			return 1;
		if ( (addr & 7) == 5 )
		{
			int bank = data & 0x3F;
			if ( submapper == 1 )
				bank |= (addr << 2 & 0x40) | (addr >> 5 & 0x80);
			else
				bank |= addr << 4 & 0x40;
			bank = bank << 1 | data >> 7;
			regs [0] = (uint8_t) bank;
			regs [1] = (uint8_t) (bank >> 8);
			regs [2] = 1;
		}
		break;
	
	case 360:
		if ( high )
			return 1;
		if ( addr < 0x4100 || addr > 0x4FFF )
			return 0;
		reg = 0;
		break;
	
	case 375:
		if ( s->addr [1] & 8 )
		{
			s->data = (uint8_t) data;
			return 1;
		}
		break;
	
	case 382:
		if ( !(regs [1] & 0x20) )
			regs [1] = addr & 0x3F;
		reg   = 0;
		data &= rom;
		break;
	
	case 389:
		reg  = NES_MIN( addr >> 12 & 7, 2 );
		data = addr & 0xFF;
		break;
	
	case 390:
		reg  = addr >> 14 & 1;
		data = addr & 0x3F;
		break;
	
	case 396: reg = (submapper == 3) ? addr >> 14 & 1 : (addr & 0xE000) != 0xA000; break;
	
	case 403:
		reg = 1;
		if ( high && !(regs [2] & 4) )
			return 1;
		if ( !high )
		{
			if ( addr < 0x4100 || addr > 0x4102 )
				return 0;
			reg = addr & 3;
		}
		break;
	
	case 414: data &= rom; break;
	
	case 428:
		if ( high )
			break;
		if ( addr != 0x6001 && addr != 0x6002 )
			return 1;
		reg = addr & 3;
		break;
	
	case 431: reg = addr >> 14 & 1; break;
	
	case 434:
	case 437:
		if ( high )
			data &= rom;
		else if ( nes_cart_mapper_code( m->cart ) == 437 && addr >= 0x6000 )
			return 0;
		else
			reg = 0;
		break;
	
	case 463:
		if ( high )
			return 1;
		if ( addr >= 0x6000 )
			return 0;
		if ( !(addr & 0x10 << (s->resets & 7)) )
			return 1;
		reg = addr & 3;
		break;
	
	case 465:
		if ( s->addr [1] & 2 )
		{
			s->data = (uint8_t) data;
			return 1;
		}
		data = s->data;
		break;
	
	case 466:
		if ( high )
			break;
		if ( addr >= 0x6000 )
			return 0;
		reg  = addr >> 11 & 1;
		data = addr & 0xFF;
		break;
	
	case 470:
		if ( !high && addr >= 0x6000 )
			return 0;
		if ( !high )
			reg = 0;
		break;
	
	case 476:
		if ( high )
			return 1;
		if ( addr >= 0x6000 )
			return 0;
		reg = addr >> 8 & 3;
		break;
	
	case 487:
		if ( high )
		{
			if ( !(regs [1] & 0x20) )
				return 1;
			reg  = 0;
			data = (data << 3 & 8) | (data >> 4 & 7);
			break;
		}
		if ( addr < 0x4100 )
			return 0;
		if ( submapper == 1 )
		{
			if ( !(addr & 0x300) )
				return 1;
			reg = (addr & 0x200) != 0;
		}
		else
		{
			reg = (addr & 0x80) != 0;
			if ( !(addr & 0x100) || (!reg && (regs [1] & 0x20)) )
				return 1;
		}
		break;
	
	case 493: reg = high; break;
	
	case 519:
		if ( !regs [2] )
		{
			regs [0] = (uint8_t) addr;
			regs [2] = (uint8_t) (addr >> 8 & 1);
		}
		else
		{
			data = (s->data & ~3) | (data & 3);
		}
		break;
	
	case 521:
		if ( addr != 0x5020 )
			return high;
		reg = 0;
		break;
	
	case 533: data &= rom; break;
	case 582: reg = addr >> 13 & 3; break;
	
	case 584:
	case 609:
		if ( high )
			return 1;
		if ( !(addr & 0x100) || (nes_cart_mapper_code( m->cart ) == 609 && addr >= 0x6000) )
			return 0;
		reg = (nes_cart_mapper_code( m->cart ) == 584) ? addr >> 13 & 1 : 0;
		break;
	
	case 587: reg = regs [0] >> 7; break;
	
	case 588:
		if ( addr < 0xE000 )
			return 1;
		reg = addr >> 12 & 1;
		break;
	
	case 598: reg = data >> 7; break;
	
	case 605:
		reg = addr >> 14 & 1;
		if ( !reg )
		{
			regs [2] = (uint8_t) addr;
			regs [3] = (uint8_t) (addr >> 8);
		}
		break;
	
	case 614:
		reg = addr >> 13 & 2;
		if ( !reg )
			regs [1] = (uint8_t) addr;
		break;
	
	case 615:
		if ( !high )
		{
			reg = 0;
			regs [1] = (uint8_t) addr;
		}
		break;
	
	case 640:
		if ( addr < 0x6000 ) /* RAM of four bytes */
		{
			uint8_t* const ram = (addr & 2) ? &regs [2] : s->addr;
			ram [addr & 1] = (uint8_t) data;
			return 1;
		}
		reg = addr >> 8 & 1;
		if ( addr & 0x4000 )
		{
			reg  = 0;
			data = (regs [0] & ~7) | (data & 7);
		}
		break;
	}
	
	if ( reg >= 0 )
	{
		regs [reg] = (uint8_t) data;
		return 1;
	}
	s->addr [0] = (uint8_t) addr;
	s->addr [1] = (uint8_t) (addr >> 8);
	s->data     = (uint8_t) data;
	return 1;
}

static void reg_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	reg_board_write_reg( m, addr, data );
	reg_board_apply_mapping( m );
}

static int reg_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	nes_addr_t const registers = reg_board_registers( m );
	(void) time;
	if ( !registers || addr < NES_MAX( registers, 0x4020 ) || addr > 0x7FFF )
		return 0;
	if ( !reg_board_write_reg( m, addr, data ) )
		return 0;
	if ( nes_cart_mapper_code( m->cart ) != 329 )
		reg_board_apply_mapping( m );
	return 1;
}

static int reg_board_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	int const jumpers = s->resets;
	int const page    = addr & 0xF000;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 289:
	case 428:
		if ( (addr & 0xE000) == 0x6000 )
			return (nes_cart_mapper_code( m->cart ) == 428) ? jumpers & 3 : jumpers;
		break;
	
	case 314:
		if ( page == 0x5000 )
			return jumpers;
		break;
	
	case 319:
		if ( page == 0x5000 )
			return jumpers << 6 & 0x40;
		break;
	
	case 328: /* some bits that come out differently each time */
		if ( ((addr & 0xFF80) == 0xCE80) || (addr & 0xFF80) == 0xFE80 )
		{
			s->data = (uint8_t) (s->data * 5 + 1 + (time & 0x0F) * 4);
			return 0xF2 | (s->data >> 4 & 0x0D);
		}
		return addr >= 0x8000 ? *nes_cpu_get_code( &m->emu->cpu, addr ) : -1;
	
	case 476: /* a microphone's buttons, on other lines */
		if ( (addr & 0xFFFE) == 0x4016 )
		{
			int const pad = (int) m->emu->current_joypad [0]; /* A is bit 0 */
			if ( addr & 1 )
				return (pad >> 2 & 8) | (pad >> 3 & 2) | (pad >> 4 & 4) | (pad >> 3 & 0x10);
			return ((pad & 9) != 0) | ((pad & 6) != 0) << 1;
		}
		break;
	
	case 640:
		if ( page == 0x5000 )
			return ((addr & 2) ? &s->regs [2] : s->addr) [addr & 1];
		break;
	}
	return -1;
}

static void reg_board_reset_state( nes_mapper_t* m )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	nes_addr_t const registers = reg_board_registers( m );
	m->u.latch_board.resets = m->full_reset ? 0 : (uint8_t) (m->u.latch_board.resets + 1);
	s->resets = m->u.latch_board.resets;
	if ( registers )
		INTERCEPT_WRITES( m, registers, 0x8000 - registers );
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 289:
	case 428: INTERCEPT_READS( m, 0x6000, 0x2000 ); break;
	case 312: s->regs [1] = 1; break;
	case 476: INTERCEPT_READS( m, 0x4000, 0x0800 ); break;
	case 314:
		s->regs [0] = 0x80;
		s->regs [1] = 0x43;
		/* fall through */
	case 319:
	case 640: INTERCEPT_READS( m, 0x5000, 0x1000 ); break;
	case 320: s->regs [1] = 0x0F; break;
	case 328: INTERCEPT_READS( m, 0x5000, 0x1000 ); break;
	case 329: m->emu->extra_ram_size = nes_core_large_ram_size; break;
	case 582: memset( s->regs, 0xFF, sizeof s->regs ); break;
	
	/* menus that take it from RAM whether there was a game */
	case 487: m->emu->cpu.low_mem [0] = 0; break;
	case 493: m->emu->cpu.low_mem [7] = 0; break;
	}
}

static void reg_board_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.latch_board.s, sizeof m->u.latch_board.s );
	m->reset_state       = reg_board_reset_state;
	m->apply_mapping     = reg_board_apply_mapping;
	m->write             = reg_board_write;
	m->write_intercepted = reg_board_write_intercepted;
	m->read              = reg_board_read;
	m->state_loaded      = latch_board_state_loaded;
}

/* 538: 8K banks in an order of their own. It has no sound of a disk system. */

static void mapper538_apply_mapping( nes_mapper_t* m )
{
	static uint8_t const banks [16] = { 0, 1, 2, 1, 3, 1, 4, 1, 5, 5, 1, 1, 6, 6, 7, 7 };
	set_prg_bank( m, 0x6000, bank_8k, m->u.bank >> 1 | 8 );
	set_prg_bank( m, 0x8000, bank_8k, banks [m->u.bank & 0x0F] );
	set_prg_bank( m, 0xA000, bank_8k, 14 );
	set_prg_bank( m, 0xC000, bank_8k, 7 );
	set_prg_bank( m, 0xE000, bank_8k, 15 );
	mirror_vert( m );
}

static void mapper538_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	(void) time;
	if ( (addr & 0xF000) != 0xC000 )
		return;
	m->u.bank = (uint8_t) data;
	mapper538_apply_mapping( m );
}

static void mapper538_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.bank, 1 );
	m->apply_mapping = mapper538_apply_mapping;
	m->write         = mapper538_write;
}

/* More multicarts with an MMC3, all with numbers above 255. Registers of their
own (outer) limit and extend what its banks select, or take its place. What the
last of them has is the number of resets, for boards with jumpers. */

typedef struct outer_map
{
	/* PRG, in 8K: the MMC3's bank for slot & from, with the bits of keep those
	of the slot, or 16K at $8000 and $C000 if it's fixed */
	int from;
	int keep;
	int prg_and;
	int prg_or;
	int fixed;
	int low;
	int high;
	
	/* CHR, in 1K, or 8K if not negative */
	int wide;           /* registers select 2K */
	int chr_and;
	int chr_or;
	int chr_8k;
	int chr_ram;        /* of a board that has ROM as well; 2 if the MMC3 selects it */
	
	int nametables;
	int open;           /* nothing is mapped as PRG */
	int value;          /* PRG reads as this if not negative */
	int jumper_mask;
	int jumpers;
} outer_map_t;

#define OUTER_PRG( and_, or_ ) ((void) (map.prg_and = (and_), map.prg_or = (or_) & ~map.prg_and))
#define OUTER_CHR( and_, or_ ) ((void) (map.chr_and = (and_), map.chr_or = (or_) & ~map.chr_and))
#define OUTER_FIXED( b1, b2 )  ((void) (map.fixed = 1, map.low = (b1), map.high = (b2)))
#define OUTER_16K( bank )      OUTER_FIXED( bank, map.low )
#define OUTER_32K( bank )      OUTER_FIXED( (bank) * 2, map.low + 1 )
#define OUTER_KEEP( from_, keep_ ) ((void) (map.from = (from_), map.keep = (keep_)))
#define OUTER_JUMPERS( mask )  ((void) (map.jumper_mask = (mask), map.jumpers = jumpers & (mask)))

static void outer_map_init( outer_map_t* map )
{
	memset( map, 0, sizeof *map );
	map->from    = 3;
	map->prg_and = 0xFF;
	map->chr_and = 0xFF;
	map->chr_8k  = -1;
	map->value   = -1;
}

/* From what the chip selects, for each 8K of PRG and 1K of CHR, to what the board
makes of it. A CHR bank below 0 is one of RAM, inverted. */
static void outer_combine( outer_map_t const* map, int* prg, int* chr )
{
	int chip_prg [4];
	int chip_chr [8];
	int i;
	memcpy( chip_prg, prg, sizeof chip_prg );
	memcpy( chip_chr, chr, sizeof chip_chr );
	
	for ( i = 0; i < 4; i++ )
		prg [i] = map->fixed ? ((i & 2) ? map->high : map->low) * 2 | (i & 1) :
				(((chip_prg [i & map->from] & ~map->keep) | (i & map->keep)) & map->prg_and) | map->prg_or;
	
	for ( i = 0; i < 8; i++ )
	{
		int const from = (map->wide == 2) ? (i & 4) | (i >> 1 & 1) : (i & 6) | (i >> 1 & 1);
		int const bank = map->wide ? chip_chr [from] << 1 | (i & 1) : chip_chr [i];
		chr [i] = (map->chr_8k >= 0) ? map->chr_8k * 8 + i : (bank & map->chr_and) | map->chr_or;
	}
}

static void outer_set( nes_mapper_t* m, outer_map_t const* map, int const* prg, int const* chr )
{
	int const chr_rom = m->cart->chr_size / 0x400;
	int i;
	for ( i = 0; i < 4; i++ )
		set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, prg [i] );
	
	for ( i = 0; i < 8; i++ )
	{
		int bank = chr [i];
		if ( map->chr_ram == 1 )
			bank = ~i;
		if ( bank < 0 )
			bank = chr_rom + ~bank;
		else if ( chr_rom )
			bank %= chr_rom;
		set_chr_bank( m, i * 0x400, bank_1k, bank );
	}
	
	switch ( map->nametables )
	{
	case nt_vert:  mirror_vert( m ); break;
	case nt_horiz: mirror_horiz( m ); break;
	case nt_zero:  mirror_single( m, 0 ); break;
	case nt_one:   mirror_single( m, 1 ); break;
	case nt_four:  mirror_full( m ); break;
	case nt_chr_ram:
		for ( i = 0; i < 8; i++ )
			set_nt_chr( m, i, chr_rom + (i & 3) );
		break;
	}
	
	if ( map->value >= 0 )
		memset( map_prg_image( m ), map->value, 0x8000 );
	else if ( map->open )
		map_open_bus( m );
	else if ( map->jumper_mask )
		map_jumpers( m, map->jumper_mask, map->jumpers );
}

/* What the MMC3 selects, for each 8K of PRG and 1K of CHR */
static int outer_prg_bank( nes_mapper_t const* m, int slot )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	if ( !(slot & 1) && (s->mode & 0x40) )
		slot ^= 2;
	return (slot & 2) ? 0xFC | slot : s->banks [6 | slot];
}

static int outer_chr_bank( nes_mapper_t const* m, int slot )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	if ( s->mode & 0x80 )
		slot ^= 4;
	return (slot & 4) ? s->banks [slot - 2] : (s->banks [slot >> 1] & ~1) | (slot & 1);
}

/* 422 and 534 are 126 with other CHR lines, and variants for more PRG */
static void mapper422_map( nes_mapper_t const* m, outer_map_t* out, int* prg )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	int const submapper = m->cart->submapper;
	int const reg  = outer [0];
	int const mode = outer [3];
	int mask = (reg & 0x40) ? 0x0F : 0x1F;
	int high = ((reg << 4 & 0x70) | ((reg ^ 0x20) << 3 & 0x180)) & ~mask;
	int slot;
	outer_map_t map = *out;
	
	OUTER_CHR( (reg & 0x80) ? 0x7F : 0xFF, (submapper == 4) ?
			(reg << 4 & 0x80) | (reg << 7 & 0x100) | (~reg & 0x20) << 4 | (reg << 6 & 0x400) :
			((reg ^ 0x20) << 4 & 0x380) | (reg << 8 & 0x400) );
	
	switch ( submapper )
	{
	case 1: high = (high & 0x7F) | (high >> 1 & 0x80); break;
	case 2: high = (high & 0x7F) | (outer [1] << 5 & 0x80); break;
	case 3:
		if ( reg & 4 )
		{
			mask &= ~2;
			high |= (reg & 0x20) ? 0 : 2;
			map.chr_and &= ~0x10;
			map.chr_or  |= (reg & 0x20) ? 0 : 0x10;
		}
		break;
	case 5: high |= outer [4] << 9; break;
	case 6:
		high = ((reg << 4 & 0x10) | (outer [4] << 5 & 0x20) | (outer [4] << 3 & 0x7C0) | (reg << 7 & 0x800)) & ~mask;
		break;
	case 7:
		high = ((reg << 4 & 0x10) | (outer [4] << 5 & 0x20) | (outer [4] << 2 & 0x40) | (outer [4] << 4 & 0x80) |
				(outer [4] << 3 & 0x700) | (reg << 7 & 0x800)) & ~mask;
		break;
	}
	
	for ( slot = 0; slot < 4; slot++ )
	{
		int bank = outer_prg_bank( m, slot & ((mode & 0x0D) == 0x0D ? 2 : (mode & 1) ? 0 : 3) );
		if ( mode & 8 )
		{
			int const shift = (mode & 2) ? 2 : 1;
			int const low   = (mode & 1) ? slot : bank & 3;
			bank = low | (bank << shift & ((mode & 3) == 1 ? ~1 : ~3));
		}
		else if ( mode & 1 )
		{
			int const inner = (mode & 2) ? 3 : 1;
			bank = (slot & inner) | (bank & ~inner);
		}
		prg [slot] = (bank & mask) | (high & ~mask);
	}
	
	if ( mode & 0x10 ) /* CNROM */
		map.chr_8k = (outer [2] & map.chr_and >> 3) | (map.chr_or & ~map.chr_and) >> 3;
	if ( mode & 0x20 )
		map.nametables = (m->u.mmc3.s.banks [6] & 0x10) ? nt_one : nt_zero;
	else if ( outer [1] & 2 )
	{
		static uint8_t const nametables [4] = { nt_vert, nt_horiz, nt_zero, nt_one };
		map.nametables = nametables [m->u.mmc3.s.mirror & 3];
	}
	if ( outer [1] & 1 )
	{
		map.jumper_mask = 1;
		map.jumpers     = outer [7] & 1;
	}
	*out = map;
}

/* 268: CoolBoy and MindKids. The variants differ in what extends PRG. */
static void mapper268_map( nes_mapper_t const* m, outer_map_t* map, int* prg, int* chr )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	int const type    = m->cart->submapper & ~1;
	int const nrom    = outer [3] & 0x10;
	int const mask    = (nrom ? 0 : 0x0F) | ((outer [0] & 0x40) ? 0 : 0x10) | ((outer [1] & 0x80) ? 0 : 0x20) |
			(outer [1] & 0x40) | (outer [1] << 2 & 0x80);
	int const is_32k  = (type == 2) ? !(outer [1] & 0x10) : outer [1] & 2;
	int const inner   = !nrom ? 0 : is_32k ? 3 : 1;
	int const chr_and = nrom ? 0 : (outer [0] & 0x80) ? 0x7F : 0xFF;
	int const rom     = m->cart->chr_size / 0x400;
	int high = (outer [3] & 0x0E) | (outer [0] << 4 & 0x70);
	int chr_high = (outer [0] << 9 & 0xC00) | (outer [0] << 4 & 0x380) | (outer [2] << 3 & 0x78);
	int i;
	
	switch ( type )
	{
	default:
		high |= (outer [1] << 3 & 0x80) | (outer [1] << 6 & 0x300) | (outer [0] << 6 & 0xC00) | (~outer [1] & 1) << 12;
		break;
	case 2:
		high |= (outer [1] << 4 & 0x80) | (outer [1] << 6 & 0x100) | (outer [1] << 8 & 0x200) | (outer [0] << 6 & 0xC00);
		break;
	case 4:
		high |= outer [0] << 3 & 0x180;
		break;
	case 6: {
		int const chip = m->cart->prg_size / 0x4000; /* half, in 8K */
		high |= (outer [1] << 3 & 0x80) | (outer [1] << 6 & 0x300) | (outer [0] << 6 & 0xC00);
		high = high % chip;
		if ( (outer [0] & 0x80) ? outer [0] & 8 : m->u.mmc3.s.banks [0] & 0x80 )
			high |= chip;
		break;
	}
	case 8:
		high |= (outer [1] << 3 & 0x80) | (outer [6] << 8 & 0x300) | (outer [6] << 6 & 0xC00);
		break;
	}
	
	for ( i = 0; i < 4; i++ )
		prg [i] = (outer_prg_bank( m, i ) & mask) | (high & ~(mask | inner)) | (i & inner);
	
	chr_high &= ~(chr_and | (nrom ? 7 : 0));
	for ( i = 0; i < 8; i++ )
	{
		int const bank = outer_chr_bank( m, i );
		chr [i] = (bank & chr_and) | chr_high | (nrom ? i : 0);
		if ( rom && m->cart->chr_ram_size && (outer [4] & 1) && (bank & 0xFE) == (outer [4] & 0xFE) )
			chr [i] = ~(chr [i] % (m->cart->chr_ram_size / 0x400));
	}
	
	if ( type == 10 && !(outer [0] & 0x20) )
		map->nametables = (outer [0] & 0x10) ? nt_one : nt_zero;
}

/* 555 has a clock that says when five minutes are over. It counts by frames. */
enum { m555_time = 2, m555_limit = 0x20000000 };

static void mapper555_end_frame( nes_mapper_t* m, nes_time_t time )
{
	uint8_t* const outer = m->u.mmc3.outer;
	uint32_t const past  = retro_get_unaligned_32le( outer + m555_time );
	if ( (outer [0] & 8) && past < m555_limit )
		retro_set_unaligned_32le( outer + m555_time, past + (uint32_t) time );
	mmc3_end_frame( m, time );
}

static void outer_board_map( nes_mapper_t* m )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const mapper    = nes_cart_mapper_code( m->cart );
	int const submapper = m->cart->submapper;
	int const reg       = outer [0];
	int const jumpers   = outer [7];
	int prg [4];
	int chr [8];
	int i;
	outer_map_t map;
	outer_map_init( &map );
	
	switch ( mapper )
	{
	case 258: {
		int const high = (outer [1] << 5 & 0x60) | (submapper == 1 ? outer [1] << 4 & 0x80 : 0);
		int const bit  = (reg & 0x40) ? outer [1] & 0x10 : 0;
		int const bank = high >> 1 | bit >> 1 | (reg & ((reg & 0x40) ? 7 : 0x0F));
		if ( !(reg & 0x80) )
			OUTER_PRG( (reg & 0x40) ? 0x0F : 0x1F, high | bit );
		else if ( reg & 0x20 )
			OUTER_32K( bank >> 1 );
		else
			OUTER_16K( bank );
		OUTER_CHR( (reg & 0x40) ? 0x7F : 0xFF, (submapper == 1 ? outer [1] << 7 & 0x700 : outer [1] << 6 & 0x300) |
				(outer [1] << 2 & 0x80) );
		break;
	}
	
	case 259: OUTER_FIXED( reg & ((reg & 8) ? 0x0E : 0x0F), map.low | (reg >> 3 & 1) ); break;
	
	case 260:
		if ( !(reg & 4) )
		{
			OUTER_PRG( (reg & 2) ? 0x0F : 0x1F, outer [1] << 1 & 0x30 );
			OUTER_CHR( (reg & 1) ? 0x7F : 0xFF, outer [2] << 3 & 0x180 );
			break;
		}
		if ( (reg & 0x0F) == 4 )
			OUTER_16K( outer [1] & 0x1F );
		else
			OUTER_32K( outer [1] >> 1 & 0x0F );
		{
			int const inner = (reg & 2) ? (reg & 1) << 1 | 1 : 0;
			map.chr_8k = (outer [2] & 0x3F & ~inner) | (outer [4] & inner);
		}
		map.nametables = (outer [4] & 4) ? nt_horiz : nt_vert;
		break;
	
	case 262: map.chr_ram = reg >> 6 & 1; break;
	
	case 267:
	case 377: {
		int const game = (reg >> 2 & 8) | (reg & 6);
		OUTER_PRG( (mapper == 267) ? 0x1F : 0x0F, game << (mapper == 267 ? 4 : 3) );
		OUTER_CHR( 0x7F, game << 6 );
		break;
	}
	
	case 373:
		OUTER_PRG( ~outer [3] & 0x3F, outer [1] | (outer [2] << 2 & 0x300) );
		if ( outer [2] & 0x20 )
			map.from = 1;
		if ( m->cart->chr_size > 0x2000 )
			OUTER_CHR( 0xFF >> (~outer [2] & 0x0F), reg | (outer [2] << 4 & 0xF00) );
		break;
	
	case 392:
		if ( reg & 0x10 )
		{
			OUTER_PRG( 0x0F, reg << 4 & 0x70 );
			OUTER_CHR( 0x7F, reg << 7 & 0x380 );
		}
		else
		{
			OUTER_32K( 0x20 );
			map.chr_ram = 1;
		}
		break;
	
	case 411: {
		int const high = (outer [1] << 1 & 0x10) | (outer [1] >> 1 & 0x60);
		int const bank = (reg & 5) | (reg >> 2 & 2) | high >> 1;
		if ( !(reg & 0x40) )
			OUTER_PRG( (outer [1] & (submapper == 2 ? 1 : 2)) ? 0x1F : 0x0F, high );
		else if ( reg & 2 )
			OUTER_32K( bank >> 1 );
		else
			OUTER_16K( bank );
		OUTER_CHR( (outer [1] & 2) ? 0xFF : 0x7F, (outer [1] << 5 & 0x80) |
				(submapper == 1 ? outer [1] << 2 & 0x100 : (reg << 4 & 0x100) | (outer [1] << 2 & 0x200)) );
		break;
	}
	
	case 472:
		OUTER_PRG( 0x0F, reg );
		OUTER_CHR( (reg & 0x20) ? 0x7F : 0xFF, reg << 3 );
		break;
	
	case 555:
		OUTER_PRG( (reg << 3 & 0x18) | 7, reg << 3 & 0x20 );
		OUTER_CHR( (reg & 6) == 2 ? 0xFF : 0x7F, reg << 5 & 0x80 );
		break;
	
	case 356:
		OUTER_PRG( ~outer [3] & 0x3F, outer [1] | (outer [2] << 2 & 0x300) );
		OUTER_CHR( 0xFF >> (~outer [2] & 0x0F), outer [0] | (outer [2] << 4 & 0xF00) );
		map.chr_ram = !(outer [2] & 0x20);
		if ( outer [2] & 0x40 )
			map.nametables = nt_chr_ram;
		break;
	
	case 410:
		OUTER_PRG( ~outer [3] & 0x3F, 0 );
		map.prg_or  = outer [1] | (outer [2] << 2 & 0x100);
		map.chr_and = (2 << (outer [2] & 7)) - 1;
		map.chr_or  = reg | (outer [2] << 4 & 0xF00);
		map.chr_ram = outer [2] >> 6 & 1;
		break;
	
	case 537:
		OUTER_PRG( (reg & 0x80) ? 0x0F : 0x1F, (reg >> 1 & 0x20) | (outer [1] << 4 & 0x10) );
		OUTER_CHR( 0xFF, reg << 2 & 0x100 );
		break;
	
	case 269:
	case 372:
		OUTER_PRG( ~outer [3] & 0x3F, 0 );
		map.prg_or = outer [1];
		if ( mapper == 269 )
			map.prg_or |= outer [3] << 2 & 0x100;
		else if ( !m->cart->chr_size )
		{
			map.prg_or |= outer [2] << 2 & 0x100;
			break;
		}
		if ( outer [2] & 8 )
			map.chr_and = (2 << (outer [2] & 7)) - 1;
		else if ( mapper == 372 && outer [2] )
			map.chr_and = 0;
		map.chr_or = outer [0] | (outer [2] << 4 & 0xF00);
		if ( mapper == 372 && (outer [2] & 0x20) )
			map.chr_ram = 2;
		break;
	
	case 287:
	case 291:
		if ( mapper == 291 )
		{
			OUTER_PRG( 0x0F, reg >> 2 & 0x10 );
			map.chr_or = reg << 2 & 0x100;
			if ( reg & 0x20 )
				OUTER_32K( (reg >> 1 & 3) | (reg >> 4 & 4) );
			break;
		}
		OUTER_PRG( 0x0F, reg << 4 & 0x30 );
		map.chr_or = reg << 7 & 0x180;
		if ( reg & (8 | (jumpers << 2 & 4)) )
			OUTER_32K( (reg >> 4 & 3) | (reg << 2 & 0x0C) );
		break;
	
	case 313: {
		int const game = jumpers & 3;
		int const more = (submapper == 1 || submapper == 3) || (submapper == 4 && !game);
		OUTER_PRG( more ? 0x1F : 0x0F, (submapper == 4) ? (game + 1) << 4 : game << (more ? 5 : 4) );
		if ( submapper == 4 && !game )
			map.prg_or = 0;
		if ( submapper == 2 || submapper == 3 )
			OUTER_CHR( 0xFF, game << 8 );
		else
			OUTER_CHR( 0x7F, game << 7 );
		break;
	}
	
	case 315:
		OUTER_PRG( 0x0F, reg << 3 & 0x30 );
		map.chr_or = (reg << 8 & 0x100) | (reg << 6 & 0x80) | (reg << 3 & 0x40);
		break;
	
	case 321:
		OUTER_PRG( 0x0F, reg << 2 );
		OUTER_CHR( 0x7F, reg << 5 );
		if ( reg & 8 )
			OUTER_32K( (reg & 4) | (reg >> 4 & 3) );
		break;
	
	case 322: {
		int const game = (reg >> 3 & 3) | (reg >> 4 & 4);
		if ( !(reg & 0x20) )
		{
			OUTER_CHR( 0x7F, 0 );
			if ( reg & 3 )
				OUTER_32K( game << 2 | (reg >> 1 & 3) );
			else
				OUTER_16K( game << 3 | (reg & 7) );
			break;
		}
		OUTER_PRG( (reg & 0x80) ? 0x1F : 0x0F, game << ((reg & 0x80) ? 5 : 4) );
		OUTER_CHR( (reg & 0x80) ? 0xFF : 0x7F, game << ((reg & 0x80) ? 8 : 7) );
		break;
	}
	
	case 327:
		OUTER_PRG( (reg & 8) ? 0x1F : 0x0F, reg << 4 & 0x70 );
		map.chr_and = ((reg & 0x28) == 0x28) ? 0xFF : 0x7F;
		map.chr_or  = reg << 7 & 0x380;
		if ( reg & 0x10 )
			map.chr_ram = 2;
		if ( submapper == 1 && (reg & 8) )
			map.nametables = (outer_chr_bank( m, 0 ) & 0x80) ? nt_one : nt_zero;
		break;
	
	case 333:
		OUTER_PRG( 0x0F, reg << 2 & 0x30 );
		OUTER_CHR( 0x7F, reg << 5 & 0x180 );
		if ( submapper != 1 && !(reg & 0x10) )
			OUTER_32K( reg & 0x0F );
		break;
	
	case 334: OUTER_32K( reg >> 1 ); break;
	
	case 339: {
		static uint8_t const nrom_256 [5] = { 0, 4, 0x11, 0x18, 0x14 };
		OUTER_PRG( 0x0F, reg << 1 & 0x30 );
		OUTER_CHR( 0x7F, reg << 4 & 0x180 );
		if ( (submapper == 2 || submapper == 3) && (reg & 0x80) )
			OUTER_JUMPERS( 3 );
		if ( reg & 0x20 )
			break;
		if ( (submapper == 0) ? (reg & 6) == 6 : submapper < 5 && (reg & nrom_256 [submapper]) )
			OUTER_32K( reg >> 1 & 0x0F );
		else
			OUTER_16K( reg & 0x1F );
		break;
	}
	
	case 344:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( (reg & 4) ? 0xFF : 0x7F, reg << 7 );
		if ( reg & 4 )
		{
			OUTER_KEEP( 0, 3 );
			map.prg_and = 0xFF;
		}
		map.open = (reg & 8) && (jumpers & 1);
		break;
	
	case 345:
		OUTER_PRG( 0x0F, reg >> 2 & 0x30 );
		if ( !(reg & 0x0C) )
			OUTER_32K( (reg >> 4 & 0x0C) | (reg & 3) );
		map.chr_8k = 0;
		if ( reg & 0x20 )
			map.nametables = (reg & 0x10) ? nt_one : nt_zero;
		break;
	
	case 348:
		OUTER_PRG( 0x0F, reg << 2 & 0x30 );
		OUTER_CHR( 0x7F, reg << 5 & 0x180 );
		break;
	
	case 353: OUTER_CHR( 0x7F, reg << 7 ); break;
	
	case 361:
	case 366:
		OUTER_PRG( 0x0F, reg );
		OUTER_CHR( 0x7F, reg << 3 );
		break;
	
	case 364:
		OUTER_PRG( (reg & 0x20) ? 0x0F : 0x1F, reg >> 1 & 0x20 );
		OUTER_CHR( (reg & 0x20) ? 0x7F : 0xFF, reg << 4 & 0x100 );
		break;
	
	case 367:
		OUTER_PRG( (reg & 2) ? 0x0F : 0x1F, reg << 4 );
		OUTER_CHR( (reg & 2) ? 0x7F : 0xFF, reg << 7 );
		if ( submapper != 1 )
			break;
		if ( (reg & 3) == 3 )
		{
			map.prg_and &= ~0x0C;
			map.prg_or  |= reg >> 2 & 0x0C;
		}
		else if ( reg & jumpers & 1 )
			map.prg_and &= ~4;
		break;
	
	case 370:
		map.prg_and = (reg & 0x20) ? 0x0F : 0x1F;
		map.prg_or  = reg << 1 & 0x70;
		break;
	
	case 376: {
		int const bank = (reg & 7) | (reg >> 3 & 8) | (outer [1] << 4 & 0x10);
		OUTER_PRG( 0x0F, 0 );
		map.prg_or = bank << 1;
		OUTER_CHR( 0x7F, (reg << 1 & 0x80) | (outer [1] << 8 & 0x100) );
		if ( !(reg & 0x80) )
			break;
		if ( reg & 0x20 )
			OUTER_32K( bank >> 1 );
		else
			OUTER_16K( bank );
		break;
	}
	
	case 391:
		OUTER_PRG( (reg & 8) ? 0x0F : 0x1F, reg << 4 & 0x30 );
		OUTER_CHR( (reg & 0x40) ? 0x7F : 0xFF, (reg << 3 & 0x80) | (outer [1] << 8 & 0x100) );
		if ( reg & 0x20 )
			OUTER_KEEP( 1, reg >> 1 & 2 );
		break;
	
	case 393:
		OUTER_PRG( 0x0F, reg << 4 );
		map.chr_or  = reg << 8;
		map.chr_ram = reg >> 3 & 1;
		if ( (reg & 0x30) == 0x20 )
			OUTER_KEEP( 0, 3 );
		if ( (reg & 0x30) == 0x30 )
			OUTER_FIXED( reg << 3 | (outer [1] & 7), reg << 3 | 7 );
		break;
	
	case 395:
		OUTER_PRG( (outer [1] & 8) ? 0x0F : 0x1F, (reg << 1 & 0x60) | (reg << 4 & 0x80) );
		map.prg_or |= outer [1] << 4 & 0x10;
		map.chr_and = (outer [1] & 0x40) ? 0x7F : 0xFF;
		map.chr_or  = (outer [1] << 3 & 0x80) | (reg << 4 & 0x300) | (outer [1] << 5 & 0x400);
		break;
	
	case 401: {
		int const pads = (jumpers + 7) & 7;
		map.prg_and = ~outer [3] & 0x1F;
		map.prg_or  = (outer [1] & 0x1F) | (outer [2] & 0x80) |
				((pads & 2) ? outer [2] & 0x20 : outer [1] >> 1 & 0x20) |
				((pads & 4) ? outer [2] & 0x40 : outer [1] << 1 & 0x40);
		map.chr_and = 0xFF >> (~outer [2] & 0x0F);
		map.chr_or  = reg | (outer [2] << 4 & 0xF00);
		map.open    = (pads & 1) && (outer [1] & 0x80);
		break;
	}
	
	case 412: {
		int const r1 = outer [1];
		OUTER_PRG( 0x0F | ((r1 & 2) ? 0 : 0x20) | ((r1 & 0x10) ? 0 : 0x10), (r1 >> 2 & 0x10) | (r1 << 3 & 0x20) );
		OUTER_CHR( (r1 & 0x20) ? 0x7F : 0xFF, (r1 & 0x80) | (r1 << 5 & 0x100) );
		if ( !(outer [2] & 2) )
			break;
		if ( outer [2] & 4 )
			OUTER_32K( outer [2] >> 4 );
		else
			OUTER_16K( outer [2] >> 3 );
		map.chr_8k = reg >> 2;
		break;
	}
	
	case 420:
		map.prg_and = (reg & 0x20) ? 0x0F : (outer [3] & 0x20) ? 0x1F : 0x3F;
		map.prg_or  = outer [3] << 3 & 0x20;
		map.chr_and = (outer [1] & 0x80) ? 0x7F : 0xFF;
		map.chr_or  = (outer [1] << 1 & 0x100) | (outer [1] << 5 & 0x80);
		if ( reg & 0x80 )
			OUTER_32K( (outer [2] >> 2 & 8) | (reg >> 1 & 7) );
		break;
	
	case 430:
		OUTER_PRG( 0x0F, reg << 4 & 0x30 );
		OUTER_CHR( (reg & 4) ? 0x7F : 0xFF, reg << 6 );
		break;
	
	case 432:
		OUTER_PRG( (outer [1] & 2) ? 0x0F : 0x1F, (outer [1] << 4 & 0x10) | (outer [1] << 1 & 0x60) );
		map.wide = submapper == 3 && (outer [1] & 0x20);
		OUTER_CHR( map.wide ? 0x1FF : (outer [1] & 4) ? 0x7F : 0xFF,
				(outer [1] << 7 & 0x80) | (outer [1] << 5 & 0x100) | (outer [1] << 4 & 0x200) );
		if ( outer [1] & 0x40 )
			OUTER_KEEP( 1, (outer [1] & (submapper == 2 ? 0x20 : 0x80)) ? 3 : 1 );
		if ( (submapper == 1) ? outer [1] & 0x20 : reg & 1 )
		{
			if ( submapper != 4 )
				map.value = jumpers & 0x0F;
			else
				map.open = jumpers & 1;
		}
		break;
	
	case 441:
		OUTER_PRG( (reg & 8) ? 0x0F : 0x1F, reg << 4 & 0x30 );
		OUTER_CHR( (reg & 0x40) ? 0x7F : 0xFF, reg << 3 & 0x180 );
		if ( reg & 4 )
			OUTER_KEEP( 1, 2 );
		break;
	
	case 443:
	case 444:
		if ( mapper == 443 )
		{
			OUTER_PRG( 0x0F, (reg << 4 & 0x20) | (reg & 0x10) );
			map.chr_or = reg << 8;
		}
		else
		{
			OUTER_PRG( (submapper & 4) && (reg & 2) ? 0x1F : 0x0F, reg << 4 );
			OUTER_CHR( (submapper & 1) ? 0xFF : 0x7F, ((submapper & 1) ? 0 : reg << 7 & 0x80) |
					(reg << ((submapper & 2) ? 4 : 7) & 0x100) );
		}
		if ( reg & 4 )
			OUTER_KEEP( 1, (reg & 8) ? 0 : 2 );
		if ( (reg & 0x0C) == 8 )
			map.value = jumpers & (mapper == 443 ? 15 : 3);
		break;
	
	case 455:
		if ( !(reg & 1) )
		{
			OUTER_PRG( 0x1F, reg >> 1 );
			OUTER_CHR( (outer [1] & 2) ? 0x7F : 0xFF, outer [1] << 6 );
		}
		else if ( reg & 2 )
			OUTER_32K( reg >> 3 );
		else
			OUTER_16K( reg >> 2 );
		break;
	
	case 456:
	case 616:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( 0x7F, reg << 7 );
		if ( mapper == 616 )
			map.chr_ram = reg >> 2 & 1;
		break;
	
	case 457:
		OUTER_PRG( (reg & 8) ? 0x1F : 0x0F, reg << 4 & 0x70 );
		OUTER_CHR( (reg & 8) ? 0xFF : 0x7F, reg << 7 );
		break;
	
	case 458:
		if ( reg & (submapper == 1 ? 8 : 0x10) )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		OUTER_CHR( 0x7F, reg << 4 );
		if ( submapper == 1 && (reg & 0x80) )
			OUTER_JUMPERS( 0x0F );
		if ( submapper != 1 && (reg & 0x20) )
			OUTER_JUMPERS( 1 );
		break;
	
	case 460:
		OUTER_PRG( 0x0F, reg << 4 );
		if ( reg & 4 )
		{
			map.wide    = 1;
			map.chr_and = 0x1FF;
		}
		else
			map.chr_ram = 1;
		if ( reg & 8 )
			OUTER_KEEP( 1, (reg & 0x10) ? 3 : 1 );
		if ( reg & (submapper == 1 ? 0x20 : 0x80) )
			OUTER_JUMPERS( 1 );
		break;
	
	case 467:
		if ( reg & 0x20 )
			OUTER_PRG( (reg & 0x40) ? 0x0F : 3, (reg << 1 & 0x3C) | 0x40 );
		else
			OUTER_16K( reg & 0x1F );
		break;
	
	case 473:
		OUTER_PRG( 0, 0x3F );
		if ( reg & 0x20 )
			OUTER_PRG( 0xFF >> (7 - (reg & 7)), outer [1] | outer [2] << 8 );
		if ( !(reg & 0x80) )
			map.chr_8k = outer [3];
		break;
	
	case 474:
		if ( reg & 4 )
			OUTER_16K( (reg >> 3 & 0x1F) | (reg << 5 & 0x20) );
		else
			OUTER_32K( (reg >> 4 & 0x0F) | (reg << 4 & 0x10) );
		map.chr_or = reg << 7 & 0x100;
		break;
	
	case 475:
		OUTER_PRG( 0x0F, reg << 4 & 0xF0 );
		OUTER_CHR( 0x7F, reg << 7 & 0x180 );
		if ( !(jumpers & 1) )
		{
			OUTER_32K( (reg >> 4 & 3) | 0x10 );
			map.chr_or = 0x200;
		}
		else if ( (reg & 3) == 3 )
			OUTER_32K( (reg << 2 & 0x0C) | (reg >> 2 & 3) );
		break;
	
	case 478:
		OUTER_PRG( (reg & 0x0C) == 0x0C ? 3 : 0x0F, reg << 2 );
		OUTER_CHR( (reg & 0x0C) == 0x0C ? 0x1F : 0x7F, reg << 5 );
		break;
	
	case 480: {
		static uint8_t const prg_games [3] [2] = { { 0x20, 0x20 }, { 0x1F, 0x1F }, { 0x0E, 0x0E } };
		int const type = (submapper < 3) ? submapper : 0;
		int const chr_more = (type == 0) ? reg & 0x20 : (type == 1) ? (reg & 0x1F) == 0x19 :
				(reg & 0x0F) == 3 || (reg & 0x0F) == 0x0F;
		OUTER_PRG( (reg & prg_games [type] [0]) == prg_games [type] [1] ? 0x1F : 0x0F, reg << 4 );
		OUTER_CHR( chr_more ? 0xFF : 0x7F, reg << 7 );
		if ( type == 1 )
			map.chr_ram = reg >> 5 & 1;
		if ( type == 2 && (reg & 0x20) )
			OUTER_32K( (outer [1] & 3) | (reg << 2 & ~3) );
		break;
	}
	
	case 484: OUTER_PRG( (reg & 0x80) ? 0x1F : 0x3F, reg << 5 & 0x20 ); break;
	
	case 490:
	case 503:
		if ( reg & (mapper == 490 ? 0x20 : 0x10) )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		OUTER_CHR( (mapper == 490) ? 0xFF : 0x7F, reg << 4 );
		if ( reg & (mapper == 490 ? 0x80 : 0x20) )
			OUTER_JUMPERS( mapper == 490 ? 1 : 3 );
		break;
	
	case 504:
		OUTER_PRG( (reg & 2) ? 0x0F : 0x1F, reg << 4 );
		OUTER_CHR( (reg & 2) ? 0x7F : 0xFF, reg << 7 );
		if ( (reg & 0x0B) == 3 )
			OUTER_KEEP( 1, 1 );
		break;
	
	case 505:
		if ( reg & 1 )
			OUTER_PRG( 0x1F, reg & 0x60 );
		else
			OUTER_32K( outer [1] << 6 | reg >> 2 );
		OUTER_CHR( (outer [1] & 1) ? 0x7F : 0xFF, 0 );
		map.chr_or = (outer [1] << 7 & 0x100) | (reg & 0x80);
		break;
	
	case 506:
		OUTER_PRG( (reg & 3) == 3 ? 0x1F : 0x0F, (reg << 5 & 0x20) | (reg << 3 & 0x10) );
		OUTER_CHR( (reg & 3) ? 0x7F : 0xFF, (reg << 7 & 0x100) | (~reg & 1) << 7 );
		break;
	
	case 507:
		OUTER_PRG( (reg & 0x20) ? 0x0F : 0x1F, reg );
		OUTER_CHR( (reg & 0x20) ? 0x7F : 0xFF, reg << 3 );
		break;
	
	case 508: {
		int const bank = (reg & 0x0F) | (reg >> 2 & ~0x0F);
		if ( reg & 0x80 )
			OUTER_PRG( 0x1F, reg >> 1 );
		else if ( reg & 0x20 )
			OUTER_32K( bank >> 1 );
		else
			OUTER_16K( bank );
		map.chr_8k = 0;
		break;
	}
	
	case 509:
		OUTER_PRG( (reg & 0x10) ? 0x1F : 0x0F, reg << 1 );
		OUTER_CHR( (reg & 0x10) ? 0xFF : 0x7F, reg << 4 );
		if ( reg & 0x20 )
			break;
		if ( reg & 6 )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		break;
	
	case 510:
		OUTER_PRG( (reg & 0x20) ? 0x0F : 0x1F, (reg << 2 & 0x20) | (reg >> 2 & 0x10) );
		OUTER_CHR( (reg & 1) ? 0xFF : 0x7F, (reg << 6 & 0x180) );
		break;
	
	case 511:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( (submapper == 1) ? 0x7F : 0xFF, reg << 7 );
		if ( reg & 4 )
			OUTER_KEEP( 1, (reg & 2) ? 1 : 3 );
		if ( reg & 8 )
			OUTER_JUMPERS( 3 );
		break;
	
	case 512:
		OUTER_PRG( 0x3F, 0 );
		if ( reg == 1 )
			map.nametables = nt_four;
		break;
	
	case 516:
		OUTER_PRG( 0x0F, reg << 4 & 0x30 );
		OUTER_CHR( 0x7F, reg << 5 & 0x180 );
		break;
	
	case 536: {
		int const bank = (reg & 0x1F) | (reg >> 1 & 0x20);
		if ( reg & 0x80 )
			OUTER_PRG( 0x0F, 0 );
		else if ( reg & 0x20 )
			OUTER_32K( bank >> 1 );
		else
			OUTER_16K( bank );
		map.prg_or = bank << 2;
		map.chr_8k = 0;
		break;
	}
	
	case 545: OUTER_CHR( 0x7F, 0 ); map.chr_or = reg << 7 | (~reg & 4) << 4; break;
	
	case 566:
		OUTER_PRG( (reg & 4) ? 0x0F : 0x1F, (reg << 4 & 0x10) | (reg << 2 & 0x20) | (reg << 1 & 0xC0) );
		OUTER_CHR( (reg & 2) ? 0x7F : 0xFF, (reg << 7 & 0x80) | (reg << 4 & 0x700) );
		if ( reg & 0x80 )
			map.nametables = (outer_chr_bank( m, 0 ) & 0x80) ? nt_one : nt_zero;
		break;
	
	case 567:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( 0x7F, reg << 7 & 0x380 );
		if ( reg == 8 )
			OUTER_KEEP( 1, 3 );
		if ( reg == 0x0F )
		{
			map.wide = 1;
			OUTER_CHR( 0x1FF, 0x400 );
		}
		break;
	
	case 568:
		if ( submapper == 1 )
		{
			OUTER_PRG( 0x0F, (reg & 0x20) | (reg << 1 & 0x10) );
			OUTER_CHR( 0x7F, reg << 3 & 0x180 );
			map.open = (jumpers << 6 & 0xC0) & reg;
		}
		else
		{
			OUTER_PRG( (reg & 0x20) ? 0x1F : 0x0F, reg << 1 );
			OUTER_CHR( (reg & 0x20) ? 0xFF : 0x7F, reg << 4 );
			if ( reg & 0x40 )
				OUTER_JUMPERS( 0x0F );
		}
		if ( reg & 2 )
			OUTER_KEEP( 0, (reg & 1) ? 3 : 1 );
		break;
	
	case 569:
		map.wide = reg & 4;
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( (reg & 4) ? 0x1FF : (reg & 2) ? 0xFF : 0x7F, reg << 7 );
		if ( reg & 8 )
			OUTER_KEEP( 0, 3 );
		break;
	
	case 572:
		OUTER_PRG( 0x1F, reg << 5 );
		OUTER_CHR( 0x7F, reg << 7 );
		break;
	
	case 578:
		OUTER_PRG( (reg & 6) == 6 ? 0x1F : 0x0F, reg << 4 );
		OUTER_CHR( (reg & 6) == 6 ? 0xFF : 0x7F, reg << 7 );
		break;
	
	case 596:
		OUTER_PRG( (reg & 4) ? 0x1F : 0x0F, reg << 4 );
		OUTER_CHR( 0x7F, reg << 7 );
		break;
	
	case 597:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( (reg & 1) ? 0xFF : 0x7F, (reg << 6 & 0x80) | ((reg & 3) == 1 ? 0x100 : 0) );
		if ( reg & 4 )
			OUTER_KEEP( 0, (reg & 0x10) ? 1 : 3 );
		if ( reg & 0x20 )
			OUTER_JUMPERS( 1 );
		break;
	
	case 618:
		if ( submapper == 2 )
		{
			OUTER_PRG( 0x0F, reg << 3 & 0x30 );
			OUTER_CHR( (outer [1] & 4) ? 0xFF : (reg & 0x80) ? 0x3F : 0x7F,
					(reg << 5 & 0x100) | (reg << 1 & 0x80) | (reg >> 1 & 0x40) );
			if ( outer [1] & 4 )
				OUTER_32K( (reg << 1 & 0x0C) | (reg >> 4 & 1) | (reg << 1 & 2) );
			if ( outer [1] & 8 )
				map.nametables = (outer_chr_bank( m, 0 ) & 0x80) ? nt_one : nt_zero;
			break;
		}
		if ( submapper == 1 )
			OUTER_PRG( 0x0F, reg << 4 );
		else if ( reg & 2 )
			OUTER_PRG( 0x0F, (reg >> 1 & 0x20) | (reg << 2 & 0x10) );
		else
			OUTER_32K( (reg >> 3 & 8) | (reg & 4) | (reg >> 4 & 1) | (reg << 1 & 2) );
		if ( reg & 0x80 )
		{
			map.wide = 2;
			OUTER_CHR( 0x1FF, 0x200 );
		}
		else
			OUTER_CHR( 0xFF, reg << (submapper == 1 ? 7 : 6) & 0x100 );
		break;
	
	case 620:
		if ( reg & 0x40 )
			OUTER_16K( (reg >> 3 & 0x0E) | reg >> 7 );
		else
			OUTER_32K( reg >> 4 & 7 );
		OUTER_CHR( 0x7F, reg << 1 & 0x80 );
		break;
	
	case 629:
		OUTER_PRG( 0x0F, 0 );
		OUTER_CHR( 0x7F, reg << 1 );
		if ( jumpers & 1 )
		{
			OUTER_32K( reg >> 4 | 4 );
			OUTER_CHR( 0x7F, reg << 1 | 0x80 );
		}
		break;
	
	case 630:
		OUTER_PRG( 0x0F, reg << 3 );
		OUTER_CHR( 0x7F, reg << 6 );
		if ( reg & 8 )
			OUTER_KEEP( 1, 3 );
		else if ( reg & 4 )
		{
			OUTER_KEEP( 1, 1 );
			map.prg_and &= ~2;
			map.prg_or  |= reg << 1 & 2;
		}
		break;
	
	case 631:
		OUTER_PRG( 0x0F, reg >> 2 & 0x30 );
		OUTER_CHR( (reg & 0x10) ? 0xFF : (reg & 0x20) ? 0x3F : 0x7F, (reg << 7 & 0x180) | (reg << 1 & 0x40) );
		break;
	}
	
	for ( i = 0; i < 4; i++ )
		prg [i] = outer_prg_bank( m, i );
	for ( i = 0; i < 8; i++ )
		chr [i] = outer_chr_bank( m, i );
	if ( mapper == 325 ) /* lines of data are swapped */
	{
		for ( i = 0; i < 4; i++ )
			prg [i] = (prg [i] & 3) | (prg [i] >> 1 & 4) | (prg [i] << 1 & 8);
		for ( i = 0; i < 8; i++ )
			chr [i] = (chr [i] & 0xDD) | (chr [i] >> 4 & 2) | (chr [i] << 4 & 0x20);
	}
	outer_combine( &map, prg, chr );
	
	/* those that don't fit into this */
	switch ( mapper )
	{
	case 262:
		for ( i = 0; i < 4; i++ )
		{
			static uint8_t const bits [4] = { 3, 2, 0, 1 };
			int const high = (reg >> bits [i] & 1) << 8;
			chr [i * 2]     |= high;
			chr [i * 2 + 1] |= high;
		}
		break;
	
	case 268: mapper268_map( m, &map, prg, chr ); break;
	
	case 292:
		prg [0] = reg & 0x1F;
		for ( i = 0; i < 8; i++ )
			chr [i] = (i < 2) ? (s->banks [0] >> 1 ^ outer [1]) << 1 | i :
					(i < 4) ? ((s->banks [1] >> 1) | (outer [2] << 1 & 0x80)) << 1 | (i & 1) :
					(outer [2] & 0x3F) << 2 | (i & 3);
		break;
	
	case 315:
	case 348:
		if ( (mapper == 315) ? reg & 8 : (reg & 0x0C) == 0x0C )
			for ( i = 0; i < 2; i++ )
				prg [i + 2] = (outer_prg_bank( m, i ) & 0x0F) | 0x32;
		break;
	
	case 344:
		if ( reg & 4 )
			for ( i = 0; i < 4; i++ )
				prg [i] |= reg << 4;
		break;
	
	case 353:
		for ( i = 0; i < 4; i++ )
		{
			int const high = s->banks [0] & 0x80;
			if ( reg == 2 )
				prg [i] = (prg [i] & 0x0F) | high >> 3 | 0x40;
			else if ( reg == 3 && !high )
				prg [i] = (i & 2) ? s->banks [6 | (i & 1)] | 0x70 : prg [i];
			else
				prg [i] = (prg [i] & 0x1F) | reg << 5;
		}
		if ( reg == 2 && (s->banks [0] & 0x80) )
			map.chr_ram = 1;
		break;
	
	case 370:
		for ( i = 0; i < 8; i++ )
		{
			int const bank = outer_chr_bank( m, i );
			int const mask = (reg & 4) && !((reg & 7) == 6 && (bank & 0x80)) ? 0x7F : 0xFF;
			chr [i] = (bank & mask) | (reg << 7 & 0x380);
		}
		break;
	
	case 399:
		for ( i = 0; i < 8; i++ )
			chr [i] = s->banks [i >> 2] << 2 | (i & 3);
		prg [0] = (submapper == 1) ? s->banks [6] << 1 : 0;
		prg [1] = (submapper == 1) ? s->banks [6] << 1 | 1 : s->banks [6];
		prg [2] = s->banks [7];
		prg [3] = 0xFF;
		break;
	
	case 422:
	case 534:
		mapper422_map( m, &map, prg );
		for ( i = 0; i < 8; i++ )
			chr [i] = (map.chr_8k >= 0) ? map.chr_8k * 8 + i : (outer_chr_bank( m, i ) & map.chr_and) | map.chr_or;
		break;
	
	case 430:
		if ( reg & 8 )
			for ( i = 0; i < 4; i++ )
				prg [i] = (reg << 4 & 0x30) | (s->banks [6 | (i & 1)] & 0x0D) | (i & 2);
		break;
	
	case 467:
		for ( i = 0; i < 4; i++ )
		{
			int const bank = outer_chr_bank( m, (i & 2) << 1 | (i & 1) );
			int const two  = (reg & 0x40) ? bank | 0x100 : (bank & ~3) | i;
			chr [i * 2]     = two << 1;
			chr [i * 2 + 1] = two << 1 | 1;
		}
		break;
	
	case 480:
		if ( submapper == 2 && (reg & 0x10) )
			for ( i = 0; i < 4; i++ )
			{
				static uint8_t const from [4] = { 0, 1, 2, 5 };
				int const two = (i == 0) ? s->banks [0] & 0xFE : (i == 1) ? s->banks [1] | 1 : s->banks [from [i]];
				chr [i * 2]     = (two | 0x400) << 1;
				chr [i * 2 + 1] = (two | 0x400) << 1 | 1;
			}
		break;
	
	case 512:
		if ( reg & 2 )
			for ( i = 0; i < 8; i++ )
				chr [i] = ~(i & 3);
		break;
	
	case 513:
		for ( i = 0; i < 2; i++ )
			prg [i] = (outer [1] & 0xC0) | (outer_prg_bank( m, i ) & 0x3F);
		prg [2] = (s->mode & 0x40) ? (outer [1] & 0xC0) | (s->banks [6] & 0x3F) : 62;
		if ( s->mode & 0x40 )
			prg [0] = 62;
		prg [3] = 63;
		break;
	
	case 545:
		for ( i = 0; i < 4; i++ )
			prg [i] = (prg [i] & 0x0F) | (((reg & 8) && !(prg [i] & 0x10)) ? 0x40 : reg << 4 & 0x30);
		break;
	}
	
	if ( mapper == 373 && map.from == 1 )
	{
		prg [2] |= 2;
		prg [3] |= 2;
	}
	if ( mapper == 555 && (reg & 6) == 2 )
		for ( i = 0; i < 8; i++ )
			if ( outer_chr_bank( m, i ) & 0x40 )
				chr [i] = ~(outer_chr_bank( m, i ) & 7);
	if ( map.chr_ram == 2 )
		for ( i = 0; i < 8; i++ )
			chr [i] = ~(outer_chr_bank( m, i ) & 7);
	
	if ( map.nametables )
		;
	else if ( (mapper == 370) ? (reg & 7) == 1 : mapper == 353 && !reg ) /* as TxSROM */
		mirror_manual( m, outer_chr_bank( m, 0 ) >> 7, outer_chr_bank( m, 1 ) >> 7,
				outer_chr_bank( m, 2 ) >> 7, outer_chr_bank( m, 3 ) >> 7 );
	else if ( !(nes_cart_mirroring( m->cart ) & 8) )
		MIRROR_HV( m, s->mirror & 1 )
	
	outer_set( m, &map, prg, chr );
	
	if ( mapper == 268 )
		protect_chr_ram( m, (submapper & ~1) == 8 && (reg & 0x10) );
	if ( mapper == 399 && submapper == 1 )
		set_prg_bank( m, 0x6000, bank_8k, -2 );
}

static void outer_board_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	outer_board_map( m );
}

static void outer_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	mmc3_state_t* const s = &m->u.mmc3.s;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 258: {
		static uint8_t const banks [8] [8] = {
			{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 2, 6, 1, 7, 3, 4, 5 }, { 0, 5, 4, 1, 7, 2, 6, 3 }, { 0, 6, 3, 7, 5, 2, 4, 1 },
			{ 0, 2, 5, 3, 6, 1, 7, 4 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }
		};
		static uint8_t const regs [8] [8] = {
			{ 0, 1, 2, 3, 4, 5, 6, 7 }, { 3, 2, 0, 4, 1, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 5, 0, 1, 2, 3, 7, 6, 4 },
			{ 3, 1, 0, 5, 2, 4, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 2, 3, 4, 5, 6, 7 }
		};
		int const reg = regs [outer [2] & 7] [(addr >> 12 & 6) | (addr & 1)];
		addr = 0x8000 | (nes_addr_t) (reg & 6) << 12 | (reg & 1);
		if ( !reg )
			data = (data & 0xC0) | banks [outer [2] & 7] [data & 7];
		break;
	}
	
	case 260:
		if ( outer [0] & 4 )
		{
			outer [4] = (uint8_t) data;
			outer_board_map( m );
			return;
		}
		break;
	
	case 263:
		if ( addr <= 0xA000 || (addr >= 0xC000 && addr <= 0xF000) )
			data = (data & 0xD8) | (data >> 4 & 2) | (data << 3 & 0x20) | (data >> 1 & 1) | (data << 2 & 4);
		if ( addr == 0x9000 || addr == 0xD000 || addr == 0xF000 )
			addr = (addr & 0xE000) | 1;
		break;
	
	case 325:
		addr = (addr & ~1u) | (addr >> 3 & 1) | (addr >= 0xC000 ? addr >> 2 & 1 : 0);
		break;
	
	case 333:
		if ( addr & 0x1000 )
		{
			outer [0] = (uint8_t) data;
			outer_board_map( m );
			return;
		}
		break;
	
	case 353:
		if ( addr & 0x80 )
		{
			outer [0] = (uint8_t) (addr >> 13 & 3);
			outer_board_map( m );
			return;
		}
		break;
	
	case 393: outer [1] = (uint8_t) data; break;
	
	case 399:
		if ( m->cart->submapper == 1 )
			addr = ((addr + 0x2000) & 0xFFFF) | 0x8000;
		if ( addr < 0xA000 )
		{
			s->banks [((addr & 1) ? 6 : 0) + (data >> 7)] = (uint8_t) data;
			outer_board_map( m );
			return;
		}
		break;
	
	case 422:
	case 534:
		if ( (outer [3] & 9) == 9 )
			addr = 0x8001;
		else if ( addr >= 0xC000 && nes_cart_mapper_code( m->cart ) == 534 )
			data ^= 0xFF;
		break;
	
	case 467:
		if ( (addr & 0xF000) == 0x9000 )
		{
			outer [0] = (uint8_t) data;
			s->mirror = (uint8_t) (data >> 7);
			outer_board_map( m );
			return;
		}
		if ( addr < 0x9000 && !(addr & 1) )
			data &= 0x3F;
		break;
	
	case 473:
		if ( outer [0] & 0x40 )
			return;
		break;
	
	case 478:
		if ( !(outer [1] & 0x80) )
		{
			int i;
			for ( i = 0; i < 6; i++ )
				s->banks [i] = (uint8_t) ((s->banks [i] & ~0x18) | (data << 3 & 0x18));
			outer_board_map( m );
			return;
		}
		break;
	
	case 513:
		if ( (addr & 0xE001) == 0x8001 && (s->mode & 7) < 6 )
			outer [1] = (uint8_t) data;
		break;
	
	case 516:
		if ( addr & 0x10 )
			outer [0] = addr & 0x0F;
		break;
	
	case 545:
		if ( addr >= 0xF000 && (addr & 0x120) == 0x120 )
		{
			outer [0] = (uint8_t) data;
			outer_board_map( m );
			return;
		}
		break;
	
	case 578:
		if ( addr & 2 )
		{
			outer [0] = (uint8_t) data;
			outer_board_map( m );
			return;
		}
		break;
	}
	mmc3_write( m, time, addr, data );
	if ( addr < 0xC000 || nes_cart_mapper_code( m->cart ) == 393 || nes_cart_mapper_code( m->cart ) == 516 )
		outer_board_map( m );
}

static int outer_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const submapper  = m->cart->submapper;
	int const reg        = outer [0];
	int const ram_mode   = m->u.mmc3.s.sram_mode & 0xC0;
	int const low        = addr & 0xFF;
	int const mapper     = nes_cart_mapper_code( m->cart );
	int handled = 1;
	(void) time;
	
	if ( addr > 0x7FFF )
		return 0;
	
	switch ( mapper )
	{
	/* at $5000 */
	case 258:
		switch ( addr & 0xF007 )
		{
		case 0x5000: outer [0] = (uint8_t) data; break;
		case 0x5001: outer [1] = (uint8_t) data; break;
		case 0x5002: outer [3] = (uint8_t) data; break;
		case 0x5007: outer [2] = (uint8_t) data; break;
		default: return 0;
		}
		break;
	
	case 260:
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		if ( !(outer [5] & 0x80) )
		{
			outer [addr & 3] = (uint8_t) data;
			outer [5] = (uint8_t) data;
		}
		break;
	
	case 411:
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		if ( submapper == 2 || (addr & 0x800) )
			outer [addr & 1] = (uint8_t) data;
		break;
	
	case 555:
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		if ( !(addr & 0x800) )
		{
			m->emu->extra_ram [addr & 0x7FF] = (uint8_t) data;
			return 1;
		}
		outer [addr >> 10 & 1] = (uint8_t) data;
		if ( !(outer [0] & 8) )
			memset( outer + m555_time, 0, 4 );
		break;
	
	case 370:
	case 484:
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		if ( mapper == 370 )
			outer [0] = (uint8_t) low;
		else if ( !(reg & 0x80) )
			outer [0] = (uint8_t) data;
		break;
	
	case 473:
		if ( (addr & 0xF800) != 0x4800 )
			return 0;
		outer [addr & 3] = (uint8_t) data;
		break;
	
	/* four registers in turn */
	case 269:
	case 372:
	case 356:
	case 373:
	case 401:
	case 410: {
		int const locked = (mapper == 410) ? 0 : outer [3] & (mapper == 269 ? 0x80 : 0x40);
		if ( addr < 0x5000 || (mapper == 269 && addr >= 0x6000) || (mapper != 269 && mapper != 372 && addr < 0x6000) )
			return 0;
		if ( locked || (mapper == 356 && (ram_mode & 0x40)) )
			return addr < 0x6000;
		outer [outer [4] & 3] = (uint8_t) data;
		outer [4] = (outer [4] + 1) & 3;
		handled = (mapper != 401);
		break;
	}
	
	/* with A8, from $4100 */
	case 262:
		if ( addr != 0x4100 )
			return 0;
		outer [0] = (uint8_t) data;
		break;
	
	case 455:
	case 456:
	case 474:
	case 512:
	case 620:
		if ( addr < 0x4020 || (addr >= 0x6000 && mapper != 620) || !(addr & 0x100) )
			return 0;
		outer [0] = (uint8_t) data;
		outer [1] = (uint8_t) low;
		break;
	
	/* at $6000; some of 268 at $5000 */
	default:
		if ( addr < (mapper == 268 ? 0x5000u : 0x6000u) )
			return 0;
		switch ( mapper )
		{
		/* data */
		case 291:
		case 345:
		case 364:
		case 334:
			if ( mapper == 334 && (addr & 1) )
				return 1;
			outer [0] = (uint8_t) data;
			break;
		
		case 292:
			if ( addr >= 0x7000 )
				return 0;
			if ( !(addr & 1) )
				outer [0] = (uint8_t) data;
			break;
		
		case 259:
			if ( ram_mode & 0x80 )
				outer [0] = data & 0x0F;
			break;
		
		case 348:
			if ( (addr & 0xFF00) != 0x6800 )
				return 0;
			outer [0] = (uint8_t) data;
			break;
		
		case 457:
		case 631:
			if ( ram_mode == 0x80 )
				outer [0] = (uint8_t) data;
			break;
		
		case 629:
			if ( ram_mode == 0x80 )
				outer [0] = data & 0x30;
			break;
		
		case 321:
		case 361:
		case 507:
		case 508:
		case 578:
			if ( !(ram_mode & 0x40) )
				outer [0] = (uint8_t) data;
			break;
		
		case 510:
		case 596:
			if ( ram_mode & 0x40 )
				return 1;
			if ( (mapper == 510) ? reg : reg & 8 )
				return 0;
			outer [0] = (uint8_t) data;
			handled   = 0;
			break;
		
		case 392:
			if ( !(reg & 0x10) )
				outer [0] = (uint8_t) data;
			handled = 0;
			break;
		
		case 472: outer [0] = (uint8_t) ((reg & 0x80) | (data & 0x7F)); break;
		
		case 267:
		case 377:
			if ( !(reg & 0x80) )
				outer [0] = (uint8_t) data;
			break;
		
		case 536:
		case 537:
			if ( !(ram_mode & 0x40) )
				outer [addr & 1] = (uint8_t) data;
			break;
		
		case 618:
			if ( ram_mode == 0x80 )
			{
				outer [0] = (uint8_t) data;
				outer [1] = (uint8_t) low;
			}
			break;
		
		case 432:
			if ( !(ram_mode & 0x40) && !(submapper == 3 && (outer [1] & 0x80)) )
				outer [addr & 1] = (uint8_t) data;
			break;
		
		case 441:
			if ( !(reg & 0x80) )
				outer [0] = (uint8_t) ((submapper == 1) ? (data & ~4) | (low & 4) : data);
			handled = 0;
			break;
		
		case 376: outer [addr & 1] = (uint8_t) data; break;
		case 420: outer [addr & 3] = (uint8_t) data; break;
		
		case 391:
			if ( !(reg & 0x80) )
			{
				outer [0] = (uint8_t) data;
				outer [1] = (uint8_t) (addr >> 8);
			}
			break;
		
		case 395:
			if ( !(outer [1] & 0x80) )
				outer [addr >> 4 & 1] = (uint8_t) data;
			break;
		
		case 412:
			if ( !(outer [1] & 1) )
				outer [addr & 3] = (uint8_t) data;
			handled = 0;
			break;
		
		case 422:
		case 534:
			if ( submapper == 5 && !(addr & 3) && (data & 0x24) == 0x20 && (reg & 4) )
				outer [4] = (uint8_t) (outer [4] << 1 | (reg >> 1 & 1));
			if ( (submapper == 6 || submapper == 7) && !(addr & 3) && !(reg & 4) && (data & 4) )
				outer [4] = data & ~6 & 0xFF;
			if ( (addr & 3) == 2 )
			{
				int const mask = ((outer [2] & 0x80) ? 0x0F : 0xFF) & ~(outer [2] >> 3 & 0x0E);
				outer [2] = (uint8_t) ((outer [2] & ~mask) | (data & mask));
			}
			else if ( !(outer [3] & 0x80) )
				outer [addr & 3] = (uint8_t) data;
			handled = 0;
			break;
		
		case 268: {
			int const index = addr & 7;
			int const at_5000 = submapper & 1;
			if ( at_5000 == (addr >= 0x6000) )
				return 0;
			handled = at_5000;
			if ( (outer [3] & 0x80) && index != 2 )
				break;
			if ( index == 2 )
			{
				if ( outer [2] & 0x80 )
					data = (data & 0x0F) | (outer [2] & 0xF0);
				data &= (~outer [2] >> 3 & 0x0E) | 0xF1;
			}
			if ( (submapper & ~1) == 8 && index == 1 && (data & 0x0C) == 0x0C )
				outer [6] = (uint8_t) data;
			if ( index <= 5 )
				outer [index] = (uint8_t) data;
			break;
		}
		
		case 475: outer [0] = (uint8_t) ((outer [7] & 1) ? low : data); break;
		
		case 478:
			if ( outer [1] & 0x60 )
			{
				outer [0] = (uint8_t) low;
				outer [1] = (uint8_t) data;
			}
			break;
		
		/* address */
		case 315:
			if ( (addr & 0xFF00) != 0x6800 )
				return 0;
			outer [0] = (uint8_t) low;
			break;
		
		case 327:
			if ( ram_mode != 0x80 || (reg & 7) )
				return 0;
			outer [0] = addr & 0x3F;
			break;
		
		case 344:
		case 430:
		case 460:
		case 567:
		case 569:
		case 597:
		case 616:
		case 630:
			if ( ram_mode == 0x80 )
				outer [0] = (uint8_t) low;
			break;
		
		case 367:
			if ( ram_mode == 0x80 )
				outer [0] = (uint8_t) (low | (submapper == 0 && (low & outer [7] & 1) ? 2 : 0));
			break;
		
		case 366:
		case 509:
			if ( ram_mode & 0x40 )
				return 1;
			if ( reg & (mapper == 366 ? 0x80 : 0x20) )
				return 0;
			outer [0] = (uint8_t) low;
			handled   = 0;
			break;
		
		case 572:
			if ( !(ram_mode & 0x40) && !(reg & 8) )
				outer [0] = (uint8_t) low;
			break;
		
		case 505:
			if ( !(ram_mode & 0x40) )
			{
				outer [0] = (uint8_t) (low ^ 0x1C);
				outer [1] = (uint8_t) (addr >> 8);
			}
			break;
		
		case 458:
		case 490:
		case 503:
		case 504:
		case 506:
		case 511:
		case 566:
		case 568:
			if ( !(ram_mode & 0x40) )
				outer [0] = (uint8_t) low;
			break;
		
		case 480:
			if ( submapper == 2 && (reg & 0x30) )
				outer [1] = (uint8_t) ((addr & 0x100) ? low >> 4 : (data << 1 & 2) | (data >> 4 & 1));
			else
				outer [0] = (uint8_t) low;
			break;
		
		default: /* 287, 322, 339, 393, 443, 444 */
			outer [0] = (uint8_t) low;
			break;
		}
		break;
	}
	outer_board_map( m );
	return handled;
}

static int outer_board_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const jumpers    = outer [7];
	(void) time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 258:
		if ( (addr & 0xF000) == 0x5000 )
		{
			/* an answer for each game */
			static uint8_t const answers [8] [8] = {
				{ 0 }, { 0, 0, 0, 0, 0, 0, 3, 0 }, { 0, 0, 0, 0, 3, 4, 0, 0 }, { 0, 0, 0, 1, 0, 4, 5, 0 },
				{ 0 }, { 0 }, { 0 }, { 0, 0, 0, 1, 2, 4, 0x0F, 0 }
			};
			return answers [outer [3] & 7] [addr & 7] | 0x50;
		}
		break;
	
	case 260:
		if ( (addr & 0xF000) == 0x5000 )
			return jumpers & 0x0F;
		break;
	
	case 262:
		if ( addr == 0x4100 )
			return (jumpers & 1) ? 0xFF : 0;
		break;
	
	case 292: /* takes what the game left in RAM */
		if ( (addr & 0xF000) != 0x6000 )
			break;
		if ( !(addr & 1) )
		{
			if ( (outer [0] & 0xE0) == 0xC0 )
				outer [1] = m->emu->cpu.low_mem [0x6A];
			else
				outer [2] = m->emu->cpu.low_mem [0xFF];
			outer_board_map( m );
		}
		return 0;
	
	case 334:
		if ( addr >= 0x6000 )
			return (int) (addr >> 8 & 0xFE) | ((addr & 2) ? jumpers & 1 : (int) (addr >> 8 & 1));
		break;
	
	case 373:
		if ( (addr & 0xF000) == 0x5000 )
			return addr >> 8 | ((addr & ((0x20 << (jumpers & 7)) - 1)) != 0);
		break;
	
	case 411:
		if ( (addr & 0xF000) == 0x5000 )
			return jumpers;
		break;
	
	case 472:
		if ( addr >= 0x6000 )
			return outer [0];
		break;
	
	case 555:
		if ( (addr & 0xF000) != 0x5000 )
			break;
		if ( addr & 0x800 )
			return 0x5C | (retro_get_unaligned_32le( outer + m555_time ) >= m555_limit ? 0x80 : 0);
		return m->emu->extra_ram [addr & 0x7FF];
	
	case 370:
		if ( (addr & 0xF000) == 0x5000 )
			return (jumpers & 1) ? 0 : 0x80;
		break;
	
	case 372:
		if ( (addr & 0xF000) == 0x5000 )
			return addr >> 8 | ((addr & ((0x20 << (jumpers & 7)) - 1)) != 0);
		break;
	
	case 412:
		if ( addr >= 0x5000 )
			return jumpers;
		break;
	
	case 376:
	case 505:
	case 508:
		if ( addr >= 0x6000 )
			return jumpers;
		break;
	
	case 507:
		if ( addr >= 0x6000 )
			return jumpers << 7 & 0x80;
		break;
	}
	return -1;
}

static void outer_board_reset_state( nes_mapper_t* m )
{
	uint8_t* const outer = m->u.mmc3.outer;
	mmc3_reset_state( m );
	m->u.mmc3.resets = m->full_reset ? 0 : (uint8_t) (m->u.mmc3.resets + 1);
	outer [7] = m->u.mmc3.resets;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 263:
	case 313:
	case 325:
	case 333:
	case 353:
	case 399:
	case 467:
	case 513:
	case 516:
	case 545: return; /* nothing below $8000 */
	
	case 258: outer [1] = 0x0F; outer [3] = 7; break;
	case 269:
	case 401:
	case 356:
	case 373:
	case 410: outer [2] = 0x0F; break;
	case 411: outer [1] = 3; break;
	case 472: outer [0] = (uint8_t) (outer [7] << 7); break;
	case 555: m->emu->extra_ram_size = 0x800; break;
	case 478: outer [1] = 0xF0; break;
	case 480: outer [1] = 3; break;
	case 505: outer [0] = 0xFE; break;
	case 508: outer [0] = 0x0F; break;
	case 536: outer [0] = 0x60; break;
	case 618:
		outer [0] = (m->cart->submapper == 2) ? 0 : (m->cart->submapper == 1) ? 0xC3 : 0xC2;
		outer [1] = 1;
		break;
	case 620: outer [0] = 0x40; break;
	}
	
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 262:
		INTERCEPT_READS( m, 0x4000, 0x1000 );
		/* fall through */
	case 455:
	case 456:
	case 473:
	case 474:
	case 512:
		INTERCEPT_WRITES( m, 0x4000, 0x2000 );
		break;
	
	case 258:
	case 260:
	case 370:
	case 372:
	case 373:
	case 411:
	case 555:
		INTERCEPT_READS( m, 0x5000, 0x1000 );
		/* fall through */
	case 268:
	case 269:
	case 484:
		INTERCEPT_WRITES( m, 0x5000, 0x3000 );
		break;
	
	case 412:
		INTERCEPT_READS( m, 0x5000, 0x1000 );
		/* fall through */
	case 292:
	case 334:
	case 376:
	case 472:
	case 505:
	case 507:
	case 508:
		INTERCEPT_READS( m, 0x6000, 0x2000 );
		/* fall through */
	default:
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		break;
	
	case 620:
		INTERCEPT_WRITES( m, 0x4000, 0x4000 );
		break;
	}
}

static void outer_board_state_loaded( nes_mapper_t* m )
{
	m->u.mmc3.resets = m->u.mmc3.outer [7];
}

static void outer_board_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer );
	m->reset_state       = outer_board_reset_state;
	m->apply_mapping     = outer_board_apply_mapping;
	m->write             = outer_board_write;
	m->write_intercepted = outer_board_write_intercepted;
	m->read              = outer_board_read;
	m->state_loaded      = outer_board_state_loaded;
	if ( nes_cart_mapper_code( m->cart ) == 555 )
		m->end_frame = mapper555_end_frame;
}

/* Boards with a VRC2 or VRC4. Of what is theirs (extra), the first is a register,
the last the number of resets, and others can be a counter. 529 has its EEPROM
in all of it. */

NES_STATIC_ASSERT( vrc_extra_check, sizeof (microwire_state_t) == sizeof ((vrc2_mapper_t*) 0)->extra );

#define VRC_EEPROM( m ) ((microwire_state_t*) (m)->u.vrc2.extra)

enum { vrc_reg, vrc_prg, vrc_enabled, vrc_pending, vrc_count, vrc_count_high, vrc_more, vrc_resets };
enum { vrc_nt = 2 }; /* 544 and 559: four of them */
enum { vrc_ram_mask = 6 }; /* 544: which CHR banks are RAM */

static int vrc_board_prg( nes_mapper_t const* m, int slot )
{
	vrc2_state_t const* const s = &m->u.vrc2.s;
	int const mapper = nes_cart_mapper_code( m->cart );
	int bank;
	if ( slot == 2 && (mapper == 544 || mapper == 559) )
		return m->u.vrc2.extra [vrc_prg];
	if ( !(slot & 1) && (s->prg_swap & 2) )
		slot ^= 2;
	bank = (slot & 2) ? 0xFC | slot : s->prg_banks [slot];
	if ( mapper == 530 )
		bank = (bank & ~0x0A) | (bank << 2 & 8) | (bank >> 2 & 2);
	if ( mapper == 635 )
		bank = (bank & 0x0F) | ((bank & 0x10) ? 0x70 : 0x20);
	return bank;
}

static int vrc_board_chr( nes_mapper_t const* m, int slot )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	int bank = VRC24_CHR_BANK( &m->u.vrc2.s, slot );
	if ( mapper == 530 )
		bank = (bank & ~0x60) | (bank << 1 & 0x40) | (bank >> 1 & 0x20);
	if ( mapper == 635 )
		bank = (bank & 0x7F) | ((bank & 0x80) ? 0x380 : 0);
	return bank;
}

static int vrc_board_is_vrc2( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 273:
	case 308:
	case 450:
	case 524:
	case 525:
	case 527:
	case 563:
	case 565: return 1;
	}
	return 0;
}

/* 542: nametables can be tiles, but writes to them don't tell that they change
any */
static void mapper542_tiles_changed( nes_mapper_t* m )
{
	if ( m->u.vrc2.extra [vrc_reg] & 1 )
		nes_ppu_chr_ram_changed( &m->emu->ppu, m->cart->chr_size, 0x400 );
}

static void mapper542_vram_addressed( nes_core_t* core, int addr, int last )
{
	(void) last;
	if ( addr & 0x2000 ) /* about to be written */
		mapper542_tiles_changed( &core->mapper );
}

static void vrc_board_map( nes_mapper_t* m )
{
	/* what CHR banks are RAM on 544, by bits 6, 3 and 1 of the one that is
	written to */
	static uint8_t const ram_banks [8] = { 0x28, 0x00, 0x4C, 0x64, 0x46, 0x7C, 0x04, 0xFF };
	vrc2_state_t const* const s = &m->u.vrc2.s;
	uint8_t const* const extra = m->u.vrc2.extra;
	int const mapper    = nes_cart_mapper_code( m->cart );
	int const submapper = m->cart->submapper;
	int const reg       = extra [vrc_reg];
	int const jumpers   = extra [vrc_resets];
	int prg [4];
	int chr [8];
	int i;
	outer_map_t map;
	outer_map_init( &map );
	for ( i = 0; i < 4; i++ )
		prg [i] = vrc_board_prg( m, i );
	for ( i = 0; i < 8; i++ )
		chr [i] = vrc_board_chr( m, i );
	
	OUTER_PRG( 0x1F, 0 );
	OUTER_CHR( 0x1FF, 0 );
	map.nametables = (s->mirroring & 1) ? nt_horiz : nt_vert;
	if ( !vrc_board_is_vrc2( m ) && (s->mirroring & 2) )
		map.nametables = (s->mirroring & 1) ? nt_one : nt_zero;
	
	switch ( mapper )
	{
	case 266: OUTER_32K( extra [vrc_prg] ); break;
	
	case 362:
		if ( (jumpers & 1) && m->cart->prg_size > 0x80000 )
		{
			OUTER_PRG( 0x0F, 0x40 );
			map.chr_or = 0x200;
		}
		else
		{
			OUTER_PRG( 0x0F, chr [0] >> 3 & 0x30 );
			OUTER_CHR( 0x7F, chr [0] & 0x180 );
		}
		break;
	
	case 384:
	case 450:
		OUTER_PRG( 0x0F, reg << 4 );
		OUTER_CHR( 0x7F, reg << 7 );
		break;
	
	case 398:
		OUTER_PRG( 0x0F, 0 );
		if ( reg & 0x80 )
		{
			OUTER_32K( (reg >> 5 & 6) | (chr [0] >> 2 & 1) );
			map.chr_8k = 0x40 | (reg >> 3 & 8) | (chr [0] & 7);
		}
		break;
	
	case 447: {
		int const wide = (submapper == 2);
		OUTER_PRG( wide ? 0x1F : 0x0F, reg << 4 );
		OUTER_CHR( 0x7F, reg << (wide ? 6 : 7) );
		if ( reg & 4 )
			OUTER_KEEP( 1, (reg & (submapper == 0 ? 2 : 8)) ? 1 : 3 );
		else if ( (reg & 8) && (submapper == 0 || submapper == 2) )
			OUTER_JUMPERS( 3 );
		break;
	}
	
	case 448: {
		int const bank = prg [0];
		int const mask = (reg & 4) ? 0x0F : 7;
		int const high = reg << 3 & ~mask;
		map.chr_8k = 0;
		if ( reg & 8 )
		{
			OUTER_32K( (reg << 2 & ~7) | (bank & 7) );
			ONE_IF( bank & 0x10 );
		}
		else
			OUTER_FIXED( high | (bank & mask), high | mask );
		break;
	}
	
	case 520:
		OUTER_PRG( 0x1F, chr [0] << 2 & 0x20 );
		OUTER_CHR( 7, 0 );
		break;
	
	case 527: map.nametables = nt_keep; break;
	
	case 528: {
		int const half = extra [3];
		int const mask = half << 4 | 0x0F;
		OUTER_PRG( 0xFF, 0 );
		for ( i = 0; i < 4; i++ )
			prg [i] = (((i & 2) ? 0xFC | i : extra [1 + i]) & mask) + (half << 4);
		if ( extra [0] == 1 )
		{
			m->emu->lrom_readable = 0;
			ENABLE_SRAM( m, 1, 0 );
		}
		else
			set_prg_bank( m, 0x6000, bank_8k, (extra [0] & mask) + half );
		break;
	}
	
	case 529:
		OUTER_FIXED( s->prg_banks [1], 0xFF );
		break;
	
	case 544:
	case 559: map.nametables = nt_keep; break;
	
	case 563:
		if ( submapper != 0 && !(reg & 2) )
		{
			OUTER_PRG( 0x0F, reg << 4 );
			OUTER_CHR( 0x7F, reg << 7 );
		}
		else
		{
			OUTER_PRG( 0x1F, reg << 4 );
			OUTER_CHR( 0xFF, reg << 7 );
		}
		break;
	
	case 570:
		OUTER_PRG( 0x0F, reg << 4 );
		if ( reg & 3 )
			OUTER_CHR( 0xFF, 0x200 | (reg << 7 & 0x100) );
		break;
	
	case 571:
		OUTER_CHR( (reg & 0x10) ? 0xFF : 0x7F, reg << 4 );
		if ( reg & 0x20 )
			OUTER_PRG( (reg & 0x10) ? 0x1F : 0x0F, reg << 1 );
		else if ( (submapper == 0) ? reg & 6 : (submapper == 1) ? (reg & 6) == 6 : submapper == 2 )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		break;
	
	case 617:
		if ( submapper == 1 )
		{
			OUTER_PRG( (reg & 2) ? 0x1F : 0x0F, reg << 4 );
			OUTER_CHR( (reg & 1) ? 0x7F : 0xFF, (reg << 8 & 0x100) | (reg << 6 & 0x80) );
		}
		else
		{
			OUTER_PRG( (reg & 4) ? 0x1F : 0x0F, reg << 4 );
			OUTER_CHR( (reg & 2) ? 0x7F : 0xFF, reg << 7 );
		}
		break;
	
	case 635:
		OUTER_PRG( (reg & 0x0E) == 4 ? 0x7F : 0x0F, reg << 3 );
		OUTER_CHR( (reg & 0x0E) ? 0x7F : 0x3FF, reg << 6 );
		break;
	}
	
	outer_combine( &map, prg, chr );
	
	if ( mapper == 544 )
	{
		int const select = extra [vrc_ram_mask];
		int const mask   = (select & 0x80) ? 0 : (select & 4) ? 0xFE : 0xFC;
		int const bank   = (select & 0x80) ? 0xFF : ram_banks [select & 7];
		for ( i = 0; i < 8; i++ )
			if ( (chr [i] & mask) == bank )
				chr [i] = ~(chr [i] & 1);
	}
	
	if ( mapper == 544 || mapper == 559 )
		mirror_manual( m, extra [vrc_nt] & 1, extra [vrc_nt + 1] & 1, extra [vrc_nt + 2] & 1, extra [vrc_nt + 3] & 1 );
	if ( mapper == 527 )
		mirror_manual( m, chr [0] >> 7 & 1, chr [0] >> 7 & 1, chr [1] >> 7 & 1, chr [1] >> 7 & 1 );
	
	outer_set( m, &map, prg, chr );
	
	/* 542: the second page of the nametables can be shown as tiles too, so it
	is CHR RAM here */
	if ( mapper == 542 )
	{
		int const ram = m->cart->chr_size / 0x400;
		set_prg_bank( m, 0x6000, bank_8k, 0x0F );
		for ( i = 0; i < 8; i++ )
			if ( (s->mirroring & 2) ? s->mirroring & 1 : i >> (s->mirroring & 1) & 1 )
				set_nt_chr( m, i, ram );
		if ( reg & 1 )
			set_chr_bank( m, 0x0C00, bank_1k, ram );
		mapper542_tiles_changed( m );
	}
}

/* The lines that registers of the chip are on */
static void vrc_board_set_lines( nes_mapper_t* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	int const reg    = m->u.vrc2.extra [vrc_reg];
	unsigned a0 = 1;
	unsigned a1 = 2;
	switch ( mapper )
	{
	case 298: a0 = 2; a1 = 1; break;
	case 266:
	case 273:
	case 384:
	case 448:
	case 520:
	case 529: a0 = 4; a1 = 8; break;
	case 447: a0 = (m->cart->submapper == 2) ? 2 : 4; a1 = a0 * 2; break;
	case 544:
	case 559: a0 = 0x400; a1 = 0x800; break;
	case 565: a0 = 8; a1 = 4; break;
	case 571: a0 = (reg & 0x10) ? 8 : 4; a1 = a0 ^ 0x0C; break;
	case 617: a0 = 5; a1 = 0x0A; break;
	case 635: a0 = ((reg & 0x30) == 0x20) ? 0x0A : 5; a1 = a0 ^ 0x0F; break;
	}
	m->u.vrc2.reg1mask = a0;
	m->u.vrc2.reg2mask = a1;
}

static void vrc_board_apply_mapping( nes_mapper_t* m )
{
	if ( nes_cart_mapper_code( m->cart ) != 450 && !nes_cart_eeprom_size( m->cart ) )
		ENABLE_SRAM( m, 1, 0 );
	vrc_board_set_lines( m );
	vrc_board_map( m );
}

/* Counters of clones. They have events at which something changes; between
these they just count. */

/* CPU cycles until the next one */
static int vrc_clone_ticks( int mapper, uint8_t const* e )
{
	int const count = e [vrc_count_high] << 8 | e [vrc_count];
	switch ( mapper )
	{
	case 273: return e [vrc_more] + 1 - (e [vrc_count] & e [vrc_more]);
	case 308: return 0x800 - (count & 0x7FF);
	case 524: return 0x400 - (count & 0x3FF);
	}
	return ((e [vrc_count] < 64) ? 64 : 112) - e [vrc_count]; /* 565 */
}

static void vrc_clone_count( int mapper, uint8_t* e, int ticks )
{
	if ( mapper == 308 || mapper == 524 )
	{
		int const count = (e [vrc_count_high] << 8 | e [vrc_count]) + ticks;
		e [vrc_count]      = (uint8_t) count;
		e [vrc_count_high] = (uint8_t) (count >> 8);
	}
	else
	{
		e [vrc_count] = (uint8_t) (e [vrc_count] + ticks);
	}
}

static void vrc_clone_event( int mapper, uint8_t* e )
{
	switch ( mapper )
	{
	case 273: /* half of a period at first */
		e [vrc_more] = 0xFF;
		if ( !++e [vrc_count_high] )
			e [vrc_pending] = 1;
		break;
	
	case 308:
		if ( e [vrc_count_high] & 8 )
			e [vrc_more]--;
		else if ( !e [vrc_more] )
			e [vrc_pending] = 1;
		break;
	
	case 524:
		if ( e [vrc_count_high] & 4 )
			e [vrc_pending] = 1;
		break;
	
	case 565:
		if ( e [vrc_count] == 112 )
			e [vrc_count] = 0;
		else if ( !++e [vrc_count_high] )
			e [vrc_pending] = 1;
		break;
	}
}

static int vrc_board_has_clone_counter( nes_mapper_t const* m )
{
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 273:
	case 308:
	case 524:
	case 563:
	case 565: return 1;
	}
	return 0;
}

static void vrc_board_run_until( nes_mapper_t* m, nes_time_t time )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	uint8_t* const e = m->u.vrc2.extra;
	int32_t left     = time - m->u.vrc2.last_time;
	if ( !vrc_board_has_clone_counter( m ) )
	{
		vrc24_run_until( m, time );
		return;
	}
	if ( left <= 0 )
		return;
	if ( mapper == 563 ) /* every second scanline */
	{
		int lines = timer_scanlines( m, time ) - timer_scanlines( m, m->u.vrc2.last_time );
		if ( !PPU_ENABLED( m ) )
			lines = 0;
		if ( e [vrc_enabled] && (e [vrc_count] & 1) + lines >= 2 )
			e [vrc_pending] = 1;
		e [vrc_count] = (uint8_t) (e [vrc_count] + lines);
	}
	else if ( e [vrc_enabled] )
	{
		int ticks;
		while ( (ticks = vrc_clone_ticks( mapper, e )) <= left )
		{
			vrc_clone_count( mapper, e, ticks );
			vrc_clone_event( mapper, e );
			left -= ticks;
		}
		vrc_clone_count( mapper, e, left );
	}
	m->u.vrc2.last_time = time;
}

static nes_time_t vrc_board_next_irq( nes_mapper_t* m, nes_time_t present )
{
	enum { horizon = 30000 };
	int const mapper = nes_cart_mapper_code( m->cart );
	uint8_t e [sizeof m->u.vrc2.extra];
	nes_time_t time = m->u.vrc2.last_time;
	if ( !vrc_board_has_clone_counter( m ) )
		return vrc24_next_irq( m, present );
	
	memcpy( e, m->u.vrc2.extra, sizeof e );
	if ( e [vrc_pending] )
		return 0;
	if ( !e [vrc_enabled] )
		return NO_IRQ;
	if ( mapper == 563 )
	{
		int const line = timer_scanlines( m, time ) + 1 - (e [vrc_count] & 1);
		if ( line > 240 || !PPU_ENABLED( m ) )
			return NO_IRQ;
		return DOTS_TIME( m, mmc3_first_scanline + line * nes_ppu_scanline_len ) + 1;
	}
	while ( time < horizon )
	{
		int const ticks = vrc_clone_ticks( mapper, e );
		vrc_clone_count( mapper, e, ticks );
		vrc_clone_event( mapper, e );
		time += ticks;
		if ( e [vrc_pending] )
			return time;
	}
	return NO_IRQ;
}

static void vrc_board_end_frame( nes_mapper_t* m, nes_time_t time )
{
	if ( vrc_board_has_clone_counter( m ) )
	{
		vrc_board_run_until( m, time );
		m->u.vrc2.last_time -= time;
	}
	else
	{
		vrc24_end_frame( m, time );
	}
	if ( nes_cart_mapper_code( m->cart ) == 542 )
		mapper542_tiles_changed( m );
}

static void vrc_clone_write_irq( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const e = m->u.vrc2.extra;
	vrc_board_run_until( m, time );
	m->u.vrc2.last_time = time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 273:
		if ( !(addr & 8) )
		{
			e [vrc_count_high] = (uint8_t) data;
			e [vrc_pending]    = 0;
			break;
		}
		e [vrc_enabled] = data & 1;
		if ( !(data & 1) )
		{
			e [vrc_count]   = 0;
			e [vrc_more]    = 0x7F;
			e [vrc_pending] = 0;
		}
		break;
	
	case 308:
		switch ( addr & 3 )
		{
		case 0:
			e [vrc_enabled]    = 0;
			e [vrc_pending]    = 0;
			e [vrc_count]      = 0;
			e [vrc_count_high] = 0;
			break;
		case 1: e [vrc_enabled] = 1; break;
		case 3: e [vrc_more] = (uint8_t) (data >> 4); break;
		}
		if ( e [vrc_enabled] && !e [vrc_more] && !(e [vrc_count_high] & 8) )
			e [vrc_pending] = 1;
		break;
	
	case 524:
		if ( !(addr & 8) )
			break;
		e [vrc_enabled] = !(addr & 4);
		if ( addr & 4 )
		{
			e [vrc_pending]    = 0;
			e [vrc_count]      = 0;
			e [vrc_count_high] = 0;
		}
		break;
	
	case 563:
		e [vrc_pending] = 0;
		switch ( addr & 0x1C )
		{
		case 0x08: e [vrc_enabled] = 1; /* fall through */
		case 0x1C: e [vrc_count] = 0; break;
		case 0x0C: e [vrc_enabled] = 0; break;
		case 0x18:
			e [vrc_reg] = (uint8_t) data;
			vrc_board_map( m );
			break;
		}
		break;
	
	case 565:
		if ( !(addr & 0x0C) )
		{
			e [vrc_count_high] = (uint8_t) data;
			e [vrc_count]      = 0;
			e [vrc_pending]    = 0;
		}
		else if ( (addr & 0x0C) == 4 )
		{
			e [vrc_enabled] = data & 1;
			if ( !(data & 1) )
			{
				e [vrc_count]   = 0;
				e [vrc_pending] = 0;
			}
		}
		break;
	}
	IRQ_CHANGED( m );
}

/* 528: the counter alone is that of a VRC. Of extra, there are three banks of PRG
and which half of the ROM. */
static void mapper528_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc2_mapper_t* const h = &m->u.vrc2;
	int const i = addr & 0x0F;
	if ( (addr & 0xF000) != 0xA000 && (addr & 0xF000) != 0xC000 )
		return;
	if ( i < 8 )
		h->s.chr_banks [i] = (uint8_t) data;
	else if ( i < 0x0B )
		h->extra [i - 8] = (uint8_t) data;
	else if ( i == 0x0C )
		h->s.mirroring = data & 3;
	else if ( i == 0x0D )
		vrc24_write( m, time, 0xF002, data );
	else if ( i == 0x0E )
		vrc24_write( m, time, 0xF003, data );
	else if ( i == 0x0F )
	{
		vrc24_write( m, time, 0xF000, data );
		vrc24_write( m, time, 0xF001, data >> 4 );
	}
	h->extra [3]   = (uint8_t) (addr >> 14 & 1);
	h->s.chr_high = h->extra [3] ? 0xFF : 0;
	vrc_board_map( m );
}

static void vrc_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vrc2_mapper_t* const h = &m->u.vrc2;
	uint8_t* const extra   = h->extra;
	int const mapper       = nes_cart_mapper_code( m->cart );
	int reg;
	
	switch ( mapper )
	{
	case 266: addr = (addr & ~0x6000u) | (addr << 1 & 0x4000) | (addr >> 1 & 0x2000); break;
	case 542:
		if ( (addr & 0x800) && addr >= 0xD000 && addr < 0xF000 )
		{
			extra [vrc_reg] = (uint8_t) (addr >> 12);
			vrc_board_map( m );
			return;
		}
		break;
	case 398: extra [vrc_reg] = (uint8_t) addr; break;
	case 448:
		if ( extra [vrc_reg] & 8 )
			addr = 0x8000;
		break;
	case 525:
		if ( addr >= 0xB000 && addr <= 0xEFFF )
		{
			/* all of a CHR bank at once */
			int const slot = addr & 7;
			h->s.chr_banks [slot] = (uint8_t) data;
			h->s.chr_high &= ~(1 << slot);
			vrc_board_map( m );
			return;
		}
		break;
	case 529:
		if ( addr >= 0xF800 && nes_cart_eeprom_size( m->cart ) )
		{
			microwire_write_lines( VRC_EEPROM( m ), m->emu->sram, 1, addr >> 2 & 1, addr >> 1 & 1, addr & 1 );
			return;
		}
		break;
	case 530: addr = (addr & ~0x1000u) | (addr << 9 & 0x1000); break;
	case 559:
		if ( addr >= 0xB000 && (addr & 0x400) )
			data >>= 4;
		break;
	}
	
	if ( mapper == 528 )
	{
		mapper528_write( m, time, addr, data );
		return;
	}
	reg = ((addr & h->reg1mask) ? 1 : 0) | ((addr & h->reg2mask) ? 2 : 0);
	if ( vrc_board_has_clone_counter( m ) && addr >= 0xF000 )
	{
		vrc_clone_write_irq( m, time, addr, data );
		return;
	}
	if ( vrc_board_is_vrc2( m ) )
	{
		if ( addr >= 0xF000 )
			return;
		if ( (addr & 0xF000) == 0x9000 )
			addr = 0x9000;
	}
	else if ( (addr & 0xF000) == 0x9000 && reg == 3 )
	{
		/* a chip select for more of the board */
		if ( mapper == 266 && (addr & 0x800) )
			nes_apu_write_register( &m->emu->apu, time, 0x4011, data << 3 & 0x78 );
		else if ( mapper == 266 )
			extra [vrc_prg] = (uint8_t) (data >> 2);
		else if ( mapper == 544 || mapper == 559 )
			extra [(addr & 4) ? vrc_nt + (addr & 3) : vrc_prg] = (uint8_t) data;
		vrc_board_map( m );
		return;
	}
	else if ( addr >= 0xF000 && reg == 3 )
	{
		switch ( mapper )
		{
		case 298:
		case 362:
		case 384:
		case 447:
		case 448: /* only acknowledges */
			vrc24_run_until( m, time );
			h->s.irq_pending = 0;
			IRQ_CHANGED( m );
			return;
		}
	}
	else if ( (addr & 0xF000) == 0x9000 && reg == 1 )
	{
		if ( mapper == 398 )
			vrc_board_map( m );
		return;
	}
	vrc24_write( m, time, addr, data );
	if ( addr < 0xF000 || mapper == 398 )
		vrc_board_map( m );
}

static int vrc_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const reg  = &m->u.vrc2.extra [vrc_reg];
	int const submapper = m->cart->submapper;
	(void) time;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 384:
		if ( addr < 0x6000 || addr > 0x7FFF || !(addr & 0x800) || (*reg & 8) )
			return 0;
		*reg = (uint8_t) data;
		break;
	
	case 450:
		if ( (addr & 0xF000) != 0x6000 )
			return 0;
		*reg = (uint8_t) data;
		vrc_board_map( m );
		return 1;
	
	case 570:
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		*reg = (uint8_t) addr;
		vrc_board_map( m );
		return 1;
	
	default: {
		/* a bit of the register locks it on most */
		int const mapper = nes_cart_mapper_code( m->cart );
		int const lock   = (mapper == 448 || (mapper == 571 && submapper == 2)) ? 0 : (mapper == 617) ? 8 : 1;
		if ( addr < (mapper == 571 && submapper == 2 ? 0x7000u : 0x6000u) || addr > 0x7FFF || (*reg & lock) )
			return 0;
		*reg = (uint8_t) addr;
		break;
	}
	}
	vrc_board_set_lines( m );
	vrc_board_map( m );
	return 0; /* there is RAM too */
}

static void mapper544_chr_rom_written( nes_core_t* core, int addr )
{
	nes_mapper_t* const m = &core->mapper;
	uint8_t* const select = &m->u.vrc2.extra [vrc_ram_mask];
	int const bank = VRC24_CHR_BANK( &m->u.vrc2.s, addr >> 10 & 7 );
	int next;
	if ( !(bank & 0x80) )
		return;
	next = (bank & 0x10) ? 0x80 : (bank >> 1 & 1) | (bank >> 2 & 2) | (bank >> 4 & 4);
	if ( *select != next )
	{
		*select = (uint8_t) next;
		vrc_board_map( m );
	}
}

static int vrc_board_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	return ((addr & 0xF000) == 0x5000) ? VRC_EEPROM( m )->out : -1;
}

static void vrc_board_reset_state( nes_mapper_t* m )
{
	uint8_t* const extra = m->u.vrc2.extra;
	int const mapper     = nes_cart_mapper_code( m->cart );
	int i;
	for ( i = 0; i < 8; i++ )
		m->u.vrc2.s.chr_banks [i] = (uint8_t) i;
	m->u.vrc2.resets    = m->full_reset ? 0 : (uint8_t) (m->u.vrc2.resets + 1);
	m->u.vrc2.last_time = 0;
	
	switch ( mapper )
	{
	case 398: extra [vrc_reg] = 0xC0; break;
	case 542: m->emu->ppu.vram_addressed = mapper542_vram_addressed; break;
	case 528: extra [2] = 1; break;
	case 273: extra [vrc_more] = 0x7F; break;
	case 544:
		m->emu->ppu.chr_rom_written = mapper544_chr_rom_written;
		/* fall through */
	case 559:
		extra [vrc_prg]    = 0xFE;
		extra [vrc_nt + 2] = 1;
		extra [vrc_nt + 3] = 1;
		return;
	
	case 529:
		if ( nes_cart_eeprom_size( m->cart ) )
			INTERCEPT_READS( m, 0x5000, 0x1000 );
		return;
	
	case 570: INTERCEPT_WRITES( m, 0x5000, 0x1000 ); break;
	case 384:
	case 447:
	case 448:
	case 450:
	case 571:
	case 617:
	case 635: INTERCEPT_WRITES( m, 0x6000, 0x2000 ); break;
	}
	extra [vrc_resets] = m->u.vrc2.resets;
}

static void vrc_board_state_loaded( nes_mapper_t* m )
{
	vrc24_state_loaded( m );
	if ( nes_cart_mapper_code( m->cart ) != 529 )
		m->u.vrc2.resets = m->u.vrc2.extra [vrc_resets];
	m->u.vrc2.last_time = 0;
}

/* As one of two chips */
static void vrc_chip_reset_state( nes_mapper_t* m )
{
	int i;
	for ( i = 0; i < 8; i++ )
		m->u.vrc2.s.chr_banks [i] = (uint8_t) i;
}

/* 445 can have its lines swapped. */
static void mapper445_set_lines( nes_mapper_t* m )
{
	vrc2_mapper_t* const chip = &m->emu->chips [1].u.vrc2;
	int const swap = m->u.two.regs [3] & 1;
	chip->reg1mask = swap ? 0x0A : 5;
	chip->reg2mask = swap ? 5 : 0x0A;
}

static void vrc_board_init( nes_mapper_t* m )
{
	vrc24_init( m, 0, 1, 2 );
	m->state_size        = sizeof m->u.vrc2.s + sizeof m->u.vrc2.extra;
	m->reset_state       = vrc_board_reset_state;
	m->apply_mapping     = vrc_board_apply_mapping;
	m->write             = vrc_board_write;
	m->write_intercepted = vrc_board_write_intercepted;
	m->read              = vrc_board_read;
	m->run_until         = vrc_board_run_until;
	m->next_irq          = vrc_board_next_irq;
	m->end_frame         = vrc_board_end_frame;
	m->save_state        = vrc24_save_state;
	m->state_loaded      = vrc_board_state_loaded;
}

/* Boards with an MMC1 */

enum { mmc1_reg, mmc1_latch, mmc1_resets = 7 };
enum { mmc1_bits = 2, mmc1_count }; /* 543: the register is written a bit at a time */

/* In 16K of PRG and 4K of CHR */
#define MMC1_PRG( and_, or_ ) ((void) (map.prg_and = (and_) * 2 | 1, map.prg_or = (or_) * 2))
#define MMC1_CHR( and_, or_ ) ((void) (map.chr_and = (and_) * 4 | 3, map.chr_or = (or_) * 4))

/* The MMC1A has bit 3 of a bank go around the chip if bit 4 is set */
static int mmc1_board_has_1a( nes_mapper_t const* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	return mapper == 461 || mapper == 498 || mapper == 499 || mapper == 621 || mapper >= 637;
}

/* What the chip selects, of 8K and 1K. Returns the nametables. */
static int mmc1_banks( mmc1_state_t const* s, int is_1a, int* prg, int* chr )
{
	static uint8_t const nametables [4] = { nt_zero, nt_one, nt_vert, nt_horiz };
	uint8_t const* const regs = s->regs;
	int i;
	for ( i = 0; i < 4; i++ )
	{
		int const half = i >> 1;
		int bank = regs [3];
		if ( !(regs [0] & 8) )
			bank = (bank & ~1) | half;
		else if ( regs [0] & 4 )
			bank |= half * 0x0F;
		else
			bank &= half * 0x0F;
		if ( (regs [3] & 0x10) && is_1a )
			bank = (bank & 7) | (regs [3] & 8);
		prg [i] = (bank & 0x0F) << 1 | (i & 1);
	}
	for ( i = 0; i < 8; i++ )
	{
		int const half = i >> 2;
		int const bank = (regs [0] & 0x10) ? regs [1 + half] : (regs [1] & ~1) | half;
		chr [i] = bank << 2 | (i & 3);
	}
	return nametables [regs [0] & 3];
}

static void mmc1_board_map( nes_mapper_t* m )
{
	uint8_t const* const outer = m->u.mmc1_board.outer;
	int const mapper  = nes_cart_mapper_code( m->cart );
	int const reg     = outer [mmc1_reg];
	int const latch   = outer [mmc1_latch];
	int const jumpers = outer [mmc1_resets];
	int prg [4];
	int chr [8];
	outer_map_t map;
	outer_map_init( &map );
	map.nametables = (uint8_t) mmc1_banks( &m->u.mmc1_board.s, mmc1_board_has_1a( m ), prg, chr );
	
	switch ( mapper )
	{
	case 297:
		MMC1_PRG( 7, 8 );
		MMC1_CHR( 0x1F, 0x20 );
		if ( !(reg & 1) )
		{
			int const high = reg << 1 & 4;
			OUTER_FIXED( high | (latch >> 4 & 3), high | 3 );
			map.chr_8k     = latch & 0x0F;
			map.nametables = nt_vert;
		}
		break;
	
	case 323:
		MMC1_PRG( 7, reg >> 4 << 3 );
		MMC1_CHR( 0x1F, reg >> 4 << 5 );
		break;
	
	case 374:
		MMC1_PRG( 7, (jumpers & 3) << 3 );
		MMC1_CHR( 0x1F, (jumpers & 3) << 5 );
		break;
	
	case 404: {
		int const mask = (reg & 0x40) ? 7 : 0x0F;
		MMC1_PRG( mask, reg << 3 & ~mask );
		MMC1_CHR( 0x1F, reg << 5 );
		break;
	}
	
	case 461:
		if ( reg & 4 )
		{
			MMC1_PRG( (reg & 8) ? 7 : 3, reg & 0x0C );
			MMC1_CHR( 0x1F, reg << 2 & 0x20 );
		}
		else
		{
			OUTER_16K( reg & 3 );
			MMC1_CHR( 7, 0x40 );
		}
		break;
	
	case 483: {
		int const game = jumpers % 7;
		MMC1_PRG( 7, game << 3 );
		MMC1_CHR( 0x1F, game << 5 );
		if ( game == 6 )
		{
			OUTER_32K( 0x0F );
			MMC1_CHR( 7, 0x78 );
		}
		else if ( game >= 3 )
		{
			OUTER_32K( 9 + game );
			map.chr_8k     = 0x30 | (game - 3) << 2 | (latch & 3);
			map.nametables = nt_vert;
		}
		break;
	}
	
	case 498:
		MMC1_CHR( 0x1F, (reg << 1 & 0x80) | (reg << 2 & 0x60) );
		if ( reg & 0x20 )
			MMC1_PRG( 7, (reg >> 1 & 0x20) | (reg & 0x18) );
		else if ( reg & 5 )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		break;
	
	case 499:
		MMC1_PRG( 7, reg << 3 );
		MMC1_CHR( 0x1F, reg << 5 );
		break;
	
	case 543: {
		int const bank = (reg & 2) ? 4 | (reg >> 1 & 2) | (reg & 1) :
				(reg << 1 & 2) | (m->u.mmc1_board.s.regs [1] >> 3 & 1);
		MMC1_PRG( 0x0F, reg << 4 );
		MMC1_CHR( 7, 0 );
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, m->emu->extra_ram + bank * 0x2000 );
		break;
	}
	
	case 546:
		map.chr_8k = 0;
		if ( reg & 0x10 )
			MMC1_PRG( 0x0F, 0x10 );
		else if ( reg & 0x20 )
			OUTER_32K( reg >> 1 );
		else
			OUTER_16K( reg );
		break;
	
	case 550:
		if ( (reg & 6) == 6 )
		{
			MMC1_PRG( 7, reg << 2 );
			MMC1_CHR( 7, reg << 2 & 0x18 );
		}
		else
		{
			OUTER_32K( latch >> 4 | reg << 1 );
			map.chr_8k = (latch & 3) | (reg << 1 & 0x0C);
		}
		break;
	
	case 637:
		MMC1_PRG( 7, reg << 3 );
		MMC1_CHR( 0x1F, reg << 5 );
		if ( reg & 4 )
			OUTER_KEEP( 1, (reg & 2) ? 0 : 2 );
		if ( reg & 8 )
			OUTER_JUMPERS( 3 );
		break;
	
	case 638:
		OUTER_32K( reg );
		MMC1_CHR( 7, reg << 3 );
		break;
	
	default: /* 621 */
		MMC1_CHR( 0x1F, 0 );
		break;
	}
	outer_combine( &map, prg, chr );
	outer_set( m, &map, prg, chr );
	if ( mapper == 546 )
		protect_chr_ram( m, reg & 0x80 );
}

static void mmc1_board_apply_mapping( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	mmc1_board_map( m );
}

static void mmc1_board_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc1_board.outer;
	int const reg        = outer [mmc1_reg];
	int is_latch = 0;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 297: is_latch = !(reg & 1); break;
	case 483: {
		int const game = outer [mmc1_resets] % 7;
		is_latch = game >= 3 && game <= 5;
		break;
	}
	case 546:
		if ( addr < 0xA000 && !(addr & 0x0F00) )
			outer [mmc1_reg] = (uint8_t) addr;
		break;
	case 550:
		outer [mmc1_latch] = (uint8_t) data;
		is_latch = (reg & 6) != 6;
		break;
	}
	if ( is_latch )
		outer [mmc1_latch] = (uint8_t) data;
	else
		mmc1_write( m, time, addr, data );
	mmc1_board_map( m );
}

static int mmc1_board_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const reg = &m->u.mmc1_board.outer [mmc1_reg];
	int const mapper   = nes_cart_mapper_code( m->cart );
	int const low      = addr & 0xFF;
	(void) time;
	if ( mapper == 297 )
	{
		if ( addr != 0x4120 )
			return 0;
		*reg = (uint8_t) data;
		mmc1_board_map( m );
		return 1;
	}
	if ( mapper == 543 )
	{
		uint8_t* const bits  = &m->u.mmc1_board.outer [mmc1_bits];
		uint8_t* const count = &m->u.mmc1_board.outer [mmc1_count];
		if ( addr >= 0x6000 && addr < 0x8000 )
		{
			((uint8_t*) nes_cpu_get_code( &m->emu->cpu, addr )) [0] = (uint8_t) data;
			return 1;
		}
		if ( (addr & 0xF000) != 0x5000 )
			return 0;
		*bits |= (data >> 3 & 1) << (*count & 3);
		if ( ++*count >= 4 )
		{
			*reg   = *bits & 0x0F;
			*bits  = 0;
			*count = 0;
			mmc1_board_map( m );
		}
		return 1;
	}
	if ( addr < 0x6000 || addr > 0x7FFF )
		return 0;
	switch ( mapper )
	{
	case 323:
		if ( (m->u.mmc1_board.s.regs [3] & 0x10) || (*reg & 8) )
			return 1;
		*reg = (uint8_t) data;
		break;
	
	case 404:
		if ( *reg & 0x80 )
			return 1;
		*reg = (uint8_t) data;
		break;
	
	case 499:
		if ( *reg & 8 )
			return 1;
		*reg = (uint8_t) low;
		break;
	
	case 550:
		if ( addr < 0x7000 )
			return 0;
		if ( !(*reg & 8) )
			*reg = low & 0x0F;
		break;
	
	case 621: /* a register in one write */
		m->u.mmc1_board.s.bit = 0;
		m->u.mmc1_board.s.buf = 0;
		if ( data & 0x80 )
			m->u.mmc1_board.s.regs [0] |= 0x0C;
		else
			m->u.mmc1_board.s.regs [addr & 3] = data & 0x1F;
		break;
	
	default:
		*reg = (uint8_t) low;
		break;
	}
	mmc1_board_map( m );
	return 1;
}

static void mmc1_board_reset_state( nes_mapper_t* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	m->u.mmc1_board.s.regs [0] = 0x0C;
	m->u.mmc1_board.resets = m->full_reset ? 0 : (uint8_t) (m->u.mmc1_board.resets + 1);
	m->u.mmc1_board.outer [mmc1_resets] = m->u.mmc1_board.resets;
	switch ( mapper )
	{
	case 374:
	case 483:
	case 546: break;
	case 297: INTERCEPT_WRITES( m, 0x4000, 0x1000 ); break;
	case 543:
		m->emu->extra_ram_size     = sizeof m->emu->extra_ram;
		m->emu->cpu.low_mem [0]    = 0; /* its menu looks at it */
		INTERCEPT_WRITES( m, 0x5000, 0x3000 );
		break;
	default:  INTERCEPT_WRITES( m, 0x6000, 0x2000 ); break;
	}
}

static void mmc1_board_state_loaded( nes_mapper_t* m )
{
	m->u.mmc1_board.resets = m->u.mmc1_board.outer [mmc1_resets];
}

static void mmc1_board_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.mmc1_board.s, sizeof m->u.mmc1_board.s + sizeof m->u.mmc1_board.outer );
	m->reset_state       = mmc1_board_reset_state;
	m->apply_mapping     = mmc1_board_apply_mapping;
	m->write             = mmc1_board_write;
	m->write_intercepted = mmc1_board_write_intercepted;
	m->state_loaded      = mmc1_board_state_loaded;
}

/* Conversions of disk games, by Kaiser and others, and some that are as simple.
Many have RAM or small banks of PRG in odd places, so the first eight registers
are banks and the others as follows. Where a page of the CPU has RAM and PRG,
extra_ram has all of it. */

enum { disk_index = 8, disk_mirror = 9 };

/* Where RAM is on 539, in 256 bytes from $6000; between are parts of PRG */
static int mapper539_has_ram( int page )
{
	switch ( page )
	{
	case 0x60: case 0x62: case 0x64: case 0x65: case 0x82: case 0xDF: return 1;
	}
	return page >= 0xC0 && page <= 0xD1;
}

/* RAM of a board at an address, or NULL */
static uint8_t* disk_ram( nes_mapper_t* m, nes_addr_t addr )
{
	uint8_t* const ram = m->emu->extra_ram;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 307:
		if ( addr >= 0x6000 && addr < 0x7000 )
			return ram + (addr - 0x6000);
		if ( addr >= 0xB000 && addr < 0xC000 )
			return ram + 0x1000 + (addr - 0xB000);
		break;
	
	case 347:
		if ( addr >= 0x6000 && addr < 0x6C00 )
			return ram + (addr - 0x6000);
		if ( addr >= 0xB800 && addr < 0xC000 )
			return ram + 0x1000 + (addr - 0xB800);
		if ( addr >= 0xCC00 && addr < 0xD800 )
			return ram + 0x1800 + (addr - 0xC800);
		break;
	
	case 522:
		if ( addr >= 0xC000 && addr < 0xE000 )
			return ram + (addr - 0xC000);
		break;
	
	case 539:
		if ( !mapper539_has_ram( addr >> 8 ) )
			break;
		if ( addr < 0x8000 )
			return ram + (addr - 0x6000);
		if ( addr < 0xC000 )
			return ram + 0x2000 + (addr - 0x8000);
		return ram + 0x2800 + (addr - 0xC000);
	}
	return NULL;
}

static void disk_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.regs;
	nes_cpu_t* const cpu      = &m->emu->cpu;
	uint8_t* const ram        = m->emu->extra_ram;
	int const mirror          = regs [disk_mirror];
	int i;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 302:
		for ( i = 0; i < 4; i++ )
		{
			set_prg_bank( m, 0x6000 + i * 0x800, bank_2k, regs [4 + i] );
			set_prg_bank( m, 0x8000 + i * 0x800, bank_2k, regs [i] );
		}
		set_prg_bank( m, 0xA000, bank_8k, 13 );
		set_prg_bank( m, 0xC000, bank_16k, 7 );
		MIRROR_HV( m, !(mirror & 1) )
		break;
	
	case 305: /* PRG backwards */
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x6000 + i * 0x800, bank_2k, regs [i] );
		for ( i = 0; i < 16; i++ )
			set_prg_bank( m, 0x8000 + i * 0x800, bank_2k, 15 - i );
		break;
	
	case 306:
		set_prg_bank( m, 0x6000, bank_8k, regs [0] );
		set_prg_bank( m, 0x8000, bank_32k, 3 );
		break;
	
	case 307:
		set_prg_bank( m, 0x7000, bank_4k, 15 );
		set_prg_bank( m, 0x8000, bank_8k, regs [6] );
		set_prg_bank( m, 0xA000, bank_4k, -4 );
		set_prg_bank( m, 0xC000, bank_8k, regs [7] );
		nes_cpu_map_code( cpu, 0x6000, 0x1000, ram );
		nes_cpu_map_code( cpu, 0xB000, 0x1000, ram + 0x1000 );
		mirror_manual( m, regs [2] & 1, regs [4] & 1, regs [3] & 1, regs [5] & 1 );
		break;
	
	case 309:
		ENABLE_SRAM( m, 1, 0 );
		set_prg_bank( m, 0x8000, bank_32k, 3 );
		set_prg_bank( m, 0x8000, bank_8k, regs [0] & 0x0F );
		MIRROR_HV( m, mirror & 8 )
		break;
	
	case 346:
		ENABLE_SRAM( m, 1, 0 );
		set_prg_bank( m, 0x8000, bank_32k, regs [0] );
		break;
	
	case 347: {
		uint8_t const* const prg = m->cart->prg + (8 + regs [1]) * 0x1000 % m->cart->prg_size;
		set_prg_bank( m, 0x7000, bank_4k, regs [0] & 7 );
		set_prg_bank( m, 0x8000, bank_32k, last_bank );
		memcpy( ram + 0x0C00, prg, 0x400 );
		memcpy( ram + 0x1800, prg + 0xC00, 0x400 );
		nes_cpu_map_code( cpu, 0x6000, 0x1000, ram );
		nes_cpu_map_code( cpu, 0xB800, 0x0800, ram + 0x1000 );
		nes_cpu_map_code( cpu, 0xC000, 0x0800, prg + 0x400 );
		nes_cpu_map_code( cpu, 0xC800, 0x1000, ram + 0x1800 );
		MIRROR_HV( m, regs [0] & 8 )
		break;
	}
	
	case 418:
	case 557:
		if ( nes_cart_mapper_code( m->cart ) == 557 )
			ENABLE_SRAM( m, 1, 0 );
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, (i < 2) ? regs [6 + i] & 0x0F : 0x0C | i );
		MIRROR_HV( m, regs [5] & (nes_cart_mapper_code( m->cart ) == 557 ? 0x20 : 1) )
		break;
	
	case 522:
		set_prg_bank( m, 0x6000, bank_8k, -2 );
		set_prg_bank( m, 0x8000, bank_8k, regs [6] );
		set_prg_bank( m, 0xA000, bank_8k, regs [7] );
		nes_cpu_map_code( cpu, 0xC000, 0x2000, ram );
		mirror_horiz( m );
		break;
	
	case 539:
		nes_core_enable_prg_6000( m->emu );
		set_prg_bank( m, 0x8000, bank_8k, 12 );
		set_prg_bank( m, 0xA000, bank_8k, regs [0] );
		set_prg_bank( m, 0xE000, bank_8k, 15 );
		nes_cpu_map_code( cpu, 0x6000, 0x2000, ram );
		nes_cpu_map_code( cpu, 0x8000, 0x0800, ram + 0x2000 );
		nes_cpu_map_code( cpu, 0xC000, 0x2000, ram + 0x2800 );
		MIRROR_HV( m, mirror & 8 )
		break;
	
	case 553: /* half of it gives the same byte everywhere */
		set_prg_bank( m, 0xC000, bank_16k, 0 );
		for ( i = 0; i < 8; i++ )
			nes_cpu_map_code( cpu, 0x8000 + i * 0x800, 0x800, ram );
		break;
	}
}

static void disk_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.regs;
	uint8_t* const ram  = disk_ram( m, addr );
	(void) time;
	if ( ram )
	{
		*ram = (uint8_t) data;
		return;
	}
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 302:
		if ( addr < 0xA000 )
		{
			regs [disk_mirror] = (uint8_t) data;
		}
		else if ( addr >= 0xB000 && addr < 0xF000 )
		{
			uint8_t* const bank = &regs [((addr >> 12) - 0x0B) * 2 | (addr >> 1 & 1)];
			*bank = (uint8_t) ((addr & 1) ? (*bank & 0x0F) | data << 4 : (*bank & 0xF0) | (data & 0x0F));
		}
		else
		{
			return;
		}
		break;
	
	case 305: regs [addr >> 11 & 3] = (uint8_t) data; break;
	
	case 306:
		if ( (addr & 0xD903) != 0xD903 )
			return;
		if ( ((addr & 0x30) == 0x30) != ((addr & 0x40) != 0) )
			regs [0] = (addr & 0x40) ? addr >> 2 & 0x0F : 8 | (addr >> 2 & 3);
		else
			regs [0] = 0x0B;
		break;
	
	case 307:
	case 522:
		if ( (addr & 0xF000) == 0xA000 && nes_cart_mapper_code( m->cart ) == 307 )
			return;
		if ( (addr & 0xE001) == 0x8000 )
			regs [disk_index] = data & 7;
		else if ( (addr & 0xE001) == 0x8001 )
			regs [regs [disk_index] & 7] = (uint8_t) data;
		else
			return;
		break;
	
	case 309:
		if ( (addr & 0xF000) == 0x8000 )
			regs [0] = (uint8_t) data;
		else if ( addr >= 0xF000 )
			regs [disk_mirror] = (uint8_t) data;
		else
			return;
		break;
	
	case 346:
		if ( addr != 0xE0A0 && addr != 0xEE36 )
			return;
		regs [0] = (addr == 0xEE36);
		break;
	
	case 347:
		if ( addr >= 0xA000 )
			return;
		regs [addr >> 12 & 1] = addr & 0x0F;
		break;
	
	case 418:
	case 557:
		if ( addr >= 0xA000 )
			return;
		if ( !(addr & 1) )
			regs [disk_index] = data & 7;
		else
			regs [regs [disk_index] & 7] = (uint8_t) data;
		break;
	
	case 539:
		if ( (addr & 0xF000) == 0xA000 )
			regs [0] = (uint8_t) data;
		else if ( (addr & 0xF025) == 0xF025 )
			regs [disk_mirror] = (uint8_t) data;
		else
			return;
		break;
	
	default: return;
	}
	disk_apply_mapping( m );
}

static int disk_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const ram = (addr >= 0x6000 && addr < 0x8000) ? disk_ram( m, addr ) : NULL;
	(void) time;
	if ( ram )
		*ram = (uint8_t) data;
	return addr >= 0x6000 && addr < 0x8000;
}

static void disk_reset_state( nes_mapper_t* m )
{
	uint8_t* const regs = m->u.regs;
	uint8_t* const ram  = m->emu->extra_ram;
	int i;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 302: regs [disk_mirror] = 0; break;
	case 306: regs [0] = 8; break;
	case 346: regs [0] = 1; break;
	
	case 307:
		m->emu->extra_ram_size = 0x2000;
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		break;
	
	case 347:
		regs [0] = 0x0F;
		regs [1] = 0x0F;
		m->emu->extra_ram_size = 0x2800;
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		break;
	
	case 418:
	case 557: {
		static uint8_t const first [8] = { 0, 2, 4, 5, 6, 7, 0, 1 };
		memcpy( regs, first, sizeof first );
		break;
	}
	
	case 522: m->emu->extra_ram_size = 0x2000; break;
	
	case 539:
		regs [disk_mirror]     = 8;
		m->emu->extra_ram_size = 0x4800;
		INTERCEPT_WRITES( m, 0x6000, 0x2000 );
		for ( i = 0; i < 0x4800; i++ )
		{
			int const addr   = i + ((i < 0x2000) ? 0x6000 : (i < 0x2800) ? 0x6000 : 0x9800);
			int32_t const at = (int32_t) ((i < 0x2000) ? 13 : (i < 0x2800) ? 12 : 14) * 0x2000 + (addr & 0x1FFF);
			if ( !mapper539_has_ram( addr >> 8 ) )
				ram [i] = m->cart->prg [at % m->cart->prg_size];
		}
		break;
	
	case 553:
		m->emu->extra_ram_size = 0x800;
		memset( ram, 0x3A, 0x800 );
		break;
	}
}

static void disk_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, m->u.regs, 10 );
	m->reset_state       = disk_reset_state;
	m->apply_mapping     = disk_apply_mapping;
	m->write             = disk_write;
	m->write_intercepted = disk_write_intercepted;
}

/* 452: 8K of RAM can be in place of any 8K of PRG, or of two. regs has the last
address that wasn't one of $A000, which leaves $E000 as it was, and then where
RAM is, a bit for each 8K. */

static void mapper452_map( nes_mapper_t* m, int addr )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	nes_cpu_t* const cpu = &m->emu->cpu;
	int const data = s->data;
	int slots = 0;
	int i;
	if ( m->cart->submapper == 1 )
	{
		int const slot = 1 << (addr >> 9 & 3);
		int const page = addr >> 12;
		if ( page == 0x0D )
		{
			for ( i = 0; i < 4; i++ )
				set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, addr );
			slots = (addr & 0x200) ? 0x0A : 5;
		}
		else
		{
			set_prg_bank( m, 0x8000, bank_16k, addr >> 1 );
			slots = (page == 0x0A || page == 0x0C || page == 0x0E) ? slot : 0;
			if ( page == 0x0A )
				set_prg_bank( m, 0xC000, bank_8k, 0 );
			else if ( page == 0x0C )
				set_prg_bank( m, 0xC000, bank_16k, addr >> 1 | 1 );
			else
				set_prg_bank( m, 0xC000, bank_16k, (page == 0x0E && (addr & 0x100)) ? addr >> 1 | 7 : 0 );
		}
		MIRROR_HV( m, addr & 0x800 )
	}
	else
	{
		int const slot = data >> 4 & 3;
		int const bank = (addr & 0x7FFF) >> 1;
		slots = 1 << slot;
		if ( data & 2 )
		{
			for ( i = 0; i < 4; i++ )
				set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, bank );
			slots |= 1 << (slot ^ 2);
		}
		else if ( data & 8 )
		{
			set_prg_bank( m, 0x8000, bank_16k, bank >> 1 );
			set_prg_bank( m, 0xC000, bank_8k, (bank & ~1) | 2 );
			set_prg_bank( m, 0xE000, bank_8k, (bank & ~1) | 3 | (data & 4) | ((data & 0x44) == 0x44 ? 8 : 0) );
		}
		else
		{
			set_prg_bank( m, 0x8000, bank_16k, bank >> 1 );
			set_prg_bank( m, 0xC000, bank_16k, 0 );
		}
		MIRROR_HV( m, data & 1 )
	}
	for ( i = 0; i < 4; i++ )
		if ( slots >> i & 1 )
			nes_cpu_map_code( cpu, 0x8000 + i * 0x2000, 0x2000, m->emu->extra_ram );
	s->regs [2] = (uint8_t) slots;
}

static void mapper452_apply_mapping( nes_mapper_t* m )
{
	latch_board_state_t const* const s = &m->u.latch_board.s;
	if ( (s->addr [1] & 0xF0) == 0xA0 && m->cart->submapper == 1 )
		mapper452_map( m, s->regs [1] << 8 | s->regs [0] );
	mapper452_map( m, s->addr [1] << 8 | s->addr [0] );
}

static void mapper452_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	latch_board_state_t* const s = &m->u.latch_board.s;
	(void) time;
	if ( s->regs [2] >> (addr >> 13 & 3) & 1 )
	{
		m->emu->extra_ram [addr & 0x1FFF] = (uint8_t) data;
		return;
	}
	s->addr [0] = (uint8_t) addr;
	s->addr [1] = (uint8_t) (addr >> 8);
	s->data     = (uint8_t) data;
	if ( (addr & 0xF000) != 0xA000 )
	{
		s->regs [0] = (uint8_t) addr;
		s->regs [1] = (uint8_t) (addr >> 8);
	}
	mapper452_apply_mapping( m );
}

static void mapper452_reset_state( nes_mapper_t* m )
{
	m->emu->extra_ram_size = 0x2000;
}

static void mapper452_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.latch_board.s, sizeof m->u.latch_board.s );
	m->reset_state   = mapper452_reset_state;
	m->apply_mapping = mapper452_apply_mapping;
	m->write         = mapper452_write;
}

/* 413: a counter as that of the MMC3, and a ROM of samples that is read a byte at
a time. After the banks, chips has where in it, whether that goes on, and the last
bits of when it was read. */

enum { m413_control = 4 };

static void mapper413_apply_mapping( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.mmc3.outer;
	set_prg_bank( m, 0x5000, bank_4k, 1 );
	set_prg_bank( m, 0x6000, bank_8k, regs [0] );
	set_prg_bank( m, 0x8000, bank_8k, regs [1] );
	set_prg_bank( m, 0xA000, bank_8k, regs [2] );
	set_prg_bank( m, 0xD000, bank_4k, 7 );
	set_prg_bank( m, 0xE000, bank_8k, 4 );
	set_chr_bank( m, 0x0000, bank_4k, regs [3] );
	set_chr_bank( m, 0x1000, bank_4k, NES_MAX( m->cart->chr_size / 0x1000, 2 ) * 2 - 3 );
	WATCH_PRG( m );
}

static void mapper413_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const chips = m->u.mmc3.chips;
	switch ( addr >> 12 & 7 )
	{
	case 0: mmc3_write( m, time, 0xC000, data ); break;
	case 1: mmc3_write( m, time, 0xC001, data ); break;
	case 2: mmc3_write( m, time, 0xE000, data ); break;
	case 3: mmc3_write( m, time, 0xE001, data ); break;
	case 4: retro_set_unaligned_32le( chips, retro_get_unaligned_32le( chips ) << 1 | (uint32_t) (data >> 7 & 1) ); break;
	case 5: chips [m413_control] = (uint8_t) data; break;
	default:
		m->u.mmc3.outer [data >> 6 & 3] = data & 0x3F;
		mapper413_apply_mapping( m );
		break;
	}
}

static int mapper413_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	uint8_t* const chips = m->u.mmc3.chips;
	uint32_t const pos   = retro_get_unaligned_32le( chips );
	(void) time;
	if ( (addr & 0xF000) != 0xC000 )
		return (addr >= 0x5000) ? *nes_cpu_get_code( &m->emu->cpu, addr ) : -1;
	if ( chips [m413_control] & 2 )
		retro_set_unaligned_32le( chips, pos + 1 );
	return m->cart->samples_size ? m->cart->samples [pos & (uint32_t) (m->cart->samples_size - 1)] :
			(int) (addr >> 8);
}

static void mapper413_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0xC000, 0x1000 );
}

static void mapper413_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer + sizeof m->u.mmc3.chips );
	m->reset_state   = mapper413_reset_state;
	m->apply_mapping = mapper413_apply_mapping;
	m->write         = mapper413_write;
	m->read          = mapper413_read;
}

/* 406 and 451: flash ROM with an MMC3 whose registers are elsewhere. outer has
how far a command to the ROM has come. */

static void flash_mmc3_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	if ( nes_cart_mapper_code( m->cart ) == 451 )
	{
		set_prg_bank( m, 0x8000, bank_8k, 0 );
		set_prg_bank( m, 0xE000, bank_8k, 0x30 );
	}
	if ( m->u.mmc3.outer [0] == flash_identify )
	{
		WATCH_PRG( m );
	}
	else
	{
		m->emu->cpu.io_size   = nes_cpu_io_size;
		m->emu->lrom_readable = 0;
	}
}

static void flash_mmc3_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_state_t* const s = &m->u.mmc3.s;
	int const is_451 = (nes_cart_mapper_code( m->cart ) == 451);
	int const slot   = addr >> 13 & 3;
	int bank         = outer_prg_bank( m, slot );
	if ( is_451 && slot == 0 )
		bank = 0;
	if ( is_451 && slot == 3 )
		bank = 0x30;
	flash_command( m, &m->u.mmc3.outer [0], (int32_t) bank * 0x2000 % m->cart->prg_size | (addr & 0x1FFF), data );
	
	if ( !is_451 )
	{
		if ( m->cart->submapper != 1 )
			addr = (addr & 0xE000) | (addr >> 1 & 1);
		else if ( slot == 0 || slot == 3 )
			addr ^= 0x6000;
		mmc3_write( m, time, addr, data );
	}
	else switch ( slot )
	{
	case 1: mmc3_write( m, time, 0xA000, addr & 1 ); break;
	
	case 2:
		mmc3_write( m, time, 0xC000, (addr - 1) & 0xFF );
		mmc3_write( m, time, 0xC001, 0 );
		mmc3_write( m, time, ((addr & 0xFF) == 0xFF) ? 0xE000 : 0xE001, 0 );
		break;
	
	case 3: {
		static uint8_t const tiles [6] = { 0, 2, 4, 5, 6, 7 };
		int const game = (addr << 2 & 8) | (addr & 1);
		int i;
		s->mode = 0x47;
		for ( i = 0; i < 6; i++ )
			s->banks [i] = (uint8_t) (game << 3 | tiles [i]);
		s->banks [6] = (uint8_t) (game | 0x20);
		s->banks [7] = (uint8_t) (game | 0x10);
		break;
	}
	}
	if ( (is_451 && slot == 3) || m->emu->cpu.io_size != nes_cpu_io_size || m->u.mmc3.outer [0] == flash_identify )
		flash_mmc3_apply_mapping( m );
}

static int flash_mmc3_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	int const is_451 = (nes_cart_mapper_code( m->cart ) == 451);
	(void) time;
	if ( addr < 0x8000 || m->u.mmc3.outer [0] != flash_identify )
		return -1;
	if ( addr & 1 )
		return is_451 ? 0x86 : 0xA4;
	return is_451 ? 0x37 : (m->cart->submapper == 1) ? 1 : 0xC2;
}

static void flash_mmc3_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_READS( m, 0x8000, 0x8000 );
}

static void flash_mmc3_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer );
	m->reset_state   = flash_mmc3_reset_state;
	m->apply_mapping = flash_mmc3_apply_mapping;
	m->write         = flash_mmc3_write;
	m->read          = flash_mmc3_read;
}

/* 369: an MMC3 or, for one game that was on disk, a counter of 4096 cycles. outer
has: */
enum { m369_mode, m369_bank, m369_enabled, m369_pending, m369_no_ram, m369_count };

#define MAPPER369_IS_DISK( m ) ((m)->u.mmc3.outer [m369_mode] == 0x13)

static void mapper369_map( nes_mapper_t* m )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int const mode = outer [m369_mode];
	int prg [4];
	int chr [8];
	int i;
	outer_map_t map;
	outer_map_init( &map );
	for ( i = 0; i < 4; i++ )
		prg [i] = outer_prg_bank( m, i );
	for ( i = 0; i < 8; i++ )
		chr [i] = outer_chr_bank( m, i );
	map.nametables = (m->u.mmc3.s.mirror & 1) ? nt_horiz : nt_vert;
	switch ( mode )
	{
	case 0x00:
	case 0x01: OUTER_32K( mode ); break;
	case 0x13: OUTER_FIXED( 6, 7 ); break;
	case 0x37:
		OUTER_PRG( 0x0F, 0x10 );
		OUTER_CHR( 0x7F, 0x80 );
		break;
	case 0xFF:
		OUTER_PRG( 0x1F, 0x20 );
		OUTER_CHR( 0xFF, 0x100 );
		break;
	default: return;
	}
	if ( mode & 0x20 )
		outer [m369_no_ram] = 0;
	else
		map.chr_8k = mode & 3;
	if ( MAPPER369_IS_DISK( m ) )
		outer [m369_no_ram] = 1;
	outer_combine( &map, prg, chr );
	outer_set( m, &map, prg, chr );
	if ( MAPPER369_IS_DISK( m ) )
		set_prg_bank( m, 0xC000, bank_8k, outer [m369_bank] | 8 );
	if ( outer [m369_no_ram] )
	{
		set_prg_bank( m, 0x6000, bank_8k, 0x0E );
	}
	else
	{
		m->emu->lrom_readable = 0;
		ENABLE_SRAM( m, 1, 0 );
	}
}

static void mapper369_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mapper369_map( m );
}

static void mapper369_run_until( nes_mapper_t* m, nes_time_t time )
{
	uint8_t* const outer = m->u.mmc3.outer;
	int32_t const cycles = time - m->u.mmc3.last_time;
	mmc3_state_t const saved = m->u.mmc3.s;
	mmc3_run_until( m, time );
	if ( cycles <= 0 )
		return;
	m->u.mmc3.last_time = time;
	if ( !MAPPER369_IS_DISK( m ) )
		return;
	m->u.mmc3.s = saved;
	if ( outer [m369_enabled] )
	{
		int32_t const count = (outer [m369_count + 1] << 8 | outer [m369_count]) + cycles;
		if ( count >= 0x1000 )
		{
			outer [m369_enabled] = 0;
			outer [m369_pending] = 1;
		}
		outer [m369_count]     = (uint8_t) count;
		outer [m369_count + 1] = (uint8_t) NES_MIN( count >> 8, 0x10 );
	}
}

static nes_time_t mapper369_next_irq( nes_mapper_t* m, nes_time_t present )
{
	uint8_t const* const outer = m->u.mmc3.outer;
	if ( !MAPPER369_IS_DISK( m ) )
		return mmc3_next_irq( m, present );
	mapper369_run_until( m, present );
	if ( outer [m369_pending] )
		return 0;
	if ( !outer [m369_enabled] )
		return NO_IRQ;
	return m->u.mmc3.last_time + 0x1000 - NES_MIN( outer [m369_count + 1] << 8 | outer [m369_count], 0x0FFF );
}

static void mapper369_end_frame( nes_mapper_t* m, nes_time_t time )
{
	mapper369_run_until( m, time );
	m->u.mmc3.next_time  = mmc3_first_scanline;
	m->u.mmc3.last_time -= time;
}

static void mapper369_a12_clocked( nes_mapper_t* m )
{
	if ( !MAPPER369_IS_DISK( m ) )
		mmc3_a12_clocked( m );
}

static void mapper369_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const outer = m->u.mmc3.outer;
	if ( !MAPPER369_IS_DISK( m ) )
	{
		mmc3_write( m, time, addr, data );
		if ( addr < 0xC000 )
			mapper369_map( m );
		return;
	}
	mapper369_run_until( m, time );
	switch ( addr >> 13 & 3 )
	{
	case 0:
		outer [m369_enabled]   = 0;
		outer [m369_pending]   = 0;
		outer [m369_count]     = 0;
		outer [m369_count + 1] = 0;
		break;
	case 1: outer [m369_enabled] = 1; break;
	case 3:
		outer [m369_bank] = data & 7;
		mapper369_map( m );
		break;
	}
	IRQ_CHANGED( m );
}

static int mapper369_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( (addr & 0xF100) != 0x4100 )
		return 0;
	mapper369_run_until( m, time );
	m->u.mmc3.outer [m369_mode] = (uint8_t) data;
	mapper369_map( m );
	IRQ_CHANGED( m );
	return 1;
}

static void mapper369_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	m->u.mmc3.last_time = 0;
	INTERCEPT_WRITES( m, 0x4000, 0x1000 );
}

static void mapper369_state_loaded( nes_mapper_t* m )
{
	m->u.mmc3.last_time = 0;
}

static void mapper369_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer );
	m->reset_state       = mapper369_reset_state;
	m->apply_mapping     = mapper369_apply_mapping;
	m->write             = mapper369_write;
	m->write_intercepted = mapper369_write_intercepted;
	m->run_until         = mapper369_run_until;
	m->next_irq          = mapper369_next_irq;
	m->end_frame         = mapper369_end_frame;
	m->a12_clocked       = mapper369_a12_clocked;
	m->state_loaded      = mapper369_state_loaded;
}

/* 351, 394, 445, 556 and 613: an MMC3 and one of another kind, or two, each a mapper of its
own in core->chips. Of the registers here, 445 has two more, and resets counts. */

enum { two_latch = 4, two_has_latch = 5, two_index = 5, two_resets = 7 };

/* Which of them it is */
static int two_chips_mode( nes_mapper_t const* m )
{
	uint8_t const* const regs = m->u.two.regs;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 351: return (regs [0] & 2) ? 2 - (regs [0] & 1) : 0;
	case 394: return regs [1] >> 4 & 1;
	case 445: return regs [3] >> 4 & 1;
	case 556: return regs [2] >> 7;
	}
	return ~regs [two_resets] & 1; /* 613 */
}

static int two_chips_count( nes_mapper_t const* m )
{
	return (nes_cart_mapper_code( m->cart ) == 351) ? 3 : 2;
}

#define TWO_CHIPS_ACTIVE( m ) (&(m)->emu->chips [two_chips_mode( m )])

/* What 351 has more: 8K four times, and CHR ROM as PRG that comes after it, in
games that use CHR RAM */
static void mapper351_map_prg( nes_mapper_t* m, int const* prg )
{
	uint8_t const* const regs = m->u.two.regs;
	nes_cart_t const* const cart = m->cart;
	int const more  = (regs [2] & 1) && cart->chr_ram_size;
	int const banks = (cart->prg_size + (more ? cart->chr_size : 0)) / 0x2000;
	int i;
	for ( i = 0; i < 4; i++ )
	{
		int const bank    = (((regs [2] & 0x18) == 0x18) ? regs [1] >> 1 : prg [i]) % banks;
		int32_t const chr = bank * 0x2000 - cart->prg_size;
		if ( chr < 0 )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, bank );
		else
			nes_cpu_map_code( &m->emu->cpu, 0x8000 + i * 0x2000, 0x2000, cart->chr + chr );
	}
}

/* Its VRC4 can have its lines elsewhere. */
static void mapper351_set_lines( nes_mapper_t* m )
{
	vrc2_mapper_t* const chip = &m->emu->chips [1].u.vrc2;
	int const wide = m->u.two.regs [2] & 5;
	chip->reg1mask = wide ? 5 : 2;
	chip->reg2mask = wide ? 0x0A : 4;
}

static void two_chips_map( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.two.regs;
	nes_mapper_t* const chip  = TWO_CHIPS_ACTIVE( m );
	int const second          = two_chips_mode( m );
	int const mapper          = nes_cart_mapper_code( m->cart );
	int prg [4];
	int chr [8];
	int i;
	outer_map_t map;
	outer_map_init( &map );
	
	if ( mapper == 394 )
	{
		if ( second )
		{
			chip->apply_mapping( chip );
			jy_pick_cpu( chip );
			return;
		}
		nes_core_use_other_cpu( m->emu, 0 ); /* only the other can count what the CPU does */
	}
	if ( (mapper == 613 && second) || second == 2 )
	{
		map.nametables = (uint8_t) mmc1_banks( &chip->u.mmc1, 0, prg, chr );
	}
	else if ( second )
	{
		int const mirroring = chip->u.vrc2.s.mirroring;
		for ( i = 0; i < 4; i++ )
			prg [i] = vrc_board_prg( chip, i );
		for ( i = 0; i < 8; i++ )
			chr [i] = vrc_board_chr( chip, i );
		if ( mirroring & 2 )
			map.nametables = (mirroring & 1) ? nt_one : nt_zero;
		else
			map.nametables = (mirroring & 1) ? nt_horiz : nt_vert;
	}
	else
	{
		for ( i = 0; i < 4; i++ )
			prg [i] = outer_prg_bank( chip, i );
		for ( i = 0; i < 8; i++ )
			chr [i] = outer_chr_bank( chip, i );
		map.nametables = (chip->u.mmc3.s.mirror & 1) ? nt_horiz : nt_vert;
	}
	
	switch ( mapper )
	{
	case 351: {
		int const mode     = regs [2];
		int const prg_mask = (mode & 0x10) ? 0 : (mode & 4) ? 0x0F : 0x1F;
		int const chr_mask = (mode & 0x40) ? 0 : (mode & 0x20) ? 0x7F : (mode & 0x10) ? 0x1F : 0xFF;
		int const high     = regs [1] >> 1;
		if ( prg_mask )
			OUTER_PRG( prg_mask, high & ~prg_mask );
		else if ( mode & 4 )
			OUTER_16K( high >> 1 );
		else
			OUTER_32K( high >> 2 );
		OUTER_CHR( chr_mask, regs [0] << 1 & ~chr_mask );
		if ( mode & 0x40 )
			map.chr_8k = regs [0] >> 2;
		map.chr_ram = (mode & 1) && m->cart->chr_ram_size;
		break;
	}
	
	case 394: {
		int const high = (regs [3] << 1 & 0x10) | (regs [1] << 5 & 0x60);
		OUTER_CHR( (regs [3] & 0x80) ? 0xFF : 0x7F, (regs [3] << 1 & 0x80) |
				(m->cart->submapper == 1 ? (regs [1] << 8 & 0x200) | (regs [1] << 6 & 0x100) : regs [1] << 8 & 0x300) );
		if ( regs [1] & 8 )
			OUTER_PRG( (regs [3] & 0x10) ? 0x1F : 0x0F, high );
		else
			OUTER_32K( (high | (regs [3] << 1 & 0x0F)) >> 2 );
		break;
	}
	
	case 445: {
		int const prg_mask = 0x7F >> (regs [2] & 7) & 0x1F;
		int const chr_mask = 0x3FF >> (regs [2] >> 3 & 7) & 0xFF;
		OUTER_PRG( prg_mask, regs [0] );
		if ( !(prg_mask & 4) )
			map.keep = 3;
		OUTER_CHR( chr_mask, regs [1] << 3 );
		if ( !(chr_mask & 0x20) )
			map.chr_8k = (regs [1] & ~(chr_mask >> 3)) | (regs [two_latch] & chr_mask >> 3);
		map.open = (regs [0] & 0xC0) && (regs [0] & 0xC0) == (regs [two_resets] << 6 & 0xC0);
		break;
	}
	
	case 556:
		OUTER_PRG( ~regs [3] & 0x3F, regs [1] | (regs [2] << 2 & 0x300) );
		OUTER_CHR( 0xFF >> (~regs [2] & 0x0F), regs [0] | (regs [2] << 4 & 0x300) | (regs [1] << 3 & 0x400) |
				(regs [2] << 5 & 0x800) );
		break;
	
	case 613:
		OUTER_PRG( 0x0F, regs [two_resets] << 4 );
		OUTER_CHR( 0x7F, regs [two_resets] << 7 );
		break;
	}
	outer_combine( &map, prg, chr );
	outer_set( m, &map, prg, chr );
	if ( mapper == 351 )
		mapper351_map_prg( m, prg );
}

static void two_chips_apply_mapping( nes_mapper_t* m )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	chip->apply_mapping( chip );
	two_chips_map( m );
}

/* Bring a chip that didn't count to the present */
static void two_chips_sync( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const first  = &m->emu->chips [0];
	nes_mapper_t* const second = &m->emu->chips [1];
	mmc3_state_t const saved   = first->u.mmc3.s;
	mmc3_run_until( first, time );
	first->u.mmc3.s = saved;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 394: second->u.jy.last_time = time; break;
	case 351:
	case 445:
	case 556: second->u.vrc2.s.next_time = (uint16_t) time; break;
	}
}

static void two_chips_restart( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	memset( chip->state, 0, chip->state_size );
	chip->full_reset = 1;
	if ( chip->reset_state )
		chip->reset_state( chip );
	m->emu->chips [0].u.mmc3.s.mirror = 0;
	two_chips_sync( m, time );
}

static void two_chips_run_until( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	if ( chip->run_until )
		chip->run_until( chip, time );
}

static nes_time_t two_chips_next_irq( nes_mapper_t* m, nes_time_t present )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	return chip->next_irq ? chip->next_irq( chip, present ) : NO_IRQ;
}

static void two_chips_end_frame( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	if ( chip->end_frame )
		chip->end_frame( chip, time );
	m->emu->chips [0].u.mmc3.next_time = mmc3_first_scanline;
}

static void two_chips_a12_clocked( nes_mapper_t* m )
{
	if ( !two_chips_mode( m ) )
		mmc3_a12_clocked( &m->emu->chips [0] );
}

static void two_chips_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	int const mapper         = nes_cart_mapper_code( m->cart );
	int const is_vrc         = two_chips_mode( m ) == 1 && (mapper == 351 || mapper == 445 || mapper == 556);
	if ( mapper == 445 && m->u.two.regs [two_has_latch] )
		m->u.two.regs [two_latch] = (uint8_t) data;
	if ( (mapper == 351 || mapper == 556) && is_vrc && (addr & 0x800) )
		addr = (addr & ~0x0Fu) | (addr >> 1 & 5) | (addr << 1 & 0x0A);
	
	if ( !is_vrc || (addr & 0xF000) != 0x9000 || !(addr & chip->u.vrc2.reg1mask) ) /* nothing is there */
		chip->write( chip, time, addr, data );
	if ( addr < 0xC000 || two_chips_mode( m ) || (mapper == 445 && m->u.two.regs [two_has_latch]) )
		two_chips_map( m );
}

static int two_chips_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const regs = m->u.two.regs;
	int const before    = two_chips_mode( m );
	if ( addr == 0x4025 && nes_cart_mapper_code( m->cart ) == 351 )
	{
		m->emu->chips [0].u.mmc3.s.mirror = data >> 3 & 1;
		two_chips_map( m );
		return 1;
	}
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	
	two_chips_run_until( m, time );
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 351:
		regs [addr & 3] = (uint8_t) data;
		if ( before != two_chips_mode( m ) )
			two_chips_sync( m, time );
		mapper351_set_lines( m );
		break;
	
	case 394:
		if ( before )
			return m->emu->chips [1].write_intercepted( &m->emu->chips [1], time, addr, data );
		regs [addr & 3] = (uint8_t) data;
		if ( two_chips_mode( m ) )
		{
			m->emu->chips [0].u.mmc3.s.irq_flag = 0;
			two_chips_restart( m, time );
		}
		break;
	
	case 445:
		if ( regs [3] & 0x20 )
			return 1;
		regs [addr & 3] = (uint8_t) data;
		if ( (addr & 3) == 3 )
		{
			regs [two_has_latch] = (regs [2] >> 3 & 7) >= 5;
			if ( regs [two_has_latch] )
				regs [two_latch] = 0;
			else
				two_chips_restart( m, time );
			mapper445_set_lines( m );
		}
		break;
	
	case 556:
		if ( regs [3] & 0x80 )
			return 1;
		regs [regs [two_index] & 3] = (uint8_t) data;
		regs [two_index] = (regs [two_index] + 1) & 3;
		if ( before != two_chips_mode( m ) )
			two_chips_sync( m, time );
		break;
	}
	two_chips_map( m );
	IRQ_CHANGED( m );
	return 1;
}

static int two_chips_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	nes_mapper_t* const chip = TWO_CHIPS_ACTIVE( m );
	if ( nes_cart_mapper_code( m->cart ) == 351 )
		return ((addr & 0xF000) == 0x5000) ? m->u.two.regs [two_resets] : -1;
	return (nes_cart_mapper_code( m->cart ) == 394 && chip->read) ? chip->read( chip, time, addr ) : -1;
}

static void two_chips_reset_state( nes_mapper_t* m )
{
	uint8_t* const regs = m->u.two.regs;
	int i;
	memset( regs, 0, sizeof m->u.two.regs );
	m->u.two.resets  = m->full_reset ? 0 : (uint8_t) (m->u.two.resets + 1);
	regs [two_resets] = m->u.two.resets;
	for ( i = 0; i < two_chips_count( m ); i++ )
	{
		nes_mapper_t* const chip = &m->emu->chips [i];
		memset( chip->state, 0, chip->state_size );
		chip->full_reset = 1;
		if ( chip->reset_state )
			chip->reset_state( chip );
	}
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 351:
		m->emu->chips [2].u.mmc1.regs [0] = 0x0C;
		m->emu->chips [2].u.mmc1.regs [2] = 0;
		mapper351_set_lines( m );
		INTERCEPT_WRITES( m, 0x4000, 0x0800 );
		INTERCEPT_READS( m, 0x5000, 0x1000 );
		break;
	case 394:
		regs [1] = 0x0F;
		regs [3] = 0x90;
		return; /* what the J.Y. chip has at $5000 is on already */
	case 556: regs [2] = 0x0F; break;
	case 445: mapper445_set_lines( m ); break;
	case 613:
		m->emu->chips [1].u.mmc1.regs [0] = 0x0C;
		m->emu->chips [1].u.mmc1.regs [2] = 0;
		return;
	}
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
}

static void two_chips_save_state( nes_mapper_t* m, uint8_t* out )
{
	int i;
	memcpy( out, m->u.two.regs, sizeof m->u.two.regs );
	out += sizeof m->u.two.regs;
	for ( i = 0; i < two_chips_count( m ); i++ )
	{
		nes_mapper_t* const chip = &m->emu->chips [i];
		if ( chip->save_state )
			chip->save_state( chip, out );
		else
			memcpy( out, chip->state, chip->state_size );
		out += chip->state_size;
	}
}

static void two_chips_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	uint8_t* const in = m->u.two.state;
	int pos = sizeof m->u.two.regs;
	int i;
	memset( in, 0, sizeof m->u.two.state );
	memcpy( in, data, NES_MIN( size, m->state_size ) );
	memcpy( m->u.two.regs, in, sizeof m->u.two.regs );
	m->u.two.resets = m->u.two.regs [two_resets];
	for ( i = 0; i < two_chips_count( m ); i++ )
	{
		nes_mapper_t* const chip = &m->emu->chips [i];
		memcpy( chip->state, in + pos, chip->state_size );
		if ( chip->state_loaded )
			chip->state_loaded( chip );
		pos += chip->state_size;
	}
	if ( nes_cart_mapper_code( m->cart ) == 445 )
		mapper445_set_lines( m );
	if ( nes_cart_mapper_code( m->cart ) == 351 )
		mapper351_set_lines( m );
}

static void two_chips_init( nes_mapper_t* m )
{
	int const mapper = nes_cart_mapper_code( m->cart );
	unsigned size    = sizeof m->u.two.regs;
	int i;
	for ( i = 0; i < two_chips_count( m ); i++ )
	{
		nes_mapper_t* const chip = &m->emu->chips [i];
		memset( chip, 0, sizeof *chip );
		chip->emu  = m->emu;
		chip->cart = m->cart;
	}
	mapper004_init( &m->emu->chips [0] );
	if ( mapper == 394 )
		jy_init( &m->emu->chips [1] );
	else if ( mapper == 613 )
		mapper001_init( &m->emu->chips [1] );
	else
	{
		vrc24_init( &m->emu->chips [1], 0, 5, 0x0A );
		m->emu->chips [1].reset_state = vrc_chip_reset_state;
	}
	if ( mapper == 351 )
		mapper001_init( &m->emu->chips [2] );
	for ( i = 0; i < two_chips_count( m ); i++ )
		size += m->emu->chips [i].state_size;
	REGISTER_STATE( m, m->u.two.state, size );
	m->reset_state       = two_chips_reset_state;
	m->apply_mapping     = two_chips_apply_mapping;
	m->write             = two_chips_write;
	m->write_intercepted = two_chips_write_intercepted;
	m->read              = two_chips_read;
	m->run_until         = two_chips_run_until;
	m->next_irq          = two_chips_next_irq;
	m->end_frame         = two_chips_end_frame;
	m->a12_clocked       = two_chips_a12_clocked;
	m->save_state        = two_chips_save_state;
	m->read_state        = two_chips_read_state;
}

/* Creation */

static uint8_t no_state;

/* 594: an MMC3 with more CHR, and a player of 4-bit ADPCM with a queue of 1K,
which is in extra_ram. After the board's registers, chips has the state of it. */

enum { adpcm_first = 0, adpcm_end = 2, adpcm_level = 4, adpcm_wait = 6, adpcm_step = 10, adpcm_rate, adpcm_byte,
	adpcm_has_half };
enum { adpcm_queue_size = 0x400 };
enum { adpcm_volume = 4 }; /* all of the range is what the DMC has, or a bit more */
enum { adpcm_clock = 1789773 }; /* a cycle counts as much as there are codes in a second */

#define ADPCM_GET16( p )    ((p) [0] | (p) [1] << 8)
#define ADPCM_SET16( p, n ) ((void) ((p) [0] = (uint8_t) (n), (p) [1] = (uint8_t) ((n) >> 8)))

#define ADPCM_QUEUED( chips ) \
	((ADPCM_GET16( (chips) + adpcm_end ) - ADPCM_GET16( (chips) + adpcm_first )) & (adpcm_queue_size - 1))

static int adpcm_next_code( nes_mapper_t* m )
{
	uint8_t* const chips = m->u.mmc3.chips;
	if ( (chips [adpcm_has_half] ^= 1) )
	{
		chips [adpcm_byte] = 0;
		if ( ADPCM_QUEUED( chips ) )
		{
			int const at = ADPCM_GET16( chips + adpcm_first ) & (adpcm_queue_size - 1);
			chips [adpcm_byte] = m->emu->extra_ram [at];
			ADPCM_SET16( chips + adpcm_first, at + 1 );
		}
		return chips [adpcm_byte] >> 4;
	}
	return chips [adpcm_byte] & 0x0F;
}

static void adpcm_run_until( nes_mapper_t* m, nes_time_t end )
{
	static uint8_t const faster [4] = { 2, 4, 6, 8 };
	uint8_t* const chips = m->u.mmc3.chips;
	nes_time_t time      = m->u.mmc3.last_time;
	int const rate       = chips [adpcm_rate] ? 2000 << (chips [adpcm_rate] & 7) : 0;
	int32_t wait         = (int32_t) (retro_get_unaligned_32le( chips + adpcm_wait ) % adpcm_clock);
	int level            = (int) (ADPCM_GET16( chips + adpcm_level ) & 0xFFF) - 0x800;
	int step             = NES_MIN( chips [adpcm_step], 48 );
	if ( end <= time )
		return;
	m->u.mmc3.last_time = end;
	if ( !rate )
		return;
	for ( ;; )
	{
		int const cycles = (wait + rate - 1) / rate;
		int code, size, delta;
		if ( time + cycles > end )
			break;
		time += cycles;
		wait += adpcm_clock - cycles * rate;
		
		code  = adpcm_next_code( m );
		size  = adpcm_steps [step];
		delta = (size >> 3) + ((code & 1) ? size >> 2 : 0) + ((code & 2) ? size >> 1 : 0) + ((code & 4) ? size : 0);
		level += (code & 8) ? -delta : delta;
		level = NES_MIN( NES_MAX( level, -0x800 ), 0x7FF );
		step += (code & 4) ? faster [code & 3] : -1;
		step = NES_MIN( NES_MAX( step, 0 ), 48 );
		
		delta = level * adpcm_volume - m->emu->adpcm.last_amp;
		if ( delta && m->emu->adpcm.output )
		{
			m->emu->adpcm.last_amp += delta;
			blip_add_good( m->emu->adpcm.synth.impulses, m->emu->adpcm.output->buffer,
					blip_buffer_resampled_time( m->emu->adpcm.output, time ), delta );
		}
	}
	wait -= (end - time) * rate;
	retro_set_unaligned_32le( chips + adpcm_wait, (uint32_t) wait );
	ADPCM_SET16( chips + adpcm_level, level + 0x800 );
	chips [adpcm_step] = (uint8_t) step;
}

static void mapper594_map( nes_mapper_t* m )
{
	uint8_t const* const regs = m->u.mmc3.outer;
	int const jumbled = regs [2] & 0xC0;
	int const outer   = (jumbled << 1 & 0x80) | (jumbled & 0x40) | (jumbled << 1 & 0x100);
	int prg [4];
	int chr [8];
	int i;
	outer_map_t map;
	outer_map_init( &map );
	for ( i = 0; i < 4; i++ )
		prg [i] = outer_prg_bank( m, i );
	for ( i = 0; i < 8; i++ )
		chr [i] = outer_chr_bank( m, i ) | (i << 6 & 0x100);
	map.nametables = (m->u.mmc3.s.mirror & 1) ? nt_horiz : nt_vert;
	OUTER_PRG( 0x3F, outer );
	OUTER_CHR( jumbled ? 0xFF : 0x1FF, ((jumbled & 0x40) ? 0x200 : 0) | ((jumbled & 0x80) ? 0x300 : 0) );
	outer_combine( &map, prg, chr );
	outer_set( m, &map, prg, chr );
	set_prg_bank( m, 0x6000, bank_8k, regs [0] | outer );
}

static void mapper594_apply_mapping( nes_mapper_t* m )
{
	mmc3_apply_mapping( m );
	mapper594_map( m );
}

static void mapper594_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr < 0xC000 && (addr & 0x1000) )
		m->u.mmc3.outer [(addr >> 12 & 2) | (addr & 1)] = (uint8_t) data;
	else
		mmc3_write( m, time, addr, data );
	if ( addr < 0xC000 )
		mapper594_map( m );
}

static int mapper594_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	uint8_t* const chips = m->u.mmc3.chips;
	if ( (addr & 0xF000) != 0x5000 )
		return 0;
	adpcm_run_until( m, time );
	if ( addr & 1 )
	{
		chips [adpcm_rate] = (uint8_t) ((data >> 6) + 1);
		memset( chips, 0, 4 );
	}
	else
	{
		int const at = ADPCM_GET16( chips + adpcm_end ) & (adpcm_queue_size - 1);
		m->emu->extra_ram [at] = (uint8_t) data;
		ADPCM_SET16( chips + adpcm_end, at + 1 );
	}
	return 1;
}

static int mapper594_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	if ( (addr & 0xF000) != 0x5000 )
		return -1;
	adpcm_run_until( m, time );
	return (ADPCM_QUEUED( m->u.mmc3.chips ) >= adpcm_queue_size / 2) ? 0 : 0x40;
}

static void mapper594_end_frame( nes_mapper_t* m, nes_time_t time )
{
	mmc3_end_frame( m, time );
	adpcm_run_until( m, time );
	m->u.mmc3.last_time -= time;
}

static void mapper594_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	ADPCM_SET16( m->u.mmc3.chips + adpcm_level, 0x800 - 2 );
	m->u.mmc3.last_time    = 0;
	m->emu->extra_ram_size = adpcm_queue_size;
	INTERCEPT_WRITES( m, 0x5000, 0x1000 );
	INTERCEPT_READS( m, 0x5000, 0x1000 );
}

static void mapper594_state_loaded( nes_mapper_t* m )
{
	m->u.mmc3.last_time = 0;
}

static void mapper594_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	(void) i;
	m->emu->adpcm.output = b;
}

static void mapper594_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	blip_synth_treble_eq( &m->emu->adpcm.synth, eq );
}

static void mapper594_init( nes_mapper_t* m )
{
	mapper004_init( m );
	REGISTER_STATE( m, &m->u.mmc3.s, sizeof m->u.mmc3.s + sizeof m->u.mmc3.outer + sizeof m->u.mmc3.chips );
	memset( &m->emu->adpcm, 0, sizeof m->emu->adpcm );
	blip_synth_init( &m->emu->adpcm.synth, BLIP_GOOD_QUALITY );
	blip_synth_volume( &m->emu->adpcm.synth, BLIP_Q30_ONE / 4, 1 ); /* so that the kernel is as it is */
	m->reset_state       = mapper594_reset_state;
	m->apply_mapping     = mapper594_apply_mapping;
	m->write             = mapper594_write;
	m->write_intercepted = mapper594_write_intercepted;
	m->read              = mapper594_read;
	m->end_frame         = mapper594_end_frame;
	m->state_loaded      = mapper594_state_loaded;
	m->channel_count     = 1;
	m->set_channel_buf   = mapper594_set_channel_buf;
	m->set_treble        = mapper594_set_treble;
}

/* 446 and 468: boards whose logic can become that of most others, which a menu
selects for each game. That is a mapper of its own then, in core->chips, whose
cartridge is a part of this one. The simple ones are done here. */

enum { /* in regs */
	host_reg     = 0,  /* those of the board */
	host_custom  = 8,  /* those of a game with logic that nothing else has */
	host_latch   = 12,
	host_mirror  = 13, /* what the last MMC3 had */
	host_ram     = 14, /* 446: which of the four 8K are in SRAM, and then in extra_ram */
	host_key     = 18, /* 468: how far reading the key has come */
	host_command = 19,
	host_line    = 20,
	host_clock   = 21,
	host_key_ram = 24
};

/* Logic that is done here. Others are the number of a mapper. */
enum { host_none = -1, host_menu = -2, host_uxrom = -3, host_axrom = -4, host_bnrom = -5, host_cnrom = -6,
	host_konami = -7, host_gnrom = -8, host_152 = -9, host_unrom512 = -10, host_if12 = -11, host_lf36 = -12,
	host_misc = -13, host_nanjing = -14 };

typedef struct host_game
{
	int logic;
	int a0, a1;          /* lines of a VRC2 or VRC4, if not 0 */
	int is_22;
	int is_vrc2;         /* without a counter, and with less at $9000 */
	int prg_and, prg_or; /* 8K */
	int chr_and, chr_or; /* 1K */
	int horiz;           /* the nametables, where the logic doesn't select them */
} host_game_t;

#define HOST_CHIP( m )    (&(m)->emu->chips [0])
#define HOST_IS_468( m )  (nes_cart_mapper_code( (m)->cart ) == 468)

#define HOST_VRC( n, l0, l1 ) ((void) (g->logic = (n), g->a0 = (l0), g->a1 = (l1)))

static void mapper446_describe( nes_mapper_t const* m, host_game_t* g )
{
	uint8_t const* const regs = m->u.host.regs;
	g->prg_and = (m->cart->submapper == 2) ? regs [3] : regs [3] ^ 0xFF;
	g->prg_or  = regs [1] | regs [2] << 8;
	g->chr_and = (regs [4] << 2 & 0xE0) ^ 0xFF;
	g->chr_or  = regs [6];
	g->horiz   = !(regs [4] & 1);
	if ( !(regs [0] & 0x80) )
	{
		g->logic = host_menu;
		return;
	}
	switch ( m->cart->submapper << 8 | (regs [0] & 0x1F) )
	{
	case 0x000: case 0x100: case 0x200: case 0x400: g->logic = host_uxrom; break;
	case 0x001: case 0x105: case 0x205:
	case 0x106: case 0x206: /* one that takes 256K at most */
		g->logic    = 1;
		g->prg_or  &= ~g->prg_and;
		g->prg_and &= 0x1F;
		break;
	case 0x107: case 0x208: g->logic = 1; g->chr_and &= 0x3F; break;
	case 0x002: case 0x102: case 0x202: g->logic = host_bnrom; break;
	case 0x003: case 0x103: case 0x203: g->logic = host_cnrom; break;
	case 0x004: case 0x101: case 0x201: case 0x209:
	case 0x10A: case 0x20A: g->logic = 4; break;
	case 0x10E: case 0x20E: g->logic = 118; g->chr_or &= ~g->chr_and; g->chr_and &= 0x7F; break;
	case 0x006: HOST_VRC( 23, 0x42, 0x84 ); break;
	case 0x007: case 0x112: case 0x212: HOST_VRC( 23, 2, 1 ); g->is_22 = 1; g->is_vrc2 = 1; break;
	case 0x008: case 0x118: case 0x218: case 0x403: HOST_VRC( 23, 5, 0x0A ); break;
	case 0x00A: case 0x115: case 0x215: HOST_VRC( 23, 0x0A, 5 ); break;
	case 0x009: case 0x110: g->logic = 24; break;
	case 0x00B: g->logic = 26; break;
	case 0x00C: case 0x406: g->logic = 73; break;
	case 0x00D: g->logic = 85; break;
	case 0x00E: g->logic = host_konami; break;
	case 0x104: case 0x204: g->logic = host_axrom; break;
	case 0x108: g->logic = host_gnrom; break;
	case 0x109: g->logic = 9; break;
	case 0x10B: case 0x20B: g->logic = host_152; break;
	case 0x10F: g->logic = 189; break;
	case 0x119: g->logic = 47; break;
	case 0x11A: case 0x21A: g->logic = 75; break;
	case 0x301: g->logic = 65; g->chr_and = 0xFF; break;
	case 0x401: g->logic = 45; break;
	case 0x402: g->logic = 69; break;
	}
}

static void mapper468_describe( nes_mapper_t const* m, host_game_t* g )
{
	uint8_t const* const regs = m->u.host.regs;
	int const mode = regs [0];
	int const is_1 = (m->cart->submapper == 1);
	/* how much of PRG a chip gets, by three lines */
	int const wide = (mode & 8) ? (mode & 4) ? (mode & 2) ? 0x0F : 0x1F : 0x3F : 0x7F;
	int const half = (mode & 2) ? 0x0F : 0x1F;
	g->prg_or  = (regs [is_1 ? 2 : 3] << 9 & 0x2000) | (regs [1] << 5 & 0x1FE0) | (mode << 4 & 0x10);
	g->prg_and = half;
	g->chr_and = 0xFF;
	g->horiz   = mode & 4;
	switch ( m->cart->submapper << 8 | mode >> 4 )
	{
	case 0x000: case 0x302:
		g->logic   = 1;
		g->prg_and = (mode & 2) ? (mode & 8) ? 7 : 0x0F : 0x1F;
		g->prg_or |= mode << 1 & 0x0C;
		g->chr_and = 0x7F;
		break;
	case 0x001: g->logic = 1; g->prg_and = 0x3F; g->chr_and = 0x3F; break;
	case 0x004: case 0x006: case 0x104: case 0x106:
		g->logic   = (mode & 8) ? host_bnrom : host_axrom;
		g->prg_and = (mode & 0x20) ? 0x3F : (mode & 2) ? 0x0F : 0x1F;
		break;
	case 0x005: case 0x105: g->logic = host_misc; break;
	case 0x007: g->logic = host_lf36; g->prg_or |= mode & 8; break;
	case 0x008: g->logic = 10; break;
	case 0x009: case 0x107: case 0x307:
		g->logic = (mode & 8) ? host_uxrom : host_if12;
		if ( (mode & 8) && !(mode & 2) && is_1 && !(mode & 4) )
			g->prg_and = 0x3F;
		break;
	case 0x00A: g->logic = 9; g->prg_and = 0x0F; break;
	case 0x00B: g->logic = host_unrom512; g->prg_and = 0x3F; break;
	case 0x00C: case 0x00D: case 0x10C: case 0x10D:
		g->logic   = host_gnrom;
		g->prg_and = (mode & 8) ? 7 : 0x0F;
		g->horiz   = mode & 0x10;
		break;
	case 0x00E: case 0x10E: g->logic = host_nanjing; break;
	case 0x100: case 0x101: case 0x102:
		g->logic   = 4;
		g->prg_and = (wide == 0x0F && (regs [2] & 2)) ? 7 : wide;
		g->prg_or |= (regs [2] & 1) ? 0x0C : 0;
		g->chr_and = ((mode & 0x10) && mode >> 4 != 2) ? 0xFF : 0x7F;
		break;
	case 0x200:
	case 0x201: HOST_VRC( 23, 5, 0x0A ); g->is_vrc2 = !(mode & 0x10); break;
	case 0x202:
	case 0x203: HOST_VRC( 23, 0x0A, 5 ); g->is_vrc2 = !(mode & 0x10); break;
	case 0x300: case 0x301: g->logic = 24; break;
	case 0x400: g->logic = 75; g->prg_and = wide; g->chr_and = 0x7F; break;
	case 0x401: g->logic = 85; g->prg_and = wide; g->chr_and = (mode & 0x10) ? 0xFF : 0x7F; break;
	case 0x404: g->logic = 73; g->prg_and = 0x0F; break;
	case 0x500: g->logic = 69; break;
	}
}

static void host_describe( nes_mapper_t const* m, host_game_t* g )
{
	memset( g, 0, sizeof *g );
	g->logic = host_none;
	if ( HOST_IS_468( m ) )
		mapper468_describe( m, g );
	else
		mapper446_describe( m, g );
}

/* Have the chip see just its part of the cartridge */
static void host_set_cart( nes_mapper_t* m, host_game_t const* g )
{
	nes_cart_t* const part       = &m->emu->host.cart;
	nes_cart_t const* const cart = m->cart;
	int32_t size = 0x2000;
	int32_t at;
	int const code = g->logic;
	while ( size <= g->prg_and * 0x2000 && size < cart->prg_size )
		size *= 2;
	at = (int32_t) (g->prg_or % (cart->prg_size / 0x2000)) * 0x2000 & ~(size - 1);
	*part = *cart;
	part->prg          = cart->prg + at;
	part->prg_size     = NES_MIN( size, cart->prg_size - at );
	part->chr_size     = m->emu->ppu.chr_size; /* so that RAM is banked like ROM */
	part->chr_ram_size = 0;
	part->submapper    = 0;
	part->mapper       = (unsigned) ((code & 0xF0) << 8 | (code & 0x0F) << 4 | !g->horiz);
}

static void host_map_own( nes_mapper_t* m, host_game_t const* g )
{
	uint8_t const* const regs   = m->u.host.regs;
	uint8_t const* const custom = regs + host_custom;
	int const is_468   = HOST_IS_468( m );
	int const latch    = regs [host_latch];
	int const high_16k = (g->prg_or & ~g->prg_and) >> 1;
	int const high_32k = (g->prg_or & ~g->prg_and) >> 2;
	int chr   = is_468 ? 0 : g->chr_or;
	int horiz = g->horiz;
	int page  = -1;
	int rows  = 0;
	
	switch ( g->logic )
	{
	case host_none: /* what isn't defined keeps showing the menu */
	case host_menu: {
		int const last = (m->cart->submapper == 3) ? 0x0F : 0x1F;
		set_prg_bank( m, 0x8000, bank_8k, g->prg_or );
		set_prg_bank( m, 0xA000, bank_8k, g->prg_or + 1 );
		set_prg_bank( m, 0xC000, bank_16k, last );
		break;
	}
	
	case host_uxrom:
		set_prg_bank( m, 0x8000, bank_16k, (latch & g->prg_and >> 1) | high_16k );
		set_prg_bank( m, 0xC000, bank_16k, (g->prg_or | g->prg_and) >> 1 );
		break;
	
	case host_unrom512:
		set_prg_bank( m, 0x8000, bank_16k, (latch & 0x1F) | high_16k );
		set_prg_bank( m, 0xC000, bank_16k, high_16k | 0x1F );
		chr = latch >> 5;
		break;
	
	case host_axrom:
		set_prg_bank( m, 0x8000, bank_32k, (latch & g->prg_and >> 2) | high_32k );
		page = latch >> 4 & 1;
		break;
	
	case host_cnrom:
	case host_konami:
	case host_bnrom: {
		int const bank = (g->logic == host_bnrom) ? latch << 2 : 0;
		int i;
		for ( i = 0; i < 4; i++ )
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, ((bank | i) & g->prg_and) | (is_468 ? high_32k << 2 : g->prg_or) );
		if ( g->logic == host_cnrom )
			chr = latch & ((regs [4] & 1) ? 7 : 3);
		else if ( g->logic == host_konami )
			chr = (latch << 1 & 2) | (latch >> 1 & 1);
		break;
	}
	
	case host_gnrom:
		if ( is_468 )
		{
			int const high = g->prg_or >> 2 | (regs [0] >> 1 & 2);
			int const mask = g->prg_and >> 2;
			int const swap = (m->cart->submapper == 1) ? !(regs [0] & 8) : g->prg_or & 0x2000;
			set_prg_bank( m, 0x8000, bank_32k, ((swap ? latch >> 4 : latch) & mask) | (high & ~mask) );
			chr = (swap ? latch : latch >> 4) & 0x0F;
		}
		else
		{
			set_prg_bank( m, 0x8000, bank_32k, (latch >> 4 & g->prg_and >> 2) | high_32k );
			chr = latch & 3;
		}
		break;
	
	case host_152:
		set_prg_bank( m, 0x8000, bank_16k, (latch >> 4 & g->prg_and >> 1) | high_16k );
		set_prg_bank( m, 0xC000, bank_16k, (g->prg_or | g->prg_and) >> 1 );
		chr  = (latch & g->chr_and >> 3) | (g->chr_or >> 3 & ~(g->chr_and >> 3));
		page = latch >> 7;
		break;
	
	case host_if12:
		set_prg_bank( m, 0x8000, bank_16k, (custom [1] & g->prg_and >> 1) | high_16k );
		set_prg_bank( m, 0xC000, bank_16k, (g->prg_or | g->prg_and) >> 1 );
		chr   = custom [0] >> 1 & 0x0F;
		horiz = custom [0] & 1;
		break;
	
	case host_lf36:
		set_prg_bank( m, 0x8000, bank_8k, 4 | g->prg_or );
		set_prg_bank( m, 0xA000, bank_8k, 5 | g->prg_or );
		set_prg_bank( m, 0xC000, bank_8k, (custom [0] & 7) | g->prg_or );
		set_prg_bank( m, 0xE000, bank_8k, 7 | g->prg_or );
		break;
	
	case host_misc: /* several of discrete logic */
		if ( regs [0] & 2 )
			SET_PRG_16K_TWICE( m, (custom [2] << 1 & 0x0E) | (regs [0] & 1) | (g->prg_or >> 1 & ~0x0F) )
		else
			set_prg_bank( m, 0x8000, bank_32k, (custom [2] & 7) | (g->prg_or >> 2 & ~7) );
		chr = custom [0] & ((regs [0] & 2) ? 3 : 0x0F);
		if ( !(regs [0] & 8) )
			page = custom [1] >> 4 & 1;
		break;
	
	case host_nanjing:
		set_prg_bank( m, 0x8000, bank_32k, (custom [2] << 4 & 0x30) | (custom [0] & 0x0F) |
				((custom [3] & 4) ? 0 : 3) | g->prg_or >> 2 );
		rows = (custom [0] & 0x80) ? nes_ppu_rows_select_chr : 0;
		break;
	}
	
	ENABLE_SRAM( m, 1, 0 );
	set_chr_bank( m, 0, bank_8k, chr );
	set_tiles_by_row( m, rows );
	if ( page >= 0 )
		mirror_single( m, page );
	else
		MIRROR_HV( m, horiz )
}

/* What the board makes of what the chip has mapped. Nothing is changed if that's
done again. */
static void host_finish( nes_mapper_t* m, host_game_t const* g )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	nes_ppu_t* const ppu     = &m->emu->ppu;
	int i;
	if ( g->logic == 45 ) /* only with CHR RAM */
		set_chr_bank( m, 0, bank_8k, 0 );
	else if ( g->logic > 0 && ((g->chr_or & ~g->chr_and) || g->chr_and < ppu->chr_size / 0x400 - 1) )
	{
		for ( i = 0; i < 8; i++ )
		{
			int const bank   = (int) ((ppu->chr_pages [i] + i * 0x400) >> 10);
			int const wanted = (bank & g->chr_and) | (g->chr_or & ~g->chr_and);
			if ( bank != wanted )
				set_chr_bank( m, i * 0x400, bank_1k, wanted );
			if ( g->logic == 9 || g->logic == 10 )
			{
				int const other = (int) ((ppu->chr_pages_ex [i] + i * 0x400) >> 10);
				set_chr_bank_ex( m, i * 0x400, bank_1k, (other & g->chr_and) | (g->chr_or & ~g->chr_and) );
			}
		}
	}
	
	if ( HOST_IS_468( m ) && g->logic == 4 )
	{
		mmc3_state_t const* const s = &chip->u.mmc3.s;
		m->u.host.regs [host_mirror] = s->mirror;
		if ( m->u.host.regs [0] >> 4 == 2 && (s->mirror & 2) ) /* one page, that CHR can select */
			mirror_single( m, (s->mirror & 1) ? 1 : outer_chr_bank( chip, 0 ) >> 7 & 1 );
	}
	if ( g->logic == 73 )
		MIRROR_HV( m, g->horiz )
	if ( !HOST_IS_468( m ) )
		protect_chr_ram( m, m->u.host.regs [5] & 4 );
}

static void host_map( nes_mapper_t* m )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	nes_ppu_t* const ppu     = &m->emu->ppu;
	host_game_t g;
	host_describe( m, &g );
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	ppu->mmc24_enabled = 0;
	if ( g.logic <= 0 )
	{
		host_map_own( m, &g );
	}
	else
	{
		host_set_cart( m, &g );
		default_mapping( chip );
		if ( chip->apply_mapping )
			chip->apply_mapping( chip );
	}
	host_finish( m, &g );
}

static int mapper_start( nes_mapper_t*, nes_cart_t const*, struct nes_core* );

/* Become what the registers say. Sound of the chip goes to where that of this
one does. */
static void host_plug( nes_mapper_t* m )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	host_game_t g;
	int i;
	host_describe( m, &g );
	if ( g.logic <= 0 )
	{
		memset( chip, 0, sizeof *chip );
		return;
	}
	host_set_cart( m, &g );
	mapper_start( chip, &m->emu->host.cart, m->emu );
	if ( g.a0 )
	{
		chip->u.vrc2.is22     = (unsigned) g.is_22;
		chip->u.vrc2.reg1mask = (unsigned) g.a0;
		chip->u.vrc2.reg2mask = (unsigned) g.a1;
		chip->reset_state     = vrc_chip_reset_state;
	}
	if ( chip->set_treble )
		chip->set_treble( chip, &m->emu->host.eq );
	for ( i = 0; i < chip->channel_count && i < host_osc_count; i++ )
		chip->set_channel_buf( chip, i, m->emu->host.outputs [i] );
}

/* Menus and some games count on the banks of a chip that was just selected being
in order */
static void host_order_banks( nes_mapper_t* chip )
{
	static uint8_t const prg [3] = { 0, 1, 0xFE };
	uint8_t* banks;
	int i;
	switch ( nes_cart_mapper_code( chip->cart ) )
	{
	case 24:
	case 26:
		chip->u.vrc6.s.prg_8k_bank = 0xFE;
		banks = chip->u.vrc6.s.chr_banks;
		break;
	case 65:
		memcpy( chip->u.h3001.s.prg, prg, 2 );
		banks = chip->u.h3001.s.chr;
		break;
	case 85:
		memcpy( chip->u.vrc7.s.prg_banks, prg, 3 );
		banks = chip->u.vrc7.s.chr_banks;
		break;
	default: return;
	}
	for ( i = 0; i < 8; i++ )
		banks [i] = (uint8_t) i;
}

static void host_start( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	uint8_t* const regs      = m->u.host.regs;
	int const ram_size       = m->emu->extra_ram_size;
	int const mirror         = regs [host_mirror];
	memset( regs + host_custom, 0, 5 );
	m->u.host.last_time = time;
	host_plug( m );
	if ( chip->state )
	{
		nes_mapper_reset( chip, 1 );
		m->emu->extra_ram_size = ram_size;
		host_order_banks( chip );
		if ( nes_cart_mapper_code( chip->cart ) == 4 )
			chip->u.mmc3.s.mirror = (uint8_t) (HOST_IS_468( m ) ? mirror : !(regs [4] & 4));
		if ( chip->run_until )
			chip->run_until( chip, time );
	}
	host_map( m );
	IRQ_CHANGED( m );
}

static void host_apply_mapping( nes_mapper_t* m )
{
	host_map( m );
}

/* 446 has 32K of RAM. What isn't in use is kept in extra_ram. */
static void mapper446_select_ram( nes_mapper_t* m, int bank )
{
	uint8_t* const order = &m->u.host.regs [host_ram];
	int i, at;
	for ( at = 1; at < 4 && order [at] != bank; at++ ) { }
	if ( at < 4 && order [0] != bank )
	{
		uint8_t* const other = m->emu->extra_ram + (at - 1) * 0x2000;
		for ( i = 0; i < 0x2000; i++ )
		{
			uint8_t const temp = other [i];
			other [i]        = m->emu->sram [i];
			m->emu->sram [i] = temp;
		}
		order [at] = order [0];
		order [0]  = (uint8_t) bank;
	}
	memcpy( m->u.host.ram_order, order, 4 );
}

/* The logic of 468 can only be used with what a key makes of some bytes */
static void mapper468_set_lines( nes_mapper_t* m, int selected, int clock, int data )
{
	/* the key has the numbers in order, but for these places */
	static uint16_t const places [15] [2] = {
		{ 506, 512 }, { 346, 349 }, { 255, 257 }, { 254, 6 }, { 253, 256 }, { 236, 238 }, { 139, 140 }, { 138, 5 },
		{ 128, 130 }, { 126, 2 }, { 87, 91 }, { 86, 4 }, { 68, 73 }, { 66, 0 }, { 0, 7 }
	};
	uint8_t* const regs = m->u.host.regs;
	uint8_t* const ram  = regs + host_key_ram;
	int const command   = regs [host_command];
	int const step      = regs [host_key];
	if ( selected )
	{
		regs [host_key] = 0;
	}
	else if ( clock && !regs [host_clock] )
	{
		if ( step < 8 )
		{
			int const next = (command << 1 | data) & 0xFF;
			regs [host_command] = (uint8_t) next;
			regs [host_key]     = (uint8_t) ((step == 7 && (next & 0xF0) != 0x50 && (next & 0xF0) != 0xA0) ? 0 : step + 1);
		}
		else
		{
			int const mask = 0x80 >> (step & 7);
			uint8_t* const byte = &ram [command & 0x0F];
			int value = *byte;
			if ( command & 0x80 )
			{
				int number;
				int i;
				*byte  = (uint8_t) ((*byte & ~mask) | (data ? mask : 0));
				number = ram [0] | ram [1] | (ram [2] << 8 & 0x1FF);
				for ( i = 0; number < places [i] [0]; i++ ) { }
				number += places [i] [1] - places [i] [0];
				value = (command & 1) ? number : number >> 8;
			}
			regs [host_line] = (value & mask) != 0;
			regs [host_key]  = (uint8_t) ((step == 15) ? 0 : step + 1);
		}
	}
	regs [host_clock] = (uint8_t) clock;
}

static int host_is_lf36( nes_mapper_t const* m )
{
	return m->u.host.regs [0] >> 4 == 7 && HOST_IS_468( m ) && m->cart->submapper == 0;
}

static void host_run_until( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	uint8_t* const custom    = &m->u.host.regs [host_custom];
	if ( chip->run_until )
		chip->run_until( chip, time );
	if ( time > m->u.host.last_time )
	{
		if ( host_is_lf36( m ) && (custom [1] & 1) )
		{
			int const count = (custom [3] << 8 | custom [2]) + (time - m->u.host.last_time);
			custom [2] = (uint8_t) count;
			custom [3] = (uint8_t) (count >> 8);
		}
		m->u.host.last_time = time;
	}
}

static nes_time_t host_next_irq( nes_mapper_t* m, nes_time_t present )
{
	nes_mapper_t* const chip    = HOST_CHIP( m );
	uint8_t const* const custom = &m->u.host.regs [host_custom];
	if ( chip->next_irq )
		return chip->next_irq( chip, present );
	if ( !host_is_lf36( m ) || !(custom [1] & 1) )
		return NO_IRQ;
	if ( custom [3] & 0x10 )
		return 0;
	return m->u.host.last_time + 0x1000 - ((custom [3] << 8 | custom [2]) & 0xFFF);
}

static void host_end_frame( nes_mapper_t* m, nes_time_t time )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	host_run_until( m, time );
	m->u.host.last_time -= time;
	if ( chip->end_frame )
		chip->end_frame( chip, time );
}

static void host_a12_clocked( nes_mapper_t* m )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	if ( chip->a12_clocked )
		chip->a12_clocked( chip );
}

static void host_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	uint8_t* const regs      = m->u.host.regs;
	uint8_t* const custom    = regs + host_custom;
	host_game_t g;
	host_describe( m, &g );
	if ( g.logic > 0 )
	{
		if ( g.a0 && (addr & 0xF000) == 0x9000 && ((addr & (unsigned) g.a0) || (g.is_vrc2 && (addr & (unsigned) g.a1))) )
			return; /* nothing is there */
		if ( g.is_vrc2 && addr >= 0xF000 )
			return;
		chip->write( chip, time, addr, data );
		host_finish( m, &g );
		return;
	}
	switch ( g.logic )
	{
	case host_none:
	case host_menu:
	case host_konami:
	case host_nanjing: return;
	
	case host_if12: custom [addr >> 14 & 1] = (uint8_t) data; break;
	
	case host_lf36:
		host_run_until( m, time );
		if ( !(addr & 0x4000) )
		{
			custom [1] = addr >> 13 & 1;
			if ( !custom [1] )
				custom [2] = custom [3] = 0;
			IRQ_CHANGED( m );
			return;
		}
		if ( !(addr & 0x2000) )
			return;
		custom [0] = (uint8_t) data;
		break;
	
	case host_misc:
		switch ( addr >> 12 & 7 )
		{
		case 1:  custom [(regs [0] & 8) ? 0 : 1] = (uint8_t) data; break;
		case 4:
		case 5:  return;
		case 6:
		case 7:  custom [2] = (uint8_t) data; break;
		default: custom [0] = (uint8_t) data; break;
		}
		break;
	
	default: regs [host_latch] = (uint8_t) data; break;
	}
	host_map( m );
}

static int host_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	uint8_t* const regs      = m->u.host.regs;
	if ( addr > 0x7FFF )
		return 0;
	if ( (addr & 0xF000) != 0x5000 )
	{
		host_game_t g;
		host_describe( m, &g );
		if ( g.logic == host_konami && addr >= 0x6000 )
		{
			regs [host_latch] = (uint8_t) data;
			host_map( m );
			return 1;
		}
		if ( g.logic > 0 && chip->write_intercepted && chip->write_intercepted( chip, time, addr, data ) )
		{
			host_finish( m, &g );
			return 1;
		}
		return 0;
	}
	
	host_run_until( m, time );
	if ( !HOST_IS_468( m ) )
	{
		if ( regs [0] & 0x80 )
			return 0;
		regs [addr & 7] = (uint8_t) data;
		if ( (addr & 7) == 5 )
			mapper446_select_ram( m, data & 3 );
		if ( !(addr & 7) )
			host_start( m, time );
		else
			host_map( m );
		return 1;
	}
	if ( regs [0] >> 4 == 0x0E && m->cart->submapper < 2 && addr < 0x5400 ) /* nanjing */
	{
		regs [host_custom + (addr >> 8 & 3)] = (uint8_t) data;
		host_map( m );
		return 1;
	}
	switch ( addr )
	{
	case 0x5301:
		if ( m->cart->submapper == 0 )
			mapper468_set_lines( m, data & 4, data >> 1 & 1, data & 1 );
		return 1;
	case 0x5601:
		if ( m->cart->submapper == 1 )
			mapper468_set_lines( m, data & 0x10, data >> 1 & 1, data & 1 );
		if ( regs [3] & 0x80 )
			return 1;
		regs [3] = (uint8_t) data;
		break;
	case 0x5700:
		regs [0] = (uint8_t) data;
		host_start( m, time );
		return 1;
	case 0x5701:
	case 0x5702: regs [addr & 3] = (uint8_t) data; break;
	default: return 1;
	}
	host_map( m );
	return 1;
}

static int host_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	if ( HOST_IS_468( m ) && (addr & 0xF000) == 0x5000 )
		return (addr != 0x5301 && addr != 0x5601) ? 0xFF : m->u.host.regs [host_line] ? 0x80 : 0;
	return chip->read ? chip->read( chip, time, addr ) : -1;
}

static void host_reset_state( nes_mapper_t* m )
{
	uint8_t* const regs = m->u.host.regs;
	int i;
	if ( m->full_reset )
		for ( i = 0; i < 4; i++ )
			m->u.host.ram_order [i] = (uint8_t) i;
	INTERCEPT_WRITES( m, 0x5000, 0x3000 );
	if ( HOST_IS_468( m ) )
	{
		regs [0] = 0x0F;
		regs [1] = 0xFF;
		regs [2] = (m->cart->submapper == 1) ? 0x10 : 0;
		regs [host_line]  = 1;
		regs [host_clock] = 1;
		INTERCEPT_READS( m, 0x5000, 0x1000 );
	}
	else
	{
		memcpy( regs + host_ram, m->u.host.ram_order, 4 );
		m->emu->extra_ram_size = 0x6000;
		mapper446_select_ram( m, 0 );
	}
	host_start( m, 0 );
}

static void host_save_state( nes_mapper_t* m, uint8_t* out )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	memset( out, 0, m->state_size );
	memcpy( out, m->u.host.regs, sizeof m->u.host.regs );
	out += sizeof m->u.host.regs;
	if ( !chip->state )
		return;
	if ( chip->save_state )
		chip->save_state( chip, out );
	else
		memcpy( out, chip->state, chip->state_size );
}

static void host_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	uint8_t* const in        = m->emu->host.state;
	memset( in, 0, sizeof m->emu->host.state );
	memcpy( in, data, NES_MIN( size, m->state_size ) );
	memcpy( m->u.host.regs, in, sizeof m->u.host.regs );
	memcpy( m->u.host.ram_order, m->u.host.regs + host_ram, 4 );
	m->u.host.last_time = 0;
	host_plug( m );
	if ( chip->state )
		nes_mapper_load_state( chip, in + sizeof m->u.host.regs, chip->state_size );
}

static void host_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	m->emu->host.outputs [i] = b;
	if ( i < chip->channel_count )
		chip->set_channel_buf( chip, i, b );
}

static void host_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_mapper_t* const chip = HOST_CHIP( m );
	m->emu->host.eq = *eq;
	if ( chip->set_treble )
		chip->set_treble( chip, eq );
}

static void host_init( nes_mapper_t* m )
{
	memset( HOST_CHIP( m ), 0, sizeof *HOST_CHIP( m ) );
	memset( &m->emu->host, 0, sizeof m->emu->host );
	REGISTER_STATE( m, m->u.host.regs, sizeof m->u.host.regs );
	m->state_size        = host_state_size;
	m->reset_state       = host_reset_state;
	m->apply_mapping     = host_apply_mapping;
	m->write             = host_write;
	m->write_intercepted = host_write_intercepted;
	m->read              = host_read;
	m->run_until         = host_run_until;
	m->next_irq          = host_next_irq;
	m->end_frame         = host_end_frame;
	m->a12_clocked       = host_a12_clocked;
	m->save_state        = host_save_state;
	m->read_state        = host_read_state;
	m->channel_count     = host_osc_count;
	m->set_channel_buf   = host_set_channel_buf;
	m->set_treble        = host_set_treble;
}

/* 342, COOLGIRL: a menu selects what the board does, as with those above, but all
of it uses one set of banks and the menu sets these up in advance. So the game's
writes are only decoded here; what they change is always mapped in the same way.
$5000-$5007 are the board's own registers until they get locked.

The menu keeps what games save in the last 8M of the flash ROM, as the RAM has
room for one. That is there if the image has the battery bit. */

enum { /* what logic can be */
	cool_unrom = 1, cool_cnrom = 2, cool_m78 = 3, cool_m97 = 4, cool_m93 = 5, cool_nanjing = 6, cool_m18 = 7,
	cool_axrom = 8, cool_m228 = 9, cool_m11 = 0x0A, cool_m66 = 0x0B, cool_m87 = 0x0C, cool_jy = 0x0D,
	cool_h3001 = 0x0E, cool_mmc5 = 0x0F, cool_mmc1 = 0x10, cool_mmc2 = 0x11, cool_m152 = 0x12, cool_vrc3 = 0x13,
	cool_mmc3 = 0x14, cool_m112 = 0x15, cool_tc0190 = 0x16, cool_m42 = 0x17, cool_vrc4 = 0x18, cool_fme7 = 0x19,
	cool_g101 = 0x1A, cool_m79 = 0x1B, cool_m133 = 0x1C, cool_m36 = 0x1D, cool_m70 = 0x1E, cool_m184 = 0x1F,
	cool_m38 = 0x20, cool_vrc1 = 0x22, cool_m83 = 0x23, cool_sunsoft3 = 0x24, cool_m89 = 0x25
};

/* Have the bits of var that are in mask be those of value */
#define COOL_SET( var, mask, value ) ((var) = (uint8_t) (((var) & ~(mask)) | ((value) & (mask))))
#define COOL_SET16( var, mask, value ) ((var) = (uint16_t) (((var) & ~(mask)) | ((value) & (mask))))

/* Three of the counters are those of an MMC3 */
#define COOL_HAS_MMC3( s ) \
	((s)->logic == cool_mmc3 || (s)->logic == cool_tc0190 || (s)->logic == cool_jy)

/* The 8K banks of ROM from $8000 */
static void cool_prg_banks( cool_state_t const* s, int banks [4] )
{
	/* which bank is where in 8K, by mode; 4 is for the next 8K of the same */
	static uint8_t const layouts [8] [4] = {
		{ 0, 4, 2, 4 }, { 2, 4, 0, 4 }, { 0, 4, 2, 4 }, { 0, 4, 2, 4 },
		{ 0, 1, 2, 3 }, { 2, 1, 0, 3 }, { 1, 4, 4, 4 }, { 0, 4, 4, 4 }
	};
	static uint8_t const align [8] = { 1, 1, 1, 1, 0, 0, 3, 3 };
	uint8_t const* const layout = layouts [s->prg_mode & 7];
	int const base = (s->base [0] << 8 | s->base [1]) << 1;
	int const and_ = (~(s->prg_mask << 1) & 0xFE) | 1;
	int i;
	for ( i = 0; i < 4; i++ )
		banks [i] = (layout [i] < 4) ?
				(base | (s->prg [layout [i]] & and_)) & ~align [s->prg_mode & 7] : banks [i - 1] + 1;
}

/* Where an 8K bank is in the flash that is kept, NULL if it isn't. That is the end
of all that can be selected. */
static uint8_t* cool_flash( nes_mapper_t const* m, int bank )
{
	int const first = 0x20000 - nes_large_flash_size / 0x2000;
	if ( !m->cart->flash || bank < first )
		return NULL;
	return m->cart->flash + nes_large_flash_ram_size + (int32_t) (bank - first) * 0x2000;
}

static void cool_map( nes_mapper_t* );

/* The commands of the chip that the menu uses. While it says what it is, that is
all it can be read for. */
static void cool_write_flash( nes_mapper_t* m, nes_addr_t addr, int data )
{
	cool_state_t* const s = &m->u.cool.s;
	int const is_unlock1  = (addr & 0x0FFF) == 0x0AAA;
	int const is_unlock2  = (addr & 0x0FFF) == 0x0555;
	int const step        = s->flash_step;
	uint8_t* p;
	int banks [4];
	cool_prg_banks( s, banks );
	p = cool_flash( m, banks [addr >> 13 & 3] );
	
	s->flash_step = flash_idle;
	switch ( step )
	{
	case flash_program:
		if ( p )
			p [addr & 0x1FFF] &= data; /* only erasing sets bits */
		break;
	
	case flash_identify:
		if ( data != 0xF0 )
			s->flash_step = flash_identify;
		break;
	
	case flash_unlock1:
	case flash_erase_unlock1:
		if ( is_unlock2 && data == 0x55 )
			s->flash_step = (uint8_t) (step + 1);
		break;
	
	case flash_unlock2:
		if ( is_unlock1 && data == 0x80 )
			s->flash_step = flash_erase;
		if ( is_unlock1 && data == 0xA0 )
			s->flash_step = flash_program;
		break;
	
	case flash_erase_unlock2:
		if ( data == 0x30 && p )
		{
			uint8_t* const begin = m->cart->flash + nes_large_flash_ram_size;
			memset( begin + (p - begin) / nes_large_flash_sector_size * nes_large_flash_sector_size,
					0xFF, nes_large_flash_sector_size );
		}
		break;
	
	default: /* idle or erase */
		if ( is_unlock1 && data == 0xAA )
			s->flash_step = (uint8_t) (step == flash_erase ? flash_erase_unlock1 : flash_unlock1);
		else if ( is_unlock1 && data == 0x98 && step == flash_idle )
			s->flash_step = flash_identify;
		break;
	}
	if ( s->flash_step == flash_identify || step >= flash_erase_unlock2 )
		cool_map( m ); /* it is read in another way, or cheats have copies of it */
}

/* A byte of what the chip says it is: one of 1G, with sectors of 128K */
static int cool_flash_id( nes_addr_t addr )
{
	static uint8_t const id [] = {
		'Q', 'R', 'Y', 0x02, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x36, 0x00, 0x00, 0x06,
		0x06, 0x09, 0x13, 0x03, 0x05, 0x03, 0x02, 0x1E, 0x02, 0x00, 0x06, 0x00, 0x01, 0xFF, 0x1F, 0x00,
		0x02
	};
	unsigned const n = (addr >> 1 & 0x7F) - 0x10u;
	return (n < sizeof id) ? id [n] : 0;
}

static void cool_map( nes_mapper_t* m )
{
	cool_state_t const* const s = &m->u.cool.s;
	nes_ppu_t* const ppu = &m->emu->ppu;
	int const base     = (s->base [0] << 8 | s->base [1]) << 1;
	int const and_     = (~(s->prg_mask << 1) & 0xFE) | 1;
	int const chr_and  = ((~s->chr_mask & 0x3F) + 1) * 8 - 1;
	int const shift    = s->logic == cool_vrc4 && (s->flags & 2);
	uint16_t const* const chr = s->chr;
	int banks [4];
	int bank;
	int i;
	
	m->emu->cpu.io_size = nes_cpu_io_size;
	cool_prg_banks( s, banks );
	for ( i = 0; i < 4; i++ )
	{
		uint8_t const* const flash = cool_flash( m, banks [i] );
		if ( flash )
			nes_cpu_map_code( &m->emu->cpu, 0x8000 + i * 0x2000, 0x2000, flash );
		else
			set_prg_bank( m, 0x8000 + i * 0x2000, bank_8k, banks [i] );
	}
	
	if ( s->prg_at_6000 )
	{
		set_prg_bank( m, 0x6000, bank_8k, base | (s->prg [cool_prg_6000] & and_) );
	}
	else if ( s->ram_enabled )
	{
		nes_core_enable_prg_6000( m->emu );
		nes_cpu_map_code( &m->emu->cpu, 0x6000, 0x2000, nes_core_extra_ram( m->emu ) + (s->ram_page & 3) * 0x2000 );
	}
	else
	{
		ENABLE_SRAM( m, 0, 0 );
		m->emu->lrom_readable = 0;
	}
	if ( s->flash_step == flash_identify )
		WATCH_PRG( m );
	
	nes_ppu_render_until( ppu, nes_core_clock( m->emu ) )
	ppu->mmc24_enabled = 0;
	for ( i = 0; i < 8; i++ )
	{
		int low = 0; /* bits that come from the address */
		int n   = i;
		switch ( s->chr_mode & 7 )
		{
		case 0: low = 7; n = 0; break;
		case 1: low = 7; n = -1; break;
		case 2:
		case 3:
			n = (s->chr_mode & 1) ? i ^ 4 : i;
			low = !(n & 4);
			n &= (n & 4) ? 7 : 6;
			break;
		case 4:
		case 5: low = 3; n = i & 4; break;
		case 6: low = 1; n = i & 6; break;
		}
		if ( n < 0 ) /* the first 4K, then the second, by scanline */
			bank = i;
		else
			bank = ((chr [n] & ~low) >> shift & ~low) | (i & low);
		set_chr_bank( m, i * 0x400, bank_1k, bank & chr_and );
		if ( (s->chr_mode & 7) == 5 ) /* one more for each half, by tiles as on the MMC2 */
			set_chr_bank_ex( m, i * 0x400, bank_1k, ((chr [n + 1] & ~low) | (i & low)) & chr_and );
	}
	set_tiles_by_row( m, ((s->chr_mode & 7) == 1) ? nes_ppu_rows_select_chr : 0 );
	protect_chr_ram( m, !s->chr_writable );
	
	if ( s->four_screen && ppu->chr_size >= 0x40000 )
	{
		for ( i = 0; i < 8; i++ )
			set_nt_chr( m, i, 0xFC + (i & 3) );
	}
	else if ( s->logic == cool_mmc3 && (s->flags & 1) ) /* TxSROM */
	{
		int pages [4];
		for ( i = 0; i < 4; i++ )
			pages [i] = chr [(s->chr_mode == 3) ? 4 + i : i & 2] >> 7 & 1;
		mirror_manual( m, pages [0], pages [1], pages [2], pages [3] );
	}
	else switch ( s->mirroring & 3 )
	{
	case 0: mirror_vert( m ); break;
	case 1: mirror_horiz( m ); break;
	default: mirror_single( m, s->mirroring & 1 ); break;
	}
}

/* CPU cycles until the counter of the logic gives an interrupt */
static int32_t cool_cycles( cool_state_t const* s )
{
	int const count = s->irq_count;
	switch ( s->logic )
	{
	case cool_m18: {
		int const mask = (s->irq_control & 8) ? 0x0F : (s->irq_control & 4) ? 0xFF : (s->irq_control & 2) ? 0xFFF : 0xFFFF;
		return (s->irq_control & 1) ? (count & mask) + 1 : NO_IRQ;
	}
	case cool_h3001: return (s->irq_control && count) ? count : NO_IRQ;
	case cool_fme7: return (s->irq_control & 2) ? count + 1 : NO_IRQ;
	case cool_m83:
	case cool_sunsoft3: return s->irq_control ? count + 1 : NO_IRQ;
	case cool_m42: return s->irq_control ? 0x6000 - count : NO_IRQ;
	case cool_vrc3: {
		int const mask = (s->irq_control & 4) ? 0xFF : 0xFFFF;
		return (s->irq_control & 2) ? mask + 1 - (count & mask) : NO_IRQ;
	}
	case cool_vrc4:
		if ( !(s->irq_control & 2) )
			break;
		if ( s->irq_control & 4 )
			return 0x100 - (count & 0xFF);
		return ((0x100 - (count & 0xFF)) * nes_ppu_scanline_len - s->irq_dots + 2) / ppu_overclock;
	}
	return NO_IRQ;
}

static void cool_count( cool_state_t* s, int32_t cycles )
{
	for ( ;; )
	{
		int32_t const until = cool_cycles( s );
		int32_t const ran   = NES_MIN( until, cycles );
		int const fired     = (until <= cycles);
		if ( until == NO_IRQ )
			return;
		if ( s->logic == cool_m42 )
		{
			if ( s->irq_count >= 0x6000 ) /* it goes on for so long */
			{
				int32_t const left = 0x8000 - s->irq_count;
				if ( cycles < left )
				{
					s->irq_count = (uint16_t) (s->irq_count + cycles);
					return;
				}
				s->irq_count   = 0;
				s->irq_pending = 0;
				cycles -= left;
				continue;
			}
			s->irq_count = (uint16_t) (s->irq_count + ran);
		}
		else if ( s->logic == cool_vrc3 )
		{
			int const mask = (s->irq_control & 4) ? 0xFF : 0xFFFF;
			COOL_SET16( s->irq_count, mask, fired ? s->irq_latch : s->irq_count + ran );
		}
		else if ( s->logic == cool_vrc4 && fired )
		{
			s->irq_count = s->irq_latch & 0xFF;
			s->irq_dots  = 0;
		}
		else if ( s->logic == cool_vrc4 && !(s->irq_control & 4) )
		{
			int32_t const dots = s->irq_dots + ran * ppu_overclock;
			s->irq_count = (uint16_t) (s->irq_count + dots / nes_ppu_scanline_len);
			s->irq_dots  = (uint16_t) (dots % nes_ppu_scanline_len);
		}
		else if ( s->logic == cool_vrc4 )
		{
			s->irq_count = (uint16_t) (s->irq_count + ran);
		}
		else if ( s->logic == cool_m18 )
		{
			int const mask = (s->irq_control & 8) ? 0x0F : (s->irq_control & 4) ? 0xFF : (s->irq_control & 2) ? 0xFFF : 0xFFFF;
			COOL_SET16( s->irq_count, mask, s->irq_count - ran );
		}
		else
		{
			s->irq_count = (uint16_t) (s->irq_count - ran);
		}
		cycles -= ran;
		if ( !fired )
			return;
		s->irq_pending |= (s->logic != cool_fme7 || (s->irq_control & 1));
		if ( s->logic == cool_sunsoft3 )
			s->irq_control = 0;
	}
}

static void cool_run_until( nes_mapper_t* m, nes_time_t time )
{
	cool_mapper_t* const h = &m->u.cool;
	if ( COOL_HAS_MMC3( &h->s ) )
		mmc3_run_until( m, time );
	if ( time > h->last_time )
	{
		if ( h->s.logic == cool_mmc5 )
		{
			/* a scanline in the frame */
			nes_time_t const at = MMC5_IRQ_COMPARE_TIME( m, h->s.irq_count );
			if ( h->s.irq_count && h->s.irq_count < 240 && at > h->last_time && at <= time && PPU_ENABLED( m ) )
				h->s.irq_pending = h->s.irq_control != 0;
		}
		else
		{
			cool_count( &h->s, time - h->last_time );
		}
		h->last_time = time;
	}
}

static nes_time_t cool_next_irq( nes_mapper_t* m, nes_time_t present )
{
	cool_mapper_t* const h = &m->u.cool;
	int32_t cycles;
	if ( COOL_HAS_MMC3( &h->s ) )
		return mmc3_next_irq( m, present );
	if ( h->s.irq_pending )
		return 0;
	if ( h->s.logic == cool_mmc5 )
	{
		nes_time_t const at = MMC5_IRQ_COMPARE_TIME( m, h->s.irq_count );
		return (h->s.irq_control && h->s.irq_count && h->s.irq_count < 240 && at > h->last_time && PPU_ENABLED( m )) ?
				at : NO_IRQ;
	}
	cycles = cool_cycles( &h->s );
	if ( h->s.logic == cool_fme7 && !(h->s.irq_control & 1) )
		cycles = NO_IRQ;
	return (cycles == NO_IRQ) ? NO_IRQ : h->last_time + cycles;
}

static void cool_end_frame( nes_mapper_t* m, nes_time_t time )
{
	cool_run_until( m, time );
	m->u.cool.last_time -= time;
	m->u.mmc3.next_time = mmc3_first_scanline;
}

static void cool_a12_clocked( nes_mapper_t* m )
{
	if ( COOL_HAS_MMC3( &m->u.cool.s ) )
		mmc3_a12_clocked( m );
}

static void cool_write_mmc1( cool_state_t* s, nes_addr_t addr, int data )
{
	int value;
	if ( data & 0x80 )
	{
		s->load     = 0x20;
		s->prg_mode = 0;
		COOL_SET( s->prg [2], 0x1F, 0x1E );
		return;
	}
	s->load = (uint8_t) ((s->load >> 1 & 0x1F) | (data << 5 & 0x20));
	if ( !(s->load & 1) )
		return;
	value   = s->load >> 1 & 0x1F;
	s->load = 0x20;
	switch ( addr >> 13 & 3 )
	{
	case 0:
		if ( (value & 0x0C) == 0x0C )
		{
			s->prg_mode = 0;
			COOL_SET( s->prg [2], 0x1E, 0x1E );
		}
		else if ( (value & 0x0C) == 8 )
		{
			s->prg_mode = 1;
			COOL_SET( s->prg [2], 0x1E, 0 );
		}
		else
		{
			s->prg_mode = 7;
		}
		s->chr_mode  = (value & 0x10) ? 4 : 0;
		s->mirroring = (value & 3) ^ 2;
		break;
	
	case 1:
		COOL_SET16( s->chr [0], 0x7C, value << 2 );
		if ( s->flags & 1 ) /* 16K of RAM */
			s->ram_page = 2 | (~value >> 3 & 1);
		COOL_SET( s->prg [0], 0x20, value << 1 );
		COOL_SET( s->prg [2], 0x20, value << 1 );
		break;
	
	case 2: COOL_SET16( s->chr [4], 0x7C, value << 2 ); break;
	
	case 3:
		COOL_SET( s->prg [0], 0x1E, value << 1 );
		s->ram_enabled = !(value & 0x10);
		break;
	}
}

static void cool_write_mmc3( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	static uint8_t const chr_regs [6] = { 0, 2, 4, 5, 6, 7 };
	cool_state_t* const s = &m->u.cool.s;
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		s->index = data & 7;
		if ( !(s->flags & 6) )
			s->prg_mode = (data & 0x40) ? 5 : 4;
		if ( !(s->flags & 4) )
			s->chr_mode = (data & 0x80) ? 3 : 2;
		break;
	case 0x8001:
		if ( s->index < 6 )
			COOL_SET16( s->chr [chr_regs [s->index]], 0xFF, data );
		else if ( !(s->flags & 2) )
			s->prg [s->index - 6] = (uint8_t) data;
		break;
	case 0xA000:
		if ( !(s->flags & 4) )
			s->mirroring = data & 1;
		break;
	case 0xA001: break;
	case 0xE001:
		if ( s->flags & 4 )
			break;
		/* fall through */
	default: mmc3_write( m, time, addr, data ); break;
	}
}

/* Registers of the VRC2 and VRC4 are on various lines */
static void cool_write_vrc4( nes_mapper_t* m, nes_addr_t addr, int data )
{
	static uint8_t const lines [4] [2] = { { 0x40 | 2, 0x80 | 4 }, { 2, 1 }, { 0x15, 0x2A }, { 0x0A, 5 } };
	cool_state_t* const s = &m->u.cool.s;
	uint8_t const* const line = lines [(s->flags & 1) | (s->flags >> 1 & 2)];
	int const reg = ((addr & line [1]) != 0) << 1 | ((addr & line [0]) != 0);
	switch ( addr >> 12 & 7 )
	{
	case 0: COOL_SET( s->prg [0], 0x1F, data ); break;
	case 1:
		if ( reg & 2 )
			COOL_SET( s->prg_mode, 1, data >> 1 );
		else if ( data != 0xFF )
			s->mirroring = data & 3;
		break;
	case 2: COOL_SET( s->prg [1], 0x1F, data ); break;
	case 7:
		if ( reg < 2 )
		{
			COOL_SET16( s->irq_latch, 0x0F << (reg * 4), data << (reg * 4) );
			break;
		}
		s->irq_pending = 0;
		if ( reg == 3 )
		{
			COOL_SET( s->irq_control, 2, s->irq_control << 1 );
			break;
		}
		s->irq_control = data & 7;
		if ( data & 2 )
		{
			s->irq_count = s->irq_latch & 0xFF;
			s->irq_dots  = 0;
		}
		break;
	default:
		COOL_SET16( s->chr [((addr >> 12 & 7) - 3) * 2 | reg >> 1], 0x0F << ((reg & 1) * 4), data << ((reg & 1) * 4) );
		break;
	}
}

static void cool_write_m18( cool_state_t* s, nes_addr_t addr, int data )
{
	int const reg   = (addr >> 10 & 0x1C) | (addr & 3);
	int const shift = (reg & 1) * 4;
	if ( reg < 6 )
		COOL_SET( s->prg [reg >> 1], 0x0F << shift, data << shift );
	else if ( reg >= 8 && reg < 0x18 )
		COOL_SET16( s->chr [(reg - 8) >> 1], 0x0F << shift, data << shift );
	else if ( reg >= 0x18 && reg < 0x1C )
		COOL_SET16( s->irq_latch, 0x0F << (reg & 3) * 4, data << (reg & 3) * 4 );
	else if ( reg == 0x1C || reg == 0x1D )
	{
		s->irq_pending = 0;
		if ( reg & 1 )
			s->irq_control = data & 0x0F;
		else
			s->irq_count = s->irq_latch;
	}
	else if ( reg == 0x1E )
		s->mirroring = (uint8_t) ((data & 2) ? data & 3 : ~data & 1);
}

static void cool_write_fme7( cool_state_t* s, nes_addr_t addr, int data )
{
	if ( addr < 0xA000 )
	{
		s->index = data & 0x0F;
		return;
	}
	if ( addr >= 0xC000 )
		return;
	switch ( s->index )
	{
	case 8:
		s->ram_enabled = (uint8_t) (data >> 7);
		s->prg_at_6000 = !(data & 0x40);
		s->prg [cool_prg_6000] = data & 0x3F;
		break;
	case 9:
	case 10:
	case 11: COOL_SET( s->prg [s->index - 9], 0x3F, data ); break;
	case 12: s->mirroring = data & 3; break;
	case 13:
		s->irq_pending = 0;
		s->irq_control = (uint8_t) ((data >> 6 & 2) | (data & 1)); /* counts, and tells */
		break;
	case 14: COOL_SET16( s->irq_count, 0x00FF, data ); break;
	case 15: COOL_SET16( s->irq_count, 0xFF00, data << 8 ); break;
	default: COOL_SET16( s->chr [s->index], 0xFF, data ); break;
	}
}

static void cool_write_jy( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	cool_state_t* const s = &m->u.cool.s;
	switch ( addr >> 12 )
	{
	case 0x8: COOL_SET( s->prg [addr & 3], 0x3F, data ); break;
	case 0x9: COOL_SET16( s->chr [addr & 7], 0xFF, data ); break;
	case 0xD:
		if ( (addr & 3) == 1 )
			s->mirroring = data & 3;
		break;
	case 0xC:
		switch ( addr & 7 )
		{
		case 0: mmc3_write( m, time, (data & 1) ? 0xE001 : 0xE000, 0 ); break;
		case 2: mmc3_write( m, time, 0xE000, 0 ); break;
		case 3: mmc3_write( m, time, 0xE001, 0 ); break;
		case 5:
			mmc3_write( m, time, 0xC000, data ^ s->regs [0] );
			mmc3_write( m, time, 0xC001, 0 );
			break;
		case 6: s->regs [0] = (uint8_t) data; break;
		}
		break;
	}
}

static void cool_write_m83( cool_state_t* s, nes_addr_t addr, int data )
{
	switch ( addr >> 8 & 3 )
	{
	case 0: COOL_SET( s->prg [0], 0x1E, data << 1 ); break;
	case 1:
		s->mirroring = data & 3;
		COOL_SET( s->prg_mode, 4, data >> 2 );
		s->prg_at_6000 = data >> 5 & 1;
		s->load        = (uint8_t) (data >> 7);
		break;
	case 2:
		if ( addr & 1 )
		{
			s->irq_control = s->load;
			COOL_SET16( s->irq_count, 0xFF00, data << 8 );
		}
		else
		{
			s->irq_pending = 0;
			COOL_SET16( s->irq_count, 0x00FF, data );
		}
		break;
	case 3:
		if ( !(addr & 0x10) )
		{
			static uint8_t const banks [4] = { 0, 1, 2, cool_prg_6000 };
			s->prg [banks [addr & 3]] = (uint8_t) data;
		}
		else if ( !(s->flags & 4) )
		{
			COOL_SET16( s->chr [addr & 7], 0xFF, data );
		}
		else if ( !((addr >> 1 ^ addr >> 2) & 1) ) /* 2K, by registers 0, 1, 6 and 7 */
		{
			COOL_SET16( s->chr [(addr >> 1 & 2) * 2 | (addr & 1) << 1], 0x1FE, data << 1 );
		}
		break;
	}
}

static void cool_write_sunsoft3( cool_state_t* s, nes_addr_t addr, int data )
{
	int const reg = addr >> 12 & 7;
	if ( !(addr & 0x800) )
	{
		s->irq_pending = 0;
		return;
	}
	switch ( reg )
	{
	case 4:
		s->load ^= 1;
		if ( s->load )
			COOL_SET16( s->irq_count, 0xFF00, data << 8 );
		else
			COOL_SET16( s->irq_count, 0x00FF, data );
		break;
	case 5:
		s->load        = 0;
		s->irq_control = data >> 4 & 1;
		break;
	case 6: s->mirroring = data & 3; break;
	case 7: COOL_SET( s->prg [0], 0x1E, data << 1 ); break;
	default: COOL_SET16( s->chr [reg * 2], 0x7E, data << 1 ); break;
	}
}

static void cool_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	cool_state_t* const s = &m->u.cool.s;
	int const reg = addr >> 12 & 7;
	cool_run_until( m, time );
	if ( s->flash_writable && m->cart->flash )
		cool_write_flash( m, addr, data );
	switch ( s->logic )
	{
	case cool_unrom:
		if ( (s->flags & 1) && reg == 1 ) /* Codemasters */
		{
			s->mirroring = 2 | (data >> 4 & 1);
			break;
		}
		COOL_SET( s->prg [0], 0x3E, data << 1 );
		if ( s->flags & 2 ) /* UNROM 512 */
		{
			s->mirroring = (uint8_t) (2 | data >> 7);
			COOL_SET16( s->chr [0], 3, data >> 5 ); /* which the usual CHR mode ignores */
		}
		break;
	case cool_cnrom: COOL_SET16( s->chr [0], 0xF8, data << 3 ); break;
	case cool_m78:
		COOL_SET( s->prg [0], 0x0E, data << 1 );
		COOL_SET16( s->chr [0], 0x78, data >> 1 );
		s->mirroring = !(data & 8);
		break;
	case cool_m97:
		COOL_SET( s->prg [0], 0x3E, data << 1 );
		s->mirroring = !(data & 0x80);
		break;
	case cool_m93:
		COOL_SET( s->prg [0], 0x0E, data >> 3 );
		s->chr_writable = data & 1;
		break;
	case cool_m18: cool_write_m18( s, addr, data ); break;
	case cool_axrom:
		COOL_SET( s->prg [0], 0x3C, data << 2 );
		if ( !(s->flags & 1) )
			s->mirroring = 2 | (data >> 4 & 1);
		break;
	case cool_m228:
		COOL_SET( s->prg [0], 0x3C, addr >> 5 );
		COOL_SET16( s->chr [0], 0xF8, addr << 5 | (data << 3 & 0x18) );
		s->mirroring = addr >> 13 & 1;
		break;
	case cool_m11:
		COOL_SET( s->prg [0], 0x0C, data << 2 );
		COOL_SET16( s->chr [0], 0x78, data >> 1 );
		break;
	case cool_m66:
		COOL_SET( s->prg [0], 0x0C, data >> 2 );
		COOL_SET16( s->chr [0], 0x18, data << 3 );
		break;
	case cool_jy: cool_write_jy( m, time, addr, data ); break;
	case cool_h3001:
		switch ( reg << 3 | (addr & 7) )
		{
		case 0x00: COOL_SET( s->prg [0], 0x3F, data ); break;
		case 0x09: s->mirroring = (uint8_t) (data >> 7); break;
		case 0x0B:
			s->irq_pending = 0;
			s->irq_control = (uint8_t) (data >> 7);
			break;
		case 0x0C:
			s->irq_pending = 0;
			s->irq_count   = s->irq_latch;
			break;
		case 0x0D: COOL_SET16( s->irq_latch, 0xFF00, data << 8 ); break;
		case 0x0E: COOL_SET16( s->irq_latch, 0x00FF, data ); break;
		case 0x10: COOL_SET( s->prg [1], 0x3F, data ); break;
		case 0x20: COOL_SET( s->prg [2], 0x3F, data ); break;
		default:
			if ( reg == 3 )
				COOL_SET16( s->chr [addr & 7], 0xFF, data );
			break;
		}
		break;
	case cool_mmc1: cool_write_mmc1( s, addr, data ); break;
	case cool_mmc2:
		switch ( reg )
		{
		case 2:
			if ( s->flags & 1 ) /* MMC4 */
				COOL_SET( s->prg [0], 0x1F, data << 1 & 0x1E );
			else
				COOL_SET( s->prg [0], 0x0F, data );
			break;
		case 3:
		case 4: COOL_SET16( s->chr [reg - 3], 0x7C, data << 2 ); break;
		case 5:
		case 6: COOL_SET16( s->chr [reg - 1], 0x7C, data << 2 ); break;
		case 7: s->mirroring = data & 1; break;
		}
		break;
	case cool_m152:
		COOL_SET16( s->chr [0], 0x78, data << 3 );
		COOL_SET( s->prg [0], 0x0E, data >> 3 );
		if ( s->flags & 1 )
			s->mirroring = (uint8_t) (2 | data >> 7);
		else
			COOL_SET( s->prg [0], 0x10, data >> 3 );
		break;
	case cool_vrc3:
		if ( reg < 4 )
		{
			COOL_SET16( s->irq_latch, 0x0F << reg * 4, data << reg * 4 );
		}
		else if ( reg == 7 )
		{
			COOL_SET( s->prg [0], 0x0E, data << 1 );
		}
		else if ( reg < 6 )
		{
			s->irq_pending = 0;
			if ( reg == 5 )
				COOL_SET( s->irq_control, 2, s->irq_control << 1 );
			else if ( (s->irq_control = data & 7) & 2 )
				s->irq_count = s->irq_latch;
		}
		break;
	case cool_mmc3: cool_write_mmc3( m, time, addr, data ); break;
	case cool_m112:
		if ( reg < 2 )
		{
			s->index = data & 7;
		}
		else if ( reg < 4 )
		{
			static uint8_t const chr_regs [6] = { 0, 2, 4, 5, 6, 7 };
			if ( s->index < 2 )
				COOL_SET( s->prg [s->index], 0x3F, data );
			else
				COOL_SET16( s->chr [chr_regs [s->index - 2]], 0xFF, data );
		}
		else if ( reg >= 6 )
		{
			s->mirroring = data & 1;
		}
		break;
	case cool_tc0190: {
		int const at = (addr >> 11 & 0x0C) | (addr & 3);
		if ( at < 2 )
			COOL_SET( s->prg [at], 0x3F, data );
		else if ( at < 4 )
			COOL_SET16( s->chr [(at - 2) * 2], 0xFE, data << 1 );
		else if ( at < 8 )
			COOL_SET16( s->chr [at], 0xFF, data );
		else if ( at == 8 )
			mmc3_write( m, time, 0xC000, data ^ 0xFF );
		else if ( at < 12 )
			mmc3_write( m, time, (at == 9) ? 0xC001 : (at == 10) ? 0xE001 : 0xE000, 0 );
		if ( at == ((s->flags & 1) ? 12 : 0) )
			s->mirroring = data >> 6 & 1;
		break;
	}
	case cool_m42:
		if ( !(addr & 0x4000) )
		{
			if ( !(addr & 3) )
				COOL_SET16( s->chr [0], 0xF8, data << 3 );
		}
		else if ( !(addr & 3) )
		{
			COOL_SET( s->prg [cool_prg_6000], 0x0F, data );
		}
		else if ( (addr & 3) == 1 )
		{
			s->mirroring = data >> 3 & 1;
		}
		else if ( (addr & 3) == 2 )
		{
			s->irq_control = data >> 1 & 1;
			if ( !s->irq_control )
				s->irq_count = s->irq_pending = 0;
		}
		break;
	case cool_vrc4: cool_write_vrc4( m, addr, data ); break;
	case cool_fme7: cool_write_fme7( s, addr, data ); break;
	case cool_g101:
		if ( reg == 0 || reg == 2 )
			COOL_SET( s->prg [reg >> 1], 0x3F, data );
		else if ( reg == 1 )
		{
			COOL_SET( s->prg_mode, 1, data >> 1 );
			s->mirroring = data & 1;
		}
		else if ( reg == 3 )
			COOL_SET16( s->chr [addr & 7], 0xFF, data );
		break;
	case cool_m36:
		if ( addr >= 0xFFFE )
			break;
		COOL_SET( s->prg [0], 0x3C, data >> 2 );
		COOL_SET16( s->chr [0], 0x78, data << 3 );
		break;
	case cool_m70:
		COOL_SET( s->prg [0], 0x1E, data >> 3 );
		COOL_SET16( s->chr [0], 0x78, data << 3 );
		break;
	case cool_vrc1:
		if ( reg == 1 )
		{
			s->mirroring = data & 1;
			COOL_SET16( s->chr [0], 0x40, data << 5 );
			COOL_SET16( s->chr [4], 0x40, data << 4 );
		}
		else if ( reg >= 6 )
			COOL_SET16( s->chr [(reg & 1) * 4], 0x3C, data << 2 );
		else if ( !(reg & 1) )
			COOL_SET( s->prg [reg >> 1], 0x0F, data );
		break;
	case cool_m83: cool_write_m83( s, addr, data ); break;
	case cool_sunsoft3: cool_write_sunsoft3( s, addr, data ); break;
	case cool_m89:
		COOL_SET( s->prg [0], 0x0E, data >> 3 );
		COOL_SET16( s->chr [0], 0x78, (data >> 1 & 0x40) | (data << 3 & 0x38) );
		s->mirroring = 2 | (data >> 3 & 1);
		break;
	default: return;
	}
	cool_map( m );
	IRQ_CHANGED( m );
}

static void cool_write_own( cool_state_t* s, int reg, int data )
{
	switch ( reg )
	{
	case 0:
	case 1: s->base [reg] = (uint8_t) data; break;
	case 2:
		s->prg_mask = data & 0x7F;
		COOL_SET( s->chr_mask, 0x20, data >> 2 );
		break;
	case 3:
		s->prg_mode = (uint8_t) (data >> 5);
		COOL_SET16( s->chr [0], 0xF8, data << 3 );
		break;
	case 4:
		s->chr_mode = (uint8_t) (data >> 5);
		COOL_SET( s->chr_mask, 0x1F, data );
		break;
	case 5:
		COOL_SET16( s->chr [0], 0x100, data << 1 );
		COOL_SET( s->prg [0], 0x3E, data >> 1 );
		s->ram_page = data & 3;
		break;
	case 6:
		s->flags = (uint8_t) (data >> 5);
		COOL_SET( s->logic, 0x1F, data );
		break;
	case 7:
		s->locked       = (uint8_t) (data >> 7);
		COOL_SET( s->logic, 0x20, data >> 1 );
		s->four_screen  = data >> 5 & 1;
		s->mirroring    = data >> 3 & 3;
		s->flash_writable = data >> 2 & 1;
		s->chr_writable = data >> 1 & 1;
		s->ram_enabled  = data & 1;
		if ( s->logic == cool_mmc2 )
			s->prg [1] = 0xFD;
		if ( s->logic == cool_m42 )
			s->prg_at_6000 = 1;
		if ( s->logic == cool_h3001 )
			s->prg [1] = 1;
		break;
	}
}

static void cool_write_mmc5( nes_mapper_t* m, nes_addr_t addr, int data )
{
	cool_state_t* const s = &m->u.cool.s;
	switch ( addr )
	{
	case 0x5105:
		s->four_screen = (data == 0xFF);
		if ( !s->four_screen )
		{
			static uint8_t const modes [4] = { 2, 0, 1, 3 };
			s->mirroring = modes [(data >> 3 & 2) | (data >> 2 & 1)];
		}
		break;
	case 0x5115:
		COOL_SET( s->prg [0], 0x1F, data & 0x1E );
		COOL_SET( s->prg [1], 0x1F, data | 1 );
		break;
	case 0x5116:
	case 0x5117: COOL_SET( s->prg [addr & 3], 0x1F, data ); break;
	case 0x5203:
		s->irq_pending = 0;
		s->irq_count   = (uint16_t) data;
		break;
	case 0x5204:
		s->irq_pending = 0;
		s->irq_control = (uint8_t) (data >> 7);
		break;
	default:
		if ( addr >= 0x5120 && addr <= 0x512B && !(addr & 4) )
			COOL_SET16( s->chr [(addr >> 1 & 4) | (addr & 3)], 0xFF, data );
		break;
	}
}

static void cool_write_nanjing( cool_state_t* s, nes_addr_t addr, int data )
{
	uint8_t* const regs = s->regs;
	if ( addr == 0x5101 )
	{
		if ( regs [4] && !data )
			regs [5] ^= 1;
		regs [4] = (uint8_t) data;
	}
	else if ( addr == 0x5100 && data == 6 )
	{
		s->prg_mode &= ~1;
		s->prg [1]   = 0x0C;
	}
	else if ( (addr & 0xF000) == 0x5000 )
	{
		switch ( addr >> 8 & 3 )
		{
		case 0:
			s->prg_mode |= 1;
			COOL_SET( s->prg [0], 0x3C, data << 2 );
			COOL_SET( s->chr_mode, 1, data >> 7 );
			regs [1] = (uint8_t) data;
			break;
		case 1: regs [3] = (uint8_t) data; break;
		case 2:
			s->prg_mode |= 1;
			COOL_SET( s->prg [0], 0xC0, data << 6 );
			regs [0] = (uint8_t) data;
			break;
		case 3: regs [2] = (uint8_t) data; break;
		}
	}
}

static int cool_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	cool_state_t* const s = &m->u.cool.s;
	int const is_79 = (addr & 0x6100) == 0x4100; /* where that and its like have a register */
	if ( addr < 0x4020 || addr > 0x7FFF )
		return 0;
	cool_run_until( m, time );
	if ( addr >= 0x6000 && s->ram_enabled && !s->prg_at_6000 )
		nes_core_extra_ram( m->emu ) [(s->ram_page & 3) * 0x2000 + (addr & 0x1FFF)] = (uint8_t) data;
	if ( (addr & 0xF000) == 0x5000 && !s->locked )
		cool_write_own( s, addr & 7, data );
	
	switch ( s->logic )
	{
	case cool_nanjing: cool_write_nanjing( s, addr, data ); break;
	case cool_m87:
		if ( addr >= 0x6000 )
			COOL_SET16( s->chr [0], 0x18, (data << 4 & 0x10) | (data << 2 & 8) );
		break;
	case cool_jy: /* multiplies */
		if ( addr == 0x5800 || addr == 0x5801 )
			s->regs [1 + (addr & 1)] = (uint8_t) data;
		break;
	case cool_mmc5: cool_write_mmc5( m, addr, data ); break;
	case cool_mmc3:
		if ( (s->flags & 2) && addr >= 0x4120 ) /* 189 */
			COOL_SET( s->prg [0], 0x3C, (data | data >> 4) << 2 );
		break;
	case cool_m79:
		if ( is_79 )
		{
			COOL_SET16( s->chr [0], 0x38, data << 3 );
			COOL_SET( s->prg [0], 4, data >> 1 );
		}
		break;
	case cool_m133:
		if ( is_79 )
		{
			COOL_SET16( s->chr [0], 0x18, data << 3 );
			COOL_SET( s->prg [0], 4, data );
		}
		break;
	case cool_m184:
		if ( addr >= 0x6000 )
		{
			COOL_SET16( s->chr [0], 0x1C, data << 2 );
			COOL_SET16( s->chr [4], 0x1C, 0x10 | (data >> 2 & 0x0C) );
		}
		break;
	case cool_m38:
		if ( addr >= 0x7000 )
		{
			COOL_SET( s->prg [0], 0x0C, data << 2 );
			COOL_SET16( s->chr [0], 0x18, data << 1 );
		}
		break;
	}
	if ( addr < 0x6000 || s->logic == cool_m87 || s->logic == cool_mmc3 || s->logic == cool_m184 || s->logic == cool_m38 )
	{
		cool_map( m );
		IRQ_CHANGED( m );
	}
	return 1;
}

static int cool_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	cool_state_t* const s = &m->u.cool.s;
	uint8_t const* const regs = s->regs;
	if ( addr >= 0x8000 )
		return (s->flash_step == flash_identify) ? cool_flash_id( addr ) : -1;
	switch ( s->logic )
	{
	case 0:
		if ( (addr & 0xF000) == 0x5000 )
			return 0;
		break;
	case cool_nanjing:
		if ( (addr & 0x7700) == 0x5100 )
			return (regs [2] | regs [0] | regs [1] | ~regs [3]) & 0xFF;
		if ( (addr & 0x7700) == 0x5500 )
			return (regs [5] & 1) ? regs [2] : regs [1];
		break;
	case cool_jy:
		if ( addr == 0x5800 || addr == 0x5801 )
			return regs [1] * regs [2] >> (addr & 1) * 8 & 0xFF;
		break;
	case cool_mmc5:
		if ( addr == 0x5204 )
		{
			int result;
			cool_run_until( m, time );
			result = s->irq_pending << 7;
			if ( PPU_ENABLED( m ) && time > MMC5_IRQ_COMPARE_TIME( m, 1 ) - 114 && time <= MMC5_IRQ_COMPARE_TIME( m, 239 ) + 114 )
				result |= 0x40;
			s->irq_pending = 0;
			IRQ_CHANGED( m );
			return result;
		}
		break;
	case cool_m36:
		if ( (addr & 0xE100) == 0x4100 )
			return s->prg [0] << 2 & 0x30;
		break;
	case cool_m83:
		if ( (addr & 0xF000) == 0x5000 )
			return s->flags & 3;
		break;
	}
	return -1;
}

static void cool_reset_state( nes_mapper_t* m )
{
	static uint8_t const prg [5] = { 0, 1, 0xFE, 0xFF, 0 };
	cool_state_t* const s = &m->u.cool.s;
	int i;
	memset( s, 0, sizeof *s );
	memset( &m->u.mmc3.s, 0, sizeof m->u.mmc3.s );
	m->u.mmc3.next_time = 0;
	m->u.mmc3.counter_just_clocked = 0;
	m->u.cool.last_time = 0;
	memcpy( s->prg, prg, sizeof prg );
	for ( i = 0; i < 8; i++ )
		s->chr [i] = (uint16_t) i;
	s->prg_mask = 0x78;
	m->emu->extra_ram_size = nes_core_large_ram_size;
	INTERCEPT_WRITES( m, 0x4000, 0x4000 );
	INTERCEPT_READS( m, 0x4000, 0x2000 );
	INTERCEPT_READS( m, 0x8000, 0x8000 );
}

static void cool_save_state( nes_mapper_t* m, uint8_t* out )
{
	cool_state_t s = m->u.cool.s;
	int i;
	for ( i = 0; i < 8; i++ )
		STATE_IN_LE16( s.chr [i] );
	STATE_IN_LE16( s.irq_count );
	STATE_IN_LE16( s.irq_latch );
	STATE_IN_LE16( s.irq_dots );
	memcpy( out, &m->u.mmc3.s, sizeof m->u.mmc3.s );
	memcpy( out + sizeof m->u.mmc3.s, &s, sizeof s );
}

static void cool_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	cool_state_t* const s = &m->u.cool.s;
	int i;
	cool_reset_state( m );
	if ( size < m->state_size )
		return;
	memcpy( &m->u.mmc3.s, data, sizeof m->u.mmc3.s );
	memcpy( s, (uint8_t const*) data + sizeof m->u.mmc3.s, sizeof *s );
	for ( i = 0; i < 8; i++ )
		STATE_IN_LE16( s->chr [i] );
	STATE_IN_LE16( s->irq_count );
	STATE_IN_LE16( s->irq_latch );
	STATE_IN_LE16( s->irq_dots );
	s->index    &= 0x0F;
	s->irq_dots %= nes_ppu_scanline_len;
	if ( s->flash_step > flash_identify )
		s->flash_step = flash_idle;
	if ( s->logic == cool_mmc3 || s->logic == cool_m112 )
		s->index &= 7;
	if ( s->logic == cool_m42 )
		s->irq_count &= 0x7FFF;
}

static void cool_init( nes_mapper_t* m )
{
	REGISTER_STATE( m, &m->u.cool.s, sizeof m->u.mmc3.s + sizeof m->u.cool.s );
	m->reset_state       = cool_reset_state;
	m->apply_mapping     = cool_map;
	m->write             = cool_write;
	m->write_intercepted = cool_write_intercepted;
	m->read              = cool_read;
	m->run_until         = cool_run_until;
	m->next_irq          = cool_next_irq;
	m->end_frame         = cool_end_frame;
	m->a12_clocked       = cool_a12_clocked;
	m->save_state        = cool_save_state;
	m->read_state        = cool_read_state;
}

/* 256, 270, 408 and 436: consoles on a chip (VT02 and later), whose own registers
at $2010 and $4100 select the banks. Those of an MMC3 are names for some of them.
PRG and CHR are the same ROM, unless an image has them apart. Nes_Vt.c has their
picture modes with more colors. */

enum { /* in cpu */
	vt_outer      = 0,
	vt_irq_latch  = 1,
	vt_mode       = 5,  /* $8000 */
	vt_mirroring  = 6,
	vt_prg        = 7,  /* three of them */
	vt_middle     = 10,
	vt_control    = 11,
	vt_port       = 15,
	vt_prg_6000   = 0x12, /* on a VT369, if $411C has it */
	vt_scrambling = 0x1C,
	vt_port_270   = 0x2C,
	vt_serial     = 0x38, /* its directions, then its lines */
	vt_port_408   = 0x39
};

enum { /* in ppu */
	vt_chr_1k     = 2,  /* four of them */
	vt_chr_2k     = 6,  /* two */
	vt_chr_middle = 8,
	vt_chr_mask   = 10
};

#define VT_PCM( s ) ((s)->pcm_mode & 0x10)

enum { vt_pcm_period = 225 };

/* Bits of an opcode that change places. Which way depends on nothing but them. */
static int vt_swap( int n, int bits, int shift )
{
	return (n & ~(bits | bits << shift)) | (n >> shift & bits) | (n & bits) << shift;
}

static void vt_set_opcodes( nes_mapper_t* m )
{
	vt_state_t const* const s = &m->u.vt.s;
	nes_core_t* const core    = m->emu;
	int const control = s->cpu [vt_scrambling];
	int first  = 0; /* the lower one of two bits next to each other */
	int second = 0;
	int apart  = 0; /* or with two in between */
	int i;
	switch ( m->cart->submapper )
	{
	case 10: if ( control & 0x02 ) { first = 0x02; second = 0x10; } break;
	case 11:
		if ( control & 0x02 )
			first = 0x10;
		if ( control & 0x40 )
			second = 0x42;
		break;
	case 12: if ( control & 0x40 ) second = 0x42; break;
	case 13: if ( !(s->reg_4169 & 1) ) apart = 0x02; break;
	case 14: if ( control & 0x40 ) second = 0x40; break;
	case 15: if ( !(s->reg_4169 & 1) ) second = 0x20; break;
	}
	i = first | second << 8 | apart << 16 | 1 << 24;
	if ( i == core->vt.scrambling )
		return;
	core->vt.scrambling = i;
	for ( i = 0; i < 0x100; i++ )
		core->vt.opcodes [i] = (uint8_t) vt_swap( vt_swap( i, first | second, 1 ), apart, 3 );
}

/* What a board has on the lines of the chip: the bits of a bank of PRG that are the
chip's own, and what the others are */
static int vt_outer_bank( nes_mapper_t const* m, int* mask )
{
	vt_state_t const* const s = &m->u.vt.s;
	int const sub = m->cart->submapper;
	int port;
	switch ( nes_cart_mapper_code( m->cart ) )
	{
	case 270:
		port  = s->cpu [vt_port_270];
		*mask = 0x07FF;
		if ( sub == 1 )
			return (port & 2) << 10;
		if ( sub == 3 )
			return (port & 4) << 9;
		return ((port & (sub == 2 ? 2 : 6)) ? 0x0800 : 0) | (port & 1) << 12;
	
	case 408:
		port  = s->cpu [vt_port_408];
		*mask = 0x07FF;
		if ( m->cart->samples_size )
			return (s->cpu [vt_port] >> 5) << 11;
		if ( sub == 12 || sub == 14 )
			return (port & 8) << 8 | (port & 4) << 10;
		return (port & 2) << 10;
	
	case 436:
		if ( sub == 1 )
		{
			*mask = 0xF7FF;
			return ((s->cpu [vt_scrambling] & 5) == 1) ? 0x0800 : 0;
		}
		*mask = 0xF3FF;
		return (s->cpu [vt_port] & 0x20) << 5; /* the rest differs between PRG and CHR */
	}
	*mask = 0x0FFF;
	return 0;
}

static void vt_map_prg( nes_mapper_t* m )
{
	vt_state_t const* const s = &m->u.vt.s;
	int const control = s->cpu [vt_control];
	int const bits    = ((control & 7) == 7) ? 0xFF : 0x3F >> (control & 7);
	int const block   = (s->cpu [vt_outer] & 0xF0) << 4 | (s->cpu [vt_middle] & ~bits);
	int const swap    = (s->cpu [vt_mode] & 0x40) << 8;
	int mask;
	int outer = vt_outer_bank( m, &mask );
	int const is_vt369 = nes_vt369_has_all( m->emu );
	int const relative = is_vt369 ? m->emu->vt.late->relative >> 13 : 0;
	if ( mask == 0xF3FF )
		outer |= (s->cpu [vt_outer] & 0x40) << 5;
	
#define VT_PRG( n ) (((((block | ((n) & bits)) & mask) | outer) + relative) % (m->cart->prg_size >> bank_8k))
	if ( is_vt369 )
	{
		int const other = s->cpu [vt_scrambling];
		nes_core_set_speed( m->emu, (other & 0x80) ? 3 : 1 );
		if ( other & 0x40 )
		{
			nes_core_enable_prg_6000( m->emu );
			set_prg_bank( m, 0x6000, bank_8k, VT_PRG( s->cpu [vt_prg_6000] ) );
		}
		else
		{
			ENABLE_SRAM( m, 1, 0 );
		}
	}
	if ( nes_cart_mapper_code( m->cart ) == 408 && (control & 0x30) == 0x20 )
	{
		/* an MMC1 */
		int const mode = s->mmc1 [0] >> 2 & 3;
		int const bank = s->mmc1 [3] << 1;
		int first = bank;
		int last  = bank;
		if ( mode < 2 )
		{
			first &= ~2;
			last  |= 2;
		}
		else if ( mode == 2 )
		{
			first = 0;
		}
		else
		{
			last = 0xFE;
		}
		set_prg_bank( m, 0x8000, bank_16k, VT_PRG( first ) >> 1 );
		set_prg_bank( m, 0xC000, bank_16k, VT_PRG( last ) >> 1 );
		return;
	}
	set_prg_bank( m, 0x8000 ^ swap, bank_8k, VT_PRG( s->cpu [vt_prg] ) );
	set_prg_bank( m, 0xA000, bank_8k, VT_PRG( s->cpu [vt_prg + 1] ) );
	set_prg_bank( m, 0xC000 ^ swap, bank_8k, VT_PRG( (control & 0x40) ? s->cpu [vt_prg + 2] : 0xFE ) );
	set_prg_bank( m, 0xE000, bank_8k, VT_PRG( 0xFF ) );
#undef VT_PRG
}

/* What tiles are found by in the picture modes that the NES doesn't have. Called
once what is before was drawn. */
static void vt_set_video( nes_mapper_t* m, int block, int bits, int mask, int outer )
{
	vt_state_t const* const s = &m->u.vt.s;
	nes_vt_video_t* const v   = &m->emu->vt.video;
	int const console = m->cart->console;
	int const swap    = (s->cpu [vt_mode] & 0x80) >> 5;
	int const middle  = (s->ppu [vt_chr_mask] & ~bits) << 3 | (s->cpu [vt_outer] & 0x0F) << 11;
	int mode = s->ppu [0] & nes_vt_modes;
	int i;
	if ( console && console < nes_vt_console_vt03 )
		mode &= (console == nes_vt_console_vt02) ? nes_vt_bg_banks | nes_vt_sprite_banks : 0;
	if ( console < nes_vt_console_vt09 )
		mode &= ~nes_vt_wide_bus;
	if ( !(mode & ~(nes_vt_wide_sprites | nes_vt_wide_bus)) )
		mode = 0; /* they do nothing on their own */
	if ( nes_vt369_has_all( m->emu ) )
	{
		v->relative = m->emu->vt.late->relative;
		if ( s->ppu [14] )
			mode |= nes_vt369_mode;
	}
	if ( v->mode != mode )
	{
		if ( (v->mode ^ mode) & nes_vt369_mode )
			nes_vt369_change_pictures( m->emu );
		v->mode = mode;
		m->emu->ppu.palette_changed = 0x18;
	}
	if ( !mode )
		return;
	
	v->mask       = (int32_t) mask << 13 | 0x1FFF;
	v->outer      = (int32_t) outer << 13;
	v->bg_bank    = ((s->ppu [1] & 1) ? s->cpu [vt_mirroring] & 1 : s->ppu [vt_chr_middle] >> 3 & 1) << 2;
	v->vram_bank  = s->ppu [vt_chr_middle] & 7;
	for ( i = 0; i < 8; i++ )
	{
		int const page = i ^ swap;
		int bank = (page < 4) ? (s->ppu [vt_chr_2k + (page >> 1)] & ~1) | (page & 1) : s->ppu [vt_chr_1k + page - 4];
		bank &= bits;
		v->pages [0] [i] = block | bank;
		v->pages [1] [i] = middle | bank << 3;
	}
}

static void vt_map_chr( nes_mapper_t* m )
{
	static uint8_t const sizes [8] = { 0, 1, 2, 0, 3, 4, 5, 0 };
	vt_state_t const* const s = &m->u.vt.s;
	int const mapper = nes_cart_mapper_code( m->cart );
	int const bits   = 0xFF >> sizes [s->ppu [vt_chr_mask] & 7];
	int const swap   = (s->cpu [vt_mode] & 0x80) << 5;
	int const block  = (s->cpu [vt_outer] & 0x0F) << 11 | (s->ppu [vt_chr_middle] & 0x70) << 4 |
			(s->ppu [vt_chr_mask] & ~bits);
	int mask;
	int outer = vt_outer_bank( m, &mask );
	int relative;
	int i;
	if ( s->cpu [vt_mirroring] & 1 )
		mirror_horiz( m );
	else
		mirror_vert( m );
	
	if ( (mapper == 270 && (s->reg_4242 & 1)) || (mapper == 408 && (s->cpu [vt_outer] & 0x08)) )
	{
		set_chr_bank( m, 0, bank_8k, m->cart->chr_size >> bank_8k );
		m->emu->vt.video.mode = 0; /* too small for others */
		return;
	}
	
	if ( mask == 0xF3FF )
		outer |= (s->cpu [vt_outer] & 0x04) << 9;
	nes_ppu_render_until( &m->emu->ppu, nes_core_clock( m->emu ) )
	vt_set_video( m, block, bits, mask, outer );
	mask   = mask << 3 | 7;
	outer *= 8;
	relative = m->emu->vt.video.relative >> bank_1k;
	/* the RAM of some comes after the ROM */
#define VT_CHR( n ) (((((block | ((n) & bits)) & mask) | outer) + relative) % (m->cart->chr_size >> bank_1k))
	for ( i = 0; i < 4; i++ )
	{
		int const bank = s->ppu [vt_chr_2k + (i >> 1)];
		set_chr_bank( m, (i * 0x400) ^ swap, bank_1k, VT_CHR( (i & 1) ? bank | 1 : bank & ~1 ) );
		set_chr_bank( m, (0x1000 + i * 0x400) ^ swap, bank_1k, VT_CHR( s->ppu [vt_chr_1k + i] ) );
	}
#undef VT_CHR
}

static void vt_map( nes_mapper_t* m )
{
	ENABLE_SRAM( m, 1, 0 );
	vt_set_opcodes( m );
	vt_map_prg( m );
	vt_map_chr( m );
}

/* Samples of 8 bits can be played from ROM, instead of those of the DMC */

static void vt_run_until( nes_mapper_t* m, nes_time_t end )
{
	vt_mapper_t* const h = &m->u.vt;
	mmc3_run_until( m, end );
	if ( end <= h->last_time )
		return;
	if ( h->s.pcm_on )
	{
		nes_time_t time = h->last_time + h->s.pcm_wait;
		while ( time <= end )
		{
			nes_addr_t addr;
			if ( !h->s.pcm_size )
			{
				h->s.pcm_on  = 0;
				h->s.pcm_irq = 0x80;
				break;
			}
			addr = h->s.pcm_addr | ((h->s.pcm_mode ^ 3) & 3) << 14;
			nes_apu_write_register( &m->emu->apu, NES_MAX( time, m->emu->apu.last_time ), 0x4011,
					*nes_cpu_get_code( &m->emu->cpu, addr ) >> 1 );
			h->s.pcm_addr = (h->s.pcm_addr + 1) & 0x7FFF;
			h->s.pcm_size--;
			time += vt_pcm_period;
		}
		h->s.pcm_wait = (uint16_t) (time - end);
	}
	h->last_time = end;
}

static nes_time_t vt_next_irq( nes_mapper_t* m, nes_time_t present )
{
	vt_mapper_t* const h = &m->u.vt;
	nes_time_t time = mmc3_next_irq( m, present );
	if ( h->s.pcm_irq )
		return 0;
	if ( h->s.pcm_on )
	{
		nes_time_t const last = h->last_time + h->s.pcm_wait + (nes_time_t) h->s.pcm_size * vt_pcm_period;
		time = NES_MIN( time, last );
	}
	return time;
}

static void vt_end_frame( nes_mapper_t* m, nes_time_t time )
{
	vt_run_until( m, time );
	if ( nes_vt369_has_all( m->emu ) )
	{
		nes_vt369_run_until( m->emu, time );
		m->emu->vt.late->time -= time;
	}
	m->u.vt.last_time   -= time;
	m->u.mmc3.next_time = mmc3_first_scanline;
}

/* As on an MMC3A, a latch of 0 gives no interrupts */
static void vt_write_irq( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_state_t* const s  = &m->u.mmc3.s;
	uint8_t* const enabled = &m->u.vt.s.irq_enabled;
	mmc3_write( m, time, addr, data );
	if ( addr >= 0xE000 )
		*enabled = addr & 1;
	if ( *enabled )
		s->irq_enabled = (s->irq_latch | s->irq_ctr | s->irq_flag) != 0;
	IRQ_CHANGED( m );
}

static int vt_mangle_cpu( nes_mapper_t const* m, int n )
{
	return (nes_cart_mapper_code( m->cart ) == 256 && m->cart->submapper == 2 && n < 2) ? n ^ 1 : n;
}

static int vt_mangle_ppu( nes_mapper_t const* m, int n )
{
	static uint8_t const order [5] [6] = {
		{ 1, 0, 5, 4, 3, 2 },
		{ 0, 1, 2, 3, 4, 5 },
		{ 5, 4, 3, 2, 0, 1 },
		{ 2, 5, 0, 4, 3, 1 },
		{ 1, 0, 5, 4, 3, 2 }
	};
	int const type = m->cart->submapper - 1;
	return ((unsigned) type < 5 && nes_cart_mapper_code( m->cart ) == 256) ? order [type] [n] : n;
}

static void vt_write_mmc1( nes_mapper_t* m, nes_addr_t addr, int data )
{
	vt_state_t* const s = &m->u.vt.s;
	int i;
	if ( data & 0x80 )
	{
		s->mmc1 [0] |= 0x0C;
		s->mmc1_bits  = 0;
		s->mmc1_shift = 0;
	}
	else
	{
		s->mmc1_shift |= (data & 1) << s->mmc1_bits;
		if ( ++s->mmc1_bits == 5 )
		{
			s->mmc1 [addr >> 13 & 3] = s->mmc1_shift;
			s->mmc1_bits  = 0;
			s->mmc1_shift = 0;
		}
	}
	for ( i = 0; i < 6; i++ ) /* the 2K ones last */
	{
		int const first = (i < 4) ? i : (i - 4) * 2;
		int const upper = i < 4;
		s->ppu [vt_chr_1k + i] = (uint8_t) ((s->mmc1 [0] & 0x10) ?
				s->mmc1 [1 + upper] << 2 | first : (s->mmc1 [1] << 2 & ~7) | upper << 2 | first);
	}
	vt_map_prg( m );
	vt_map_chr( m );
}

static void vt_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	static uint8_t const hummer [8] = { 5, 4, 3, 2, 1, 0, 6, 7 };
	vt_state_t* const s = &m->u.vt.s;
	int const control   = s->cpu [vt_control];
	int const mapper    = nes_cart_mapper_code( m->cart );
	vt_run_until( m, time );
	if ( mapper == 408 && (control & 0x20) )
	{
		if ( control & 0x10 )
		{
			s->cpu [vt_prg]     = (uint8_t) (data << 1);
			s->cpu [vt_prg + 1] = (uint8_t) (data << 1 | 1);
			vt_map_prg( m );
		}
		else
		{
			vt_write_mmc1( m, addr, data );
		}
		return;
	}
	if ( control & 0x08 )
		return;
	switch ( addr & 0xE001 )
	{
	case 0x8000: {
		int const changed = s->cpu [vt_mode];
		int index = data & 7;
		if ( mapper == 256 && m->cart->submapper == 1 )
			index = hummer [index];
		else if ( mapper == 256 && m->cart->submapper == 2 && index >= 6 )
			index ^= 1;
		s->cpu [vt_mode] = (uint8_t) ((changed & 0x38) | (data & 0xC0) | index);
		if ( (changed ^ data) & 0x40 )
			vt_map_prg( m );
		if ( (changed ^ data) & 0x80 )
			vt_map_chr( m );
		break;
	}
	
	case 0x8001: {
		int const index = s->cpu [vt_mode] & 7;
		if ( index < 6 )
		{
			s->ppu [(index < 2) ? vt_chr_2k + index : vt_chr_1k + index - 2] = (uint8_t) data;
			vt_map_chr( m );
		}
		else
		{
			s->cpu [vt_prg + index - 6] = (uint8_t) data;
			vt_map_prg( m );
		}
		break;
	}
	
	case 0xA000:
		s->cpu [vt_mirroring] = (uint8_t) data;
		vt_map_chr( m );
		break;
	
	case 0xA001:
		break;
	
	default:
		vt_write_irq( m, time, addr, data );
	}
}

static void vt_write_ppu( nes_mapper_t* m, nes_addr_t addr, int data )
{
	int n = addr & 0x0F;
	if ( n >= vt_chr_1k && n < vt_chr_1k + 6 )
		n = vt_chr_1k + vt_mangle_ppu( m, n - vt_chr_1k );
	if ( m->u.vt.s.ppu [n] != data )
	{
		m->u.vt.s.ppu [n] = (uint8_t) data;
		vt_map_chr( m );
	}
}

/* 408 can have a ROM with bits that are read one by one, after a command */
static void vt_write_serial( nes_mapper_t* m, int data )
{
	vt_state_t* const s = &m->u.vt.s;
	if ( data & 4 )
	{
		s->serial_step    = 0;
		s->serial_command = 0;
		s->serial_pos     = 0;
	}
	else if ( data & ~s->cpu [vt_port_408] & 2 )
	{
		if ( s->serial_step < 8 )
		{
			s->serial_command = (uint8_t) (s->serial_command << 1 | (data >> 3 & 1));
			if ( ++s->serial_step == 8 && s->serial_command != 0x20 )
				s->serial_step = 0;
			else
				s->serial_pos = 0;
		}
		else
		{
			s->serial_out = m->cart->samples [s->serial_pos >> 3 & 0xFF] >> (~s->serial_pos & 7) & 1;
			if ( ++s->serial_pos == 0x800 )
				s->serial_step = 0;
		}
	}
}

/* $4014 can also copy less, from between pages, and to $2007 */
static void vt_write_dma( nes_mapper_t* m, nes_time_t time, int data )
{
	nes_core_t* const core = m->emu;
	int const mode  = m->u.vt.s.dma_mode;
	int const from  = data << 8 | (mode & 0xF0);
	int const shift = (mode >> 1 & 7) ? mode >> 1 & 7 : 8;
	int i;
	for ( i = 0; i < 1 << shift; i++ )
	{
		nes_addr_t const addr = (from + i) & 0xFFFF;
		int const n = *nes_cpu_get_code( &core->cpu, addr );
		if ( !(mode & 1) )
			nes_ppu_write( &core->ppu, time, 0x2004, n );
		else if ( (nes_ppu_write_2007( &core->ppu, time, n ) & nes_ppu_vaddr_clock_mask) )
			mmc3_a12_clocked( m );
	}
	nes_core_take_cycles( core, 2 << shift );
}

static int vt_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	vt_state_t* const s = &m->u.vt.s;
	int const mapper    = nes_cart_mapper_code( m->cart );
	int n;
	if ( nes_vt369_has_all( m->emu ) && nes_vt369_write_io( m->emu, time, addr, data ) )
		return 1;
	if ( addr >= 0x4800 )
		return 0;
	vt_run_until( m, time );
	
	if ( addr < 0x4040 )
	{
		switch ( addr )
		{
		case 0x4012: if ( VT_PCM( s ) ) s->pcm_addr = (uint16_t) (data << 6); break;
		case 0x4013: if ( VT_PCM( s ) ) s->pcm_size = (uint16_t) (data << 4 | 1); break;
		case 0x4014:
			if ( !s->dma_mode )
				return 0;
			vt_write_dma( m, time, data );
			return 1;
		
		case 0x4015:
			if ( !VT_PCM( s ) )
				return 0;
			s->pcm_irq = 0;
			s->pcm_on  = data >> 4 & 1;
			if ( s->pcm_on )
				s->pcm_wait = vt_pcm_period;
			nes_apu_write_register( &m->emu->apu, time, addr, data & ~0x10 );
			IRQ_CHANGED( m );
			return 1;
		
		case 0x4030: s->pcm_mode = (uint8_t) data; break;
		case 0x4034: s->dma_mode = (uint8_t) data; break;
		}
		return 0;
	}
	
	if ( addr == 0x4242 )
	{
		s->reg_4242 = (uint8_t) data;
		vt_map_chr( m );
		return 1;
	}
	if ( addr == 0x4169 )
	{
		s->reg_4169 = (uint8_t) data;
		vt_set_opcodes( m );
		return 1;
	}
	if ( (addr & 0xFFC0) != 0x4100 )
		return 0;
	
	n = addr & 0x3F;
	switch ( n )
	{
	case 1: vt_write_irq( m, time, 0xC000, data & 0xFE ); return 1;
	case 2: vt_write_irq( m, time, 0xC001, 0 ); return 1;
	case 3: vt_write_irq( m, time, 0xE000, 0 ); return 1;
	case 4: vt_write_irq( m, time, 0xE001, 0 ); return 1;
	case vt_prg:
	case vt_prg + 1:
		n = vt_prg + vt_mangle_cpu( m, n - vt_prg );
		break;
	case vt_port_408:
		if ( mapper == 408 && m->cart->samples_size )
			vt_write_serial( m, data );
		break;
	}
	if ( s->cpu [n] == data )
		return 1;
	s->cpu [n] = (uint8_t) data;
	if ( n == vt_scrambling )
		vt_set_opcodes( m );
	vt_map_prg( m );
	if ( n < vt_prg || n >= vt_port )
		vt_map_chr( m );
	return 1;
}

static int vt_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	vt_state_t const* const s = &m->u.vt.s;
	if ( nes_vt369_has_all( m->emu ) )
	{
		int const result = nes_vt369_read_io( m->emu, time, addr );
		if ( result >= 0 )
			return result;
	}
	switch ( addr )
	{
	case 0x4015:
		if ( !VT_PCM( s ) )
			break;
		vt_run_until( m, time );
		return (nes_apu_read_status( &m->emu->apu, time ) & 0x7F) | s->pcm_irq;
	
	case 0x4017:
		if ( s->cpu [vt_control] == 0x14 )
			return (nes_core_read_io( m->emu, addr ) & ~4) | (s->resets & 1) << 2;
		break;
	
	case 0x412C: return (s->resets & 1) << 3;
	
	case 0x4139:
		if ( nes_cart_mapper_code( m->cart ) != 408 || !m->cart->samples_size )
			break;
		if ( s->cpu [vt_serial] & 8 )
			return s->cpu [vt_port_408] & ~1;
		return (s->cpu [vt_port_408] & ~9) | s->serial_out << 3;
	}
	return -1;
}

static void vt_reset_state( nes_mapper_t* m )
{
	vt_mapper_t* const h = &m->u.vt;
	int const sub        = m->cart->submapper;
	memset( &h->s, 0, sizeof h->s );
	memset( &h->mmc3.s, 0, sizeof h->mmc3.s );
	h->mmc3.next_time            = 0;
	h->mmc3.counter_just_clocked = 0;
	h->last_time     = 0;
	h->resets        = m->full_reset ? 0 : (uint8_t) (h->resets + 1);
	h->s.resets      = h->resets;
	h->s.cpu [vt_port] = 0xFF;
	h->s.mmc1 [0]    = 0x0C;
	if ( sub == 10 || sub == 11 )
		h->s.cpu [vt_scrambling] = 0x02;
	if ( sub == 12 || sub == 14 )
		h->s.cpu [vt_scrambling] = 0x40;
	INTERCEPT_WRITES( m, 0x4000, 0x0800 );
	INTERCEPT_READS( m, 0x4000, 0x0800 );
	if ( nes_vt369_has_all( m->emu ) )
	{
		INTERCEPT_WRITES( m, 0x4000, 0x1800 );
		INTERCEPT_READS( m, 0x4000, 0x1800 );
	}
}

static void vt_save_state( nes_mapper_t* m, uint8_t* out )
{
	vt_state_t s = m->u.vt.s;
	STATE_IN_LE16( s.pcm_addr );
	STATE_IN_LE16( s.pcm_size );
	STATE_IN_LE16( s.pcm_wait );
	STATE_IN_LE16( s.serial_pos );
	memcpy( out, &m->u.mmc3.s, sizeof m->u.mmc3.s );
	memcpy( out + sizeof m->u.mmc3.s, &s, sizeof s );
	memcpy( out + sizeof m->u.mmc3.s + sizeof s, m->u.vt.palette, sizeof m->u.vt.palette );
}

static void vt_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	vt_state_t* const s = &m->u.vt.s;
	unsigned const others = sizeof m->u.mmc3.s + sizeof *s;
	if ( size < others )
		return;
	memcpy( &m->u.mmc3.s, data, sizeof m->u.mmc3.s );
	memcpy( s, (uint8_t const*) data + sizeof m->u.mmc3.s, sizeof *s );
	if ( size >= m->state_size ) /* the first ones didn't have it */
		memcpy( m->u.vt.palette, (uint8_t const*) data + others, sizeof m->u.vt.palette );
	STATE_IN_LE16( s->pcm_addr );
	STATE_IN_LE16( s->pcm_size );
	STATE_IN_LE16( s->pcm_wait );
	STATE_IN_LE16( s->serial_pos );
	s->pcm_addr   &= 0x7FFF;
	s->mmc1_bits  %= 5;
	s->serial_out &= 1;
	m->u.vt.resets    = s->resets;
	m->u.vt.last_time = 0;
	vt_map( m );
	m->u.mmc3.next_time = mmc3_first_scanline;
}

static void vt_init( nes_mapper_t* m )
{
	m->emu->vt.present    = 1;
	m->emu->vt.scrambling = 0;
	m->emu->vt.write_ppu  = vt_write_ppu;
	m->emu->vt.fetch      = NULL;
	m->emu->vt.video.colors = !m->cart->console || m->cart->console >= nes_vt_console_vt03;
	REGISTER_STATE( m, &m->u.vt.s, sizeof m->u.mmc3.s + sizeof m->u.vt.s + sizeof m->u.vt.palette );
	m->reset_state       = vt_reset_state;
	m->apply_mapping     = vt_map;
	m->write             = vt_write;
	m->write_intercepted = vt_write_intercepted;
	m->read              = vt_read;
	m->run_until         = vt_run_until;
	m->next_irq          = vt_next_irq;
	m->end_frame         = vt_end_frame;
	m->a12_clocked       = mmc3_a12_clocked;
	m->save_state        = vt_save_state;
	m->read_state        = vt_read_state;
	if ( m->cart->console == nes_vt_console_vt369 )
	{
		/* what its CPU for sound plays */
		memset( &m->emu->adpcm, 0, sizeof m->emu->adpcm );
		blip_synth_init( &m->emu->adpcm.synth, BLIP_GOOD_QUALITY );
		blip_synth_volume( &m->emu->adpcm.synth, BLIP_Q30_ONE / 4, 1 );
		m->channel_count   = 1;
		m->set_channel_buf = mapper594_set_channel_buf;
		m->set_treble      = mapper594_set_treble;
	}
}

/* Boards on which reads do something, opcodes included */

/* 383: an MMC3 with a PAL. As its first 128K are, reads from the lower half take
line 16 of PRG from the bank there, for all of PRG. */

enum { /* in outer */
	pal_a15 = 0,
	pal_a16 = 1,
	pal_a17 = 2  /* and 18 */
};

static void mapper383_map_prg( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	uint8_t const* const outer  = m->u.mmc3.outer;
	int const swap = s->mode >> 5 & 2;
	int const high = outer [pal_a17];
	int banks [4];
	int i;
	banks [swap]     = s->banks [6];
	banks [1]        = s->banks [7];
	banks [swap ^ 2] = 0xFE;
	banks [3]        = 0xFF;
	for ( i = 0; i < 4; i++ )
	{
		int bank = banks [i] & 0x0F;
		int slot = i;
		if ( !high )
			bank = outer [pal_a16] ? (bank & 7) | 8 : (bank & 3) | outer [pal_a15];
		else if ( high == 0x30 )
			slot ^= 2;
		set_prg_bank( m, 0x8000 + slot * 0x2000, bank_8k, high | bank );
	}
	if ( high == 0x30 )
		set_prg_bank( m, 0x6000, bank_8k, 0x3B );
	else
		ENABLE_SRAM( m, 1, 0 );
	WATCH_PRG( m );
}

static void mapper383_map_chr( nes_mapper_t* m )
{
	mmc3_state_t const* const s = &m->u.mmc3.s;
	int const swap  = (s->mode & 0x80) << 5;
	int const outer = m->u.mmc3.outer [pal_a17] << 3;
	int i;
	for ( i = 0; i < 4; i++ )
	{
		int const bank = s->banks [i >> 1];
		set_chr_bank( m, (i * 0x400) ^ swap, bank_1k, (((bank & ~1) | (i & 1)) & 0x7F) | outer );
		set_chr_bank( m, (0x1000 + i * 0x400) ^ swap, bank_1k, (s->banks [2 + i] & 0x7F) | outer );
	}
}

static void mapper383_apply_mapping( nes_mapper_t* m )
{
	mmc3_write( m, 0, 0xA000, m->u.mmc3.s.mirror );
	mapper383_map_chr( m );
	mapper383_map_prg( m );
	m->u.mmc3.next_time = mmc3_first_scanline;
}

static void mapper383_fetch( nes_mapper_t* m, nes_addr_t addr )
{
	mmc3_mapper_t* const h = &m->u.mmc3;
	int line;
	if ( (addr & 0xC000) != 0x8000 || h->outer [pal_a17] )
		return;
	line = h->s.banks [6 + (addr >> 13 & 1)] & 8;
	if ( h->outer [pal_a16] != line )
	{
		h->outer [pal_a16] = (uint8_t) line;
		mapper383_map_prg( m );
	}
}

static int mapper383_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	(void) time;
	mapper383_fetch( m, addr );
	return -1;
}

static void mapper383_write( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	mmc3_state_t* const s = &m->u.mmc3.s;
	if ( addr & 0x0100 )
	{
		m->u.mmc3.outer [pal_a15] = (uint8_t) (addr >> 11 & 4);
		m->u.mmc3.outer [pal_a17] = (uint8_t) (addr & 0x30);
		mapper383_map_prg( m );
		mapper383_map_chr( m );
	}
	switch ( addr & 0xE001 )
	{
	case 0x8000:
		s->mode = (uint8_t) data;
		mapper383_map_prg( m );
		mapper383_map_chr( m );
		break;
	
	case 0x8001: {
		int const index = s->mode & 7;
		s->banks [index] = (uint8_t) data;
		if ( index < 6 )
			mapper383_map_chr( m );
		else
			mapper383_map_prg( m );
		break;
	}
	
	case 0xA001: /* its RAM is always there */
		break;
	
	default:
		mmc3_write( m, time, addr, data );
	}
}

static void mapper383_reset_state( nes_mapper_t* m )
{
	mmc3_reset_state( m );
	INTERCEPT_READS( m, 0x8000, 0x4000 );
}

static void mapper383_init( nes_mapper_t* m )
{
	use_other_cpu( m, mapper383_fetch );
	REGISTER_STATE( m, &m->u.mmc3, sizeof (mmc3_state_t) + 3 );
	m->reset_state   = mapper383_reset_state;
	m->apply_mapping = mapper383_apply_mapping;
	m->write         = mapper383_write;
	m->read          = mapper383_read;
	m->run_until     = mmc3_run_until;
	m->end_frame     = mmc3_end_frame;
	m->next_irq      = mmc3_next_irq;
	m->a12_clocked   = mmc3_a12_clocked;
}

/* 554 (KS-7010): the bank at $6000 and that of CHR come from the address of some
places in PRG, when they are read */

static void mapper554_apply_mapping( nes_mapper_t* m )
{
	int const bank = m->u.regs [0];
	set_prg_bank( m, 0x6000, bank_8k, bank );
	set_prg_bank( m, 0x8000, bank_16k, 5 );
	set_prg_bank( m, 0xC000, bank_16k, 3 );
	set_chr_bank( m, 0, bank_8k, bank );
	WATCH_PRG( m );
}

static int mapper554_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	int const even = addr & ~1;
	(void) time;
	if ( addr - 0xCAB6u < 0x22u || even == 0xEBE2 || even == 0xEE32 || even == 0xFFFC )
	{
		int const bank = addr >> 2 & 0x0F;
		if ( m->u.regs [0] != bank )
		{
			m->u.regs [0] = (uint8_t) bank;
			mapper554_apply_mapping( m );
		}
	}
	return -1;
}

static void mapper554_fetch( nes_mapper_t* m, nes_addr_t addr )
{
	int length;
	int i;
	if ( addr < 0xCAB4 )
		return;
	length = nes_cpu_opcode_length( *nes_cpu_get_code( &m->emu->cpu, addr ) );
	for ( i = 0; i < length; i++ )
		mapper554_read( m, 0, (addr + i) & 0xFFFF );
}

static void mapper554_reset_state( nes_mapper_t* m )
{
	m->u.regs [0] = 0x0F; /* the CPU has just read where to start */
	INTERCEPT_READS( m, 0xC800, 0x3800 );
}

static void mapper554_init( nes_mapper_t* m )
{
	use_other_cpu( m, mapper554_fetch );
	REGISTER_STATE( m, m->u.regs, 1 );
	m->reset_state   = mapper554_reset_state;
	m->apply_mapping = mapper554_apply_mapping;
	m->read          = mapper554_read;
}

/* 355 (3D-BLOCK): NROM with a microcontroller, a PIC16C54 that watches lines 4 to 14
of the address and gives interrupts. Its program comes with the image. It does an
instruction in four cycles of the CPU. */

enum { /* registers of it */
	pic_timer  = 1,
	pic_pcl    = 2,
	pic_status = 3,
	pic_fsr    = 4,
	pic_port_a = 5,
	pic_port_b = 6
};

enum { /* in status */
	pic_c     = 0x01,
	pic_dc    = 0x02,
	pic_z     = 0x04,
	pic_awake = 0x08,
	pic_to    = 0x10
};

static int pic_read( pic_state_t const* s, int n )
{
	int const bus = s->bus;
	if ( !n )
		n = s->regs [pic_fsr] & 0x1F;
	switch ( n )
	{
	case 0: return 0;
	case pic_pcl: return s->pc & 0xFF;
	case pic_fsr: return s->regs [pic_fsr] | 0xE0;
	case pic_port_a: {
		int const in = 1 | (bus >> 5 & 2) | (bus >> 3 & 4) | (bus >> 1 & 8);
		return ((in & s->tris_a) | (s->regs [n] & ~s->tris_a)) & 0x0F;
	}
	case pic_port_b: {
		int const in = (bus >> 12 & 0x01) | (bus >> 6 & 0x02) | (bus >> 8 & 0x04) | (bus >> 8 & 0x08) |
				(bus >> 5 & 0x10) | (bus >> 3 & 0x20) | (bus >> 7 & 0xC0);
		return (in & s->tris_b) | (s->regs [n] & ~s->tris_b & 0xFF);
	}
	}
	return s->regs [n];
}

static void pic_write( pic_state_t* s, int n, int data )
{
	if ( !n )
		n = s->regs [pic_fsr] & 0x1F;
	switch ( n )
	{
	case 0: return;
	case pic_timer:
		s->timer_delay = 2;
		if ( !(s->option & 8) )
			s->prescaler = 0;
		break;
	
	case pic_pcl:
		s->pc = (uint16_t) data;
		s->wait++;
		return;
	
	case pic_port_a: data &= 0x0F; break;
	
	case pic_status:
		data = (data & ~(pic_to | pic_awake)) | (s->regs [n] & (pic_to | pic_awake));
		break;
	}
	s->regs [n] = (uint8_t) data;
}

static void pic_flag( pic_state_t* s, int flag, int on )
{
	s->regs [pic_status] = (uint8_t) ((s->regs [pic_status] & ~flag) | (on ? flag : 0));
}

static void pic_step( pic_state_t* s, uint8_t const* rom )
{
	int op, n, old, out, carry;
	
	s->wait = 0;
	if ( !(s->regs [pic_status] & pic_awake) )
		return;
	
	op = (rom [s->pc * 2] | rom [s->pc * 2 + 1] << 8) & 0xFFF;
	s->pc = (s->pc + 1) & 0x1FF;
	n   = op & 0x1F;
	old = 0;
	if ( op < 0x800 && op >= 0x080 )
		old = pic_read( s, n );
	carry = s->regs [pic_status] & pic_c;
	out   = -1;
	
	switch ( op >> 8 )
	{
	case 0: case 1: case 2: case 3:
		switch ( op >> 6 )
		{
		case 0x0:
			if ( op & 0x20 )
			{
				pic_write( s, n, s->w );
				break;
			}
			switch ( op )
			{
			case 2: s->option = s->w & 0x3F; break;
			case 3:
				if ( s->option & 8 )
					s->prescaler = 0;
				pic_flag( s, pic_to, 1 );
				pic_flag( s, pic_awake, 0 );
				break;
			case 4:
				if ( s->option & 8 )
					s->prescaler = 0;
				pic_flag( s, pic_to | pic_awake, 1 );
				break;
			case 5: s->tris_a = s->w | 0xF0; break;
			case 6: s->tris_b = s->w; break;
			}
			break;
		
		case 0x1: out = 0; break;
		case 0x2: out = old - s->w; break;
		case 0x3:
		case 0xB: out = old - 1; break;
		case 0x4: out = old | s->w; break;
		case 0x5: out = old & s->w; break;
		case 0x6: out = old ^ s->w; break;
		case 0x7: out = old + s->w; break;
		case 0x8: out = old; break;
		case 0x9: out = ~old; break;
		case 0xA:
		case 0xF: out = old + 1; break;
		case 0xC: out = old >> 1 | carry << 7; break;
		case 0xD: out = old << 1 | carry; break;
		case 0xE: out = old << 4 | old >> 4; break;
		}
		if ( op >= 0x40 )
		{
			int const w = s->w;
			out &= 0xFF;
			if ( op & 0x20 )
				pic_write( s, n, out );
			else
				s->w = (uint8_t) out;
			switch ( op >> 6 )
			{
			case 0x2:
				pic_flag( s, pic_c, old >= w );
				pic_flag( s, pic_dc, (old & 0x0F) >= (w & 0x0F) );
				pic_flag( s, pic_z, !out );
				break;
			case 0x7:
				pic_flag( s, pic_c, old + w > 0xFF );
				pic_flag( s, pic_dc, (old & 0x0F) + (w & 0x0F) > 0x0F );
				pic_flag( s, pic_z, !out );
				break;
			case 0xB:
			case 0xF:
				if ( !out )
				{
					s->pc = (s->pc + 1) & 0x1FF;
					s->wait++;
				}
				break;
			case 0xC: pic_flag( s, pic_c, old & 1 ); break;
			case 0xD: pic_flag( s, pic_c, old & 0x80 ); break;
			case 0xE: break;
			default: pic_flag( s, pic_z, !out );
			}
		}
		break;
	
	case 4: pic_write( s, n, old & ~(1 << (op >> 5 & 7)) ); break;
	case 5: pic_write( s, n, old | 1 << (op >> 5 & 7) ); break;
	case 6:
	case 7:
		if ( (old >> (op >> 5 & 7) & 1) == (op >> 8 & 1) )
		{
			s->pc = (s->pc + 1) & 0x1FF;
			s->wait++;
		}
		break;
	
	case 8:
		s->w = (uint8_t) op;
		s->pc = s->stack [1];
		s->stack [1] = s->stack [0];
		s->wait++;
		break;
	
	case 9:
		s->stack [0] = s->stack [1];
		s->stack [1] = s->pc;
		s->pc = op & 0xFF;
		s->wait++;
		break;
	
	case 10:
	case 11:
		s->pc = op & 0x1FF;
		s->wait++;
		break;
	
	default:
		switch ( op >> 8 )
		{
		case 12: s->w  = (uint8_t) op; break;
		case 13: s->w |= op & 0xFF; break;
		case 14: s->w &= op & 0xFF; break;
		case 15: s->w ^= op & 0xFF; break;
		}
		if ( op >= 0xD00 )
			pic_flag( s, pic_z, !s->w );
	}
	
	if ( !(s->option & 0x20) ) /* the timer counts instructions, not a pin */
	{
		if ( s->timer_delay )
		{
			s->timer_delay--;
		}
		else if ( s->option & 8 )
		{
			s->regs [pic_timer] = (uint8_t) (s->regs [pic_timer] + s->wait + 1);
		}
		else
		{
			int const shift = (s->option & 7) + 1;
			int const count = s->prescaler + s->wait + 1;
			s->regs [pic_timer] = (uint8_t) (s->regs [pic_timer] + (count >> shift));
			s->prescaler = (uint8_t) (count & ((1 << shift) - 1));
		}
	}
}

/* Its pin holds the line of interrupts low */
#define PIC_IRQ( s ) (!((s)->tris_a & 1) && !((s)->regs [pic_port_a] & 1))

/* Before each instruction: the time that the last one took. The CPU first reads that
from PRG, then has another address if it uses one. */
static void mapper355_fetch( nes_mapper_t* m, nes_addr_t addr )
{
	nes_core_t* const core = m->emu;
	pic_mapper_t* const h  = &m->u.pic;
	pic_state_t* const s   = &h->s;
	int const irq          = PIC_IRQ( s );
	nes_time_t const now   = nes_core_clock( core );
	int const cycles       = (int) (now - h->last_time);
	int i;
	h->last_time = now;
	/* only every fourth cycle matters */
	for ( i = 3 - s->phase; i < cycles; i += 4 )
	{
		if ( s->wait )
		{
			s->wait--;
			continue;
		}
		s->bus = (i < s->length) ? s->code : (uint16_t) core->vt.bus;
		pic_step( s, m->cart->samples );
	}
	s->phase     = (uint8_t) ((s->phase + cycles) & 3);
	s->code      = (uint16_t) addr;
	s->length    = (uint8_t) nes_cpu_opcode_length( *nes_cpu_get_code( &core->cpu, addr ) );
	core->vt.bus = addr;
	if ( irq != PIC_IRQ( s ) )
		IRQ_CHANGED( m );
}

static nes_time_t mapper355_next_irq( nes_mapper_t* m, nes_time_t present )
{
	(void) present;
	return PIC_IRQ( &m->u.pic.s ) ? 0 : NES_MAPPER_NO_IRQ;
}

static void mapper355_end_frame( nes_mapper_t* m, nes_time_t time )
{
	m->u.pic.last_time -= time;
}

static void mapper355_apply_mapping( nes_mapper_t* m )
{
	set_prg_bank( m, 0x8000, bank_32k, 0 );
	set_chr_bank( m, 0, bank_8k, 0 );
}

static void mapper355_reset_state( nes_mapper_t* m )
{
	pic_state_t* const s = &m->u.pic.s;
	s->pc     = 0x1FF;
	s->option = 0x3F;
	s->tris_a = 0xFF;
	s->tris_b = 0xFF;
	s->regs [pic_status] = pic_to | pic_awake;
	m->u.pic.last_time   = nes_core_clock( m->emu );
}

static void mapper355_save_state( nes_mapper_t* m, uint8_t* out )
{
	pic_state_t s = m->u.pic.s;
	s.bus    = (uint16_t) m->emu->vt.bus;
	s.cycles = (uint16_t) (nes_core_clock( m->emu ) - m->u.pic.last_time);
	STATE_IN_LE16( s.pc );
	STATE_IN_LE16( s.bus );
	STATE_IN_LE16( s.code );
	STATE_IN_LE16( s.cycles );
	STATE_IN_LE16( s.stack [0] );
	STATE_IN_LE16( s.stack [1] );
	memcpy( out, &s, sizeof s );
}

static void mapper355_read_state( nes_mapper_t* m, const void* data, unsigned size )
{
	pic_state_t* const s = &m->u.pic.s;
	if ( size < sizeof *s )
		return;
	memcpy( s, data, sizeof *s );
	STATE_IN_LE16( s->pc );
	STATE_IN_LE16( s->bus );
	STATE_IN_LE16( s->code );
	STATE_IN_LE16( s->cycles );
	STATE_IN_LE16( s->stack [0] );
	STATE_IN_LE16( s->stack [1] );
	s->pc        &= 0x1FF;
	s->stack [0] &= 0x1FF;
	s->stack [1] &= 0x1FF;
	s->phase     &= 3;
	m->emu->vt.bus     = s->bus;
	m->u.pic.last_time = nes_core_clock( m->emu ) - s->cycles;
	mapper355_apply_mapping( m );
}

static void mapper355_init( nes_mapper_t* m )
{
	m->apply_mapping = mapper355_apply_mapping;
	if ( m->cart->samples_size < 0x400 )
		return; /* some images lack its program */
	use_other_cpu( m, mapper355_fetch );
	REGISTER_STATE( m, &m->u.pic.s, sizeof m->u.pic.s );
	m->reset_state = mapper355_reset_state;
	m->next_irq    = mapper355_next_irq;
	m->end_frame   = mapper355_end_frame;
	m->save_state  = mapper355_save_state;
	m->read_state  = mapper355_read_state;
}

/* The sound chip of a disk system, on conversions that have it. It answers at
$4040-$4097 before the mapper does; the rest is passed on. */

static int has_disk_sound( int mapper )
{
	switch ( mapper )
	{
	case 42:
	case 103:
	case 125:
	case 303:
	case 306:
	case 307:
	case 309:
	case 347:
	case 353:
	case 359:
	case 535:
	case 538:
	case 539:
	case 540:
	case 548:
	case 549: return 1;
	}
	return 0;
}

static void disk_sound_reset_state( nes_mapper_t* m )
{
	if ( m->emu->disk_sound.reset_state )
		m->emu->disk_sound.reset_state( m );
	nes_fds_apu_reset( &m->emu->disk_sound.apu );
	INTERCEPT_WRITES( m, 0x4000, 0x0800 );
	INTERCEPT_READS( m, 0x4000, 0x0800 );
}

static int disk_sound_write_intercepted( nes_mapper_t* m, nes_time_t time, nes_addr_t addr, int data )
{
	if ( addr >= 0x4040 && addr <= 0x408A )
	{
		nes_fds_apu_write( &m->emu->disk_sound.apu, time, addr, data );
		return 1;
	}
	return m->emu->disk_sound.write_intercepted ?
			m->emu->disk_sound.write_intercepted( m, time, addr, data ) : 0;
}

static int disk_sound_read( nes_mapper_t* m, nes_time_t time, nes_addr_t addr )
{
	if ( addr >= 0x4040 && addr <= 0x4097 )
	{
		int const data = nes_fds_apu_read( &m->emu->disk_sound.apu, time, addr );
		if ( data >= 0 )
			return data | 0x40; /* two bits are open */
	}
	return m->emu->disk_sound.read ? m->emu->disk_sound.read( m, time, addr ) : -1;
}

static void disk_sound_end_frame( nes_mapper_t* m, nes_time_t time )
{
	if ( m->emu->disk_sound.end_frame )
		m->emu->disk_sound.end_frame( m, time );
	nes_fds_apu_end_frame( &m->emu->disk_sound.apu, time );
}

static void disk_sound_set_channel_buf( nes_mapper_t* m, int i, blip_buffer_t* b )
{
	(void) i;
	m->emu->disk_sound.apu.output = b;
}

static void disk_sound_set_treble( nes_mapper_t* m, blip_eq_t const* eq )
{
	nes_fds_apu_treble_eq( &m->emu->disk_sound.apu, eq );
}

static void disk_sound_add( nes_mapper_t* m )
{
	nes_fds_apu_init( &m->emu->disk_sound.apu );
	m->emu->disk_sound.reset_state       = m->reset_state;
	m->emu->disk_sound.read              = m->read;
	m->emu->disk_sound.write_intercepted = m->write_intercepted;
	m->emu->disk_sound.end_frame         = m->end_frame;
	m->reset_state       = disk_sound_reset_state;
	m->read              = disk_sound_read;
	m->write_intercepted = disk_sound_write_intercepted;
	m->end_frame         = disk_sound_end_frame;
	m->channel_count     = fds_osc_count;
	m->set_channel_buf   = disk_sound_set_channel_buf;
	m->set_treble        = disk_sound_set_treble;
}

static int mapper_start( nes_mapper_t* m, nes_cart_t const* cart, struct nes_core* emu )
{
	void (*init)( nes_mapper_t* ) = NULL;
	
	switch ( nes_cart_mapper_code( cart ) )
	{
		case   0: init = mapper000_init; break;
		case   1: init = mapper001_init; break;
		case   2: init = mapper002_init; break;
		case   3: init = mapper003_init; break;
		case   4: init = mapper004_init; break;
		case   5: init = mapper005_init; break;
		case   6: init = smc_init; break;
		case   7: init = mapper007_init; break;
		case   8: init = smc_init; break;
		case   9: init = mapper009_init; break;
		case  10: init = mapper010_init; break;
		case  11: init = mapper011_init; break;
		case  12: init = mapper012_init; break;
		case  13: init = mapper013_init; break;
		case  14: init = multichip_init; break;
		case  15: init = mapper015_init; break;
		case  16: init = bandai_init; break;
		case  17:
		case 561:
		case 562: init = smc_init; break;
		case  18: init = mapper018_init; break;
		case  19: init = mapper019_init; break;
		case  21: init = mapper021_init; break;
		case  22: init = mapper022_init; break;
		case  23: init = mapper023_init; break;
		case  24: init = mapper024_init; break;
		case  25: init = mapper025_init; break;
		case  26: init = mapper026_init; break;
		case  27: init = mapper027_init; break;
		case  28: init = mapper028_init; break;
		case  29: init = mapper029_init; break;
		case  30: init = mapper030_init; break;
		case  31: init = mapper031_init; break;
		case  32: init = mapper032_init; break;
		case  33: init = mapper033_init; break;
		case  34: init = mapper034_init; break;
		case  35: init = jy_init; break;
		case  36: init = txc_init; break;
		case  37: init = mmc3_multicart_init; break;
		case  38: init = mapper038_init; break;
		case  39: init = mapper241_init; break;
		case  40: init = mapper040_init; break;
		case  41: init = mapper041_init; break;
		case  42: init = mapper042_init; break;
		case  43: init = mapper043_init; break;
		case  44: init = mapper044_init; break;
		case  45: init = mmc3_multicart_init; break;
		case  46: init = mapper046_init; break;
		case  47: init = mmc3_multicart_init; break;
		case  48: init = mapper048_init; break;
		case  49: init = mmc3_multicart_init; break;
		case  50: init = mapper050_init; break;
		case  51: init = mapper051_init; break;
		case  52: init = mapper052_init; break;
		case  53: init = mapper053_init; break;
		case  56: init = ks202_init; break;
		case  57: init = mapper057_init; break;
		case  58: init = mapper058_init; break;
		case  59: init = mapper059_init; break;
		case  60: init = mapper060_init; break;
		case  61: init = mapper061_init; break;
		case  62: init = mapper062_init; break;
		case  63: init = mapper063_init; break;
		case  64: init = rambo1_init; break;
		case  65: init = mapper065_init; break;
		case  66: init = mapper066_init; break;
		case  67: init = mapper067_init; break;
		case  68: init = mapper068_init; break;
		case  69: init = mapper069_init; break;
		case  70: init = mapper070_init; break;
		case  71: init = mapper071_init; break;
		case  72: init = jaleco_jf17_init; break;
		case  73: init = mapper073_init; break;
		case  74: init = mmc3_board_init; break;
		case  75: init = mapper075_init; break;
		case  76: init = mapper076_init; break;
		case  77: init = mapper077_init; break;
		case  78: init = mapper078_init; break;
		case  79: init = mapper079_init; break;
		case  80: init = mapper080_init; break;
		case  81: init = mapper081_init; break;
		case  82: init = x1017_init; break;
		case  83: init = mapper083_init; break;
		case  85: init = mapper085_init; break;
		case  86: init = mapper086_init; break;
		case  87: init = mapper087_init; break;
		case  88: init = mapper088_init; break;
		case  89: init = mapper089_init; break;
		case  90: init = jy_init; break;
		case  91: init = mapper091_init; break;
		case  92: init = jaleco_jf17_init; break;
		case  93: init = mapper093_init; break;
		case  94: init = mapper094_init; break;
		case  95: init = mapper095_init; break;
		case  96: init = mapper096_init; break;
		case  97: init = mapper097_init; break;
		case  99: init = mapper099_init; break;
		case 101: init = mapper101_init; break;
		case 103: init = mapper103_init; break;
		case 104: init = mapper104_init; break;
		case 105: init = mapper105_init; break;
		case 106: init = mapper106_init; break;
		case 107: init = register_board_init; break;
		case 108: init = mapper108_init; break;
		case 111: init = mapper111_init; break;
		case 112: init = mapper112_init; break;
		case 113: init = mapper113_init; break;
		case 114: init = mapper114_init; break;
		case 115: init = mmc3_multicart_init; break;
		case 116: init = multichip_init; break;
		case 117: init = mapper117_init; break;
		case 118: init = mapper118_init; break;
		case 119: init = mmc3_board_init; break;
		case 120: init = mapper120_init; break;
		case 121: init = mapper121_init; break;
		case 122: init = mapper122_init; break;
		case 123: init = mapper123_init; break;
		case 125: init = mapper125_init; break;
		case 126: init = mapper126_init; break;
		case 128: init = mapper128_init; break;
		case 132: init = txc_init; break;
		case 133: init = sachen_register_init; break;
		case 134: init = mapper134_init; break;
		case 136: init = txc_init; break;
		case 137: init = sachen_init; break;
		case 138: init = sachen_init; break;
		case 139: init = sachen_init; break;
		case 140: init = mapper140_init; break;
		case 141: init = sachen_init; break;
		case 142: init = ks202_init; break;
		case 143: init = mapper143_init; break;
		case 144: init = register_board_init; break;
		case 145: init = sachen_register_init; break;
		case 146: init = sachen_register_init; break;
		case 147: init = txc_init; break;
		case 148: init = register_board_init; break;
		case 149: init = register_board_init; break;
		case 150: init = sachen_init; break;
		case 151: init = mapper075_init; break;
		case 152: init = mapper070_init; break;
		case 153: init = bandai_init; break;
		case 154: init = mapper154_init; break;
		case 155: init = mapper001_init; break;
		case 156: init = mapper156_init; break;
		case 157: init = datach_init; break;
		case 158: init = rambo1_init; break;
		case 159: init = bandai_init; break;
		case 160: init = sachen_register_init; break;
		case 162: init = nanjing_init; break;
		case 163: init = nanjing_init; break;
		case 164: init = mapper164_init; break;
		case 165: init = mapper165_init; break;
		case 166: init = mapper166_init; break;
		case 167: init = mapper166_init; break;
		case 168: init = mapper168_init; break;
		case 170: init = mapper170_init; break;
		case 172: init = txc_init; break;
		case 173: init = txc_init; break;
		case 174: init = mapper174_init; break;
		case 175: init = mapper175_init; break;
		case 176: init = mapper176_init; break;
		case 177: init = register_board_init; break;
		case 178: init = mapper178_init; break;
		case 180: init = mapper180_init; break;
		case 181: init = mapper185_init; break;
		case 182: init = mapper182_init; break;
		case 183: init = mapper183_init; break;
		case 184: init = mapper184_init; break;
		case 185: init = mapper185_init; break;
		case 186: init = mapper186_init; break;
		case 187: init = mapper187_init; break;
		case 188: init = mapper188_init; break;
		case 189: init = mapper189_init; break;
		case 190: init = mapper190_init; break;
		case 191: init = mapper191_init; break;
		case 192: init = mmc3_board_init; break;
		case 193: init = mapper193_init; break;
		case 194: init = mmc3_board_init; break;
		case 195: init = mapper195_init; break;
		case 196: init = mapper196_init; break;
		case 197: init = mmc3_multicart_init; break;
		case 198: init = mapper198_init; break;
		case 199: init = mapper198_init; break;
		case 200: init = mapper200_init; break;
		case 201: init = mapper201_init; break;
		case 202: init = mapper202_init; break;
		case 203: init = mapper203_init; break;
		case 204: init = mapper204_init; break;
		case 205: init = mmc3_multicart_init; break;
		case 206: init = mapper206_init; break;
		case 207: init = mapper207_init; break;
		case 208: init = mapper208_init; break;
		case 209: init = jy_init; break;
		case 210: init = mapper210_init; break;
		case 211: init = jy_init; break;
		case 212: init = mapper212_init; break;
		case 213: init = mapper058_init; break;
		case 214: init = mapper214_init; break;
		case 215: init = mapper215_init; break;
		case 216: init = mapper216_init; break;
		case 217: init = mapper217_init; break;
		case 218: init = mapper218_init; break;
		case 219: init = mapper219_init; break;
		case 221: init = mapper221_init; break;
		case 222: init = mapper222_init; break;
		case 224: init = mapper224_init; break;
		case 225: init = mapper225_init; break;
		case 226: init = mapper226_init; break;
		case 227: init = mapper227_init; break;
		case 228: init = mapper228_init; break;
		case 229: init = mapper229_init; break;
		case 230: init = reset_boards_init; break;
		case 231: init = mapper231_init; break;
		case 232: init = mapper232_init; break;
		case 233: init = reset_boards_init; break;
		case 234: init = mapper234_init; break;
		case 235: init = reset_boards_init; break;
		case 236: init = mapper236_init; break;
		case 237: init = mapper237_init; break;
		case 238: init = mapper238_init; break;
		case 239: init = mapper239_init; break;
		case 240: init = mapper240_init; break;
		case 241: init = mapper241_init; break;
		case 242: init = mapper242_init; break;
		case 243: init = sachen_init; break;
		case 244: init = mapper244_init; break;
		case 245: init = mmc3_multicart_init; break;
		case 246: init = mapper246_init; break;
		case 249: init = mapper249_init; break;
		case 250: init = mapper250_init; break;
		case 252: init = mapper252_init; break;
		case 253: init = mapper252_init; break;
		case 254: init = mapper254_init; break;
		case 255: init = mapper225_init; break;
		case 261:
		case 265:
		case 271:
		case 277:
		case 285:
		case 288:
		case 290:
		case 299:
		case 300:
		case 301:
		case 336:
		case 338:
		case 340:
		case 341:
		case 343:
		case 349:
		case 363:
		case 378:
		case 379:
		case 381:
		case 385:
		case 400:
		case 402:
		case 409:
		case 415:
		case 429:
		case 435:
		case 438:
		case 439:
		case 449:
		case 453:
		case 454:
		case 459:
		case 462:
		case 464:
		case 477:
		case 481:
		case 482:
		case 485:
		case 488:
		case 489:
		case 491:
		case 492:
		case 494:
		case 500:
		case 501:
		case 502:
		case 541:
		case 549:
		case 564:
		case 573:
		case 574:
		case 575:
		case 576:
		case 577:
		case 579:
		case 580:
		case 581:
		case 583:
		case 585:
		case 586:
		case 589:
		case 590:
		case 591:
		case 592:
		case 599:
		case 603:
		case 606:
		case 607:
		case 608:
		case 610:
		case 611:
		case 612:
		case 619:
		case 622:
		case 623:
		case 624:
		case 625:
		case 626:
		case 627:
		case 628:
		case 632:
		case 633:
		case 634:
		case 636:
		case 639: init = latch_board_init; break;
		case 517: init = mapper002_init; break;
		case 523: init = mapper176_init; break;
		case 495: init = mapper495_init; break;
		case 476: init = reg_board_init; break;
		case 394:
		case 351:
		case 445:
		case 556:
		case 613: init = two_chips_init; break;
		case 369: init = mapper369_init; break;
		case 406:
		case 451: init = flash_mmc3_init; break;
		case 413: init = mapper413_init; break;
		case 452: init = mapper452_init; break;
		case 302:
		case 305:
		case 306:
		case 307:
		case 309:
		case 346:
		case 347:
		case 418:
		case 522:
		case 539:
		case 553:
		case 557: init = disk_init; break;
		case 558: init = mapper558_init; break;
		case 595: init = mapper030_init; break;
		case 552: init = x1017_init; break;
		case 551: init = mapper178_init; break;
		case 264: init = mapper083_init; break;
		case 272:
		case 286:
		case 303:
		case 304:
		case 326:
		case 330:
		case 357:
		case 359:
		case 368:
		case 416:
		case 417:
		case 471:
		case 486:
		case 526:
		case 535:
		case 540:
		case 548: init = timer_board_init; break;
		case 274:
		case 280:
		case 283:
		case 289:
		case 293:
		case 294:
		case 310:
		case 312:
		case 314:
		case 319:
		case 320:
		case 324:
		case 328:
		case 329:
		case 331:
		case 332:
		case 335:
		case 337:
		case 350:
		case 352:
		case 354:
		case 360:
		case 375:
		case 380:
		case 382:
		case 389:
		case 390:
		case 396:
		case 403:
		case 414:
		case 428:
		case 431:
		case 433:
		case 434:
		case 437:
		case 463:
		case 465:
		case 466:
		case 470:
		case 487:
		case 493:
		case 519:
		case 521:
		case 533:
		case 582:
		case 584:
		case 587:
		case 588:
		case 598:
		case 605:
		case 609:
		case 614:
		case 615:
		case 640: init = reg_board_init; break;
		case 281:
		case 282:
		case 295:
		case 358:
		case 386:
		case 387:
		case 388:
		case 397:
		case 421: init = jy_init; break;
		case 297:
		case 323:
		case 374:
		case 404:
		case 461:
		case 483:
		case 498:
		case 499:
		case 546:
		case 550:
		case 621:
		case 637:
		case 638:
		case 543: init = mmc1_board_init; break;
		case 266:
		case 273:
		case 298:
		case 308:
		case 362:
		case 384:
		case 398:
		case 447:
		case 448:
		case 450:
		case 520:
		case 524:
		case 525:
		case 527:
		case 528:
		case 529:
		case 530:
		case 544:
		case 559:
		case 563:
		case 565:
		case 570:
		case 571:
		case 617:
		case 635:
		case 542: init = vrc_board_init; break;
		case 258:
		case 259:
		case 325:
		case 373:
		case 392:
		case 411:
		case 472:
		case 555:
		case 267:
		case 377:
		case 356:
		case 410:
		case 537:
		case 260:
		case 262:
		case 263:
		case 268:
		case 269:
		case 287:
		case 291:
		case 292:
		case 313:
		case 315:
		case 321:
		case 322:
		case 327:
		case 333:
		case 334:
		case 339:
		case 344:
		case 345:
		case 348:
		case 353:
		case 361:
		case 364:
		case 366:
		case 367:
		case 370:
		case 372:
		case 376:
		case 391:
		case 393:
		case 395:
		case 399:
		case 401:
		case 412:
		case 420:
		case 422:
		case 430:
		case 432:
		case 441:
		case 443:
		case 444:
		case 455:
		case 456:
		case 457:
		case 458:
		case 460:
		case 467:
		case 473:
		case 474:
		case 475:
		case 478:
		case 480:
		case 484:
		case 490:
		case 503:
		case 504:
		case 505:
		case 506:
		case 507:
		case 508:
		case 509:
		case 510:
		case 511:
		case 512:
		case 513:
		case 516:
		case 534:
		case 536:
		case 545:
		case 566:
		case 567:
		case 568:
		case 569:
		case 572:
		case 578:
		case 596:
		case 597:
		case 616:
		case 618:
		case 620:
		case 629:
		case 630:
		case 631: init = outer_board_init; break;
		case 514:
		case 518: init = keyboard_init; break;
		case 342: init = cool_init; break;
		case 355: init = mapper355_init; break;
		case 383: init = mapper383_init; break;
		case 554: init = mapper554_init; break;
		case 256:
		case 270:
		case 408:
		case 436: init = vt_init; break;
		case 594: init = mapper594_init; break;
		case 446:
		case 468: init = host_init; break;
		case 538: init = mapper538_init; break;
		default: break;
	}
	
	/* a copier's format, which shares the number and nothing else */
	if ( init == mapper012_init && cart->submapper == 1 )
		return 0;
	
	if ( !init )
		return 0;
	
	memset( m, 0, sizeof *m );
	m->emu = emu;
	m->cart = cart;
	m->state = &no_state;
	init( m );
	return 1;
}

int nes_mapper_create( nes_mapper_t* m, nes_cart_t const* cart, struct nes_core* emu )
{
	if ( !mapper_start( m, cart, emu ) )
		return 0;
	
	emu->disk_sound.present = has_disk_sound( nes_cart_mapper_code( cart ) );
	if ( emu->disk_sound.present )
		disk_sound_add( m );
	
	return 1;
}
