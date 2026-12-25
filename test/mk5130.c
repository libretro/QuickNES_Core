/* Generates a test ROM for the MMC5's upper CHR bank bits ($5130).
 *
 * The cartridge has 512K of CHR ROM, more than the eight bits of a CHR
 * bank register reach in 1K mode. Byte 0 of every 1K CHR page holds the low
 * byte of the page's number and byte 1 the high byte, so the program can
 * tell which page is mapped by reading it back through $2007. It leaves
 * what it read in zero page:
 *
 *   $10/$11  page at PPU $0000 after $5130 = 1, $5120 = 5      expect 05 01
 *   $12/$13  the same after $5130 = 0 and no bank write        expect 05 01
 *   $14/$15  the same after writing $5120 = 5 again            expect 05 00
 *   $1F      $A5 once the program is done
 *
 * The upper bits are latched into a bank when its register is written, so
 * changing $5130 alone moves nothing.
 *
 *   mk5130 mmc5_5130.nes
 *   framehash <core> mmc5_5130.nes 30 peek=16:16
 *     -> ram=05 01 05 01 05 00 .. .. .. .. .. .. .. .. .. a5
 *
 * usage: mk5130 <out.nes> */
#include <stdio.h>
#include <string.h>

static unsigned char bank[0x2000];
static unsigned      pc;

static void b(unsigned v)               { bank[pc++ & 0x1FFF] = (unsigned char)v; }
static void b2(unsigned o, unsigned v)  { b(o); b(v); }
static void b3(unsigned o, unsigned a)  { b(o); b(a & 0xFF); b(a >> 8); }
#define LDA_IMM(v)  b2(0xA9, v)
#define STA_ABS(a)  b3(0x8D, a)
#define LDA_ABS(a)  b3(0xAD, a)
#define STA_ZP(a)   b2(0x85, a)

/* wait for the vertical blank flag */
static void wait_vblank(void)
{
   unsigned l = pc;
   b3(0x2C, 0x2002);                   /* BIT $2002 */
   b2(0x10, (l - (pc + 2)) & 0xFF);    /* BPL */
}

/* read bytes 0 and 1 of the page at PPU $0000 into zp and zp + 1 */
static void read_page(unsigned zp)
{
   LDA_IMM(0x00); STA_ABS(0x2006); STA_ABS(0x2006);
   LDA_ABS(0x2007);                    /* fills the read buffer */
   LDA_ABS(0x2007); STA_ZP(zp);
   LDA_ABS(0x2007); STA_ZP(zp + 1);
}

int main(int argc, char **argv)
{
   enum { prg_8k_banks = 4, chr_1k_pages = 512 };
   static unsigned char chr[0x400];
   unsigned char hdr[16];
   unsigned reset, halt, i;
   FILE *f;

   if (argc < 2)
   {
      fprintf(stderr, "usage: %s <out.nes>\n", argv[0]);
      return 2;
   }

   /* The same program fills every 8K PRG bank and runs at $E000, so it
    * does not matter which bank the mapper puts there. */
   memset(bank, 0xEA, sizeof(bank));
   pc    = 0xE000;
   reset = pc;
   b(0x78); b(0xD8);                   /* SEI, CLD */
   b2(0xA2, 0xFF); b(0x9A);            /* LDX #$FF, TXS */
   LDA_IMM(0x00); STA_ABS(0x2000); STA_ABS(0x2001);
   wait_vblank();
   wait_vblank();

   LDA_IMM(0x03); STA_ABS(0x5101);     /* 1K CHR banks */

   LDA_IMM(0x01); STA_ABS(0x5130);
   LDA_IMM(0x05); STA_ABS(0x5120);
   read_page(0x10);

   LDA_IMM(0x00); STA_ABS(0x5130);
   read_page(0x12);

   LDA_IMM(0x05); STA_ABS(0x5120);
   read_page(0x14);

   LDA_IMM(0xA5); STA_ZP(0x1F);
   halt = pc;
   b3(0x4C, halt);                     /* JMP to itself */

   bank[0x1FFA] = halt & 0xFF;  bank[0x1FFB] = halt >> 8;
   bank[0x1FFC] = reset & 0xFF; bank[0x1FFD] = reset >> 8;
   bank[0x1FFE] = halt & 0xFF;  bank[0x1FFF] = halt >> 8;

   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = prg_8k_banks / 2;
   hdr[5] = chr_1k_pages / 8;
   hdr[6] = 0x50;                      /* mapper 5 */

   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, sizeof(hdr), f);
   for (i = 0; i < prg_8k_banks; i++)
      fwrite(bank, 1, sizeof(bank), f);
   for (i = 0; i < chr_1k_pages; i++)
   {
      memset(chr, 0, sizeof(chr));
      chr[0] = (unsigned char)(i & 0xFF);
      chr[1] = (unsigned char)(i >> 8);
      fwrite(chr, 1, sizeof(chr), f);
   }
   fclose(f);
   return 0;
}
