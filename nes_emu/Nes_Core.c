/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Core.h"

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

const char nes_unsupported_mapper [] = "Unsupported mapper";

enum { unmapped_fill = nes_cpu_page_wrap_opcode };

enum { low_ram_size = 0x800 };
enum { sram_end     = 0x8000 };

#define DISABLE_RENDERING( core ) ((void) ((core)->clock_ = 0))

#define CPU_TIME( core ) ((core)->clock_ + 1)

#define CPU_SET_IRQ_TIME( core, t ) \
	nes_cpu_set_irq_time( &(core)->cpu, (t) - 1 - (core)->cpu_time_offset )

#define CPU_SET_END_TIME( core, t ) \
	nes_cpu_set_end_time( &(core)->cpu, (t) - 1 - (core)->cpu_time_offset )

#define CPU_ADJUST_TIME( core, n ) {\
	(core)->ppu_2002_time   -= (n);\
	(core)->cpu_time_offset += (n);\
	nes_cpu_reduce_limit( &(core)->cpu, n ) }

/* I/O and sound */

static int read_dmc( void* data, nes_addr_t addr )
{
	nes_core_t* core = (nes_core_t*) data;
	int result = *nes_cpu_get_code( &core->cpu, addr );
	int const cycles = core->sample_dma [0] ? core->sample_dma [0] : 4;
	core->sample_dma [0] = core->sample_dma [1];
	core->sample_dma [1] = 0;
	/* DMC reads steal CPU time */
	CPU_ADJUST_TIME( core, cycles )
	return result;
}

static void apu_irq_changed( void* core )
{
	nes_core_irq_changed( (nes_core_t*) core );
}

void nes_core_init( nes_core_t* core )
{
	memset( core, 0, sizeof *core );
	core->contest_switches = 4;
	nes_ppu_init( &core->ppu, core );
	nes_apu_init( &core->apu );
	nes_apu_dmc_reader( &core->apu, read_dmc, core );
	nes_apu_set_irq_notifier( &core->apu, apu_irq_changed, core );
}

void nes_core_close( nes_core_t* core )
{
	free( core->vt.late );
	core->vt.late = NULL;
	core->cart = NULL;
	nes_ppu_close_chr( &core->ppu );
	DISABLE_RENDERING( core );
}

nes_err_t nes_core_open( nes_core_t* core, nes_cart_t const* new_cart )
{
	nes_err_t err;
	int page;
	
	nes_core_close( core );
	
	memset( core->data_reader_mapped, 0, sizeof core->data_reader_mapped );
	memset( core->data_writer_mapped, 0, sizeof core->data_writer_mapped );
	
	core->vt.present = 0;
	core->vt.video.mode   = 0;
	core->vt.video.colors = 0;
	core->vt.video.relative = 0;
	core->vt.speed = 1;
	if ( !nes_mapper_create( &core->mapper, new_cart, core ) )
		return nes_unsupported_mapper;
	
	if ( core->vt.video.colors && new_cart->console >= nes_vt_console_vt09 &&
			new_cart->console <= nes_vt_console_vt369 )
	{
		core->vt.late = (nes_vt369_t*) malloc( sizeof *core->vt.late );
		if ( !core->vt.late )
			return "Out of memory";
		nes_vt369_begin_frame( core );
	}
	
	core->ppu.registers_swapped = new_cart->vs.ppu >= nes_vs_2c05_1;
	core->ppu.signature_mask = nes_vs_signature( new_cart->vs.ppu, &core->ppu.signature );
	memset( core->port_lines, 0, sizeof core->port_lines );
	memset( core->tablet, 0, sizeof core->tablet );
	core->gun_port = 0;
	
	if ( (err = nes_ppu_open_chr( &core->ppu, new_cart->chr, new_cart->chr_size, new_cart->chr_ram_size )) != 0 )
		return err;
	
	core->cart = new_cart;
	nes_ppu_set_region( &core->ppu, new_cart->region );
	memset( core->unmapped_page, unmapped_fill, sizeof core->unmapped_page );
	for ( page = 0; page < nes_core_open_bus_size / 0x100; page++ )
		memset( core->open_bus + page * 0x100, 0x40 + page, 0x100 );
	nes_core_reset( core, 1, 1 );
	
	return 0;
}

