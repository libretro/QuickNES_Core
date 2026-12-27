/* The later consoles on a chip: VT09 to VT369

What little is documented is on the NESdev wiki. The rest is as MAME has it, by
David Haywood and others, and the ADPCM as NewRisingSun found it. */

#include "Nes_Core.h"

#include <retro_endianness.h>

/* This module is free software; you can redistribute it and/or modify it under
the terms of the GNU Lesser General Public License as published by the Free
Software Foundation; either version 2.1 of the License, or (at your option) any
later version. */

enum { shared_ram = 0x1800 };
enum { palette_addr = 0x300 };       /* in colors: $3F00 */
enum { sound_clocks = 12 };          /* in a cycle of the main CPU at its usual speed */
enum { ppu_mode2 = 0x0C, ppu_format = 0x0D, ppu_features = 0x0E }; /* $201C-$201E */

#define GET16( p )      retro_get_unaligned_16le( p )
#define SET16( p, n )   retro_set_unaligned_16le( p, (uint16_t) (n) )
#define IS_EXTENDED( core ) ((core)->vt.video.mode & nes_vt369_mode)

/* CPU for sound. A 6502 with some more opcodes, which read the cartridge by an
address of 24 bits. It mixes samples in interrupts and waits for the next. */

/* Signed 4-bit steps are multiples of these, over 256 */
static uint16_t const adpcm_steps [16] = {
	3564, 3328, 2746, 2266, 1722, 1416, 1160, 964, 744, 613, 512, 410, 315, 256, 218, 186
};

enum { adpcm_lead, adpcm_codes, adpcm_volume, adpcm_before, adpcm_last, adpcm_pos };

/* Decode one of the 48 samples of a block, whose state is in RAM */
static void decode_sample( nes_vt369_state_t* s )
{
	uint8_t* p [6];
	unsigned const addr = s->adpcm [0] << 8 | s->adpcm [1];
	int lead, code, size, last, before, pos, i, out;
	for ( i = 0; i < 6; i++ )
		p [i] = &s->mem [shared_ram | ((addr + i) & 0x7FF)];
	pos    = *p [adpcm_pos] % 48;
	lead   = *p [adpcm_lead];
	code   = *p [adpcm_codes] >> ((pos & 1) * 4) & 0x0F;
	last   = (int8_t) *p [adpcm_last];
	before = (int8_t) *p [adpcm_before];
	size   = lead;
	if ( pos >= 24 )
		size += ((lead & 0x80) ? 2 : 0) - ((lead & 0x40) ? 1 : 0);
	size = adpcm_steps [size & 0x0F];
	out  = (code < 8) ? (code * size + 128) >> 8 : -(((16 - code) * size + 128) >> 8);
	switch ( lead >> 4 & 3 )
	{
	case 1: out += last; break;
	case 2: out += last * 2 - before; break;
	case 3: out += last - (before >> 1); break;
	}
	out = (int8_t) out;
	*p [adpcm_before] = (uint8_t) last;
	*p [adpcm_last]   = (uint8_t) out;
	*p [adpcm_pos]    = (uint8_t) (pos + 1);
	out *= *p [adpcm_volume] & 0x7F;
	s->adpcm [2] = (uint8_t) (out >> 8);
	s->adpcm [3] = (uint8_t) out;
}

static void add_samples( nes_vt369_state_t* s )
{
	unsigned const addr = s->adder [0] << 8 | s->adder [1];
	unsigned sum = 0;
	int i;
	for ( i = 0; i < 8; i++ )
		sum += s->mem [(addr + i) & 0x1FFF] << ((i & 1) * 8);
	s->adder [2] = (uint8_t) (sum >> 8);
	s->adder [3] = (uint8_t) sum;
}

static void write_dac( nes_core_t* core, nes_time_t time )
{
	uint8_t const* const dac = core->vt.late->s.dac;
	int const amp = (int16_t) (dac [0] << 8 | dac [1]) + (int16_t) (dac [2] << 8 | dac [3]);
	int const delta = amp / 8 - core->adpcm.last_amp;
	if ( delta && core->adpcm.output )
	{
		core->adpcm.last_amp += delta;
		blip_add_good( core->adpcm.synth.impulses, core->adpcm.output->buffer,
				blip_buffer_resampled_time( core->adpcm.output, time ), delta );
	}
}

static int read_cartridge( nes_core_t const* core, uint32_t addr )
{
	return core->cart->prg [(core->vt.late->relative + addr) % core->cart->prg_size];
}

static int sound_read( nes_vt369_t const* v, unsigned addr )
{
	nes_vt369_state_t const* const s = &v->s;
	if ( addr < 0x2000 )
		return s->mem [addr];
	if ( addr - 0x4000 < nes_vt369_rom_size )
		return v->rom [addr & 0xFFF];
	switch ( addr )
	{
	case 0x2210: case 0x2211: return s->adder [addr - 0x2210 + 2];
	case 0x2402: case 0x2403: return s->adpcm [addr - 0x2402 + 2];
	/* vectors */
	case 0xFFFE: case 0xFFFF: return s->mem [0x1FF8 | (addr & 1)];
	case 0xFFFA: case 0xFFFB: case 0xFFFC: case 0xFFFD: return s->mem [0x1000 | (addr & 0xFFF)];
	}
	return 0;
}

static void sound_write( nes_core_t* core, unsigned addr, int data, nes_time_t time )
{
	nes_vt369_state_t* const s = &core->vt.late->s;
	switch ( addr )
	{
	case 0x2100: case 0x2101: s->timer [addr & 1] = (uint8_t) data; break;
	
	case 0x2102:
		s->timer [2] = (uint8_t) data;
		retro_set_unaligned_32le( s->timer_left, 0x10000 - GET16( s->timer ) );
		core->vt.late->timer_set = 1;
		break;
	
	case 0x2103: s->cpu.irq = 0; break;
	
	case 0x2205: s->adder [0] = (uint8_t) data; break;
	case 0x2206: s->adder [1] = (uint8_t) data; add_samples( s ); break;
	case 0x2210: case 0x2211: s->adder [addr - 0x2210 + 2] = (uint8_t) data; break;
	case 0x2400: s->adpcm [0] = (uint8_t) data; break;
	case 0x2401: s->adpcm [1] = (uint8_t) data; decode_sample( s ); break;
	
	case 0x2800: case 0x2801: case 0x2802: case 0x2803:
		s->dac [addr & 3] = (uint8_t) data;
		if ( addr & 1 )
			write_dac( core, time );
		break;
	}
}

