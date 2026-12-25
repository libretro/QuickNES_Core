/* Generates a ROM that shows what a mapper's registers do to the memory map.
 *
 * The program runs from RAM, so no bank switch can take it away. It makes
 * 256 pseudo-random register writes and after each one reads back which 4K
 * PRG blocks, 1K CHR pages and nametables are mapped. A checksum of what it
 * read after write n is left at $0300 + n, so two emulators, or two versions
 * of one, can be compared write by write. (Before a mapper's registers have
 * all been written, differences can come from its power-on state.)
 *
 * Any CHR RAM is tagged with its address and the number of the write once
 * it has been read, so what is read next shows which bank the tags went to.
 * Until all of it is tagged that shows the power-on contents.
 *
 * Then, if asked to, it makes the given writes, allows interrupts and
 * counts loops of 10 cycles until one arrives.
 *
 *   $0300-$03FF  checksum of the map after each write
 *   $0200-$0223  the map after the last one: the numbers, low and high byte,
 *                of the 4K blocks from $8000 and of the 1K pages from PPU
 *                $0000, then what is read from the start of each nametable
 *                after 20, 24, 28 and 2c were written to them in turn
 *   $22/$23      loops until the interrupt, ffff if none came
 *   $24          $a5 once the program is done
 *
 *   mkbank out.nes 65 16 32 8000 7007 8000 7007 9005=02 9006=00 9004=0 9003=80
 *   framehash <core> out.nes 60 peek=34:3 (or peek=768:256)
 *
 * usage: mkbank <out.nes> <mapper> <16K PRG banks> <8K CHR banks>
 *               <addr> <mask> <addr> <mask> [+addr=value ...] [addr=value ...]
 * Those with a + are made before all others, to see the map with a register
 * at one value. Writes go to addr + (random & mask), with the two pairs
 * taking turns.
 * All but the first three numbers are hexadecimal. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAM_CODE 0x0400
#define BLOCK    0x1000
#define STUB     0x0A00 /* where in every 4K block the program is stored */

static unsigned char block[BLOCK];
static unsigned char ram[0x380];
static unsigned      pc; /* address in RAM */

static void b(unsigned v)               { ram[pc++ - RAM_CODE] = (unsigned char)v; }
static void b2(unsigned o, unsigned v)  { b(o); b(v); }
static void b3(unsigned o, unsigned a)  { b(o); b(a & 0xFF); b((a >> 8) & 0xFF); }
#define LDA_IMM(v)  b2(0xA9, v)
#define LDX_IMM(v)  b2(0xA2, v)
#define LDA_ZP(a)   b2(0xA5, a)
#define STA_ZP(a)   b2(0x85, a)
#define STA_ABS(a)  b3(0x8D, a)
#define LDA_ABS(a)  b3(0xAD, a)
#define JSR(a)      b3(0x20, a)
#define JMP(a)      b3(0x4C, a)
#define BNE(l)      b2(0xD0, ((l) - (pc + 2)) & 0xFF)

static unsigned hex(const char *s) { return (unsigned)strtoul(s, NULL, 16); }

