/* Internal NES emulator */

/* Nes_Emu 0.7.0 */

#ifndef NES_CORE_H
#define NES_CORE_H

#include "blargg_common.h"
#include "Nes_Apu.h"
#include "Nes_Cpu.h"
#include "Nes_Ppu.h"
#include "Nes_Mapper.h"
#include "Nes_Cart.h"
#include "Nes_Vt.h"
#include "Nes_Vt369.h"

enum { nes_core_sram_size = 0x2000 };
enum { nes_core_open_bus_size = 0x4000 };

extern const char nes_unsupported_mapper []; /* returned when cartridge uses unsupported mapper */

enum { nes_core_max_cheats = 128 };
enum { nes_core_patchable_pages = 0x8000 / nes_cpu_page_size };

/* Makes the CPU read 'value' at 'addr'. With 'compare' at 0 or above, only
where the byte there is equal to it. */
typedef struct nes_cheat
{
	unsigned id; /* caller's; several cheats can share one */
	uint16_t addr;
	int16_t compare;
	uint8_t value;
} nes_cheat_t;

/* Where the emulation of a frame is, if it is done in parts */
typedef struct nes_frame_run
{
	int last_result;
	int extra_instructions;
	int done;
	nes_time_t end; /* once it is done */
} nes_frame_run_t;

typedef struct nes_core
{
	nes_cpu_t cpu; /* must be first; the CPU reaches the rest through it */
	
	/* Timing */
	nes_time_t ppu_2002_time;
	nes_time_t clock_;
	nes_time_t cpu_time_offset;
	
	/* CPU */
	unsigned sram_readable;
	unsigned sram_writable;
	unsigned lrom_readable;
	
	nes_cart_t const* cart;
	
	uint32_t error_count;
	int sram_present;
	int joypad_read_count;
	uint32_t current_joypad [2];
	uint8_t port_lines [2]; /* what $4016 and $4017 have besides the pads */
	uint8_t tablet [3];     /* pen: across, down, and bit 7 touches, bit 6 pressed */
	
	/* APU and Joypad */
	joypad_state_t joypad;
	nes_state_t nes;
	
	uint8_t data_reader_mapped [nes_cpu_page_count + 1]; /* extra entry for overflow */
	uint8_t data_writer_mapped [nes_cpu_page_count + 1];
	
	nes_ppu_t ppu;
	nes_apu_t apu;
	nes_mapper_t mapper; /* valid while a cartridge is open */
	
	uint8_t sram [nes_core_sram_size];
	
	/* What the CPU fetches from $4000-$7FFF where nothing is mapped: the
	high byte of the address, which is what is left on the bus */
	uint8_t open_bus [nes_core_open_bus_size];
	
	/* extra byte allows CPU to always read operand of instruction, which
	might go past end of data */
	uint8_t unmapped_page [nes_cpu_page_size + 1];
	
	/* Cheats. One in ROM works by mapping a changed copy of the page it is
	in, so the CPU does nothing for it; one in RAM is written every frame. */
	int cheat_count;
	uint32_t cheat_pages; /* bit n is set if page n + 0x8000 / page size is changed */
	uint8_t const* cheat_source [nes_core_patchable_pages];
	nes_cheat_t cheats [nes_core_max_cheats];
	uint8_t cheat_page [nes_core_patchable_pages] [nes_cpu_page_size + 2];
	
	/* RAM that some mappers have besides the usual 8K. If they have 32K or more,
	it's in place of that, and what a battery keeps. */
	uint8_t extra_ram [0x10000];
	int extra_ram_size; /* how much there is */
	
	/* If set, called for registers that nothing answers to: writes to PPU
	registers that can't be written and below $6000, reads from $4000 to
	$5FFF. A read returns -1 to leave it at what is on the bus. */
	void (*unmapped_write)( nes_addr_t, int data );
	int (*unmapped_read)( nes_addr_t );
	
	/* Light gun. Last, so that nothing moves away from what the CPU and the PPU
	are at all the time. */
	int gun_port; /* 1 or 2 if a light gun is at $4016 or $4017, else 0 */
	int gun_x;    /* where it points, on the screen */
	int gun_y;
	uint8_t gun_light [512]; /* for how many scanlines it sees each color */
	
	nes_mapper_t chips [3]; /* of boards that have several, only one in use at a time */
	
	/* The sound of 594 */
	struct
	{
		blip_buffer_t* output;
		int last_amp;
		blip_synth_t synth;
	} adpcm;
	
	/* For boards that become others */
	struct
	{
		nes_cart_t cart;         /* the part of the cartridge that the chip sees */
		uint8_t state [host_state_size]; /* while one is loaded */
		blip_buffer_t* outputs [host_osc_count];
		blip_eq_t eq;
	} host;
	
	/* The sound chip of a disk system, which some conversions of its games
	have. It takes the place of the functions of the mapper that it needs, and
	calls these. */
	struct
	{
		int present;
		void (*reset_state)( nes_mapper_t* );
		int (*read)( nes_mapper_t*, nes_time_t, nes_addr_t );
		int (*write_intercepted)( nes_mapper_t*, nes_time_t, nes_addr_t, int data );
		void (*end_frame)( nes_mapper_t*, nes_time_t );
		nes_fds_apu_t apu;
	} disk_sound;
	
	/* For consoles on a chip, and boards on which reads do something: their CPU isn't
	the usual one. Last, so that what others use stays where it is. */
	struct
	{
		int present;
		int32_t scrambling;       /* how opcodes are; what the table was made for */
		uint8_t opcodes [0x100];  /* what each is */
		void (*write_ppu)( nes_mapper_t*, nes_addr_t, int data ); /* $2010-$201F, or NULL */
		void (*fetch)( nes_mapper_t*, nes_addr_t ); /* before each opcode, or NULL */
		nes_addr_t bus;           /* address of the last read or write */
		int32_t writes;           /* how many there were, until a mapper takes them */
		nes_vt_video_t video;
		nes_vt369_t* late;        /* what those from the VT09 on have, or NULL */
		int speed;                /* cycles of the CPU in one of the usual ones */
	} vt;
	
	/* The four switches of the board of 105, from bit 0 */
	int contest_switches;
	
	/* The other half of a DualSystem, NULL if this is no part of one */
	struct
	{
		struct nes_core* other;
		int is_second;
		nes_frame_run_t run;
	} dual;
	
	/* What the next two reads of the DMC cost the CPU, 0 for the usual */
	uint8_t sample_dma [2];
} nes_core_t;

