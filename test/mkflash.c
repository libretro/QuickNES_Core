/* Generates an UNROM 512 or GTROM ROM that saves to its own flash.
 *
 * The program counts how often it was started in a byte of bank 5, which
 * takes erasing and programming its 4K sector. It leaves in RAM:
 *
 *   $10  the count as found: 0 at first, one more with each start
 *   $11  the same byte after the erase: ff
 *   $12  after programming it: $10 + 1
 *   $13  after programming 3c over f5 in the byte after it: 34, since
 *        programming can only clear bits
 *   $14  a byte of the sector before, which has to stay 5b
 *   $15  a byte of the last bank, which has to stay 5b
 *   $16  a5 once done
 *
 *   mkflash out.nes
 *   framehash <core> out.nes 30 peek=16:7 sram=out.srm    (more than once)
 *
 * usage: mkflash <out.nes> [mapper: 30 or 111] [submapper] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BANK      0x4000
#define BANKS     32
#define RAM_CODE  0x0300
#define TARGET    0x9123 /* in bank 5 */

static unsigned char rom[BANKS][BANK];
static unsigned char ram[0x100];
static unsigned      pc;
static unsigned      bank_reg = 0xC000;

static void b(unsigned v)               { ram[pc++ - RAM_CODE] = (unsigned char)v; }
static void b2(unsigned o, unsigned v)  { b(o); b(v); }
static void b3(unsigned o, unsigned a)  { b(o); b(a & 0xFF); b((a >> 8) & 0xFF); }
#define LDA_IMM(v)  b2(0xA9, v)
#define STA_ZP(a)   b2(0x85, a)
#define STA_ABS(a)  b3(0x8D, a)
#define LDA_ABS(a)  b3(0xAD, a)
#define JSR(a)      b3(0x20, a)

static void flash(unsigned bank, unsigned addr, unsigned data)
{
   LDA_IMM(bank); STA_ABS(bank_reg);
   LDA_IMM(data); STA_ABS(addr);
}

int main(int argc, char **argv)
{
   unsigned char hdr[16];
   unsigned unlock, start, i, unlock1 = 0x9555;
   int gtrom;
   unsigned char *s;
   FILE *f;

   if (argc < 2)
   {
      fprintf(stderr, "usage: %s <out.nes> [mapper] [submapper]\n", argv[0]);
      return 2;
   }

   gtrom = argc > 2 && atoi(argv[2]) == 111;
   if (gtrom)
   {
      bank_reg = 0x5000;
      unlock1  = 0xD555;
   }

   pc     = RAM_CODE;
   unlock = pc;
   flash(1, unlock1, 0xAA);
   flash(0, 0xAAAA, 0x55);
   b(0x60);

   start = pc;
   LDA_IMM(5); STA_ABS(bank_reg);
   LDA_ABS(TARGET); STA_ZP(0x10);
   JSR(unlock); flash(1, unlock1, 0x80);
   JSR(unlock); flash(5, 0x9000, 0x30);
   LDA_ABS(TARGET); STA_ZP(0x11);

   JSR(unlock); flash(1, unlock1, 0xA0);
   LDA_IMM(5); STA_ABS(bank_reg);
   b2(0xA6, 0x10); b(0xE8); b3(0x8E, TARGET);    /* LDX $10, INX, STX */
   LDA_ABS(TARGET); STA_ZP(0x12);

   JSR(unlock); flash(1, unlock1, 0xA0); flash(5, TARGET + 1, 0xF5);
   JSR(unlock); flash(1, unlock1, 0xA0); flash(5, TARGET + 1, 0x3C);
   LDA_ABS(TARGET + 1); STA_ZP(0x13);
   LDA_ABS(0x8800); STA_ZP(0x14);
   LDA_ABS(0xC800); STA_ZP(0x15);
   LDA_IMM(0xA5); STA_ZP(0x16);
   b3(0x4C, pc);
   if (pc - RAM_CODE > sizeof(ram))
      return 3;

   memset(rom, 0x5B, sizeof(rom));
   rom[gtrom ? 10 : 5][TARGET - 0x8000] = 0;
   s = rom[BANKS - 1];
   memcpy(s + 0x100, ram, sizeof(ram));
   *s++ = 0x78; *s++ = 0xA2; *s++ = 0xFF; *s++ = 0x9A;     /* SEI, stack */
   *s++ = 0xE8;                                            /* INX: 0 */
   *s++ = 0xBD; *s++ = 0x00; *s++ = 0xC1;                  /* LDA $C100,X */
   *s++ = 0x9D; *s++ = 0x00; *s++ = RAM_CODE >> 8;         /* STA RAM,X */
   *s++ = 0xE8; *s++ = 0xD0; *s++ = 0xF7;                  /* INX, BNE */
   *s++ = 0x4C; *s++ = (unsigned char)(start & 0xFF); *s++ = (unsigned char)(start >> 8);
   for (i = 0x3FFA; i < BANK; i += 2)
   {
      rom[BANKS - 1][i]     = 0x00;
      rom[BANKS - 1][i + 1] = 0xC0;
   }

   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = BANKS;
   hdr[6] = 0xE2; /* mapper 30, battery */
   hdr[7] = 0x10;
   if (gtrom)
   {
      hdr[6] = 0xF2;
      hdr[7] = 0x60;
   }
   if (argc > 3)
   {
      hdr[7] |= 0x08; /* NES 2.0 */
      hdr[8]  = (unsigned char)(atoi(argv[3]) << 4);
      hdr[11] = 0x09;
   }

   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, sizeof(hdr), f);
   fwrite(rom, 1, sizeof(rom), f);
   fclose(f);
   return 0;
}
