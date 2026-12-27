/* NES mapper interface */

/* Nes_Emu 0.7.0 */

#ifndef NES_MAPPER_H
#define NES_MAPPER_H

#include "blargg_common.h"
#include "Blip_Buffer.h"
#include "Nes_Cart.h"
#include "nes_data.h"
#include "Nes_Vrc6_Apu.h"
#include "Nes_Fds_Apu.h"
#include "Nes_Fme7_Apu.h"
#include "Nes_Mmc5_Apu.h"
#include "Nes_Namco_Apu.h"
#include "Nes_Vrc7.h"

struct nes_core;

typedef struct nes_mapper nes_mapper_t;

/* Time returned when current mapper state won't ever cause an IRQ */
#define NES_MAPPER_NO_IRQ ((nes_time_t) 0x3FFFFFFF)

/* Mapper-specific state. A mapper lives inside the emulator, so loading a
cartridge allocates nothing. */

typedef struct mmc3_mapper
{
	mmc3_state_t s;
	uint8_t outer [8]; /* registers of multicarts, saved after s by them alone */
	uint8_t chips [17]; /* more of them, saved after those by boards that have any */
	nes_time_t next_time;
	int counter_just_clocked; /* used only for debugging */
	uint8_t resets; /* how many there were; kept over them */
	nes_time_t last_time; /* of a counter that isn't the MMC3's */
	uint8_t old_irq; /* set for the chips that don't interrupt on every reload with 0 */
} mmc3_mapper_t;

/* Boards with several chips, which are in the core */
typedef struct two_chips
{
	uint8_t regs [8];
	uint8_t resets;      /* kept over them */
	uint8_t state [160]; /* where one is put together from those of the chips */
} two_chips_t;

/* Boards that become others, with that in the core */
enum { host_osc_count = 6 };
enum { host_state_size = 40 + sizeof (vrc7_snapshot_t) + 20 }; /* the VRC7 has most to save */

typedef struct host_mapper
{
	uint8_t regs [40];
	uint8_t ram_order [4]; /* kept over a reset, as the RAM is */
	nes_time_t last_time;
} host_mapper_t;

/* 342 */
enum { cool_prg_6000 = 4 };

typedef struct cool_state
{
	uint16_t chr [8];     /* 9 bits */
	uint16_t irq_count;
	uint16_t irq_latch;
	uint16_t irq_dots;    /* of the prescaler of a VRC4 */
	uint8_t  base [2];    /* of PRG, in 16K; the high byte first */
	uint8_t  prg_mask;    /* which bits are those of the base only */
	uint8_t  chr_mask;
	uint8_t  prg [5];     /* the last is for $6000 */
	uint8_t  prg_mode;
	uint8_t  chr_mode;
	uint8_t  logic;
	uint8_t  flags;       /* variants of that */
	uint8_t  mirroring;   /* vertical, horizontal, one page, the other */
	uint8_t  four_screen;
	uint8_t  ram_enabled;
	uint8_t  ram_page;
	uint8_t  prg_at_6000;
	uint8_t  chr_writable;
	uint8_t  locked;
	uint8_t  index;       /* of the register that a write goes to */
	uint8_t  load;        /* bits of an MMC1, or a toggle of others */
	uint8_t  regs [6];
	uint8_t  irq_control;
	uint8_t  irq_pending;
	uint8_t  flash_writable;
	uint8_t  flash_step;  /* how far a command to it has come */
} cool_state_t;

NES_STATIC_ASSERT( cool_state_size_check, sizeof (cool_state_t) == 54 );

typedef struct cool_mapper
{
	mmc3_mapper_t mmc3; /* same place as that of others, for its counter */
	cool_state_t s;
	nes_time_t last_time;
} cool_mapper_t;

/* 256, 270, 408 and 436 */
typedef struct vt_state
{
	uint16_t pcm_addr;
	uint16_t pcm_size;    /* samples left */
	uint16_t pcm_wait;    /* cycles until the next */
	uint16_t serial_pos;  /* bits */
	uint8_t  cpu [0x40];  /* $4100-$413F */
	uint8_t  ppu [0x10];  /* $2010-$201F */
	uint8_t  reg_4169;
	uint8_t  reg_4242;
	uint8_t  pcm_mode;    /* $4030 */
	uint8_t  dma_mode;    /* $4034 */
	uint8_t  pcm_on;      /* 0 or 1 */
	uint8_t  pcm_irq;     /* 0 or 0x80 */
	uint8_t  irq_enabled; /* even if a latch of 0 gives none */
	uint8_t  resets;
	uint8_t  mmc1 [4];
	uint8_t  mmc1_shift;
	uint8_t  mmc1_bits;
	uint8_t  serial_step;
	uint8_t  serial_command;
	uint8_t  serial_out;  /* 0 or 1 */
	uint8_t  vram_planes; /* 1 if $2007 reads the last two of four */
} vt_state_t;