void nes_core_enable_prg_6000( nes_core_t* core )
{
	core->sram_writable = 0;
	core->sram_readable = 0;
	core->lrom_readable = 0x8000;
}

void nes_core_enable_sram( nes_core_t* core, int b, int read_only )
{
	core->sram_writable = 0;
	if ( b )
	{
		if ( !core->sram_present )
		{
			core->sram_present = 1;
			memset( core->sram, 0xFF, nes_core_sram_size );
		}
		core->sram_readable = sram_end;
		if ( !read_only )
			core->sram_writable = sram_end;
		nes_cpu_map_code( &core->cpu, 0x6000, nes_core_sram_size, core->sram );
	}
	else
	{
		core->sram_readable = 0;
		nes_cpu_map_code( &core->cpu, 0x6000, nes_core_sram_size, core->open_bus + 0x2000 );
	}
}

void nes_core_use_other_cpu( nes_core_t* core, int use )
{
	if ( core->vt.present != use )
	{
		core->vt.present = use;
		CPU_SET_END_TIME( core, CPU_TIME( core ) )
	}
}

void nes_core_set_speed( nes_core_t* core, int speed )
{
	if ( core->vt.speed != speed )
	{
		core->vt.speed = speed;
		CPU_SET_END_TIME( core, CPU_TIME( core ) )
	}
}

void nes_core_take_cycles( nes_core_t* core, int count )
{
	CPU_ADJUST_TIME( core, count )
}

/* Sprites from the registers of the PPU, which have to be read one by one */
static void dma_ppu_registers( nes_core_t* core, nes_addr_t addr )
{
	uint8_t page [0x100];
	int i;
	for ( i = 0; i < (int) sizeof page; i++ )
		page [i] = (uint8_t) nes_ppu_read( &core->ppu, addr + i, core->clock_ );
	nes_ppu_dma_sprites( &core->ppu, core->clock_, page );
}

static void sprite_dma_time( nes_core_t* core )
{
	nes_time_t const present = core->clock_ - core->cpu_time_offset;
	nes_time_t const irq_time = core->cpu.irq_time;
	
	/* The DMC reads as well, up to two bytes. One that was wanted before this
	goes first, and takes a cycle less if that was on the write to 0x4014. The
	rest find the CPU halted already, so they take two, or else one or three
	near the end. */
	nes_dmc_t const* const dmc = &core->apu.dmc;
	nes_time_t wanted = nes_apu_next_dmc_read_time( &core->apu ) - core->clock_ + 1;
	int const before = wanted >= 0 ? 0 : wanted == -1 ? 3 : 4;
	
	/* It starts on an even cycle of the divider that the APU has as well */
	int const wait = ~(core->clock_ ^ core->apu.last_time ^ core->apu.frame_delay ^ before) & 1;
	int const cycles = 513 + wait;
	int end = cycles;
	int i;
	for ( i = 0; i < 2 && wanted < end; i++ )
	{
		int taken = before;
		if ( wanted < 0 )
			wanted -= before;
		else
		{
			taken = wanted == end - 3 ? 1 : wanted == end - 1 ? 3 : 2;
			end += taken;
		}
		core->sample_dma [i] = (uint8_t) taken;
		if ( dmc->osc.length_counter == 1 && !(dmc->osc.regs [0] & 0x40) )
			break;
		wanted += dmc->period * 8;
	}
	
	CPU_ADJUST_TIME( core, cycles )
	
	/* The CPU has already looked for interrupts when it starts, so one that
	comes during it waits for the instruction after it as well */
	if ( irq_time > present && irq_time <= present + cycles )
		nes_cpu_set_irq_time( &core->cpu, present + 1 )
}

#define GUN_TRIGGER( core ) (((core)->joypad.gun_trigger & 0x7F) != 0)
#define GUN_SEES_LIGHT( core ) \
	nes_ppu_light_seen( &(core)->ppu, (core)->clock_, (core)->gun_x, (core)->gun_y, (core)->gun_light )

