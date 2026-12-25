/* Generates a ROM for a Bandai board that saves to its serial EEPROM.
 *
 * The program counts how often it was started in byte $15. It leaves in RAM:
 *
 *   $10  the count as found
 *   $11  the same byte after writing it: $10 + 1
 *   $12  the first two of three bytes written in one go from $40 and read
 *   $13  back the same way: a5 and 3c
 *   $14  the third read alone: 96
 *   $15  all acknowledge bits ored together: 00
 *   $16  a5 once done
 *
 *   mkeeprom out.nes 16
 *   framehash <core> out.nes 30 peek=16:7 sram=out.srm    (more than once)
 *
 * usage: mkeeprom <out.nes> <16 (24C02) or 159 (24C01)> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BANK 0x4000
#define SCL  0x20
#define SDA  0x40
#define DIR  0x80 /* read */

static unsigned char rom[BANK];
static unsigned      pc = 0xC000;
static int           small;
static unsigned      send, recv, begin, end;

static void b(unsigned v)               { rom[pc++ - 0xC000] = (unsigned char)v; }
static void b2(unsigned o, unsigned v)  { b(o); b(v); }
static void b3(unsigned o, unsigned a)  { b(o); b(a & 0xFF); b((a >> 8) & 0xFF); }
#define LDA_IMM(v)  b2(0xA9, v)
#define LDA_ZP(a)   b2(0xA5, a)
#define STA_ZP(a)   b2(0x85, a)
#define JSR(a)      b3(0x20, a)
#define BNE(l)      b2(0xD0, ((l) - (pc + 2)) & 0xFF)

static void lines(unsigned v) { LDA_IMM(v); b3(0x8D, 0x800D); }

/* start, and address a byte */
static void address(unsigned addr, int read)
{
   JSR(begin);
   if (small)
   {
      LDA_IMM(addr << 1 | read); JSR(send);
      return;
   }
   LDA_IMM(0xA0); JSR(send);
   LDA_IMM(addr); JSR(send);
   if (read)
   {
      JSR(begin);
      LDA_IMM(0xA1); JSR(send);
   }
}

int main(int argc, char **argv)
{
   unsigned char hdr[16];
   unsigned mapper, start, l;
   int i;
   FILE *f;

   if (argc < 3)
   {
      fprintf(stderr, "usage: %s <out.nes> <16 or 159>\n", argv[0]);
      return 2;
   }
   mapper = (unsigned)atoi(argv[2]);
   small  = mapper == 159;

   /* send A */
   send = pc;
   STA_ZP(0x01); b2(0xA2, 8);          /* LDX #8 */
   l = pc;
   LDA_IMM(0); b2(0x06, 0x01);         /* ASL $01 */
   b2(0x90, 2); LDA_IMM(SDA);          /* BCC */
   b3(0x8D, 0x800D); b2(0x09, SCL); b3(0x8D, 0x800D);
   b2(0x29, SDA); b3(0x8D, 0x800D);
   b(0xCA); BNE(l);                    /* DEX */
   lines(DIR | SDA); lines(DIR | SDA | SCL);
   b3(0xAD, 0x6000); b2(0x29, 0x10); b2(0x05, 0x15); STA_ZP(0x15);
   lines(DIR | SDA);
   b(0x60);

   /* receive A, and acknowledge it with the lines in $02 */
   recv = pc;
   b2(0xA2, 8);
   l = pc;
   lines(DIR | SDA); lines(DIR | SDA | SCL);
   b3(0xAD, 0x6000); b2(0x29, 0x10); b2(0xC9, 0x10); b2(0x26, 0x01); /* CMP, ROL */
   lines(DIR | SDA);
   b(0xCA); BNE(l);
   LDA_ZP(0x02); b3(0x8D, 0x800D); b2(0x09, SCL); b3(0x8D, 0x800D);
   b2(0x29, SDA); b3(0x8D, 0x800D);
   LDA_ZP(0x01);
   b(0x60);

   begin = pc;
   lines(SDA); lines(SDA | SCL); lines(SCL); lines(0);
   b(0x60);
   end = pc;
   lines(0); lines(SCL); lines(SCL | SDA);
   b(0x60);

   start = pc;
   b(0x78); b2(0xA2, 0xFF); b(0x9A);
   LDA_IMM(0); STA_ZP(0x15); STA_ZP(0x16);
   JSR(end);
   LDA_IMM(SDA); STA_ZP(0x02);

   address(0x15, 1); JSR(recv); STA_ZP(0x10); JSR(end);
   address(0x15, 0); b2(0xE6, 0x10); LDA_ZP(0x10); JSR(send); JSR(end);
   b2(0xC6, 0x10);
   address(0x15, 1); JSR(recv); STA_ZP(0x11); JSR(end);

   address(0x40, 0);
   LDA_IMM(0xA5); JSR(send); LDA_IMM(0x3C); JSR(send); LDA_IMM(0x96); JSR(send);
   JSR(end);
   address(0x40, 1);
   LDA_IMM(0); STA_ZP(0x02); JSR(recv); STA_ZP(0x12);
   LDA_IMM(SDA); STA_ZP(0x02); JSR(recv); STA_ZP(0x13);
   JSR(end);
   address(0x42, 1); JSR(recv); STA_ZP(0x14); JSR(end);
   LDA_IMM(0xA5); STA_ZP(0x16);
   b3(0x4C, pc);

   for (i = 0; i < 3; i++)
   {
      rom[0x3FFA + i * 2] = (unsigned char)(start & 0xFF);
      rom[0x3FFB + i * 2] = (unsigned char)(start >> 8);
   }
   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = 2;
   hdr[5] = 1;
   hdr[6] = (unsigned char)((mapper & 0x0F) << 4 | 2);
   hdr[7] = (unsigned char)(mapper & 0xF0);
   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, sizeof(hdr), f);
   fwrite(rom, 1, sizeof(rom), f);
   fwrite(rom, 1, sizeof(rom), f);
   memset(rom, 0, sizeof(rom));
   fwrite(rom, 1, 0x2000, f);
   fclose(f);
   return 0;
}
