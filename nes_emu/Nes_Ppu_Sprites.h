/* Sprite drawing, included by Nes_Ppu_Rendering.c once with CLIPPED 0 and
once with CLIPPED 1. Draws 'visible' rows of 'sprite', starting 'skip' rows
into it. */

{
	int sprite_2 = sprite [2];
	
	/* pixels */
	ptrdiff_t next_row = ppu->scanline_row_bytes;
	uint8_t* out = ppu->scanline_pixels + sprite [3] +
			(top_minus_one + skip - begin_minus_one) * next_row;
	ppu_cache_t const* lines;
	
	int dir = 1;
	uint8_t* scanlines = ppu->sprite_scanlines + 1 + top_minus_one + skip;
	
	/* attributes */
	uint32_t const offset = (sprite_2 & 3) * 0x04040404 + (ppu->palette_offset + 0x10101010);
	
	uint32_t const mask    = 0x03030303;
	uint32_t const maskgen = 0x80808080;
	
	{
		uint8_t const* tiles = (sprite_2 & 0x40) ? ppu->flipped_tiles : ppu->tile_cache;
		ptrdiff_t tile_offset;
		int tile;
		SPRITE_TILE_INDEX( ppu, sprite, tile )
		NES_PPU_MAP_CHR_ADDR( ppu, tile * nes_ppu_bytes_per_tile, tile_offset )
		lines = (ppu_cache_t const*) (tiles + tile_offset);
	}
	
	if ( sprite_2 & 0x80 )
	{
		/* vertical flip */
		out -= next_row;
		out += visible * next_row;
		next_row = -next_row;
		dir = -1;
		scanlines += visible - 1;
		#if CLIPPED
			skip = sprite_height - skip - visible;
		#endif
	}
	
	#define DRAW_PAIR( shift ) {                    \
		int sprite_count = *scanlines;              \
		uint32_t out0, out1;                        \
		CALC_FOUR( retro_unaligned32( out     ), (line >> (shift + 4)), out0 ) \
		CALC_FOUR( retro_unaligned32( out + 4 ), (line >> shift), out1 )       \
		if ( sprite_count < max_sprites ) {         \
			retro_unaligned32( out     ) = out0;    \
			retro_unaligned32( out + 4 ) = out1;    \
		}                                           \
		if ( CLIPPED ) visible--;                   \
		out += next_row;                            \
		*scanlines = (uint8_t) (sprite_count + 1);  \
		scanlines += dir;                           \
		if ( CLIPPED && !visible ) break;           \
	}
	
	if ( !(sprite_2 & 0x20) )
	{
		/* front */
		uint32_t const maskgen2 = 0x7f7f7f7f;
		
		#define CALC_FOUR( in, line, out )                          \
			{                                                       \
				uint32_t bg = in;                                   \
				uint32_t sp = line & mask;                          \
				uint32_t bgm = maskgen2 + ((bg >> 4) & mask);       \
				uint32_t spm = (maskgen - sp) & maskgen2;           \
				uint32_t m = (bgm & spm) >> 2;                      \
				out = (bg & ~m) | ((sp + offset) & m);              \
			}
		
		#if CLIPPED
			uint32_t line;
			lines += skip >> 1;
			line = *lines++;
			if ( skip & 1 )
				goto front_skip;
			
			for ( ;; )
			{
				DRAW_PAIR( 0 )
			front_skip:
				DRAW_PAIR( 2 )
				line = *lines++;
			}
		#else
			int n;
			for ( n = visible >> 1; n--; )
			{
				uint32_t line = *lines++;
				DRAW_PAIR( 0 )
				DRAW_PAIR( 2 )
			}
		#endif
		
		#undef CALC_FOUR
	}
	else
	{
		/* behind */
		uint32_t const omask = 0x20202020;
		uint32_t const bg_or = 0xc3c3c3c3;
		
		#define CALC_FOUR( in, line, out )                      \
			{                                                   \
				uint32_t bg = in;                               \
				uint32_t sp = line & mask;                      \
				uint32_t bgm = maskgen - (bg & mask);           \
				uint32_t spm = maskgen - sp;                    \
				out = (bg & (bgm | bg_or)) | (spm & omask) |    \
						(((offset & spm) + sp) & ~(bgm >> 2));  \
			}
		
		#if CLIPPED
			uint32_t line;
			lines += skip >> 1;
			line = *lines++;
			if ( skip & 1 )
				goto back_skip;
			
			for ( ;; )
			{
				DRAW_PAIR( 0 )
			back_skip:
				DRAW_PAIR( 2 )
				line = *lines++;
			}
		#else
			int n;
			for ( n = visible >> 1; n--; )
			{
				uint32_t line = *lines++;
				DRAW_PAIR( 0 )
				DRAW_PAIR( 2 )
			}
		#endif
		
		#undef CALC_FOUR
	}
	
	#undef DRAW_PAIR
}
#undef CLIPPED