/* Runs for a number of cycles, or up to an event that a write made earlier. Returns
how many it was. */
static int32_t run_sound_cpu( nes_core_t* core, int32_t count, nes_time_t start )
{
	nes_vt369_t* const v = core->vt.late;
	nes_vt369_cpu_t* const r = &v->s.cpu;
	uint8_t* const mem = v->s.mem;
	int32_t clock   = 0;
	unsigned pc     = GET16( r->pc );
	int a = r->a, x = r->x, y = r->y, s = r->s;
	int p  = r->p;      /* all but N, Z and C */
	int nz = (r->p & 0x80) << 1 | ((r->p & 2) ? 0 : 1); /* N is bit 7 or 8; Z if the low byte is 0 */
	int c  = r->p & 1;
	unsigned loop_pc    = 0x10000; /* where a jump back went, with nothing written since */
	uint32_t loop_regs  = 0;
	int32_t  loop_clock = 0;
	int stop = 0;

#define RD( addr )   (((addr) < 0x2000) ? mem [addr] : sound_read( v, addr ))
#define WR( addr, n ) {\
	unsigned const w_ = (addr);\
	loop_pc = 0x10000;\
	if ( w_ < 0x2000 ) mem [w_] = (uint8_t) (n);\
	else { sound_write( core, w_, (n), start + clock / sound_clocks ); stop |= (w_ >> 2) == (0x2100 >> 2); } }
#define ZP16( n )    (mem [(uint8_t) (n)] | mem [(uint8_t) ((n) + 1)] << 8)
#define PUSH( n )    { mem [0x100 | s] = (uint8_t) (n); s = (s - 1) & 0xFF; loop_pc = 0x10000; }
#define POP( n )     { s = (s + 1) & 0xFF; n = mem [0x100 | s]; }
#define STATUS()     ((p & 0x7C) | (((nz | nz >> 1) & 0x80)) | ((nz & 0xFF) ? 0 : 2) | c | 0x20)
#define SET_STATUS( n ) { p = (n) & 0x4C; nz = ((n) & 0x80) << 1 | (((n) & 2) ? 0 : 1); c = (n) & 1; }
#define COMPARE( reg, n ) { int const t_ = (reg) - (n); c = t_ >= 0; nz = t_ & 0xFF; }
#define ADD( n ) {\
	int const n_ = (n);\
	int const t_ = a + n_ + c;\
	p = (p & ~0x40) | (~(a ^ n_) & (a ^ t_) & 0x80) >> 1;\
	c = t_ >> 8; a = nz = t_ & 0xFF; }
#define BRANCH( cond ) {\
	int const to_ = (int8_t) RD( pc );\
	pc = (pc + 1) & 0xFFFF;\
	if ( !(cond) ) { clock--; break; }\
	pc = (pc + to_) & 0xFFFF;\
	if ( to_ < 0 ) goto went_back;\
	break; }
#define IS_NEG       ((nz | nz >> 1) & 0x80)

/* addresses */
#define A_IMM   ea = pc; pc++;
#define A_ZP    ea = RD( pc ); pc++;
#define A_ZPX   ea = (RD( pc ) + x) & 0xFF; pc++;
#define A_ZPY   ea = (RD( pc ) + y) & 0xFF; pc++;
#define A_ABS   ea = RD( pc ); pc++; ea |= RD( pc ) << 8; pc++;
#define A_ABX   A_ABS ea = (ea + x) & 0xFFFF;
#define A_ABY   A_ABS ea = (ea + y) & 0xFFFF;
#define A_INX   ea = ZP16( RD( pc ) + x ); pc++;
#define A_INY   ea = (ZP16( RD( pc ) ) + y) & 0xFFFF; pc++;

/* the eight ways of the most common ones */
#define ALL_MODES( op, WHAT ) \
	case (op) | 0x01: A_INX WHAT break;\
	case (op) | 0x05: A_ZP  WHAT break;\
	case (op) | 0x0D: A_ABS WHAT break;\
	case (op) | 0x11: A_INY WHAT break;\
	case (op) | 0x15: A_ZPX WHAT break;\
	case (op) | 0x19: A_ABY WHAT break;\
	case (op) | 0x1D: A_ABX WHAT break;
#define MODES_AND_IMM( op, WHAT ) \
	case (op) | 0x09: A_IMM WHAT break;\
	ALL_MODES( op, WHAT )
#define CHANGE_MODES( op, WHAT ) \
	case (op) | 0x06: A_ZP  data = RD( ea ); WHAT WR( ea, data ) break;\
	case (op) | 0x0E: A_ABS data = RD( ea ); WHAT WR( ea, data ) break;\
	case (op) | 0x16: A_ZPX data = RD( ea ); WHAT WR( ea, data ) break;\
	case (op) | 0x1E: A_ABX data = RD( ea ); WHAT WR( ea, data ) break;