NES_STATIC_ASSERT( vt_state_size_check, sizeof (vt_state_t) == 106 );

typedef struct vt_mapper
{
	mmc3_mapper_t mmc3; /* same place as that of others, for its counter */
	nes_time_t last_time;
	uint8_t resets; /* kept over them */
	vt_state_t s;
	uint8_t palette [0xE0]; /* from $3F20, with more bits of all colors from $3F80 */
	uint8_t cleared [sizeof (mmc3_state_t)]; /* with the state, whose size has these */
} vt_mapper_t;

/* 355: the microcontroller */
typedef struct pic_state
{
	uint16_t pc;
	uint16_t bus;         /* address that it sees */
	uint16_t code;        /* that of the instruction of the CPU */
	uint16_t cycles;      /* since that began; only in a saved state */
	uint16_t stack [2];   /* last one on top */
	uint8_t  regs [0x20];
	uint8_t  w;
	uint8_t  option;
	uint8_t  tris_a;      /* 1 if a pin is an input */
	uint8_t  tris_b;
	uint8_t  prescaler;
	uint8_t  timer_delay;
	uint8_t  wait;        /* instructions that the last one still takes */
	uint8_t  phase;       /* cycles of the CPU since its last instruction */
	uint8_t  length;      /* of the instruction of the CPU */
	uint8_t  unused;
} pic_state_t;

NES_STATIC_ASSERT( pic_state_size_check, sizeof (pic_state_t) == 54 );

typedef struct pic_mapper
{
	pic_state_t s;
	nes_time_t last_time;
} pic_mapper_t;

NES_STATIC_ASSERT( mmc3_outer_check, offsetof (mmc3_mapper_t, outer) == sizeof (mmc3_state_t) );

/* Registered (savestated) MMC5 state. All bytes, so no padding. */
typedef struct mmc5_state
{
	uint8_t prg_mode;         /* $5100 & 3 */
	uint8_t chr_mode;         /* $5101 & 3 */
	uint8_t ram_protect1;     /* $5102 & 3 */
	uint8_t ram_protect2;     /* $5103 & 3 */
	uint8_t exram_mode;       /* $5104 & 3 */
	uint8_t nametable_mode;   /* $5105 */
	uint8_t fill_tile;        /* $5106 */
	uint8_t fill_attr;        /* $5107 & 3 */
	uint8_t prg_banks [5];    /* $5113-$5117 */
	uint8_t chr_banks [12];   /* $5120-$512B */
	uint8_t chr_upper;        /* $5130 & 3 */
	uint8_t mul_a;            /* $5205 */
	uint8_t mul_b;            /* $5206 */
	uint8_t irq_enabled;      /* $5204 */
	uint8_t irq_scanline;     /* $5203 */
	uint8_t chr_banks_hi [12]; /* $5130 & 3 as it was when each bank was written */
	uint8_t second_set;       /* 1 if $5128-$512B were written last */
	uint8_t split_mode;       /* $5200 */
	mmc5_apu_state_t sound_state;
	uint8_t split_scroll;     /* $5201 */
	uint8_t split_bank;       /* $5202 */
} mmc5_state_t;

NES_STATIC_ASSERT( mmc5_state_size_check, sizeof (mmc5_state_t) == 46 + sizeof (mmc5_apu_state_t) );

typedef struct mmc5_mapper
{
	mmc5_state_t s;
	nes_time_t irq_time;
	nes_mmc5_apu_t sound;
} mmc5_mapper_t;

typedef struct mapper015_state
{
	uint8_t prg_bank [4];
	uint8_t mirroring;
} mapper015_state_t;

NES_STATIC_ASSERT( mapper015_state_size_check, sizeof (mapper015_state_t) == 5 );

typedef struct namco106_state
{
	uint8_t regs [16];
	uint16_t irq_ctr;
	uint8_t irq_pending;
	uint8_t unused1 [1];
	namco_state_t sound_state;
} namco106_state_t;

