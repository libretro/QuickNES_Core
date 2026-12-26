/* Background tile row drawing, included by Nes_Ppu_Rendering.c once per
combination of CLIPPED and BG_EXGRAFIX, BG_ONE_PLANE or BG_NAMETABLE_CHR. Draws 'count' tiles
from 'nametable' starting at 'addr', then 'count2' tiles from 'nametable2'. */

#ifdef BG_ONE_PLANE
/* pixels are 3 where the plane has a 1 */
#define BG_LINE( line ) (((line) >> plane & 0x55555555) * 3)
#else
#define BG_LINE( line ) (line)
#endif

for ( ;; )
{
#ifdef BG_NAMETABLE_CHR
	/* the second pattern table has the 4K of the second page */
	bg_bank = (nametable == ppu->nt_ram && !(ppu->st.w2000 & 0x10)) ? 0 : 0x100;
#endif
	while ( count-- )
	{
#ifdef BG_EXGRAFIX
		/* MMC5 extended-attribute mode: the per-tile ExRAM byte supplies both
		the 4 KiB CHR bank and the 2-bit palette for this background tile. */
		int const exbyte = ppu->exgrafix_exram [addr & 0x3ff];
		uint32_t const offset = (exbyte >> 6 & 3) * attrib_factor + palette_offset;
		ptrdiff_t const tile_offset =
				((((int32_t) (exbyte & 0x3f) << 12) + ppu->exgrafix_chr_base) +
				nametable [addr] * nes_ppu_bytes_per_tile) & ppu->exgrafix_chr_mask;
#else
		int const attrib = attr_table [addr >> 2 & 0x07] >> ((addr >> 4 & 4) | (addr & 2));
		uint32_t const offset = (attrib & 3) * attrib_factor + palette_offset;
		ptrdiff_t tile_offset;
#endif
		ppu_cache_t const* lines;
#ifdef BG_ONE_PLANE
		int plane;
#endif
		uint8_t* p = pixels;
		
#ifndef BG_EXGRAFIX
		NES_PPU_MAP_CHR_ADDR( ppu, (nametable [addr] + bg_bank) * nes_ppu_bytes_per_tile, tile_offset )
#endif
		lines = (ppu_cache_t const*) (ppu->tile_cache + tile_offset);
#ifdef BG_ONE_PLANE
		plane = addr & 1;
#endif
		addr++;
		pixels += 8; /* next tile */
		
#if !CLIPPED
		{
			/* optimal case: no clipping */
			int n;
			for ( n = 4; n--; )
			{
				uint32_t line = BG_LINE( *lines++ );
				retro_unaligned32( p     ) = (line >> 4 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line      & mask) + offset;
				p += row_bytes;
				retro_unaligned32( p     ) = (line >> 6 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line >> 2 & mask) + offset;
				p += row_bytes;
			}
		}
#else
		{
			int n;
			lines += fine_y >> 1;
			
			if ( fine_y & 1 )
			{
				uint32_t line = BG_LINE( *lines++ );
				retro_unaligned32( p     ) = (line >> 6 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line >> 2 & mask) + offset;
				p += row_bytes;
			}
			
			for ( n = height >> 1; n--; )
			{
				uint32_t line = BG_LINE( *lines++ );
				retro_unaligned32( p     ) = (line >> 4 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line      & mask) + offset;
				p += row_bytes;
				retro_unaligned32( p     ) = (line >> 6 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line >> 2 & mask) + offset;
				p += row_bytes;
			}
			
			if ( height & 1 )
			{
				uint32_t line = BG_LINE( *lines );
				retro_unaligned32( p     ) = (line >> 4 & mask) + offset;
				retro_unaligned32( p + 4 ) = (line      & mask) + offset;
			}
		}
#endif
	}
	
	count = count2;
	count2 = 0;
	addr -= 32;
	attr_table = attr_table - nametable + nametable2;
	nametable = nametable2;
	if ( !count )
		break;
}

#undef BG_LINE
