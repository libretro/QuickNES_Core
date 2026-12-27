/* Nes_Emu 0.7.0. http://www.slack.net/~ant/nes-emu/ */

#include "Nes_Core.h"

#include <retro_endianness.h>

/* Copyright (C) 2003-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

#define SET_CODE_PAGE( cpu, i, p ) \
	((void) ((cpu)->code_map [i] = (uint8_t const*) (p) - (unsigned) (i) * nes_cpu_page_size))

static const unsigned char clock_table [256] = {
/*  0 1 2 3 4 5 6 7 8 9 A B C D E F */
	7,6,2,8,3,3,5,5,3,2,2,2,4,4,6,6,/* 0 */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,/* 1 */
	6,6,2,8,3,3,5,5,4,2,2,2,4,4,6,6,/* 2 */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,/* 3 */
	6,6,2,8,3,3,5,5,3,2,2,2,3,4,6,6,/* 4 */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,/* 5 */
	6,6,2,8,3,3,5,5,4,2,2,2,5,4,6,6,/* 6 */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,/* 7 */
	2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4,/* 8 */
	3,6,2,6,4,4,4,4,2,5,2,5,5,5,5,5,/* 9 */
	2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4,/* A */
	3,5,2,5,4,4,4,4,2,4,2,4,4,4,4,4,/* B */
	2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6,/* C */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,/* D */
	2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6,/* E */
	3,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7 /* F */
};

#ifndef NES_CPU_VT

void nes_cpu_reset( nes_cpu_t* cpu, void const* unmapped_page )
{
	int i;
	
	cpu->r.status = 0;
	cpu->r.sp = 0;
	cpu->r.pc = 0;
	cpu->r.a = 0;
	cpu->r.x = 0;
	cpu->r.y = 0;
	
	memset( cpu->low_mem_end, 0xFF, sizeof cpu->low_mem_end );
	
	cpu->error_count = 0;
	cpu->clock_count = 0;
	cpu->clock_limit = 0;
	cpu->irq_time = NES_TIME_NEVER;
	cpu->end_time = NES_TIME_NEVER;
	
	SET_CODE_PAGE( cpu, 0, cpu->low_mem );
	SET_CODE_PAGE( cpu, 1, cpu->low_mem );
	SET_CODE_PAGE( cpu, 2, cpu->low_mem );
	SET_CODE_PAGE( cpu, 3, cpu->low_mem );
	for ( i = 4; i < nes_cpu_page_count + 1; i++ )
		SET_CODE_PAGE( cpu, i, unmapped_page );
}

void nes_cpu_map_code( nes_cpu_t* cpu, nes_addr_t start, unsigned size, const void* data )
{
	unsigned first_page = start / nes_cpu_page_size;
	unsigned i;
	for ( i = size / nes_cpu_page_size; i--; )
		SET_CODE_PAGE( cpu, first_page + i, (uint8_t const*) data + i * nes_cpu_page_size );
	
	if ( ((nes_core_t*) cpu)->cheat_pages )
		nes_core_patch_pages( (nes_core_t*) cpu, first_page, size / nes_cpu_page_size );
}

int nes_cpu_opcode_cycles( int opcode )
{
	return clock_table [opcode];
}

int nes_cpu_opcode_length( int opcode )
{
	uint32_t const bit = (uint32_t) 1 << (opcode & 0x1F);
	if ( opcode == 0x20 || (bit & 0xFA00F000) )
		return 3;
	if ( opcode == 0x40 || opcode == 0x60 || (bit & 0x05040500) || (opcode & 0x9F) == 0x02 )
		return 1;
	return 2;
}

#endif

/* Memory access. The CPU is the first member of the emulator core, which
routes everything outside low memory. */

static int cpu_read( nes_core_t* core, nes_addr_t addr, nes_time_t time )
{
	int result = core->cpu.low_mem [addr & 0x7FF];
#ifdef NES_CPU_VT
	if ( !(addr & 0xE000) )
		return *nes_cpu_get_code( &core->cpu, addr & 0x1FFF ); /* some have more of it */
#endif
	if ( !(addr & 0xE000) )
		return result;
	
	result = *nes_cpu_get_code( &core->cpu, addr );
	if ( addr - 0x2000 >= core->cpu.io_size )
		return result;
	
	core->cpu.loop_pc = nes_cpu_no_loop;
	time += core->cpu_time_offset;
#ifdef NES_CPU_VT
	if ( addr < 0x4000 && core->vt.late )
	{
		result = nes_vt369_read_ppu( core, time, addr );
		if ( result >= 0 )
			return result;
	}
#endif
	if ( addr < 0x4000 )
		return nes_ppu_read( &core->ppu, addr, time );
	
	core->clock_ = time;
	if ( core->data_reader_mapped [addr >> nes_cpu_page_bits] && core->mapper.read )
	{
		result = core->mapper.read( &core->mapper, time, addr );
		if ( result >= 0 )
			return result;
	}
	
	if ( addr < 0x6000 )
		return nes_core_read_io( core, addr );
	
	if ( addr < core->sram_readable )
		return core->sram [addr & (nes_core_sram_size - 1)];
	
	if ( addr < core->lrom_readable )
		return *nes_cpu_get_code( &core->cpu, addr );
	
	return addr >> 8; /* simulate open bus */
}

/* Up to where memory is just low_mem */
#ifdef NES_CPU_VT
#define LOW_END 0x800
#else
#define LOW_END 0x2000
#endif

static INLINE int cpu_read_ppu( nes_core_t* core, nes_addr_t addr, nes_time_t time )
{
	/* Read of status register (0x2002) is heavily optimized since many games
	poll it hundreds of times per frame. */
	int result;
	if ( addr == 0x2002 )
	{
		result = core->ppu.st.r2002;
		core->ppu.st.second_write = 0;
		core->cpu.loop_polls = 1;
		if ( time >= core->ppu_2002_time )
		{
			core->cpu.loop_pc = nes_cpu_no_loop;
			result = nes_ppu_read_2002( &core->ppu, time + core->cpu_time_offset );
		}
	}
	else
	{
		result = core->cpu.low_mem [addr & 0x7FF];
		if ( addr >= LOW_END )
			result = cpu_read( core, addr, time );
	}
	
	return result;
}

static void cpu_write_2007( nes_core_t* core, nes_time_t time, int data )
{
	/* fades with the write to $2006 before it */
	core->ppu.st.open_bus = (uint8_t) data;
	if ( (nes_ppu_write_2007( &core->ppu, time + core->cpu_time_offset, data ) & nes_ppu_vaddr_clock_mask) &&
			core->mapper.a12_clocked )
		core->mapper.a12_clocked( &core->mapper );
}