NES_STATIC_ASSERT( namco106_state_size_check, sizeof (namco106_state_t) == 20 + sizeof (namco_state_t) );

typedef struct namco106_mapper
{
	namco106_state_t s;
	nes_time_t last_time;
	nes_namco_apu_t sound;
} namco106_mapper_t;

typedef struct vrc2_state
{
	uint8_t prg_banks [2];
	uint8_t chr_banks [8];
	uint8_t mirroring;
	uint8_t prg_swap;
	uint8_t irq_latch;
	uint8_t irq_control;
	
	/* internal state */
	uint16_t next_time;
	uint8_t irq_pending;
	uint8_t chr_high; /* bit 8 of each of chr_banks */
} vrc2_state_t;

NES_STATIC_ASSERT( vrc2_state_size_check, sizeof (vrc2_state_t) == 18 );

typedef struct vrc2_mapper
{
	vrc2_state_t s;
	uint8_t extra [8]; /* registers of clones and boards, saved after s by them alone */
	unsigned is22, reg1mask, reg2mask;
	uint8_t resets; /* how many there were; kept over them */
	nes_time_t last_time; /* of counters other than the VRC4's */
} vrc2_mapper_t;

NES_STATIC_ASSERT( vrc2_extra_check, offsetof (vrc2_mapper_t, extra) == sizeof (vrc2_state_t) );

/* Multicarts with an MMC1 */
typedef struct mmc1_board
{
	mmc1_state_t s;
	uint8_t outer [8]; /* saved after s */
	uint8_t resets;    /* how many there were; kept over them */
} mmc1_board_t;

NES_STATIC_ASSERT( mmc1_board_check, offsetof (mmc1_board_t, outer) == sizeof (mmc1_state_t) );

typedef struct vrc6_state
{
	/* written registers */
	uint8_t prg_16k_bank;
	/* could move sound regs int and out of vrc6_apu_state_t for state saving,
	allowing them to be stored here */
	uint8_t old_sound_regs [3] [3]; /* to do: eliminate this duplicate */
	uint8_t mirroring;
	uint8_t prg_8k_bank;
	uint8_t chr_banks [8];
	uint8_t irq_reload;
	uint8_t irq_mode;
	
	/* internal state */
	uint16_t next_time;
	uint8_t irq_pending;
	uint8_t unused;
	
	vrc6_apu_state_t sound_state;
} vrc6_state_t;

NES_STATIC_ASSERT( vrc6_state_size_check, sizeof (vrc6_state_t) == 26 + sizeof (vrc6_apu_state_t) );

typedef struct vrc6_mapper
{
	vrc6_state_t s;
	int swap_mask;
	nes_vrc6_apu_t sound;
} vrc6_mapper_t;

typedef struct mapper32_state
{
	uint8_t chr_bank [8];
	uint8_t prg_bank [2];
	uint8_t prg_mode;
	uint8_t mirr;
} mapper32_state_t;

NES_STATIC_ASSERT( mapper32_state_size_check, sizeof (mapper32_state_t) == 12 );

typedef struct tc0190_state
{
	uint8_t preg [2];
	uint8_t creg [6];
	uint8_t mirr;
} tc0190_state_t;

NES_STATIC_ASSERT( tc0190_state_size_check, sizeof (tc0190_state_t) == 9 );

typedef struct fme7_state
{
	/* first 16 bytes in register order */
	uint8_t regs [13];
	uint8_t irq_mode;
	uint16_t irq_count;
	
	uint8_t command;
	uint8_t irq_pending;
	fme7_apu_state_t sound_state; /* only used when saving/restoring state */
} fme7_state_t;

NES_STATIC_ASSERT( fme7_state_size_check, sizeof (fme7_state_t) == 18 + sizeof (fme7_apu_state_t) );

typedef struct fme7_mapper
{
	fme7_state_t s;
	nes_time_t last_time;
	nes_fme7_apu_t sound;
} fme7_mapper_t;

typedef struct vrc3_state
{
	uint8_t  irq_enable; /* 0 or 1 */
	uint8_t  irq_awk;    /* 0 or 1 */
	uint16_t irq_latch;
	uint16_t irq_counter;
	uint8_t  irq_pending;
	uint8_t  irq_mode;   /* 0 or 1 */
	uint16_t next_time;
	uint8_t  prg_bank;
	uint8_t  unused;
} vrc3_state_t;