void nes_core_write_io( nes_core_t* core, nes_addr_t addr, int data )
{
	/* sprite dma */
	if ( addr == 0x4014 )
	{
		if ( data >> 5 == 0x20 >> 5 && !core->vt.present )
			dma_ppu_registers( core, data * 0x100 );
		else
			nes_ppu_dma_sprites( &core->ppu, core->clock_, nes_cpu_get_code( &core->cpu, data * 0x100 ) );
		sprite_dma_time( core );
		return;
	}
	
	/* joypad strobe */
	if ( addr == 0x4016 )
	{
		/* if strobe goes low, latch data */
		if ( core->joypad.w4016 & 1 & ~data )
		{
			core->joypad_read_count++;
			core->joypad.joypad_latches [0] = core->current_joypad [0];
			core->joypad.joypad_latches [1] = core->current_joypad [1];
			if ( core->gun_port && core->cart->vs.ppu )
			{
				/* this one gives its lines like the buttons of a stick; up is always on */
				uint32_t* const latch = &core->joypad.joypad_latches [core->gun_port - 1];
				*latch &= ~(uint32_t) 0xFF | 0x0C;
				*latch |= 0x10 | GUN_SEES_LIGHT( core ) << 6 | GUN_TRIGGER( core ) << 7;
			}
		}
		core->joypad.w4016 = (uint8_t) data;
		return;
	}
	
	/* apu */
	if ( (unsigned) (addr - NES_APU_START_ADDR) <= NES_APU_END_ADDR - NES_APU_START_ADDR )
	{
		if ( addr == 0x4015 && (data & 0x10) )
		{
			/* the first byte of a sample is read at once, in a cycle less */
			nes_apu_run_until_( &core->apu, core->clock_ );
			if ( !core->apu.dmc.osc.length_counter && !core->apu.dmc.buf_full )
				core->sample_dma [0] = 3;
		}
		nes_apu_write_register( &core->apu, core->clock_, addr, data );
		/* a DMC start changes when its next memory read steals CPU time */
		if ( addr == 0x4010 || (addr == 0x4015 && (data & 0x10)) )
		{
			nes_apu_run_until( &core->apu, core->clock_ + 1 );
			nes_core_event_changed( core );
		}
		return;
	}
	
	if ( core->unmapped_write )
		core->unmapped_write( addr, data );
}

int nes_core_read_io( nes_core_t* core, nes_addr_t addr )
{
	if ( (addr & 0xFFFE) == 0x4016 )
	{
		/* to do: to aid with recording, doesn't emulate transparent latch,
		so a game that held strobe at 1 and read $4016 or $4017 would not get
		the current A status as occurs on a NES */
		uint32_t result = core->joypad.joypad_latches [addr & 1];
		if ( core->gun_port == (int) (addr & 1) + 1 && !core->cart->vs.ppu )
			return !GUN_SEES_LIGHT( core ) << 3 | GUN_TRIGGER( core ) << 4;
		if ( !(core->joypad.w4016 & 1) )
			core->joypad.joypad_latches [addr & 1] = (result >> 1) | 0x80000000u;
		return (result & 1) | core->port_lines [addr & 1];
	}
	
	if ( addr == NES_APU_STATUS_ADDR )
		return nes_apu_read_status( &core->apu, core->clock_ );
	
	if ( core->cart->vs.protection )
	{
		int const result = nes_vs_read( core->cart->vs.protection, core->joypad.vs_chip, addr );
		if ( result >= 0 )
			return result;
	}
	
	if ( core->unmapped_read )
	{
		int const result = core->unmapped_read( addr );
		if ( result >= 0 )
			return result;
	}
	
	return addr >> 8; /* simulate open bus */
}

/* CPU */

static nes_addr_t read_vector( nes_core_t* core, nes_addr_t addr )
{
	uint8_t const* p = nes_cpu_get_code( &core->cpu, addr );
	return p [1] * 0x100 + p [0];
}