static void cpu_write( nes_core_t* core, nes_addr_t addr, int data, nes_time_t time )
{
	if ( !(addr & 0xE000) )
	{
#ifdef NES_CPU_VT
		if ( core->vt.late )
		{
			nes_vt369_write_low( core, addr & 0x1FFF, data ); /* after $FFFF comes 0 */
			return;
		}
#endif
		core->cpu.low_mem [addr & 0x7FF] = (uint8_t) data;
		return;
	}
	
	time += core->cpu_time_offset;
	if ( addr < 0x4000 )
	{
#ifdef NES_CPU_VT
		if ( core->vt.late && nes_vt369_write_ppu( core, time, addr, data ) )
			return;
		if ( (addr & 0xFFF0) == 0x2010 && core->vt.write_ppu )
		{
			core->clock_ = time;
			core->vt.write_ppu( &core->mapper, addr, data );
			return;
		}
		/* bit 14 of an address, which the NES doesn't have */
		if ( (addr & 7) == 6 && core->vt.write_ppu && !core->ppu.st.second_write )
			core->mapper.u.vt.s.vram_planes = data >> 6 & 1;
		if ( (addr & 7) == 7 && core->vt.late && nes_vt369_write_2007( core, time, data ) )
			return;
#endif
		if ( (addr & 7) == 7 )
			cpu_write_2007( core, time - core->cpu_time_offset, data );
		else
			nes_ppu_write( &core->ppu, time, addr, data );
		return;
	}
	
	core->clock_ = time;
	if ( addr > 0x7FFF )
	{
		/* the mapper sees every write to this range */
		if ( core->mapper.write_intercepted &&
				core->mapper.write_intercepted( &core->mapper, time, addr, data ) )
			return;
		if ( core->mapper.write )
			core->mapper.write( &core->mapper, time, addr, data );
		return;
	}
	
	if ( core->data_writer_mapped [addr >> nes_cpu_page_bits] &&
			core->mapper.write_intercepted &&
			core->mapper.write_intercepted( &core->mapper, time, addr, data ) )
		return;
	
	if ( addr < 0x6000 )
	{
		nes_core_write_io( core, addr, data );
		return;
	}
	
	if ( addr < core->sram_writable )
		core->sram [addr & (nes_core_sram_size - 1)] = (uint8_t) data;
}

/* Note: 'addr' is evaulated more than once in the following macros, so it
must not contain side-effects. */

#ifdef NES_CPU_VT
#define ON_BUS( addr )          ((void) (core->vt.bus = (nes_addr_t) (addr)))
/* sprite DMA is 256 writes to the PPU after its own */
#define ON_WRITE( addr )        ((addr) == 0x4014 ?\
		(ON_BUS( 0x2004 ), (void) (core->vt.writes += 0x101)) :\
		(ON_BUS( addr ), (void) core->vt.writes++))
#else
#define ON_BUS( addr )          ((void) 0)
#define ON_WRITE( addr )        ((void) 0)
#endif

/* Its clock counts more cycles than others see if this CPU is faster */
#ifdef NES_CPU_VT
#define TO_TIME( clock )  ((speed == 1) ? (clock) : (clock) / speed)
#define TO_CLOCK( time )  ((time) * speed)
#define HAS_LATE          core->vt.late
#else
#define TO_TIME( clock )  (clock)
#define TO_CLOCK( time )  (time)
#define HAS_LATE          0
#endif

#define READ_LIKELY_PPU( addr ) (ON_BUS( addr ), cpu_read_ppu( core, (addr), TO_TIME( clock_count ) ))
#define READ( addr )            (ON_BUS( addr ), cpu_read( core, (addr), TO_TIME( clock_count ) ))
#define WRITE( addr, data ) {\
	ON_WRITE( addr );\
	cpu->loop_pc = nes_cpu_no_loop;\
	if ( (addr) < 0x800 ) cpu->low_mem [addr] = (uint8_t) (data);\
	else if ( (addr) == 0x2007 && !HAS_LATE ) cpu_write_2007( core, TO_TIME( clock_count ), (data) );\
	else cpu_write( core, (addr), (data), TO_TIME( clock_count ) );\
}

#define READ_LOW( addr )        (ON_BUS( addr ), cpu->low_mem [(int) (addr)])
#define WRITE_LOW( addr, data ) \
	((void) (cpu->loop_pc = nes_cpu_no_loop), ON_WRITE( addr ),\
			(void) (cpu->low_mem [(int) (addr)] = (uint8_t) (data)))

#define READ_PROG( addr )   (ON_BUS( addr ), cpu->code_map [(addr) >> nes_cpu_page_bits] [addr])
#define GET_LE16( p )       retro_get_unaligned_16le( p )

#define SET_SP( v )     (sp = ((v) + 1) | 0x100)
#define GET_SP()        ((sp - 1) & 0xFF)
#define PUSH( v )       ((sp = (sp - 1) | 0x100), WRITE_LOW( sp, v ))

/* skip lengths of the opcodes without an implementation, two bits each */
static unsigned char const illegal_len_row [8] = { 0x95, 0x95, 0x95, 0xd5, 0x95, 0x95, 0xd5, 0xf5 };

/* status flags */
enum
{
	st_n = 0x80,
	st_v = 0x40,
	st_r = 0x20,
	st_b = 0x10,
	st_d = 0x08,
	st_i = 0x04,
	st_z = 0x02,
	st_c = 0x01
};

#define IS_NEG (nz & 0x880)

#define CALC_STATUS( out ) do {             \
	out = status & (st_v | st_d | st_i);    \
	out |= (c >> 8) & st_c;                 \
	if ( IS_NEG ) out |= st_n;              \
	if ( !(nz & 0xFF) ) out |= st_z;        \
} while ( 0 )

#define SET_STATUS( in ) do {               \
	status = in & (st_v | st_d | st_i);     \
	c = in << 8;                            \
	nz = (in << 4) & 0x800;                 \
	nz |= ~in & st_z;                       \
} while ( 0 )