NES_STATIC_ASSERT( vrc3_state_size_check, sizeof (vrc3_state_t) == 12 );

typedef struct vrc1_state
{
	uint8_t prg_banks [3];
	uint8_t chr_banks [2];
	uint8_t chr_banks_hi [2];
	uint8_t mirroring;
} vrc1_state_t;

NES_STATIC_ASSERT( vrc1_state_size_check, sizeof (vrc1_state_t) == 8 );

typedef struct vrc7_state
{
	/* written registers */
	uint8_t mirroring;
	uint8_t prg_banks [3];
	uint8_t chr_banks [8];
	uint8_t irq_reload;
	uint8_t irq_mode;
	
	/* internal state */
	uint16_t next_time;
	uint8_t irq_pending;
	uint8_t unused;
	
	vrc7_snapshot_t sound_state;
} vrc7_state_t;

NES_STATIC_ASSERT( vrc7_state_size_check, sizeof (vrc7_state_t) == 20 + sizeof (vrc7_snapshot_t) );

typedef struct vrc7_mapper
{
	vrc7_state_t s;
	nes_vrc7_t sound;
} vrc7_mapper_t;

typedef struct namco_34x3_state
{
	uint8_t bank [8];
	uint8_t mirr;
	uint8_t mode;
} namco_34x3_state_t;

NES_STATIC_ASSERT( namco_34x3_state_size_check, sizeof (namco_34x3_state_t) == 10 );

typedef struct unrom512_state
{
	uint8_t bank;
	uint8_t flash_step; /* how far a flash command has come */
} unrom512_state_t;

NES_STATIC_ASSERT( unrom512_state_size_check, sizeof (unrom512_state_t) == 2 );

typedef struct action53_state
{
	uint8_t select; /* $5000 & 0x81: the register that writes go to */
	uint8_t chr;    /* register $00 */
	uint8_t inner;  /* $01 */
	uint8_t mode;   /* $80; bit 0 also follows bit 4 of the first two */
	uint8_t outer;  /* $81 */
} action53_state_t;

NES_STATIC_ASSERT( action53_state_size_check, sizeof (action53_state_t) == 5 );

typedef struct eeprom_state
{
	uint8_t mode;
	uint8_t bits;    /* how many of the current byte were clocked */
	uint8_t shift;
	uint8_t address;
	uint8_t scl;     /* the lines as last written, 0 or 1 */
	uint8_t sda;
	uint8_t out;     /* what the chip puts on sda, 0 or 1 */
	uint8_t unused;
} eeprom_state_t;

typedef struct bandai_state
{
	uint16_t irq_latch;
	uint16_t irq_count;
	uint8_t chr [8];
	uint8_t prg;
	uint8_t mirroring;
	uint8_t control;     /* $800D */
	uint8_t irq_enabled; /* 0 or 1 */
	uint8_t irq_pending; /* 0 or 1 */
	uint8_t unused;
	eeprom_state_t eeprom;
} bandai_state_t;

NES_STATIC_ASSERT( bandai_state_size_check, sizeof (bandai_state_t) == 26 );

typedef struct bandai_mapper
{
	bandai_state_t s;
	nes_time_t last_time;
} bandai_mapper_t;

typedef struct rambo1_state
{
	uint8_t banks [16];
	uint8_t select;      /* $8000 */
	uint8_t mirroring;   /* $A000 */
	uint8_t irq_latch;
	uint8_t irq_count;
	uint8_t irq_mode;    /* 0: clocked by scanlines, 1: by the CPU */
	uint8_t irq_reload;  /* 0 or 1 */
	uint8_t irq_enabled; /* 0 or 1 */
	uint8_t irq_pending; /* 0 or 1 */
} rambo1_state_t;

NES_STATIC_ASSERT( rambo1_state_size_check, sizeof (rambo1_state_t) == 24 );

typedef struct rambo1_mapper
{
	rambo1_state_t s;
	int32_t next_scanline; /* in PPU clocks */
	nes_time_t last_time;  /* latest clock by the CPU */
	nes_time_t irq_time;   /* when the pending interrupt starts */
} rambo1_mapper_t;

typedef struct x1017_state
{
	uint8_t chr [6];
	uint8_t control; /* $7EF6 */
	uint8_t prg [3];
} x1017_state_t;

