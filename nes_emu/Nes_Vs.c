/* Nintendo Vs. System */

#include "Nes_Vs.h"
#include <string.h>

/* Colors, with three bits each of red, green and blue as octal digits */
static uint16_t const colors [5] [64] = {
	{
		0333, 0014, 0006, 0326, 0403, 0503, 0510, 0420, 0320, 0120, 0031, 0040, 0022, 0000, 0000, 0000,
		0555, 0036, 0027, 0407, 0507, 0704, 0700, 0630, 0430, 0140, 0040, 0053, 0044, 0000, 0000, 0000,
		0777, 0357, 0447, 0637, 0707, 0737, 0740, 0750, 0660, 0360, 0070, 0276, 0077, 0000, 0000, 0000,
		0777, 0567, 0657, 0757, 0747, 0755, 0764, 0772, 0773, 0572, 0473, 0276, 0467, 0000, 0000, 0000
	},
	{
		0755, 0637, 0700, 0447, 0044, 0120, 0222, 0704, 0777, 0333, 0750, 0503, 0403, 0660, 0320, 0777,
		0357, 0653, 0310, 0360, 0467, 0657, 0764, 0027, 0760, 0276, 0000, 0200, 0666, 0444, 0707, 0014,
		0003, 0567, 0757, 0070, 0077, 0022, 0053, 0507, 0000, 0420, 0747, 0510, 0407, 0006, 0740, 0000,
		0000, 0140, 0555, 0031, 0572, 0326, 0770, 0630, 0020, 0036, 0040, 0111, 0773, 0737, 0430, 0473
	},
	{
		0000, 0750, 0430, 0572, 0473, 0737, 0044, 0567, 0700, 0407, 0773, 0747, 0777, 0637, 0467, 0040,
		0020, 0357, 0510, 0666, 0053, 0360, 0200, 0447, 0222, 0707, 0003, 0276, 0657, 0320, 0000, 0326,
		0403, 0764, 0740, 0757, 0036, 0310, 0555, 0006, 0507, 0760, 0333, 0120, 0027, 0000, 0660, 0777,
		0653, 0111, 0070, 0630, 0022, 0014, 0704, 0140, 0000, 0077, 0420, 0770, 0755, 0503, 0031, 0444
	},
	{
		0507, 0737, 0473, 0555, 0040, 0777, 0567, 0120, 0014, 0000, 0764, 0320, 0704, 0666, 0653, 0467,
		0447, 0044, 0503, 0027, 0140, 0430, 0630, 0053, 0333, 0326, 0000, 0006, 0700, 0510, 0747, 0755,
		0637, 0020, 0003, 0770, 0111, 0750, 0740, 0777, 0360, 0403, 0357, 0707, 0036, 0444, 0000, 0310,
		0077, 0200, 0572, 0757, 0420, 0070, 0660, 0222, 0031, 0000, 0657, 0773, 0407, 0276, 0760, 0022
	},
	{
		0430, 0326, 0044, 0660, 0000, 0755, 0014, 0630, 0555, 0310, 0070, 0003, 0764, 0770, 0040, 0572,
		0737, 0200, 0027, 0747, 0000, 0222, 0510, 0740, 0653, 0053, 0447, 0140, 0403, 0000, 0473, 0357,
		0503, 0031, 0420, 0006, 0407, 0507, 0333, 0704, 0022, 0666, 0036, 0020, 0111, 0773, 0444, 0707,
		0757, 0777, 0320, 0700, 0760, 0276, 0777, 0467, 0000, 0750, 0637, 0567, 0360, 0657, 0077, 0120
	}
};