#ifdef NES_CPU_VT
int nes_cpu_run_vt( nes_cpu_t* cpu, nes_time_t end )
#else
int nes_cpu_run( nes_cpu_t* cpu, nes_time_t end )
#endif
{
	nes_core_t* const core = (nes_core_t*) cpu;
	
	/* The clock and the registers live in locals for the whole run; nothing
	called from here reads the CPU's own copies. */
	nes_time_t clock_count = 0;
#ifdef NES_CPU_VT
	int const speed = core->vt.speed;
#endif
	int result = nes_cpu_result_cycles;
	
	/* registers */
	size_t pc = cpu->r.pc; /* as wide as an index, so it needs no extending */
	int sp;
	int a = cpu->r.a;
	int x = cpu->r.x;
	int y = cpu->r.y;
	
	int status;
	int c;  /* carry set if (c & 0x100) != 0 */
	int nz; /* Z set if (nz & 0xFF) == 0, N set if (nz & 0x880) != 0 */
	
	uint8_t const* page;
	unsigned opcode;
	size_t data;
	
	nes_cpu_set_end_time( cpu, end )
	cpu->clock_count = 0;
	cpu->loop_pc     = nes_cpu_no_loop;
	
	SET_SP( cpu->r.sp );
	
	{
		int temp = cpu->r.status;
		SET_STATUS( temp );
	}

	goto loop;

/* After every jump backwards. If the last one went to the same place with
the same registers, and nothing was written or read from other than memory
since, then the CPU waits for an interrupt or a change of $2002, and each lap
is like the last until there is one: all that end before are taken at once. */
looped:
#ifdef NES_CPU_VT
	if ( !core->vt.fetch )
#endif
	{
		uint32_t const regs  = (uint32_t) a | (uint32_t) x << 8 | (uint32_t) y << 16 | (uint32_t) sp << 24;
		int32_t const  flags = status | (c & 0x100);
		if ( pc == cpu->loop_pc && regs == cpu->loop_regs && nz == cpu->loop_nz && flags == cpu->loop_flags )
		{
			nes_time_t const lap = clock_count - cpu->loop_time;
			nes_time_t end = cpu->clock_limit;
			if ( cpu->loop_polls && end > core->ppu_2002_time )
				end = core->ppu_2002_time;
			end = TO_CLOCK( end );
			if ( clock_count + lap < end )
				clock_count += (end - 1 - clock_count) / lap * lap;
		}
		else
		{
			cpu->loop_pc    = (uint32_t) pc;
			cpu->loop_regs  = regs;
			cpu->loop_nz    = nz;
			cpu->loop_flags = flags;
			cpu->loop_polls = 0;
		}
		cpu->loop_time = clock_count;
	}
	goto loop;
dec_clock_loop:
	clock_count--;
loop:
	
#ifdef NES_CPU_VT
	if ( core->vt.fetch && clock_count < TO_CLOCK( cpu->clock_limit ) && pc < 0x10000 )
	{
		core->clock_ = TO_TIME( clock_count ) + core->cpu_time_offset;
		core->vt.fetch( &core->mapper, (nes_addr_t) pc );
	}
#endif
	page = cpu->code_map [pc >> nes_cpu_page_bits];
	opcode = page [pc];
#ifdef NES_CPU_VT
	if ( pc < 0x10000 )
		opcode = core->vt.opcodes [opcode];
#endif
	pc++;
	
	if ( clock_count >= TO_CLOCK( cpu->clock_limit ) )
		goto stop;
	
	data = page [pc];
	
execute:
	switch ( opcode )
	{

/* Macros */

/* Each opcode charges its own cycles as it starts, which the compiler folds
to a constant; a jump into the body of another opcode's case goes past that
case's charge. */
#define CLK( op ) clock_count += clock_table [op];

#define GET_OPERAND( addr )   page [addr]
#define GET_OPERAND16( addr ) GET_LE16( &page [addr] )

#define ADD_PAGE        (pc++, data += 0x100 * GET_OPERAND( pc ));
#define GET_ADDR()      GET_OPERAND16( pc )

#define HANDLE_PAGE_CROSSING( lsb ) clock_count += (lsb) >> 8;

#define INC_DEC_XY( reg, n ) reg = (uint8_t) (nz = reg + n); goto loop;

#define IND_Y(r,c) {                                            \
		int temp = READ_LOW( data ) + y;                        \
		data = temp + 0x100 * READ_LOW( (uint8_t) (data + 1) );   \
		if (c) HANDLE_PAGE_CROSSING( temp );                    \
		if (!(r) || (temp & 0x100))                             \
			READ( data - ( temp & 0x100 ) );                    \
	}
	
#define IND_X {                                                 \
		int temp = data + x;                                    \
		data = 0x100 * READ_LOW( (uint8_t) (temp + 1) ) + READ_LOW( (uint8_t) (temp) ); \
	}
	
#define ARITH_ADDR_MODES( op )          \
case op - 0x04: CLK( op - 0x04 ) /* (ind,x) */           \
	IND_X                               \
	goto ptr##op;                       \
case op + 0x0C: CLK( op + 0x0C ) /* (ind),y */           \
	IND_Y(1,1)                    \
	goto ptr##op;                       \
case op + 0x10: CLK( op + 0x10 ) /* zp,X */              \
	data = (uint8_t) (data + x);          \
	goto zp##op;                        \
case op + 0x00: CLK( op + 0x00 ) /* zp */                \
zp##op:                                 \
	data = READ_LOW( data );            \
	goto imm##op;                       \
case op + 0x14: CLK( op + 0x14 ) /* abs,Y */             \
	data += y;                          \
	goto ind##op;                       \
case op + 0x18: CLK( op + 0x18 ) /* abs,X */             \
	data += x;                          \
ind##op: {                              \
	int temp = data;                    \
	HANDLE_PAGE_CROSSING( data );       \
	ADD_PAGE                            \
	if ( temp & 0x100 )                 \
		 READ( data - 0x100 );          \
	goto ptr##op;                       \
}                                       \
case op + 0x08: CLK( op + 0x08 ) /* abs */               \
	ADD_PAGE                            \
ptr##op:                                \
	data = READ( data );                \
	goto imm##op;                       \
case op + 0x04: CLK( op + 0x04 ) /* imm */               \
imm##op:                                \

#define ARITH_ADDR_MODES_PTR( op )      \
case op - 0x04: CLK( op - 0x04 ) /* (ind,x) */           \
	IND_X                               \
	goto imm##op;                       \
case op + 0x0C: CLK( op + 0x0C )                         \
	IND_Y(0,0)                  \
	goto imm##op;                       \
case op + 0x10: CLK( op + 0x10 ) /* zp,X */              \
	data = (uint8_t) (data + x);          \
	goto imm##op;                       \
case op + 0x14: CLK( op + 0x14 ) /* abs,Y */             \
	data += y;                          \
	goto ind##op;                       \