#define DO_ASL  c = data >> 7; data = nz = data << 1 & 0xFF;
#define DO_LSR  c = data & 1; data = nz = data >> 1;
#define DO_ROL  data = data << 1 | c; c = data >> 8; data = nz = data & 0xFF;
#define DO_ROR  data |= c << 8; c = data & 1; data = nz = data >> 1;
	
	while ( clock < count && !stop )
	{
		unsigned opcode, ea;
		int data;
		if ( r->irq && !(p & 4) )
		{
			r->irq = 0;
			PUSH( pc >> 8 )
			PUSH( pc )
			PUSH( STATUS() )
			p |= 4;
			pc = sound_read( v, 0xFFFE ) | sound_read( v, 0xFFFF ) << 8;
			clock += 7;
		}
		pc &= 0xFFFF;
		opcode = RD( pc );
		pc = (pc + 1) & 0xFFFF;
		clock += v->cycles [opcode];
		switch ( opcode )
		{
		MODES_AND_IMM( 0x00, a |= RD( ea ); nz = a; )
		MODES_AND_IMM( 0x20, a &= RD( ea ); nz = a; )
		MODES_AND_IMM( 0x40, a ^= RD( ea ); nz = a; )
		MODES_AND_IMM( 0x60, ADD( RD( ea ) ) )
		ALL_MODES( 0x80, WR( ea, a ) )
		MODES_AND_IMM( 0xA0, a = nz = RD( ea ); )
		MODES_AND_IMM( 0xC0, data = RD( ea ); COMPARE( a, data ) )
		MODES_AND_IMM( 0xE0, ADD( RD( ea ) ^ 0xFF ) )
		CHANGE_MODES( 0x00, DO_ASL )
		CHANGE_MODES( 0x20, DO_ROL )
		CHANGE_MODES( 0x40, DO_LSR )
		CHANGE_MODES( 0x60, DO_ROR )
		CHANGE_MODES( 0xC0, data = nz = (data - 1) & 0xFF; )
		CHANGE_MODES( 0xE0, data = nz = (data + 1) & 0xFF; )
		case 0x0A: data = a; DO_ASL a = data; break;
		case 0x2A: data = a; DO_ROL a = data; break;
		case 0x4A: data = a; DO_LSR a = data; break;
		case 0x6A: data = a; DO_ROR a = data; break;
		
		case 0xA2: A_IMM x = nz = RD( ea ); break;
		case 0xA6: A_ZP  x = nz = RD( ea ); break;
		case 0xAE: A_ABS x = nz = RD( ea ); break;
		case 0xB6: A_ZPY x = nz = RD( ea ); break;
		case 0xBE: A_ABY x = nz = RD( ea ); break;
		case 0xA0: A_IMM y = nz = RD( ea ); break;
		case 0xA4: A_ZP  y = nz = RD( ea ); break;
		case 0xAC: A_ABS y = nz = RD( ea ); break;
		case 0xB4: A_ZPX y = nz = RD( ea ); break;
		case 0xBC: A_ABX y = nz = RD( ea ); break;
		case 0x86: A_ZP  WR( ea, x ) break;
		case 0x8E: A_ABS WR( ea, x ) break;
		case 0x96: A_ZPY WR( ea, x ) break;
		case 0x84: A_ZP  WR( ea, y ) break;
		case 0x8C: A_ABS WR( ea, y ) break;
		case 0x94: A_ZPX WR( ea, y ) break;
		case 0xE0: A_IMM data = RD( ea ); COMPARE( x, data ) break;
		case 0xE4: A_ZP  data = RD( ea ); COMPARE( x, data ) break;
		case 0xEC: A_ABS data = RD( ea ); COMPARE( x, data ) break;
		case 0xC0: A_IMM data = RD( ea ); COMPARE( y, data ) break;
		case 0xC4: A_ZP  data = RD( ea ); COMPARE( y, data ) break;
		case 0xCC: A_ABS data = RD( ea ); COMPARE( y, data ) break;
		case 0x24: A_ZP  goto bit;
		case 0x2C: A_ABS
		bit:
			data = RD( ea );
			p  = (p & ~0x40) | (data & 0x40);
			nz = (data & 0x80) << 1 | ((data & a) ? 1 : 0);
			break;
		
		case 0xAA: x = nz = a; break;
		case 0xA8: y = nz = a; break;
		case 0x8A: a = nz = x; break;
		case 0x98: a = nz = y; break;
		case 0xBA: x = nz = s; break;
		case 0x9A: s = x; break;
		case 0xE8: x = nz = (x + 1) & 0xFF; break;
		case 0xC8: y = nz = (y + 1) & 0xFF; break;
		case 0xCA: x = nz = (x - 1) & 0xFF; break;
		case 0x88: y = nz = (y - 1) & 0xFF; break;
		
		case 0x10: BRANCH( !IS_NEG )
		case 0x30: BRANCH( IS_NEG )
		case 0x50: BRANCH( !(p & 0x40) )
		case 0x70: BRANCH( p & 0x40 )
		case 0x90: BRANCH( !c )
		case 0xB0: BRANCH( c )
		case 0xD0: BRANCH( nz & 0xFF )
		case 0xF0: BRANCH( !(nz & 0xFF) )
		
		case 0x4C: {
			unsigned const from = pc;
			A_ABS
			pc = ea;
			if ( pc < from )
				goto went_back;
			break;
		}
		case 0x6C:
			A_ABS
			pc = RD( ea ) | RD( (ea & 0xFF00) | ((ea + 1) & 0xFF) ) << 8;
			break;
		case 0x20:
			A_ABS
			pc--;
			PUSH( pc >> 8 )
			PUSH( pc )
			pc = ea;
			break;
		case 0x60:
			POP( data )
			pc = data;
			POP( data )
			pc = ((pc | data << 8) + 1) & 0xFFFF;
			break;
		case 0x40:
			POP( data )
			SET_STATUS( data )
			POP( data )
			pc = data;
			POP( data )
			pc |= data << 8;
			break;
		case 0x00:
			pc++;
			PUSH( pc >> 8 )
			PUSH( pc )
			PUSH( STATUS() | 0x10 )
			p |= 4;
			pc = sound_read( v, 0xFFFE ) | sound_read( v, 0xFFFF ) << 8;
			break;
		case 0x48: PUSH( a ) break;
		case 0x68: POP( a ) nz = a; break;
		case 0x08: PUSH( STATUS() | 0x10 ) break;
		case 0x28: POP( data ) SET_STATUS( data ) break;
		
		case 0x18: c = 0; break;
		case 0x38: c = 1; break;
		case 0x58: p &= ~4; break;
		case 0x78: p |= 4; break;
		case 0xB8: p &= ~0x40; break;
		case 0xD8: p &= ~8; break;
		case 0xF8: p |= 8; break;
		
		/* those that it has more */
		case 0xC2: PUSH( x ) break;
		case 0xD2: PUSH( y ) break;
		case 0x3C: POP( x ) nz = x; break;
		case 0x34: POP( y ) nz = y; break;
		case 0x5A: r->bank = (uint8_t) a; break;
		case 0x7A: a = r->bank; break;
		case 0xA7: /* LDA [zp],y */
			ea = RD( pc );
			pc++;
			a = nz = read_cartridge( core, ((uint32_t) r->bank << 16 | ZP16( ea )) + y );
			break;
		case 0xBF: /* LDA abs,x */
			A_ABS
			a = nz = read_cartridge( core, ((uint32_t) r->bank << 16 | ea) + x );
			break;
		case 0x62: { /* ADC to X */
			int const old = a;
			A_ABS
			a = x;
			ADD( RD( ea ) )
			x = a;
			a = old;
			break;
		}
		
		default:
			pc += nes_cpu_opcode_length( opcode ) - 1;
			break;
		
		went_back: {
			/* if all is as on the last lap, it is up to the end */
			uint32_t const regs = (uint32_t) a | (uint32_t) x << 8 | (uint32_t) y << 16 | (uint32_t) STATUS() << 24;
			if ( pc == loop_pc && regs == loop_regs && clock < count )
				clock += (count - clock) / (clock - loop_clock) * (clock - loop_clock);
			loop_pc    = pc;
			loop_regs  = regs;
			loop_clock = clock;
			break;
		}
		}
	}
	
	SET16( r->pc, pc );
	r->a = (uint8_t) a;
	r->x = (uint8_t) x;
	r->y = (uint8_t) y;
	r->s = (uint8_t) s;
	r->p = (uint8_t) STATUS();
	return clock;
}