NES_STATIC_ASSERT( x1017_state_size_check, sizeof (x1017_state_t) == 10 );

/* Boards with a counter and little else */
typedef struct timer_state
{
	uint32_t irq_remain;  /* until the next interrupt */
	uint16_t irq_latch;
	uint8_t  irq_enabled;
	uint8_t  irq_pending;
	uint8_t  regs [20];
} timer_state_t;

NES_STATIC_ASSERT( timer_state_size_check, sizeof (timer_state_t) == 28 );

typedef struct timer_mapper
{
	timer_state_t s;
	nes_time_t last_time;
	uint8_t resets;      /* kept over a reset */
} timer_mapper_t;

/* J.Y. Company's ASIC */
typedef struct jy_state
{
	uint16_t chr [8];
	uint16_t nt [4];
	uint8_t  mode [4];
	uint8_t  prg [4];
	uint8_t  factors [2];
	uint8_t  sum;
	uint8_t  test;
	uint8_t  irq_control;
	uint8_t  irq_enabled;
	uint8_t  irq_prescaler;
	uint8_t  irq_counter;
	uint8_t  irq_xor;
	uint8_t  irq_pending;
} jy_state_t;

NES_STATIC_ASSERT( jy_state_size_check, sizeof (jy_state_t) == 42 );

typedef struct jy_mapper
{
	jy_state_t s;
	uint8_t pads; /* kept over a reset */
	nes_time_t last_time;
} jy_mapper_t;

typedef struct h3001_state
{
	uint16_t irq_latch;
	uint16_t irq_count;
	uint8_t prg [2];
	uint8_t chr [8];
	uint8_t layout;      /* $9000 */
	uint8_t mirroring;   /* $9001 */
	uint8_t irq_enabled; /* 0 or 1 */
	uint8_t irq_pending; /* 0 or 1 */
} h3001_state_t;

NES_STATIC_ASSERT( h3001_state_size_check, sizeof (h3001_state_t) == 18 );

typedef struct h3001_mapper
{
	h3001_state_t s;
	nes_time_t last_time;
} h3001_mapper_t;

typedef struct sunsoft3_state
{
	uint16_t irq_count;
	uint8_t chr [4];
	uint8_t prg;
	uint8_t mirroring;
	uint8_t toggle;      /* 1 if $C800 takes the low byte next */
	uint8_t irq_enabled; /* 0 or 1 */
	uint8_t irq_pending; /* 0 or 1 */
	uint8_t unused;
} sunsoft3_state_t;

NES_STATIC_ASSERT( sunsoft3_state_size_check, sizeof (sunsoft3_state_t) == 12 );

typedef struct sunsoft3_mapper
{
	sunsoft3_state_t s;
	nes_time_t last_time;
} sunsoft3_mapper_t;

typedef struct ss88006_state
{
	uint16_t irq_latch;
	uint16_t irq_count;
	uint8_t prg [3];
	uint8_t chr [8];
	uint8_t ram;         /* $9002 & 3 */
	uint8_t mirroring;   /* $F002 & 3 */
	uint8_t irq_control; /* $F001 & 15 */
	uint8_t irq_pending; /* 0 or 1 */
	uint8_t unused;
} ss88006_state_t;

NES_STATIC_ASSERT( ss88006_state_size_check, sizeof (ss88006_state_t) == 20 );

typedef struct ss88006_mapper
{
	ss88006_state_t s;
	nes_time_t last_time;
} ss88006_mapper_t;

typedef struct namco340_state
{
	uint8_t chr [8];
	uint8_t prg [3];       /* bits 6 and 7 of the first are the mirroring */
	uint8_t mirroring_set; /* 1 once it has been written */
} namco340_state_t;

NES_STATIC_ASSERT( namco340_state_size_check, sizeof (namco340_state_t) == 12 );

typedef struct m156_state
{
	uint8_t prg_bank;
	uint8_t chr_banks [8];
} m156_state_t;

NES_STATIC_ASSERT( m156_state_size_check, sizeof (m156_state_t) == 9 );

typedef struct taito_x1005_state
{
	uint8_t preg [3];
	uint8_t creg [6];
	uint8_t nametable [2];
} taito_x1005_state_t;

NES_STATIC_ASSERT( taito_x1005_state_size_check, sizeof (taito_x1005_state_t) == 11 );

typedef struct mapper244_state
{
	uint8_t preg;
	uint8_t creg;
} mapper244_state_t;