void nes_core_reset( nes_core_t* core, int full_reset, int erase_battery_ram )
{
	if ( full_reset )
	{
		nes_cpu_reset( &core->cpu, core->unmapped_page );
		nes_cpu_map_code( &core->cpu, 0x4000, nes_core_open_bus_size, core->open_bus );
		core->cpu_time_offset = -1;
		core->clock_ = 0;
		
		/* Low RAM */
		memset( core->cpu.low_mem, 0xFF, low_ram_size );
		core->cpu.low_mem [8] = 0xf7;
		core->cpu.low_mem [9] = 0xef;
		core->cpu.low_mem [10] = 0xdf;
		core->cpu.low_mem [15] = 0xbf;
		
		/* SRAM */
		core->lrom_readable = 0;
		core->sram_present = 1;
		nes_core_enable_sram( core, nes_cart_has_battery_ram( core->cart ), 0 ); /* the mapper can change it */
		if ( !nes_cart_has_battery_ram( core->cart ) || erase_battery_ram )
			memset( core->sram, 0xFF, nes_core_sram_size );
		if ( !nes_core_saves_extra_ram( core ) || !nes_cart_has_battery_ram( core->cart ) || erase_battery_ram )
			memset( core->extra_ram, 0xFF, sizeof core->extra_ram );
		
		core->joypad.joypad_latches [0] = 0;
		core->joypad.joypad_latches [1] = 0;
		
		core->nes.frame_count = 0;
	}
	
	nes_ppu_reset( &core->ppu, full_reset );
	if ( full_reset )
		nes_apu_reset( &core->apu, core->ppu.is_pal, 0 );
	else
		nes_apu_soft_reset( &core->apu );
	
	if ( core->vt.late )
		nes_vt369_reset( core, full_reset );
	nes_mapper_reset( &core->mapper, full_reset );
	
	core->cpu.r.pc = core->mapper.start ? core->mapper.start : read_vector( core, 0xFFFC );
	if ( full_reset )
	{
		core->cpu.r.sp = 0xfd;
		core->cpu.r.a = 0;
		core->cpu.r.x = 0;
		core->cpu.r.y = 0;
		core->cpu.r.status = nes_cpu_irq_inhibit;
	}
	else
	{
		/* the reset sequence goes through the motions of an interrupt
		without writing to the stack, and changes nothing else */
		core->cpu.r.sp = (uint8_t) (core->cpu.r.sp - 3);
		core->cpu.r.status |= nes_cpu_irq_inhibit;
	}
	core->nes.timestamp = 0;
	core->error_count = 0;
}

static void vector_interrupt( nes_core_t* core, nes_addr_t vector )
{
	nes_cpu_push_byte( &core->cpu, core->cpu.r.pc >> 8 )
	nes_cpu_push_byte( &core->cpu, core->cpu.r.pc & 0xFF )
	nes_cpu_push_byte( &core->cpu, core->cpu.r.status | 0x20 ) /* reserved bit is set */
	
	CPU_ADJUST_TIME( core, 7 )
	core->cpu.r.status |= nes_cpu_irq_inhibit;
	core->cpu.r.pc = read_vector( core, vector );
	core->vt.bus     = vector + 1;
	core->vt.writes += 3;
}

static nes_time_t earliest_irq( nes_core_t* core, nes_time_t present )
{
	nes_time_t t = nes_apu_earliest_irq( &core->apu );
	if ( core->mapper.next_irq )
	{
		nes_time_t m = core->mapper.next_irq( &core->mapper, present );
		if ( m < t )
			t = m;
	}
	return t;
}

void nes_core_irq_changed( nes_core_t* core )
{
	nes_time_t t = earliest_irq( core, CPU_TIME( core ) );
	CPU_SET_IRQ_TIME( core, t )
}

static nes_time_t ppu_frame_length( nes_core_t* core, nes_time_t present )
{
	nes_time_t t = core->ppu.frame_length;
	if ( t > present )
		return t;
	
	nes_ppu_render_bg_until( &core->ppu, core->clock_ ) /* to do: why this call to clock() rather than using present? */
	return core->ppu.frame_length;
}

static nes_time_t earliest_event( nes_core_t* core, nes_time_t present )
{
	/* PPU frame */
	nes_time_t t = ppu_frame_length( core, present );
	nes_time_t n;
	
	/* DMC */
	n = nes_apu_next_dmc_read_time( &core->apu ) + 1;
	if ( n < t )
		t = n;
	
	/* NMI */
	n = core->ppu.nmi_time;
	if ( n < t )
		t = n;
	
	return t;
}

void nes_core_event_changed( nes_core_t* core )
{
	nes_time_t t = earliest_event( core, CPU_TIME( core ) );
	CPU_SET_END_TIME( core, t )
}