void nes_vt369_run_until( nes_core_t* core, nes_time_t end )
{
	nes_vt369_t* const v = core->vt.late;
	nes_vt369_state_t* const s = &v->s;
	int32_t remain = (end - v->time) * sound_clocks;
	if ( remain <= 0 )
		return;
	if ( !s->cpu.running )
	{
		v->time = end;
		return;
	}
	while ( remain > 0 )
	{
		nes_time_t const start = end - (remain + sound_clocks - 1) / sound_clocks;
		int const has_timer = s->timer [2] & 1;
		int32_t const left  = (int32_t) (retro_get_unaligned_32le( s->timer_left ) & 0x1FFFF);
		int32_t count = remain;
		if ( has_timer )
			count = NES_MAX( 1, NES_MIN( count, left ) );
		v->timer_set = 0;
		count = run_sound_cpu( core, count, NES_MAX( start, 0 ) );
		remain -= count;
		if ( s->timer [2] & 1 )
		{
			/* one that was just started has all of its time */
			int32_t next = (int32_t) (retro_get_unaligned_32le( s->timer_left ) & 0x1FFFF) -
					(v->timer_set ? 0 : count);
			if ( next <= 0 )
			{
				int32_t const period = 0x10000 - GET16( s->timer );
				next = NES_MAX( 1, next + period );
				if ( s->timer [2] & 2 )
					s->cpu.irq = 1;
			}
			retro_set_unaligned_32le( s->timer_left, (uint32_t) next );
		}
	}
	/* what it ran too long is taken from the next time, but for less than a cycle */
	v->time = end - remain / sound_clocks;
}

/* Main CPU */

void nes_vt369_begin_frame( nes_core_t* core )
{
	memset( core->vt.late->has_rgb, 0, sizeof core->vt.late->has_rgb );
}

/* The tiles of a line can be there when its sprites aren't yet. Those are then drawn
by other code, which doesn't know what the tiles covered or has only the frame. */
void nes_vt369_change_pictures( nes_core_t* core )
{
	nes_vt369_t* const v = core->vt.late;
	int const start = core->ppu.next_sprites_scanline;
	int const count = NES_MIN( core->ppu.scanline_count, 240 ) - start;
	if ( count > 0 )
	{
		memset( v->has_rgb + start, 0, count );
		memset( v->covered [start], 0, (size_t) count * sizeof v->covered [0] );
	}
}

static void map_low( nes_core_t* core )
{
	nes_vt369_t* const v = core->vt.late;
	nes_cpu_map_code( &core->cpu, 0x0800, 0x0800, v->s.ram );
	if ( nes_vt369_has_all( core ) )
	{
		nes_cpu_map_code( &core->cpu, 0x1000, nes_vt369_rom_size, v->rom );
		nes_cpu_map_code( &core->cpu, 0x4800, 0x0800, v->s.mem + shared_ram );
	}
	else
	{
		nes_cpu_map_code( &core->cpu, 0x1800, 0x0800, v->s.ram );
	}
}

static void forget_colors( nes_vt369_t* v )
{
	memset( v->slots, -1, sizeof v->slots );
}

void nes_vt369_state_loaded( nes_core_t* core )
{
	nes_vt369_t* const v = core->vt.late;
	v->time = 0;
	v->s.oam_high    &= 1;
	v->s.left        %= 3;
	v->s.cpu.irq     &= 1;
	v->s.cpu.running &= 1;
	v->relative = (int32_t) (v->s.io [0x60] | (v->s.io [0x61] & 0x0F) << 8) * 0x2000;
	forget_colors( v );
	map_low( core );
}

void nes_vt369_reset( nes_core_t* core, int full_reset )
{
	nes_vt369_t* const v = core->vt.late;
	int i;
	if ( full_reset )
	{
		memset( &v->s, 0, sizeof v->s );
		memset( v->rom, 0, sizeof v->rom );
		if ( nes_vt369_has_all( core ) && core->cart->samples_size == nes_vt369_rom_size )
			memcpy( v->rom, core->cart->samples, nes_vt369_rom_size );
		for ( i = 0; i < 0x100; i++ )
			v->cycles [i] = (uint8_t) NES_MAX( 2, nes_cpu_opcode_cycles( i ) );
	}
	memset( v->s.io, 0, sizeof v->s.io );
	memset( v->s.bases, 0, sizeof v->s.bases );
	memset( v->s.timer, 0, sizeof v->s.timer );
	memset( &v->s.cpu, 0, sizeof v->s.cpu );
	v->s.oam_high = 0;
	nes_vt369_state_loaded( core );
}

void nes_vt369_write_low( nes_core_t* core, nes_addr_t addr, int data )
{
	if ( addr >= 0x1000 && nes_vt369_has_all( core ) )
		return;
	if ( addr & 0x800 )
		core->vt.late->s.ram [addr & 0x7FF] = (uint8_t) data;
	else
		core->cpu.low_mem [addr & 0x7FF] = (uint8_t) data;
}