NES_STATIC_ASSERT( mapper244_state_size_check, sizeof (mapper244_state_t) == 2 );

typedef struct microwire_state
{
	uint8_t mode;
	uint8_t bits;        /* how many of the current part were clocked */
	uint8_t command [2]; /* low byte, high byte */
	uint8_t data;
	uint8_t clock;       /* as last written, 0 or 1 */
	uint8_t out;         /* 0 or 1 */
	uint8_t enabled;     /* whether it can be written, 0 or 1 */
} microwire_state_t;

typedef struct m164_state
{
	uint8_t regs [8];
	uint8_t prg [2];     /* 16K banks */
	microwire_state_t eeprom;
} m164_state_t;

NES_STATIC_ASSERT( m164_state_size_check, sizeof (m164_state_t) == 18 );

typedef struct m096_state
{
	uint8_t bank;
	uint8_t quarter;     /* of the nametable */
	uint8_t bits [3];    /* of the tablet, the high ones first */
	uint8_t next;        /* how many of them were asked for */
	uint8_t control;     /* $4016 */
} m096_state_t;

NES_STATIC_ASSERT( m096_state_size_check, sizeof (m096_state_t) == 7 );

/* Super Magic Card, a copier */
typedef struct smc_state
{
	uint16_t irq_count;
	uint16_t disk_count;   /* in PPU clocks */
	uint8_t  irq_enabled;
	uint8_t  irq_pending;
	uint8_t  disk_control; /* $4025 */
	uint8_t  mode;         /* $42FC-$42FF: data bits 4 to 7, address bits 0 and 1 */
	uint8_t  prg_mode;     /* $43FC-$43FF: the same */
	uint8_t  chr_mode;     /* $4500 */
	uint8_t  latch;        /* $8000-$FFFF */
	uint8_t  chr_locked;
	uint8_t  prg [4];
	uint8_t  chr [12];     /* the last four are for nametables */
} smc_state_t;

NES_STATIC_ASSERT( smc_state_size_check, sizeof (smc_state_t) == 28 );

typedef struct smc_mapper
{
	smc_state_t s;
	nes_time_t last_time;
} smc_mapper_t;

/* A latch, and what else some boards with one have */
typedef struct latch_board_state
{
	uint8_t addr [2];    /* low byte, high byte */
	uint8_t data;
	uint8_t resets;      /* how many there were, for boards that count them */
	uint8_t regs [4];
	eeprom_state_t eeprom;
} latch_board_state_t;

NES_STATIC_ASSERT( latch_board_state_size_check, sizeof (latch_board_state_t) == 16 );

typedef struct latch_board
{
	latch_board_state_t s;
	uint8_t resets;      /* kept over a reset */
} latch_board_t;

typedef struct m178_state
{
	uint8_t regs [4];
	uint8_t read_pads;   /* 0 or 1 */
	uint8_t step;        /* of the ADPCM decoder */
	uint8_t level [2];   /* low byte, high byte */
} m178_state_t;

NES_STATIC_ASSERT( m178_state_size_check, sizeof (m178_state_t) == 8 );

typedef struct m178_mapper
{
	m178_state_t s;
	uint8_t pads;        /* kept over a reset */
	nes_time_t busy_until;
} m178_mapper_t;

struct nes_mapper
{
	/* Operations. Any left NULL take the default behaviour described. */
	
	/* Called by reset before apply_mapping is called. */
	void (*reset_state)( nes_mapper_t* );
	
	/* Apply current mapping state to hardware. Called after reading mapper
	state from a snapshot. */
	void (*apply_mapping)( nes_mapper_t* );
	
	/* Write to memory at 0x8000 and above. Default ignores the write. */
	void (*write)( nes_mapper_t*, nes_time_t, nes_addr_t, int data );
	
	/* Read from intercepted memory; a negative result passes the read on. PRG
	takes WATCH_PRG as well, in apply_mapping.
	Default passes every read on. */
	int (*read)( nes_mapper_t*, nes_time_t, nes_addr_t );
	
	/* Write to intercepted memory below 0x8000 (returns false if mapper
	didn't handle write). Default handles none. */
	int (*write_intercepted)( nes_mapper_t*, nes_time_t, nes_addr_t, int data );
	
	/* Time next IRQ will occur at. Default is NES_MAPPER_NO_IRQ. */
	nes_time_t (*next_irq)( nes_mapper_t*, nes_time_t present );
	