case op + 0x18: CLK( op + 0x18 ) /* abs,X */             \
	data += x;                          \
ind##op: {                              \
	int temp = data;                    \
	ADD_PAGE                            \
	READ( data - ( temp & 0x100 ) );    \
	goto imm##op;                       \
}                                       \
case op + 0x08: CLK( op + 0x08 ) /* abs */               \
	ADD_PAGE                            \
	goto imm##op;                       \
case op + 0x00: CLK( op + 0x00 ) /* zp */                \
imm##op:                                \

#define BRANCH( cond )      \
{                           \
	int offset = (int8_t) data;  \
	int extra_clock = (++pc & 0xFF) + offset; \
	if ( !(cond) ) goto dec_clock_loop; \
	pc += offset;       \
	pc = (uint16_t) ( pc ); \
	clock_count += (extra_clock >> 8) & 1;  \
	if ( offset < 0 ) goto looped; \
	goto loop;          \
}

/* Often-Used */

	case 0xB5: CLK( 0xB5 ) /* LDA zp,x */
		data = (uint8_t) (data + x);
	goto op_A5;
	case 0xA5: CLK( 0xA5 ) op_A5: /* LDA zp */
		a = nz = READ_LOW( data );
		pc++;
		goto loop;
	
	case 0xD0: CLK( 0xD0 ) /* BNE */
		BRANCH( (uint8_t) nz );
	
	case 0x20: CLK( 0x20 ) { /* JSR */
		int temp = pc + 1;
		pc = GET_OPERAND16( pc );
		WRITE_LOW( 0x100 | (sp - 1), temp >> 8 );
		sp = (sp - 2) | 0x100;
		WRITE_LOW( sp, temp );
		goto loop;
	}
	
	case 0x4C: CLK( 0x4C ) /* JMP abs */
		data = pc;
		pc = GET_OPERAND16( pc );
		if ( pc < data )
			goto looped;
		goto loop;
	
	case 0xE8: CLK( 0xE8 ) INC_DEC_XY( x, 1 )  /* INX */
	
	case 0x10: CLK( 0x10 ) /* BPL */
		BRANCH( !IS_NEG )
	
	ARITH_ADDR_MODES( 0xC5 ) /* CMP */
		nz = a - data;
		pc++;
		c = ~nz;
		nz &= 0xFF;
		goto loop;
	
	case 0x30: CLK( 0x30 ) /* BMI */
		BRANCH( IS_NEG )
	
	case 0xF0: CLK( 0xF0 ) /* BEQ */
		BRANCH( !(uint8_t) nz );
	
	case 0x95: CLK( 0x95 ) /* STA zp,x */
		data = (uint8_t) (data + x);
	goto op_85;
	case 0x85: CLK( 0x85 ) op_85: /* STA zp */
		pc++;
		WRITE_LOW( data, a );
		goto loop;
	
	case 0xC8: CLK( 0xC8 ) INC_DEC_XY( y, 1 )  /* INY */

	case 0xA8: CLK( 0xA8 ) /* TAY */
		y = a;
	goto op_98;
	case 0x98: CLK( 0x98 ) op_98: /* TYA */
		a = nz = y;
		goto loop;
	
	case 0xAD: CLK( 0xAD ){/* LDA abs */
		unsigned addr = GET_ADDR();
		pc += 2;
		a = nz = READ_LIKELY_PPU( addr );
		goto loop;
	}
	
	case 0x60: CLK( 0x60 ) /* RTS */
		pc = 1 + READ_LOW( sp );
		pc += READ_LOW( 0x100 | (sp - 0xFF) ) * 0x100;
		sp = (sp - 0xFE) | 0x100;
		goto loop;

	case 0x99: CLK( 0x99 ) /* STA abs,Y */
		data += y;
		goto sta_ind_common;
	
	case 0x9D: CLK( 0x9D ) /* STA abs,X */
		data += x;
	sta_ind_common: {
		int temp = data;
		ADD_PAGE
		READ( data - ( temp & 0x100 ) );
		goto sta_ptr;
	}
	case 0x8D: CLK( 0x8D ) /* STA abs */
		ADD_PAGE
	sta_ptr:
		pc++;
		WRITE( data, a );
		goto loop;
	
	case 0xA9: CLK( 0xA9 ) /* LDA #imm */
		pc++;
		a = data;
		nz = data;
		goto loop;
	
	/* optimization of most commonly used memory read instructions */
	
	case 0xB9: CLK( 0xB9 )/* LDA abs,Y */
		data += y;
		data -= x;
		goto op_BD;
		case 0xBD: CLK( 0xBD ) op_BD:{/* LDA abs,X */
		unsigned msb = GET_OPERAND( pc + 1 );
		int temp;
		data += x;
		/* indexed common */
		pc += 2;
		HANDLE_PAGE_CROSSING( data );
		temp = data;
		data += msb * 0x100;
		a = nz = READ_PROG( (uint16_t) ( data ) );
		if ( (unsigned) (data - 0x2000) >= cpu->io_size )
			goto loop;
		if ( temp & 0x100 )
			READ( data - 0x100 );
		a = nz = READ( data );
		goto loop;
	}
	
	case 0xB1: CLK( 0xB1 ){/* LDA (ind),Y */
				unsigned msb = READ_LOW( (uint8_t) (data + 1) );
		int temp;
		data = READ_LOW( data ) + y;
		/* indexed common */
		pc++;
		HANDLE_PAGE_CROSSING( data );
		temp = data;
		data += msb * 0x100;
		a = nz = READ_PROG( (uint16_t) ( data ) );
		if ( (unsigned) (data - 0x2000) >= cpu->io_size )
			goto loop;
		if ( temp & 0x100 )
			READ( data - 0x100 );
		a = nz = READ( data );
		goto loop;
	}
	
	case 0xA1: CLK( 0xA1 ) /* LDA (ind,X) */
		IND_X
		a = nz = READ( data );
		pc++;
		goto loop;
	
/* Branch */

	case 0x50: CLK( 0x50 ) /* BVC */
		BRANCH( !(status & st_v) )
	
	case 0x70: CLK( 0x70 ) /* BVS */
		BRANCH( status & st_v )
	
	case 0xB0: CLK( 0xB0 ) /* BCS */
		BRANCH( c & 0x100 )
	
	case 0x90: CLK( 0x90 ) /* BCC */
		BRANCH( !(c & 0x100) )
	