static void next_sprite_byte( nes_core_t* core )
{
	core->ppu.st.w2003++;
	if ( !core->ppu.st.w2003 && IS_EXTENDED( core ) )
		core->vt.late->s.oam_high ^= 1;
}

static void write_sprite_byte( nes_core_t* core, nes_time_t time, int data )
{
	nes_vt369_state_t* const s = &core->vt.late->s;
	int const high = s->oam_high && IS_EXTENDED( core );
	s->oam [high << 8 | core->ppu.st.w2003] = (uint8_t) data;
	if ( high )
	{
		nes_ppu_render_until( &core->ppu, time )
		next_sprite_byte( core );
		return;
	}
	nes_ppu_write( &core->ppu, time, 0x2004, data ); /* this adds 1 to the address */
	if ( !core->ppu.st.w2003 && IS_EXTENDED( core ) )
		s->oam_high ^= 1;
}

/* $4014 and others. The first 256 bytes are also those of the PPU. */
void nes_vt369_copy_sprites( nes_core_t* core, nes_time_t time, nes_addr_t from, int count )
{
	int i;
	for ( i = 0; i < count; i++ )
		write_sprite_byte( core, time, *nes_cpu_get_code( &core->cpu, (from + i) & 0xFFFF ) );
}

int nes_vt369_read_ppu( nes_core_t* core, nes_time_t time, nes_addr_t addr )
{
	nes_vt369_state_t const* const s = &core->vt.late->s;
	if ( !nes_vt369_has_all( core ) )
		return -1;
	if ( addr >= 0x3000 )
		return core->ppu.nt_reads [addr >> 10 & 3] [addr & 0x3FF];
	if ( addr - 0x2010 < 0x10 )
	{
		int const n = addr & 0x0F;
		return (n == 9 || n == 11 || n == 15) ? 0 : core->mapper.u.vt.s.ppu [n];
	}
	if ( addr - 0x2020 < 4 )
		return s->bases [addr & 3];
	if ( addr == 0x2008 )
		return s->oam_high;
	if ( addr == 0x2004 && s->oam_high && IS_EXTENDED( core ) )
		return s->oam [0x100 | core->ppu.st.w2003];
	if ( addr == 0x2007 && IS_EXTENDED( core ) && (core->ppu.st.vram_addr & 0x3FFF) >= 0x3C00 )
	{
		int const result = s->colors [core->ppu.st.vram_addr & 0x3FF];
		core->ppu.st.vram_addr = (uint16_t) (core->ppu.st.vram_addr + core->ppu.addr_inc);
		return result;
	}
	(void) time;
	return (addr > 0x2008) ? 0 : -1;
}

static void write_color( nes_core_t* core, nes_time_t time, int n, int data )
{
	nes_vt369_t* const v = core->vt.late;
	if ( v->s.colors [n] != data )
	{
		nes_ppu_render_until( &core->ppu, time )
		v->s.colors [n] = (uint8_t) data;
		core->ppu.palette_changed = 0x18;
		forget_colors( v );
	}
}

int nes_vt369_write_2007( nes_core_t* core, nes_time_t time, int data )
{
	int const addr = core->ppu.st.vram_addr & 0x3FFF;
	int n = addr & 0x3FF;
	if ( !nes_vt369_has_all( core ) || addr < 0x3C00 )
		return 0;
	if ( !IS_EXTENDED( core ) )
	{
		/* the PPU has the palette as well, but only six bits of each */
		if ( n >= palette_addr )
		{
			if ( n < palette_addr + 0x20 && !(n & 3) )
				n &= ~0x10;
			write_color( core, time, n, data );
		}
		return 0;
	}
	write_color( core, time, n, data );
	core->ppu.st.vram_addr = (uint16_t) (core->ppu.st.vram_addr + core->ppu.addr_inc);
	return 1;
}

int nes_vt369_write_ppu( nes_core_t* core, nes_time_t time, nes_addr_t addr, int data )
{
	nes_vt369_state_t* const s = &core->vt.late->s;
	if ( !nes_vt369_has_all( core ) )
		return 0;
	if ( addr >= 0x3000 )
	{
		nes_ppu_render_bg_until( &core->ppu, time )
		core->ppu.nt_writes [addr >> 10 & 3] [addr & 0x3FF] = (uint8_t) data;
		return 1;
	}
	if ( addr < 0x2008 )
	{
		if ( addr != 0x2004 )
			return 0;
		write_sprite_byte( core, time, data );
		return 1;
	}
	if ( addr == 0x2008 )
		s->oam_high = data & 1;
	if ( addr - 0x2010 < 0x10 )
		return 0;
	if ( addr - 0x2020 < 4 && s->bases [addr & 3] != data )
	{
		nes_ppu_render_until( &core->ppu, time )
		s->bases [addr & 3] = (uint8_t) data;
	}
	return 1;
}

/* Multiplies when the last byte of the second factor comes, and divides when that of
the divisor does */
static void write_alu( uint8_t* alu, int n, int data )
{
	alu [n] = (uint8_t) data;
	if ( n == 5 )
	{
		retro_set_unaligned_32le( alu, (uint32_t) GET16( alu ) * GET16( alu + 4 ) );
	}
	else if ( n == 7 )
	{
		uint32_t const dividend = retro_get_unaligned_32le( alu );
		uint32_t const divisor  = GET16( alu + 6 );
		if ( divisor )
		{
			retro_set_unaligned_32le( alu, dividend / divisor );
			SET16( alu + 4, dividend % divisor );
		}
	}
}