/* After BRK or an IRQ has taken the CPU seven cycles up to now. An NMI that came in
the first five has its vector read in place of the other. Returns 1 if one came later:
it waits for an instruction, as these cycles don't end with a look for interrupts. */
static int nmi_during_interrupt( nes_core_t* core )
{
	nes_ppu_t* const ppu = &core->ppu;
	nes_time_t const present = CPU_TIME( core );
	nes_time_t nmi_time = ppu->nmi_time;
	int const blanking = present >= ppu_frame_length( core, present );
	if ( blanking )
	{
		/* the PPU has yet to say so, unless it was asked */
		if ( !(ppu->st.w2000 & 0x80) || (ppu->frame_ended && !(ppu->st.r2002 & 0x80)) )
			return 0;
		nmi_time = ppu->frame_length + 2 - (ppu->frame_length_extra >> 1);
	}
	
	if ( nmi_time > present || nmi_time <= present - 7 )
		return 0;
	if ( nmi_time > present - 2 )
		return 1;
	
	core->cpu.r.pc = read_vector( core, 0xFFFA );
	nes_ppu_acknowledge_nmi( ppu );
	if ( blanking )
		ppu->st.r2002 |= nes_ppu_nmi_done;
	return 0;
}

/* Runs until the end of the frame, or until 'pause' if that is given. 'run' keeps
where it was, and says whether the frame is done. */
static INLINE void emulate_until( nes_core_t* core, nes_frame_run_t* run, nes_time_t pause )
{
	int last_result = run->last_result;
	int extra_instructions = run->extra_instructions;
	run->done = 1;
	for ( ;; )
	{
		nes_time_t present, irq_time, end_time;
		uint32_t cpu_error_count;
		int nmi_waits = 0;
		
		if ( last_result == nes_cpu_result_brk )
		{
			last_result = nes_cpu_result_cycles;
			nmi_waits = nmi_during_interrupt( core );
		}
		
		/* Add DMC wait-states to CPU time */
		nes_apu_run_until( &core->apu, CPU_TIME( core ) );
		core->clock_ = core->cpu_time_offset;
		
		present = CPU_TIME( core );
		if ( pause && present >= pause && !nmi_waits )
		{
			run->last_result        = last_result;
			run->extra_instructions = extra_instructions;
			run->done               = 0;
			return;
		}
		if ( present >= ppu_frame_length( core, present ) && !nmi_waits )
		{
			if ( core->ppu.nmi_time <= present )
			{
				/* NMI will occur next, so delayed CLI and SEI don't need to be handled.
				If NMI will occur normally ($2000.7 and $2002.7 set), let it occur
				next frame, otherwise vector it now. */
				
				if ( !(core->ppu.st.w2000 & 0x80 & core->ppu.st.r2002) )
				{
					/* vectored NMI at end of frame */
					vector_interrupt( core, 0xFFFA );
					present += 7;
				}
				run->end = present;
				return;
			}
			
			if ( extra_instructions > 2 )
			{
				run->end = present;
				return;
			}
			
			if ( last_result != nes_cpu_result_cli && last_result != nes_cpu_result_sei &&
					(core->ppu.nmi_time >= 0x10000 || (core->ppu.st.w2000 & 0x80 & core->ppu.st.r2002)) )
			{
				run->end = present;
				return;
			}
			
			/* Executing extra instructions for frame */
			extra_instructions++; /* execute one more instruction */
		}
		
		/* NMI */
		if ( present >= core->ppu.nmi_time && !nmi_waits )
		{
			nes_ppu_acknowledge_nmi( &core->ppu );
			vector_interrupt( core, 0xFFFA );
			last_result = nes_cpu_result_cycles; /* most recent sei/cli won't be delayed now */
		}
		
		/* IRQ */
		irq_time = earliest_irq( core, present );
		CPU_SET_IRQ_TIME( core, irq_time )
		if ( present >= irq_time && (!(core->cpu.r.status & nes_cpu_irq_inhibit) ||
				last_result == nes_cpu_result_sei) )
		{
			if ( last_result != nes_cpu_result_cli )
			{
				/* IRQ vectored */
				if ( core->mapper.run_until )
					core->mapper.run_until( &core->mapper, present );
				vector_interrupt( core, 0xFFFE );
				core->clock_ = core->cpu_time_offset;
				last_result = nes_cpu_result_brk;
				continue;
			}
			else
			{
				/* CLI delays IRQ */
				CPU_SET_IRQ_TIME( core, present + 1 )
			}
		}
		
		/* CPU */
		end_time = earliest_event( core, present );
		if ( pause )
			end_time = NES_MIN( end_time, pause );
		if ( extra_instructions || nmi_waits )
			end_time = present + 1;
		cpu_error_count = core->cpu.error_count;
		last_result = (core->vt.present ? nes_cpu_run_vt : nes_cpu_run)(
				&core->cpu, end_time - core->cpu_time_offset - 1 );
		CPU_ADJUST_TIME( core, core->cpu.clock_count )
		core->clock_ = core->cpu_time_offset;
		core->error_count += core->cpu.error_count - cpu_error_count;
	}
}