void nes_vs_palette( int ppu, uint8_t* out )
{
	uint16_t const* const in =
			colors [(ppu >= nes_vs_2c04_1 && ppu <= nes_vs_2c04_4) ? ppu - nes_vs_2c03 : 0];
	int i;
	for ( i = 0; i < 64 * 8; i++ )
	{
		int const color = in [i & 0x3F];
		int c;
		for ( c = 0; c < 3; c++ )
		{
			/* emphasis has its color all on, rather than the others darker */
			int const level = (i >> 6 >> c & 1) ? 7 : color >> (6 - c * 3) & 7;
			*out++ = (uint8_t) ((level * 0xFF + 3) / 7);
		}
	}
}

int nes_vs_signature( int ppu, int* bits )
{
	switch ( ppu )
	{
	case nes_vs_2c05_2: *bits = 0x3D; return 0x3F;
	case nes_vs_2c05_3: *bits = 0x1C; return 0x1F;
	case nes_vs_2c05_4: *bits = 0x1B; return 0x1F;
	}
	*bits = 0;
	return 0;
}

int nes_vs_read( int protection, uint8_t* state, unsigned addr )
{
	static uint8_t const answers [2] [32] = {
		{ 0x00, 0x00, 0x00, 0x00, 0xB4, 0x00, 0x00, 0x00,
		  0x00, 0x6F, 0x00, 0x00, 0x00, 0x00, 0x94, 0x00,
		  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
		{ 0xFF, 0xBF, 0xB7, 0x97, 0x97, 0x17, 0x57, 0x4F,
		  0x6F, 0x6B, 0xEB, 0xA9, 0xB1, 0x90, 0x94, 0x14,
		  0x56, 0x4E, 0x6F, 0x6B, 0xEB, 0xA9, 0xB1, 0x90,
		  0xD4, 0x5C, 0x3E, 0x26, 0x87, 0x83, 0x13, 0x00 }
	};
	if ( protection == nes_vs_protected_3 )
	{
		switch ( addr )
		{
		case 0x54FF: return 0x05;
		case 0x5678: return state [1] ? 0x00 : 0x01;
		case 0x578F: return state [1] ? 0xD1 : 0x89;
		case 0x5567:
			state [1] ^= 1;
			return state [1] ? 0x37 : 0x3E;
		}
	}
	else if ( protection )
	{
		if ( addr == 0x5E00 )
			state [0] = 0;
		else if ( addr == 0x5E01 )
			return answers [protection - 1] [state [0]++ & 0x1F];
	}
	return -1;
}

/* MD5, of which the first half is enough to tell games apart */

#define ROL( n, s ) ((n) << (s) | (n) >> (32 - (s)))

static void md5_block( uint32_t* h, uint8_t const* in )
{
	/* sin( n + 1 ) * 2^32 */
	static uint32_t const k [64] = {
		0xD76AA478, 0xE8C7B756, 0x242070DB, 0xC1BDCEEE, 0xF57C0FAF, 0x4787C62A, 0xA8304613, 0xFD469501,
		0x698098D8, 0x8B44F7AF, 0xFFFF5BB1, 0x895CD7BE, 0x6B901122, 0xFD987193, 0xA679438E, 0x49B40821,
		0xF61E2562, 0xC040B340, 0x265E5A51, 0xE9B6C7AA, 0xD62F105D, 0x02441453, 0xD8A1E681, 0xE7D3FBC8,
		0x21E1CDE6, 0xC33707D6, 0xF4D50D87, 0x455A14ED, 0xA9E3E905, 0xFCEFA3F8, 0x676F02D9, 0x8D2A4C8A,
		0xFFFA3942, 0x8771F681, 0x6D9D6122, 0xFDE5380C, 0xA4BEEA44, 0x4BDECFA9, 0xF6BB4B60, 0xBEBFBC70,
		0x289B7EC6, 0xEAA127FA, 0xD4EF3085, 0x04881D05, 0xD9D4D039, 0xE6DB99E5, 0x1FA27CF8, 0xC4AC5665,
		0xF4292244, 0x432AFF97, 0xAB9423A7, 0xFC93A039, 0x655B59C3, 0x8F0CCC92, 0xFFEFF47D, 0x85845DD1,
		0x6FA87E4F, 0xFE2CE6E0, 0xA3014314, 0x4E0811A1, 0xF7537E82, 0xBD3AF235, 0x2AD7D2BB, 0xEB86D391
	};
	static uint8_t const shifts [4] [4] = {
		{ 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 }
	};
	uint32_t w [16];
	uint32_t a = h [0], b = h [1], c = h [2], d = h [3];
	int i;
	for ( i = 0; i < 16; i++, in += 4 )
		w [i] = in [0] | (uint32_t) in [1] << 8 | (uint32_t) in [2] << 16 | (uint32_t) in [3] << 24;
	for ( i = 0; i < 64; i++ )
	{
		uint32_t f, next;
		int g;
		switch ( i >> 4 )
		{
		case 0:  f = (b & c) | (~b & d); g = i;         break;
		case 1:  f = (d & b) | (~d & c); g = i * 5 + 1; break;
		case 2:  f = b ^ c ^ d;          g = i * 3 + 5; break;
		default: f = c ^ (b | ~d);       g = i * 7;     break;
		}
		f += a + k [i] + w [g & 15];
		next = b + ROL( f, shifts [i >> 4] [i & 3] );
		a = d;
		d = c;
		c = b;
		b = next;
	}
	h [0] += a;
	h [1] += b;
	h [2] += c;
	h [3] += d;
}

/* PRG and CHR are whole numbers of blocks */
static void hash_game( uint32_t* out, uint8_t const* prg, int32_t prg_size,
		uint8_t const* chr, int32_t chr_size )
{
	uint32_t h [4];
	uint32_t const size = (uint32_t) (prg_size + chr_size);
	uint8_t last [64];
	int32_t i;
	h [0] = 0x67452301;
	h [1] = 0xEFCDAB89;
	h [2] = 0x98BADCFE;
	h [3] = 0x10325476;
	for ( i = 0; i < prg_size; i += 64 )
		md5_block( h, prg + i );
	for ( i = 0; i < chr_size; i += 64 )
		md5_block( h, chr + i );
	memset( last, 0, sizeof last );
	last [0]  = 0x80;
	last [56] = (uint8_t) (size << 3);
	last [57] = (uint8_t) (size >> 5);
	last [58] = (uint8_t) (size >> 13);
	last [59] = (uint8_t) (size >> 21);
	md5_block( h, last );
	for ( i = 0; i < 2; i++ ) /* as it is printed */
		out [i] = h [i] << 24 | (h [i] << 8 & 0xFF0000) | (h [i] >> 8 & 0xFF00) | h [i] >> 24;
}

/* What iNES headers don't have, by the first 64 bits of the MD5. The same games
as in FCEUmm, some of which it got from MAME. */
static struct
{
	uint32_t high, low;
	uint8_t mapper;
	uint8_t mirroring; /* as in header byte 6 */
	nes_vs_t vs;
} const games [] = {
	{ 0x01567261, 0x8AF06441,  99, 8, { nes_vs_2c04_2, 0, 0, 0x00, 0, 0 } },
	{ 0x160F2373, 0x51C19F1F,  68, 1, { nes_vs_2c04_1, 0, 0, 0x00, 0, 0 } },
	{ 0x1B812321, 0x8F62B1EE,  99, 8, { nes_vs_2c04_4, 0, 1, 0x00, 0, 0 } },
	{ 0x2D396247, 0xCF58F9FA, 206, 0, { nes_vs_2c04_1, nes_vs_protected_3, 0, 0x00, 0, 0 } },
	{ 0x39D8CFA7, 0x88E20B6C,  99, 8, { nes_vs_2c04_4, 0, 0, 0x00, 0, 0 } },
	{ 0x3DCD1401, 0xBCAFDE77,  99, 8, { nes_vs_2c04_3, 0, 0, 0x00, 0, 0 } },
	{ 0x47735D1E, 0x5F1205BB,  99, 8, { nes_vs_2c03, 0, 0, 0x00, 1, 0 } },
	{ 0x4889B5A5, 0x0A623215,   0, 1, { nes_vs_2c04_2, 0, 0, 0x00, 0, 0 } },
	{ 0x50687AE6, 0x3BDAD976, 151, 1, { nes_vs_2c04_1, 0, 1, 0x00, 0, 0 } },
	{ 0x531A5E8E, 0xEA4CE157,  99, 8, { nes_vs_2c03, 0, 0, 0x20, 0, 0 } },
	{ 0x61232560, 0x6E82BC66,  99, 8, { nes_vs_2c04_2, 0, 1, 0x01, 0, 0 } },
	{ 0x66AB1A38, 0x28CC901C,  99, 8, { nes_vs_2c03, 0, 0, 0x01, 0, 0 } },
	{ 0x691D4200, 0xEA42BE45,  99, 8, { nes_vs_2c04_1, 0, 0, 0x00, 0, 0 } },
	{ 0x6A02D345, 0x812938AF,   4, 1, { nes_vs_2c04_1, nes_vs_protected_1, 1, 0x00, 0, 0 } },
	{ 0x6E1EE061, 0x71D8CE3A, 206, 1, { nes_vs_2c04_3, nes_vs_protected_2, 0, 0x00, 0, 0 } },
	{ 0x781B24BE, 0x57EF6785,  99, 8, { nes_vs_2c04_2, 0, 1, 0x01, 0, 0 } },
	{ 0x78D04C1D, 0xD4EC0101,   4, 1, { nes_vs_2c03, 0, 1, 0x20, 0, 0 } },
	{ 0x7EA51C9D, 0x007375F0,  99, 8, { nes_vs_2c04_4, 0, 0, 0x00, 0, 0 } },
	{ 0x8093CBE7, 0x137AC031,  99, 8, { nes_vs_2c04_1, 0, 0, 0x00, 0, 0 } },
	{ 0x8360E134, 0xB316D94C,  99, 8, { nes_vs_2c03, 0, 0, 0x00, 0, 0 } },
	{ 0x8540949D, 0x74C4D0EB,  99, 8, { nes_vs_2c04_1, 0, 0, 0x00, 0, 0 } },
	{ 0x869BB83E, 0x02509747,  99, 8, { nes_vs_2c03, 0, 1, 0x01, 0, 0 } },
	{ 0x87161F8E, 0xE37758D3,  99, 8, { nes_vs_2c05_3, 0, 0, 0x00, 1, 0 } },
	{ 0x92FD6909, 0xC81305B9,   2, 1, { nes_vs_2c04_2, 0, 0, 0x00, 0, 0 } },
	{ 0xA1C694CE, 0x147BC1ED, 206, 1, { nes_vs_2c04_3, nes_vs_protected_2, 0, 0x00, 0, 0 } },
	{ 0xA625AFB3, 0x99811A8A,  99, 8, { nes_vs_2c04_1, 0, 0, 0x00, 0, 0 } },
	{ 0xA6BF132B, 0xA11D0A8C,  99, 8, { nes_vs_2c05_3, 0, 0, 0x00, 1, 0 } },
	{ 0xB26A2C31, 0x474099C0,  99, 8, { nes_vs_2c05_1, 0, 1, 0x00, 0, 0 } },
	{ 0xB4032D69, 0x4E1D2733, 151, 1, { nes_vs_2c04_3, 0, 0, 0x00, 0, 0 } },
	{ 0xB8500780, 0xBF69CE29,  99, 8, { nes_vs_2c05_3, 0, 0, 0x00, 1, 0 } },
	{ 0xC5F49D3D, 0xE7F2E9B8,  99, 8, { nes_vs_2c04_1, 0, 0, 0x01, 0, 0 } },
	{ 0xD21E9995, 0x13435E2A,  99, 8, { nes_vs_2c04_4, 0, 1, 0x00, 0, 0 } },
	{ 0xD4E7A905, 0x8780EDA3,  99, 8, { nes_vs_2c04_3, 0, 1, 0x00, 0, 0 } },
	{ 0xD78B7F0B, 0xB621FB45,  99, 8, { nes_vs_2c04_1, 0, 0, 0x00, 1, 0 } },
	{ 0xE1AF09C4, 0x77DC0081,   1, 0, { nes_vs_2c04_3, 0, 1, 0x00, 0, 0 } },
	{ 0xE6A89F48, 0x73FAC37B,   0, 8, { nes_vs_2c05_2, 0, 0, 0x00, 0, 0 } },
	{ 0xED96436B, 0xD1B5E688,   4, 0, { nes_vs_2c04_1, 0, 0, 0x00, 1, 0 } },
	{ 0xF1DEA36E, 0x6A7B531D,   2, 0, { nes_vs_2c05_4, 0, 0, 0x00, 0, 0 } },
	{ 0xFC182E5A, 0xEFBCE14D,  99, 8, { nes_vs_2c04_4, 0, 0, 0x00, 0, 0 } }
};

void nes_vs_identify( nes_vs_t* vs, uint8_t const* header, unsigned* mapper,
		uint8_t const* prg, int32_t prg_size, uint8_t const* chr, int32_t chr_size )
{
	enum { ppu_types = 16 };
	static uint8_t const types [ppu_types] = {
		nes_vs_2c03,   nes_vs_2c03,   nes_vs_2c04_1, nes_vs_2c04_2,
		nes_vs_2c04_3, nes_vs_2c04_4, nes_vs_2c03,   nes_vs_2c03,
		nes_vs_2c05_1, nes_vs_2c05_2, nes_vs_2c05_3, nes_vs_2c05_4,
		nes_vs_2c03,   nes_vs_2c03,   nes_vs_2c03,   nes_vs_2c03
	};
	int const nes20  = (header [7] & 0x0C) == 0x08;
	int const code   = (*mapper >> 8 & 0xF00) | (*mapper >> 8 & 0xF0) | (*mapper >> 4 & 0x0F);
	int const marked = (*mapper >> 8 & 3) == 1;
	uint32_t hash [2];
	unsigned i;
	
	memset( vs, 0, sizeof *vs );
	if ( !marked && code != 99 && code != 151 )
		return;
	
	hash_game( hash, prg, prg_size, chr, chr_size );
	for ( i = 0; i < sizeof games / sizeof games [0]; i++ )
	{
		if ( games [i].high == hash [0] && games [i].low == hash [1] )
		{
			*vs = games [i].vs;
			if ( !nes20 )
				*mapper = (*mapper & 0x0F06) | (unsigned) (games [i].mapper & 0xF0) << 8 |
						(games [i].mapper & 0x0F) << 4 | games [i].mirroring;
			break;
		}
	}
	
	if ( nes20 && marked )
	{
		vs->ppu        = types [header [13] & 0x0F];
		vs->protection = (header [13] >> 4 <= nes_vs_protected_3) ? header [13] >> 4 : 0;
		if ( (header [15] & 0x3E) == 0x04 )
			vs->reversed = header [15] & 1;
		vs->gun = header [15] == 0x07;
	}
	if ( code == 99 )
	{
		/* no other game has this much */
		if ( prg_size == 0x10000 )
			vs->dual = nes_vs_two_screens;
		if ( nes20 && marked && header [13] >> 4 == 5 )
			vs->dual = nes_vs_two_screens;
		if ( nes20 && marked && header [13] >> 4 == 6 && prg_size > 0x8000 )
			vs->dual = nes_vs_helper;
	}
	/* garbage in old headers can look like the mark */
	if ( !vs->ppu && (code == 99 || code == 151) )
		vs->ppu = nes_vs_2c03;
}
