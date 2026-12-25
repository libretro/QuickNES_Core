/* 64-bit FNV-1a style fingerprint kept as two 32-bit halves, so the verify
 * tools need no 64-bit integer type. Compact and order-sensitive. The seed is
 * the one the recorded reference values were taken with
 * (1469598103934665603). */
#ifndef FNV64_H
#define FNV64_H

#include <stddef.h>

typedef struct fnv64 { unsigned long hi, lo; } fnv64_t;

static void fnv64_init( fnv64_t* h )
{
	h->hi = 0x14650fb0UL;
	h->lo = 0x739d0383UL;
}

static void fnv64_add( fnv64_t* h, const void* p, size_t n )
{
	const unsigned char* b = (const unsigned char*) p;
	size_t i;
	for ( i = 0; i < n; i++ )
	{
		/* multiply by the prime 2^40 + 0x1b3, modulo 2^64 */
		unsigned long lo = (h->lo ^ b [i]) & 0xffffffffUL;
		unsigned long hi = h->hi;
		unsigned long l0 = (lo & 0xffff) * 0x1b3;
		unsigned long l1 = (lo >> 16) * 0x1b3 + (l0 >> 16);
		h->lo = ((l1 & 0xffff) << 16 | (l0 & 0xffff)) & 0xffffffffUL;
		h->hi = (hi * 0x1b3 + (l1 >> 16) + (lo << 8)) & 0xffffffffUL;
	}
}

#endif