	/* Run mapper until given time */
	void (*run_until)( nes_mapper_t*, nes_time_t );
	
	/* End video frame of given length */
	void (*end_frame)( nes_mapper_t*, nes_time_t length );
	
	/* Called when bit 12 of PPU's VRAM address changes from 0 to 1 due to
	$2006 and $2007 accesses (but not due to PPU scanline rendering). */
	void (*a12_clocked)( nes_mapper_t* );
	
	/* Set sound buffer for channel to output to, or NULL to silence channel. */
	void (*set_channel_buf)( nes_mapper_t*, int index, blip_buffer_t* );
	
	/* Set treble equalization */
	void (*set_treble)( nes_mapper_t*, blip_eq_t const* );
	
	/* Write the state_size bytes of the snapshot to out. Default writes the
	registered state. */
	void (*save_state)( nes_mapper_t*, uint8_t* out );
	
	/* Read state from snapshot. Default reads data into registered state,
	then calls apply_mapping. */
	void (*read_state)( nes_mapper_t*, const void* data, unsigned size );
	
	/* Called last when a snapshot is loaded. */
	void (*state_loaded)( nes_mapper_t* );
	
	struct nes_core* emu;
	nes_cart_t const* cart;
	
	/* State data automatically saved and loaded, cleared to zero by reset.
	The binary layout must be suitable for use in a file. */
	void* state;
	unsigned state_size;
	
	int channel_count; /* number of sound channels */
	int full_reset;    /* how the last reset was; for boards that count the others */
	nes_addr_t start;  /* where a reset starts, if not at what $FFFC has, else 0 */
	
	union
	{
		uint64_t align;
		uint8_t bank;
		uint8_t regs [16];
		int32_t reg32;
		struct { uint8_t game_sel, last_game; } m060;
		mmc1_state_t mmc1;
		mmc1_board_t mmc1_board;
		mmc3_mapper_t mmc3;
		mmc5_mapper_t mmc5;
		two_chips_t two;
		host_mapper_t host;
		cool_mapper_t cool;
		vt_mapper_t vt;
		pic_mapper_t pic;
		mapper015_state_t m015;
		m164_state_t m164;
		m178_mapper_t m178;
		latch_board_t latch_board;
		smc_mapper_t smc;
		m096_state_t m096;
		namco106_mapper_t namco106;
		vrc2_mapper_t vrc2;
		vrc6_mapper_t vrc6;
		mapper32_state_t m032;
		tc0190_state_t tc0190;
		fme7_mapper_t fme7;
		vrc3_state_t vrc3;
		vrc1_state_t vrc1;
		vrc7_mapper_t vrc7;
		namco_34x3_state_t namco_34x3;
		unrom512_state_t unrom512;
		action53_state_t action53;
		bandai_mapper_t bandai;
		rambo1_mapper_t rambo1;
		x1017_state_t x1017;
		h3001_mapper_t h3001;
		timer_mapper_t timer;
		jy_mapper_t jy;
		sunsoft3_mapper_t sunsoft3;
		ss88006_mapper_t ss88006;
		namco340_state_t namco340;
		m156_state_t m156;
		taito_x1005_state_t x1005;
		mapper244_state_t m244;
	} u;
};

/* Set up mapper appropriate for cartridge. Returns false if it uses
unsupported mapper. */
int nes_mapper_create( nes_mapper_t*, nes_cart_t const*, struct nes_core* );

/* Reset mapper to power-up state. */
void nes_mapper_reset( nes_mapper_t*, int full_reset );

/* Resets mapper, loads state, then applies it */
void nes_mapper_load_state( nes_mapper_t*, const void* data, unsigned size );

/* Bank sizes for mapping: 1 << bank_Xk = X * 1024 */
enum
{
	bank_1k  = 10,
	bank_2k  = 11,
	bank_4k  = 12,
	bank_8k  = 13,
	bank_16k = 14,
	bank_32k = 15
};

/* Index of last PRG/CHR bank. Last_bank selects last bank, last_bank - 1
selects next-to-last bank, etc. */
enum { last_bank = -1 };

/* Put a card with a barcode in the reader of a game that has one. It takes 13 or
8 digits, or one less, and then adds the check digit. Returns 0 if there is no
reader or it's not such a code. */
int nes_mapper_scan_barcode( nes_mapper_t*, char const* digits );

#endif
