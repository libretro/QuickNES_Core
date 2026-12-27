/* PPU-side recording for HD pack rendering.
 *
 * QuickNES draws the background, and later the sprites, of as many
 * scanlines as it can at a time. Before it does, HDNes_RecordLines goes
 * through the same lines with the same PPU state and writes down what
 * they are made of:
 *
 *  1. for the background, the 33 tiles of each line (pattern, attribute
 *     palette, row) and the fine x scroll. A pixel x then maps back to
 *     tile (x + fine_x) >> 3. The colour of each pixel is recorded too,
 *     marked with 0x40 where the background is transparent.
 *
 *  2. for the sprites, those of each line (pattern, row, attributes), and
 *     for each pixel references to the ones covering it.
 *
 * Nothing in the PPU changes, so the console runs just as without a pack. */

#include <stdlib.h>
#include <string.h>

#include "../nes_emu/Nes_Core.h"

#include "hdpack.h"
#include "hdpack_data.h"

#define HD_ATR_VFLIP   0x80
#define HD_ATR_HFLIP   0x40
#define HD_ATR_SPBACK  0x20

static hd_line *hd_lines_alloc(void)
{
   return (hd_line*)malloc((HD_SCREEN_HEIGHT + 1) * sizeof(hd_line));
}

int hd_ppu_init(void)
{
   if (!hd_screen.lines && !(hd_screen.lines = hd_lines_alloc()))
      return 0;
   HDNes_BlankFrame();
   hd_screen.frame_number = 0;
   return 1;
}

void hd_ppu_free(void)
{
   free(hd_screen.lines);
   hd_screen.lines = NULL;
}

void HDNes_BlankFrame(void)
{
   int i, j;
   if (!hd_screen.lines)
      return;
   memset(hd_screen.lines, 0, (HD_SCREEN_HEIGHT + 1) * sizeof(hd_line));
   for (i = 0; i <= HD_SCREEN_HEIGHT; i++)
   {
      hd_line *l  = &hd_screen.lines[i];
      l->bg_start = HD_SCREEN_WIDTH;
      memset(l->color, 0x40, sizeof(l->color));
      for (j = 0; j < HD_BG_FETCH_SLOTS; j++)
         l->bg[j].key.tile_index = HD_NO_TILE;
   }
   memset(hd_screen.line_tmp_vram_addr, 0,
         sizeof(hd_screen.line_tmp_vram_addr));
   memset(hd_screen.line_x_scroll, 0, sizeof(hd_screen.line_x_scroll));
   memset(hd_screen.line_grayscale, 0, sizeof(hd_screen.line_grayscale));
   memset(hd_screen.line_emphasis, 0, sizeof(hd_screen.line_emphasis));
}

/* The palette as Mesen puts it in a tile key: colours 1 to 3, and what
 * colour 0 shows on top. */
static uint32_t hd_palette_key(const uint8_t *palette, unsigned base,
      uint32_t top)
{
   return (uint32_t)(palette[base + 3] & 0x3F) |
         ((uint32_t)(palette[base + 2] & 0x3F) << 8) |
         ((uint32_t)(palette[base + 1] & 0x3F) << 16) |
         (hd.version >= 100 ? top << 24 : 0);
}

/* The key's tile, at `offset` into the CHR. With CHR RAM the data tells
 * tiles apart, and the index is only for information. On a board with
 * both, tiles in RAM get indices past those of the ROM, which no pack
 * has, and are drawn as they are. */
static void hd_record_tile(const nes_ppu_t *ppu, hd_tile_key *key,
      ptrdiff_t offset)
{
   if (hd.is_chr_ram_game)
   {
      key->is_chr_ram = 1;
      memcpy(key->tile_data, ppu->chr_data + offset, 16);
   }
   key->tile_index = (int32_t)(offset >> 4);
}