int nes_vt369_read_io( nes_core_t* core, nes_time_t time, nes_addr_t addr )
{
	nes_vt369_state_t const* const s = &core->vt.late->s;
	int const n = addr & 0xFF;
	if ( addr >= 0x5000 )
	{
		if ( addr >= 0x5400 )
			return -1;
		if ( !IS_EXTENDED( core ) && addr < 0x5300 )
			return core->ppu.nt_reads [7] [addr & 0x3FF];
		return s->colors [addr & 0x3FF];
	}
	if ( addr >= 0x4800 )
	{
		nes_vt369_run_until( core, time );
		return s->mem [shared_ram | (addr & 0x7FF)];
	}
	if ( addr == 0x4326 )
		return 1; /* no SD card is busy */
	if ( (addr & 0xFF00) != 0x4100 )
		return -1;
	if ( n < 0x0C )
		return core->mapper.u.vt.s.cpu [n];
	if ( n >= 0x30 && n < 0x3E )
		return ((n & 7) < 6) ? s->alu [n & 7] : 0;
	switch ( n )
	{
	/* ports: bits that aren't outputs are 1 */
	case 0x4A: case 0x4B: return s->io [n] | (~s->io [0x48] & 0xFF);
	case 0x52: case 0x53: return s->io [n] | (~s->io [0x50] & 0xFF);
	case 0x5C: return 0xF0;      /* games wait for something here */
	case 0x8A: return (int) ((time * 0x6D + core->nes.frame_count * 0x3B) >> 3 & 0xFF); /* random */
	case 0x99: return 2;         /* can send by UART */
	case 0xB7: return 4;
	}
	if ( (n >= 0x44 && n < 0x5C) || n >= 0xE0 )
		return s->io [n];
	return -1;
}

/* Sprite DMA, and one that can be shorter, start anywhere and go to $2007 */
static void write_dma( nes_core_t* core, nes_time_t time, int data )
{
	nes_mapper_t* const m  = &core->mapper;
	vt_state_t const* const s = &m->u.vt.s;
	int const shift = (s->dma_mode >> 1 & 7) ? s->dma_mode >> 1 & 7 : 8;
	int const count = 1 << shift;
	nes_addr_t const from = data << 8 |
			((s->cpu [0x1C] & 0x80) ? core->vt.late->s.dma_low : s->dma_mode & 0xF0);
	if ( s->dma_mode & 1 )
	{
		int i;
		for ( i = 0; i < count; i++ )
		{
			int const n = *nes_cpu_get_code( &core->cpu, (from + i) & 0xFFFF );
			if ( !nes_vt369_write_2007( core, time, n ) &&
					(nes_ppu_write_2007( &core->ppu, time, n ) & nes_ppu_vaddr_clock_mask) && m->a12_clocked )
				m->a12_clocked( m );
		}
	}
	else
	{
		nes_vt369_copy_sprites( core, time, from, count );
	}
	nes_core_take_cycles( core, (count * 2 + 1) / core->vt.speed );
}

int nes_vt369_write_io( nes_core_t* core, nes_time_t time, nes_addr_t addr, int data )
{
	nes_vt369_t* const v = core->vt.late;
	nes_vt369_state_t* const s = &v->s;
	int const n = addr & 0xFF;
	if ( addr >= 0x5000 )
	{
		if ( addr < 0x5400 && IS_EXTENDED( core ) )
			write_color( core, time, addr & 0x3FF, data );
		else if ( addr >= 0x5300 && addr < 0x5400 )
		{
			/* as if by $2007 */
			uint16_t const old = core->ppu.st.vram_addr;
			core->ppu.st.vram_addr = (uint16_t) (addr - 0x5000 + 0x3C00);
			nes_vt369_write_2007( core, time, data );
			nes_ppu_write_2007( &core->ppu, time, data );
			core->ppu.st.vram_addr = old;
		}
		return addr < 0x5400;
	}
	if ( addr >= 0x4800 )
	{
		nes_vt369_run_until( core, time );
		s->mem [shared_ram | (addr & 0x7FF)] = (uint8_t) data;
		return 1;
	}
	switch ( addr )
	{
	case 0x4014: write_dma( core, time, data ); return 1;
	case 0x4024: s->dma_low = (uint8_t) data; return 1;
	case 0x4034:
		if ( !(core->mapper.u.vt.s.ppu [ppu_format] & 1) )
			s->dma_low = data & 0xF0;
		return 0;
	case 0x4201: {
		int i;
		nes_ppu_render_until( &core->ppu, time )
		for ( i = 0; i < 0x200; i++ )
			s->oam [i] = *nes_cpu_get_code( &core->cpu, (data * 0x100 + i) & 0xFFFF );
		/* that has the first half too, by which it knows when to look for a hit */
		memcpy( core->ppu.spr_ram, s->oam, sizeof core->ppu.spr_ram );
		return 1;
	}
	}
	if ( (addr & 0xFF00) != 0x4100 )
		return 0;
	if ( n >= 0x30 && n < 0x3E )
	{
		write_alu( s->alu, n & 7, data );
		return 1;
	}
	if ( n < 0x40 || n == 0x69 )
		return 0;
	
	nes_vt369_run_until( core, time );
	s->io [n] = (uint8_t) data;
	if ( n == 0x60 || n == 0x61 )
	{
		nes_ppu_render_until( &core->ppu, time )
		v->relative = (int32_t) (s->io [0x60] | (s->io [0x61] & 0x0F) << 8) * 0x2000;
		core->mapper.apply_mapping( &core->mapper );
	}
	else if ( n == 0x62 )
	{
		int const running = data == 0x0D;
		if ( running && !s->cpu.running )
		{
			memset( &s->cpu, 0, sizeof s->cpu );
			s->cpu.s = 0xFD;
			s->cpu.p = 0x26;
			SET16( s->cpu.pc, sound_read( v, 0xFFFC ) | sound_read( v, 0xFFFD ) << 8 );
		}
		s->cpu.running = (uint8_t) running;
	}
	return 1;
}

/* Pictures. Tiles and sprites have colors of their own, 512 in all, so what a pixel
has is up to which are used. */

enum { max_slots = 252 }; /* the last four are for others */

static void begin_picture( nes_ppu_t* ppu )
{
	if ( !ppu->palette_size )
		forget_colors( ppu->emu->vt.late );
}

#define RGB( kind, pen )   (GET16( v->s.colors + (kind) * 0x200 + (pen) * 2 ) & 0x7FFF)