/* Load/store */
	
	case 0x94: CLK( 0x94 ) /* STY zp,x */
		data = (uint8_t) (data + x);
	goto op_84;
	case 0x84: CLK( 0x84 ) op_84: /* STY zp */
		pc++;
		WRITE_LOW( data, y );
		goto loop;
	
	case 0x96: CLK( 0x96 ) /* STX zp,y */
		data = (uint8_t) (data + y);
	goto op_86;
	case 0x86: CLK( 0x86 ) op_86: /* STX zp */
		pc++;
		WRITE_LOW( data, x );
		goto loop;
	
	case 0xB6: CLK( 0xB6 ) /* LDX zp,y */
		data = (uint8_t) (data + y);
	goto op_A6;
	case 0xA6: CLK( 0xA6 ) op_A6: /* LDX zp */
		data = READ_LOW( data );
	goto op_A2;
	case 0xA2: CLK( 0xA2 ) op_A2: /* LDX #imm */
		pc++;
		x = data;
		nz = data;
		goto loop;
	
	case 0xB4: CLK( 0xB4 ) /* LDY zp,x */
		data = (uint8_t) (data + x);
	goto op_A4;
	case 0xA4: CLK( 0xA4 ) op_A4: /* LDY zp */
		data = READ_LOW( data );
	goto op_A0;
	case 0xA0: CLK( 0xA0 ) op_A0: /* LDY #imm */
		pc++;
		y = data;
		nz = data;
		goto loop;
	
	case 0x91: CLK( 0x91 ) /* STA (ind),Y */
		IND_Y(0,0)
		goto sta_ptr;
	
	case 0x81: CLK( 0x81 ) /* STA (ind,X) */
		IND_X
		goto sta_ptr;
	
	case 0xBC: CLK( 0xBC ) /* LDY abs,X */
		data += x;
		HANDLE_PAGE_CROSSING( data );
		goto op_AC;
		case 0xAC: CLK( 0xAC ) op_AC:{/* LDY abs */
		unsigned addr = data + 0x100 * GET_OPERAND( pc + 1 );
		pc++;
		if ( data & 0x100 )
			READ( addr - 0x100 );
		pc++;
		y = nz = READ( addr );
		goto loop;
	}
	
	case 0xBE: CLK( 0xBE ) /* LDX abs,y */
		data += y;
		HANDLE_PAGE_CROSSING( data );
		goto op_AE;
		case 0xAE: CLK( 0xAE ) op_AE:{/* LDX abs */
		unsigned addr = data + 0x100 * GET_OPERAND( pc + 1 );
		pc += 2;
		if ( data & 0x100 )
			READ( addr - 0x100 );
		x = nz = READ( addr );
		goto loop;
	}
	
		{
		int temp;
		unsigned addr;
	case 0x8C: CLK( 0x8C ) /* STY abs */
		temp = y;
		goto store_abs;
	
	case 0x8E: CLK( 0x8E ) /* STX abs */
		temp = x;
	store_abs:
		addr = GET_ADDR();
		WRITE( addr, temp );
		pc += 2;
		goto loop;
	}

/* Compare */

	case 0xEC: CLK( 0xEC ){/* CPX abs */
		unsigned addr = GET_ADDR();
		pc++;
		data = READ( addr );
		goto cpx_data;
	}
	
	case 0xE4: CLK( 0xE4 ) /* CPX zp */
		data = READ_LOW( data );
	goto op_E0;
	case 0xE0: CLK( 0xE0 ) op_E0: /* CPX #imm */
	cpx_data:
		nz = x - data;
		pc++;
		c = ~nz;
		nz &= 0xFF;
		goto loop;
	
	case 0xCC: CLK( 0xCC ){/* CPY abs */
		unsigned addr = GET_ADDR();
		pc++;
		data = READ( addr );
		goto cpy_data;
	}
	
	case 0xC4: CLK( 0xC4 ) /* CPY zp */
		data = READ_LOW( data );
	goto op_C0;
	case 0xC0: CLK( 0xC0 ) op_C0: /* CPY #imm */
	cpy_data:
		nz = y - data;
		pc++;
		c = ~nz;
		nz &= 0xFF;
		goto loop;
	
/* Logical */

	ARITH_ADDR_MODES( 0x25 ) /* AND */
		nz = (a &= data);
		pc++;
		goto loop;
	
	ARITH_ADDR_MODES( 0x45 ) /* EOR */
		nz = (a ^= data);
		pc++;
		goto loop;
	
	ARITH_ADDR_MODES( 0x05 ) /* ORA */
		nz = (a |= data);
		pc++;
		goto loop;
	
	case 0x2C: CLK( 0x2C ){/* BIT abs */
		unsigned addr = GET_ADDR();
		pc += 2;
		status &= ~st_v;
		nz = READ_LIKELY_PPU( addr );
		status |= nz & st_v;
		if ( a & nz )
			goto loop;
		/* result must be zero, even if N bit is set */
		nz = nz << 4 & 0x800;
		goto loop;
	}
	
	case 0x24: CLK( 0x24 ) /* BIT zp */
		nz = READ_LOW( data );
		pc++;
		status &= ~st_v;
		status |= nz & st_v;
		if ( a & nz )
			goto loop;
		/* result must be zero, even if N bit is set */
		nz = nz << 4 & 0x800;
		goto loop;
		
/* Add/subtract */

	ARITH_ADDR_MODES( 0xE5 ) /* SBC */
		goto sbc_imm;
	case 0xEB: CLK( 0xEB ) /* unofficial equivalent */
	sbc_imm:
		data ^= 0xFF;
		goto adc_imm;
	
	ARITH_ADDR_MODES( 0x65 ) /* ADC */
	adc_imm: {
		int carry = (c >> 8) & 1;
		int ov = (a ^ 0x80) + carry + (int8_t) data; /* sign-extend */
		status &= ~st_v;
		status |= (ov >> 2) & 0x40;
		c = nz = a + data + carry;
		pc++;
		a = (uint8_t) nz;
		goto loop;
	}
	
