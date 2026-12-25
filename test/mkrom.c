/* Generates a synthetic iNES image for any mapper number.  Every 8K PRG
 * bank carries the same position-independent program (so execution
 * survives any bank switch) plus a bank-specific signature the program
 * reads back; every 1K CHR page has its own pattern.  The program pokes
 * pseudo-random values at the whole $4100-$FFFF register space, the PPU
 * and the APU each frame, so the mapper's banking, mirroring, IRQ and
 * sound paths all end up in the video and audio output.
 *
 * usage: mkrom <out.nes> <mapper> [chr 8K banks] [flags6 low nibble] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char bank[0x2000];
static unsigned      pc;

static void b(unsigned v)          { bank[pc++ & 0x1FFF] = (unsigned char)v; }
static void b2(unsigned o, unsigned v) { b(o); b(v); }
static void b3(unsigned o, unsigned a) { b(o); b(a & 0xFF); b(a >> 8); }
#define JSR(a)    b3(0x20, a)
#define STA_ABS(a) b3(0x8D, a)
#define LDA_IMM(v) b2(0xA9, v)

int main(int argc, char **argv)
{
   FILE *f;
   unsigned char hdr[16];
   unsigned char chr[0x400];
   unsigned mapper, chr_banks, flags, i, j;
   unsigned rnd, nmi, irq, reset, l;
   unsigned prg_banks = 16; /* 16K units */

   if (argc < 3)
      return 2;
   mapper    = (unsigned)atoi(argv[2]);
   chr_banks = argc > 3 ? (unsigned)atoi(argv[3]) : 32;
   flags     = argc > 4 ? (unsigned)atoi(argv[4]) : 0;

   memset(bank, 0xEA, sizeof(bank));
   pc = 0xE100;

   /* rnd: 16-bit LFSR in $00/$01, result in A */
   rnd = pc;
   b2(0xA5, 0x00); b2(0x05, 0x01); b2(0xD0, 4);
   LDA_IMM(0xA5); b2(0x85, 0x00);
   b2(0x46, 0x01); b2(0x66, 0x00); b2(0x90, 6);
   b2(0xA5, 0x01); b2(0x49, 0xB4); b2(0x85, 0x01);
   b2(0xA5, 0x00); b2(0x45, 0x01); b(0x60);

   nmi = pc;
   b(0x48); b(0x8A); b(0x48); b(0x98); b(0x48);
   b2(0xE6, 0x10);
   LDA_IMM(0x02); STA_ABS(0x4014);
   LDA_IMM(0x3F); STA_ABS(0x2006);
   JSR(rnd); b2(0x29, 0x1F); STA_ABS(0x2006);
   JSR(rnd); STA_ABS(0x2007);
   for (i = 0; i < 3; i++)
   {
      JSR(rnd); b2(0x29, 0x0F); b2(0x09, 0x20); STA_ABS(0x2006);
      JSR(rnd); STA_ABS(0x2006);
      JSR(rnd); STA_ABS(0x2007);
   }
   JSR(rnd); b2(0x29, 0x1F); STA_ABS(0x2006);
   JSR(rnd); STA_ABS(0x2006);
   JSR(rnd); STA_ABS(0x2007);
   b3(0xAD, 0x2007); b2(0x45, 0x00); b2(0x85, 0x00);
   JSR(rnd); b(0xAA); b3(0xFE, 0x0200);
   LDA_IMM(1); STA_ABS(0x4016); LDA_IMM(0); STA_ABS(0x4016);
   b2(0xA2, 8);
   l = pc;
   b3(0xAD, 0x4016); b(0x4A); b2(0x26, 0x11); b(0xCA);
   b2(0xD0, (l - (pc + 2)) & 0xFF);
   b2(0xA5, 0x11); b2(0x45, 0x00); b2(0x85, 0x00);
   JSR(rnd); b2(0x29, 0x23); b2(0x09, 0x90); STA_ABS(0x2000);
   JSR(rnd); STA_ABS(0x2005);
   JSR(rnd); STA_ABS(0x2005);
   JSR(rnd); b2(0x29, 0xE1); b2(0x09, 0x1E); STA_ABS(0x2001);
   b(0x68); b(0xA8); b(0x68); b(0xAA); b(0x68); b(0x40);

   irq = pc;
   b(0x48); b(0x8A); b(0x48);
   b3(0xAD, 0x4015);
   b2(0xE6, 0x12);
   JSR(rnd); STA_ABS(0x2005); STA_ABS(0x2005);
   b(0xBA); b3(0xBD, 0x0103); b2(0x09, 0x04); b3(0x9D, 0x0103);
   b(0x68); b(0xAA); b(0x68); b(0x40);

   reset = pc;
   b(0x78); b(0xD8); b2(0xA2, 0xFF); b(0x9A);
   b3(0x2C, 0x2002);
   l = pc; b3(0x2C, 0x2002); b2(0x10, (l - (pc + 2)) & 0xFF);
   l = pc; b3(0x2C, 0x2002); b2(0x10, (l - (pc + 2)) & 0xFF);
   LDA_IMM(0xA5); b2(0x85, 0x00);
   LDA_IMM(0x3C + (mapper & 0xFF)); b2(0x85, 0x01);
   LDA_IMM(0x3F); STA_ABS(0x2006); LDA_IMM(0x00); STA_ABS(0x2006);
   b2(0xA2, 0x20);
   l = pc; JSR(rnd); STA_ABS(0x2007); b(0xCA);
   b2(0xD0, (l - (pc + 2)) & 0xFF);
   LDA_IMM(0x20); STA_ABS(0x2006); LDA_IMM(0x00); STA_ABS(0x2006);
   b2(0xA0, 16); b2(0xA2, 0);
   l = pc; JSR(rnd); STA_ABS(0x2007); b(0xCA);
   b2(0xD0, (l - (pc + 2)) & 0xFF);
   b(0x88); b2(0xD0, (l - (pc + 2)) & 0xFF);
   b2(0xA2, 0);
   l = pc; JSR(rnd); b3(0x9D, 0x0200); b(0xCA);
   b2(0xD0, (l - (pc + 2)) & 0xFF);
   LDA_IMM(0x1F); STA_ABS(0x4015);
   LDA_IMM(0x00); STA_ABS(0x4017);
   LDA_IMM(0x90); STA_ABS(0x2000);
   LDA_IMM(0x1E); STA_ABS(0x2001);

   /* main loop */
   {
      unsigned main_l = pc, mp, ok, w;
      b(0x58);
      b2(0xA2, 6);
      mp = pc;
      JSR(rnd); b2(0x85, 0x02);
      JSR(rnd); b2(0x09, 0x40); b2(0xC9, 0x40); b2(0xD0, 2);
      LDA_IMM(0x41);
      ok = pc; (void)ok;
      b2(0x85, 0x03);
      JSR(rnd); b2(0xA0, 0); b2(0x91, 0x02);
      b2(0xB1, 0x02); b2(0x45, 0x00); b2(0x85, 0x00);
      b3(0xAD, 0x8000); b3(0x4D, 0xA001); b3(0x4D, 0xC002);
      b3(0x4D, 0x6003); b2(0x45, 0x00); b2(0x85, 0x00);
      b(0xCA);
      b2(0xD0, (mp - (pc + 2)) & 0xFF);
      JSR(rnd); b2(0x29, 0x1F); b(0xAA);
      JSR(rnd); b3(0x9D, 0x4000);
      b2(0xA5, 0x10);
      w = pc;
      b2(0xC5, 0x10); b2(0xF0, (w - (pc + 2)) & 0xFF);
      b3(0x4C, main_l);
   }

   if (pc > 0xFFF0)
      return 3;

   bank[0x1FFA] = nmi & 0xFF;   bank[0x1FFB] = nmi >> 8;
   bank[0x1FFC] = reset & 0xFF; bank[0x1FFD] = reset >> 8;
   bank[0x1FFE] = irq & 0xFF;   bank[0x1FFF] = irq >> 8;

   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = (unsigned char)prg_banks;
   hdr[5] = (unsigned char)chr_banks;
   hdr[6] = (unsigned char)(((mapper & 0x0F) << 4) | (flags & 0x0F));
   hdr[7] = (unsigned char)(mapper & 0xF0);

   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, 16, f);
   for (i = 0; i < prg_banks * 2; i++)
   {
      for (j = 0; j < 0x100; j++)
         bank[j] = (unsigned char)(i * 37 + j * 11 + (i ^ j));
      fwrite(bank, 1, sizeof(bank), f);
   }
   for (i = 0; i < chr_banks * 8; i++)
   {
      for (j = 0; j < 0x400; j++)
         chr[j] = (unsigned char)((i * 0x9D + j * (i | 1)) ^ (j >> 3) ^ (i >> 2));
      fwrite(chr, 1, sizeof(chr), f);
   }
   fclose(f);
   return 0;
}