static void hd_record_background(nes_ppu_t *ppu, int line, int addr)
{
   const uint8_t *palette = ppu->st.palette;
   const int w2001        = ppu->st.w2001;
   const int fine_y       = addr >> 12 & 7;
   const int bg_bank      = (ppu->st.w2000 & 0x10) ? 0x100 : 0;
   const uint8_t backdrop = palette[0] & 0x3F;
   hd_line *l             = &hd_screen.lines[line];
   const uint8_t *nametable;
   uint32_t keys[4];
   int split_first = 0, split_last = 0, split_row = 0; /* columns the MMC5 has tiles for */
   int slot, x;

   hd_screen.line_tmp_vram_addr[line] = (uint16_t)(ppu->st.vram_temp & 0x7FFF);
   hd_screen.line_x_scroll[line]      = (uint8_t)(ppu->st.pixel_x & 7);
   hd_screen.line_grayscale[line]     = (uint8_t)(w2001 & 0x01);
   hd_screen.line_emphasis[line]      = (uint8_t)(w2001 >> 5);

   l->sprite_count = 0;
   l->backdrop     = backdrop;
   memset(l->ref_count, 0, sizeof(l->ref_count));
   memset(l->bg_replaced, 0, sizeof(l->bg_replaced));
   memset(l->group_x, ppu->st.pixel_x & 7, sizeof(l->group_x));

   if (!(w2001 & 0x08))
   {
      /* the PPU shows the palette entry that its address is at */
      if ((ppu->st.vram_addr & 0x3F00) == 0x3F00)
         l->backdrop = palette[NES_PPU_MAP_PALETTE(ppu->st.vram_addr)] & 0x3F;
      l->bg_start = HD_SCREEN_WIDTH;
      memset(l->color, 0x40 | l->backdrop, sizeof(l->color));
      return;
   }
   l->bg_start = (w2001 & 0x02) ? 0 : 8;

   for (x = 0; x < 4; x++)
      keys[x] = hd_palette_key(palette, (unsigned)x << 2, backdrop);

   if (ppu->split_nametable)
   {
      const int column = ppu->split_mode & 0x1F;
      split_row        = nes_ppu_split_row(ppu, line);
      split_first      = (ppu->split_mode & 0x40) ? column : 0;
      split_last       = (ppu->split_mode & 0x40) ? 33 : column;
   }

   nametable = nes_ppu_get_nametable(ppu, addr);
   for (slot = 0; slot < 33; slot++)
   {
      hd_tile_rec *f     = &l->bg[slot];
      const int name     = addr & 0x3FF;
      const uint8_t *row;
      ptrdiff_t offset;
      int attrib;

      if (slot >= split_first && slot < split_last)
      {
         const int at = split_row << 5 | (slot & 31);
         attrib = ppu->split_nametable[0x3C0 | (at >> 4 & 0x38) | (at >> 2 & 7)]
               >> ((at >> 4 & 4) | (at & 2)) & 3;
         offset = ppu->split_chr + ppu->split_nametable[at] * 16;
      }
      else if (ppu->exgrafix_exram)
      {
         const int exbyte = ppu->exgrafix_exram[name];
         attrib = exbyte >> 6 & 3;
         offset = ((((int32_t)(exbyte & 0x3F) << 12) + ppu->exgrafix_chr_base)
               + nametable[name] * 16) & ppu->exgrafix_chr_mask;
      }
      else
      {
         attrib = nametable[0x3C0 | (name >> 4 & 0x38) | (name >> 2 & 7)]
               >> ((name >> 4 & 4) | (name & 2)) & 3;
         NES_PPU_MAP_CHR_ADDR(ppu, (nametable[name] + bg_bank) * 16, offset)
      }

      f->offset_y       = (uint8_t)fine_y;
      f->palette_offset = (uint8_t)(attrib << 2);
      hd_record_tile(ppu, &f->key, offset);
      f->key.palette_colors = keys[attrib];

      row = ppu->chr_data + offset + fine_y;
      for (x = 0; x < 8; x++)
      {
         const int at    = slot * 8 + x - ppu->st.pixel_x;
         const int color = (row[0] >> (7 - x) & 1) | (row[8] >> (7 - x) & 1) << 1;
         if (at >= 0 && at < HD_SCREEN_WIDTH)
            l->color[at] = (uint8_t)((color && at >= l->bg_start) ?
                  palette[(attrib << 2) + color] & 0x3F : 0x40 | backdrop);
      }

      if ((addr & 0x1F) == 0x1F)
      {
         addr     ^= 0x41F;
         nametable = nes_ppu_get_nametable(ppu, addr);
      }
      else
         addr++;
   }
}

/* Reference sprite `n` from the pixels it covers. */
static void hd_reference_sprite(hd_line *l, int line, int n, int start)
{
   const hd_tile_rec *s = &l->sprites[n];
   int x   = s->x < start ? start : s->x;
   int end = s->x + 8 > HD_SCREEN_WIDTH ? HD_SCREEN_WIDTH : s->x + 8;

   if (s->key.tile_index < 0)
      return;
   for (; x < end; x++)
   {
      int shift = x - s->x;
      int bit   = s->hmirror ? shift : 7 - shift;
      hd_sprite_ref *r;
      if (l->ref_count[x] == HD_MAX_SPRITES_PIXEL)
         continue;
      r           = &l->refs[x][l->ref_count[x]++];
      r->addition = 0;
      r->line     = (uint8_t)line;
      r->rec      = (uint8_t)n;
      r->offset_x = (uint8_t)shift;
      r->flags    = (uint8_t)(((s->ca0 >> bit) & 1) |
            (((s->ca1 >> bit) & 1) << 1));
   }
}

