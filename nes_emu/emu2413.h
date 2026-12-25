#ifndef EMU2413_H
#define EMU2413_H

#include <stdint.h>
#include <retro_inline.h>

typedef signed int     e_int;
typedef unsigned int   e_uint;
typedef int8_t         e_int8;
typedef uint8_t        e_uint8;
typedef int16_t        e_int16;
typedef uint16_t       e_uint16;
typedef int32_t        e_int32;
typedef uint32_t       e_uint32;

/* Size of Sintable ( 8 -- 18 can be used. 9 recommended.)*/
#define PG_BITS 9
#define PG_WIDTH (1<<PG_BITS)

/* Phase increment counter */
#define DP_BITS 18
#define DP_WIDTH (1<<DP_BITS)
#define DP_BASE_BITS (DP_BITS - PG_BITS)

/* Dynamic range (Accuracy of sin table): 48 dB over 1<<DB_BITS steps */
#define DB_BITS 8
#define DB_MUTE (1<<DB_BITS)

/* Dynamic range of envelope: 0.375 dB per step */
#define EG_BITS 7
#define EG_MUTE (1<<EG_BITS)

/* Dynamic range of total level: 0.75 dB per step */
#define TL_BITS 6
#define TL_MUTE (1<<TL_BITS)

/* Dynamic range of sustine level: 3 dB per step */
#define SL_BITS 4
#define SL_MUTE (1<<SL_BITS)

/* Bits for Pitch and Amp modulator */
#define PM_PG_BITS 8
#define PM_PG_WIDTH (1<<PM_PG_BITS)
#define PM_DP_BITS 16
#define PM_DP_WIDTH (1<<PM_DP_BITS)
#define AM_PG_BITS 8
#define AM_PG_WIDTH (1<<AM_PG_BITS)
#define AM_DP_BITS 16
#define AM_DP_WIDTH (1<<AM_DP_BITS)

enum {OPLL_VRC7_TONE=0} ;

/* voice data */
typedef struct {
  e_uint32 TL,FB,EG,ML,AR,DR,SL,RR,KR,KL,AM,PM,WF ;
} OPLL_PATCH ;

/* slot */
typedef struct {

  OPLL_PATCH patch;

  e_int32 type ;          /* 0 : modulator 1 : carrier */

  /* OUTPUT */
  e_int32 feedback ;
  e_int32 output[2] ;   /* Output value of slot */

  /* for Phase Generator (PG) */
  const e_uint16 *sintbl ;    /* Wavetable */
  e_uint32 phase ;      /* Phase */
  e_uint32 dphase ;     /* Phase increment amount */
  e_uint32 pgout ;      /* output */

  /* for Envelope Generator (EG) */
  e_int32 fnum ;          /* F-Number */
  e_int32 block ;         /* Block */
  e_int32 volume ;        /* Current volume */
  e_int32 sustine ;       /* Sustine 1 = ON, 0 = OFF */
  e_uint32 tll ;	      /* Total Level + Key scale level*/
  e_uint32 rks ;        /* Key scale offset (Rks) */
  e_int32 eg_mode ;       /* Current state */
  e_uint32 eg_phase ;   /* Phase */
  e_uint32 eg_dphase ;  /* Phase increment amount */
  e_uint32 egout ;      /* output */

} OPLL_SLOT ;

/* Mask */
#define OPLL_MASK_CH(x) (1<<(x))

/* opll. The wave, LFO, level and rate tables are fixed at the NES clock
 * and are read in place from emu2413_tables.h. */
typedef struct {

  e_uint32 adr ;
  e_int32 out ;

  /* Register */
  e_uint8 LowFreq[6];
  e_uint8 HiFreq[6];
  e_uint8 InstVol[6];

  e_uint8 CustInst[8];

  e_int32 slot_on_flag[6 * 2] ;

  /* Pitch Modulator */
  e_uint32 pm_phase ;
  e_int32 lfo_pm ;

  /* Amp Modulator */
  e_int32 am_phase ;
  e_int32 lfo_am ;

  /* Channel Data */
  e_int32 patch_number[6];
  e_int32 key_status[6] ;

  /* Slot */
  OPLL_SLOT slot[6 * 2] ;

  e_uint32 mask ;

  /* Input clock */
  e_uint32 clk;

} OPLL ;

typedef struct {
	e_int32 feedback;
	e_int32 output[2];
	e_uint32 phase;
	e_uint32 pgout;
	e_int32 eg_mode;
	e_uint32 eg_phase;
	e_uint32 eg_dphase;
	e_uint32 egout;
} OPLL_SLOT_STATE;

typedef struct {
	e_uint32 pm_phase;
	e_int32 am_phase;
	OPLL_SLOT_STATE slot[6 * 2];
} OPLL_STATE;

/* Set up an instance in caller-provided storage */
void OPLL_init(OPLL *, e_uint32 clk) ;

/* Setup */
void OPLL_reset(OPLL *) ;

/* Port/Register access */
void OPLL_writeIO(OPLL *, e_uint32 reg, e_uint32 val) ;
void OPLL_writeReg(OPLL *, e_uint32 reg, e_uint32 val) ;

/* Synthsize */
e_int16 OPLL_calc(OPLL *) ;
/* or */
void OPLL_run(OPLL *) ;
e_uint32 OPLL_calcCh(OPLL *, e_uint32 ch) ;

/* Misc */
void OPLL_forceRefresh(OPLL *) ;

/* Channel Mask */
e_uint32 OPLL_setMask(OPLL *, e_uint32 mask) ;
e_uint32 OPLL_toggleMask(OPLL *, e_uint32 mask) ;

/* State */
int OPLL_serialize_size(void);
void OPLL_serialize(const OPLL * opll, OPLL_STATE* state);
void OPLL_deserialize(OPLL * opll, const OPLL_STATE* state);

#endif