static int find_slot( nes_ppu_t* ppu, int kind, int pen )
{
	nes_vt369_t* const v = ppu->emu->vt.late;
	int const color = RGB( kind, pen );
	short const as_short = (short) (color - 0x8000);
	int i = 0;
	if ( !ppu->host_pixels )
		return 0;
	while ( i < ppu->palette_size && ppu->host_palette [i] != as_short )
		i++;
	if ( i == ppu->palette_size )
	{
		if ( i < NES_MIN( ppu->max_palette_size, max_slots ) )
		{
			ppu->host_palette [ppu->palette_size++] = as_short;
		}
		else
		{
			/* no more: the nearest */
			int best = 0x7FFFFFFF;
			int n;
			for ( n = 0; n < ppu->palette_size; n++ )
			{
				int const other = ppu->host_palette [n] + 0x8000;
				int const r = (color >> 10) - (other >> 10);
				int const g = (color >> 5 & 31) - (other >> 5 & 31);
				int const b = (color & 31) - (other & 31);
				int const distance = r * r * 2 + g * g * 4 + b * b;
				if ( ppu->host_palette [n] < 0 && distance < best )
				{
					best = distance;
					i    = n;
				}
			}
			if ( best == 0x7FFFFFFF )
				i = 0;
		}
	}
	v->slots [kind] [pen] = (short) (i + ppu->palette_begin);
	return i + ppu->palette_begin;
}

#define SLOT( kind, pen ) \
	((v->slots [kind] [pen] >= 0) ? v->slots [kind] [pen] : find_slot( ppu, kind, pen ))

void nes_vt369_capture_palette( nes_ppu_t* ppu )
{
	nes_vt369_t* const v = ppu->emu->vt.late;
	begin_picture( ppu );
	SLOT( 0, 0 );
}

static uint8_t const* find_data( nes_core_t const* core, int base, int32_t offset )
{
	nes_vt369_t const* const v = core->vt.late;
	/* as $2020 and $2021, or $2022 and $2023 */
	uint32_t const addr = GET16( v->s.bases + base ) * (uint32_t) 0x2000 + (uint32_t) offset + (uint32_t) v->relative;
	return core->ppu.chr_data + addr % core->cart->chr_size;
}

static void draw_background( nes_ppu_t* ppu, int start, int count )
{
	nes_core_t const* const core = ppu->emu;
	nes_vt369_t* const v = core->vt.late;
	int const mode     = core->mapper.u.vt.s.ppu [ppu_mode2];
	int const is_large = mode & 4;          /* tiles of 16x16, of which every other pixel is shown */
	int const is_8_bit = is_large || (mode & 3) == 2;
	int const step     = is_large ? 2 : 1;
	int const line_size = is_large ? 32 : is_8_bit ? 8 : 4;
	int32_t const tile_size = is_large ? 256 : line_size * 8;
	int const first    = (ppu->st.w2001 & 2) ? 0 : 8;
	int vram_addr      = ppu->st.vram_addr & 0x7fff;
	int y;
	for ( y = start; y < start + count; y++ )
	{
		uint8_t* const out     = ppu->scanline_pixels + (y - start) * ppu->scanline_row_bytes;
		uint8_t* const covered = v->covered [y];
		uint16_t* const rgb    = v->rgb [y];
		int const fine_y = vram_addr >> 12;
		int addr = vram_addr;
		int x    = -ppu->st.pixel_x;
		while ( x < 256 )
		{
			uint8_t const* const nametable = nes_ppu_get_nametable( ppu, addr );
			int const bank = nametable [0x3c0 | (addr >> 4 & 0x38) | (addr >> 2 & 7)] >>
					((addr >> 4 & 4) | (addr & 2)) & 3;
			uint8_t const* const in = find_data( core, 0,
					(nametable [addr & 0x3ff] + bank * 256) * tile_size + fine_y * line_size );
			int i;
			for ( i = 0; i < 8; i++, x++ )
			{
				int const pen = is_8_bit ? in [i * step] : in [i >> 1] >> ((i & 1) * 4) & 0x0F;
				if ( (unsigned) x >= 256 )
					continue;
				if ( pen && x >= first )
				{
					out [x]     = (uint8_t) SLOT( 0, pen );
					rgb [x]     = (uint16_t) RGB( 0, pen );
					covered [x] = 2;
				}
				else
				{
					out [x]     = (uint8_t) SLOT( 0, 0 );
					rgb [x]     = (uint16_t) RGB( 0, 0 );
					covered [x] = 0;
				}
			}
			if ( (addr & 0x1f) == 0x1f )
				addr ^= 0x41f;
			else
				addr++;
		}
		
		/* the horizontal position is set again for the next one */
		vram_addr ^= (vram_addr ^ ppu->st.vram_temp) & 0x41f;
		vram_addr += 0x1000;
		if ( vram_addr & 0x8000 )
		{
			int row = (vram_addr + 0x20) & 0x3e0;
			vram_addr &= 0x7fff & ~0x3e0;
			if ( row == 30 * 0x20 )
				row = 0x800;
			vram_addr ^= row;
		}
	}
}

/* Where a sprite is, and its pixels */
typedef struct sprite
{
	int x, y, width, height;
	int is_8_bit;
	int is_behind;
	int flip;          /* 1 across, 2 down */
	int pens;          /* what is added to its pixels */
	int step;          /* 2 if every other pixel is shown */
	int line_size;     /* from one that is shown to the next */
	int32_t offset;
} sprite_t;

static void get_sprite( nes_core_t const* core, sprite_t* s, int n )
{
	uint8_t const* const oam  = core->vt.late->s.oam;
	uint8_t const* const regs = core->mapper.u.vt.s.ppu;
	int const mode     = regs [ppu_mode2];
	int const format   = regs [ppu_format];
	int const features = regs [ppu_features];
	int is_split = features & 4;        /* each field of all sprites comes together */
	int const step = is_split ? 1 : 4;
	int const extra = oam [(is_split ? 0x100 : 2) + n * step];
	int const tile  = oam [(is_split ? 0x080 : 1) + n * step] | (extra & 0x1C) << 6;
	int tile_size;
	s->y = oam [n * step];
	s->x = oam [(is_split ? 0x180 : 3) + n * step];
	s->is_behind = 0;
	s->flip      = 0;
	s->pens      = extra & 3;
	if ( format & 8 )
	{
		s->pens |= extra >> 3 & 4;
		if ( extra & 0x40 )
			s->x -= 0x100;
		if ( extra & 0x80 )
			s->y -= 0x100;
	}
	else
	{
		s->is_behind = extra & 0x20;
		s->flip      = extra >> 6;
	}
	s->pens    *= 16;
	s->width    = 8;
	s->height   = 16;
	s->is_8_bit = 1;
	s->step     = 1;
	s->line_size = 8;
	tile_size   = 64;
	if ( is_split )
	{
		if ( format & 2 )
		{
			s->width    = 16;
			s->is_8_bit = 0;
			tile_size   = 128;
		}
		if ( !(format & 4) && (mode & 0x10) )
		{
			s->is_8_bit  = 0;
			s->line_size = 4;
			tile_size    = 32;
		}
	}
	else if ( mode == 0x12 && format == 0x0F && features == 0x0B )
	{
		s->width    = 16;
		s->is_8_bit = 0;
		tile_size   = 128;
	}
	else
	{
		s->height = nes_ppu_sprite_height( &core->ppu );
	}
	if ( s->is_8_bit )
		s->pens = 0;
	s->offset = (int32_t) tile * tile_size;
}