/* Shift/rotate */

	case 0x4A: CLK( 0x4A ) /* LSR A */
	lsr_a:
		c = 0;
	goto op_6A;
	case 0x6A: CLK( 0x6A ) op_6A: /* ROR A */
		nz = (c >> 1) & 0x80; /* could use bit insert macro here */
		c = a << 8;
		nz |= a >> 1;
		a = nz;
		goto loop;

	case 0x0A: CLK( 0x0A ) /* ASL A */
		nz = a << 1;
		c = nz;
		a = (uint8_t) nz;
		goto loop;

		case 0x2A: CLK( 0x2A ) { /* ROL A */
		int temp = (c >> 8) & 1;
		nz = a << 1;
		c = nz;
		nz |= temp;
		a = (uint8_t) nz;
		goto loop;
	}
	
	case 0x3E: CLK( 0x3E ) /* ROL abs,X */
		data += x;
		goto rol_abs;
	
	case 0x1E: CLK( 0x1E ) /* ASL abs,X */
		data += x;
	goto op_0E;
	case 0x0E: CLK( 0x0E ) op_0E: /* ASL abs */
		c = 0;
	goto op_2E;
	case 0x2E: CLK( 0x2E ) op_2E: /* ROL abs */
	rol_abs: {
		int temp = data;
		ADD_PAGE
		if ( opcode == 0x1E || opcode == 0x3E ) READ( data - ( temp & 0x100 ) );
		WRITE( data, temp = READ( data ) );
		nz = (c >> 8) & 1;
		nz |= (c = temp << 1);
    }
    rotate_common:
		pc++;
		WRITE( data, (uint8_t) nz );
		goto loop;

	case 0x7E: CLK( 0x7E ) /* ROR abs,X */
		data += x;
		goto ror_abs;
	
	case 0x5E: CLK( 0x5E ) /* LSR abs,X */
		data += x;
	goto op_4E;
	case 0x4E: CLK( 0x4E ) op_4E: /* LSR abs */
		c = 0;
	goto op_6E;
	case 0x6E: CLK( 0x6E ) op_6E: /* ROR abs */
	ror_abs: {
		int temp = data;
		ADD_PAGE
		if ( opcode == 0x5E || opcode == 0x7E ) READ( data - ( temp & 0x100 ) );
		WRITE( data, temp = READ( data ) );
		nz = ((c >> 1) & 0x80) | (temp >> 1);
		c = temp << 8;
		goto rotate_common;
	}
	
	case 0x76: CLK( 0x76 ) /* ROR zp,x */
		data = (uint8_t) (data + x);
		goto ror_zp;
	
	case 0x56: CLK( 0x56 ) /* LSR zp,x */
		data = (uint8_t) (data + x);
	goto op_46;
	case 0x46: CLK( 0x46 ) op_46: /* LSR zp */
		c = 0;
	goto op_66;
	case 0x66: CLK( 0x66 ) op_66: /* ROR zp */
	ror_zp: {
		int temp = READ_LOW( data );
		nz = ((c >> 1) & 0x80) | (temp >> 1);
		c = temp << 8;
		goto write_nz_zp;
	}
	
	case 0x36: CLK( 0x36 ) /* ROL zp,x */
		data = (uint8_t) (data + x);
		goto rol_zp;
	
	case 0x16: CLK( 0x16 ) /* ASL zp,x */
		data = (uint8_t) (data + x);
	goto op_06;
	case 0x06: CLK( 0x06 ) op_06: /* ASL zp */
		c = 0;
	goto op_26;
	case 0x26: CLK( 0x26 ) op_26: /* ROL zp */
	rol_zp:
		nz = (c >> 8) & 1;
		nz |= (c = READ_LOW( data ) << 1);
		goto write_nz_zp;
	
/* Increment/decrement */

	case 0xCA: CLK( 0xCA ) INC_DEC_XY( x, -1 ) /* DEX */
	
	case 0x88: CLK( 0x88 ) INC_DEC_XY( y, -1 ) /* DEY */
	
	case 0xF6: CLK( 0xF6 ) /* INC zp,x */
		data = (uint8_t) (data + x);
	goto op_E6;
	case 0xE6: CLK( 0xE6 ) op_E6: /* INC zp */
		nz = 1;
		goto add_nz_zp;
	
	case 0xD6: CLK( 0xD6 ) /* DEC zp,x */
		data = (uint8_t) (data + x);
	goto op_C6;
	case 0xC6: CLK( 0xC6 ) op_C6: /* DEC zp */
		nz = -1;
	add_nz_zp:
		nz += READ_LOW( data );
	write_nz_zp:
		pc++;
		WRITE_LOW( data, nz );
		goto loop;
	
	case 0xFE: CLK( 0xFE ) { /* INC abs,x */
		int temp = data + x;
		data = x + GET_ADDR();
		READ( data - ( temp & 0x100 ) );
		goto inc_ptr;
	}
	
	case 0xEE: CLK( 0xEE ) /* INC abs */
		data = GET_ADDR();
	inc_ptr:
		nz = 1;
		goto inc_common;
	
	case 0xDE: CLK( 0xDE ) { /* DEC abs,x */
		int temp = data + x;
		data = x + GET_ADDR();
		READ( data - ( temp & 0x100 ) );
		goto dec_ptr;
	}
	
	case 0xCE: CLK( 0xCE ) /* DEC abs */
		data = GET_ADDR();
	dec_ptr:
		nz = -1;
	inc_common: {
		int temp;
		WRITE( data, temp = READ( data ) );
		nz += temp;
		pc += 2;
		WRITE( data, (uint8_t) nz );
		goto loop;
	}
		
/* Transfer */

	case 0xAA: CLK( 0xAA ) /* TAX */
		x = a;
	goto op_8A;
	case 0x8A: CLK( 0x8A ) op_8A: /* TXA */
		a = nz = x;
		goto loop;

	case 0x9A: CLK( 0x9A ) /* TXS */
		SET_SP( x ); /* verified (no flag change) */
		goto loop;
	
	case 0xBA: CLK( 0xBA ) /* TSX */
		x = nz = GET_SP();
		goto loop;
	