static nes_time_t emulate_frame_( nes_core_t* core )
{
	nes_frame_run_t run;
	run.last_result        = nes_cpu_result_cycles;
	run.extra_instructions = 0;
	emulate_until( core, &run, 0 );
	return run.end;
}

/* Cheats */

enum { first_patchable_page = 0x8000 / nes_cpu_page_size };

/* The byte before each page's data that code_map points at, so that adding
an address gives the byte mapped there */
#define PAGE_BASE( page ) ((page) * nes_cpu_page_size)

void nes_core_patch_pages( nes_core_t* core, unsigned first, unsigned count )
{
	unsigned page;
	for ( page = first; page < first + count; page++ )
	{
		unsigned const n = page - first_patchable_page;
		uint8_t* copy;
		int i;
		
		if ( n >= nes_core_patchable_pages || !(core->cheat_pages >> n & 1) )
			continue;
		
		/* the copy has the two bytes after the page as well, since the
		operand of an instruction at its end is read through the same page */
		copy = core->cheat_page [n];
		core->cheat_source [n] = core->cpu.code_map [page] + PAGE_BASE( page );
		memcpy( copy, core->cheat_source [n], nes_cpu_page_size + 2 );
		
		for ( i = 0; i < core->cheat_count; i++ )
		{
			nes_cheat_t const* const c = &core->cheats [i];
			unsigned const offset = c->addr - PAGE_BASE( page );
			if ( offset < nes_cpu_page_size + 2 &&
					(c->compare < 0 || core->cheat_source [n] [offset] == c->compare) )
				copy [offset] = c->value;
		}
		core->cpu.code_map [page] = copy - PAGE_BASE( page );
	}
}

/* Map the unchanged pages again */
static void unpatch_pages( nes_core_t* core )
{
	unsigned n;
	for ( n = 0; n < nes_core_patchable_pages; n++ )
	{
		unsigned const page = n + first_patchable_page;
		if ( core->cheat_pages >> n & 1 )
			core->cpu.code_map [page] = core->cheat_source [n] - PAGE_BASE( page );
	}
	core->cheat_pages = 0;
}

static void repatch_pages( nes_core_t* core )
{
	int i;
	if ( !core->cart )
		return;
	
	for ( i = 0; i < core->cheat_count; i++ )
	{
		unsigned const addr = core->cheats [i].addr;
		if ( addr >= 0x8000 )
		{
			unsigned const n = (addr - 0x8000) / nes_cpu_page_size;
			core->cheat_pages |= (uint32_t) 1 << n;
			if ( n && addr % nes_cpu_page_size < 2 )
				core->cheat_pages |= (uint32_t) 1 << (n - 1);
		}
	}
	nes_core_patch_pages( core, first_patchable_page, nes_core_patchable_pages );
}

void nes_core_add_cheat( nes_core_t* core, nes_cheat_t const* cheat )
{
	if ( core->cheat_count >= nes_core_max_cheats )
		return;
	unpatch_pages( core );
	core->cheats [core->cheat_count++] = *cheat;
	repatch_pages( core );
}

void nes_core_remove_cheats( nes_core_t* core, unsigned id )
{
	int i, kept = 0;
	unpatch_pages( core );
	for ( i = 0; i < core->cheat_count; i++ )
		if ( core->cheats [i].id != id )
			core->cheats [kept++] = core->cheats [i];
	core->cheat_count = kept;
	repatch_pages( core );
}