/* An EEPROM is there if a board also has the usual 8K */
enum { nes_core_eeprom_size = 0x200 };

/* Most boards with more than 8K have this much, and one all of it */
enum { nes_core_large_ram_size = 0x8000 };

#define nes_core_saves_extra_ram( core ) \
	((core)->extra_ram_size >= nes_core_large_ram_size || (core)->extra_ram_size == nes_core_eeprom_size)

/* Where that is */
#define nes_core_extra_ram( core ) \
	((core)->cart->flash_has_ram ? (core)->cart->flash : (core)->extra_ram)

void nes_core_init( nes_core_t* );
nes_err_t nes_core_open( nes_core_t*, nes_cart_t const* );
void nes_core_reset( nes_core_t*, int full_reset, int erase_battery_ram );
nes_time_t nes_core_emulate_frame( nes_core_t* );

/* Make two into a DualSystem, before they are reset */
void nes_core_join( nes_core_t* first, nes_core_t* second );

/* The same for both halves of a DualSystem; returns the length for the first */
nes_time_t nes_core_emulate_two( nes_core_t* first );

/* During a write by one half: have the other come as far, unless it is there */
void nes_core_catch_up( nes_core_t* );
void nes_core_close( nes_core_t* );

void nes_core_irq_changed( nes_core_t* );

/* Have the CPU lose that many cycles, during a write */
void nes_core_take_cycles( nes_core_t*, int count );

/* Whether the CPU that tells a mapper what it does is to be used, from the next
instruction on */
void nes_core_use_other_cpu( nes_core_t*, int use );
void nes_core_event_changed( nes_core_t* );

/* How many times faster than usual that CPU is, from the next instruction on */
void nes_core_set_speed( nes_core_t*, int speed );

/* CPU access to I/O registers at 0x4000-0x5FFF */
int nes_core_read_io( nes_core_t*, nes_addr_t );
void nes_core_write_io( nes_core_t*, nes_addr_t, int data );

/* Mapper services */
void nes_core_enable_prg_6000( nes_core_t* );
void nes_core_enable_sram( nes_core_t*, int enabled, int read_only );
void nes_core_add_mapper_intercept( nes_core_t*, nes_addr_t start, unsigned size, int read, int write );

/* Cheats. They stay in force across resets and loaded states. */
void nes_core_add_cheat( nes_core_t*, nes_cheat_t const* );
void nes_core_remove_cheats( nes_core_t*, unsigned id );
void nes_core_clear_cheats( nes_core_t* );

/* Map changed copies of those of 'count' pages from 'first' that have cheats */
void nes_core_patch_pages( nes_core_t*, unsigned first, unsigned count );

/* Save state. Writes the snapshot to 'out' and returns its size; with a NULL
'out' only measures. Returns 0 if 'out_size' is too small. */
size_t nes_core_save_state( nes_core_t*, void* out, size_t out_size );

/* Load a snapshot, read in place from 'in'. */
nes_err_t nes_core_load_state( nes_core_t*, const void* in, size_t size );

/* Whether that would find what it needs */
nes_err_t nes_core_check_state( const void* in, size_t size );

#define nes_core_clock( core ) ((core)->clock_)

#define nes_core_set_ppu_2002_time( core, t ) \
	((void) ((core)->ppu_2002_time = (t) - 1 - (core)->cpu_time_offset))

#endif