/* Those of 512x480 pictures have eight bytes */
static void get_large_sprite( nes_core_t const* core, sprite_t* s, int n )
{
	uint8_t const* const p = &core->vt.late->s.oam [n * 8];
	s->y         = p [0];
	s->x         = p [7];
	s->is_behind = 0;
	s->is_8_bit  = p [3] & 0x80;
	s->width     = 4 << (p [3] >> 4 & 3);
	s->height    = 4 << (p [3] >> 2 & 3);
	s->flip      = p [6] >> 6;
	s->pens      = s->is_8_bit ? 0 : (p [6] & 0x0F) * 16;
	s->step      = 2;
	s->line_size = s->width * (s->is_8_bit ? 4 : 2);
	s->offset    = (int32_t) GET16( p + 1 ) * s->line_size * s->height;
}

static void sprite_line( nes_core_t const* core, sprite_t const* s, int line, uint8_t out [32] )
{
	uint8_t const* in;
	int i;
	if ( s->flip & 2 )
		line = s->height - 1 - line;
	in = find_data( core, 2, s->offset + (int32_t) line * s->line_size );
	for ( i = 0; i < s->width; i++ )
	{
		int const from = ((s->flip & 1) ? s->width - 1 - i : i) * s->step;
		int pen;
		if ( s->is_8_bit )
			pen = in [from];
		else
			pen = in [from >> 1] >> ((from & 1) * 4) & 0x0F;
		out [i] = (uint8_t) (pen ? pen | s->pens : 0);
	}
}

static void draw_sprites( nes_ppu_t* ppu, int start, int count )
{
	nes_core_t const* const core = ppu->emu;
	nes_vt369_t* const v = core->vt.late;
	int const is_large = core->mapper.u.vt.s.ppu [ppu_mode2] & 4;
	int const first    = (ppu->st.w2001 & 4) ? 0 : 8;
	int n;
	for ( n = 0; n < (is_large ? 0x40 : 0x80); n++ )
	{
		sprite_t s;
		int y, end;
		if ( is_large )
			get_large_sprite( core, &s, n );
		else
			get_sprite( core, &s, n );
		y   = NES_MAX( s.y, start );
		end = NES_MIN( s.y + s.height, start + count );
		for ( ; y < end; y++ )
		{
			uint8_t* const out     = ppu->scanline_pixels + (y - start) * ppu->scanline_row_bytes;
			uint8_t* const covered = v->covered [y];
			int const hidden = s.is_behind ? 3 : is_large ? 0 : 1;
			uint8_t line [32];
			int i;
			sprite_line( core, &s, y - s.y, line );
			for ( i = 0; i < s.width; i++ )
			{
				int const x = s.x + i;
				if ( !line [i] || x < first || x >= 256 || (covered [x] & hidden) )
					continue;
				covered [x] |= 1;
				out [x] = (uint8_t) SLOT( 1, line [i] );
				v->rgb [y] [x] = (uint16_t) RGB( 1, line [i] );
			}
		}
	}
}

static void check_sprite_hit( nes_ppu_t* ppu, int start, int count )
{
	nes_core_t const* const core = ppu->emu;
	int const first = ((ppu->st.w2001 & 0x1e) == 0x1e) ? 0 : 8;
	sprite_t s;
	int y, end;
	if ( core->mapper.u.vt.s.ppu [ppu_mode2] & 4 )
		get_large_sprite( core, &s, 0 );
	else
		get_sprite( core, &s, 0 );
	y   = NES_MAX( s.y, start );
	end = NES_MIN( s.y + s.height, start + count );
	for ( ; y < end; y++ )
	{
		uint8_t line [32];
		int i;
		sprite_line( core, &s, y - s.y, line );
		for ( i = 0; i < s.width; i++ )
		{
			int const x = s.x + i;
			if ( line [i] && x >= first && x < 255 && core->vt.late->covered [y] [x] )
			{
				/* 0 would be none so far */
				ppu->sprite_hit_found = NES_MAX( 1, y * nes_ppu_scanline_len + x );
				return;
			}
		}
	}
	if ( start + count >= s.y + s.height )
		ppu->sprite_hit_found = -1; /* it won't */
}

void nes_vt369_draw_scanlines( nes_ppu_t* ppu, int start, int count, int mode )
{
	enum { bg_mask = 1, sprites_mask = 2 };
	nes_vt369_t* const v = ppu->emu->vt.late;
	int const shown = ppu->st.w2001 >> 3 & mode;
	begin_picture( ppu );
	if ( mode & bg_mask )
		memset( v->has_rgb + start, 1, count );
	if ( shown & bg_mask )
	{
		draw_background( ppu, start, count );
		if ( !ppu->sprite_hit_found && (ppu->st.w2001 & 0x10) )
			check_sprite_hit( ppu, start, count );
	}
	else if ( mode & bg_mask )
	{
		int const color = SLOT( 0, 0 );
		int i, x;
		for ( i = 0; i < count; i++ )
		{
			memset( ppu->scanline_pixels + i * ppu->scanline_row_bytes, color, nes_ppu_image_width );
			for ( x = 0; x < nes_ppu_image_width; x++ )
				v->rgb [start + i] [x] = (uint16_t) RGB( 0, 0 );
		}
		memset( v->covered [start], 0, (size_t) count * sizeof v->covered [0] );
	}
	if ( shown & sprites_mask )
		draw_sprites( ppu, start, count );
	ppu->scanline_pixels = NULL;
}
