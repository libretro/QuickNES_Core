/* NES data file block formats */

/* Nes_Emu 0.7.0 */

#ifndef NES_DATA_H
#define NES_DATA_H

#include "blargg_common.h"
#include "apu_state.h"

/* Block tags, as stored big-endian in a file */
#define NES_TAG( a, b, c, d ) \
	(((uint32_t) (a) << 24) | ((uint32_t) (b) << 16) | ((uint32_t) (c) << 8) | (uint32_t) (d))

/* Binary format of save state blocks. All multi-byte values are stored in
little-endian. */

#define NES_STATE_FILE_TAG NES_TAG('N','E','S','S')

/* Name of cartridge file in 8-bit characters (UTF-8 preferred) with ".nes"
etc *removed*, no NUL termination. */
#define NES_CART_NAME_TAG NES_TAG('r','o','m','n')

/* CRC-32 of cartridge's PRG and CHR data combined */
#define NES_CART_CHECKSUM_TAG NES_TAG('c','s','u','m')

#define NES_GROUP_BEGIN_SIZE 0xffffffffu /* group block has this size */
#define NES_GROUP_END_TAG NES_TAG('g','e','n','d') /* group end block has this tag */

typedef struct nes_block
{
	uint32_t tag; /* ** stored in big-endian */
	uint32_t size;
} nes_block_t;

NES_STATIC_ASSERT( nes_block_size_check, sizeof (nes_block_t) == 8 );

#define NES_STATE_TAG NES_TAG('T','I','M','E')

typedef struct nes_state
{
	uint16_t timestamp; /* CPU clocks * 15, or * 16 if pal is 1 */
	uint8_t pal;
	uint8_t unused [1];
	uint32_t frame_count; /* number of frames emulated since power-up */
} nes_state_t;

NES_STATIC_ASSERT( nes_state_size_check, sizeof (nes_state_t) == 8 );

#define JOYPAD_STATE_TAG NES_TAG('C','T','R','L')

typedef struct joypad_state
{
	uint32_t joypad_latches [2]; /* joypad 1 & 2 shift registers */
	uint8_t w4016;             /* strobe */
	uint8_t vs_chip [2];       /* of nes_vs_read() */
	uint8_t gun_trigger;       /* bit 7 is set while it's held, below it the frames it has to go */
} joypad_state_t;

NES_STATIC_ASSERT( joypad_state_size_check, sizeof (joypad_state_t) == 12 );

/* Largest mapper state block. This only bounds the in-memory mapper state;
it doesn't affect the file format at all. */
#define NES_MAX_MAPPER_STATE_SIZE 512

#define NES_MAPPER_STATE_TAG NES_TAG('M','A','P','R')
#define NES_LOW_RAM_TAG      NES_TAG('L','R','A','M')
#define NES_SPR_RAM_TAG      NES_TAG('S','P','R','T')
#define NES_NAMETABLE_TAG    NES_TAG('N','T','A','B')
#define NES_CHR_RAM_TAG      NES_TAG('C','H','R','R')
#define NES_SRAM_TAG         NES_TAG('S','R','A','M')
#define NES_FLASH_TAG        NES_TAG('F','L','S','H')
#define NES_EXTRA_RAM_TAG    NES_TAG('X','R','A','M')
#define NES_DISK_SOUND_TAG   NES_TAG('F','D','S','A')
#define NES_LATE_CHIP_TAG    NES_TAG('V','T','3','6')

#define CPU_STATE_TAG NES_TAG('C','P','U','R')

typedef struct cpu_state
{
	uint16_t pc;
	uint8_t s;
	uint8_t p;
	uint8_t a;
	uint8_t x;
	uint8_t y;
	uint8_t unused [1];
} cpu_state_t;

NES_STATIC_ASSERT( cpu_state_size_check, sizeof (cpu_state_t) == 8 );

#define PPU_STATE_TAG NES_TAG('P','P','U','R')

typedef struct ppu_state
{
	uint8_t w2000;                 /* control */
	uint8_t w2001;                 /* control */
	uint8_t r2002;                 /* status */
	uint8_t w2003;                 /* sprite ram addr */
	uint8_t r2007;                 /* vram read buffer */
	uint8_t second_write;          /* next write to $2005/$2006 is second since last $2002 read */
	uint16_t vram_addr;  /* loopy_v */
	uint16_t vram_temp;  /* loopy_t */
	uint8_t pixel_x;               /* fine-scroll (0-7) */
	uint8_t unused;
	uint8_t palette [0x20];        /* entries $10, $14, $18, $1c should be ignored */
	uint16_t decay_low;
	uint16_t decay_high;
	uint8_t open_bus;
	uint8_t unused2[3];
} ppu_state_t;

NES_STATIC_ASSERT( ppu_state_size_check, sizeof (ppu_state_t) == 20 + 0x20 );

#define APU_STATE_TAG NES_TAG('A','P','U','R')

typedef struct mmc1_state
{
	uint8_t regs [4]; /* current registers (5 bits each) */
	uint8_t bit;      /* number of bits in buffer (0 to 4) */
	uint8_t buf;      /* currently buffered bits (new bits added to bottom) */
} mmc1_state_t;

NES_STATIC_ASSERT( mmc1_state_size_check, sizeof (mmc1_state_t) == 6 );

typedef struct mmc3_state
{
	uint8_t banks [8]; /* last writes to $8001 indexed by (mode & 7) */
	uint8_t mode;      /* $8000 */
	uint8_t mirror;    /* $a000 */
	uint8_t sram_mode; /* $a001 */
	uint8_t irq_ctr;   /* internal counter */
	uint8_t irq_latch; /* $c000 */
	uint8_t irq_enabled;/* last write was to 0) $e000, 1) $e001 */
	uint8_t irq_flag;
} mmc3_state_t;

NES_STATIC_ASSERT( mmc3_state_size_check, sizeof (mmc3_state_t) == 15 );

#endif
