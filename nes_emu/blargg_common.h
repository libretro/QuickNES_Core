/* Common types and helpers shared by the emulator sources. */

#ifndef BLARGG_COMMON_H
#define BLARGG_COMMON_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdint.h>

#include <retro_inline.h>

#if '\n'!=0x0A || ' '!=0x20 || '0'!=0x30 || 'A'!=0x41 || 'a'!=0x61
	#error "ASCII character set required"
#endif

#if UINT_MAX < 0xFFFFFFFF
	#error "int must be at least 32 bits"
#endif

/* Compile-time check; a false condition gives the typedef a negative size. */
#define NES_STATIC_ASSERT( name, expr ) typedef char name [(expr) ? 1 : -1]

typedef int32_t  nes_time_t; /* CPU clock cycle count */
typedef unsigned nes_addr_t; /* 16-bit address */

/* Functions that can fail return NULL on success or a static error string. */
typedef const char* nes_err_t;

/* Put before a function whose loops take much of the time: starts it on a cache
line. Otherwise its speed changes by a few percent whenever code before it
grows or shrinks. */
#if defined (__GNUC__)
	#define NES_ALIGN_HOT __attribute__ ((aligned (64)))
#else
	#define NES_ALIGN_HOT
#endif

#define NES_MIN( a, b ) ((a) < (b) ? (a) : (b))
#define NES_MAX( a, b ) ((a) > (b) ? (a) : (b))

/* A time later than any event inside a frame */
#define NES_TIME_NEVER ((nes_time_t) 0x40000000)

#endif