static void hd_record_sprites(nes_ppu_t *ppu, int line)
{
   const uint8_t *palette = ppu->st.palette;
   const int height       = nes_ppu_sprite_height(ppu);
   hd_line *l             = &hd_screen.lines[line];
   int i, n = 0;

   if (!(ppu->st.w2001 & 0x10))
      return;

   for (i = 0; i < 0x100 && n < ppu->sprite_limit &&
         n < HD_MAX_LINE_SPRITES; i += 4)
   {
      const uint8_t *sprite = &ppu->spr_ram[i];
      const int atr = sprite[2];
      int row       = line - 1 - sprite[0];
      hd_tile_rec *s;
      ptrdiff_t offset;
      int tile, c;

      if (row < 0 || row >= height)
         continue;
      if (atr & HD_ATR_VFLIP)
         row = height - 1 - row;

      tile = sprite[1];
      if (height == 16)
         tile = (tile & 1) * 0x100 + (tile & 0xFE) + (row >> 3);
      else if (ppu->st.w2000 & 0x08)
         tile += 0x100;
      NES_PPU_MAP_CHR_ADDR(ppu, tile * 16, offset)
      row &= 7;

      s = &l->sprites[n];
      s->x              = sprite[3];
      s->offset_y       = (uint8_t)row;
      s->hmirror        = (atr & HD_ATR_HFLIP) ? 1 : 0;
      s->vmirror        = (atr & HD_ATR_VFLIP) ? 1 : 0;
      s->bg_priority    = (atr & HD_ATR_SPBACK) ? 1 : 0;
      s->palette_offset = (uint8_t)(0x10 + ((atr & 3) << 2));
      s->ca0            = ppu->chr_data[offset + row];
      s->ca1            = ppu->chr_data[offset + row + 8];
      hd_record_tile(ppu, &s->key, offset);
      s->key.palette_colors = hd_palette_key(palette, s->palette_offset, 0xFF);
      for (c = 1; c < 4; c++)
         s->colors[c] = palette[s->palette_offset + c] & 0x3F;

      hd_reference_sprite(l, line, n, (ppu->st.w2001 & 0x04) ? 0 : 8);
      l->sprite_count = (uint8_t)++n;
   }
}

void HDNes_RecordLines(struct nes_ppu *ppu, int start, int count, int sprites)
{
   /* looking up tiles switches the banks of an MMC2 or MMC4 */
   const uint8_t latch0 = ppu->mmc24_latched[0];
   const uint8_t latch1 = ppu->mmc24_latched[1];
   const int swap = NES_PPU_NEEDS_OTHER_SET(ppu, sprites);
   int addr = ppu->st.vram_addr & 0x7FFF;
   int line;

   if (swap)
      nes_ppu_swap_sets(ppu);
   for (line = start; line < start + count && line < HD_SCREEN_HEIGHT; line++)
   {
      if (sprites)
      {
         hd_record_sprites(ppu, line);
         continue;
      }

      hd_record_background(ppu, line, addr);

      /* on to the next line */
      addr = (addr & ~0x41F) | (ppu->st.vram_temp & 0x41F);
      addr += 0x1000;
      if (addr & 0x8000)
      {
         int y = (addr + 0x20) & 0x3E0;
         addr &= 0x7FFF & ~0x3E0;
         if (y == 30 * 0x20)
            y = 0x800;
         addr ^= y;
      }
   }

   if (swap)
      nes_ppu_swap_sets(ppu);
   ppu->mmc24_latched[0] = latch0;
   ppu->mmc24_latched[1] = latch1;
}

/* ---- watched memory --------------------------------------------------- */

/* What memory holds at a CPU address, as Mesen's DebugRead sees it. A
 * watch must not change the machine, so a register is never read: many
 * advance an address, acknowledge an IRQ or shift out a bit. */
static uint8_t hd_debug_cpu_read(nes_core_t *core, unsigned addr)
{
   addr &= 0xFFFF;
   if (addr < 0x2000)
      return core->cpu.low_mem[addr & 0x7FF];
   if (addr < 0x4020)
      return 0;
   if (addr >= 0x8000)
      return *nes_cpu_get_code(&core->cpu, addr);
   if (addr >= 0x6000)
   {
      if (addr < core->sram_readable)
         return core->sram[addr & (nes_core_sram_size - 1)];
      if (addr < core->lrom_readable)
         return *nes_cpu_get_code(&core->cpu, addr);
   }
   else if (addr >= 0x5C00 && nes_cart_mapper_code(core->cart) == 5)
      return core->ppu.nt_ram[0x800 | (addr & 0x3FF)];
   return (uint8_t)(addr >> 8);
}

static uint8_t hd_debug_ppu_read(const nes_ppu_t *ppu, unsigned addr)
{
   addr &= 0x3FFF;
   if (addr >= 0x3F00)
      return ppu->st.palette[NES_PPU_MAP_PALETTE(addr)] & 0x3F;
   if (addr >= 0x2000)
      return ppu->nt_reads[addr >> 10 & 7][addr & 0x3FF];
   return ppu->chr_data[ppu->chr_pages[addr / nes_ppu_chr_page_size]
         + (ptrdiff_t)addr];
}

void HDNes_FrameEnd(struct nes_core *core)
{
   uint32_t i;
   if (!hdnes_active)
      return;
   hd_screen.frame_number++;
   for (i = 0; i < hd.watch_count; i++)
   {
      uint32_t addr = hd.watch_addrs[i];
      if (addr & HD_PPU_MEM_MARKER)
         hd_screen.watch_values[i] = hd_debug_ppu_read(&core->ppu, addr);
      else
         hd_screen.watch_values[i] = hd_debug_cpu_read(core, addr);
   }
}