/* Stack */
	
	case 0x48: CLK( 0x48 ) /* PHA */
		PUSH( a ); /* verified */
		goto loop;
		
	case 0x68: CLK( 0x68 ) /* PLA */
		a = nz = READ_LOW( sp );
		sp = (sp - 0xFF) | 0x100;
		goto loop;
		
	case 0x40: CLK( 0x40 ) /* RTI */
		{
			int temp = READ_LOW( sp );
			pc   = READ_LOW( 0x100 | (sp - 0xFF) );
			pc  |= READ_LOW( 0x100 | (sp - 0xFE) ) * 0x100;
			sp = (sp - 0xFD) | 0x100;
			data = status;
			SET_STATUS( temp );
		}
		if ( !((data ^ status) & st_i) )
			goto loop; /* I flag didn't change */
		cpu->r.status = status; /* update externally-visible I flag */
		/* update cpu->clock_limit based on modified I flag */
		cpu->clock_limit = cpu->end_time;
		if ( cpu->end_time <= cpu->irq_time )
			goto loop;
		if ( status & st_i )
			goto loop;
		cpu->clock_limit = cpu->irq_time;
		goto loop;
	
	case 0x28: CLK( 0x28 ){/* PLP */
		int temp = READ_LOW( sp );
		sp = (sp - 0xFF) | 0x100;
		data = status;
		SET_STATUS( temp );
		if ( !((data ^ status) & st_i) )
			goto loop; /* I flag didn't change */
		if ( !(status & st_i) )
			goto handle_cli;
		goto handle_sei;
	}
	
	case 0x08: CLK( 0x08 ) { /* PHP */
		int temp;
		CALC_STATUS( temp );
		PUSH( temp | st_b | st_r );
		goto loop;
	}
	
	case 0x6C: CLK( 0x6C ) /* JMP (ind) */
		data = GET_ADDR();
		pc = READ( data );
		pc |= READ( (data & 0xFF00) | ((data + 1) & 0xFF) ) << 8;
		goto loop;
	
		case 0x00: CLK( 0x00 ) { /* BRK */
		int temp;
		pc++;
		WRITE_LOW( 0x100 | (sp - 1), pc >> 8 );
		WRITE_LOW( 0x100 | (sp - 2), pc );
		CALC_STATUS( temp );
		sp = (sp - 3) | 0x100;
		WRITE_LOW( sp, temp | st_b | st_r );
		pc = GET_LE16( &cpu->code_map [0xFFFE >> nes_cpu_page_bits] [0xFFFE] );
		status |= st_i;
		cpu->r.status = status;
		cpu->clock_limit = cpu->end_time;
		if ( TO_TIME( clock_count ) < cpu->end_time )
			goto loop;
		result = nes_cpu_result_brk; /* an NMI that came during it has the caller look */
		goto end;
	}
	
/* Flags */

	case 0x38: CLK( 0x38 ) /* SEC */
		c = ~0;
		goto loop;
	
	case 0x18: CLK( 0x18 ) /* CLC */
		c = 0;
		goto loop;
		
	case 0xB8: CLK( 0xB8 ) /* CLV */
		status &= ~st_v;
		goto loop;
	
	case 0xD8: CLK( 0xD8 ) /* CLD */
		status &= ~st_d;
		goto loop;
	
	case 0xF8: CLK( 0xF8 ) /* SED */
		status |= st_d;
		goto loop;
	
	case 0x58: CLK( 0x58 ) /* CLI */
		if ( !(status & st_i) )
			goto loop;
		status &= ~st_i;
	handle_cli:
		cpu->r.status = status; /* update externally-visible I flag */
		if ( TO_TIME( clock_count ) < cpu->end_time )
		{
			if ( cpu->end_time <= cpu->irq_time )
				goto loop; /* irq is later */
			if ( TO_TIME( clock_count ) >= cpu->irq_time )
				cpu->irq_time = TO_TIME( clock_count ) + 1; /* delay IRQ until after next instruction */
			cpu->clock_limit = cpu->irq_time;
			goto loop;
		}
		/* execution is stopping now, so delayed CLI must be handled by caller */
		result = nes_cpu_result_cli;
		goto end;
		
	case 0x78: CLK( 0x78 ) /* SEI */
		if ( status & st_i )
			goto loop;
		status |= st_i;
	handle_sei:
		cpu->r.status = status; /* update externally-visible I flag */
		cpu->clock_limit = cpu->end_time;
		if ( TO_TIME( clock_count ) < cpu->irq_time )
			goto loop;
		result = nes_cpu_result_sei; /* IRQ will occur now, even though I flag is set */
		goto end;

