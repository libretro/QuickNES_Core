/* Generates a test ROM for the console's reset button, for code fetched from
 * where nothing is mapped, and for MMC3 work RAM that was never set up.
 *
 * On power-up the program checks the last two, leaves known values in the
 * CPU registers and the triangle channel, and waits for a reset. After the
 * reset it records what it finds. Zero page then holds:
 *
 *   $10-$13  A, X, Y, S as the reset handler found them   expect 12 34 56 7d
 *   $14      byte written to $6000 and read back          expect a7
 *   $15      $a5 once "RTI", the open bus value fetched
 *            from $4000, has returned to the program      expect a5
 *   $16      $4015 two frames after loading the triangle's
 *            length counter, halted before the reset      expect 04
 *   $17      $a5 once the program is done
 *
 *   mkreset reset.nes
 *   framehash <core> reset.nes 60 reset=30 peek=16:8
 *     -> ram=12 34 56 7d a7 a5 04 a5
 *
 * usage: mkreset <out.nes> */
#include <stdio.h>
#include <string.h>

static unsigned char bank[0x2000];
static unsigned      pc;

static void b(unsigned v)               { bank[pc++ & 0x1FFF] = (unsigned char)v; }
static void b2(unsigned o, unsigned v)  { b(o); b(v); }
static void b3(unsigned o, unsigned a)  { b(o); b(a & 0xFF); b(a >> 8); }
#define LDA_IMM(v)  b2(0xA9, v)
#define LDX_IMM(v)  b2(0xA2, v)
#define LDY_IMM(v)  b2(0xA0, v)
#define STA_ABS(a)  b3(0x8D, a)
#define LDA_ABS(a)  b3(0xAD, a)
#define STA_ZP(a)   b2(0x85, a)
#define LDA_ZP(a)   b2(0xA5, a)
#define STX_ZP(a)   b2(0x86, a)
#define STY_ZP(a)   b2(0x84, a)
#define PHA()       b(0x48)
#define TSX()       b(0xBA)
#define TXS()       b(0x9A)

/* wait for the vertical blank flag */
static void wait_vblank(void)
{
   unsigned l = pc;
   b3(0x2C, 0x2002);                   /* BIT $2002 */
   b2(0x10, (l - (pc + 2)) & 0xFF);    /* BPL */
}

int main(int argc, char **argv)
{
   unsigned char hdr[16];
   unsigned reset, halt, branch, ret_hi, ret_lo, i;
   FILE *f;

   if (argc < 2)
   {
      fprintf(stderr, "usage: %s <out.nes>\n", argv[0]);
      return 2;
   }

   memset(bank, 0xEA, sizeof(bank));
   pc    = 0xE000;
   reset = pc;
   STA_ZP(0x20); STX_ZP(0x21); STY_ZP(0x22); TSX(); STX_ZP(0x23);
   b(0x78); b(0xD8);                   /* SEI, CLD */
   LDA_ZP(0x30);
   b2(0xC9, 0x5A);                     /* CMP #$5A */
   branch = pc;
   b2(0xD0, 0);                        /* BNE power-up */

   /* after the reset */
   for (i = 0; i < 4; i++)
   {
      LDA_ZP(0x20 + i); STA_ZP(0x10 + i);
   }
   LDA_IMM(0x04); STA_ABS(0x4015);
   LDA_IMM(0x18); STA_ABS(0x400B);     /* length 2 */
   wait_vblank();
   wait_vblank();
   wait_vblank();
   LDA_ABS(0x4015); b2(0x29, 0x0F); STA_ZP(0x16);
   LDA_IMM(0xA5); STA_ZP(0x17);
   halt = pc;
   b3(0x4C, halt);

   /* power-up */
   bank[(branch + 1) & 0x1FFF] = (unsigned char)(pc - (branch + 2));
   LDX_IMM(0xFF); TXS();
   LDA_IMM(0x00); STA_ABS(0x2000); STA_ABS(0x2001);

   LDA_IMM(0xA7); STA_ABS(0x6000);
   LDA_ABS(0x6000); STA_ZP(0x14);

   ret_hi = pc + 1; LDA_IMM(0); PHA();
   ret_lo = pc + 1; LDA_IMM(0); PHA();
   LDA_IMM(0x04); PHA();
   b3(0x4C, 0x4000);
   bank[ret_hi & 0x1FFF] = (unsigned char)(pc >> 8);
   bank[ret_lo & 0x1FFF] = (unsigned char)(pc & 0xFF);
   LDA_IMM(0xA5); STA_ZP(0x15);

   LDA_IMM(0xFF); STA_ABS(0x4008);     /* halt the triangle's counter */
   LDA_IMM(0x5A); STA_ZP(0x30);
   LDX_IMM(0x80); TXS();
   LDA_IMM(0x12); LDX_IMM(0x34); LDY_IMM(0x56);
   i = pc;
   b3(0x4C, i);

   bank[0x1FFA] = halt & 0xFF;  bank[0x1FFB] = halt >> 8;
   bank[0x1FFC] = reset & 0xFF; bank[0x1FFD] = reset >> 8;
   bank[0x1FFE] = halt & 0xFF;  bank[0x1FFF] = halt >> 8;

   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = 2;                         /* 32K PRG, CHR RAM */
   hdr[6] = 0x40;                      /* mapper 4 */

   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, sizeof(hdr), f);
   for (i = 0; i < 4; i++)
      fwrite(bank, 1, sizeof(bank), f);
   fclose(f);
   return 0;
}