int main(int argc, char **argv)
{
   static unsigned char page[0x400];
   unsigned char hdr[16];
   unsigned mapper, prg, chr, start, rnd, add, l, i, loop, irq, none, fix, code;
   int k, first;
   FILE *f;

   if (argc < 9)
   {
      fprintf(stderr, "usage: %s <out.nes> <mapper> <prg> <chr>"
            " <addr> <mask> <addr> <mask> [+addr=value ...]"
            " [addr=value ...]\n", argv[0]);
      return 2;
   }
   mapper = (unsigned)atoi(argv[2]);
   prg    = (unsigned)atoi(argv[3]);
   chr    = (unsigned)atoi(argv[4]);

   pc = RAM_CODE;

   /* A = next pseudo-random byte (16-bit LFSR in $00/$01, 8 steps) */
   rnd = pc;
   b2(0xA0, 8);                        /* LDY #8 */
   l = pc;
   b2(0x46, 0x01); b2(0x66, 0x00);     /* LSR $01, ROR $00 */
   b2(0x90, 6);                        /* BCC over the feedback */
   LDA_ZP(0x01); b2(0x49, 0xB4); STA_ZP(0x01);
   b(0x88); BNE(l);                    /* DEY */
   LDA_ZP(0x00);
   b(0x60);

   /* store A at $0200 + $11 and add it to the checksum in $20/$21 */
   add = pc;
   b2(0xA4, 0x11); b3(0x99, 0x0200); b2(0xE6, 0x11); /* LDY, STA, INC */
   b2(0x45, 0x20);                     /* EOR $20 */
   b(0x18); b2(0x65, 0x21); STA_ZP(0x21); /* CLC, ADC $21 */
   b2(0x06, 0x20); b2(0x26, 0x21);     /* ASL $20, ROL $21 */
   b2(0x90, 2); b2(0xE6, 0x20);        /* BCC, INC $20 */
   b(0x60);

   start = pc;
   LDA_IMM(0xE1); STA_ZP(0x00); LDA_IMM(0xAC); STA_ZP(0x01);
   LDA_IMM(0x00);
   STA_ZP(0x20); STA_ZP(0x21); STA_ZP(0x10); STA_ZP(0x25);
   LDA_IMM(0xFF); STA_ZP(0x22); STA_ZP(0x23);

   for (first = 9; first < argc && argv[first][0] == '+'; first++)
   {
      const char *eq = strchr(argv[first], '=');
      if (!eq)
         return 2;
      LDA_IMM(hex(eq + 1)); STA_ABS(hex(argv[first] + 1));
   }

   loop = pc;
   for (k = 0; k < 2; k++)
   {
      unsigned addr = hex(argv[5 + k * 2]);
      unsigned mask = hex(argv[6 + k * 2]);

      JSR(rnd); b2(0x29, mask & 0xFF); b2(0x09, addr & 0xFF); STA_ZP(0x02);
      JSR(rnd); b2(0x29, mask >> 8);   b2(0x09, addr >> 8);   STA_ZP(0x03);
      JSR(rnd);
      b2(0xA0, 0); b2(0x91, 0x02);     /* STA ($02),Y */

      LDA_IMM(0); STA_ZP(0x20); STA_ZP(0x21); STA_ZP(0x11);
      JSR(0);                          /* read the map; address set below */
      b2(0xA6, 0x10); LDA_ZP(0x20); b2(0x45, 0x21); b3(0x9D, 0x0300);
      b2(0xE6, 0x10);                  /* INC $10 */
   }
   fix = pc;
   b2(0xF0, 3); JMP(loop);             /* BEQ over */

   /* the interrupt */
   if (argc > first)
   {
      for (k = first; k < argc; k++)
      {
         const char *eq = strchr(argv[k], '=');
         if (!eq)
            return 2;
         LDA_IMM(hex(eq + 1)); STA_ABS(hex(argv[k]));
      }
      LDA_IMM(0); STA_ZP(0x22); STA_ZP(0x23);
      b(0x58);                         /* CLI */
      l = pc;
      b2(0xE6, 0x22);                  /* INC $22 */
      b2(0xD0, 0xFC & 0xFF);           /* BNE back: 5 + 3 cycles */
      b2(0xE6, 0x23);
      BNE(l);
      b(0x78);
      LDA_IMM(0xFF); STA_ZP(0x22); STA_ZP(0x23);
   }
   none = pc;
   LDA_IMM(0xA5); STA_ZP(0x24);
   l = pc;
   JMP(l);

   irq = pc;
   b(0x78);
   JMP(none);

   /* read the map back into the checksum */
   code = pc;
   for (i = 8; i < 16; i++)
   {
      LDA_ABS(i * BLOCK);     JSR(add);
      LDA_ABS(i * BLOCK + 1); JSR(add);
   }
   LDX_IMM(0);
   l = pc;
   b3(0x8E, 0x2006); LDA_IMM(0); STA_ABS(0x2006); /* STX $2006 */
   LDA_ABS(0x2007);
   LDA_ABS(0x2007); JSR(add);
   LDA_ABS(0x2007); JSR(add);
   b3(0x8E, 0x2006); LDA_IMM(0); STA_ABS(0x2006); /* tag it, if it is RAM */
   b3(0x8E, 0x2007); LDA_ZP(0x10); STA_ABS(0x2007);
   b(0xE8); b(0xE8); b(0xE8); b(0xE8);            /* INX */
   b2(0xE0, 0x20); BNE(l);
   for (k = 0; k < 2; k++)
   {
      LDX_IMM(0x20);
      l = pc;
      b3(0x8E, 0x2006); LDA_IMM(0); STA_ABS(0x2006);
      if (k == 0)
         b3(0x8E, 0x2007);
      else
      {
         LDA_ABS(0x2007); LDA_ABS(0x2007); JSR(add);
      }
      b(0xE8); b(0xE8); b(0xE8); b(0xE8);
      b2(0xE0, 0x30); BNE(l);
   }
   b(0x60);
   if (pc - RAM_CODE > sizeof(ram))
      return 3;

   /* the two calls with an address of 0 */
   for (i = loop - RAM_CODE; i < fix - RAM_CODE; i++)
      if (ram[i] == 0x20 && !ram[i + 1] && !ram[i + 2])
      {
         ram[i + 1] = (unsigned char)(code & 0xFF);
         ram[i + 2] = (unsigned char)(code >> 8);
      }

   /* every 4K block carries the program and a stub that copies it */
   memcpy(block + STUB, ram, sizeof(ram));
   {
      unsigned char *s = block + 0xE00;
      unsigned src     = 0xF000 + STUB;
      static const unsigned char head[] = {
         0x78, 0xD8, 0xA2, 0xFF, 0x9A,          /* SEI, CLD, LDX #$FF, TXS */
         0xA9, 0x00, 0x8D, 0x00, 0x20, 0x8D, 0x01, 0x20,
         0x2C, 0x02, 0x20, 0x10, 0xFB,          /* wait for vblank twice */
         0x2C, 0x02, 0x20, 0x10, 0xFB,
         0xA9, 0x40, 0x8D, 0x17, 0x40, 0xA2, 0x00 };
      memcpy(s, head, sizeof(head));
      s += sizeof(head);
      for (i = 0; i < 4; i++)
      {
         unsigned from = src + i * 0x100, to = RAM_CODE + i * 0x100;
         if (i == 3) { from -= 0x80; to -= 0x80; }
         *s++ = 0xBD; *s++ = (unsigned char)from; *s++ = (unsigned char)(from >> 8);
         *s++ = 0x9D; *s++ = (unsigned char)to;   *s++ = (unsigned char)(to >> 8);
      }
      *s++ = 0xE8; *s++ = 0xD0; *s++ = 0xE5;    /* INX, BNE */
      *s++ = 0x4C; *s++ = (unsigned char)start; *s++ = (unsigned char)(start >> 8);
   }
   block[0xFFA] = irq & 0xFF; block[0xFFB] = (unsigned char)(irq >> 8);
   block[0xFFC] = 0x00;       block[0xFFD] = 0xFE;
   block[0xFFE] = irq & 0xFF; block[0xFFF] = (unsigned char)(irq >> 8);

   memset(hdr, 0, sizeof(hdr));
   memcpy(hdr, "NES\x1a", 4);
   hdr[4] = (unsigned char)prg;
   hdr[5] = (unsigned char)chr;
   hdr[6] = (unsigned char)((mapper & 0x0F) << 4);
   hdr[7] = (unsigned char)(mapper & 0xF0);

   if (!(f = fopen(argv[1], "wb")))
      return 2;
   fwrite(hdr, 1, sizeof(hdr), f);
   for (i = 0; i < prg * 4; i++)
   {
      block[0] = (unsigned char)i;
      block[1] = (unsigned char)(i >> 8);
      fwrite(block, 1, sizeof(block), f);
   }
   for (i = 0; i < chr * 8; i++)
   {
      page[0] = (unsigned char)i;
      page[1] = (unsigned char)(i >> 8);
      fwrite(page, 1, sizeof(page), f);
   }
   fclose(f);
   return 0;
}