void nes_core_clear_cheats( nes_core_t* core )
{
	unpatch_pages( core );
	core->cheat_count = 0;
}

static void write_ram_cheats( nes_core_t* core )
{
	int i;
	for ( i = 0; i < core->cheat_count; i++ )
	{
		nes_cheat_t const* const c = &core->cheats [i];
		uint8_t* p;
		if ( c->addr < 0x2000 )
			p = &core->cpu.low_mem [c->addr & 0x7FF];
		else if ( c->addr >= 0x6000 && c->addr < 0x8000 )
			p = &core->sram [c->addr & (nes_core_sram_size - 1)];
		else
			continue;
		if ( c->compare < 0 || *p == c->compare )
			*p = c->value;
	}
}

static void begin_frame( nes_core_t* core )
{
	core->joypad_read_count = 0;
	if ( core->vt.late )
		nes_vt369_begin_frame( core );
	if ( core->cheat_count )
		write_ram_cheats( core );
	
	core->cpu_time_offset = nes_ppu_begin_frame( &core->ppu, core->nes.timestamp ) - 1;
	core->ppu_2002_time = 0;
	core->clock_ = core->cpu_time_offset;
	core->sample_dma [0] = 0;
	core->sample_dma [1] = 0;
}

static nes_time_t end_frame( nes_core_t* core, nes_time_t present )
{
	nes_time_t frame_len, length;
	
	nes_apu_run_until_( &core->apu, present );
	core->clock_ = core->cpu_time_offset;
	nes_apu_run_until_( &core->apu, CPU_TIME( core ) );
	
	frame_len = core->ppu.frame_length;
	length = CPU_TIME( core );
	core->nes.timestamp = (uint16_t) nes_ppu_end_frame( &core->ppu, length );
	if ( core->mapper.end_frame )
		core->mapper.end_frame( &core->mapper, length );
	nes_apu_end_frame( &core->apu, frame_len );
	
	DISABLE_RENDERING( core );
	core->nes.frame_count++;
	
	return frame_len;
}

nes_time_t nes_core_emulate_frame( nes_core_t* core )
{
	begin_frame( core );
	return end_frame( core, emulate_frame_( core ) );
}

/* DualSystem. The halves take turns. What the first writes for the second to see
happens at its time, as the second comes that far before; what the second writes
is seen by the first up to one turn late. */

enum { dual_turn = 100 };

void nes_core_join( nes_core_t* first, nes_core_t* second )
{
	first->dual.other      = second;
	first->dual.is_second  = 0;
	second->dual.other     = first;
	second->dual.is_second = 1;
}

static void dual_run( nes_core_t* core, nes_time_t time )
{
	if ( !core->dual.run.done )
		emulate_until( core, &core->dual.run, time );
}

void nes_core_catch_up( nes_core_t* core )
{
	if ( !core->dual.is_second )
		dual_run( core->dual.other, CPU_TIME( core ) );
}

nes_time_t nes_core_emulate_two( nes_core_t* first )
{
	nes_core_t* const second = first->dual.other;
	nes_time_t frame_len;
	nes_time_t time = 0;
	int i;
	for ( i = 0; i < 2; i++ )
	{
		nes_core_t* const core = i ? second : first;
		core->dual.run.last_result        = nes_cpu_result_cycles;
		core->dual.run.extra_instructions = 0;
		core->dual.run.done               = 0;
		begin_frame( core );
	}
	do
	{
		time += dual_turn;
		dual_run( first, time );
		dual_run( second, time );
	}
	while ( !(first->dual.run.done && second->dual.run.done) );
	frame_len = end_frame( first, first->dual.run.end );
	end_frame( second, second->dual.run.end );
	return frame_len;
}

void nes_core_add_mapper_intercept( nes_core_t* core, nes_addr_t addr, unsigned size, int read, int write )
{
	int end = (addr + size + (nes_cpu_page_size - 1)) >> nes_cpu_page_bits;
	int page;
	for ( page = addr >> nes_cpu_page_bits; page < end; page++ )
	{
		core->data_reader_mapped [page] |= read;
		core->data_writer_mapped [page] |= write;
	}
}