/* Unofficial */
	case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: CLK( 0x1C ) { /* SKW */
				int addr = GET_ADDR() + x;
		data += x;
		HANDLE_PAGE_CROSSING( data );
		if ( data & 0x100 )
			READ( addr - 0x100 );
		READ( addr );
	}
		pc += 2;
		goto loop;
	case 0x0C: CLK( 0x0C ) /* SKW */
		pc += 2;
		goto loop;
	skb:
		pc++;
		goto loop;
	case 0x04: case 0x44: case 0x64: /* SKB zp */
		CLK( 0x04 )
		goto skb;
	case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: /* SKB zp,x */
		CLK( 0x14 )
		goto skb;
	case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: /* SKB #imm */
		CLK( 0x80 )
		goto skb;
	case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA: /* NOP */
		CLK( 0xEA )
		goto loop;

	ARITH_ADDR_MODES_PTR( 0xC7 ) /* DCP */
		WRITE( data, nz = READ( data ) );
		nz = (uint8_t) ( nz - 1 );
		WRITE( data, nz );
		pc++;
		nz = a - nz;
		c = ~nz;
		nz &= 0xFF;
		goto loop;

	ARITH_ADDR_MODES_PTR( 0xE7 ) /* ISC */
		WRITE( data, nz = READ( data ) );
		nz = (uint8_t) ( nz + 1 );
		WRITE( data, nz );
		data = nz ^ 0xFF;
		goto adc_imm;

		ARITH_ADDR_MODES_PTR( 0x27 ) { /* RLA */
		int temp;
		WRITE( data, nz = READ( data ) );
		temp = c;
		c = nz << 1;
		nz = (uint8_t) ( c ) | ( ( temp >> 8 ) & 0x01 );
		WRITE( data, nz );
		pc++;
		nz = a &= nz;
		goto loop;
	}

	ARITH_ADDR_MODES_PTR( 0x67 ) { /* RRA */
		int temp;
		WRITE( data, temp = READ( data ) );
		nz = ((c >> 1) & 0x80) | (temp >> 1);
		WRITE( data, nz );
		data = nz;
		c = temp << 8;
		goto adc_imm;
	}

	ARITH_ADDR_MODES_PTR( 0x07 ) /* SLO */
		WRITE( data, nz = READ( data ) );
		c = nz << 1;
		nz = (uint8_t) ( c );
		WRITE( data, nz );
		nz = (a |= nz);
		pc++;
		goto loop;

	ARITH_ADDR_MODES_PTR( 0x47 ) /* SRE */
		WRITE( data, nz = READ( data ) );
		c = nz << 8;
		nz >>= 1;
		WRITE( data, nz );
		nz = a ^= nz;
		pc++;
		goto loop;

	case 0x4B: CLK( 0x4B ) /* ALR */
		nz = (a &= data);
		pc++;
		goto lsr_a;

	case 0x0B: /* ANC */
	case 0x2B:
		CLK( 0x0B )
		nz = a &= data;
		c = a << 1;
		pc++;
		goto loop;

	case 0x6B: CLK( 0x6B ) /* ARR */
		nz = a = (uint8_t) ( ( ( data & a ) >> 1 ) | ( ( c >> 1 ) & 0x80 ) );
		c = a << 2;
		status = ( status & ~st_v ) | ( ( a ^ a << 1 ) & st_v );
		pc++;
		goto loop;

	case 0xAB: CLK( 0xAB ) /* LXA */
		a = data;
		x = data;
		nz = data;
		pc++;
		goto loop;

	case 0xA3: CLK( 0xA3 ) /* LAX */
		IND_X
		goto lax_ptr;

	case 0xB3: CLK( 0xB3 )
		IND_Y(1,1)
		goto lax_ptr;

	case 0xB7: CLK( 0xB7 )
		data = (uint8_t) (data + y);

	goto op_A7;
	case 0xA7: CLK( 0xA7 ) op_A7:
		data = READ_LOW( data );
		goto lax_imm;

		case 0xBF: CLK( 0xBF ) {
		int temp;
		data += y;
		HANDLE_PAGE_CROSSING( data );
		temp = data;
		ADD_PAGE
		if ( temp & 0x100 )
			READ( data - 0x100 );
		goto lax_ptr;
	}

	case 0xAF: CLK( 0xAF )
		ADD_PAGE

	lax_ptr:
		data = READ( data );
	lax_imm:
		nz = x = a = data;
		pc++;
		goto loop;

	case 0x83: CLK( 0x83 ) /* SAX */
		IND_X
		goto sax_imm;

	case 0x97: CLK( 0x97 )
		data = (uint8_t) (data + y);
		goto sax_imm;

	case 0x8F: CLK( 0x8F )
		ADD_PAGE

	goto op_87;
	case 0x87: CLK( 0x87 ) op_87:
	sax_imm:
		WRITE( data, a & x );
		pc++;
		goto loop;

	case 0xCB: CLK( 0xCB ) /* SBX */
		data = ( a & x ) - data;
		c = ( data <= 0xFF ) ? 0x100 : 0;
		nz = x = (uint8_t) ( data );
		pc++;
		goto loop;

	case 0x93: CLK( 0x93 ) /* SHA (ind),Y */
		IND_Y(0,0)
		pc++;
		WRITE( data, (uint8_t) ( a & x & ( ( data >> 8 ) + 1 ) ) );
		goto loop;

	case 0x9F: CLK( 0x9F ) { /* SHA abs,Y */
				int temp = (data += y);
		ADD_PAGE
		READ( data - ( temp & 0x100 ) );
		pc++;
		WRITE( data, (uint8_t) ( a & x & ( ( data >> 8 ) + 1 ) ) );
		goto loop;
	}

	case 0x9E: CLK( 0x9E ) { /* SHX abs,Y */
				int temp = (data += y);
		ADD_PAGE
		READ( data - ( temp & 0x100 ) );
		pc++;
		if ( !( temp & 0x100 ) )
			WRITE( data, (uint8_t) ( x & ( ( data >> 8 ) + 1 ) ) );
		goto loop;
	}

	case 0x9C: CLK( 0x9C ) { /* SHY abs,X */
				int temp = (data += x);
		ADD_PAGE
		READ( data - ( temp & 0x100 ) );
		pc++;
		if ( !( temp & 0x100) )
			WRITE( data, (uint8_t) ( y & ( ( data >> 8 ) + 1 ) ) );
		goto loop;
	}

	case 0x9B: CLK( 0x9B ) { /* SHS abs,Y */
				int temp = (data += y);
		ADD_PAGE
		READ( data - ( temp & 0x100 ) );
		pc++;
		SET_SP( a & x );
		WRITE( data, (uint8_t) ( a & x & ( ( data >> 8 ) + 1 ) ) );
		goto loop;
	}

		case 0xBB: CLK( 0xBB ) { /* LAS abs,Y */
		int temp;
		data += y;
		HANDLE_PAGE_CROSSING( data );
		temp = data;
		ADD_PAGE
		if ( temp & 0x100 )
			READ( data - 0x100 );
		pc++;
		a = GET_SP();
		x = a &= READ( data );
		SET_SP( a );
		goto loop;
	}

/* Unimplemented */
	
	case nes_cpu_page_wrap_opcode: /* HLT */
		if ( pc > 0x10000 )
		{
			/* handle wrap-around (assumes caller has put page of HLT at
			0x10000); takes no time */
			pc = (pc - 1) & 0xFFFF;
			goto loop;
		}
		if ( ((pc - 1) & 0xE000) == 0x2000 && opcode == page [pc - 1] )
		{
			/* From the PPU's registers. The byte after an opcode is always read. */
			opcode = READ( pc - 1 );
			cpu->fetched [1] = (uint8_t) READ( pc );
			if ( nes_cpu_opcode_length( opcode ) > 2 )
				cpu->fetched [2] = (uint8_t) READ( pc + 1 );
			page = cpu->fetched - (pc - 1);
			data = cpu->fetched [1];
			goto execute;
		}
		/* fall through */
	default: {
		/* Unimplemented / illegal opcode. Several games rely on opcodes that
		fall through to this catchall surviving (with approximate cycle
		counts), so skip over the operand bytes using a length table and
		continue. error_count is bumped so callers can detect that this path
		was taken. The cycle count charged is clock_table [opcode], which is
		not necessarily correct for every illegal opcode. */
		int len = illegal_len_row [opcode >> 2 & 7] >> (opcode << 1 & 6) & 3;
		clock_count += clock_table [opcode];
		if ( opcode == 0x9C )
			len = 3;
		pc += len - 1;
		cpu->error_count++;
		goto loop;
	}
	}
	
stop:
	pc--;
end:
	
	{
		int temp;
		CALC_STATUS( temp );
		cpu->r.status = temp;
	}
	
#ifdef NES_CPU_VT
	if ( speed != 1 )
	{
		uint8_t* const left = &core->vt.late->s.left;
		int part;
		clock_count += *left;
		part = clock_count % speed;
		if ( part < 0 )
			part += speed;
		*left = (uint8_t) part;
		clock_count = (clock_count - part) / speed;
	}
#endif
	cpu->clock_count = clock_count;
	cpu->r.pc = (int32_t) pc;
	cpu->r.sp = GET_SP();
	cpu->r.a = a;
	cpu->r.x = x;
	cpu->r.y = y;
	cpu->irq_time = NES_TIME_NEVER;
	
	return result;
}

