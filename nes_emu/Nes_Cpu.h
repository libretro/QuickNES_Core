/* NES 6502 CPU emulator */

/* Nes_Emu 0.7.0 */

#ifndef NES_CPU_H
#define NES_CPU_H

#include "blargg_common.h"

/* Code memory (memory accessed via the program counter) is mapped in pages */
enum { nes_cpu_page_bits = 11 };
enum { nes_cpu_page_count = 0x10000 >> nes_cpu_page_bits };
enum { nes_cpu_page_size = 1 << nes_cpu_page_bits };

/* NES 6502 registers. *Not* kept updated during a call to run(). */
typedef struct nes_cpu_registers
{
	int32_t pc; /* more than 16 bits to allow overflow detection */
	uint8_t a;
	uint8_t x;
	uint8_t y;
	uint8_t status;
	uint8_t sp;
} nes_cpu_registers_t;

/* Reasons that run() returns */
enum
{
	nes_cpu_result_cycles,  /* Requested number of cycles (or more) were executed */
	nes_cpu_result_sei,     /* I flag just set and IRQ time would generate IRQ now */
	nes_cpu_result_cli,     /* I flag just cleared but IRQ should occur *after* next instr */
	nes_cpu_result_brk,     /* that ended with BRK */
	nes_cpu_result_badop    /* unimplemented/illegal instruction */
};

/* If PC exceeds 0xFFFF and encounters page_wrap_opcode, it will be silently wrapped. */
enum { nes_cpu_page_wrap_opcode = 0xF2 };

/* One of the many opcodes that are undefined and stop CPU emulation. */
enum { nes_cpu_bad_opcode = 0xD2 };

enum { nes_cpu_irq_inhibit = 0x04 };

#define nes_cpu_no_loop 0xFFFFFFFFu

typedef struct nes_cpu
{
	/* code_map [i] + address is the byte mapped at that address of page i */
	uint8_t const* code_map [nes_cpu_page_count + 1];
	nes_time_t clock_limit;
	nes_time_t clock_count;
	nes_time_t irq_time;
	nes_time_t end_time;
	uint32_t error_count;
	nes_cpu_registers_t r;
	
	/* The last jump backwards: where to, when, and the registers then.
	loop_pc is nes_cpu_no_loop once anything was written, or read from
	other than memory, since. */
	uint32_t loop_pc;
	uint32_t loop_regs;
	int32_t loop_nz;
	int32_t loop_flags;
	nes_time_t loop_time;
	int32_t loop_polls; /* it reads $2002 */
	
	/* How much from $2000 on isn't just read from code_map. For most it's up to
	$7FFF. Some mappers have to see reads of PRG as data, so for those it's all. */
	uint32_t io_size;
	
	/* low_mem is a full page size so it can be mapped with code_map */
	uint8_t low_mem [nes_cpu_page_size > 0x800 ? nes_cpu_page_size : 0x800];
	
	/* The operand of an instruction at its very end, as crashed games can have */
	uint8_t low_mem_end [8];
	
	/* An instruction from the PPU's registers, but for its first byte */
	uint8_t fetched [4];
} nes_cpu_t;

enum { nes_cpu_io_size = 0x6000 };

/* Clear registers, unmap memory, and map code pages to unmapped_page. */
void nes_cpu_reset( nes_cpu_t*, void const* unmapped_page );

/* Map code memory. Start and size must be multiple of page_size. */
void nes_cpu_map_code( nes_cpu_t*, nes_addr_t start, unsigned size, void const* code );

/* Run until the CPU clock reaches end_time or an interrupt condition needs
the caller; returns one of the nes_cpu_result values. */
NES_ALIGN_HOT int nes_cpu_run( nes_cpu_t*, nes_time_t end_time );

/* The same for consoles on a chip, and boards on which reads do something */
int nes_cpu_run_vt( nes_cpu_t*, nes_time_t end_time );

/* How many bytes an instruction has, and how many cycles it takes at least */
int nes_cpu_opcode_length( int opcode );
int nes_cpu_opcode_cycles( int opcode );

#define nes_cpu_get_code( cpu, addr ) \
	((uint8_t*) (cpu)->code_map [(addr) >> nes_cpu_page_bits] + (addr))

#define nes_cpu_update_clock_limit( cpu ) {\
	nes_time_t t_ = (cpu)->end_time;\
	if ( t_ > (cpu)->irq_time && !((cpu)->r.status & nes_cpu_irq_inhibit) )\
		t_ = (cpu)->irq_time;\
	(cpu)->clock_limit = t_; }

#define nes_cpu_set_end_time( cpu, t ) {\
	(cpu)->end_time = (t);\
	nes_cpu_update_clock_limit( cpu ) }

#define nes_cpu_set_irq_time( cpu, t ) {\
	(cpu)->irq_time = (t);\
	nes_cpu_update_clock_limit( cpu ) }

#define nes_cpu_reduce_limit( cpu, offset ) {\
	(cpu)->clock_limit -= (offset);\
	(cpu)->end_time    -= (offset);\
	(cpu)->irq_time    -= (offset); }

/* Push a byte on the stack */
#define nes_cpu_push_byte( cpu, data ) {\
	int sp_ = (cpu)->r.sp;\
	(cpu)->r.sp = (sp_ - 1) & 0xFF;\
	(cpu)->low_mem [0x100 + sp_] = (uint8_t) (data); }

#endif
