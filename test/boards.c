/* Which banks multicarts and boards with an MMC3 select, with generated images (no
 * external ROMs).
 *
 * The image makes the writes of a case, then keeps reading which 8 KiB PRG
 * banks and 1 KiB CHR banks it sees, and one more address. Every bank holds
 * its number. Besides the registers of the boards this covers what is in place
 * of PRG or can be run outside it, a state that is loaded into another game,
 * what boards show, say and save in ways of their own, the sound of a disk
 * system, and the interrupts of a game played after one with an MMC3A, on
 * which a latch of 0 gives none.
 *
 * Linux:
 *   cc -std=c89 -pedantic -Wall -O1 \
 *      -Ilibretro/libretro-common/include \
 *      test/boards.c -o boards -ldl
 *   ./boards ./quicknes_libretro.so
 * MSYS2 MINGW64:
 *   cc -std=c89 -pedantic -Wall -O1 \
 *      -Ilibretro/libretro-common/include \
 *      test/boards.c -o boards.exe
 *   ./boards.exe ./quicknes_libretro.dll */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libretro.h"

#ifdef _WIN32
#include <windows.h>
#define LIB_OPEN(p)    ((void *)LoadLibraryA(p))
#else
#include <dlfcn.h>
#define LIB_OPEN(p)    dlopen((p), RTLD_NOW | RTLD_LOCAL)
#endif

#define ROM_NAME  "boards_test.nes"
#define PRG_BANK  0x2000
#define CHR_BANK  0x0400
#define PROGRAM   0x1000   /* where in every PRG bank it is stored */
#define CODE      0x0300   /* where in RAM it runs */
#define CODE_SIZE 0x0300
#define RESULT    0x0200   /* PRG numbers, then CHR numbers of two bytes */
#define IRQ_SEEN  0x0040
#define EXTRA     0x0220   /* what the extra address had */
#define NUMBER    0x1FF0

#define X     (-1)         /* any */
#define RAM   0xEE         /* what is written to CHR RAM */

/* ---- cases ---- */

typedef struct
{
   unsigned addr;          /* $0100-$1FFF is a PPU address */
   unsigned data;
} write_t;

typedef struct
{
   const char *name;
   unsigned mapper;
   int submapper;          /* -1 for an iNES header */
   unsigned prg, chr;      /* banks of 16 KiB and 8 KiB */
   write_t writes[24];
   int prg_banks[4];
   int chr_banks[8];
   unsigned extra;         /* address read as well, if not 0 */
   int extra_value;
} case_t;

static const case_t cases[] = {
   { "39: 32 KiB of PRG", 39, -1, 32, 0, { { 0x8000, 9 } },
      { 0x24, 0x25, 0x26, 0x27 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "59: jumpers in place of PRG", 59, -1, 8, 8, { { 0x8135, 0 } },
      { 0, 0, 0, 0 }, { 0x28, 0x29, X, X, X, X, X, X }, 0, 0 },
   { "59: a lock", 59, -1, 8, 8, { { 0x8295, 0 }, { 0x8000, 0 } },
      { 2, 3, 2, 3 }, { 0x28, 0x29, X, X, X, X, X, X }, 0, 0 },
   { "63: open bus where there is no PRG", 63, -1, 32, 0, { { 0x8080, 0 } },
      { 0x9F, 0xBF, 0xDF, 0xFF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "63: CHR RAM can be protected", 63, -1, 32, 0, { { 0x1000, RAM }, { 0x8402, 0 }, { 0x1000, 0 } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0, 0 },
   { "63: and written again", 63, -1, 32, 0, { { 0x8402, 0 }, { 0x8002, 0 }, { 0x1000, RAM } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0, 0 },
   { "126: a jumper in place of A0", 126, 0, 16, 32, { { 0xA001, 0x80 }, { 0x6001, 1 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0xFFFD, 0x00 },
   { "185: disabled CHR isn't RAM", 185, 0, 2, 1, { { 0x8000, 0 }, { 0x1000, 0 }, { 0x8000, 0 } },
      { X, X, X, X }, { X, X, X, X, 0xFFFF, X, X, X }, 0, 0 },
   { "14: VRC2, with a bit of the board's", 14, -1, 16, 64,
      { { 0x8000, 5 }, { 0xA000, 6 }, { 0xD000, 3 }, { 0xD001, 2 }, { 0xA131, 0x20 } },
      { 5, 6, 0x1E, 0x1F }, { 0, 1, 2, 3, 0x123, 0x105, 6, 7 }, 0, 0 },
   { "14: MMC3, with another", 14, -1, 16, 64,
      { { 0xA131, 0x0A }, { 0x8000, 0 }, { 0x8001, 8 }, { 0x8000, 6 }, { 0x8001, 5 } },
      { 5, 1, 0x1E, 0x1F }, { 0x108, 0x109, X, X, 4, X, X, X }, 0, 0 },
   { "116: a chip keeps its registers", 116, 0, 16, 64,
      { { 0x8000, 6 }, { 0x8001, 5 }, { 0x4100, 0 }, { 0x8000, 9 }, { 0x4100, 2 }, { 0x4100, 1 } },
      { 5, 1, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "116: MMC1, that starts its shifts again", 116, 0, 16, 64,
      { { 0x4100, 2 }, { 0xE000, 1 }, { 0x4100, 0 }, { 0x4100, 2 },
        { 0xE000, 1 }, { 0xE000, 1 }, { 0xE000, 0 }, { 0xE000, 0 }, { 0xE000, 0 } },
      { 6, 7, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "116: or goes on with them", 116, 1, 16, 64,
      { { 0x4100, 2 }, { 0xE000, 1 }, { 0x4100, 0 }, { 0x4100, 2 },
        { 0xE000, 1 }, { 0xE000, 0 }, { 0xE000, 0 }, { 0xE000, 0 } },
      { 6, 7, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "176: boots in the first 512 KiB", 176, -1, 64, 64, { { 0xA000, 0 } },
      { 0, 1, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "176: or the second", 176, -1, 64, 128, { { 0xA000, 0 } },
      { 0x40, 0x41, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "176: more banks", 176, 1, 16, 64,
      { { 0x5013, 2 }, { 0x8000, 8 }, { 0x8001, 5 }, { 0x8000, 10 }, { 0x8001, 7 } },
      { 0, 1, 5, 0x1F }, { 0, 7, 2, X, 4, 5, 6, 7 }, 0, 0 },
   { "176: UNROM and CNROM", 176, 1, 32, 64,
      { { 0x5010, 0x45 }, { 0x5011, 8 }, { 0x5012, 4 }, { 0x8002, 2 } },
      { 0x14, 0x15, 0x1E, 0x1F }, { 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37 }, 0, 0 },
   { "176: RAM bank 2 at $6000 and $5000", 176, 2, 16, 0,
      { { 0xA001, 0xA2 }, { 0x7123, 0x5A }, { 0xA001, 0xA0 }, { 0x7123, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5123, 0x5A },
   { "134: pads in place of PRG", 134, -1, 16, 32,
      { { 0x8000, 6 }, { 0x8001, 5 }, { 0x6000, 0x40 } },
      { 0, 0, 0, 0 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "134: and PRG again after them", 134, -1, 16, 32,
      { { 0x8000, 6 }, { 0x8001, 5 }, { 0x6000, 0x40 }, { 0x6000, 0 } },
      { 5, 1, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "187: 32 KiB of PRG, CHR by A12", 187, -1, 16, 64,
      { { 0x5000, 0xE9 }, { 0x8000, 2 }, { 0x8001, 5 }, { 0x8000, 0 }, { 0x8001, 8 } },
      { 8, 9, 10, 11 }, { 8, 9, X, X, 0x105, X, X, X }, 0x5000, 0x83 },
   { "195: RAM at $5000", 195, -1, 32, 32, { { 0x5123, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5123, 0x5A },
   { "199: RAM at $5000, CHR not banked", 199, -1, 32, 0,
      { { 0x5FFF, 0xA5 }, { 0x1000, 0x34 }, { 0x8000, 2 }, { 0x8001, 0 } },
      { X, X, X, X }, { X, X, X, X, 0x34, X, X, X }, 0x5FFF, 0xA5 },
   /* the table has $59 at 0; the last write is to the next register */
   { "208: PRG, and a register read back", 208, -1, 8, 32,
      { { 0x4800, 0x10 }, { 0x5000, 0 }, { 0x5800, 0x33 }, { 0x5801, 0 } },
      { 8, 9, 10, 11 }, { X, X, X, X, X, X, X, X }, 0x5FFC, 0x6A },
   { "215: scrambled registers", 215, -1, 32, 64,
      { { 0x5001, 0 }, { 0x5007, 1 }, { 0xA000, 2 }, { 0xC000, 5 } },   /* index 2 is R6 */
      { 5, X, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0x5007, 0x50 },
   { "238: a register that reads as something else", 238, -1, 16, 32, { { 0x5000, 1 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6000, 2 },
   { "44: block 7 is block 6", 44, -1, 64, 128,
      { { 0xA001, 0x87 }, { 0x8000, 0 }, { 0x8001, 0x04 }, { 0x8000, 6 }, { 0x8001, 0x15 } },
      { 0x75, X, 0x7E, 0x7F }, { 0x304, 0x305, X, X, X, X, X, X }, 0, 0 },
   { "44: block 5", 44, -1, 64, 128,
      { { 0xA001, 0x85 }, { 0x8000, 0 }, { 0x8001, 0x84 }, { 0x8000, 6 }, { 0x8001, 0x15 } },
      { 0x55, X, 0x5E, 0x5F }, { 0x284, 0x285, X, X, X, X, X, X }, 0, 0 },
   { "114: two banks after one select", 114, 0, 16, 64,
      { { 0xA000, 6 }, { 0xC000, 8 }, { 0xC000, 9 } },     /* index 6 is R2 */
      { X, X, X, X }, { X, X, X, X, 9, X, X, X }, 0, 0 },
   { "114: the CHR register works at once", 114, 0, 16, 64,
      { { 0xA000, 6 }, { 0xC000, 9 }, { 0x6001, 1 } },
      { X, X, X, X }, { X, X, X, X, 0x109, X, X, X }, 0, 0 },
   { "191: a register for 256 KiB of CHR", 191, -1, 16, 32,
      { { 0x90AA, 1 }, { 0x8000, 2 }, { 0x8001, 5 } },
      { X, X, 0x1A, 0x1B }, { X, X, X, X, 0x85, X, X, X }, 0, 0 },
   { "191: and at its mirrors", 191, -1, 16, 32,
      { { 0x9FAA, 2 }, { 0x8000, 2 }, { 0x8001, 5 } },
      { X, X, 0x1C, 0x1D }, { X, X, X, X, 0x85, X, X, X }, 0, 0 },
   { "191: at power-on it selects 0", 191, -1, 16, 32,
      { { 0x8000, 2 }, { 0x8001, 5 } },
      { X, X, 0x18, 0x19 }, { X, X, X, X, 0x85, X, X, X }, 0, 0 },
   { "191: none for 128 KiB of CHR", 191, -1, 16, 16,
      { { 0x90AA, 1 }, { 0x8000, 2 }, { 0x8001, 5 } },
      { X, X, 0x1E, 0x1F }, { X, X, X, X, 5, X, X, X }, 0, 0 },
   { "195: RAM at $0A after $C8", 195, -1, 32, 32,
      { { 0x8000, 2 }, { 0x8001, 0xC8 }, { 0x1000, 0 }, { 0x8000, 3 }, { 0x8001, 0x0A },
        { 0x1400, RAM }, { 0x8000, 4 }, { 0x8001, 0x04 } },
      { X, X, X, X }, { X, X, X, X, 0xC8, RAM, 4, X }, 0, 0 },
   { "197: 128 KiB blocks if bit 3 says so", 197, 3, 16, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0x09 }, { 0x8000, 6 }, { 0x8001, 2 } },
      { 0x12, X, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "197: and all 256 KiB if not", 197, 3, 16, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0x01 }, { 0x8000, 6 }, { 0x8001, 2 } },
      { 2, X, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "197: the register has RAM's protection", 197, 3, 16, 64,
      { { 0xA001, 0xC0 }, { 0x6000, 0x09 }, { 0x8000, 6 }, { 0x8001, 2 } },
      { 2, X, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "198: bit 6 selects the chip", 198, -1, 40, 0,
      { { 0x8000, 6 }, { 0x8001, 0xA5 }, { 0x8000, 7 }, { 0x8001, 0x73 } },
      { 0x25, 0x43, 0x4E, 0x4F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "205: block 1", 205, -1, 32, 64,
      { { 0xA001, 0x80 }, { 0x6000, 1 }, { 0x8000, 2 }, { 0x8001, 5 }, { 0x8000, 6 }, { 0x8001, 2 } },
      { 0x12, X, 0x1E, 0x1F }, { X, X, X, X, 0x85, X, X, X }, 0, 0 },
   { "205: block 3", 205, -1, 32, 64,
      { { 0xA001, 0x80 }, { 0x6000, 3 }, { 0x8000, 2 }, { 0x8001, 5 }, { 0x8000, 6 }, { 0x8001, 2 } },
      { 0x32, X, 0x3E, 0x3F }, { X, X, X, X, 0x185, X, X, X }, 0, 0 },
   { "245: the bank at $0000 selects the half", 245, -1, 64, 0,
      { { 0x8000, 0 }, { 0x8001, 2 }, { 0x8000, 5 }, { 0x8001, 0 }, { 0x8000, 6 }, { 0x8001, 3 } },
      { 0x43, X, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "245: and with CHR inverted", 245, -1, 64, 0,
      { { 0x8000, 2 }, { 0x8001, 2 }, { 0x8000, 0 }, { 0x8001, 0 }, { 0x8000, 6 }, { 0x8001, 3 },
        { 0x8000, 0xC6 } },
      { 0x7E, X, 0x43, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "249: pattern 1", 249, -1, 16, 32,
      { { 0x5000, 1 }, { 0x8000, 2 }, { 0x8001, 0x04 }, { 0x8000, 6 }, { 0x8001, 0x02 } },
      { 0x04, X, 0x1E, 0x1F }, { X, X, X, X, 0x80, X, X, X }, 0, 0 },
   { "249: pattern 2", 249, -1, 16, 32,
      { { 0x5000, 2 }, { 0x8000, 2 }, { 0x8001, 0x04 }, { 0x8000, 6 }, { 0x8001, 0x02 } },
      { 0x08, X, 0x1E, 0x1F }, { X, X, X, X, 0x20, X, X, X }, 0, 0 },
   { "249: pattern 7, at another address", 249, -1, 16, 32,
      { { 0x5ABC, 7 }, { 0x8000, 2 }, { 0x8001, 0x04 }, { 0x8000, 6 }, { 0x8001, 0x02 } },
      { 0x10, X, 0x1E, 0x1F }, { X, X, X, X, 0x20, X, X, X }, 0, 0 },
   { "40: one bank changes", 40, -1, 4, 1,
      { { 0xE000, 0x3 } },
      { 4, 5, 3, 7 }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x06 },
   { "40: the multicart, 16 KiB twice", 40, 1, 8, 4,
      { { 0xC02A, 0x0 } },
      { 0xA, 0xB, 0xA, 0xB }, { 8, 9, X, X, X, X, X, X }, 0, 0 },
   { "40: the multicart, 32 KiB", 40, 1, 8, 4,
      { { 0xC058, 0x0 } },
      { 0xC, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "42: PRG at $6000", 42, -1, 8, 16,
      { { 0x8000, 0x5 }, { 0xE000, 0x9 } },
      { 0xC, 0xD, 0xE, 0xF }, { 0x28, 0x29, X, X, X, X, X, X }, 0x7FF0, 0x09 },
   { "43: swapped", 43, -1, 5, 1,
      { { 0x4022, 0x4 }, { 0x4120, 0x1 } },
      { 1, 0, 6, 8 }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x00 },
   { "50: scrambled bank bits", 50, -1, 8, 0,
      { { 0x4020, 0xB } },
      { 8, 9, 0xD, 0xB }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x0F },
   { "56: all four banks have a high bit", 56, -1, 16, 16,
      { { 0xE000, 0x1 }, { 0xF003, 0x5 }, { 0xF000, 0x0 }, { 0xE000, 0x2 }, { 0xF001, 0x16 }, { 0xE000, 0x0 }, { 0xFC03, 0x47 } },
      { 0, 0x16, 0x10, 0xF }, { X, X, X, 0x47, X, X, X, X }, 0, 0 },
   { "142: PRG at $6000", 142, -1, 8, 0,
      { { 0xE000, 0x4 }, { 0xF000, 0x6 }, { 0xE000, 0x3 }, { 0xF000, 0x2 } },
      { 0, 0, 2, 0xF }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x06 },
   { "83: 16 KiB banks", 83, 0, 16, 32,
      { { 0x8000, 0x5 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "83: 8 KiB banks, one at $6000", 83, 0, 16, 32,
      { { 0x8100, 0x30 }, { 0x8300, 0x3 }, { 0x8301, 0x4 }, { 0x8302, 0x5 }, { 0x8303, 0x6 }, { 0x8315, 0x99 } },
      { 3, 4, 5, 0x1F }, { X, X, X, X, X, 0x99, X, X }, 0x7FF0, 0x06 },
   { "83: 2 KiB of CHR at a time", 83, 1, 16, 64,
      { { 0x8311, 0x81 }, { 0x8316, 0xC2 } },
      { X, X, X, X }, { X, X, 0x102, 0x103, 0x184, 0x185, X, X }, 0, 0 },
   { "83: RAM banks", 83, 2, 64, 128,
      { { 0x8000, 0x40 }, { 0x6000, 0x12 }, { 0x8000, 0xC0 }, { 0x6000, 0x34 }, { 0x8000, 0x40 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6000, 0x12 },
   { "83: RAM on the board", 83, 0, 16, 32,
      { { 0x5102, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5102, 0x5A },
   { "91: outer banks", 91, 0, 32, 128,
      { { 0x6001, 0x3 }, { 0x7000, 0x2 }, { 0x8003, 0x0 } },
      { 0x12, 0x10, 0x1E, 0x1F }, { X, X, 0x206, 0x207, X, X, X, X }, 0, 0 },
   { "91: no outer banks on the other", 91, 1, 16, 64,
      { { 0x6001, 0x3 }, { 0x7000, 0x2 }, { 0x8003, 0x0 } },
      { 2, 0, 0x1E, 0x1F }, { X, X, 6, 7, X, X, X, X }, 0, 0 },
   { "106: pairs of CHR banks", 106, -1, 16, 16,
      { { 0x8000, 0x5 }, { 0x8001, 0x8 }, { 0x8008, 0x2 }, { 0x8009, 0x3 } },
      { 0x12, 3, 0x1F, 0x1F }, { 4, 9, X, X, X, X, X, X }, 0, 0 },
   { "112: CHR of 512 KiB", 112, -1, 16, 64,
      { { 0x8000, 0x5 }, { 0xA000, 0x21 }, { 0xC000, 0x20 }, { 0x8000, 0x0 }, { 0xA000, 0x7 } },
      { 7, X, 0x1E, 0x1F }, { X, X, X, X, X, 0x121, X, X }, 0, 0 },
   { "117: banks", 117, -1, 16, 32,
      { { 0x8001, 0x5 }, { 0xA006, 0x44 } },
      { 0x1C, 5, 0x1E, 0x1F }, { X, X, X, X, X, X, 0x44, X }, 0, 0 },
   { "183: an address selects PRG at $6000", 183, -1, 16, 64,
      { { 0x6009, 0x0 }, { 0xB000, 0xF }, { 0xB004, 0x13 } },
      { X, X, X, X }, { 0x13F, X, X, X, X, X, X, X }, 0x7FF0, 0x09 },
   { "222: CHR in one write", 222, -1, 16, 32,
      { { 0xC002, 0xA7 }, { 0xA000, 0x6 } },
      { X, 6, 0x1E, 0x1F }, { X, X, X, 0xA7, X, X, X, X }, 0, 0 },
   { "252: RAM among the CHR banks", 252, -1, 16, 32,
      { { 0xD000, 0x6 }, { 0xD004, 0x0 }, { 0x1000, 0xEE } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0, 0 },
   { "253: writing to ROM moves it", 253, -1, 16, 64,
      { { 0xD000, 0x8 }, { 0xD004, 0x8 }, { 0x1000, 0x0 }, { 0xD000, 0xD }, { 0xD004, 0x4 }, { 0x1000, 0xEE } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0, 0 },
   { "253: and leaves ROM where it was", 253, -1, 16, 64,
      { { 0xD000, 0x8 }, { 0xD004, 0x8 }, { 0x1000, 0x0 }, { 0xD000, 0x4 }, { 0xD004, 0x0 } },
      { X, X, X, X }, { X, X, X, X, 4, X, X, X }, 0, 0 },
   { "23: CHR of 512 KiB", 23, -1, 16, 64,
      { { 0xB000, 0x2 }, { 0xB001, 0x13 } },
      { X, X, X, X }, { 0x132, X, X, X, X, X, X, X }, 0, 0 },
   { "22: no PRG swap", 22, -1, 16, 16,
      { { 0x8000, 0x5 }, { 0x9001, 0x2 } },
      { 5, X, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "90: 32 KiB of PRG", 90, -1, 32, 64,
      { { 0x8003, 0x5 }, { 0xD000, 0x4 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "90: 16 KiB of PRG, and some at $6000", 90, -1, 32, 64,
      { { 0x8001, 0x3 }, { 0x8003, 0x6 }, { 0xD000, 0x81 } },
      { 6, 7, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x0D },
   { "90: reversed bank bits, in an outer bank", 90, -1, 64, 64,
      { { 0x8000, 0x41 }, { 0x8001, 0x2 }, { 0xD000, 0x3 }, { 0xD003, 0x2 } },
      { 0x41, 0x60, 0x40, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "209: 1 KiB of CHR", 209, -1, 32, 128,
      { { 0x9003, 0x45 }, { 0xA003, 0x1 }, { 0xD000, 0x18 }, { 0xD003, 0x28 } },
      { X, X, X, X }, { 0x200, 0x200, 0x200, 0x345, X, X, X, X }, 0, 0x00 },
   { "209: 4 KiB of CHR, in an outer bank", 209, -1, 32, 128,
      { { 0x9004, 0x9 }, { 0xD000, 0x8 }, { 0xD003, 0x11 } },
      { X, X, X, X }, { X, X, X, X, 0x124, 0x125, X, X }, 0, 0x00 },
   { "211: a product", 211, -1, 32, 64,
      { { 0x5800, 0x17 }, { 0x5801, 0xD3 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5801, 0x12 },
   { "90: a sum", 90, -1, 32, 64,
      { { 0x5803, 0x9 }, { 0x5802, 0x64 }, { 0x5802, 0xC8 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5802, 0x2C },
   { "35: RAM", 35, -1, 32, 64,
      { { 0x6000, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6000, 0x5A },
   { "162: 32 KiB of PRG, one bit of it fixed", 162, -1, 128, 0,
      { { 0x5200, 0x1 }, { 0x5100, 0x2 }, { 0x5000, 0x4 } },
      { 0x5C, 0x5D, 0x5E, 0x5F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "162: all bits of PRG", 162, -1, 128, 0,
      { { 0x5200, 0x1 }, { 0x5300, 0x5 }, { 0x5000, 0xB } },
      { 0x6C, 0x6D, 0x6E, 0x6F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "163: 32 KiB of PRG", 163, -1, 128, 0,
      { { 0x5300, 0x4 }, { 0x5200, 0x1 }, { 0x5000, 0x6 } },
      { 0x58, 0x59, 0x5A, 0x5B }, { X, X, X, X, X, X, X, X }, 0x5500, 0x04 },
   { "163: swapped data lines", 163, -1, 128, 0,
      { { 0x5300, 0x5 }, { 0x5200, 0x1 }, { 0x5000, 0x9 } },
      { 0xA8, 0xA9, 0xAA, 0xAB }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "163: what is read back flips when a bit falls", 163, -1, 128, 0,
      { { 0x5300, 0x4 }, { 0x5100, 0x1 }, { 0x5101, 0x1 }, { 0x5101, 0x0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5500, 0x00 },
   { "164: 16 KiB of PRG", 164, -1, 128, 0,
      { { 0x5100, 0x1 }, { 0x5000, 0x25 } },
      { 0x6A, 0x6B, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "164: 32 KiB of PRG", 164, -1, 128, 0,
      { { 0x5100, 0x1 }, { 0x5000, 0x55 } },
      { 0x54, 0x55, 0x56, 0x57 }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "164: a mode that leaves PRG as it was", 164, -1, 128, 0,
      { { 0x5100, 0x1 }, { 0x5000, 0x25 }, { 0x5000, 0x13 } },
      { 0x6A, 0x6B, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "178: 16 KiB of PRG and a fixed bank", 178, -1, 64, 0,
      { { 0x4802, 0x1 }, { 0x4801, 0x3 }, { 0x4800, 0x2 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "178: 16 KiB of PRG twice", 178, -1, 64, 0,
      { { 0x4802, 0x1 }, { 0x4801, 0x3 }, { 0x4800, 0x4 } },
      { 0x16, 0x17, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "186: 16 KiB of PRG and the first bank", 186, -1, 8, 0,
      { { 0x4201, 0x3 } },
      { 0x06, 0x07, 0x00, 0x01 }, { X, X, X, X, X, X, X, X }, 0x4202, 0x40 },
   { "186: 3 KiB of RAM", 186, -1, 8, 0,
      { { 0x4FFF, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x4FFF, 0x5A },
   { "53: a game after the menu, then locked", 53, -1, 18, 0,
      { { 0x6000, 0x11 }, { 0x8000, 0x03 }, { 0x6000, 0x02 } },
      { 0x1A, 0x1B, 0x22, 0x23 }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x23 },
   { "53: the menu", 53, -1, 18, 0,
      { { 0x6000, 0x01 }, { 0x8000, 0x03 } },
      { 0x00, 0x01, 0x02, 0x03 }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x23 },
   { "103: PRG at $6000", 103, -1, 8, 0,
      { { 0x8000, 0x05 }, { 0xF000, 0x10 } },
      { 0x0C, 0x0D, 0x0E, 0x0F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x05 },
   { "103: RAM in the middle of PRG", 103, -1, 8, 0,
      { { 0xD7FF, 0x5A } },
      { 0x0C, X, 0x0E, 0x0F }, { X, X, X, X, X, X, X, X }, 0xD7FF, 0x5A },
   { "103: RAM is written behind PRG", 103, -1, 8, 0,
      { { 0xF000, 0x10 }, { 0x6123, 0x77 }, { 0xF000, 0x00 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6123, 0x77 },
   { "105: PRG is locked at first", 105, -1, 16, 0,
      { { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x01 },
        { 0xA000, 0x00 } },
      { 0x00, 0x01, 0x02, 0x03 }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "105: the second half as on an MMC1", 105, -1, 16, 0,
      { { 0xA000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x01 },
        { 0xE000, 0x00 }, { 0xE000, 0x00 }, { 0xE000, 0x00 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "105: the first half", 105, -1, 16, 0,
      { { 0xA000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x01 } },
      { 0x08, 0x09, 0x0A, 0x0B }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "108: selects PRG from $F000", 108, 1, 8, 0,
      { { 0xF000, 0x05 }, { 0xEFFF, 0x03 } },
      { 0x0C, 0x0D, 0x0E, 0x0F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x05 },
   { "108: selects PRG and CHR from $E000", 108, 2, 8, 4,
      { { 0xE000, 0x02 }, { 0xDFFF, 0x01 } },
      { 0x0C, 0x0D, 0x0E, 0x0F }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0x7FF0, 0x02 },
   { "108: selects PRG from $8000", 108, 3, 8, 0,
      { { 0x9000, 0x06 } },
      { 0x0C, 0x0D, 0x0E, 0x0F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x06 },
   { "108: selects CHR alone", 108, 4, 8, 2,
      { { 0x9000, 0x01 } },
      { 0x0C, 0x0D, 0x0E, 0x0F }, { 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F }, 0x7FF0, 0x0F },
   { "108: CHR ROM tells it from others", 108, -1, 8, 4,
      { { 0xFFFF, 0x03 } },
      { X, X, X, X }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0x7FF0, 0x03 },
   { "122: two banks of CHR", 122, -1, 2, 4,
      { { 0x8000, 0x03 }, { 0x8001, 0x05 } },
      { 0x00, 0x01, 0x02, 0x03 }, { 0x0C, 0x0D, 0x0E, 0x0F, 0x14, 0x15, 0x16, 0x17 }, 0x0000, 0x00 },
   { "123: 16 KiB of PRG twice", 123, -1, 32, 64,
      { { 0x5800, 0x69 } },
      { 0x16, 0x17, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "123: 32 KiB of PRG", 123, -1, 32, 64,
      { { 0x5800, 0x6B } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "123: the banks are in another order", 123, -1, 32, 64,
      { { 0x8000, 0x04 }, { 0x8001, 0x09 }, { 0x8000, 0x01 }, { 0x8001, 0x33 } },
      { 0x09, X, 0x3E, 0x3F }, { X, X, X, X, X, 0x33, X, X }, 0x0000, 0x00 },
   { "125: PRG at $6000", 125, -1, 8, 0,
      { { 0x7FFF, 0x05 } },
      { 0x0C, 0x0D, X, 0x0F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x05 },
   { "125: RAM in the middle of PRG", 125, -1, 8, 0,
      { { 0xDFFF, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0xDFFF, 0x5A },
   { "165: 4 KiB of CHR", 165, -1, 16, 16,
      { { 0x8000, 0x00 }, { 0x8001, 0x14 }, { 0x8000, 0x02 }, { 0x8001, 0x20 } },
      { X, X, X, X }, { 0x14, 0x15, 0x16, 0x17, 0x20, 0x21, 0x22, 0x23 }, 0x0000, 0x00 },
   { "165: bank 0 is RAM", 165, -1, 16, 16,
      { { 0x8000, 0x00 }, { 0x8001, 0x00 }, { 0x0400, 0xEE }, { 0x8000, 0x02 },
        { 0x8001, 0x20 } },
      { X, X, X, X }, { X, RAM, X, X, 0x20, 0x21, 0x22, 0x23 }, 0x0000, 0x00 },
   { "168: banks of PRG and CHR RAM", 168, -1, 4, 0,
      { { 0x8000, 0x03 }, { 0x1000, 0x34 }, { 0x8000, 0x0F }, { 0x1000, 0x12 },
        { 0xBFFF, 0x83 } },
      { 0x04, 0x05, 0x06, 0x07 }, { X, X, X, X, 0x34, X, X, X }, 0x0000, 0x00 },
   { "175: at first only the last 8 KiB change", 175, -1, 16, 16,
      { { 0xA000, 0x03 } },
      { 0x00, 0x01, 0x00, 0x07 }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0x0000, 0x00 },
   { "216: the address selects both banks", 216, -1, 4, 8,
      { { 0x800D, 0x00 } },
      { 0x04, 0x05, 0x06, 0x07 }, { 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37 }, 0x5000, 0x00 },
   { "218: tiles are in the RAM of the nametables", 218, -1, 2, 0,
      { { 0x0400, 0x12 }, { 0x0800, 0x34 } },
      { 0x00, 0x01, 0x02, 0x03 }, { 0x12, 0x12, 0x34, 0x34, 0x12, 0x12, 0x34, 0x34 }, 0x0000, 0x00 },
   { "265: a lock leaves the data", 265, 0, 64, 0, { { 0xA160, 1 }, { 0x8000, 2 } },
      { 0x74, 0x75, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "277: a lock of all", 277, 0, 32, 0, { { 0x8000, 0x3C }, { 0x8000, 0x01 } },
      { 0x38, 0x39, 0x3A, 0x3B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "402: a bank at $6000 that stays", 402, 0, 32, 0, { { 0x8810, 0 }, { 0x8041, 0 } },
      { 2, 3, 2, 3 }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x23 },
   { "439: a register at $6000", 439, 0, 64, 0, { { 0x6000, 0x32 }, { 0x8000, 0x85 } },
      { 0x3A, 0x3B, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "454: UNROM in a multicart", 454, 0, 64, 0, { { 0x8124, 1 }, { 0x8FFF, 6 } },
      { 0x5C, 0x5D, 0x5E, 0x5F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "268: registers at $5000", 268, 1, 128, 0, { { 0x5000, 0x44 } },
      { 0x40, 0x41, 0x6E, 0x6F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "268: and at $6000", 268, 0, 128, 0, { { 0x6000, 0x44 }, { 0x5000, 0 } },
      { 0x40, 0x41, 0x6E, 0x6F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "269: CHR is PRG with other data lines", 269, 0, 8, 0, { { 0xA001, 0x80 } },
      { X, X, X, X }, { X, X, X, X, 0xC9, X, X, X }, 0, 0 },
   { "322: 32 KiB of PRG", 322, 0, 64, 32, { { 0xA001, 0x80 }, { 0x6056, 0 } },
      { 0x6C, 0x6D, 0x6E, 0x6F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "361: a block for each game", 361, 0, 32, 32,
      { { 0xA001, 0x80 }, { 0x6000, 0x15 }, { 0x8000, 6 }, { 0x8001, 0x23 } },
      { 0x13, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "460: 2 KiB of CHR", 460, 0, 16, 32,
      { { 0xA001, 0x80 }, { 0x6004, 0 }, { 0x8000, 0 }, { 0x8001, 0x24 } },
      { X, X, X, X }, { 0x48, 0x49, 0x06, 0x07, 0x08, 0x09, 0x0E, 0x0F }, 0, 0 },
   { "516: a register in any address of the MMC3", 516, 0, 32, 32, { { 0xC012, 0 } },
      { 0x20, 0x21, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "599: a game with CHR RAM", 599, 0, 32, 32,
      { { 0x8000, 0 }, { 0x1000, RAM }, { 0x8480, 1 }, { 0x1000, 0 }, { 0x8000, 0 } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0, 0 },
   { "599: and one with ROM", 599, 0, 32, 32, { { 0x8000, 0 }, { 0x1000, RAM }, { 0x8481, 1 } },
      { 0x00, 0x01, 0x02, 0x03 }, { 0x88, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E, 0x8F }, 0, 0 },
   { "99: a line of $4016 selects CHR and PRG", 99, -1, 3, 2, { { 0x4016, 4 } },
      { 4, 1, 2, 3 }, { 8, 9, 10, 11, 12, 13, 14, 15 }, 0x0000, 0x00 },
   { "99: and the first ones", 99, -1, 3, 2, { { 0x4016, 4 }, { 0x4016, 0 } },
      { 0, 1, 2, 3 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, 0x0000, 0x00 },
   { "151: banks as on a VRC1", 151, -1, 8, 8,
      { { 0x8000, 3 }, { 0xA000, 5 }, { 0xC000, 7 }, { 0xE000, 2 }, { 0xF000, 9 } },
      { 3, 5, 7, 15 }, { 0x08, 0x09, 0x0A, 0x0B, 0x24, 0x25, 0x26, 0x27 }, 0x0000, 0x00 },
   { "6: a latch for PRG and CHR", 6, -1, 16, 4, { { 0x8000, 0x2E } },
      { 22, 23, 14, 15 }, { 16, 17, 18, 19, 20, 21, 22, 23 }, 0x0000, 0x00 },
   { "8: a latch for 32 KiB of PRG", 8, -1, 16, 4, { { 0x8000, 0x21 } },
      { 8, 9, 10, 11 }, { 8, 9, 10, 11, 12, 13, 14, 15 }, 0x0000, 0x00 },
   { "17: 8 KiB of PRG and 1 KiB of CHR at a time", 17, -1, 16, 4,
      { { 0x4504, 3 }, { 0x4505, 7 }, { 0x4506, 9 }, { 0x4507, 31 }, { 0x4510, 9 }, { 0x4517, 6 } },
      { 3, 7, 9, 31 }, { 9, 1, 2, 3, 4, 5, 6, 6 }, 0x0000, 0x00 },
   { "17: PRG is RAM", 17, -1, 16, 4, { { 0x42FD, 0x20 }, { 0x8123, 0x5A } },
      { 28, 29, 30, 31 }, { X, X, X, X, X, X, X, X }, 0x8123, 0x5A },
   { "17: and can be protected", 17, -1, 16, 4,
      { { 0x42FD, 0x20 }, { 0x8123, 0x5A }, { 0x42FF, 0x20 }, { 0x8123, 0xA5 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x8123, 0x5A },
   { "17: CHR is RAM", 17, -1, 16, 4, { { 0x1000, 0x34 } },
      { X, X, X, X }, { 0, 1, 2, 3, 0x34, 5, 6, 7 }, 0x0000, 0x00 },
   { "17: a write to CHR locks it", 17, -1, 16, 4,
      { { 0x42FE, 0xB0 }, { 0x1000, 0x34 }, { 0x42FF, 0x30 }, { 0x1000, 0x34 } },
      { X, X, X, X }, { 0, 1, 2, 3, 4, 5, 6, 7 }, 0x0000, 0x00 },
   { "17: or unlocks it", 17, -1, 16, 4,
      { { 0x42FE, 0xB0 }, { 0x1000, 0x34 }, { 0x42FE, 0xA0 }, { 0x1000, 0x34 },
        { 0x42FF, 0x30 }, { 0x1000, 0x34 } },
      { X, X, X, X }, { 0, 1, 2, 3, 0x34, 5, 6, 7 }, 0x0000, 0x00 },
   { "17: 4 KiB of RAM at $5000", 17, -1, 16, 4, { { 0x5FFF, 0x5A } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5FFF, 0x5A },
   { "27: the address selects CHR", 27, -1, 2, 1, { { 0x8001, 0 } },
      { 0, 1, 2, 3 }, { 4, 5, 6, 7, 4, 5, 6, 7 }, 0x0000, 0x00 },
   { "27: but data does at $8000", 27, -1, 2, 1, { { 0x8001, 0 }, { 0x8000, 0 } },
      { 0, 1, 2, 3 }, { 0, 1, 2, 3, 0, 1, 2, 3 }, 0x0000, 0x00 },
   { "27: a VRC4 with 9 bits for a bank of CHR", 27, -1, 16, 64,
      { { 0x8000, 3 }, { 0xA000, 7 }, { 0xB000, 5 }, { 0xB001, 0x12 }, { 0xE002, 9 }, { 0xE003, 1 } },
      { 3, 7, 30, 31 }, { 0x125, X, X, X, X, X, X, 0x19 }, 0x0000, 0x00 },
   { "266: 32 KiB of PRG, on other lines", 266, 0, 16, 64,
      { { 0x900C, 0x08 }, { 0xD000, 0x05 } },
      { 0x8, 0x9, 0xA, 0xB }, { 0x5, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "273: a VRC2", 273, 0, 16, 64,
      { { 0x8000, 0x03 }, { 0xA000, 0x06 }, { 0xB000, 0x05 }, { 0xB004, 0x01 } },
      { 0x3, 0x6, 0x1E, 0x1F }, { 0x15, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "298: a VRC4 with its lines swapped", 298, 0, 16, 64,
      { { 0x8000, 0x03 }, { 0xA000, 0x06 }, { 0xB000, 0x05 }, { 0xB002, 0x01 }, { 0x9001, 0x02 } },
      { 0x1E, 0x6, 0x3, 0x1F }, { 0x15, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "308: a VRC2", 308, 0, 16, 64,
      { { 0x8000, 0x03 }, { 0x9000, 0x01 }, { 0xC000, 0x07 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x0, 0x1, 0x7, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "362: a CHR bank selects the game", 362, 0, 32, 64,
      { { 0x8000, 0x03 }, { 0xB000, 0x05 }, { 0xB001, 0x08 } },
      { 0x13, 0x10, 0x1E, 0x1F }, { 0x85, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "384: games of 128 KiB", 384, 0, 32, 64,
      { { 0x6800, 0x02 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { 0x105, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "384: until locked", 384, 0, 32, 64,
      { { 0x6800, 0x0A }, { 0x6800, 0x01 }, { 0x8000, 0x03 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "398: the address selects a game of 32 KiB banks", 398, 0, 32, 128,
      { { 0xB000, 0x05 }, { 0x80C0, 0x00 } },
      { 0x1C, 0x1D, 0x1E, 0x1F }, { 0x268, 0x269, 0x26A, 0x26B, 0x26C, 0x26D, 0x26E, 0x26F }, 0, 0 },
   { "447: two games in one", 447, 0, 64, 64,
      { { 0x6006, 0x00 }, { 0x8000, 0x03 }, { 0xA000, 0x06 } },
      { 0x62, 0x67, 0x62, 0x67 }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "448: 32 KiB of PRG and one nametable", 448, 0, 64, 0,
      { { 0x600A, 0x00 }, { 0x8000, 0x13 } },
      { 0x2C, 0x2D, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "448: or 16 KiB", 448, 0, 64, 0,
      { { 0x6002, 0x00 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "450: games of 128 KiB", 450, 0, 32, 64,
      { { 0x6000, 0x01 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x13, 0x10, 0x1E, 0x1F }, { 0x85, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "520: a line of CHR selects PRG", 520, 0, 32, 0,
      { { 0x8000, 0x03 }, { 0xB000, 0x08 } },
      { 0x23, 0x20, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "524: a VRC2", 524, 0, 16, 64,
      { { 0x8000, 0x03 }, { 0xE001, 0x01 }, { 0xE000, 0x04 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x14, 0x7 }, 0, 0 },
   { "525: all of a CHR bank at once", 525, 0, 16, 64,
      { { 0xB003, 0x85 }, { 0xC002, 0x41 }, { 0x8000, 0x03 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x0, 0x1, 0x41, 0x85, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "527: CHR selects the nametables", 527, 0, 16, 64,
      { { 0xA000, 0x06 }, { 0xB001, 0x08 }, { 0xB000, 0x01 } },
      { 0x0, 0x6, 0x1E, 0x1F }, { 0x81, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "529: 16 KiB of PRG", 529, 0, 16, 64,
      { { 0xA000, 0x05 }, { 0xB000, 0x05 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { 0x5, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "530: scrambled banks", 530, 0, 16, 64,
      { { 0x8000, 0x02 }, { 0xA000, 0x08 }, { 0xB001, 0x02 } },
      { 0x8, 0x8, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "544: PRG at $C000 and CHR RAM", 544, 0, 16, 32,
      { { 0x9C00, 0x05 }, { 0xB800, 0x08 }, { 0xBC00, 0x02 }, { 0x8000, 0x03 }, { 0x0400, RAM } },
      { 0x3, 0x0, 0x5, 0x1F }, { 0x0, RAM, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "559: the high half of the data, too", 559, 0, 16, 64,
      { { 0x9C00, 0x05 }, { 0xB000, 0x08 }, { 0xB400, 0x20 } },
      { 0x0, 0x0, 0x5, 0x1F }, { 0x28, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "563: games of 128 KiB", 563, 1, 32, 64,
      { { 0xF018, 0x01 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x13, 0x10, 0x1E, 0x1F }, { 0x85, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "565: a VRC2 with its lines swapped", 565, 0, 16, 64,
      { { 0x8000, 0x03 }, { 0xB008, 0x05 }, { 0xB00C, 0x01 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x50, 0x11, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "570: more CHR for a game", 570, 0, 32, 128,
      { { 0x5001, 0x00 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x13, 0x10, 0x1E, 0x1F }, { 0x205, 0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207 }, 0, 0 },
   { "571: a game with a VRC4", 571, 0, 32, 64,
      { { 0x6034, 0x00 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x23, 0x20, 0x3E, 0x3F }, { 0x105, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "571: and one without", 571, 0, 32, 64,
      { { 0x6005, 0x00 }, { 0x8000, 0x03 } },
      { 0x8, 0x9, 0xA, 0xB }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "617: games of 128 KiB", 617, 0, 32, 64,
      { { 0x6002, 0x00 }, { 0x8000, 0x03 }, { 0xB000, 0x05 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { 0x105, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "635: a game with scattered banks", 635, 0, 64, 128,
      { { 0x6004, 0x00 }, { 0x8000, 0x13 }, { 0xB000, 0x05 } },
      { 0x73, 0x20, 0x7E, 0x7F }, { 0x105, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "297: 74161 and 74138", 297, 0, 16, 16,
      { { 0x4120, 0x02 }, { 0x8000, 0x25 } },
      { 0xC, 0xD, 0xE, 0xF }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0, 0 },
   { "297: or MMC1", 297, 0, 16, 32,
      { { 0x4120, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F }, 0, 0 },
   { "323: games of 128 KiB", 323, 0, 32, 64,
      { { 0x6000, 0x28 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { 0x118, 0x119, 0x11A, 0x11B, 0x11C, 0x11D, 0x11E, 0x11F }, 0, 0 },
   { "404: of 256 KiB, too", 404, 0, 64, 64,
      { { 0x6000, 0x82 }, { 0x6000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 },
        { 0xA000, 0x00 }, { 0xA000, 0x00 } },
      { 0x32, 0x33, 0x3E, 0x3F }, { 0x118, 0x119, 0x11A, 0x11B, 0x11C, 0x11D, 0x11E, 0x11F }, 0, 0 },
   { "461: 64 KiB of PRG for a game", 461, 0, 32, 64,
      { { 0x600D, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x1E, 0x1F, 0x1E, 0x1F }, { 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F }, 0, 0 },
   { "498: 32 KiB of PRG", 498, 0, 64, 64,
      { { 0x6015, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x28, 0x29, 0x2A, 0x2B }, { 0x118, 0x119, 0x11A, 0x11B, 0x11C, 0x11D, 0x11E, 0x11F }, 0, 0 },
   { "499: games of 128 KiB", 499, 0, 32, 64,
      { { 0x600A, 0x00 }, { 0x6001, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 },
        { 0xA000, 0x00 }, { 0xA000, 0x00 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { 0x118, 0x119, 0x11A, 0x11B, 0x11C, 0x11D, 0x11E, 0x11F }, 0, 0 },
   { "546: 16 KiB of PRG", 546, 0, 64, 0,
      { { 0x8005, 0x00 } },
      { 0xA, 0xB, 0xA, 0xB }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "550: 32 KiB of PRG", 550, 0, 32, 32,
      { { 0x7002, 0x00 }, { 0x8000, 0x13 } },
      { 0x14, 0x15, 0x16, 0x17 }, { 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F }, 0, 0 },
   { "550: or MMC1", 550, 0, 32, 32,
      { { 0x700E, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x36, 0x37, 0x3E, 0x3F }, { 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F }, 0, 0 },
   { "621: a register in one write", 621, 0, 16, 16,
      { { 0x6003, 0x05 }, { 0x6001, 0x06 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "637: 32 KiB of PRG", 637, 0, 32, 64,
      { { 0x6005, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 } },
      { 0x14, 0x15, 0x16, 0x17 }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "638: 32 KiB of PRG", 638, 0, 32, 64,
      { { 0x6005, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0x14, 0x15, 0x16, 0x17 }, { 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF }, 0, 0 },
   { "281: games of 256 KiB", 281, 0, 64, 128,
      { { 0xD003, 0x02 }, { 0xD000, 0x02 }, { 0x8000, 0x03 }, { 0x9000, 0x05 } },
      { 0x43, 0x40, 0x40, 0x5F }, { 0x228, 0x229, 0x22A, 0x22B, 0x22C, 0x22D, 0x22E, 0x22F }, 0, 0 },
   { "282: more CHR", 282, 0, 128, 128,
      { { 0xD003, 0x08 }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x83, 0x80, 0x80, 0x9F }, { 0x200, 0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207 }, 0, 0 },
   { "295: games of 128 KiB", 295, 0, 32, 64,
      { { 0xD003, 0x02 }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x23, 0x20, 0x20, 0x2F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "358: of 256 KiB", 358, 0, 64, 128,
      { { 0xD003, 0x02 }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x23, 0x20, 0x20, 0x3F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "386: other lines of PRG", 386, 0, 128, 128,
      { { 0xD003, 0x0A }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x63, 0x60, 0x60, 0x7F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "387: games of 128 KiB", 387, 0, 64, 128,
      { { 0xD003, 0x0A }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x33, 0x30, 0x30, 0x3F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "388: two lines of PRG", 388, 0, 64, 128,
      { { 0xD003, 0x0A }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x43, 0x40, 0x40, 0x5F }, { 0x200, 0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207 }, 0, 0 },
   { "397: 128 KiB of CHR", 397, 0, 64, 128,
      { { 0xD003, 0x02 }, { 0xD000, 0x02 }, { 0x8000, 0x03 } },
      { 0x23, 0x20, 0x20, 0x3F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "421: a game of 512 KiB", 421, 0, 128, 128,
      { { 0xD003, 0x04 }, { 0xD000, 0x02 }, { 0x8000, 0x23 } },
      { 0x63, 0x40, 0x40, 0x7F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "267: games of 256 KiB", 267, 0, 128, 128,
      { { 0x6000, 0x82 }, { 0x6000, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x25, 0x21, 0x3E, 0x3F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "377: of 128 KiB", 377, 0, 64, 128,
      { { 0x6000, 0x82 }, { 0x6000, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "410: four registers in turn", 410, 0, 64, 64,
      { { 0x6000, 0x40 }, { 0x6000, 0x10 }, { 0x6000, 0x06 }, { 0x6000, 0x30 }, { 0x8000, 0x06 },
        { 0x8001, 0x15 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47 }, 0, 0 },
   { "537: two registers", 537, 0, 64, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0xC0 }, { 0x6001, 0x01 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x35, 0x31, 0x3E, 0x3F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "264: PRG by 8 KiB, and CHR by 2 KiB", 264, 0, 16, 64,
      { { 0x8400, 0x10 }, { 0x8C01, 0x03 }, { 0x8C10, 0x05 } },
      { 0x0, 0x3, 0x0, 0xF }, { 0xA, 0xB, 0x0, 0x1, 0x0, 0x1, 0x0, 0x1 }, 0, 0 },
   { "272: a VRC4 without a fifth bit for CHR", 272, 0, 16, 32,
      { { 0x8000, 0x03 }, { 0xB002, 0x05 }, { 0xB003, 0x01 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x0, 0x15, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "272: one nametable by another register", 272, 0, 16, 32,
      { { 0xE001, 0x02 }, { 0x8004, 0x03 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20, 0x0 }, 0, 0 },
   { "274: the last 256 KiB", 274, 0, 136, 0,
      { { 0x8000, 0x03 }, { 0xA000, 0x21 } },
      { 0x6, 0x7, 0x42, 0x43 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "274: or all of them", 274, 0, 136, 0,
      { { 0x8000, 0x03 }, { 0xC000, 0x21 } },
      { 0x46, 0x47, 0x42, 0x43 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "280: 32 KiB of PRG", 280, 0, 32, 0,
      { { 0x8099, 0x00 } },
      { 0xC, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "280: $C000 is the first bank", 280, 0, 32, 0,
      { { 0x8018, 0x00 } },
      { 0xC, 0xD, 0x0, 0x1 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "283: 32 KiB of PRG", 283, 0, 32, 0,
      { { 0x8000, 0x05 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "286: the address has what a jumper lets through", 286, 0, 8, 8,
      { { 0x8405, 0x00 }, { 0xA813, 0x00 }, { 0xA823, 0x00 } },
      { 0xF, 0xF, 0x3, 0xF }, { 0x0, 0x1, 0xA, 0xB, 0x0, 0x1, 0x0, 0x1 }, 0, 0 },
   { "289: UNROM", 289, 0, 32, 0,
      { { 0x6000, 0x02 }, { 0x6001, 0x15 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "289: 32 KiB of PRG", 289, 0, 32, 0,
      { { 0x6000, 0x01 }, { 0x6001, 0x15 } },
      { 0x28, 0x29, 0x2A, 0x2B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "293: UNROM, by 32 KiB", 293, 0, 64, 0,
      { { 0x8000, 0x53 }, { 0xC000, 0x05 } },
      { 0x58, 0x59, 0x5E, 0x5F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "293: 16 KiB of PRG", 293, 0, 64, 0,
      { { 0xA000, 0x31 }, { 0xC000, 0x0D } },
      { 0x7A, 0x7B, 0x7A, 0x7B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "294: games of 128 KiB", 294, 0, 32, 0,
      { { 0x4100, 0x02 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "303: PRG after a write to another address", 303, 0, 8, 1,
      { { 0x4A44, 0x00 }, { 0x5100, 0x00 } },
      { 0xA, 0xB, 0x4, 0x5 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "304: PRG at $6000", 304, 0, 4, 1,
      { { 0x4027, 0x01 } },
      { 0x0, 0x1, 0x2, 0x3 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0x7FF0, 0x05 },
   { "310: 8 KiB four times", 310, 0, 32, 16,
      { { 0x8000, 0x85 }, { 0xC002, 0x03 } },
      { 0xB, 0xB, 0xB, 0xB }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "312: 16 KiB of PRG", 312, 0, 16, 0,
      { { 0x6000, 0x05 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "314: 16 KiB of PRG at first", 314, 0, 128, 32,
      { { 0x5002, 0x01 } },
      { 0xE, 0xF, 0xE, 0xF }, { 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27 }, 0, 0 },
   { "314: or UNROM", 314, 0, 128, 32,
      { { 0x5000, 0x02 }, { 0x5001, 0x08 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF }, 0, 0 },
   { "319: a latch for a bit of CHR", 319, 0, 8, 16,
      { { 0x6000, 0x31 }, { 0x6004, 0x24 }, { 0x8000, 0x01 } },
      { 0x2, 0x3, 0x2, 0x3 }, { 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F }, 0, 0 },
   { "320: games of 128 or 256 KiB", 320, 0, 64, 0,
      { { 0xF0F2, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "324: until bit 3 is set", 324, 0, 64, 0,
      { { 0x8000, 0x9A }, { 0x8000, 0xF5 } },
      { 0x0, 0x1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "326: PRG and CHR by the address", 326, 0, 16, 16,
      { { 0x8000, 0x03 }, { 0xC000, 0x05 }, { 0x8012, 0x09 } },
      { 0x3, 0x0, 0x5, 0x1F }, { 0x0, 0x0, 0x9, 0x0, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "328: 2 KiB of CHR", 328, 0, 1, 1,
      { { 0x8000, 0x00 } },
      { 0x0, 0x1, 0x0, 0x1 }, { 0x0, 0x1, 0x0, 0x1, 0x0, 0x1, 0x0, 0x1 }, 0, 0 },
   { "329: 32 KiB of PRG", 329, 0, 32, 0,
      { { 0x8000, 0x05 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "330: banks 2 KiB apart", 330, 0, 16, 16,
      { { 0xE800, 0x03 }, { 0x9000, 0x09 } },
      { 0x0, 0x3, 0x0, 0x1F }, { 0x0, 0x1, 0x9, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "331: 4 KiB of CHR", 331, 0, 32, 16,
      { { 0xA000, 0x2A }, { 0xC000, 0x31 }, { 0xE000, 0x01 } },
      { 0x14, 0x15, 0x1E, 0x1F }, { 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B }, 0, 0 },
   { "332: outer banks, until locked", 332, 0, 16, 16,
      { { 0x6001, 0x25 }, { 0x6000, 0x6A }, { 0x6000, 0x00 }, { 0x8000, 0x02 } },
      { 0x14, 0x15, 0x14, 0x15 }, { 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67 }, 0, 0 },
   { "335: 16 KiB of PRG", 335, 0, 16, 16,
      { { 0x8000, 0x05 }, { 0xC000, 0x5B }, { 0xC000, 0x00 } },
      { 0xE, 0xF, 0xE, 0xF }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0, 0 },
   { "337: 32 KiB of PRG", 337, 0, 32, 0,
      { { 0x8000, 0x48 }, { 0xC000, 0x02 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "350: games after the first 512 KiB", 350, 0, 64, 1,
      { { 0x8000, 0x60 }, { 0xC000, 0x01 } },
      { 0x42, 0x43, 0x4E, 0x4F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "354: PRG at $6000", 354, 0, 64, 0,
      { { 0xF005, 0x05 }, { 0xF001, 0x12 } },
      { 0x24, 0x25, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x0A },
   { "354: 8 KiB four times", 354, 1, 64, 0,
      { { 0xE002, 0x85 } },
      { 0xB, 0xB, 0xB, 0xB }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "357: a disk that was converted", 357, 0, 8, 1,
      { { 0x4022, 0x02 }, { 0x4120, 0x01 } },
      { 0x1, 0x0, 0x5, 0x8 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "359: outer banks of PRG and CHR", 359, 0, 64, 64,
      { { 0x9000, 0x10 }, { 0x9001, 0x03 }, { 0x9003, 0x02 }, { 0x8000, 0x05 }, { 0xA001, 0x03 } },
      { 0x25, 0x20, 0x20, 0x2F }, { 0x100, 0x103, 0x100, 0x100, 0x100, 0x100, 0x100, 0x100 }, 0, 0 },
   { "360: 8 KiB four times", 360, 1, 36, 4,
      { { 0x4100, 0x00 } },
      { 0x40, 0x40, 0x40, 0x40 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "360: 16 KiB of PRG", 360, 1, 36, 32,
      { { 0x4100, 0x25 } },
      { 0xA, 0xB, 0xA, 0xB }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0, 0 },
   { "368: a disk that was converted", 368, 0, 8, 1,
      { { 0x4022, 0x04 } },
      { 0x1, 0x0, 0x6, 0x8 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "375: UNROM", 375, 0, 64, 0,
      { { 0x8A20, 0x03 }, { 0x8000, 0x05 } },
      { 0x1A, 0x1B, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "375: 32 KiB of PRG", 375, 0, 64, 0,
      { { 0x8099, 0x00 } },
      { 0xC, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "380: 32 KiB of PRG", 380, 0, 32, 0,
      { { 0x8228, 0x00 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "380: UOROM", 380, 1, 32, 0,
      { { 0x810C, 0x00 } },
      { 0x6, 0x7, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "382: 32 KiB of PRG, once", 382, 0, 64, 0,
      { { 0x802A, 0x02 }, { 0x8000, 0x01 } },
      { 0x20, 0x21, 0x22, 0x23 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "389: 16 KiB of PRG", 389, 0, 16, 16,
      { { 0x8010, 0x00 }, { 0x9012, 0x00 }, { 0xA005, 0x00 } },
      { 0xA, 0xB, 0xE, 0xF }, { 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F }, 0, 0 },
   { "390: a menu", 390, 0, 16, 16,
      { { 0x8003, 0x00 }, { 0xC039, 0x00 } },
      { 0x12, 0x13, 0x12, 0x13 }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "396: games of 128 KiB", 396, 0, 64, 0,
      { { 0xA000, 0x03 }, { 0x8000, 0x05 } },
      { 0x3A, 0x3B, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "396: the other way around", 396, 3, 64, 0,
      { { 0x8000, 0x03 }, { 0xC000, 0x05 } },
      { 0x3A, 0x3B, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "403: CNROM", 403, 0, 16, 16,
      { { 0x4100, 0x14 }, { 0x4102, 0x04 }, { 0x8000, 0x03 } },
      { 0x14, 0x15, 0x16, 0x17 }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "414: 32 KiB of PRG", 414, 0, 16, 16,
      { { 0xA018, 0x03 } },
      { 0x18, 0x19, 0x1A, 0x1B }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "416: 8 KiB four times", 416, 0, 16, 4,
      { { 0x8000, 0x2A } },
      { 0xA, 0xA, 0xA, 0xA }, { 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF }, 0, 0 },
   { "416: a disk that was converted", 416, 0, 16, 4,
      { { 0x4020, 0x03 } },
      { 0x0, 0x1, 0x5, 0x3 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "417: PRG and CHR by the address", 417, 0, 16, 32,
      { { 0x8001, 0x03 }, { 0x8012, 0x09 }, { 0x8021, 0x05 } },
      { 0x0, 0x3, 0x0, 0x1F }, { 0x0, 0x0, 0x9, 0x0, 0x0, 0x5, 0x0, 0x0 }, 0, 0 },
   { "428: a latch for bits of CHR", 428, 0, 8, 8,
      { { 0x6001, 0x47 }, { 0x6002, 0x40 }, { 0x8000, 0x00 } },
      { 0x4, 0x5, 0x4, 0x5 }, { 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37 }, 0, 0 },
   { "431: games of 128 KiB", 431, 0, 32, 0,
      { { 0x8000, 0x40 }, { 0xC000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "433: 32 KiB of PRG", 433, 0, 32, 0,
      { { 0x8000, 0x0B } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "434: games of 128 KiB", 434, 0, 32, 0,
      { { 0x6000, 0x02 }, { 0x8000, 0x03 } },
      { 0x20, 0x21, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "437: games of 128 KiB", 437, 0, 32, 0,
      { { 0x5000, 0x02 }, { 0x8000, 0x03 } },
      { 0x20, 0x21, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "463: an address that a jumper lets through", 463, 0, 16, 16,
      { { 0x5011, 0x05 }, { 0x5010, 0x04 }, { 0x5012, 0x03 }, { 0x5021, 0x01 } },
      { 0xA, 0xB, 0xA, 0xB }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "465: UNROM", 465, 0, 64, 0,
      { { 0x8620, 0x00 }, { 0x8000, 0x03 } },
      { 0x56, 0x57, 0x5E, 0x5F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "466: UNROM", 466, 0, 64, 0,
      { { 0x5008, 0x00 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "470: 32 KiB of PRG", 470, 0, 64, 0,
      { { 0x5000, 0x01 }, { 0x8000, 0x03 } },
      { 0x2C, 0x2D, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "471: the address selects", 471, 0, 8, 8,
      { { 0x8002, 0x00 } },
      { 0x8, 0x9, 0xA, 0xB }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0, 0 },
   { "486: CHR by the address", 486, 0, 8, 8,
      { { 0x8001, 0x05 }, { 0x8003, 0x09 }, { 0x8006, 0x03 } },
      { 0x3, 0x1, 0xE, 0xF }, { 0x0, 0x1, 0x4, 0x5, 0x0, 0x9, 0x0, 0x0 }, 0, 0 },
   { "487: ColorDreams", 487, 0, 16, 16,
      { { 0x4180, 0x62 }, { 0x8000, 0x51 } },
      { 0xC, 0xD, 0xE, 0xF }, { 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F }, 0, 0 },
   { "487: or NINA-03", 487, 0, 16, 16,
      { { 0x4180, 0x03 }, { 0x4100, 0x02 } },
      { 0xC, 0xD, 0xE, 0xF }, { 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77 }, 0, 0 },
   { "493: outer and inner banks", 493, 0, 32, 32,
      { { 0x6000, 0x02 }, { 0x8000, 0x31 } },
      { 0x14, 0x15, 0x16, 0x17 }, { 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F }, 0, 0 },
   { "519: until locked", 519, 0, 32, 16,
      { { 0x8189, 0x04 }, { 0x8002, 0x0B } },
      { 0x12, 0x13, 0x12, 0x13 }, { 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F }, 0, 0 },
   { "521: 16 KiB of PRG", 521, 0, 9, 1,
      { { 0x5020, 0x03 } },
      { 0x6, 0x7, 0x10, 0x11 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "526: PRG and CHR by the address", 526, 0, 16, 16,
      { { 0x8001, 0x09 }, { 0x8009, 0x03 } },
      { 0x1C, 0x3, 0x1E, 0x1F }, { 0x0, 0x9, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "535: PRG at $6000, and RAM in the middle of it", 535, 0, 8, 0,
      { { 0xF000, 0x03 }, { 0xB9F0, 0x5A } },
      { 0xC, X, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0xB9F0, 0x5A },
   { "540: 2 KiB of CHR", 540, 0, 16, 32,
      { { 0x8001, 0x03 }, { 0xA001, 0x05 }, { 0xB002, 0x09 } },
      { 0x0, 0x3, 0x0, 0x1F }, { 0x0, 0x1, 0xA, 0xB, 0x12, 0x13, 0x0, 0x1 }, 0, 0 },
   { "548: the address selects PRG", 548, 0, 8, 0,
      { { 0x4808, 0x00 }, { 0x5000, 0x00 } },
      { 0xE, 0xF, 0x6, 0x7 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "551: PRG and CHR", 551, 0, 32, 16,
      { { 0x4800, 0x02 }, { 0x4801, 0x03 }, { 0x4802, 0x02 }, { 0x4803, 0x05 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0, 0 },
   { "552: PRG with its lines in order", 552, 0, 16, 16,
      { { 0x7EFA, 0x30 }, { 0x7EF1, 0x0A } },
      { 0x3, 0x0, 0x0, 0x1F }, { 0x0, 0x1, 0xA, 0xB, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "558: 32 KiB of PRG", 558, 0, 64, 0,
      { { 0x5000, 0x02 }, { 0x5100, 0x02 }, { 0x5300, 0x04 } },
      { 0x44, 0x45, 0x46, 0x47 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "582: two banks of 16 KiB", 582, 0, 32, 0,
      { { 0x8000, 0x03 }, { 0xA000, 0x01 }, { 0xC000, 0x05 }, { 0xE000, 0x02 } },
      { 0x16, 0x17, 0x2A, 0x2B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "584: PRG and CHR", 584, 0, 16, 16,
      { { 0x4100, 0x24 }, { 0x6100, 0x03 } },
      { 0x8, 0x9, 0xA, 0xB }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "587: UNROM", 587, 0, 32, 0,
      { { 0x8000, 0x92 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "588: PRG at $6000", 588, 0, 16, 16,
      { { 0xE000, 0x35 }, { 0xF000, 0x02 } },
      { 0xC, 0xD, 0xE, 0xF }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0x7FF0, 0x0A },
   { "595: a bank, a bit at a time", 595, 0, 32, 0,
      { { 0xC000, 0x01 }, { 0xC000, 0x00 }, { 0xC000, 0x01 }, { 0xC000, 0x00 }, { 0xC000, 0x00 } },
      { 0xA, 0xB, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "598: data says which register", 598, 0, 32, 0,
      { { 0x8000, 0x91 }, { 0x8000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "605: games of 64 KiB", 605, 0, 32, 0,
      { { 0x8160, 0x00 }, { 0xC000, 0x06 } },
      { 0x1C, 0x1D, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "609: two lines of PRG from the address", 609, 0, 16, 0,
      { { 0x4100, 0x64 } },
      { 0x4, 0x5, 0x6, 0x7 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "614: 32 KiB of PRG", 614, 0, 64, 0,
      { { 0x8001, 0x5C } },
      { 0x38, 0x39, 0x3A, 0x3B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "615: 64 KiB of PRG", 615, 0, 64, 0,
      { { 0x6001, 0x2C }, { 0x8000, 0x02 } },
      { 0x5C, 0x5D, 0x5E, 0x5F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "640: 32 KiB of PRG", 640, 0, 32, 0,
      { { 0x8000, 0x10 }, { 0x8100, 0x08 }, { 0xC000, 0x04 } },
      { 0x28, 0x29, 0x2A, 0x2B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "640: four bytes of RAM", 640, 0, 32, 0,
      { { 0x5002, 0x5A }, { 0x5001, 0x11 } },
      { 0x0, 0x1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0x5002, 0x5A },
   { "356: CHR ROM, and games of 256 KiB", 356, 0, 64, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0x00 }, { 0x6000, 0x20 }, { 0x6000, 0x2F }, { 0x6000, 0x20 },
        { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x25, 0x21, 0x3E, 0x3F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "356: tiles in RAM", 356, 0, 64, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0x00 }, { 0x6000, 0x00 }, { 0x6000, 0x40 }, { 0x6000, 0x00 },
        { 0x0400, 0xEE } },
      { 0x0, 0x1, 0x3E, 0x3F }, { X, RAM, X, X, X, X, X, X }, 0, 0 },
   { "528: half of the ROM by the address", 528, 0, 32, 64,
      { { 0xC009, 0x03 }, { 0xC00A, 0x15 }, { 0xC002, 0x05 }, { 0xC008, 0x02 } },
      { 0x13, 0x25, 0x2E, 0x2F }, { 0x100, 0x101, 0x105, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0x7FF0, 0x03 },
   { "176: one kind starts in the last 512 KiB", 176, 1, 128, 64, { { 0x0041, 0 } },
      { 0xC0, 0xC1, 0xFE, 0xFF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "302: PRG by 2 KiB", 302, 0, 8, 0,
      { { 0xB002, 0x05 }, { 0xB003, 0x01 }, { 0xD000, 0x09 }, { 0x9002, 0x01 } },
      { 0x0, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0x67F0, 0x00 },
   { "305: PRG backwards, and 2 KiB at $6000", 305, 0, 2, 0,
      { { 0x9800, 0x05 } },
      { 0xFF, 0xFF, 0xFF, 0xFF }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0xFF },
   { "306: the address has the bank at $6000", 306, 0, 8, 0,
      { { 0xD94F, 0x00 } },
      { 0xC, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x03 },
   { "307: RAM within PRG", 307, 0, 8, 0,
      { { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x03 }, { 0x8001, 0x01 }, { 0xB123, 0x5A } },
      { 0x5, X, 0x0, 0xF }, { X, X, X, X, X, X, X, X }, 0xB123, 0x5A },
   { "309: one bank of PRG", 309, 0, 8, 0,
      { { 0x8000, 0x05 }, { 0xF000, 0x08 } },
      { 0x5, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "325: an MMC3 with lines swapped", 325, 0, 8, 16,
      { { 0x8000, 0x06 }, { 0x8008, 0x09 }, { 0x8000, 0x02 }, { 0x8008, 0x25 } },
      { 0x5, 0x1, 0xE, 0xF }, { 0x0, 0x1, 0x20, 0x21, 0x7, 0x5, 0x24, 0x25 }, 0, 0 },
   { "346: two addresses", 346, 0, 4, 1,
      { { 0xE0A0, 0x00 } },
      { 0x0, 0x1, 0x2, 0x3 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "347: RAM and PRG in small pieces", 347, 0, 4, 0,
      { { 0x8003, 0x00 }, { 0x9005, 0x00 }, { 0xCD23, 0x5A } },
      { 0x4, X, 0x6, 0x7 }, { X, X, X, X, X, X, X, X }, 0xCD23, 0x5A },
   { "369: 32 KiB of PRG", 369, 0, 32, 48,
      { { 0x4100, 0x01 } },
      { 0x4, 0x5, 0x6, 0x7 }, { 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF }, 0, 0 },
   { "369: a game that was on disk", 369, 0, 32, 48,
      { { 0x4100, 0x13 }, { 0xE000, 0x05 } },
      { 0xC, 0xD, 0xD, 0xF }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0x7FF0, 0x0E },
   { "369: a game of 128 KiB", 369, 0, 32, 48,
      { { 0x4100, 0x37 }, { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x02 }, { 0x8001, 0x09 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x89, 0x85, 0x86, 0x87 }, 0, 0 },
   { "369: or of 256 KiB", 369, 0, 32, 48,
      { { 0x4100, 0xFF }, { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x02 }, { 0x8001, 0x09 } },
      { 0x25, 0x21, 0x3E, 0x3F }, { 0x100, 0x101, 0x102, 0x103, 0x109, 0x105, 0x106, 0x107 }, 0, 0 },
   { "373: the first half of PRG twice", 373, 0, 64, 64,
      { { 0xA001, 0x80 }, { 0x6000, 0x10 }, { 0x6000, 0x20 }, { 0x6000, 0x2F }, { 0x6000, 0x30 },
        { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x25, 0x21, 0x27, 0x23 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "392: a game after the menu", 392, 0, 24, 16,
      { { 0xA001, 0x80 }, { 0x6000, 0x11 }, { 0x6000, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "394: an MMC3", 394, 0, 64, 128,
      { { 0x5001, 0x0B }, { 0x5003, 0x90 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x65, 0x61, 0x7E, 0x7F }, { 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307 }, 0, 0 },
   { "394: or 32 KiB of PRG", 394, 0, 64, 128,
      { { 0x5001, 0x01 }, { 0x5003, 0x16 } },
      { 0x2C, 0x2D, 0x2E, 0x2F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "394: or a J.Y. chip", 394, 0, 64, 128,
      { { 0x5003, 0x18 }, { 0x5001, 0x11 }, { 0xD000, 0x02 }, { 0x8000, 0x03 }, { 0x9000, 0x05 } },
      { 0x33, 0x30, 0x30, 0x3F }, { 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F }, 0, 0 },
   { "406: an MMC3 with $8000 and $E000 swapped", 406, 1, 16, 16,
      { { 0xE000, 0x06 }, { 0xE001, 0x05 } },
      { 0x5, 0x1, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "406: or on other lines", 406, 0, 16, 16,
      { { 0x8000, 0x06 }, { 0x8002, 0x05 } },
      { 0x5, 0x1, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "411: an MMC3", 411, 0, 64, 64,
      { { 0x5801, 0x4D }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x35, 0x31, 0x3E, 0x3F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "411: or 32 KiB of PRG", 411, 0, 64, 64,
      { { 0x5800, 0x47 }, { 0x5801, 0x08 } },
      { 0x18, 0x19, 0x1A, 0x1B }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "413: PRG and CHR by the data", 413, 0, 8, 8,
      { { 0xE000, 0x45 }, { 0xE000, 0x86 }, { 0xF000, 0xC3 }, { 0xF000, 0x03 } },
      { 0x5, 0x6, 0x3, 0x4 }, { 0xC, 0xD, 0xE, 0xF, 0x34, 0x35, 0x36, 0x37 }, 0x7FF0, 0x03 },
   { "418: nametables by a bank of CHR", 418, 0, 8, 0,
      { { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x05 }, { 0x8001, 0x01 } },
      { 0x5, 0x1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "445: an MMC3", 445, 0, 64, 64,
      { { 0x5000, 0x20 }, { 0x5001, 0x04 }, { 0x5002, 0x1B }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x25, 0x21, 0x2E, 0x2F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "445: or a VRC4", 445, 0, 64, 64,
      { { 0x5000, 0x20 }, { 0x5001, 0x04 }, { 0x5002, 0x1B }, { 0x5003, 0x10 }, { 0x8000, 0x03 },
        { 0xB000, 0x05 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { 0x5, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "445: or CNROM", 445, 0, 64, 64,
      { { 0x5000, 0x25 }, { 0x5001, 0x04 }, { 0x5002, 0x2D }, { 0x5003, 0x20 }, { 0x8000, 0x03 } },
      { 0x24, 0x25, 0x26, 0x27 }, { 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F }, 0, 0 },
   { "451: the address selects the game", 451, 0, 32, 16,
      { { 0xE002, 0x00 } },
      { 0x0, 0x18, 0x28, 0x30 }, { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47 }, 0, 0 },
   { "452: RAM in place of PRG", 452, 1, 32, 0,
      { { 0xC40A, 0x00 }, { 0xC123, 0x5A } },
      { 0xA, 0xB, X, 0xB }, { X, X, X, X, X, X, X, X }, 0xC123, 0x5A },
   { "452: also by the data", 452, 0, 32, 0,
      { { 0xC014, 0x18 }, { 0xA123, 0x5A } },
      { 0xA, X, 0xA, 0xB }, { X, X, X, X, X, X, X, X }, 0xA123, 0x5A },
   { "472: games of 128 KiB", 472, 0, 16, 32,
      { { 0xA001, 0x80 }, { 0x6000, 0x30 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "476: 32 KiB of PRG", 476, 0, 32, 0,
      { { 0x5000, 0x05 }, { 0x5200, 0x04 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "495: 4 KiB of CHR", 495, 0, 8, 8,
      { { 0x8000, 0x03 }, { 0xE000, 0x45 }, { 0xE800, 0x06 } },
      { 0x3, 0x0, 0x0, 0xF }, { 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B }, 0, 0 },
   { "522: RAM at $C000", 522, 0, 8, 0,
      { { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0xC123, 0x5A } },
      { 0x5, 0x0, X, 0xF }, { X, X, X, X, X, X, X, X }, 0xC123, 0x5A },
   { "523: CHR by 2 KiB", 523, 0, 32, 32,
      { { 0x8000, 0x00 }, { 0x8001, 0x08 }, { 0x8000, 0x02 }, { 0x8001, 0x05 } },
      { 0x0, 0x1, 0x3E, 0x3F }, { 0x10, 0x11, 0x4, 0x5, 0xA, 0xB, 0xC, 0xD }, 0, 0 },
   { "539: RAM and PRG in small pieces", 539, 0, 8, 1,
      { { 0xA000, 0x03 }, { 0xD123, 0x5A } },
      { 0xC, 0x3, X, 0xF }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0xD123, 0x5A },
   { "553: half of it is one byte", 553, 0, 1, 1,
      { { 0x8000, 0x00 } },
      { 0x3A, 0x3A, 0x0, 0x1 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0x9123, 0x3A },
   { "555: some of CHR is RAM", 555, 0, 16, 32,
      { { 0x5800, 0x02 }, { 0x8000, 0x02 }, { 0x8001, 0x41 }, { 0x1000, 0xEE } },
      { 0x0, 0x1, 0x16, 0x17 }, { 0x0, 0x1, 0x2, 0x3, RAM, 0x5, 0x6, 0x7 }, 0, 0 },
   { "555: PRG by 64 KiB, and more RAM", 555, 0, 32, 32,
      { { 0x5800, 0x04 }, { 0x5123, 0x5A }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x25, 0x21, 0x26, 0x27 }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0x5123, 0x5A },
   { "556: an MMC3", 556, 0, 64, 128,
      { { 0x5000, 0x00 }, { 0x5000, 0x10 }, { 0x5000, 0x1F }, { 0x5000, 0x30 }, { 0x8000, 0x06 },
        { 0x8001, 0x05 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "556: or a VRC4", 556, 0, 64, 128,
      { { 0x5000, 0x00 }, { 0x5000, 0x10 }, { 0x5000, 0x9F }, { 0x5000, 0x30 }, { 0x8000, 0x05 },
        { 0xB00A, 0x03 } },
      { 0x15, 0x10, 0x1E, 0x1F }, { 0x100, 0x103, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107 }, 0, 0 },
   { "557: nametables by a bank of CHR", 557, 0, 8, 0,
      { { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x05 }, { 0x8001, 0x20 } },
      { 0x5, 0x1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "613: an MMC1 at first", 613, 0, 16, 32,
      { { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 } },
      { 0x6, 0x7, 0xE, 0xF }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "351: an MMC3", 351, 0, 32, 32,
      { { 0x5000, 0x40 }, { 0x5001, 0x40 }, { 0x5002, 0x24 }, { 0x8000, 0x06 }, { 0x8001, 0x05 },
        { 0x8000, 0x02 }, { 0x8001, 0x09 } },
      { 0x25, 0x21, 0x2E, 0x2F }, { 0x80, 0x81, 0x82, 0x83, 0x89, 0x85, 0x86, 0x87 }, 0, 0 },
   { "351: or a VRC4", 351, 0, 32, 32,
      { { 0x5002, 0x24 }, { 0x5001, 0x40 }, { 0x5000, 0x43 }, { 0x8000, 0x03 }, { 0xB000, 0x05 },
        { 0xB00A, 0x02 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { 0x85, 0x82, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "351: with lines elsewhere", 351, 0, 32, 32,
      { { 0x5000, 0x03 }, { 0x8000, 0x03 }, { 0xB000, 0x05 }, { 0xB004, 0x02 } },
      { 0x3, 0x0, 0x1E, 0x1F }, { 0x5, 0x2, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "351: or an MMC1", 351, 0, 32, 32,
      { { 0x5000, 0x02 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "351: or 8 KiB of PRG four times", 351, 0, 32, 32,
      { { 0x5001, 0x16 }, { 0x5000, 0x24 }, { 0x5002, 0x5C } },
      { 0xB, 0xB, 0xB, 0xB }, { 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F }, 0, 0 },
   { "514: 32 KiB of PRG", 514, 0, 16, 0,
      { { 0x8000, 0xC5 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "518: 16 KiB of PRG", 518, 0, 16, 0,
      { { 0x5000, 0x05 }, { 0x5200, 0x02 } },
      { 0xA, 0xB, 0x0, 0x1 }, { X, X, X, X, X, X, X, X }, 0x5300, 0x8F },
   { "518: or 32 KiB", 518, 0, 16, 0,
      { { 0x5000, 0x05 }, { 0x5200, 0x05 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0x5600, 0x00 },
   { "542: a VRC4 with PRG at $6000", 542, 0, 16, 32,
      { { 0x8000, 0x05 }, { 0xB000, 0x03 }, { 0xB001, 0x01 } },
      { 0x5, 0x0, 0x1E, 0x1F }, { 0x13, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0x7FF0, 0x0F },
   { "24: a register at any of four addresses", 24, -1, 8, 8, { { 0x8002, 3 }, { 0xC001, 5 } },
      { 6, 7, 5, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "543: an MMC1, and a register by bits", 543, 0, 64, 0,
      { { 0x5000, 0x08 }, { 0x5000, 0x00 }, { 0x5000, 0x08 }, { 0x5000, 0x00 }, { 0xE000, 0x01 },
        { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 }, { 0xE000, 0x00 } },
      { 0x26, 0x27, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "446: the menu", 446, 0, 32, 32,
      { { 0x5001, 0x08 }, { 0x5006, 0x03 } },
      { 0x8, 0x9, 0x3E, 0x3F }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "446: UNROM", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x03 }, { 0x5000, 0x80 },
        { 0x8000, 0x05 } },
      { 0x1A, 0x1B, 0x1E, 0x1F }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "446: BNROM", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x03 }, { 0x5000, 0x82 },
        { 0x8000, 0x02 } },
      { 0x18, 0x19, 0x1A, 0x1B }, { 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F }, 0, 0 },
   { "446: CNROM", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xFC }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x83 },
        { 0x8000, 0x02 } },
      { 0x10, 0x11, 0x12, 0x13 }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0, 0 },
   { "446: CNROM with a latch at $6000", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xFC }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x8E },
        { 0x6000, 0x01 } },
      { 0x10, 0x11, 0x12, 0x13 }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0, 0 },
   { "446: AOROM", 446, 1, 32, 32,
      { { 0x5001, 0x20 }, { 0x5003, 0xE0 }, { 0x5004, 0x20 }, { 0x5006, 0x02 }, { 0x5000, 0x84 },
        { 0x8000, 0x05 } },
      { 0x34, 0x35, 0x36, 0x37 }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0, 0 },
   { "446: GNROM", 446, 1, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x88 },
        { 0x8000, 0x21 } },
      { 0x18, 0x19, 0x1A, 0x1B }, { 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF }, 0, 0 },
   { "446: 16 KiB of PRG and 8 KiB of CHR", 446, 1, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x8B },
        { 0x8000, 0x25 } },
      { 0x14, 0x15, 0x1E, 0x1F }, { 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF }, 0, 0 },
   { "446: an MMC1", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x81 },
        { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F }, 0, 0 },
   { "446: an MMC3", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x84 },
        { 0x8000, 0x06 }, { 0x8001, 0x05 }, { 0x8000, 0x02 }, { 0x8001, 0x49 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0xC9, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: a VRC4", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x88 },
        { 0x8000, 0x05 }, { 0xB000, 0x03 }, { 0xB005, 0x02 } },
      { 0x15, 0x10, 0x1E, 0x1F }, { 0xA3, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: with its lines swapped", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x8A },
        { 0x8000, 0x05 }, { 0xB000, 0x03 }, { 0xB00A, 0x02 } },
      { 0x15, 0x10, 0x1E, 0x1F }, { 0xA3, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: a VRC2 with CHR by twice as much", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x87 },
        { 0x8000, 0x05 }, { 0xB000, 0x06 }, { 0xB002, 0x02 } },
      { 0x15, 0x10, 0x1E, 0x1F }, { 0x93, 0x80, 0x81, 0x81, 0x82, 0x82, 0x83, 0x83 }, 0, 0 },
   { "446: a VRC6", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x89 },
        { 0x8002, 0x03 }, { 0xC000, 0x09 }, { 0xD001, 0x42 } },
      { 0x16, 0x17, 0x19, 0x1F }, { 0x80, 0xC2, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: a VRC7", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x8D },
        { 0x8010, 0x03 }, { 0x9000, 0x09 }, { 0xA010, 0x42 } },
      { 0x10, 0x13, 0x19, 0x1F }, { 0x80, 0xC2, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: a VRC3", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x00 }, { 0x5000, 0x8C },
        { 0xF000, 0x03 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "446: an MMC2", 446, 1, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x00 }, { 0x5006, 0x00 }, { 0x5000, 0x89 },
        { 0xA000, 0x05 }, { 0xB000, 0x09 }, { 0xC000, 0x09 } },
      { 0x15, 0x1D, 0x1E, 0x1F }, { 0x24, 0x25, 0x26, 0x27, 0x0, 0x1, 0x2, 0x3 }, 0, 0 },
   { "446: an MMC3 with an outer register", 446, 1, 32, 32,
      { { 0x5001, 0x00 }, { 0x5003, 0xE0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x99 },
        { 0xA001, 0x80 }, { 0x6000, 0x01 }, { 0x8000, 0x06 }, { 0x8001, 0x05 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "446: an H3001", 446, 3, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x00 }, { 0x5006, 0x00 }, { 0x5000, 0x81 },
        { 0xA000, 0x03 }, { 0xB002, 0x42 } },
      { 0x10, 0x13, 0x1E, 0x1F }, { 0x0, 0x1, 0x42, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "446: an FME-7", 446, 4, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x82 },
        { 0x8000, 0x09 }, { 0xA000, 0x03 }, { 0x8000, 0x02 }, { 0xA000, 0x42 } },
      { 0x13, 0x10, 0x10, 0x1F }, { 0x80, 0x80, 0xC2, 0x80, 0x80, 0x80, 0x80, 0x80 }, 0, 0 },
   { "446: nothing after a game was selected", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5004, 0x20 }, { 0x5006, 0x80 }, { 0x5000, 0x84 },
        { 0x5000, 0x80 }, { 0x5001, 0x00 } },
      { 0x10, 0x11, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0, 0 },
   { "468: an MMC1", 468, 0, 32, 0,
      { { 0x5701, 0x00 }, { 0x5700, 0x02 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xE000, 0x00 } },
      { 0x6, 0x7, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: SUROM", 468, 0, 64, 0,
      { { 0x5701, 0x02 }, { 0x5700, 0x10 }, { 0xA000, 0x00 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 }, { 0xA000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 }, { 0xE000, 0x00 } },
      { 0x66, 0x67, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: AOROM", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x42 }, { 0x8000, 0x02 } },
      { 0x28, 0x29, 0x2A, 0x2B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: discrete logic of 32 KiB", 468, 0, 32, 0,
      { { 0x5701, 0x00 }, { 0x5700, 0x50 }, { 0xE000, 0x03 } },
      { 0xC, 0xD, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: or 16 KiB", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x53 }, { 0xE000, 0x03 } },
      { 0x2E, 0x2F, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: one bank at $C000", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x78 }, { 0xE000, 0x03 } },
      { 0x2C, 0x2D, 0x2B, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: a register for PRG, one for CHR", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x92 }, { 0xC000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: UNROM", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x9A }, { 0xC000, 0x03 } },
      { 0x26, 0x27, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: UNROM of 512 KiB", 468, 0, 64, 0,
      { { 0x5701, 0x02 }, { 0x5700, 0xB0 }, { 0xC000, 0x03 } },
      { 0x46, 0x47, 0x7E, 0x7F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: GNROM", 468, 0, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0xC0 }, { 0xC000, 0x01 } },
      { 0x24, 0x25, 0x26, 0x27 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: registers at $5000", 468, 0, 32, 0,
      { { 0x5701, 0x00 }, { 0x5700, 0xE0 }, { 0x5000, 0x02 }, { 0x5200, 0x01 }, { 0x5300, 0x04 } },
      { 0x8, 0x9, 0xA, 0xB }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: an MMC3 with 64 KiB", 468, 1, 32, 0,
      { { 0x5701, 0x01 }, { 0x5702, 0x03 }, { 0x5700, 0x0E }, { 0x8000, 0x06 }, { 0x8001, 0x02 } },
      { 0x2A, 0x29, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: a VRC4", 468, 2, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x12 }, { 0x8000, 0x03 } },
      { 0x23, 0x20, 0x2E, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: a VRC1", 468, 4, 32, 0,
      { { 0x5701, 0x01 }, { 0x5700, 0x0E }, { 0xA000, 0x05 }, { 0xC000, 0x03 } },
      { 0x20, 0x25, 0x23, 0x2F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "561: two banks of 8 KiB", 561, 6, 8, 1,
      { { 0x8000, 0x53 } },
      { 0x3, 0x5, 0xE, 0xF }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "561: an even one and an odd one", 561, 7, 8, 1,
      { { 0x8000, 0x43 } },
      { 0x2, 0x5, 0xE, 0xF }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "561: 16 KiB at $C000", 561, 3, 16, 4,
      { { 0x8000, 0x25 } },
      { 0x1E, 0x1F, 0xA, 0xB }, { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 }, 0, 0 },
   { "562: PRG by 8 KiB", 562, 0, 16, 4,
      { { 0x43FC, 0x00 }, { 0x8000, 0x14 }, { 0xA000, 0x18 } },
      { 0x5, 0x6, 0xE, 0xF }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "562: CHR by 1 KiB", 562, 0, 16, 4,
      { { 0x4411, 0x40 }, { 0x4402, 0x09 }, { 0x4407, 0x12 } },
      { 0x0, 0x1, 0xE, 0xF }, { 0x0, 0x1, 0x9, 0x3, 0x4, 0x5, 0x6, 0x12 }, 0x4407, 0x12 },
   { "594: PRG at $6000", 594, 0, 64, 64,
      { { 0x9000, 0x05 }, { 0xB000, 0x40 } },
      { 0x40, 0x41, 0x7E, 0x7F }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0x7FF0, 0x45 },
   { "594: CHR of 512 KiB", 594, 0, 64, 64,
      { { 0x8000, 0x02 }, { 0x8001, 0x09 } },
      { 0x0, 0x1, 0x3E, 0x3F }, { 0x0, 0x1, 0x2, 0x3, 0x109, 0x105, 0x106, 0x107 }, 0, 0 },
   { "342: the menu, and 32 KiB by its registers", 342, 0, 64, 0,
      { { 0x5001, 0x04 }, { 0x5003, 0xE0 }, { 0x5005, 0x14 } },
      { 0x8, 0x9, 0xA, 0xB }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: nothing by them once locked", 342, 0, 64, 0,
      { { 0x5001, 0x04 }, { 0x5007, 0x80 }, { 0x5001, 0x08 } },
      { 0x8, 0x9, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: UNROM", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x00 }, { 0x5004, 0x00 }, { 0x5006, 0x01 },
        { 0x5007, 0x83 }, { 0x8000, 0x03 } },
      { 0x16, 0x17, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: AOROM", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0xE0 }, { 0x5004, 0x00 }, { 0x5006, 0x08 },
        { 0x5007, 0x83 }, { 0x8000, 0x01 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: an MMC1", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x00 }, { 0x5004, 0x00 }, { 0x5006, 0x10 },
        { 0x5007, 0x83 }, { 0xE000, 0x01 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 } },
      { 0x10, 0x11, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: an MMC2", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0xA0 }, { 0x5006, 0x11 },
        { 0x5007, 0x83 }, { 0xA000, 0x05 } },
      { 0x15, 0x1D, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: an MMC3", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0x40 }, { 0x5006, 0x14 },
        { 0x5007, 0x83 }, { 0x8000, 0x46 }, { 0x8001, 0x05 }, { 0x8000, 0x47 }, { 0x8001, 0x06 } },
      { 0x1E, 0x16, 0x15, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: a VRC4", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0xE0 }, { 0x5006, 0x98 },
        { 0x5007, 0x83 }, { 0x8000, 0x05 }, { 0x9002, 0x02 }, { 0xA000, 0x06 } },
      { 0x1E, 0x16, 0x15, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: an FME-7 with PRG at $6000", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0xE0 }, { 0x5006, 0x19 },
        { 0x5007, 0x83 }, { 0x8000, 0x08 }, { 0xA000, 0x05 }, { 0x8000, 0x0A }, { 0xA000, 0x06 } },
      { 0x10, 0x16, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0x7FF0, 0x15 },
   { "342: registers at $5000", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0xE0 }, { 0x5004, 0x00 }, { 0x5006, 0x06 },
        { 0x5007, 0x83 }, { 0x5000, 0x02 }, { 0x5200, 0x00 } },
      { 0x18, 0x19, 0x1A, 0x1B }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: one at $4100", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0xE0 }, { 0x5004, 0x00 }, { 0x5006, 0x1B },
        { 0x5007, 0x83 }, { 0x4100, 0x08 } },
      { 0x14, 0x15, 0x16, 0x17 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: PRG in the middle by a register of 83", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x00 }, { 0x5004, 0x00 }, { 0x5006, 0x03 },
        { 0x5007, 0xC3 }, { 0x8100, 0x10 }, { 0x8300, 0x03 }, { 0x8301, 0x04 }, { 0x8302, 0x05 } },
      { 0x13, 0x14, 0x15, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: MMC5 banks", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0xE0 }, { 0x5006, 0x0F },
        { 0x5007, 0x83 }, { 0x5115, 0x04 }, { 0x5116, 0x07 }, { 0x5117, 0x06 } },
      { 0x14, 0x15, 0x17, 0x16 }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: a product", 342, 0, 64, 0,
      { { 0x5001, 0x08 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5004, 0xE0 }, { 0x5006, 0x0D },
        { 0x5007, 0x83 }, { 0x5800, 0x07 }, { 0x5801, 0x09 } },
      { 0x10, 0x11, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0x5800, 0x3F },
   { "256: its own registers", 256, 0, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 }, { 0x4107, 0x04 }, { 0x4108, 0x05 }, { 0x4109, 0x06 } },
      { 0x4, 0x5, 0x1E, 0x1F }, { 0x20, 0x21, 0x22, 0x23, 0x10, 0x12, 0x15, 0x16 }, 0, 0 },
   { "256: three banks of PRG, and swapped halves", 256, 0, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 }, { 0x4107, 0x04 }, { 0x4108, 0x05 }, { 0x4109, 0x06 }, { 0x410B, 0x40 },
        { 0x4105, 0xC0 } },
      { 0x6, 0x5, 0x4, 0x1F }, { 0x10, 0x12, 0x15, 0x16, 0x20, 0x21, 0x22, 0x23 }, 0, 0 },
   { "256: outer banks", 256, 0, 64, 64,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 }, { 0x410A, 0x50 }, { 0x410B, 0x02 }, { 0x4107, 0x04 }, { 0x2018, 0x10 },
        { 0x201A, 0x43 }, { 0x201A, 0x41 } },
      { 0x54, 0x50, 0x5E, 0x5F }, { 0x120, 0x121, 0x122, 0x123, 0x110, 0x112, 0x115, 0x116 }, 0, 0 },
   { "256: or those of an MMC3", 256, 0, 16, 16,
      { { 0x8000, 0x46 }, { 0x8001, 0x05 }, { 0x8000, 0x02 }, { 0x8001, 0x09 }, { 0x8000, 0x00 },
        { 0x8001, 0x07 } },
      { 0x5, 0x0, 0x1E, 0x1F }, { 0x6, 0x7, 0x0, 0x1, 0x9, 0x0, 0x0, 0x0 }, 0, 0 },
   { "256: unless they are off", 256, 0, 16, 16,
      { { 0x410B, 0x08 }, { 0x8000, 0x46 }, { 0x8001, 0x05 }, { 0x8000, 0x02 }, { 0x8001, 0x09 } },
      { 0x0, 0x0, 0x1E, 0x1F }, { 0x0, 0x1, 0x0, 0x1, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "256: other registers of CHR", 256, 1, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 }, { 0x8000, 0x01 }, { 0x8001, 0x09 } },
      { 0x0, 0x0, 0x1E, 0x1F }, { 0x16, 0x17, 0x14, 0x15, 0x12, 0x10, 0x9, 0x21 }, 0, 0 },
   { "256: of PRG", 256, 2, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 }, { 0x4107, 0x04 }, { 0x4108, 0x05 }, { 0x8000, 0x07 }, { 0x8001, 0x09 } },
      { 0x9, 0x4, 0x1E, 0x1F }, { 0x20, 0x21, 0x22, 0x23, 0x10, 0x12, 0x15, 0x16 }, 0, 0 },
   { "256: and three more kinds", 256, 3, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 } },
      { 0x0, 0x0, 0x1E, 0x1F }, { 0x12, 0x13, 0x10, 0x11, 0x21, 0x23, 0x16, 0x15 }, 0, 0 },
   { "256: the second of them", 256, 4, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 } },
      { 0x0, 0x0, 0x1E, 0x1F }, { 0x16, 0x17, 0x12, 0x13, 0x15, 0x23, 0x10, 0x21 }, 0, 0 },
   { "256: the third", 256, 5, 16, 16,
      { { 0x2012, 0x10 }, { 0x2013, 0x12 }, { 0x2014, 0x15 }, { 0x2015, 0x16 }, { 0x2016, 0x21 },
        { 0x2017, 0x23 } },
      { 0x0, 0x0, 0x1E, 0x1F }, { 0x16, 0x17, 0x14, 0x15, 0x12, 0x10, 0x23, 0x21 }, 0, 0 },
   { "408: UNROM", 408, 0, 16, 16,
      { { 0x410B, 0x30 }, { 0xC000, 0x03 } },
      { 0x6, 0x7, 0x1E, 0x1F }, { 0x0, 0x1, 0x0, 0x1, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "408: an MMC1", 408, 0, 16, 16,
      { { 0x410B, 0x20 }, { 0x8000, 0x00 }, { 0x8000, 0x00 }, { 0x8000, 0x01 }, { 0x8000, 0x01 },
        { 0x8000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x01 }, { 0xA000, 0x00 }, { 0xA000, 0x00 },
        { 0xA000, 0x00 }, { 0xC000, 0x00 }, { 0xC000, 0x00 }, { 0xC000, 0x01 }, { 0xC000, 0x00 },
        { 0xC000, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x00 }, { 0xE000, 0x01 }, { 0xE000, 0x00 },
        { 0xE000, 0x00 } },
      { 0xA, 0xB, 0x1E, 0x1F }, { 0xC, 0xD, 0xE, 0xF, 0x10, 0x11, 0x12, 0x13 }, 0, 0 },
   { "436: outer banks by two lines", 436, 0, 128, 32,
      { { 0x4100, 0x40 }, { 0x410F, 0x00 }, { 0x4107, 0x04 } },
      { 0x4, 0x0, 0x3E, 0x3F }, { 0x0, 0x1, 0x0, 0x1, 0x0, 0x0, 0x0, 0x0 }, 0, 0 },
   { "383: a read takes a line of PRG", 383, 0, 16, 16,
      { { 0x8100, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x08 }, { 0x8000, 0x07 }, { 0x8001, 0x0B } },
      { 0x8, 0xB, 0xE, 0xF }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "383: or takes it back", 383, 0, 16, 16,
      { { 0xA100, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x09 }, { 0x8000, 0x07 }, { 0x8001, 0x02 } },
      { 0x9, 0x6, 0x6, 0x7 }, { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7 }, 0, 0 },
   { "383: but not in the other games", 383, 0, 32, 32,
      { { 0x8110, 0x00 }, { 0x8000, 0x06 }, { 0x8001, 0x09 }, { 0x8000, 0x07 }, { 0x8001, 0x02 },
        { 0x8000, 0x02 }, { 0x8001, 0x85 } },
      { 0x19, 0x12, 0x1E, 0x1F }, { 0x80, 0x81, 0x82, 0x83, 0x85, 0x85, 0x86, 0x87 }, 0, 0 },
   { "383: the last one has halves swapped, and PRG at $6000", 383, 0, 32, 32,
      { { 0x8130, 0x06 }, { 0x8001, 0x09 }, { 0x8000, 0x07 }, { 0x8001, 0x02 } },
      { 0x3E, 0x3F, 0x39, 0x32 }, { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 }, 0x7FF0, 0x3B },
   { "554: a bank by a place that is read", 554, 0, 8, 16,
      { { 0x0041, 0x00 } },
      { 0xA, 0xB, 0x6, 0x7 }, { 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77 }, 0xCABA, 0x00 },
   { "554: that is also at $6000", 554, 0, 8, 16,
      { { 0x0041, 0x00 } },
      { 0xA, 0xB, 0x6, 0x7 }, { 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F }, 0x7FF0, 0x0F }
};

/* The CHR register is not written by the game the state is loaded into. */
static const case_t saved = { "114: a state has both registers", 114, 0, 16, 64,
   { { 0x6001, 1 }, { 0xA000, 6 }, { 0xC000, 9 } },
   { X, X, X, X }, { X, X, X, X, 0x109, X, X, X }, 0, 0 };
static const case_t other = { "", 114, 0, 16, 64, { { 0x6001, 0 } },
   { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };

static const case_t saved_90 = { "90: a state has CHR banks above 255", 90, -1, 16, 64,
   { { 0xD000, 0x18 }, { 0xD003, 0x20 }, { 0x9002, 5 }, { 0xA002, 1 } },
   { X, X, X, X }, { X, X, 0x105, X, X, X, X, X }, 0, 0 };
static const case_t other_90 = { "", 90, -1, 16, 64, { { 0x8000, 0 } },
   { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };

/* $E001 with a latch of 0 */
static const case_t mmc3a = { "", 12, 0, 16, 32,
   { { 0xC000, 0 }, { 0xC001, 0 }, { 0xE001, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
static const case_t mmc3  = { "", 4, -1, 16, 32,
   { { 0xC000, 0 }, { 0xC001, 0 }, { 0xE001, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };

/* the MMC3 is left with one coming */
static const case_t vrc2  = { "", 116, 0, 16, 32,
   { { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 }, { 0x4100, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
static const case_t back  = { "", 116, 0, 16, 32,
   { { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 }, { 0x4100, 0 }, { 0x4100, 1 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };

/* where the first PRG bank would be is whether there is an interrupt */
static const case_t irqs[] = {
   { "383: the counter of its MMC3", 383, 0, 16, 16,
      { { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "256: a counter of its own", 256, 0, 16, 0,
      { { 0x4101, 20 }, { 0x4102, 0 }, { 0x4104, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "256: with nothing to count", 256, 0, 16, 0,
      { { 0x4101, 0 }, { 0x4102, 0 }, { 0x4104, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "256: the end of its samples", 256, 0, 16, 0,
      { { 0x4030, 0x10 }, { 0x4012, 0x40 }, { 0x4013, 1 }, { 0x4015, 0x10 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: the counter of an MMC3", 342, 0, 16, 0,
      { { 0x5003, 0x80 }, { 0x5006, 0x14 }, { 0x5007, 0x80 }, { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: of an FME-7", 342, 0, 16, 0,
      { { 0x5003, 0x80 }, { 0x5006, 0x19 }, { 0x5007, 0x80 }, { 0x8000, 14 }, { 0xA000, 0 }, { 0x8000, 15 },
        { 0xA000, 8 }, { 0x8000, 13 }, { 0xA000, 0x81 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: which can count without telling", 342, 0, 16, 0,
      { { 0x5003, 0x80 }, { 0x5006, 0x19 }, { 0x5007, 0x80 }, { 0x8000, 14 }, { 0xA000, 0 }, { 0x8000, 15 },
        { 0xA000, 8 }, { 0x8000, 13 }, { 0xA000, 0x80 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "342: none of one that wasn't selected", 342, 0, 16, 0,
      { { 0x5003, 0x80 }, { 0x5006, 0x01 }, { 0x5007, 0x80 }, { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "446: the counter of its MMC3", 446, 0, 32, 32,
      { { 0x5000, 0x84 }, { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "446: none after its menu took over", 446, 0, 32, 32,
      { { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "446: the counter of its FME-7", 446, 4, 32, 32,
      { { 0x5000, 0x82 }, { 0x8000, 14 }, { 0xA000, 0 }, { 0x8000, 15 }, { 0xA000, 8 }, { 0x8000, 13 }, { 0xA000, 0x81 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: one after 4096 cycles", 468, 0, 32, 0,
      { { 0x5700, 0x70 }, { 0xA000, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "468: none once off", 468, 0, 32, 0,
      { { 0x5700, 0x70 }, { 0xA000, 0 }, { 0x8000, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "561: counts up", 561, 0, 8, 1,
      { { 0x4100, 0 }, { 0x4101, 0xF0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "562: counts up to a number", 562, 0, 8, 1,
      { { 0x440D, 0 }, { 0x440C, 0 }, { 0x440C, 0x90 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "40: an interrupt", 40, -1, 4, 1,
      { { 0xA000, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "40: none once off", 40, -1, 4, 1,
      { { 0xA000, 0x0 }, { 0x8000, 0x0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "42: an interrupt", 42, -1, 8, 16,
      { { 0xE002, 0x2 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "43: an interrupt", 43, -1, 5, 1,
      { { 0x4122, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "50: an interrupt", 50, -1, 8, 0,
      { { 0x4120, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "56: an interrupt", 56, -1, 8, 16,
      { { 0xB000, 0x8 }, { 0xC000, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "142: an interrupt", 142, -1, 8, 0,
      { { 0xB000, 0x8 }, { 0xC000, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "83: counts up", 83, 0, 16, 32,
      { { 0x8100, 0x80 }, { 0x8201, 0xF0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "83: counts scanlines down", 83, 0, 16, 32,
      { { 0x8318, 0x40 }, { 0x8100, 0xC0 }, { 0x8200, 0x40 }, { 0x8201, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "83: none if not armed", 83, 0, 16, 32,
      { { 0x8100, 0x40 }, { 0x8201, 0x10 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "91: an interrupt after eight scanlines", 91, 0, 32, 64,
      { { 0x7006, 0x0 }, { 0x7007, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "91: an interrupt after a count", 91, 1, 16, 64,
      { { 0x6007, 0x20 }, { 0x7006, 0x0 }, { 0x7007, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "106: an interrupt", 106, -1, 16, 16,
      { { 0x800E, 0x0 }, { 0x800F, 0xF0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "117: an interrupt", 117, -1, 16, 32,
      { { 0xC001, 0x9 }, { 0xC003, 0x0 }, { 0xE000, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "117: none if not loaded", 117, -1, 16, 32,
      { { 0xC001, 0x9 }, { 0xE000, 0x1 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "183: an interrupt", 183, -1, 16, 32,
      { { 0xF000, 0x8 }, { 0xF008, 0x2 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "222: an interrupt", 222, -1, 16, 32,
      { { 0xF001, 0xE0 }, { 0xF002, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "253: an interrupt", 253, -1, 16, 64,
      { { 0xF000, 0x8 }, { 0xF008, 0x2 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "90: counts cycles up", 90, -1, 32, 64,
      { { 0xC001, 0x40 }, { 0xC005, 0xF8 }, { 0xC000, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "90: counts scanlines down, by eights", 90, -1, 32, 64,
      { { 0xC001, 0x85 }, { 0xC005, 0x20 }, { 0xC003, 0x0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "90: counts what the PPU reads, inverted", 90, -1, 32, 64,
      { { 0xC001, 0x42 }, { 0xC006, 0xFF }, { 0xC005, 0x8 }, { 0xC000, 0x1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "90: none in neither direction", 90, -1, 32, 64,
      { { 0xC001, 0xC0 }, { 0xC005, 0xFF }, { 0xC000, 0x1 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "90: none once off", 90, -1, 32, 64,
      { { 0xC001, 0x44 }, { 0xC005, 0xFF }, { 0xC000, 0x1 }, { 0xC002, 0x0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x00 },
   { "168: an interrupt after 1024 cycles", 168, -1, 4, 0,
      { { 0xC000, 0xFF }, { 0xC000, 0x00 } },
      { 0x01, X, X, X }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "168: none while held back", 168, -1, 4, 0,
      { { 0xC001, 0xFF } },
      { 0x00, X, X, X }, { X, X, X, X, X, X, X, X }, 0x0000, 0x00 },
   { "17: counts cycles up", 17, -1, 16, 4, { { 0x4502, 0 }, { 0x4503, 0xFF } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "17: none once off", 17, -1, 16, 4, { { 0x4502, 0 }, { 0x4503, 0xFF }, { 0x4501, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "17: one for each byte of a disk", 17, -1, 16, 4, { { 0x4025, 0xC0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "273: counts periods of 256 cycles", 273, 0, 16, 16, { { 0xF000, 0xF0 }, { 0xF008, 0 }, { 0xF008, 1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "273: none once off", 273, 0, 16, 16, { { 0xF000, 0xF0 }, { 0xF008, 1 }, { 0xF008, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "308: counts periods of 4096 cycles", 308, 0, 16, 16, { { 0xF000, 0 }, { 0xF003, 0x20 }, { 0xF001, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "308: none once off", 308, 0, 16, 16, { { 0xF003, 0x20 }, { 0xF001, 0 }, { 0xF000, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "524: one after 1024 cycles", 524, 0, 16, 16, { { 0xF008, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "524: none once off", 524, 0, 16, 16, { { 0xF008, 0 }, { 0xF00C, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "563: counts scanlines", 563, 1, 16, 16, { { 0xF008, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "563: none once off", 563, 1, 16, 16, { { 0xF008, 0 }, { 0xF00C, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "565: counts periods of 112 cycles", 565, 0, 16, 16, { { 0xF000, 0xF0 }, { 0xF004, 1 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "565: none once off", 565, 0, 16, 16, { { 0xF000, 0xF0 }, { 0xF004, 1 }, { 0xF004, 0 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "264: counts scanlines", 264, 0, 16, 16, { { 0x8C18, 0x40 }, { 0x8400, 0xC0 }, { 0x8800, 0x40 }, { 0x8801, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "272: one in two scanlines", 272, 0, 16, 16, { { 0xC008, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "272: none once off", 272, 0, 16, 16, { { 0xC008, 0x00 }, { 0xC00C, 0x00 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "303: counts cycles down", 303, 0, 16, 16, { { 0x4020, 0x00 }, { 0x4021, 0x08 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "304: one after 5750 cycles", 304, 0, 16, 16, { { 0x4068, 0x01 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "304: none once off", 304, 0, 16, 16, { { 0x4068, 0x01 }, { 0x4068, 0x00 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "330: counts cycles up", 330, 0, 16, 16, { { 0x8400, 0x00 }, { 0xA400, 0xF8 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "330: none if not on", 330, 0, 16, 16, { { 0x8400, 0x00 }, { 0xA400, 0x78 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "357: one after 4096 cycles", 357, 0, 16, 16, { { 0x4122, 0x01 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "359: counts cycles", 359, 0, 16, 16, { { 0xC002, 0x01 }, { 0xC000, 0x00 }, { 0xC001, 0x08 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "359: counts scanlines", 359, 0, 16, 16, { { 0xC002, 0x03 }, { 0xC000, 0x00 }, { 0xC001, 0x08 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "359: none if not on", 359, 0, 16, 16, { { 0xC002, 0x02 }, { 0xC000, 0x00 }, { 0xC001, 0x08 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "368: one after 4096 cycles", 368, 0, 16, 16, { { 0x4122, 0x01 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "416: one after 4096 cycles", 416, 0, 16, 16, { { 0x4120, 0x01 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "417: one after 1024 cycles", 417, 0, 16, 16, { { 0x8030, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "417: none once off", 417, 0, 16, 16, { { 0x8030, 0x00 }, { 0x8040, 0x00 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "471: one each scanline", 471, 0, 16, 16, { { 0x8000, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "526: one after 4096 cycles", 526, 0, 16, 16, { { 0x800D, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "528: the counter of a VRC", 528, 0, 16, 16, { { 0xA00F, 0xF0 }, { 0xA00D, 2 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "369: one after 4096 cycles", 369, 0, 32, 48, { { 0x4100, 0x13 }, { 0xA000, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "369: or at a scanline", 369, 0, 32, 48, { { 0x4100, 0x37 }, { 0xC000, 9 }, { 0xC001, 0 }, { 0xE001, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "394: the counter of the J.Y. chip", 394, 0, 32, 32, { { 0x5001, 0x1F }, { 0xC001, 0x80 }, { 0xC005, 8 }, { 0xC003, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "413: counts scanlines", 413, 0, 8, 8, { { 0x8000, 9 }, { 0x9000, 0 }, { 0xB000, 0 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "445: the counter of the VRC4", 445, 0, 32, 32, { { 0x5003, 0x10 }, { 0xF005, 0xF }, { 0xF00A, 6 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "535: one after 7560 cycles", 535, 0, 16, 16, { { 0xE000, 0x02 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "535: none once off", 535, 0, 16, 16, { { 0xE000, 0x02 }, { 0xE000, 0x00 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "548: one after 23680 cycles", 548, 0, 16, 16, { { 0x4800, 0x00 } },
      { 1, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
   { "548: none once off", 548, 0, 16, 16, { { 0x4800, 0x00 }, { 0x4804, 0x00 } },
      { 0, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
};

/* ---- frontend ---- */

static int failed;
static int wait_irq;

static void check(int ok, const char *what)
{
   printf("%-46s %s\n", what, ok ? "ok" : "FAIL");
   if (!ok)
      failed = 1;
}

/* Two tiles next to each other, in the upper and in the lower half, then a
 * sprite in each */
static const unsigned char spots[6][2] = {
   { 100, 40 }, { 108, 40 }, { 100, 200 }, { 108, 200 }, { 44, 64 }, { 44, 184 } };
static unsigned long pixels[6];
static size_t pixel_size = 2;
static unsigned shown_width;
static unsigned long right_pixel; /* halfway across from the first spot */
static int quietest, loudest;
static int rise_middle, rise_last;
static unsigned rises; /* past the middle */

static unsigned colors_down; /* different ones in the first column */

static void count_colors(const unsigned char *data, unsigned h, size_t pitch)
{
   uint16_t seen[256];
   unsigned y, i;
   colors_down = 0;
   for (y = 0; y < h && y < 256; y++)
   {
      uint16_t const color = *(const uint16_t *)(data + y * pitch);
      for (i = 0; i < colors_down && seen[i] != color; i++)
         ;
      if (i == colors_down)
         seen[colors_down++] = color;
   }
}

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
   unsigned i;
   shown_width = w;
   if (data && pixel_size == 2)
      count_colors((const unsigned char *)data, h, pitch);
   if (data && h > 200 && pixel_size == 2)
      right_pixel = *(const uint16_t *)((const unsigned char *)data + spots[0][1] * pitch
            + (spots[0][0] + w / 2) * 2);
   for (i = 0; data && i < 6 && h > 200; i++)
   {
      const unsigned char *line = (const unsigned char *)data + spots[i][1] * pitch;
      const unsigned char *pixel = line + spots[i][0] * pixel_size;
      size_t n;
      pixels[i] = 0;
      for (n = 0; n < pixel_size; n++)
         pixels[i] = pixels[i] << 8 | pixel[n];
   }
}

/* How loud channels are next to a square of the APU at 15 */
static double sound_sum;  /* of how far from 0 samples are */
static double sound_count;
static double sound_turns;  /* how often they went from one side to the other */
static int sound_side;

static void audio_cb(int16_t l, int16_t r)
{
   sound_sum += (l < 0) ? -(double)l : l;
   if (l && (l < 0) != sound_side)
   {
      sound_side = l < 0;
      sound_turns++;
   }
   sound_count++;
   (void)r;
   if (l < quietest)
      quietest = l;
   if (l > loudest)
      loudest = l;
   if (l > rise_middle && rise_last <= rise_middle)
      rises++;
   rise_last = l;
}

static size_t audio_batch_cb(const int16_t *d, size_t frames)
{
   size_t i;
   for (i = 0; i < frames; i++)
      audio_cb(d[i * 2], d[i * 2 + 1]);
   return frames;
}

static void input_poll_cb(void) { }

static unsigned pressed[4]; /* by port, a bit for each button */

static struct
{
   unsigned port;          /* of the frontend */
   int16_t x, y;
   int trigger, reload;
} gun;
static int no_video;       /* the frontend doesn't show the frames */

static int16_t input_state_cb(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
   (void)idx;
   if (dev == RETRO_DEVICE_LIGHTGUN)
      return port != gun.port ? 0
            : id == RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X ? gun.x
            : id == RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y ? gun.y
            : id == RETRO_DEVICE_ID_LIGHTGUN_TRIGGER ? gun.trigger
            : id == RETRO_DEVICE_ID_LIGHTGUN_RELOAD ? gun.reload : 0;
   if (dev == RETRO_DEVICE_POINTER)
      return id == RETRO_DEVICE_ID_POINTER_PRESSED ? 1
            : id == RETRO_DEVICE_ID_POINTER_X ? 0 : 0x4000;
   return port < 4 && dev == RETRO_DEVICE_JOYPAD && id < 16 && (pressed[port] >> id & 1);
}

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   (void)level; (void)fmt;
}

static retro_keyboard_event_t type_key;
static int switches_on; /* two of the eight of a Vs. System */

static bool env_cb(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         pixel_size = (*(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888) ? 4 : 2;
         return true;
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char **)data = ".";
         return true;
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback *)data)->log = log_cb;
         return true;
      case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
         type_key = ((struct retro_keyboard_callback *)data)->callback;
         return true;
      case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
         *(int *)data = no_video ? 2 : 3;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
      {
         struct retro_variable *var = (struct retro_variable *)data;
         var->value = switches_on && (!strcmp(var->key, "quicknes_vs_switch_1")
               || !strcmp(var->key, "quicknes_vs_switch_8")) ? "on" : NULL;
         return var->value != NULL;
      }
      default:
         return false;
   }
}

/* ---- generated content ---- */

static int write_file(const char *path, const unsigned char *data, size_t size)
{
   FILE *f = fopen(path, "wb");
   int ok;
   if (!f)
      return 0;
   ok = fwrite(data, 1, size, f) == size;
   return fclose(f) == 0 && ok;
}

static unsigned char code[CODE_SIZE];
static unsigned pc;
static unsigned call; /* called after the writes, if not 0 */
static int routines;           /* whether PRG has some, which only return */
static const unsigned char *microcode; /* what a microcontroller runs; samples has its size */
static int tiles_in_prg;       /* whether half of the 1 KiB banks in it have numbers */
static unsigned swapped;       /* bits of its opcodes that change places, */
static unsigned swapped_by;    /* with those so many above */
static unsigned char console_region; /* byte 12 of a NES 2.0 header */
static void (*own_code)(void); /* if set, what the image does after the writes */
static unsigned nmi_vector, irq_vector; /* in place of the usual, if set */
static unsigned samples;      /* bytes of a third ROM */
static int battery;
static unsigned chr_ram; /* NES 2.0 header byte 11 */
static const unsigned char *trainer; /* 16 bytes that go before PRG as part of 512, or NULL */
static int vs;           /* if set, for the Vs. System, with these for 13 and 15 */
static unsigned vs_type, expansion;
static unsigned console;       /* if not 0, for this kind of console on a chip */
static int solid_tiles;        /* CHR has tiles of one color, that of solid() */

/* The color, 0 to 3, of a tile in CHR for that */
static unsigned solid(unsigned long tile)
{
   unsigned n = 0;
   for (; tile; tile >>= 2)
      n ^= (unsigned)tile & 3;
   return n;
}

static void op(unsigned o, unsigned v)
{
   code[pc++] = (unsigned char)o;
   code[pc++] = (unsigned char)v;
}

static void op_abs(unsigned o, unsigned a)
{
   op(o, a & 0xFF);
   code[pc++] = (unsigned char)(a >> 8);
}

static void store(unsigned addr, unsigned data)
{
   op(0xA9, data);
   op_abs(0x8D, addr);
}

static void ppu_addr(unsigned addr)
{
   store(0x2006, addr >> 8);
   store(0x2006, addr & 0xFF);
}

static int write_program(const case_t *t)
{
   unsigned i, loop;

   memset(code, 0xEA, sizeof(code));
   pc = 0;
   for (i = 0; t->writes[i].addr; i++)
   {
      if (t->writes[i].addr >= 0x2000 || t->writes[i].addr < 0x100)
         store(t->writes[i].addr, t->writes[i].data);
      else
      {
         ppu_addr(t->writes[i].addr);
         store(0x2007, t->writes[i].data);
      }
   }
   if (own_code)
   {
      own_code();
      return pc <= sizeof(code);
   }
   if (call)
      op_abs(0x20, call);
   loop = CODE + pc;
   for (i = 0; i < 4; i++)
   {
      op_abs(0xAD, 0x8000 + i * PRG_BANK + NUMBER);
      op_abs(0x8D, RESULT + i);
   }
   if (t->extra)
   {
      op_abs(0xAD, t->extra);
      op_abs(0x8D, EXTRA);
   }
   for (i = 0; i < 8; i++)
   {
      ppu_addr(i * CHR_BANK);
      op_abs(0xAD, 0x2007);
      op_abs(0xAD, 0x2007);
      op_abs(0x8D, RESULT + 4 + i * 2);
      op_abs(0xAD, 0x2007);
      op_abs(0x8D, RESULT + 5 + i * 2);
   }
   if (wait_irq || t->writes[0].addr == 0xC000) /* wait for an interrupt */
   {
      store(0x2000, 0x08);
      store(0x2001, 0x18);
      op(0x58, 0xEA);                           /* cli */
      loop = CODE + pc;
   }
   op_abs(0x4C, loop);
   return pc <= sizeof(code);
}

/* Swaps bits of the opcodes in a program, as some consoles do, up to where it
 * turns that off. */
static void scramble(unsigned char *p, unsigned size, unsigned bits, unsigned shift)
{
   unsigned i = 0;

   while (i < size)
   {
      unsigned const o = p[i];
      unsigned const low = o & 0x1F;
      unsigned length = 2;

      if (o == 0x20 || (low >= 0x0C && low != 0x10) || low == 0x19)
         length = 3;
      if ((low & 0x0F) == 0x08 || (o & 0x0F) == 0x0A || o == 0x40 || o == 0x60 || !o)
         length = 1;
      if (low >= 0x10 && low <= 0x17)
         length = 2;
      p[i] = (unsigned char)((o & ~(bits | bits << shift)) | (o >> shift & bits) | (o & bits) << shift);
      if (length == 3 && o == 0x8D && p[i + 1] == 0x1C && p[i + 2] == 0x41)
         return;
      i += length;
   }
}

/* What CHR has at an address if solid_tiles is 2, for tiles that aren't planes */
static unsigned chr_byte(unsigned long addr)
{
   return (unsigned)(addr * 37 ^ addr >> 7 ^ addr >> 12) & 0xFF;
}

static int write_rom(const case_t *t)
{
   static const unsigned char boot[] = {
      0x78, 0xD8, 0xA2, 0xFF, 0x9A,             /* sei; cld; stack */
      0xA9, 0x00, 0x8D, 0x00, 0x20, 0x8D, 0x01, 0x20, 0x85, IRQ_SEEN,
      0xA9, 0x40, 0x8D, 0x17, 0x40,
      0x2C, 0x02, 0x20, 0x10, 0xFB,             /* two vertical blanks */
      0x2C, 0x02, 0x20, 0x10, 0xFB,
      0xA2, 0x00,
      0xBD, 0x00, 0xF0, 0x9D, 0x00, 0x03,       /* copy to $0300-$05FF */
      0xBD, 0x00, 0xF1, 0x9D, 0x00, 0x04,
      0xBD, 0x00, 0xF2, 0x9D, 0x00, 0x05,
      0xE8, 0xD0, 0xEB,
      0x4C, 0x00, 0x03 };
   static const unsigned char irq[] = {
      0xA9, 0x01, 0x85, IRQ_SEEN, 0x8D, 0x00, 0xE0, 0x40 };
   size_t prg          = (size_t)t->prg * 0x4000;
   size_t chr          = (size_t)t->chr * 0x2000;
   size_t head         = trainer ? 16 + 512 : 16;
   unsigned char *rom  = (unsigned char *)calloc(1, head + prg + chr + samples);
   unsigned bank;
   int ok;

   if (!rom || !write_program(t))
   {
      free(rom);
      return 0;
   }
   memcpy(rom, "NES\x1A", 4);
   rom[4] = (unsigned char)t->prg;
   rom[5] = (unsigned char)t->chr;
   rom[6] = (unsigned char)(t->mapper << 4);
   rom[7] = (unsigned char)(t->mapper & 0xF0);
   if (battery)
      rom[6] |= 0x02;
   if (trainer)
   {
      rom[6] |= 0x04;
      memcpy(rom + 16, trainer, 16);
   }
   if (t->submapper >= 0)
   {
      rom[7] |= 0x08;
      rom[8]  = (unsigned char)(t->submapper << 4 | t->mapper >> 8);
      rom[12] = console_region;
      rom[10] = battery ? battery << 4 : 7;       /* 8 KiB of PRG RAM, or what is saved */
      rom[11] = (unsigned char)chr_ram;
      if (vs)
      {
         rom[7] |= 0x01;
         rom[13] = (unsigned char)vs_type;
      }
      if (console)
      {
         rom[7] |= 0x03;
         rom[13] = (unsigned char)console;
      }
      rom[14] = (unsigned char)(samples != 0);
      rom[15] = (unsigned char)expansion;
   }
   for (bank = 0; bank < prg / PRG_BANK; bank++)
   {
      unsigned char *p = rom + head + bank * PRG_BANK;
      memcpy(p + PROGRAM, code, sizeof(code));
      memcpy(p + 0x1F00, boot, sizeof(boot));
      memcpy(p + 0x1F80, irq, sizeof(irq));
      p[NUMBER] = (unsigned char)bank;
      if (swapped)
      {
         scramble(p + PROGRAM, pc, swapped, swapped_by);
         scramble(p + 0x1F00, sizeof(boot), swapped, swapped_by);
         scramble(p + 0x1F80, sizeof(irq), swapped, swapped_by);
      }
      if (tiles_in_prg)
      {
         unsigned i;
         for (i = 0; i < 4; i++)
         {
            p[i * CHR_BANK]     = (unsigned char)(bank * 8 + i);
            p[i * CHR_BANK + 1] = (unsigned char)((bank * 8 + i) >> 8);
         }
      }
      if (routines)
      {
         /* lda $4180, then adc $10; and lda $4100, then and #$31 */
         static const unsigned char reads[2][7] = {
            { 0xAD, 0x80, 0x41, 0x65, 0x10, 0x60, 0 }, { 0xAD, 0x00, 0x41, 0x29, 0x31, 0x60, 0 } };
         p[0x0AB8] = p[0x1FA0] = 0x60;          /* rts */
         if (t->mapper == 234)
         {
            memcpy(p + 0x0AB8, reads[0], 7);
            memcpy(p + 0x0AC8, reads[1], 7);
         }
      }
      p[0x1F90] = 0x43;                         /* what 234 looks at */
      p[0x1F91] = 0x05;
      p[0x1FE8] = 0x31;
      p[0x1FE9] = 0x20;
      p[0x1FFC] = 0x00;
      p[0x1FFE] = 0x80;
      p[0x1FFB] = p[0x1FFD] = p[0x1FFF] = 0xFF;
      if (nmi_vector)
      {
         p[0x1FFA] = (unsigned char)nmi_vector;
         p[0x1FFB] = (unsigned char)(nmi_vector >> 8);
         p[0x1FFE] = (unsigned char)irq_vector;
         p[0x1FFF] = (unsigned char)(irq_vector >> 8);
      }
   }
   for (bank = 0; bank < chr / CHR_BANK; bank++)
   {
      unsigned char *p = rom + head + prg + bank * CHR_BANK;
      p[0] = (unsigned char)bank;
      p[1] = (unsigned char)(bank >> 8);
      if (solid_tiles)
      {
         unsigned i;
         for (i = 0; i < CHR_BANK; i++)
         {
            unsigned long const addr = (unsigned long)bank * CHR_BANK + i;
            if (solid_tiles == 2)
               p[i] = (unsigned char)chr_byte(addr);
            else
               p[i] = (solid(addr / 16) >> (i >> 3 & 1) & 1) ? 0xFF : 0;
         }
      }
   }
   for (bank = 0; bank < samples; bank++)
      rom[head + prg + chr + bank] = microcode ? microcode[bank] : (unsigned char)(bank ^ 0x5A);
   ok = write_file(ROM_NAME, rom, head + prg + chr + samples);
   free(rom);
   return ok;
}

/* ---- test ---- */

typedef struct
{
   void (*set_environment)(retro_environment_t);
   void (*set_video_refresh)(retro_video_refresh_t);
   void (*set_audio_sample)(retro_audio_sample_t);
   void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
   void (*set_input_poll)(retro_input_poll_t);
   void (*set_input_state)(retro_input_state_t);
   void (*init)(void);
   void (*deinit)(void);
   bool (*load_game)(const struct retro_game_info *);
   void (*unload_game)(void);
   void (*run)(void);
   void (*reset)(void);
   void (*get_system_av_info)(struct retro_system_av_info *info);
   void *(*get_memory_data)(unsigned);
   size_t (*get_memory_size)(unsigned);
   size_t (*serialize_size)(void);
   bool (*serialize)(void *, size_t);
   bool (*unserialize)(const void *, size_t);
   void (*set_port)(unsigned, unsigned);
} core_t;

static core_t c;

/* The symbol is copied out as the type the loader returns: casting a
 * function pointer to void * is not C89. */
static int load_sym(void *lib, const char *name, void *dst)
{
#ifdef _WIN32
   FARPROC p = GetProcAddress((HMODULE)lib, name);
#else
   void *p = dlsym(lib, name);
#endif
   if (!p)
   {
      fprintf(stderr, "missing %s\n", name);
      return 0;
   }
   memcpy(dst, &p, sizeof(p));
   return 1;
}

static int load_core(void *lib)
{
   return load_sym(lib, "retro_set_environment", &c.set_environment)
         && load_sym(lib, "retro_set_video_refresh", &c.set_video_refresh)
         && load_sym(lib, "retro_set_audio_sample", &c.set_audio_sample)
         && load_sym(lib, "retro_set_audio_sample_batch", &c.set_audio_sample_batch)
         && load_sym(lib, "retro_set_input_poll", &c.set_input_poll)
         && load_sym(lib, "retro_set_input_state", &c.set_input_state)
         && load_sym(lib, "retro_init", &c.init)
         && load_sym(lib, "retro_deinit", &c.deinit)
         && load_sym(lib, "retro_load_game", &c.load_game)
         && load_sym(lib, "retro_unload_game", &c.unload_game)
         && load_sym(lib, "retro_run", &c.run)
         && load_sym(lib, "retro_reset", &c.reset)
         && load_sym(lib, "retro_get_system_av_info", &c.get_system_av_info)
         && load_sym(lib, "retro_get_memory_data", &c.get_memory_data)
         && load_sym(lib, "retro_get_memory_size", &c.get_memory_size)
         && load_sym(lib, "retro_serialize_size", &c.serialize_size)
         && load_sym(lib, "retro_serialize", &c.serialize)
         && load_sym(lib, "retro_unserialize", &c.unserialize)
         && load_sym(lib, "retro_set_controller_port_device", &c.set_port);
}

static int load_game(const char *path)
{
   static unsigned char image[16 + 0x300000];
   struct retro_game_info gi;
   FILE *f = fopen(path, "rb");

   memset(&gi, 0, sizeof(gi));
   if (!f)
      return 0;
   gi.path = path;
   gi.data = image;
   gi.size = fread(image, 1, sizeof(image), f);
   fclose(f);
   return c.load_game(&gi);
}

static unsigned ram(unsigned addr)
{
   return ((const unsigned char *)c.get_memory_data(RETRO_MEMORY_SYSTEM_RAM))[addr];
}

/* Leaves the game running. */
static int play(const case_t *t)
{
   int frames;

   if (!write_rom(t) || !load_game(ROM_NAME))
      return 0;
   for (frames = 0; frames < 10; frames++)
      c.run();
   return 1;
}

static int as_expected(const case_t *t)
{
   int i;
   int ok = 1;

   for (i = 0; i < 4; i++)
   {
      int got = (int)ram(RESULT + i);
      if (t->prg_banks[i] != X && t->prg_banks[i] != got)
      {
         printf("  PRG at $%04x is bank $%x, not $%x\n", 0x8000 + i * PRG_BANK, got,
               t->prg_banks[i]);
         ok = 0;
      }
   }
   for (i = 0; i < 8; i++)
   {
      int got = (int)ram(RESULT + 4 + i * 2);
      if (t->chr_banks[i] != RAM && t->chr)
         got |= (int)ram(RESULT + 5 + i * 2) << 8;
      if (t->chr_banks[i] != X && t->chr_banks[i] != got)
      {
         printf("  CHR at $%04x is bank $%x, not $%x\n", i * CHR_BANK, got, t->chr_banks[i]);
         ok = 0;
      }
   }
   if (t->extra && (int)ram(EXTRA) != t->extra_value)
   {
      printf("  $%04x has $%02x, not $%02x\n", t->extra, ram(EXTRA), (unsigned)t->extra_value);
      ok = 0;
   }
   return ok;
}

static void test_state_of(const case_t *t, const case_t *next)
{
   size_t size;
   void *state;
   int i;
   int ok = 0;

   if (!play(t))
   {
      check(0, t->name);
      return;
   }
   size  = c.serialize_size();
   state = malloc(size);
   if (state && c.serialize(state, size))
   {
      c.unload_game();
      ok = play(next) && c.unserialize(state, size);
      for (i = 0; i < 3; i++)
         c.run();
      ok = ok && as_expected(t);
   }
   free(state);
   c.unload_game();
   check(ok, t->name);
}

static void test_state(void)
{
   test_state_of(&saved, &other);
   test_state_of(&saved_90, &other_90); /* on hosts of either byte order */
}

/* INC $41, RTS as three registers of 208 hold it */
static void test_code(void)
{
   static const case_t t = { "208: code runs in the registers", 208, -1, 8, 32,
      { { 0x5000, 0 }, { 0x5800, 0xE6 ^ 0x59 }, { 0x5801, 0x41 ^ 0x59 }, { 0x5802, 0x60 ^ 0x59 },
        { 0x0041, 0 }, { 0x5800, 0xE6 ^ 0x59 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   call = 0x5800;
   ok   = play(&t) && ram(0x0041) == 1;
   call = 0;
   c.unload_game();
   check(ok, t.name);
}

/* All 32 KiB are saved, and still there after a reset. */
static void test_save(void)
{
   static const case_t tiles = { "168: a battery keeps half of CHR RAM", 168, -1, 4, 0,
      { { 0x8000, 9 }, { 0x1000, 0x77 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t banked = { "178: a battery keeps 32 KiB", 178, -1, 16, 0,
      { { 0x4803, 2 }, { 0x7FFF, 0x77 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t t = { "176: a battery keeps 32 KiB", 176, -1, 16, 0,
      { { 0xA001, 0xA3 }, { 0x6000, 0x77 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   const unsigned char *save;
   int ok;

   battery = 7;
   ok      = play(&t) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x8000;
   battery = 0;
   save    = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   if (save)
   {
      ok = save[0x6000] == 0x77;
      c.reset();
      c.run();
      ok = ok && save[0x6000] == 0x77;
   }
   c.unload_game();
   check(ok && save, t.name);

   battery = 7;
   ok      = play(&banked) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x8000;
   battery = 0;
   save    = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok      = save && save[0x5FFF] == 0x77;
   c.unload_game();
   check(ok, banked.name);

   battery = 7;
   ok      = play(&tiles) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x8000;
   battery = 0;
   save    = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok      = save && save[0x1000] == 0x77;
   c.unload_game();
   check(ok, tiles.name);
}

static void fill(unsigned addr, unsigned count, unsigned data)
{
   unsigned loop;
   ppu_addr(addr);
   op(0xA2, count & 0xFF);
   op(0xA9, data);
   loop = pc;
   op_abs(0x8D, 0x2007);
   op(0xCA, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
}

/* Shows tile 0 everywhere, and sprites of it. In the first pattern table it
 * has the first plane only, in the other one the second. */
static unsigned mode;    /* for $5000 */
static unsigned control; /* for $2000 */

static void picture_code(void)
{
   static const unsigned char colors[] = { 0x0F, 0x16, 0x2A, 0x12 };
   unsigned i, loop;
   for (i = 0; i < 4; i++)
   {
      fill((i >> 1) * 0x1000 + (i & 1) * 8, 8, (i == 0 || i == 3) ? 0xFF : 0);
      fill(0x2000 + i * 0x100, 0x100, 0);
   }
   for (i = 0; i < 8; i++)
   {
      ppu_addr(0x3F00 + (i & 3) + (i >> 2) * 0x10);
      store(0x2007, colors[i & 3]);
   }
   op(0xA9, 0xFF);                              /* no sprites */
   op(0xA2, 0x00);
   loop = pc;
   op_abs(0x9D, 0x0700);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   for (i = 0; i < 8; i++)                      /* but 16 by 16 pixels in each half */
   {
      store(0x0700 + i * 4, ((i & 4) ? 180 : 60) + (i & 2) * 4);
      store(0x0701 + i * 4, 0);
      store(0x0702 + i * 4, 0);
      store(0x0703 + i * 4, 40 + (i & 1) * 8);
   }
   store(0x5000, mode);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x4014, 0x07);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2000, control);
   store(0x2001, 0x1E);
   op_abs(0x4C, loop);
}

/* Which half of the CHR RAM is shown goes by the half of the screen, whatever
 * $2000 has, or tiles are of one plane, the second in odd columns. */
static void test_pictures(void)
{
   static const case_t halves[] = {
      { "162: each half of the screen has its tiles", 162, -1, 16, 0, { { 0x5300, 7 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "163: each half of the screen has its tiles", 163, -1, 16, 0, { { 0x5300, 4 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   static const case_t planes = { "164: tiles of one plane", 164, -1, 16, 0, { { 0x5300, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned i;
   int ok;

   own_code = picture_code;
   for (i = 0; i < 2; i++)
   {
      unsigned long plain;
      control = 0;
      mode    = 0;
      ok      = play(&halves[i]) && pixels[0] == pixels[2] && pixels[4] == pixels[5];
      plain   = pixels[0];
      c.unload_game();
      mode    = 0x80;
      for (; control < 0x20; control += 8)
      {
         ok = ok && play(&halves[i]) && pixels[0] == plain && pixels[1] == plain
               && pixels[2] != plain && pixels[3] == pixels[2]
               && pixels[4] == plain && pixels[5] == pixels[2];
         c.unload_game();
      }
      check(ok, halves[i].name);
   }

   control = 0;
   mode    = 0x80;
   ok      = play(&planes) && pixels[0] != pixels[1] && pixels[0] == pixels[3]
         && pixels[1] == pixels[2] && pixels[4] == pixels[5];
   c.unload_game();
   own_code = NULL;
   check(ok, planes.name);
}

/* Sprite 0 hits in the upper half, which is only asked in the lower one. */
static void hit_code(void)
{
   unsigned i, loop;
   for (i = 0; i < 4; i++)
   {
      fill(0x2000 + i * 0x100, 0x100, 0);
      fill((i >> 1) * 0x1000 + (i & 1) * 0x100, 0x100, 0);
   }
   fill(0x0000, 16, 0xFF);
   fill(0x1000, 16, 0xFF);
   store(0x5000, 0x80);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x2004, 60);
   store(0x2004, 0x00);
   store(0x2004, 0x00);
   store(0x2004, 40);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2000, 0x00);
   store(0x2001, 0x1E);
   op(0xA0, 18);                                /* 18 * 1280 cycles, to line 183 */
   op(0xA2, 0x00);
   op(0xCA, 0xD0);
   op(0xFD, 0x88);
   op(0xD0, 0xFA);
   op_abs(0xAD, 0x2002);
   op(0x29, 0x40);
   op(0x85, 0x41);
   op_abs(0x4C, loop);
}

static void test_hit(void)
{
   static const case_t t = { "162: a sprite hit in the upper half stays", 162, -1, 16, 0,
      { { 0x5300, 7 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   own_code = hit_code;
   ok       = play(&t) && ram(0x0041) == 0x40;
   own_code = NULL;
   c.unload_game();
   check(ok, t.name);
}

/* What is clocked into the EEPROM, a bit at a time; and after every clock what
 * it put out is stored at $0600. */
static unsigned char lines[256];
static unsigned line_count;

static void clock_bits(unsigned value, unsigned count)
{
   while (count--)
   {
      unsigned data = value >> count & 1;
      lines[line_count++] = (unsigned char)(0x10 | data);
      lines[line_count++] = (unsigned char)(0x14 | data);
   }
}

/* and end it */
static void deselect(void)
{
   lines[line_count++] = 0x00;
}

/* Entries as 529 has them on its address lines, and what it puts out */
static void eeprom_529_code(void)
{
   unsigned i, loop;
   unsigned const table = CODE + pc + 26;
   op(0xA2, 0x00);
   loop = CODE + pc;
   op_abs(0xBC, table);                         /* ldy table,x */
   op_abs(0x99, 0xF800);
   op_abs(0xAD, 0x5000);
   op_abs(0x9D, 0x0600);
   op(0xE8, 0xE0);
   code[pc++] = (unsigned char)line_count;
   op(0xF0, 0x03);
   op_abs(0x4C, loop);
   op_abs(0x4C, CODE + pc);
   code[pc++] = 0;
   for (i = 0; i < line_count; i++)
      code[pc++] = (unsigned char)((lines[i] >> 2 & 4) | (lines[i] >> 1 & 2) | (lines[i] & 1));
}

static int eeprom_is_558; /* its lines are others, and what it puts out isn't inverted */

static void eeprom_code(void)
{
   unsigned i, loop;
   unsigned const table = CODE + pc + 25;
   op(0xA2, 0x00);
   loop = CODE + pc;
   op_abs(0xBD, table);
   op_abs(0x8D, 0x5200);
   op_abs(0xAD, 0x5400);
   op_abs(0x9D, 0x0600);
   op(0xE8, 0xE0);
   code[pc++] = (unsigned char)line_count;
   op(0xF0, 0x03);
   op_abs(0x4C, loop);
   op_abs(0x4C, CODE + pc);
   for (i = 0; i < line_count; i++)
      code[pc++] = !eeprom_is_558 ? lines[i] : (unsigned char)((lines[i] >> 2 & 4) | (lines[i] << 1 & 2) | (lines[i] >> 2 & 1));
}

/* The byte whose last bit was clocked before entry 'end' */
static unsigned read_out(unsigned end)
{
   unsigned value = 0;
   unsigned i;
   for (i = end - 16; i < end; i += 2)
      value = value << 1 | (!(ram(0x0600 + i + 1) & 4) ^ eeprom_is_558);
   return value;
}

static void test_eeprom_of(const case_t *t)
{
   const unsigned char *save;
   unsigned at[2];
   int ok;

   line_count = 0;
   clock_bits(5 << 9 | 0x121, 12);              /* write, not yet allowed */
   clock_bits(0x77, 8);
   deselect();
   clock_bits(4 << 9 | 0x180, 12);              /* allow */
   deselect();
   clock_bits(5 << 9 | 0x122, 12);
   clock_bits(0xA5, 8);
   deselect();
   clock_bits(6 << 9 | 0x121, 12);              /* read, and the next as well */
   clock_bits(0, 16);
   at[1] = line_count;
   at[0] = line_count - 16;
   deselect();

   own_code = eeprom_code;
   ok       = play(t) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x200;
   own_code = NULL;
   save     = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok       = save && save[0x122] == 0xA5 && save[0x121] != 0x77
         && read_out(at[0]) == save[0x121] && read_out(at[1]) == 0xA5;
   c.unload_game();
   check(ok, t->name);
}

static void test_eeprom(void)
{
   static const case_t t[2] = {
      { "164: the EEPROM keeps what is written once allowed", 164, -1, 16, 0,
         { { 0x5000, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "558: and that of this one", 558, 0, 16, 0,
         { { 0x5000, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };

   test_eeprom_of(&t[0]);
   eeprom_is_558 = 1;
   battery       = 3;                           /* 512 bytes */
   test_eeprom_of(&t[1]);
   battery       = 0;
   eeprom_is_558 = 0;
}

/* The same of 128 words */
static void test_eeprom_words(void)
{
   static const case_t t = { "529: an EEPROM of words, high byte first", 529, 0, 16, 16,
      { { 0x8000, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   const unsigned char *save;
   unsigned value = 0;
   unsigned i, start;
   int ok;

   line_count = 0;
   clock_bits(5 << 8 | 0x21, 11);               /* write, not yet allowed */
   clock_bits(0x77, 16);
   deselect();
   clock_bits(4 << 8 | 0xC0, 11);               /* allow */
   deselect();
   clock_bits(5 << 8 | 0x22, 11);
   clock_bits(0xA53C, 16);
   deselect();
   clock_bits(6 << 8 | 0x22, 11);
   start = line_count;
   clock_bits(0, 16);
   deselect();

   own_code = eeprom_529_code;
   battery  = 7;
   ok       = play(&t) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x100;
   battery  = 0;
   own_code = NULL;
   save     = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   for (i = 0; ok && i < 16; i++)
      value = value << 1 | (ram(0x0600 + start + i * 2 + 1) & 1);
   ok       = save && save[0x44] == 0x3C && save[0x45] == 0xA5 && save[0x42] != 0x77 && value == 0xA53C;
   c.unload_game();
   check(ok, t.name);
}

/* Codes that are nearly silence, each once the last was played */
static void speech_code(void)
{
   unsigned i, loop;
   loop = CODE + pc;
   for (i = 0; i < 2; i++)
   {
      store(0x5800, i ? 0x10 : 0x18);
      op(0xE6, 0x41);
      op_abs(0x2C, 0x5800);
      op(0x50, 0xFB);
   }
   op_abs(0x4C, loop);
}

static void test_speech(void)
{
   static const case_t t = { "178: speech, 29 codes a frame", 178, -1, 16, 0, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned count;
   int frames;
   int ok;

   own_code = speech_code;
   ok       = play(&t);
   own_code = NULL;
   for (frames = 0; ok && frames < 60; frames++)
      c.run();
   quietest = 0x7FFF;
   loudest  = -0x7FFF;
   count    = ok ? ram(0x0041) : 0;
   for (frames = 0; ok && frames < 6; frames++)
      c.run();
   count = ok ? (ram(0x0041) - count) & 0xFF : 0;
   ok    = ok && count >= 27 * 6 && count <= 30 * 6 && loudest - quietest < 0x200;
   c.unload_game();
   check(ok, t.name);
}

/* Reading some tiles selects the other bank of their half of CHR, not of both. */
static void latch_code(void)
{
   unsigned i;
   ppu_addr(0x0FE8);
   op_abs(0xAD, 0x2007);
   for (i = 0; i < 2; i++)
   {
      ppu_addr(i * 0x1000);
      op_abs(0xAD, 0x2007);
      op_abs(0xAD, 0x2007);
      op_abs(0x8D, 0x0041 + i);
   }
   op_abs(0x4C, CODE + pc);
}

static void test_latch(void)
{
   static const case_t t = { "165: a tile selects a bank of its half", 165, -1, 16, 16,
      { { 0x8000, 0 }, { 0x8001, 0x14 }, { 0x8000, 1 }, { 0x8001, 0x18 },
        { 0x8000, 2 }, { 0x8001, 0x20 }, { 0x8000, 4 }, { 0x8001, 0x24 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t copier = { "17: a tile selects a bank of its half", 17, -1, 16, 16,
      { { 0x4500, 0x43 }, { 0x4510, 0x14 }, { 0x4512, 0x18 }, { 0x4514, 0x20 }, { 0x4516, 0x24 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   own_code = latch_code;
   ok       = play(&t) && ram(0x0041) == 0x18 && ram(0x0042) == 0x20;
   c.unload_game();
   check(ok, t.name);
   ok       = play(&copier) && ram(0x0041) == 0x18 && ram(0x0042) == 0x20;
   own_code = NULL;
   c.unload_game();
   check(ok, copier.name);
}

/* A trainer runs before the game: called at its fourth byte, or started at its
 * first, wherever it is. Here it counts, then goes on with the game. */
static void test_trainer(void)
{
   static const unsigned char program[16] = {
      0x50, 0x05, 0xEA,                         /* bvc to the last part */
      0xE6, 0x41, 0x60, 0xEA,                   /* inc $41; rts */
      0xE6, 0x41, 0xE6, 0x41, 0x6C, 0xFC, 0xFF }; /* twice; jmp ($FFFC) */
   static const case_t t[] = {
      { "6: a trainer is called", 6, -1, 16, 4, { { 0x0042, 1 } },
         { 0, 1, 14, 15 }, { X, X, X, X, X, X, X, X }, 0, 1 },
      { "17: a trainer is started", 17, -1, 16, 4, { { 0x0042, 1 } },
         { 28, 29, 30, 31 }, { X, X, X, X, X, X, X, X }, 0, 2 },
      { "17: a trainer at $5E00", 17, 2, 16, 4, { { 0x0042, 1 } },
         { 28, 29, 30, 31 }, { X, X, X, X, X, X, X, X }, 0, 2 } };
   unsigned i;

   trainer = program;
   for (i = 0; i < 3; i++) /* RAM is filled with $FF at first */
   {
      int ok = play(&t[i]) && as_expected(&t[i])
            && ram(0x0041) == ((0xFF + (unsigned)t[i].extra_value) & 0xFF);
      c.unload_game();
      check(ok, t[i].name);
   }
   trainer = NULL;
}

/* Selects a game, and starts it through $FFFC. That runs this once more. */
static void restart_code(void)
{
   unsigned i;
   op(0xA5, 0x41);                              /* the second time? */
   op(0xC9, 0x5A);
   op(0xF0, 0x0D);
   store(0x0041, 0x5A);
   store(0xA000, 0x03);
   op_abs(0x6C, 0xFFFC);
   for (i = 0; i < 4; i++)
   {
      op_abs(0xAD, 0x8000 + i * PRG_BANK + NUMBER);
      op_abs(0x8D, RESULT + i);
   }
   op_abs(0x4C, CODE + pc);
}

static void test_restart(void)
{
   static const case_t t = { "175: a jump through $FFFC changes the rest", 175, -1, 16, 16, { { 0 } },
      { 6, 7, 6, 7 }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   own_code = restart_code;
   ok       = play(&t) && as_expected(&t);
   own_code = NULL;
   c.unload_game();
   check(ok, t.name);
}

/* Tile 0 is empty for some frames, then written as part of a nametable. */
static void shared_code(void)
{
   unsigned loop;
   fill(0x0000, 0x100, 0);
   fill(0x0100, 0x100, 0);
   fill(0x0200, 0x100, 0);
   fill(0x0300, 0x100, 0);
   ppu_addr(0x3F00);
   store(0x2007, 0x0F);
   store(0x2007, 0x16);
   store(0x2007, 0x2A);
   store(0x2007, 0x12);
   store(0x0041, 0x00);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   op(0xE6, 0x41);
   op(0xA5, 0x41);
   op(0xC9, 0x10);
   op(0xD0, 27);
   fill(0x2000, 16, 0xFF);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x0A);
   op_abs(0x4C, loop);
}

static void test_shared(void)
{
   static const case_t t = { "218: a nametable changes the tiles", 218, -1, 2, 0, { { 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned long before;
   int frames;
   int ok;

   own_code = shared_code;
   ok       = write_rom(&t) && load_game(ROM_NAME);
   own_code = NULL;
   for (frames = 0; ok && frames < 10; frames++)
      c.run();
   before = pixels[0];
   for (frames = 0; ok && frames < 20; frames++)
      c.run();
   ok = ok && pixels[0] != before;
   c.unload_game();
   check(ok, t.name);
}

/* A file with CHR ROM isn't for this board, but does no harm either: what is on
 * the stack stays there. */
static void stack_code(void)
{
   unsigned loop;
   op(0xA9, 0x55);
   op(0xA2, 0x00);
   loop = pc;
   op_abs(0x9D, 0x0100);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   op_abs(0x4C, CODE + pc);
}

static void test_shared_rom(void)
{
   static const case_t t = { "218: CHR ROM does no harm", 218, -1, 2, 32, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned i;
   int ok;

   own_code = stack_code;
   ok       = play(&t);
   own_code = NULL;
   for (i = 0; ok && i < 0x100; i++)
      ok = ram(0x0100 + i) == 0x55;
   c.unload_game();
   check(ok, t.name);
}

/* The clock of the contest, which takes six minutes and a quarter */
static void test_clock(void)
{
   static const case_t t = { "105: an interrupt when time is up", 105, -1, 16, 0,
      { { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 1 },
        { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 0 }, { 0xA000, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int frames;
   int ok;

   wait_irq = 1;
   ok       = play(&t);
   wait_irq = 0;
   for (frames = 0; ok && frames < 22500; frames++)
      c.run();
   ok = ok && !ram(IRQ_SEEN);
   for (frames = 0; ok && frames < 50; frames++)
      c.run();
   ok = ok && ram(IRQ_SEEN);
   c.unload_game();
   check(ok, t.name);
}

/* A Vs. System: what the first reads of $4016 and $4017 have is stored every
 * frame, at $0041 and $0042. $0043 counts frames in which a coin was seen. */
static void vs_code(void)
{
   unsigned loop;
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x4016, 0x01);
   store(0x4016, 0x00);
   op_abs(0xAD, 0x4016);
   op(0x85, 0x41);
   op_abs(0xAD, 0x4017);
   op(0x85, 0x42);
   op(0xA5, 0x41);
   op(0x29, 0x20);
   op(0xF0, 0x02);
   op(0xE6, 0x43);
   op_abs(0x4C, loop);
}

static void test_vs_inputs(void)
{
   static const case_t t = { "99: coins, switches and sticks", 99, 0, 2, 1, { { 0x0043, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int frames, coins;
   int ok;

   own_code    = vs_code;
   vs          = 1;
   vs_type     = 0;
   switches_on = 1;
   ok = play(&t) && ram(0x0041) == 0x08 && ram(0x0042) == 0x80;

   /* one coin, however long it is pressed */
   coins      = ok ? (int)ram(0x0043) : 0;
   pressed[0] = 1 << RETRO_DEVICE_ID_JOYPAD_R2;
   for (frames = 0; ok && frames < 20; frames++)
      c.run();
   coins      = ok ? (int)ram(0x0043) - coins : 0;
   pressed[0] = 1 << RETRO_DEVICE_ID_JOYPAD_L2 | 1 << RETRO_DEVICE_ID_JOYPAD_A;
   for (frames = 0; ok && frames < 3; frames++)
      c.run();
   ok = ok && coins == 3 && ram(0x0041) == 0x0D && ram(0x0042) == 0x80;
   c.unload_game();

   /* and with the sticks the other way round */
   expansion  = 5;
   pressed[0] = 1 << RETRO_DEVICE_ID_JOYPAD_A;
   ok         = ok && play(&t) && ram(0x0041) == 0x08 && ram(0x0042) == 0x81;
   c.unload_game();

   expansion   = 0;
   pressed[0]  = 0;
   switches_on = 0;
   vs          = 0;
   own_code    = NULL;
   check(ok, t.name);
}

/* $2001 has what is in $2000 elsewhere: a step of 32 for $2007 */
static void swapped_code(void)
{
   unsigned i;
   store(0x2001, 0x04);
   ppu_addr(0x2000);
   store(0x2007, 0x01);
   store(0x2007, 0x02);
   ppu_addr(0x2020);
   op_abs(0xAD, 0x2007);
   op_abs(0xAD, 0x2007);
   op_abs(0x8D, 0x0041);
   op_abs(0xAD, 0x2002);
   op_abs(0xAD, 0x2002);
   op_abs(0x8D, 0x0042);
   ppu_addr(0x3F00);
   store(0x2007, 0x00);
   ppu_addr(0x0000);
   op_abs(0xAD, 0x5E00);
   for (i = 0; i < 5; i++)
      op_abs(0xAD, 0x5E01);
   op_abs(0x8D, 0x0043);
   op_abs(0x4C, CODE + pc);
}

static void test_vs_ppu(void)
{
   static const case_t t = { "99: PPUs, and a chip that is checked for", 99, 0, 2, 1, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const uint16_t first = 0xFDB6;        /* color 0 of the second kind */
   const unsigned char *bytes = (const unsigned char *)&first;
   int ok;

   own_code = swapped_code;
   vs       = 1;
   vs_type  = 0x19;
   ok = play(&t) && ram(0x0041) == 2 && (ram(0x0042) & 0x3F) == 0x3D && ram(0x0043) == 0xB4;
   c.unload_game();
   vs_type  = 0x02;
   ok = ok && play(&t) && ram(0x0041) != 2 && ram(0x0043) != 0xB4
         && pixels[0] == ((unsigned long)bytes[0] << 8 | bytes[1]);
   c.unload_game();
   vs       = 0;
   vs_type  = 0;
   own_code = NULL;
   check(ok, t.name);
}

/* Banks are selected by reading certain bytes of PRG: here a game of four banks
 * of PRG and of CHR, then another game, which is locked, and other banks. */
static void read_code(void)
{
   unsigned i;
   op_abs(0xAD, 0xFF90);
   op(0xA2, 0xE8);
   op_abs(0xBD, 0xFF00);                        /* $FFE8 */
   for (i = 0; i < 2; i++)
   {
      op_abs(0xAD, 0x8000 + NUMBER);
      op(0x85, 0x41 + i);
      ppu_addr(0x0000);
      op_abs(0xAD, 0x2007);
      op_abs(0xAD, 0x2007);
      op(0x85, 0x43 + i);
      op_abs(0xAD, 0xFF91);
      op_abs(0xAD, 0xFFE9);
   }
   op_abs(0x4C, CODE + pc);
}

static void test_reads(void)
{
   static const case_t t = { "234: reads of PRG select banks", 234, -1, 32, 64, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   own_code = read_code;
   ok       = play(&t) && ram(0x0041) == 12 && ram(0x0043) == 88
         && ram(0x0042) == 8 && ram(0x0044) == 80;
   own_code = NULL;
   c.unload_game();
   check(ok, t.name);
}

/* RAM that only some boards have is still part of states, and of what a battery
 * keeps, once a state was loaded. */
static void test_state_ram(void)
{
   static const case_t t[] = {
      { "176: all RAM is kept after loading a state", 176, -1, 16, 0,
         { { 0xA001, 0xA3 }, { 0x6000, 0x77 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x6000 },
      { "178: all RAM is kept after loading a state", 178, -1, 16, 0,
         { { 0x4803, 2 }, { 0x6000, 0x77 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0x4000 } };
   unsigned i;

   battery = 7;
   for (i = 0; i < 2; i++)
   {
      int ok        = play(&t[i]);
      size_t size   = ok ? c.serialize_size() : 0;
      void *first   = calloc(1, size + 1);
      void *second  = calloc(1, size + 1);
      ok = ok && first && second && c.serialize(first, size) && c.unserialize(first, size)
            && c.serialize(second, size) && !memcmp(first, second, size)
            && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x8000
            && ((const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM))[t[i].extra_value] == 0x77;
      free(first);
      free(second);
      c.unload_game();
      check(ok, t[i].name);
   }
   battery = 0;
}

/* Tile 0 of each of the four banks has another color, or none, and the row of the
 * nametable selects one of them. */
static void quarters_code(void)
{
   static const unsigned char colors[] = { 0x0F, 0x16, 0x2A, 0x12 };
   unsigned i, loop;
   for (i = 0; i < 4; i++)
   {
      ppu_addr(0x2000 + i * 0x100);             /* selects a bank for $0000 */
      fill(0x0000, 8, (i & 1) ? 0xFF : 0);
      fill(0x0008, 8, (i & 2) ? 0xFF : 0);
   }
   for (i = 0; i < 4; i++)
   {
      ppu_addr(0x3F00 + i);
      store(0x2007, colors[i]);
      fill(0x2000 + i * 0x100, 0x100, 0);
   }
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x0A);
   op_abs(0x4C, loop);
}

/* The 18 bits of the tablet: the first 8 to $0041, then to $0042, then two */
static void tablet_code(void)
{
   unsigned i, loop;
   loop = CODE + pc;
   store(0x4016, 0x00);
   store(0x4016, 0x01);
   for (i = 0; i < 3; i++)
   {
      unsigned next;
      op(0xA2, i < 2 ? 8 : 2);
      next = pc;
      store(0x4016, 0x03);
      op_abs(0xAD, 0x4017);
      op(0x29, 0x08);
      op(0xC9, 0x01);                           /* carry set if it is 0 */
      op(0x26, 0x44 + i);
      store(0x4016, 0x01);
      op(0xCA, 0xD0);
      code[pc] = (unsigned char)(next - pc - 1);
      pc++;
   }
   for (i = 0; i < 3; i++)
   {
      op(0xA5, 0x44 + i);
      op(0x49, 0xFF);
      op(0x85, 0x41 + i);
   }
   op_abs(0x4C, loop);
}

static void test_tablet(void)
{
   static const case_t t[] = {
      { "96: the quarters of a nametable have their tiles", 96, -1, 4, 0, { { 0x8000, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "96: the tablet", 96, -1, 4, 0, { { 0x8000, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   int ok;

   own_code = quarters_code;
   ok       = play(&t[0]) && pixels[0] == pixels[1] && pixels[2] == pixels[3]
         && pixels[0] != pixels[2];
   c.unload_game();
   check(ok, t[0].name);

   /* in the middle, and three quarters down */
   own_code = tablet_code;
   ok       = play(&t[1]) && ram(0x0041) == 128 && ram(0x0042) >= 170 && ram(0x0042) <= 184
         && (ram(0x0043) & 3) == 3;
   own_code = NULL;
   c.unload_game();
   check(ok, t[1].name);
}

/* A light gun: the lower half of the screen is white, the upper black. Counts
 * how often in a frame light is seen, to $41 and $42, and the frames that have
 * the trigger pulled, to $43. */
static unsigned gun_register;

static void gun_code(void)
{
   unsigned loop, inner;
   fill(0x0000, 16, 0x00);
   fill(0x0010, 8, 0xFF);
   fill(0x0018, 8, 0x00);
   fill(0x3F00, 1, 0x0F);
   fill(0x3F01, 1, 0x30);
   fill(0x2000, 0x100, 0);
   fill(0x2100, 0xE0, 0);
   fill(0x21E0, 0x100, 1);
   fill(0x22E0, 0xE0, 1);
   fill(0x23C0, 0x40, 0);
   store(0x0043, 0x00);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x0A);
   op(0xA9, 0x00);
   op(0x85, 0x44);
   op(0x85, 0x45);
   op(0xA2, 0x00);
   op(0xA0, 0x07);
   inner = pc;
   op_abs(0xAD, gun_register);
   op(0x29, 0x08);
   op(0xD0, 0x06);
   op(0xE6, 0x44);
   op(0xD0, 0x02);
   op(0xE6, 0x45);
   op(0xCA, 0xD0);
   code[pc] = (unsigned char)(inner - pc - 1);
   pc++;
   op(0x88, 0xD0);
   code[pc] = (unsigned char)(inner - pc - 1);
   pc++;
   op(0xA5, 0x44);
   op(0x85, 0x41);
   op(0xA5, 0x45);
   op(0x85, 0x42);
   op_abs(0xAD, gun_register);
   op(0x29, 0x10);
   op(0xF0, 0x02);
   op(0xE6, 0x43);
   op_abs(0x4C, loop);
}

/* How often light is seen when the gun points at a line in the middle */
static unsigned light_at(int line)
{
   int frames;
   gun.x = 0;
   gun.y = (int16_t)((line - 8) * 0x10000L / 224 - 0x8000L);
   for (frames = 0; frames < 6; frames++)
      c.run();
   return ram(0x0042) << 8 | ram(0x0041);
}

/* It lasts about 26 lines, from the first that is near. */
static int sees_white(void)
{
   unsigned const seen = light_at(160);
   return seen > 180 && seen < 215;
}

/* How many frames have the trigger pulled, of many in which it's held */
static unsigned pulls(int *trigger)
{
   unsigned const before = ram(0x0043);
   int frames;
   *trigger = 1;
   for (frames = 0; frames < 20; frames++)
      c.run();
   *trigger = 0;
   for (frames = 0; frames < 3; frames++)
      c.run();
   return (ram(0x0043) - before) & 0xFF;
}

static void test_gun(void)
{
   static const case_t t = { "0: a light gun", 0, 0, 2, 0, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t other = { "0: and in the other port, or none", 0, 0, 2, 0, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   chr_ram      = 7;
   own_code     = gun_code;
   gun_register = 0x4017;
   expansion    = 0x08;
   gun.port     = 1;
   ok   = play(&t);
   ok   = ok && sees_white();
   ok   = ok && light_at(60) == 0 && light_at(110) == 0 && light_at(118) != 0;
   ok   = ok && pulls(&gun.trigger) == 5;
   light_at(160);
   gun.reload = 1;
   ok = ok && light_at(160) == 0;
   gun.reload = 0;
   ok = ok && sees_white();
   /* a frame that isn't shown is seen all the same */
   no_video = 1;
   ok       = ok && light_at(60) == 0 && sees_white();
   no_video = 0;
   /* the only mouse can be that of the first player */
   gun.port = 0;
   ok       = ok && pulls(&gun.trigger) == 5 && sees_white();
   c.unload_game();
   check(ok, t.name);

   gun_register = 0x4016;
   expansion    = 0;
   ok = play(&other) && light_at(160) > 0x600; /* a pad: the bit is always clear */
   c.set_port(0, RETRO_DEVICE_LIGHTGUN);
   ok = ok && sees_white() && light_at(60) == 0 && pulls(&gun.trigger) == 5;
   c.set_port(0, RETRO_DEVICE_JOYPAD);
   ok = ok && light_at(160) > 0x600;
   c.unload_game();
   gun_register = 0x4017;
   expansion    = 0x08;
   c.set_port(1, RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0));
   ok = ok && play(&other) && light_at(160) > 0x600;
   c.set_port(1, RETRO_DEVICE_JOYPAD);
   c.unload_game();
   chr_ram   = 0;
   expansion = 0;
   own_code  = NULL;
   check(ok, other.name);
}

/* Frames that are white, black, black and white, of which the second and the
 * last don't show the background: these count light, to $41 and $42. */
static void flash_code(void)
{
   static const unsigned char colors[] = { 0x30, 0x0F, 0x0F, 0x30 };
   unsigned i, loop;
   store(0x0041, 0x00);
   store(0x0042, 0x00);
   loop = CODE + pc;
   for (i = 0; i < 4; i++)
   {
      unsigned inner;
      op_abs(0x2C, 0x2002);
      op(0x10, 0xFB);
      store(0x2001, (i & 1) ? 0x00 : 0x0A);
      fill(0x3F00, 0x20, colors[i]);
      ppu_addr(0x0000);
      if (!(i & 1))
         continue;
      op(0xA0, 0x06);
      inner = pc;
      op_abs(0xAD, 0x4017);
      op(0x29, 0x08);
      op(0xD0, 0x02);
      op(0xE6, 0x41 + i / 2);
      op(0xCA, 0xD0);
      code[pc] = (unsigned char)(inner - pc - 1);
      pc++;
      op(0x88, 0xD0);
      code[pc] = (unsigned char)(inner - pc - 1);
      pc++;
   }
   op_abs(0x4C, loop);
}

static void test_flash(void)
{
   static const case_t t = { "0: a light gun and frames without a picture", 0, 0, 2, 0, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   chr_ram   = 7;
   own_code  = flash_code;
   expansion = 0x08;
   gun.port  = 1;
   gun.x     = 0;
   gun.y     = 0;
   ok        = play(&t) && ram(0x0041) == 0 && ram(0x0042) != 0;
   c.unload_game();
   chr_ram   = 0;
   expansion = 0;
   own_code  = NULL;
   check(ok, t.name);
}

/* That of a Vs. System is read bit by bit. All that a frame gives is in $41. */
static void vs_gun_code(void)
{
   unsigned loop, inner, bit;
   fill(0x3F00, 0x20, 0x30);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x0A);
   store(0x0045, 0x00);
   op(0xA0, 0x90);
   inner = pc;
   store(0x4016, 0x01);
   store(0x4016, 0x00);
   op(0xA2, 0x08);
   bit = pc;
   op_abs(0xAD, 0x4016);
   op(0x4A, 0x26);                              /* lsr, rol $44 */
   code[pc++] = 0x44;
   op(0xCA, 0xD0);
   code[pc] = (unsigned char)(bit - pc - 1);
   pc++;
   op(0xA5, 0x44);
   op(0x05, 0x45);
   op(0x85, 0x45);
   op(0x88, 0xD0);
   code[pc] = (unsigned char)(inner - pc - 1);
   pc++;
   op(0xA5, 0x45);
   op(0x85, 0x41);
   op_abs(0x4C, loop);
}

static void test_vs_gun(void)
{
   static const case_t t = { "99: a light gun", 99, 0, 2, 1, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok, frames;

   own_code  = vs_gun_code;
   vs        = 1;
   expansion = 0x07;
   gun.port  = 0;
   ok = play(&t);
   light_at(100);
   ok          = ok && ram(0x0041) == 0x0A;
   gun.trigger = 1;
   for (frames = 0; frames < 3; frames++)
      c.run();
   ok          = ok && ram(0x0041) == 0x0B;
   gun.trigger = 0;
   light_at(100);
   gun.reload  = 1;
   for (frames = 0; frames < 3; frames++)
      c.run();
   gun.reload  = 0;
   ok          = ok && ram(0x0041) == 0x09;
   c.unload_game();
   vs        = 0;
   expansion = 0;
   own_code  = NULL;
   check(ok, t.name);
}

/* Counts the changes of the bit that the barcode reader gives */
static void barcode_code(void)
{
   unsigned loop;
   store(0x0041, 0x00);
   store(0x0042, 0x00);
   loop = CODE + pc;
   op_abs(0xAD, 0x6000);
   op(0x29, 0x08);
   op(0xC5, 0x42);
   op(0xF0, 0x04);
   op(0x85, 0x42);
   op(0xE6, 0x41);
   op_abs(0x4C, loop);
}

static void test_barcode(void)
{
   static const case_t t = { "157: a barcode that is typed", 157, -1, 16, 0, { { 0x8008, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const char *const typed[] = { "4006381333931", "400638133393", "96385074", "12345" };
   static const unsigned changes[] = { 62, 62, 46, 0 }; /* 30 bars, or 22 */
   unsigned i;
   int ok;

   type_key = NULL;
   own_code = barcode_code;
   ok       = play(&t) && type_key;
   own_code = NULL;
   for (i = 0; ok && i < 4; i++)
   {
      const char *digit;
      unsigned before = ram(0x0041);
      int frames;
      for (digit = typed[i]; *digit; digit++)
         type_key(true, RETROK_0 + (*digit - '0'), 0, 0);
      type_key(true, RETROK_RETURN, 0, 0);
      for (frames = 0; frames < 12; frames++)
         c.run();
      ok = ((ram(0x0041) - before) & 0xFF) == changes[i];
   }
   c.unload_game();
   check(ok, t.name);
}

/* What is written to the EEPROMs of the reader and of a game: pairs of the low
 * byte of a register at $8000, and data */
static unsigned char pairs[2][256];
static unsigned pair_count;

static void pair(unsigned reg, unsigned data)
{
   pairs[0][pair_count]   = (unsigned char)reg;
   pairs[1][pair_count++] = (unsigned char)data;
}

/* The lines of the first are both in $800D; of the second, the clock is in $8000 */
static void serial(int second, unsigned sda, unsigned scl)
{
   if (!second)
      pair(0x0D, sda << 6 | scl << 5);
   else
   {
      pair(0x00, 0x00);
      pair(0x0D, sda << 6);
      pair(0x00, scl << 3);
   }
}

static void serial_write(int second, const unsigned char *bytes, unsigned count)
{
   unsigned i;
   int bit;
   serial(second, 1, 1);
   pair(0x0D, second ? 0 : 0x20);               /* start */
   for (i = 0; i < count; i++)
      for (bit = 8; bit >= 0; bit--)
      {
         unsigned sda = bit ? bytes[i] >> (bit - 1) & 1 : 1;
         if (!second)
            serial(0, sda, 0);
         serial(second, sda, 1);
      }
   pair(second ? 0x00 : 0x0D, 0x00);
   pair(0x0D, 0x00);
   pair(second ? 0x00 : 0x0D, second ? 0x08 : 0x20);
   pair(0x0D, second ? 0x40 : 0x60);            /* stop */
   pair(0x00, 0x00);
}

static void serial_code(void)
{
   unsigned i, loop;
   unsigned const table = CODE + pc + 22;
   op(0xA2, 0x00);
   loop = CODE + pc;
   op_abs(0xBC, table);
   op_abs(0xBD, table + pair_count);
   op_abs(0x99, 0x8000);
   op(0xE8, 0xE0);
   code[pc++] = (unsigned char)pair_count;
   op(0xF0, 0x03);
   op_abs(0x4C, loop);
   op_abs(0x4C, CODE + pc);
   for (i = 0; i < pair_count * 2; i++)
      code[pc++] = pairs[i >= pair_count][i % pair_count];
}

static void test_two_eeproms(void)
{
   static const case_t t = { "157: both EEPROMs are saved", 157, -1, 16, 0, { { 0x8008, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const unsigned char first[]  = { 0xA0, 0x21, 0xA5 };
   static const unsigned char second[] = { 0x22 << 1, 0x5A };
   const unsigned char *save;
   int ok;

   pair_count = 0;
   serial_write(0, first, 3);
   serial_write(1, second, 2);
   own_code = serial_code;
   ok       = play(&t) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x200;
   own_code = NULL;
   save     = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok       = save && save[0x121] == 0xA5 && save[0x22] == 0x5A;
   c.unload_game();
   check(ok, t.name);
}

/* A reset changes the pads that are read in place of two bits of PRG. */
static void test_pads(void)
{
   static const case_t t = { "178: a reset selects other pads", 178, 3, 16, 0, { { 0x6000, 1 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int frames;
   int ok = play(&t) && ram(RESULT + 3) == 3;

   if (ok)
      c.reset();
   for (frames = 0; ok && frames < 10; frames++)
      c.run();
   ok = ok && ram(RESULT + 3) == 0;
   c.unload_game();
   check(ok, t.name);
}

/* Boards that count resets for their menu show the number in place of PRG, or
 * at an address of its own. */
static void test_jumpers(void)
{
   static const case_t t[] = {
      { "439: a reset is counted at $6000", 439, 0, 16, 0, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6000, 0 },
      { "624: a reset is counted in the low lines of PRG", 624, 0, 16, 0, { { 0x8024, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x9FFA, 0 },
      { "412: a reset is counted at $5000", 412, 0, 16, 16, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5000, 0 },
      { "319: a reset turns a pad at $5000", 319, 0, 8, 16, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x5000, 0 },
      { "428: a reset is counted at $6000", 428, 0, 8, 8, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6000, 0 },
      { "380: a reset is counted in the low lines of PRG", 380, 0, 32, 0, { { 0x810C, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x9FF1, 0 },
      { "519: a reset is counted in the low lines of PRG", 519, 0, 32, 16, { { 0x8142, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x9FF1, 0 } };
   static const unsigned expected[7][2] = { { 0, 1 }, { 4, 0 }, { 0, 1 }, { 0, 0x40 }, { 0, 1 }, { 6, 0 }, { 4, 0 } }; /* $9FF0 has the bank */
   unsigned i;

   for (i = 0; i < 7; i++)
   {
      int frames;
      unsigned before;
      int ok = play(&t[i]);
      before = ok ? ram(EXTRA) : 0;
      if (ok)
         c.reset();
      for (frames = 0; ok && frames < 10; frames++)
         c.run();
      ok = ok && before == expected[i][0] && ram(EXTRA) == expected[i][1];
      c.unload_game();
      check(ok, t[i].name);
   }
}

/* The last of 256 KiB of CHR RAM is not the end of 128. */
static void test_chr_ram(void)
{
   static const case_t t = { "176: 256 KiB of CHR RAM", 176, 1, 16, 0,
      { { 0x8000, 2 }, { 0x8001, 0xFF }, { 0x1000, 0x34 }, { 0x8001, 0x7F }, { 0x1000, 0x12 },
        { 0x8001, 0xFF } },
      { X, X, X, X }, { X, X, X, X, 0x34, X, X, X }, 0, 0 };
   int ok;

   chr_ram = 0x0C;
   ok      = play(&t) && as_expected(&t);
   chr_ram = 0;
   c.unload_game();
   check(ok, t.name);
}

/* CHR ROM can be run, as PRG that comes after it, by games that use CHR RAM. */
static void test_chr_as_prg(void)
{
   static const case_t t = { "351: CHR ROM as PRG", 351, 0, 16, 32,
      { { 0x5001, 0x53 }, { 0x5002, 0x11 }, { 0x1000, RAM } },
      { X, X, X, X }, { X, X, X, X, RAM, X, X, X }, 0x8400, 0x41 };
   int ok;

   chr_ram = 7;
   ok      = play(&t) && as_expected(&t);
   chr_ram = 0;
   c.unload_game();
   check(ok, t.name);
}

/* Tile 0 is of a color in the 4 KiB of one nametable, and of another in those of
 * the other. Where $2007 has gone on to selects what is written. */
static void keyboard_code(void)
{
   static const unsigned char colors[] = { 0x0F, 0x16, 0x2A, 0x12 };
   unsigned i, loop;
   fill(0x2000, 0x100, 0);
   fill(0x2100, 0x100, 0);
   fill(0x2200, 0x100, 0);
   fill(0x2300, 0x100, 0);                      /* goes on to $2400 */
   fill(0x0000, 8, 0x00);
   fill(0x0008, 8, 0xFF);
   fill(0x2400, 0x100, 0);
   fill(0x2500, 0x100, 0);
   fill(0x2600, 0x100, 0);
   fill(0x2700, 0x100, 0);                      /* and to $2800, the first again */
   fill(0x0000, 8, 0xFF);
   fill(0x0008, 8, 0x00);
   for (i = 0; i < 4; i++)
   {
      ppu_addr(0x3F00 + i);
      store(0x2007, colors[i]);
   }
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2005, 0x90);                         /* the first until between two spots */
   store(0x2005, 0x00);
   store(0x2000, control);
   store(0x2001, 0x0A);
   op_abs(0x4C, loop);
}

static void test_keyboards(void)
{
   static const case_t t[] = {
      { "514: each nametable has its tiles", 514, 0, 2, 0, { { 0x8000, 0x80 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "518: each nametable has its tiles", 518, 0, 2, 0, { { 0x5200, 6 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   unsigned i;

   own_code = keyboard_code;
   for (i = 0; i < 2; i++)
   {
      unsigned long left, right;
      int ok;
      control = 0;
      ok      = play(&t[i]) && pixels[0] == pixels[2] && pixels[1] == pixels[3] && pixels[0] != pixels[1];
      left    = pixels[0];
      right   = pixels[1];
      c.unload_game();
      control = 1;
      ok      = ok && play(&t[i]) && pixels[0] == right && pixels[1] == left;
      c.unload_game();
      control = 0x10;                           /* the second table is that of one */
      ok      = ok && play(&t[i]) && pixels[0] == right && pixels[1] == right;
      c.unload_game();
      check(ok, t[i].name);
   }
   control  = 0;
   own_code = NULL;
}

/* The second nametable has the tile that the first one shows, and changes it. */
static void nametable_tile_code(void)
{
   static const unsigned char colors[] = { 0x0F, 0x16, 0x2A, 0x12 };
   unsigned i, loop;
   for (i = 0; i < 4; i++)
      fill(0x2000 + i * 0x100, 0x100, 0xC1);
   fill(0x2400, 0x100, 0);
   ppu_addr(0x3F00);
   for (i = 0; i < 16; i++)
      store(0x2007, colors[i & 3]);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   for (i = 0; i < 9; i++)
   {
      op_abs(0x2C, 0x2002);
      op(0x10, 0xFB);
      store(0x2001, 0x0A);
   }
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   op(0xA5, 0x02);                              /* set by the test */
   op(0xA2, 0x24);
   op_abs(0x8E, 0x2006);
   op(0xA2, 0x10);
   op_abs(0x8E, 0x2006);
   for (i = 0; i < 8; i++)
      op_abs(0x8D, 0x2007);
   store(0x2000, 0x00);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   op_abs(0x4C, loop);
}

static void test_nametable_tiles(void)
{
   static const case_t t = { "542: a nametable shown as tiles", 542, 0, 16, 32, { { 0x9000, 0 }, { 0xD800, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned long before = 0;
   int frames;
   int ok;

   own_code = nametable_tile_code;
   ok       = play(&t);
   own_code = NULL;
   for (frames = 0; ok && frames < 24; frames++)
   {
      if (frames == 12)
         before = pixels[0];
      ((unsigned char *)c.get_memory_data(RETRO_MEMORY_SYSTEM_RAM))[2] = (frames < 12) ? 0 : 0xFF;
      c.run();
   }
   ok = ok && before != pixels[0] && pixels[0] == pixels[2] && pixels[1] == pixels[3];
   c.unload_game();
   check(ok, t.name);
}

/* There are 64 KiB, of which a battery keeps all. */
static void test_large_ram(void)
{
   static const case_t t = { "543: RAM by a register, all of it kept", 543, 0, 64, 0,
      { { 0x6000, 0x11 }, { 0x5000, 8 }, { 0x5000, 8 }, { 0x5000, 8 }, { 0x5000, 0 }, { 0x6123, 0x77 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x6123, 0x77 };
   const unsigned char *kept;
   int ok;

   battery = 7;
   ok      = play(&t) && as_expected(&t) && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x10000;
   kept    = ok ? (const unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok      = ok && kept[0] == 0x11 && kept[0xE123] == 0x77;
   battery = 0;
   c.unload_game();
   check(ok, t.name);
}

/* ---- the sound of a disk system ---- */

static const write_t *sound_writes; /* until address 0 */

/* Half of the wave is at its highest, the other at 0. */
static void sound_code(void)
{
   unsigned i;
   store(0x4015, 0x00);
   store(0x4089, 0x80);
   for (i = 0; i < 2; i++)
   {
      unsigned loop;
      op(0xA2, 0x1F);
      op(0xA9, i ? 0x3F : 0x00);
      loop = pc;
      op_abs(0x9D, 0x4040 + i * 0x20);
      op(0xCA, 0x10);
      code[pc] = (unsigned char)(loop - pc - 1);
      pc++;
   }
   store(0x4089, 0x00);
   for (i = 0; sound_writes[i].addr; i++)
      store(sound_writes[i].addr, sound_writes[i].data);
   i = CODE + pc;
   op_abs(0xAD, 0x4090);
   op(0x85, 0x41);
   op_abs(0x4C, i);
}

/* How often it goes up in a second, and by how much */
static unsigned sound_rises(const case_t *t, const write_t *writes, int state)
{
   size_t size;
   void *saved;
   int frames;
   int ok;

   sound_writes = writes;
   own_code     = sound_code;
   ok           = play(t);
   own_code     = NULL;
   size         = ok ? c.serialize_size() : 0;
   saved        = malloc(size + 1);
   for (frames = 0; ok && saved && frames < 60; frames++)
      c.run();
   quietest = 0x7FFF;
   loudest  = -0x7FFF;
   for (frames = 0; ok && saved && frames < 30; frames++)
      c.run();
   rises       = 0;
   rise_middle = (quietest + loudest) / 2;
   for (frames = 0; ok && saved && frames < 60; frames++)
   {
      if (state)
         ok = c.serialize(saved, size) && c.unserialize(saved, size);
      c.run();
   }
   free(saved);
   return ok ? rises : 0;
}

static void test_disk_sound(void)
{
   static const unsigned short mappers[] = {
      42, 103, 125, 303, 306, 307, 309, 347, 353, 359, 535, 538, 539, 540, 548, 549 };
   /* 1789773 * $400 / 2^22 = 437 */
   static const write_t tone[]   = { { 0x4080, 0xA0 }, { 0x4082, 0x00 }, { 0x4083, 0x04 }, { 0, 0 } };
   static const write_t half[]   = { { 0x4080, 0x90 }, { 0x4082, 0x00 }, { 0x4083, 0x04 }, { 0, 0 } };
   static const write_t master[] = { { 0x4080, 0xA0 }, { 0x4089, 2 }, { 0x4082, 0x00 }, { 0x4083, 0x04 }, { 0, 0 } };
   static const write_t bent[]   = { { 0x4080, 0xA0 }, { 0x4084, 0x90 }, { 0x4085, 0x20 }, { 0x4082, 0x00 },
      { 0x4083, 0x04 }, { 0, 0 } };
   static const write_t rising[] = { { 0x4080, 0x80 }, { 0x408A, 1 }, { 0x4080, 0x40 }, { 0x4082, 0x00 },
      { 0x4083, 0x04 }, { 0, 0 } };
   static const write_t halted[] = { { 0x4080, 0xA0 }, { 0x4082, 0x00 }, { 0x4083, 0x84 }, { 0, 0 } };
   case_t t = { "", 42, 0, 16, 1, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned count;
   unsigned i;
   int level;
   int ok = 1;

   for (i = 0; i < sizeof(mappers) / sizeof(mappers[0]); i++)
   {
      t.mapper = mappers[i];
      count    = sound_rises(&t, tone, 0);
      ok       = ok && count >= 434 && count <= 440 && loudest - quietest > 8000;
      c.unload_game();
   }
   check(ok, "disk sound: the pitch of a tone, on each board");
   level    = loudest - quietest;
   t.mapper = 42;

   count = sound_rises(&t, tone, 1);
   ok    = count >= 434 && count <= 440;
   c.unload_game();
   check(ok, "disk sound: goes on after loading a state");

   sound_rises(&t, half, 0);
   ok = abs((loudest - quietest) * 2 - level) < level / 20;
   c.unload_game();
   sound_rises(&t, master, 0);
   ok = ok && abs((loudest - quietest) * 2 - level) < level / 20;
   c.unload_game();
   check(ok, "disk sound: both volumes");

   count = sound_rises(&t, bent, 0);             /* by a half */
   ok    = count >= 652 && count <= 658;
   c.unload_game();
   check(ok, "disk sound: a bent pitch");

   sound_rises(&t, rising, 0);
   ok = ram(0x41) == 0x60 && abs(loudest - quietest - level) < level / 20;
   c.unload_game();
   check(ok, "disk sound: the volume rises until it's full");

   sound_rises(&t, halted, 0);
   ok = loudest - quietest < level / 100;
   c.unload_game();
   check(ok, "disk sound: a halted wave is silent");
}

/* A byte of flash is cleared, by a command that takes three addresses. */
static void test_flash_commands(void)
{
   static const case_t t[] = {
      { "595: writes to its flash", 595, 0, 32, 0,
         { { 0xC000, 1 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0x9555, 0xAA },
           { 0xC000, 0 }, { 0xAAAA, 0x55 },
           { 0xC000, 1 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0xC000, 0 }, { 0x9555, 0xA0 },
           { 0xC000, 0 }, { 0xBFF0, 0 } },
         { 0, 0, 0x3E, 0x3F }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "406: and another", 406, 1, 16, 16,
         { { 0xE000, 6 }, { 0xE001, 2 }, { 0x9555, 0xAA }, { 0xAAAA, 0x55 }, { 0x9555, 0xA0 }, { 0xBFF0, 0 } },
         { 2, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "406: that says which it is", 406, 1, 16, 16,
         { { 0xE000, 6 }, { 0xE001, 2 }, { 0x9555, 0xAA }, { 0xAAAA, 0x55 }, { 0x9555, 0x90 } },
         { 1, 1, 1, 1 }, { X, X, X, X, X, X, X, X }, 0x9FF1, 0xA4 },
      { "406: until told to stop", 406, 1, 16, 16,
         { { 0xE000, 6 }, { 0xE001, 2 }, { 0x9555, 0xAA }, { 0xAAAA, 0x55 }, { 0x9555, 0x90 }, { 0x8000, 0xF0 } },
         { 2, 1, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "451: and that has its commands elsewhere", 451, 0, 32, 16,
         { { 0x8555, 0xAA }, { 0x82AA, 0x55 }, { 0x8555, 0xA0 }, { 0xBFF0, 0 } },
         { 0, 0, 0x3E, 0x30 }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   unsigned i;

   for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
   {
      int ok;
      battery = 7;
      ok      = play(&t[i]) && as_expected(&t[i]);
      battery = 0;
      c.unload_game();
      check(ok, t[i].name);
   }
}

/* The menu of 342 keeps what games save in a flash chip. A sector is 128 KiB,
 * and 32 KiB of RAM go before it in the save. */
static void test_large_flash(void)
{
#define LAST_32K  { 0x5000, 0xFF }, { 0x5001, 0xFE }
#define UNLOCK(n) { 0x8AAA, 0xAA }, { 0x8555, 0x55 }, { 0x8AAA, n }
   static const case_t program = { "342: writes to its flash", 342, 0, 16, 0,
      { LAST_32K, { 0x5007, 0x0C }, UNLOCK(0xA0), { 0x8123, 0x5A }, UNLOCK(0xA0), { 0x8123, 0xF3 },
        UNLOCK(0xA0), { 0xBFFF, 0x00 }, { 0x5007, 0x08 }, UNLOCK(0xA0), { 0x8124, 0x00 },
        { 0x5007, 0x09 }, { 0x6000, 0x77 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x8123, 0x52 };
   static const case_t erase = { "342: erases a sector", 342, 0, 16, 0,
      { LAST_32K, { 0x5007, 0x0C }, UNLOCK(0x80), { 0x8AAA, 0xAA }, { 0x8555, 0x55 }, { 0x8000, 0x30 },
        { 0x5007, 0x08 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x8123, 0xFF };
   static const case_t larger = { "", 342, 0, 64, 0, { { 0x5007, 0 } }, { X, X, X, X },
      { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t rom = { "342: PRG can't be written", 342, 0, 16, 0,
      { { 0x5007, 0x0C }, UNLOCK(0xA0), { 0x9FF0, 0x55 }, UNLOCK(0x80), { 0x8AAA, 0xAA }, { 0x8555, 0x55 },
        { 0x8000, 0x30 } },
      { 0, 1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t id = { "342: the flash says what it is", 342, 0, 16, 0,
      { { 0x5007, 0x0C }, { 0x8AAA, 0x98 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x8022, 'R' };
   static const case_t no_id = { "342: and is read again after that", 342, 0, 16, 0,
      { { 0x5007, 0x0C }, { 0x8AAA, 0x98 }, { 0x8000, 0xF0 } },
      { 0, 1, 0xE, 0xF }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t none = { "342: none without a battery", 342, 0, 16, 0,
      { LAST_32K, { 0x5007, 0x0C }, { 0x8AAA, 0x98 } },
      { 0x1C, 0x1D, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 };
#undef LAST_32K
#undef UNLOCK
   enum { ram_size = 0x8000, flash_size = 0x800000, last = ram_size + flash_size - 0x8000 };
   size_t size;
   unsigned char *save;
   unsigned i;
   int ok;

   battery = 9;                                 /* 32 KiB, as on the board */
   ok      = play(&program) && as_expected(&program)
         && c.get_memory_size(RETRO_MEMORY_SAVE_RAM) == ram_size + flash_size;
   save    = ok ? (unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok      = save && save[0] == 0x77 && save[last + 0x123] == 0x52 && save[last + 0x124] == 0xFF
         && save[last + 0x3FFF] == 0 && save[last + 0x4000] == 0xFF && save[last - 1] == 0xFF;
   if (ok)
   {
      c.reset();
      for (i = 0; i < 3; i++)
         c.run();
      ok = save[last + 0x123] == 0x52 && save[0] == 0x77;
      save[last + 0x123] = 0x12;                /* as if a save had been loaded */
      c.run();
      c.run();
      ok = ok && ram(EXTRA) == 0x12;
   }
   c.unload_game();
   check(ok, program.name);

   /* a state has the RAM, but not the chip, nor as much of it as there is PRG */
   ok   = play(&program);
   size = c.serialize_size();
   c.unload_game();
   ok   = ok && play(&larger) && c.serialize_size() == size;
   c.unload_game();
   check(ok, "342: as large as other states");

   ok   = write_rom(&erase) && load_game(ROM_NAME);
   save = ok ? (unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   if (save)
   {
      memset(save, 0, ram_size + flash_size);
      for (i = 0; i < 10; i++)
         c.run();
      ok = as_expected(&erase) && save[ram_size + flash_size - 0x20001] == 0
            && save[ram_size + flash_size - 0x20000] == 0xFF && save[ram_size + flash_size - 1] == 0xFF
            && save[0] == 0;
   }
   c.unload_game();
   check(ok && save, erase.name);

   ok   = write_rom(&rom) && load_game(ROM_NAME);
   save = ok ? (unsigned char *)c.get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
   ok   = 0;
   if (save)
   {
      memset(save, 0x77, ram_size + flash_size);
      for (i = 0; i < 10; i++)
         c.run();
      ok = as_expected(&rom) && save[ram_size] == 0x77 && save[ram_size + 0x1FF0] == 0x77;
   }
   c.unload_game();
   check(ok, rom.name);

   test_state_of(&id, &no_id);
   ok = play(&no_id) && as_expected(&no_id);
   c.unload_game();
   check(ok, no_id.name);
   battery = 0;

   ok = play(&none) && as_expected(&none);
   c.unload_game();
   check(ok, none.name);
}

static void test_samples_and_buttons(void)
{
   static const case_t t[3] = {
      { "413: a ROM of samples", 413, 0, 8, 8, { { 0xC000, 0x80 }, { 0xC000, 0x80 }, { 0xC000, 0 }, { 0xD000, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0xC000, 0x5C },
      { "476: a button on another line", 476, 0, 32, 0, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x4016, 2 },
      { "476: and at the other port", 476, 0, 32, 0, { { 0x0041, 0 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0x4017, 0x12 } };
   int i;

   pressed[0] = 1 << RETRO_DEVICE_ID_JOYPAD_B | 1 << RETRO_DEVICE_ID_JOYPAD_UP | 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT;
   for (i = 0; i < 3; i++)
   {
      int ok;
      samples = i ? 0 : 0x1000;
      ok      = play(&t[i]) && as_expected(&t[i]);
      c.unload_game();
      check(ok, t[i].name);
   }
   samples    = 0;
   pressed[0] = 0;
}

/* Reset selects the next game: of 256 KiB, then of 128 KiB each. */
static void test_games(void)
{
   enum { HALVES = 10 };
   static const case_t halves[HALVES] = {
      { "230: a reset selects the other half", 230, -1, 40, 0, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "233: a reset selects the other half", 233, -1, 64, 0, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "235: a reset selects the other mode", 235, -1, 72, 0, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "362: a reset selects the last game", 362, 0, 64, 64, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "374: a reset selects the next game", 374, 0, 32, 64, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "483: a reset selects the next game", 483, 0, 64, 64, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "352: a reset selects the next game", 352, 0, 8, 4, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "357: a reset selects the next game", 357, 0, 32, 1, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "360: a reset selects the next game", 360, 0, 32, 32, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "613: a reset selects the next game", 613, 0, 32, 64, { { 0x0041, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
   };
   static const unsigned half_last[HALVES][4] = {
      { 0x13, 0x0F, 0x13, 0x0F }, { 3, 0x43, 3, 0x43 }, { 3, 0x8F, 3, 0x8F },
      { 0x0F, 0x4F, 0x0F, 0x4F }, { 0x0F, 0x1F, 0x2F, 0x3F }, { 0x0F, 0x1F, 0x2F, 0x33 },
      { 3, 7, 0x0B, 0x0F }, { 0x0A, 0x1F, 0x2F, 0x3F }, { 3, 3, 5, 7 },
      { 0x0F, 0x1F, 0x2F, 0x3F } };
   static const case_t t = { "116: a reset selects the next game", 116, 3, 32, 64, { { 0xA000, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const unsigned last[] = { 0x1F, 0x2F, 0x3F, 0x1F };
   unsigned i;
   int ok = play(&t);

   for (i = 0; ok && i < sizeof(last) / sizeof(last[0]); i++)
   {
      int frames;
      ok = ram(RESULT + 3) == last[i];
      c.reset();
      for (frames = 0; frames < 10; frames++)
         c.run();
   }
   c.unload_game();
   check(ok, t.name);

   for (i = 0; i < HALVES; i++)
   {
      int resets;
      ok = play(&halves[i]);
      for (resets = 0; ok && resets < 4; resets++)
      {
         int frames;
         ok = ram(RESULT + 3) == half_last[i][resets];
         c.reset();
         for (frames = 0; frames < 10; frames++)
            c.run();
      }
      c.unload_game();
      check(ok, halves[i].name);
   }
}

/* Counts until there is an interrupt. */
static void count_code(void)
{
   unsigned loop;
   op(0xA9, 0x00);
   op(0x85, 0x42);
   op(0x85, 0x43);
   op(0x58, 0xEA);                              /* cli */
   loop = CODE + pc;
   op(0xE6, 0x42);
   op(0xD0, 0x02);
   op(0xE6, 0x43);
   op_abs(0x4C, loop);
}

/* These can count cycles instead of scanlines. */
static void test_cycle_counters(void)
{
   static const case_t t[] = {
      { "24: counts cycles", 24, -1, 8, 8, { { 0xF000, 0 }, { 0xF001, 6 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "85: counts cycles", 85, -1, 8, 8, { { 0xE010, 0 }, { 0xF000, 6 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "446: and so does its VRC6", 446, 0, 32, 32, { { 0x5000, 0x89 }, { 0xF000, 0 }, { 0xF001, 6 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   unsigned i;

   own_code = count_code;
   for (i = 0; i < 3; i++)
   {
      int const ok = play(&t[i]) && ram(IRQ_SEEN) && !ram(0x43) && ram(0x42) > 10 && ram(0x42) < 40;
      c.unload_game();
      check(ok, t[i].name);
   }
   own_code = NULL;
}

/* The key of 468: a byte that is written, and what it makes of three of them */
static void key_bits(unsigned value, unsigned count)
{
   while (count--)
   {
      unsigned const bit = value >> count & 1;
      store(0x5301, bit);
      store(0x5301, 2 | bit);
   }
}

static void key_code(void)
{
   static const unsigned char bytes[3] = { 0x46, 0x02, 0x00 };
   unsigned i;
   for (i = 0; i < 3; i++)
   {
      store(0x5301, 4);
      key_bits(0xA0 | i, 8);
      key_bits(bytes[i], 8);
   }
   op(0xA9, 0x00);
   op(0x85, 0x41);
   store(0x5301, 4);
   key_bits(0xA1, 8);
   for (i = 0; i < 8; i++)
   {
      key_bits(bytes[1] >> (7 - i) & 1, 1);
      op_abs(0xAD, 0x5301);
      op(0x0A, 0x26);                           /* asl; rol $41 */
      code[pc++] = 0x41;
   }
   i = CODE + pc;
   op_abs(0x4C, i);
}

static void test_key(void)
{
   static const case_t t = { "468: its key", 468, 0, 32, 0, { { 0x5700, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   own_code = key_code;
   ok       = play(&t) && ram(0x41) == 75;      /* place $46 has 75 */
   own_code = NULL;
   c.unload_game();
   check(ok, t.name);
}

/* Samples of 594 wait in a queue of 1 KiB, and say when half of it is free. */
static void queue_code(void)
{
   unsigned i, loop;
   store(0x5001, 0xC0);
   op(0xA0, 0x03);
   op(0xA2, 0x00);
   op(0xA9, 0x77);
   loop = pc;
   op_abs(0x8D, 0x5000);
   op(0x49, 0x80);                              /* up, then down */
   op(0xCA, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   op(0x88, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   op_abs(0xAD, 0x5000);
   op(0x85, 0x41);
   i = CODE + pc;
   op_abs(0xAD, 0x5000);
   op(0x85, 0x42);
   op_abs(0x4C, i);
}

static void test_queue(void)
{
   static const case_t t = { "594: plays samples from a queue", 594, 0, 16, 16, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;

   quietest = 0x7FFF;
   loudest  = -0x7FFF;
   own_code = queue_code;
   ok       = play(&t) && !(ram(0x41) & 0x40) && (ram(0x42) & 0x40) && loudest - quietest > 4000;
   own_code = NULL;
   c.unload_game();
   check(ok, t.name);
}

/* A state of a board that became another one has what that is. */
static void test_state_of_others(void)
{
   static const case_t t = { "446: a state has the chip in use", 446, 0, 32, 32,
      { { 0x5001, 0x10 }, { 0x5003, 0xF0 }, { 0x5000, 0x84 }, { 0x8000, 6 }, { 0x8001, 5 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { 0, 1, 2, 3, 4, 5, 6, 7 }, 0, 0 };
   static const case_t t342 = { "342: a state has what it was set to", 342, 0, 64, 0,
      { { 0x5001, 8 }, { 0x5002, 0x70 }, { 0x5003, 0x80 }, { 0x5006, 0x14 }, { 0x5007, 0x80 }, { 0x8000, 6 },
        { 0x8001, 5 } },
      { 0x15, 0x11, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t next342 = { "", 342, 0, 64, 0, { { 0x5001, 4 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t next = { "", 446, 0, 32, 32, { { 0x5000, 0x8D } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   test_state_of(&t342, &next342);
   test_state_of(&t, &next);
}

/* Asks for 8 bits of a serial ROM */
static void serial_rom_code(void)
{
   unsigned i;

   store(0x4139, 4);
   for (i = 0; i < 8; i++)
   {
      unsigned const bit = (0x20 >> (7 - i) & 1) << 3;
      store(0x4139, bit);
      store(0x4139, 2 | bit);
   }
   for (i = 0; i < 8; i++)
   {
      store(0x4139, 0);
      store(0x4139, 2);
      op_abs(0xAD, 0x4139);
      op(0x29, 0x08);
      op(0xC9, 0x08);                           /* carry is the bit */
      op(0x26, 0x41);
   }
   i = CODE + pc;
   op_abs(0x4C, i);
}

/* Copies 16 bytes from $0040 to a nametable, then reads two */
static void short_copy_code(void)
{
   unsigned i;

   ppu_addr(0x2000);
   store(0x4034, 0x49);
   store(0x4014, 0x00);
   ppu_addr(0x2002);
   op_abs(0xAD, 0x2007);
   op_abs(0xAD, 0x2007);
   op(0x85, 0x51);
   op_abs(0xAD, 0x2007);
   op(0x85, 0x52);
   i = CODE + pc;
   op_abs(0x4C, i);
}

static void test_console_chips(void)
{
   static const struct { case_t t; unsigned bits, by; } own[] = {
      { { "256: opcodes with bits 4 and 5 swapped", 256, 11, 16, 16, { { 0x4107, 4 } },
         { 4, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x10, 1 },
      { { "256: with 1 and 2, and 6 and 7", 256, 12, 16, 16, { { 0x4107, 4 } },
         { 4, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x42, 1 },
      { { "256: with 1 and 4", 256, 13, 16, 16, { { 0x4107, 4 } },
         { 4, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x02, 3 },
      { { "256: with 6 and 7", 256, 14, 16, 16, { { 0x4107, 4 } },
         { 4, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x40, 1 },
      { { "256: with 5 and 6", 256, 15, 16, 16, { { 0x4107, 4 } },
         { 4, 0, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x20, 1 },
      { { "256: until a game turns that off", 256, 12, 16, 16, { { 0x4107, 4 }, { 0x411C, 0 }, { 0x4108, 5 } },
         { 4, 5, 0x1E, 0x1F }, { X, X, X, X, X, X, X, X }, 0, 0 }, 0x42, 1 } };
   static const case_t in_prg = { "256: CHR is in PRG if there is none", 256, 0, 16, 0,
      { { 0x2012, 0x11 }, { 0x2013, 0x21 }, { 0x2016, 0x30 } },
      { X, X, X, X }, { 0x30, 0x31, X, X, 0x11, 0x21, X, X }, 0, 0 };
   static const case_t samples8 = { "256: samples of 8 bits", 256, 0, 16, 16,
      { { 0x4030, 0x10 }, { 0x4012, 0x40 }, { 0x4013, 0xFF }, { 0x4015, 0x10 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t copy = { "256: a copy of 16 bytes to VRAM", 256, 0, 16, 16, { { 0x42, 0x5A }, { 0x43, 0xC3 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t bits = { "408: a ROM that is read by bits", 408, 0, 16, 16, { { 0x4107, 4 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t t = { "256: a state has its registers", 256, 0, 16, 16,
      { { 0x4107, 4 }, { 0x4108, 5 }, { 0x2012, 0x11 } },
      { 4, 5, 0x1E, 0x1F }, { X, X, X, X, 0x11, X, X, X }, 0, 0 };
   static const case_t next = { "", 256, 0, 16, 16, { { 0x4107, 1 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned i;
   int ok;

   for (i = 0; i < sizeof(own) / sizeof(own[0]); i++)
   {
      swapped    = own[i].bits;
      swapped_by = own[i].by;
      ok         = play(&own[i].t) && as_expected(&own[i].t);
      swapped    = 0;
      c.unload_game();
      check(ok, own[i].t.name);
   }

   tiles_in_prg = 1;
   ok           = play(&in_prg) && as_expected(&in_prg);
   tiles_in_prg = 0;
   c.unload_game();
   check(ok, in_prg.name);

   quietest = 0x7FFF;
   loudest  = -0x7FFF;
   ok       = play(&samples8) && loudest - quietest > 2000;
   c.unload_game();
   check(ok, samples8.name);

   own_code = short_copy_code;
   ok       = play(&copy) && ram(0x51) == 0x5A && ram(0x52) == 0xC3;
   c.unload_game();
   check(ok, copy.name);

   own_code = serial_rom_code;
   samples  = 0x100;
   ok       = play(&bits) && ram(0x41) == 0x5A;
   samples  = 0;
   own_code = NULL;
   c.unload_game();
   check(ok, bits.name);

   test_state_of(&t, &next);
}

/* A picture of tile 'mode', whose 128 colors tell which they are on a VT32. A
 * sprite is in the upper half, and the second half of one of 16 pixels in the
 * lower. */
static unsigned sprite_attr;

static void colors_code(void)
{
   unsigned i, loop;
   ppu_addr(0x3F00);
   for (i = 0; i < 2; i++)
   {
      op(0xA2, 0x00);
      loop = pc;
      code[pc++] = 0x8A;                        /* txa */
      if (i)
      {
         code[pc++] = 0x0A;                     /* bit 6 */
         code[pc++] = 0x0A;
         op(0xA9, 0x00);
         code[pc++] = 0x2A;
      }
      else
         op(0x29, 0x3F);
      op_abs(0x8D, 0x2007);
      code[pc++] = 0xE8;
      op(0xE0, 0x80);
      op(0xD0, 0);
      code[pc - 1] = (unsigned char)(loop - pc);
   }
   ppu_addr(0x3F00);                            /* has $3F10 */
   store(0x2007, 0x00);
   for (i = 0; i < 4; i++)
      fill(0x2000 + i * 0x100, 0x100, mode);
   fill(0x23C0, 0x40, 0xE4);
   op(0xA9, 0xFF);
   op(0xA2, 0x00);
   loop = pc;
   op_abs(0x9D, 0x0700);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   for (i = 0; i < 2; i++)
   {
      store(0x0700 + i * 4, i ? 188 : 68);
      store(0x0701 + i * 4, 0x83);
      store(0x0702 + i * 4, sprite_attr);
      store(0x0703 + i * 4, i ? 40 : 48);
   }
   loop = CODE + pc;
   op_abs(0xAD, 0x2002);
   op(0x10, 0xFB);
   op(0x29, 0x40);
   op(0x85, 0x41);                              /* a hit in the last frame */
   store(0x4014, 0x07);
   store(0x2000, 0x08);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x1E);
   op_abs(0x4C, loop);
}

/* The entry of the palette that has the color of a pixel */
static unsigned entry_of(unsigned long pixel)
{
   uint16_t n;
   unsigned char bytes[2];
   bytes[0] = (unsigned char)(pixel >> 8);
   bytes[1] = (unsigned char)pixel;
   memcpy(&n, bytes, 2);
   return n >> 12 | (n >> 7 & 15) << 4;
}

/* The color of a tile at an address in CHR, as bits of an entry */
static unsigned color_at(unsigned long addr, int planes, int wide_bus)
{
   unsigned long const tile = addr / 16;
   if (wide_bus)
      return ((solid(tile) & 1) | (solid(tile + 1) & 1) << 1) * 0x21;
   return solid(tile) | (planes ? solid(tile + 1) << 5 : 0);
}

static int shows(unsigned bits, unsigned bg0, unsigned bg1, unsigned bg_low, unsigned sprite, unsigned right)
{
   unsigned const front = (sprite && !((sprite_attr & 0x20) && (bg_low & 0x63))) ? sprite | 0x14 : bg_low;
   unsigned const other = (right && !((sprite_attr & 0x20) && (bg_low & 0x63))) ? right | 0x14 : bg_low;
   unsigned want[6];
   unsigned i;
   int ok = 1;
   want[0] = want[2] = bg0;
   want[1] = want[3] = bg1;
   want[4] = front;
   want[5] = other;
   for (i = 0; i < 6; i++)
   {
      if (!(want[i] & 0x63))
         want[i] = 0;
      if (entry_of(pixels[i]) != want[i])
      {
         printf("  $%02X, tile $%02X: spot %u has $%02X, not $%02X\n", bits, mode, i,
               entry_of(pixels[i]), want[i]);
         ok = 0;
      }
   }
   if ((ram(0x41) != 0) != ((sprite || right) && (bg_low & 0x63)))   /* of either half */
   {
      printf("  $%02X, tile $%02X: %s hit\n", bits, mode, ram(0x41) ? "a" : "no");
      ok = 0;
   }
   return ok;
}

/* The first byte of each plane of tile 'mode', as $2007 has them, to $41-$44 */
static void planes_code(void)
{
   unsigned i;
   for (i = 0; i < 4; i++)
   {
      ppu_addr(((i & 2) ? 0x5800 : 0x1800) + (mode & 0x3F) * 16 + (i & 1) * 8);
      op_abs(0xAD, 0x2007);
      op_abs(0xAD, 0x2007);
      op(0x85, 0x41 + i);
   }
   i = CODE + pc;
   op_abs(0x4C, i);
}

static void test_planes(void)
{
   static const struct
   {
      case_t t;
      unsigned long addr;
      int planes, wide_bus;
   } modes[] = {
#define VT_CASE(name, bits, addr, planes, wide) \
      { { name, 256, 0, 16, 128, { { 0x2014, 0x25 }, { 0x2018, 0x13 }, { 0x2010, bits } }, \
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }, addr, planes, wide }
      VT_CASE("256: $2007 reads two planes",       0x80, 0x49400, 0, 0),
      VT_CASE("256: or four",                      0x86, 0x92800, 1, 0),
      VT_CASE("256: of a bank of its own",         0x9E, 0x95800, 1, 0),
      VT_CASE("256: that alternate",               0xC6, 0x92800, 1, 1)
#undef VT_CASE
   };
   unsigned i, k;
   own_code    = planes_code;
   solid_tiles = 1;
   console     = 9;
   for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
   {
      int ok = 1;
      for (mode = 0; mode < 16 && ok; mode++)
      {
         unsigned const color = color_at(modes[i].addr + mode * (modes[i].planes ? 32 : 16),
               modes[i].planes, modes[i].wide_bus);
         unsigned const bits = (color & 3) | (modes[i].planes ? color >> 3 & 12 : (color & 3) << 2);
         ok = play(&modes[i].t);
         for (k = 0; k < 4; k++)
         {
            unsigned const want = (bits >> k & 1) ? 0xFF : 0;
            if (ok && ram(0x41 + k) != want)
            {
               printf("  plane %u of tile $%02X is $%02X, not $%02X\n", k, mode, ram(0x41 + k), want);
               ok = 0;
            }
         }
         c.unload_game();
      }
      check(ok, modes[i].t.name);
   }
   console     = 0;
   solid_tiles = 0;
   own_code    = NULL;
}

/* ---- a VT369, and what others have of it ---- */

static void keep(unsigned addr, unsigned at)
{
   op_abs(0xAD, addr);
   op(0x85, at);
}

static void stay(void)
{
   unsigned const loop = CODE + pc;
   op_abs(0x4C, loop);
}

/* RAM at $0800, what is at $1000, arithmetic, banks and nametables */
static void chip_code(void)
{
   store(0x0910, 0x5A);
   store(0x0110, 0x11);
   keep(0x0910, 0x41);
   keep(0x1910, 0x42);
   store(0x4130, 0x34);                         /* $1234 * $5678 */
   store(0x4131, 0x12);
   store(0x4134, 0x78);
   store(0x4135, 0x56);
   keep(0x4130, 0x43);
   keep(0x4131, 0x44);
   keep(0x4132, 0x45);
   keep(0x4133, 0x46);
   store(0x4136, 0x00);                         /* / $1000 */
   store(0x4137, 0x10);
   keep(0x4131, 0x47);
   keep(0x4132, 0x48);
   keep(0x4134, 0x49);
   store(0x4112, 5);
   store(0x411C, 0x40);
   keep(0x7FF0, 0x4A);
   store(0x4160, 2);
   keep(0x7FF0, 0x4B);
   keep(0xFFF0, 0x4C);
   store(0x4160, 0);
   store(0x411C, 0);
   store(0x6123, 0x99);
   keep(0x6123, 0x4D);
   store(0x3105, 0x77);
   ppu_addr(0x2105);
   op_abs(0xAD, 0x2007);
   keep(0x2007, 0x4E);
   op(0xA2, 0x60);                              /* after $FFFF comes 0 */
   op(0xA9, 0x66);
   op_abs(0x9D, 0xFFF0);
   op_abs(0xBD, 0xFFF0);
   op(0x85, 0x4F);
   stay();
}

/* How many laps there are in a frame, over 256 */
static void speed_code(void)
{
   unsigned loop;
   store(0x411C, mode);
   op(0xA2, 0x00);
   op(0x86, 0x50);
   op(0x86, 0x51);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   loop = pc;
   op(0xE6, 0x50);
   op(0xD0, 0x02);
   op(0xE6, 0x51);
   op_abs(0x2C, 0x2002);
   op(0x10, 0);
   code[pc - 1] = (unsigned char)(loop - pc);
   op(0xA5, 0x51);
   op(0x85, 0x41);
   stay();
}

/* A program for the CPU that makes the sound: it counts interrupts by a timer at
 * $4F00, and makes a square wave */
static void sound_cpu_code(void)
{
   static const unsigned char program[] = {
      0xA2, 0xFF, 0x9A,                         /* $1800: ldx #$FF; txs */
      0xA9, 0xC0, 0x8D, 0x00, 0x21,             /* 1344 cycles */
      0xA9, 0xFA, 0x8D, 0x01, 0x21,
      0xA9, 0x00, 0x5A,                         /* highest byte of addresses */
      0xA2, 0x01, 0xBF, 0xEF, 0x3F,             /* lda [$003FEF],x */
      0x8D, 0x02, 0x1F,
      0xA2, 0x21, 0x18, 0x62, 0x02, 0x1F,       /* adc to x */
      0x8E, 0x03, 0x1F,
      0xC2, 0x34, 0x8C, 0x04, 0x1F,             /* phx; ply */
      0xA9, 0x03, 0x8D, 0x02, 0x21,
      0x58, 0x4C, 0x2C, 0x18,                   /* wait */
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0xEE, 0x00, 0x1F, 0xD0, 0x03, 0xEE, 0x01, 0x1F, /* $1840: count */
      0xA5, 0x10, 0x18, 0x69, 0x04, 0x85, 0x10, /* change after each 32 */
      0x29, 0x80, 0x4A, 0x8D, 0x00, 0x28,
      0xA9, 0x00, 0x8D, 0x01, 0x28, 0x40 };
   unsigned loop, at;
   op(0xA2, 0x00);
   loop = pc;
   op_abs(0xBD, 0);
   at = pc - 2;
   op_abs(0x9D, 0x4800);
   code[pc++] = 0xE8;
   op(0xE0, sizeof(program));
   op(0xD0, 0);
   code[pc - 1] = (unsigned char)(loop - pc);
   store(0x4FFC, 0x00);
   store(0x4FFD, 0x18);
   store(0x4FF8, 0x40);
   store(0x4FF9, 0x18);
   store(0x4F00, 0);
   store(0x4F01, 0);
   store(0x4162, 0x0D);
   loop = CODE + pc;
   code[at]     = (unsigned char)(loop + 5 * 5 + 3); /* the program is after this */
   code[at + 1] = (unsigned char)((loop + 5 * 5 + 3) >> 8);
   for (at = 0; at < 5; at++)
      keep(0x4F00 + at, 0x41 + at);
   op_abs(0x4C, loop);
   memcpy(code + pc, program, sizeof(program));
   pc += sizeof(program);
}

/* A picture of tile 'mode' and two sprites of tile 3. Colors tell which they are:
 * those of sprites have a bit more. */
static unsigned sprite_format;     /* 0: as on the NES; 1: 512 bytes; 2: large ones */

static void picture369_code(void)
{
   unsigned loop, i;
   ppu_addr(0x3C00);
   for (i = 0; i < 2; i++)
   {
      op(0xA2, 0x00);
      loop = pc;
      code[pc++] = 0x8A;                        /* txa */
      op_abs(0x8D, 0x2007);
      op(0xA9, i ? 0x40 : 0x00);
      op_abs(0x8D, 0x2007);
      op(0xE8, 0xD0);
      code[pc] = (unsigned char)(loop - pc - 1);
      pc++;
   }
   for (i = 0; i < 4; i++)
      fill(0x2000 + i * 0x100, 0x100, mode);
   fill(0x23C0, 0x40, 0xE4);
   op(0xA2, 0x00);                              /* sprites at $0600 */
   loop = pc;
   op(0xA9, 0xF0);
   op_abs(0x9D, 0x0600);
   op_abs(0x9D, 0x0700);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   for (i = 0; i < 2; i++)
   {
      static const unsigned char where[3][4] = { { 0, 1, 2, 3 }, { 0, 0x80, 0, 0x80 }, { 0, 1, 3, 7 } };
      unsigned const from = 0x0600 + (sprite_format == 1 ? i : sprite_format ? i * 8 : i * 4);
      store(from, i ? 188 : 68);
      store(from + where[sprite_format][1], 3);
      store(from + where[sprite_format][2] + (sprite_format == 1 ? 0x100 : 0),
            i ? sprite_attr >> 8 : sprite_attr & 0xFF);
      store(from + where[sprite_format][3] + (sprite_format == 1 ? 0x100 : 0), 48);
      if (sprite_format == 2)
      {
         store(from + 2, 0);
         store(from + 6, 0);
      }
   }
   store(0x4201, 0x06);
   loop = CODE + pc;
   op_abs(0xAD, 0x2002);
   op(0x10, 0xFB);
   op(0x29, 0x40);
   op(0x85, 0x41);                              /* a hit in the last frame */
   store(0x2000, 0x00);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x1E);
   op_abs(0x4C, loop);
}

/* The color of a pixel, as it was written */
static unsigned rgb15(unsigned long pixel)
{
   uint16_t n;
   unsigned char bytes[2];
   bytes[0] = (unsigned char)(pixel >> 8);
   bytes[1] = (unsigned char)pixel;
   memcpy(&n, bytes, 2);
   return (n >> 1 & 0x7FE0) | (n & 0x1F);
}

static unsigned nibble(unsigned long addr, unsigned pixel)
{
   return chr_byte(addr + pixel / 2) >> (pixel & 1) * 4 & 15;
}

/* The upper part is a new kind of picture, whose color then changes, and unless mode
 * is set the lower one has a sprite of the NES. */
static void split369_code(void)
{
   unsigned loop, i, k;
   ppu_addr(0x3F00);
   for (i = 0; i < 0x20; i++)
      store(0x2007, i & 3 ? 0x30 : 0x0F);
   op(0xA2, 0x00);
   op(0xA9, 0xF0);
   loop = pc;
   op_abs(0x9D, 0x0600);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   store(0x0600, 188);
   store(0x0601, 3);
   store(0x0602, 0);
   store(0x0603, 48);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x4014, 0x06);
   store(0x201E, 0x04);
   store(0x5000, 0x11);
   store(0x2001, 0x10);
   for (k = 0; k < 2; k++)
   {
      op(0xA0, k ? 2 : 12);
      op(0xA2, 0x00);
      op(0xCA, 0xD0);                           /* dex, bne */
      op(0xFD, 0x88);                           /* dey */
      op(0xD0, 0xFA);
      if (!k)
         store(0x5000, 0x22);
      else if (!mode)
         store(0x201E, 0x00);
   }
   op_abs(0x4C, loop);
}

/* Whether what is run from a state, saved after each of so many frames, is what it
 * would have been without */
static int goes_on(const case_t *t, unsigned frames)
{
   unsigned k, i;
   int ok = 1;
   for (k = 0; k < frames && ok; k++)
   {
      unsigned char *states;
      size_t size;
      ok     = play(t);
      size   = c.serialize_size();
      states = (unsigned char *)calloc(size, 3);
      for (i = 0; i < k; i++)
         c.run();
      ok = ok && states && c.serialize(states, size);
      for (i = 0; i < 20; i++)
         c.run();
      ok = ok && c.serialize(states + size, size);
      c.unload_game();
      ok = ok && play(t) && c.unserialize(states, size);
      for (i = 0; i < 20; i++)
         c.run();
      ok = ok && c.serialize(states + size * 2, size) && !memcmp(states + size, states + size * 2, size);
      c.unload_game();
      free(states);
   }
   return ok;
}

/* Counts until an interrupt of the frame counter, some frames after others that
 * were only read */
static void frame_irq_code(void)
{
   unsigned loop;
   store(0x4017, 0x00);
   op(0xA9, 0x00);
   op(0x85, 0x50);
   op(0x85, 0x51);
   op(0x85, 0x52);
   op(0x85, 0x53);
   loop = pc;
   op_abs(0xAD, 0x4015);
   op(0xE6, 0x50);
   op(0xD0, 0x00);
   code[pc - 1] = (unsigned char)(loop - pc);
   op(0xE6, 0x51);
   op(0xA5, 0x51);
   op(0xC9, 0x34);
   op(0xD0, 0x00);
   code[pc - 1] = (unsigned char)(loop - pc);
   op(0x58, 0xEA);                              /* cli */
   loop = CODE + pc;
   op(0xE6, 0x52);
   op(0xD0, 0xFC);
   op(0xE6, 0x53);
   op_abs(0x4C, loop);
}

static void high_ram_code(void)
{
   unsigned loop;
   store(0x6000, 0x5A);
   loop = CODE + pc;
   keep(0x6000, 0x41);
   op_abs(0x4C, loop);
}

static void read_chr_code(void)
{
   unsigned const loop = CODE + pc;
   ppu_addr(0x0400);
   op_abs(0xAD, 0x2007);
   keep(0x2007, 0x41);
   op_abs(0x4C, loop);
}

static void test_going_on(void)
{
#define GOING(name, mapper, prg, chr) \
   { name, mapper, -1, prg, chr, { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
   static const case_t irq     = GOING("0: interrupts of the APU, from a state", 0, 2, 1);
   static const case_t kept    = GOING("0: a battery has RAM at $6000", 0, 2, 1);
   static const case_t nothing = GOING("0: without one there's none, from a state", 0, 2, 1);
   static const case_t clone   = GOING("253: banks of CHR, from a state", 253, 16, 64);
#undef GOING
   unsigned frames;
   int ok;

   own_code = frame_irq_code;
   ok       = play(&irq);
   for (frames = 0; frames < 20; frames++)
      c.run();
   ok = ok && ram(IRQ_SEEN);
   c.unload_game();
   ok = ok && goes_on(&irq, 8);
   check(ok, irq.name);

   own_code = high_ram_code;
   battery  = 7;
   ok       = play(&kept) && ram(0x41) == 0x5A;
   battery  = 0;
   c.unload_game();
   check(ok, kept.name);
   ok       = play(&nothing) && ram(0x41) != 0x5A;
   c.unload_game();
   check(ok && goes_on(&nothing, 1), nothing.name);

   own_code = read_chr_code;
   check(goes_on(&clone, 1), clone.name);
   own_code = NULL;
}

/* mode is where tiles come from: the nametables, the RAM of the MMC5 or all of one,
 * and for sprites of 8x16, 3; that with ones of 8x8 is 4 */
static void mmc5_code(void)
{
   static const unsigned char colors[] = { 0x0F, 0x11, 0x15, 0x19, 0x0F, 0x21, 0x25, 0x29 };
   unsigned loop, i;
   store(0x5104, 0x02);
   store(0x5101, 0x00);
   store(0x5127, 1);                            /* tiles there are of color 2, */
   store(0x512B, 2);                            /* and here 1 */
   store(0x5106, mode == 2 ? 3 : 0);
   store(0x5107, mode == 2 ? 1 : 0);
   store(0x5105, 0x00);
   for (i = 0; i < 4; i++)
      fill(0x2000 + i * 0x100, 0x100, mode ? 0 : 3);
   fill(0x23C0, 0x40, mode ? 0 : 0x55);
   op(0xA2, 0x00);
   loop = pc;
   op(0xA9, mode == 1 ? 3 : 0);
   for (i = 0; i < 4; i++)
      op_abs(0x9D, 0x5C00 + i * 0x100);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   op(0xA2, 0x40);
   op(0xA9, mode == 1 ? 0x55 : 0);
   loop = pc;
   op_abs(0x9D, 0x5FBF);
   op(0xCA, 0xD0);                              /* dex, bne */
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   ppu_addr(0x3F00);
   for (i = 0; i < 0x20; i++)
      store(0x2007, i % 4 ? colors[(i >> 4) * 4 + i % 4] + (i >> 2 & 1) : 0x0F);
   store(0x5105, mode == 1 ? 0xAA : mode == 2 ? 0xFF : 0x00);
   op(0xA2, 0x00);
   op(0xA9, 0xF0);
   loop = pc;
   op_abs(0x9D, 0x0600);
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   store(0x0600, 188);
   store(0x0601, 0);
   store(0x0602, 0);
   store(0x0603, 48);
   store(0x2003, 0x00);
   store(0x4014, 0x06);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2000, mode == 3 ? 0x20 : 0x00);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x1E);
   op_abs(0x4C, loop);
}

/* A split with 'mode' in $5200, at column 14 of the screen. Its nametable has a solid
 * tile in the first 16 rows, and is scrolled down by 15; the rest has none. */
static void split_code(void)
{
   unsigned loop, i;
   store(0x5104, 0x02);
   store(0x5101, 0x00);
   store(0x5127, 1);
   store(0x5105, 0x00);
   for (i = 0; i < 4; i++)
      fill(0x2000 + i * 0x100, 0x100, 0);
   op(0xA2, 0x00);
   loop = pc;
   for (i = 0; i < 4; i++)
   {
      op(0xA9, i < 2 ? 3 : 0);
      op_abs(0x9D, 0x5C00 + i * 0x100);
   }
   op(0xE8, 0xD0);
   code[pc] = (unsigned char)(loop - pc - 1);
   pc++;
   ppu_addr(0x3F00);
   for (i = 0; i < 4; i++)
      store(0x2007, 0x0F + i * 0x11);
   store(0x5104, mode & 0x100 ? 0x02 : 0x00);
   store(0x5200, mode & 0xFF);
   store(0x5202, 2);                            /* tiles of the colors of the other */
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x5201, 120);
   store(0x2000, 0x00);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x0A);
   op_abs(0x4C, loop);
}

/* Writes to all banks of RAM, then reads each at $6000 and at $8000 */
static void mmc5_ram_code(void)
{
   unsigned i;
   store(0x5100, 3);
   store(0x5102, 2);
   store(0x5103, 1);
   for (i = 8; i--; )
   {
      store(0x5113, i);
      store(0x6123, 0x50 + i);
   }
   store(0x5115, 0x03);
   store(0xA456, 0x77);
   store(0x5102, 0);
   store(0xA456, 0x66);
   for (i = 0; i < 8; i++)
   {
      store(0x5113, i);
      keep(0x6123, 0x41 + i);
      store(0x5114, i);
      keep(0x8123, 0x49 + i);
   }
   store(0x5113, 3);
   keep(0x7FFF, 0x51);
   keep(0x6456, 0x52);
   stay();
}

static void mmc5_count_code(void)
{
   unsigned loop;
   store(0x5104, 0x02);
   loop = CODE + pc;
   op_abs(0xEE, 0x5C10);
   keep(0x5C10, 0x41);
   op_abs(0x4C, loop);
}

/* The first square, for a while if mode is set */
static void mmc5_sound_code(void)
{
   store(0x5015, 0x01);
   store(0x5000, mode ? 0x9C : 0xBC);
   store(0x5002, 0xFD);
   store(0x5003, 0x08);
   keep(0x5015, 0x41);
   store(0x5010, 0x80);
   store(0x5011, 0x00);
   keep(0x5010, 0x42);
   keep(0x5010, 0x43);
   op_abs(0xAD, 0x5015);
   op(0x85, 0x44);
   op_abs(0x4C, CODE + pc - 5);
}

/* Samples are what is read from $8000-$BFFF, with $5010 at 'mode'. With $100 it only
 * waits for the interrupt that a 0 gives. */
static void mmc5_sample_code(void)
{
   unsigned loop, i;
   store(0x5102, 0x02);
   store(0x5103, 0x01);
   store(0x5100, 0x03);
   store(0x5113, 0x00);                         /* the same RAM at $6000 and at $8000 */
   store(0x5114, 0x00);
   store(0x6000, 0x10);
   store(0x6001, 0xF0);
   store(0x6002, 0x00);
   store(0x5010, mode & 0xFF);
   if (mode & 0x100)                            /* the handler doesn't stop it */
   {
      op(0x58, 0xEA);
      op_abs(0xAD, 0x8002);
      stay();
      return;
   }
   op_abs(0xAD, 0x8001);
   keep(0x5010, 0x41);
   op_abs(0xAD, 0x8002);                        /* 0 is for an interrupt */
   keep(0x5010, 0x42);
   keep(0x5010, 0x43);
   op_abs(0xAD, 0x8002);
   op_abs(0xAD, 0x8001);
   keep(0x5010, 0x44);
   loop = CODE + pc;
   for (i = 0; i < 2; i++)
   {
      op(0xA2, i);
      op_abs(0xBD, 0x8000);
      op(0x85, 0x45 + i);
      op(0xA2, 0xFF);
      op(0xCA, 0xD0);
      code[pc++] = 0xFD;
   }
   op_abs(0x4C, loop);
}

static void test_mmc5(void)
{
#define MMC5(name, submapper) \
   { name, 5, submapper, 8, 8, { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
   static const case_t tiles   = MMC5("5: its RAM and one tile as nametables", -1);
   static const case_t sprites = MMC5("5: large sprites have banks of their own", -1);
   static const case_t left    = MMC5("5: some columns with tiles of its own", -1);
   static const case_t kept    = MMC5("5: which are in a state", -1);
   static const case_t going   = MMC5("5: its RAM is in a state", -1);
   static const case_t sound   = MMC5("5: it has squares", -1);
   static const case_t playing = MMC5("5: which go on in a state", -1);
   static const case_t samples = MMC5("5: samples from what is read", -1);
   static const case_t sampling = MMC5("5: which go on in a state too", -1);
   static const struct
   {
      case_t t;
      int battery;
      unsigned char banks[8];   /* that has what each number is for */
   } rams[] = {
      { MMC5("5: 16K of RAM", 0), 8, { 0, 0, 0, 0, 4, 4, 4, 4 } },
      { MMC5("5: 32K of RAM", 0), 9, { 0, 1, 2, 3, 0xFF, 0xFF, 0xFF, 0xFF } },
      { MMC5("5: 64K of RAM", 0), 10, { 0, 1, 2, 3, 4, 5, 6, 7 } },
      { MMC5("5: RAM if it isn't said how much", -1), 9, { 0, 1, 2, 3, 1, 1, 1, 1 } } };
#undef MMC5
   unsigned long first[6];
   unsigned i, k;
   int ok = 1;

   own_code    = mmc5_code;
   solid_tiles = 1;
   for (mode = 0; mode < 3; mode++)
   {
      ok = play(&tiles) && ok;
      c.unload_game();
      if (!mode)
         memcpy(first, pixels, sizeof(first));
      ok = ok && !memcmp(first, pixels, sizeof(first));
   }
   check(ok && first[0] != first[5], tiles.name);
   mode = 4;
   ok = play(&sprites);
   memcpy(first, pixels, sizeof(first));
   c.unload_game();
   mode = 3;
   ok   = play(&sprites) && ok && pixels[0] != first[0] && pixels[5] == first[5];
   c.unload_game();
   check(ok, sprites.name);

   own_code = split_code;
   mode     = 0x80 | 14;                        /* spots 0 and 2 are left of it */
   ok       = play(&left) && pixels[2] != pixels[3] && pixels[0] == pixels[3] && pixels[1] == pixels[3];
   memcpy(first, pixels, sizeof(first));
   c.unload_game();
   mode    |= 0x40;
   ok       = play(&left) && ok && pixels[3] == first[2] && pixels[2] == first[3] && pixels[1] == first[1];
   c.unload_game();
   mode    |= 0x100;
   ok       = play(&left) && ok && pixels[3] == first[3] && pixels[2] == first[3];
   c.unload_game();
   check(ok, left.name);
   mode     = 0x80 | 14;
   check(goes_on(&kept, 2), kept.name);
   solid_tiles = 0;

   own_code = mmc5_ram_code;
   for (i = 0; i < sizeof(rams) / sizeof(rams[0]); i++)
   {
      battery = rams[i].battery;
      ok      = play(&rams[i].t) && ram(0x52) == 0x77;
      for (k = 0; k < 8 && ok; k++)
      {
         unsigned const bank = rams[i].banks[k];
         unsigned const want = 0x50 + bank;
         if (bank != 0xFF && (ram(0x41 + k) != want || ram(0x49 + k) != want))
         {
            printf("  bank %u has $%02X and $%02X, not $%02X\n", k, ram(0x41 + k), ram(0x49 + k), want);
            ok = 0;
         }
      }
      c.unload_game();
      check(ok, rams[i].t.name);
   }
   battery = 0;

   own_code = mmc5_count_code;
   check(goes_on(&going, 2), going.name);

   own_code = mmc5_sound_code;
   for (mode = 0; mode < 2; mode++)
   {
      ok = play(&sound) && (mode || ok) && ram(0x41) == 1 && (ram(0x42) & 0x80) && !(ram(0x43) & 0x80);
      for (i = 0; i < 80; i++)                  /* lengths go by 240 Hz */
      {
         if (i == 60)
            quietest = loudest = 0;
         c.run();
      }
      ok = ok && (ram(0x44) == 0) == mode && (loudest - quietest > 0x800) == !mode;
      c.unload_game();
   }
   check(ok, sound.name);
   mode = 0;
   check(goes_on(&playing, 2), playing.name);

   own_code = mmc5_sample_code;
   for (i = 0; i < 2; i++)
   {
      unsigned const tripped = i ? 0x80 : 0;
      mode     = 0x80 | i;
      ok       = play(&samples) && (!i || ok);
      for (k = 0; k < 30; k++)
      {
         if (k == 20)
            quietest = loudest = 0;
         c.run();
      }
      ok = ok && ram(0x41) == 0 && ram(0x42) == tripped && ram(0x43) == 0 && ram(0x44) == 0
            && ram(0x45) == 0x10 && ram(0x46) == 0xF0 && (loudest - quietest > 0x800) == (i != 0);
      c.unload_game();
   }
   for (i = 0; i < 2; i++)
   {
      mode = 0x101 | i << 7;
      ok   = play(&samples) && ok && !ram(IRQ_SEEN) == !i;
      c.unload_game();
   }
   mode = 0x81;
   check(ok, samples.name);
   check(goes_on(&sampling, 2), sampling.name);
   own_code = NULL;
}

/* Counts as fast as it can */
static void count369_code(void)
{
   unsigned loop;
   store(0x411C, 0x80);
   loop = CODE + pc;
   op(0xE6, 0x50);
   op(0xD0, 0xFC);
   op(0xE6, 0x51);
   op_abs(0x4C, loop);
}

static void test_vt369(void)
{
#define VT_CASE(name, writes) { name, 256, 0, 16, 128, writes, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
#define NONE   { { 0x4107, 0 } }
#define MODE(c, d, e) { { 0x201C, c }, { 0x201D, d }, { 0x201E, e }, { 0x2020, 0x02 }, { 0x2021, 0 }, \
      { 0x2022, 0x10 }, { 0x2023, 0 } }
   static const case_t memory = VT_CASE("256: memory and arithmetic of a VT369", NONE);
   static const case_t vt09   = VT_CASE("256: more RAM on a VT09", NONE);
   static const case_t speed  = VT_CASE("256: a VT369 is three times as fast if asked", NONE);
   static const case_t sound  = VT_CASE("256: the CPU for sound of a VT369", NONE);
   static const case_t split  = VT_CASE("256: a picture of two kinds", NONE);
   static const case_t color  = VT_CASE("256: a color changes within a picture", NONE);
   static const case_t going  = VT_CASE("256: a state has parts of a cycle", NONE);
   static const struct
   {
      case_t t;
      unsigned format;        /* of sprites, as above */
      unsigned attr;          /* of the first, and that of the second over 256 */
      unsigned bg;            /* bytes in a line of a tile */
      unsigned size, line, pixel; /* of a sprite: its bytes, those of a line, and which pixel is seen */
      unsigned bits, pens;    /* bits of its pixels, and what is added to them */
      int other_behind;
   } pictures[] = {
#define HALF 4
      { VT_CASE("256: packed tiles of 16 colors", MODE(0x00, 0x00, 0x04)), 1, 0x2000, 4, 64, 8, HALF, 8, 0, 1 },
      { VT_CASE("256: tiles of 256 colors", MODE(0x02, 0x00, 0x04)), 1, 0x2000, 8, 64, 8, HALF, 8, 0, 1 },
      { VT_CASE("256: mirrored sprites", MODE(0x02, 0x00, 0x04)), 1, 0x6040, 8, 64, 8, 7 - HALF, 8, 0, 1 },
      { VT_CASE("256: sprites of 16 by 16", MODE(0x02, 0x02, 0x04)), 1, 0x0202, 8, 128, 8, HALF, 4, 0x20, 0 },
      { VT_CASE("256: with eight palettes", MODE(0x02, 0x0A, 0x04)), 1, 0x2121, 8, 128, 8, HALF, 4, 0x50, 0 },
      { VT_CASE("256: sprites of 16 colors", MODE(0x12, 0x00, 0x04)), 1, 0x0101, 8, 32, 4, HALF, 4, 0x10, 0 },
      { VT_CASE("256: sprites in the order of the NES", MODE(0x02, 0x00, 0x01)), 0, 0x2000, 8, 64, 8, HALF, 8, 0, 1 },
      { VT_CASE("256: a picture of 512 by 480", MODE(0x04, 0x00, 0x04)), 2, 0x9595, 32, 256, 32, HALF * 2, 8, 0, 0 }
#undef HALF
   };
#undef VT_CASE
#undef MODE
#undef NONE
   static const unsigned char want[] = {
      0x5A, 0x10 ^ 0x5A, 0x60, 0x00, 0x26, 0x06, 0x62, 0x00, 0x60, 5, 7, 1, 0x99, 0x77, 0x66, 0x66 };
   unsigned long before[6];
   size_t size = 0;
   void *state = NULL;
   unsigned i, k, count;
   int ok;

   console  = 10;
   samples  = 0x1000;
   own_code = chip_code;
   ok       = play(&memory);
   for (i = 0; i < sizeof(want); i++)
   {
      unsigned const expected = want[i];
      if (ok && ram(0x41 + i) != expected)
      {
         printf("  $%02X is $%02X, not $%02X\n", 0x41 + i, ram(0x41 + i), expected);
         ok = 0;
      }
   }
   c.unload_game();
   check(ok, memory.name);
   samples = 0;

   console = 8;
   ok      = play(&vt09) && ram(0x41) == 0x5A && ram(0x42) == 0x5A;
   c.unload_game();
   check(ok, vt09.name);

   console  = 10;
   own_code = speed_code;
   mode     = 0;
   ok       = play(&speed) && ram(0x41) == 0x07;
   c.unload_game();
   mode     = 0x80;
   ok       = ok && play(&speed) && ram(0x41) == 0x17;
   c.unload_game();
   check(ok, speed.name);

   own_code = sound_cpu_code;
   ok       = play(&sound);
   quietest = 0x7FFF;
   loudest  = -0x7FFF;
   count    = ram(0x41) | ram(0x42) << 8;
   for (i = 0; i < 20; i++)
      c.run();
   count = ((ram(0x41) | ram(0x42) << 8) - count) & 0xFFFF;
   if (ok && (count < 20 * 266 - 20 || count > 20 * 266 + 20 || loudest - quietest < 0x400))
   {
      printf("  %u interrupts, sound from %d to %d\n", count, quietest, loudest);
      ok = 0;
   }
   ok = ok && ram(0x43) == 1 && ram(0x44) == 0x22 && ram(0x45) == 0x22;
   if (ok)
   {
      size  = c.serialize_size();
      state = malloc(size);
      ok    = state && c.serialize(state, size);
   }
   c.unload_game();
   check(ok, sound.name);
   own_code = chip_code;
   ok       = ok && play(&memory) && c.unserialize(state, size);
   c.run();
   count = ram(0x41) | ram(0x42) << 8;
   c.run();
   count = ((ram(0x41) | ram(0x42) << 8) - count) & 0xFFFF;
   c.unload_game();
   free(state);
   state = NULL;
   check(ok && count > 250 && count < 280, "256: which goes on in a state");

   own_code    = picture369_code;
   solid_tiles = 2;
   for (i = 0; i < sizeof(pictures) / sizeof(pictures[0]); i++)
   {
      ok            = 1;
      sprite_format = pictures[i].format;
      sprite_attr   = pictures[i].attr;
      for (mode = 0x40; mode < 0x50 && ok; mode++)
      {
         unsigned const line_size = pictures[i].bg;
         unsigned const step      = line_size == 32 ? 2 : 1;
         unsigned long const tile = line_size * 8;
         unsigned long sprite     = 0x10 * 0x2000L + 3 * pictures[i].size + 4 * pictures[i].line;
         unsigned pen, expected[6];
         int is_hit;
         for (k = 0; k < 6; k++)
         {
            /* attributes at the spots are 2 and 3, and at the sprites 1 */
            unsigned const attr      = (k >= 4) ? 1 : 2 + (k & 1);
            unsigned long const addr = 2 * 0x2000L + (mode + attr * 256) * tile;
            expected[k] = (line_size == 4) ? nibble(addr, 4) : chr_byte(addr + 4 * step);
         }
         if (pictures[i].bits == 4)
            pen = nibble(sprite, pictures[i].pixel);
         else
            pen = chr_byte(sprite + pictures[i].pixel);
         if (pen)
            pen |= 0x4000 | pictures[i].pens;
         is_hit = pen && expected[4];
         if (pen)
            expected[4] = pen;
         if (pen && !(pictures[i].other_behind && expected[5]))
            expected[5] = pen;
         ok = play(&pictures[i].t);
         for (k = 0; k < 6; k++)
         {
            if (ok && rgb15(pixels[k]) != expected[k])
            {
               printf("  tile $%02X: spot %u has $%04X, not $%04X\n", mode, k, rgb15(pixels[k]), expected[k]);
               ok = 0;
            }
         }
         if (ok && is_hit && !ram(0x41))
         {
            printf("  tile $%02X: no hit\n", mode);
            ok = 0;
         }
         if (ok && i == 3 && !state)
         {
            size  = c.serialize_size();
            state = malloc(size);
            if (state && !c.serialize(state, size))
               size = 0;
            memcpy(before, pixels, sizeof(before));
         }
         c.unload_game();
      }
      check(ok, pictures[i].t.name);
   }
   own_code = chip_code;
   ok       = state && size && play(&memory) && c.unserialize(state, size);
   for (i = 0; ok && i < 3; i++)
      c.run();
   check(ok && !memcmp(before, pixels, sizeof(before)), "256: a state has such pictures");
   c.unload_game();
   free(state);

   own_code    = split369_code;
   solid_tiles = 1;
   mode        = 1;
   ok          = play(&color);
   if (ok && (rgb15(pixels[0]) != 0x11 || rgb15(pixels[2]) != 0x22))
   {
      printf("  $%04X, then $%04X\n", rgb15(pixels[0]), rgb15(pixels[2]));
      ok = 0;
   }
   c.unload_game();
   check(ok, color.name);
   mode = 0;
   ok   = play(&split);
   for (i = 0; i < 70; i++)
      c.run();
   if (ok && (rgb15(pixels[0]) != 0x11 || pixels[4] != pixels[0] || pixels[5] == pixels[3]))
   {
      printf("  $%04lX, $%04lX above and $%04lX, $%04lX below\n", pixels[0], pixels[4], pixels[3], pixels[5]);
      ok = 0;
   }
   c.unload_game();
   check(ok, split.name);

   own_code = count369_code;
   ok       = goes_on(&going, 3);
   check(ok, going.name);
   console     = 0;
   solid_tiles = 0;
   own_code    = NULL;
}

static void test_more_colors(void)
{
   /* where the tiles are: 16 bytes each, or 32 with four planes */
   static const struct
   {
      case_t t;
      unsigned long bg, sprite;
      unsigned bits;
   } modes[] = {
#define VT_CASE(name, bits, eva, a, b) \
      { { name, 256, 0, 16, 128, { { 0x2016, 0x12 }, { 0x2014, 0x25 }, { 0x2018, 0x10 }, { 0x2011, eva }, \
         { 0x4106, eva }, { 0x2010, bits } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }, a, b, bits }
      VT_CASE("256: 4096 colors",                0x80, 0, 0x44C00, 0x49400),
      VT_CASE("256: a background of 16 colors",  0x82, 0, 0x89800, 0x49400),
      VT_CASE("256: sprites of 16 colors",       0x84, 0, 0x44C00, 0x92800),
      VT_CASE("256: both",                       0x86, 0, 0x89800, 0x92800),
      VT_CASE("256: sprites of 16 pixels",       0x85, 0, 0x44C00, 0x92800),
      VT_CASE("256: a bank for each tile",       0x92, 0, 0x4C000, 0x49400),
      VT_CASE("256: with a bit of $4106",        0x92, 1, 0x4E000, 0x49400),
      VT_CASE("256: a bank for each sprite",     0x8C, 0, 0x44C00, 0x96800),
      VT_CASE("256: of four colors",             0x88, 0, 0x44C00, 0x4B400),
      VT_CASE("256: planes that alternate",      0xC6, 0, 0x89800, 0x92800)
#undef VT_CASE
   };
   static const case_t next = { "", 256, 0, 16, 128, { { 0x4107, 1 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t vt02[2] = {
      { "256: none of it on a VT02", 256, 0, 16, 128, { { 0x2010, 0x86 } },
         { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "", 256, 0, 16, 128, { { 0x2010, 0x00 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   unsigned long before[6];
   size_t size = 0;
   void *state = NULL;
   unsigned i;
   int ok;

   own_code    = colors_code;
   solid_tiles = 1;
   console     = 9;
   for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
   {
      unsigned const bits = modes[i].bits;
      int const bg4       = (bits & 0x02) != 0;
      int const sp4       = (bits & 0x04) != 0;
      int const alternate = (bits & 0x40) != 0;
      ok = 1;
      for (mode = 0x44; mode < 0x54 && ok; mode++)
      {
         unsigned long const tile_size = bg4 ? 32 : 16;
         unsigned long bg = modes[i].bg + (mode & 0x3F) * tile_size;
         unsigned long sp = modes[i].sprite + 3 * (sp4 ? 32 : 16);
         unsigned seen[3];
         unsigned sprite, right = 0;
         unsigned k;
         if (mode >= 0x50)
            sprite_attr = 0x15 | (mode & 3) << 5;  /* behind, and mirrored */
         else
            sprite_attr = 0x15;
         for (k = 0; k < 3; k++)
         {
            /* attributes at the spots: 2, 3, and at the sprites 1 */
            unsigned const attr = (k == 0) ? 2 : (k == 1) ? 3 : 1;
            seen[k] = (bits & 0x10) ? color_at(bg + attr * (tile_size * 64), bg4, alternate) :
                  color_at(bg, bg4, alternate) | attr << 2;
         }
         sprite = color_at(sp, sp4, alternate);
         if (bits & 1)
         {
            right  = sprite >> 5;
            sprite = sprite & 3;
            if (sprite_attr & 0x40)
            {
               right  ^= sprite;
               sprite ^= right;
               right  ^= sprite;
            }
         }
         ok = play(&modes[i].t) && shows(bits, seen[0], seen[1], seen[2], sprite, right);
         if (ok && bits == 0x86 && mode == 0x44 && !state)
         {
            size  = c.serialize_size();
            state = malloc(size);
            if (state && !c.serialize(state, size))
               size = 0;
            memcpy(before, pixels, sizeof(before));
         }
         c.unload_game();
      }
      check(ok, modes[i].t.name);
   }

   own_code = NULL;
   ok = state && size && play(&next) && c.unserialize(state, size);
   for (i = 0; i < 3; i++)
      c.run();
   check(ok && !memcmp(before, pixels, sizeof(before)), "256: a state has the colors");
   c.unload_game();
   free(state);

   own_code = colors_code;
   console  = 6;
   mode     = 0x44;
   ok       = play(&vt02[1]);
   memcpy(before, pixels, sizeof(before));
   c.unload_game();
   ok       = ok && play(&vt02[0]) && !memcmp(before, pixels, sizeof(before));
   c.unload_game();
   check(ok, vt02[0].name);

   console     = 0;
   solid_tiles = 0;
   own_code    = NULL;
}

/* Runs something in each half of the lower 16 KiB, and looks at the last 8 */
static void run_low_code(void)
{
   unsigned i;

   op_abs(0x20, 0x9FA0);
   op_abs(0xAD, 0xE000 + NUMBER);
   op(0x85, 0x41);
   op_abs(0x20, 0xBFA0);
   op_abs(0xAD, 0xE000 + NUMBER);
   op(0x85, 0x42);
   i = CODE + pc;
   op_abs(0x4C, i);
}

/* Runs something at an address that selects a bank */
static void run_at_code(void)
{
   unsigned i;

   op_abs(0x20, 0xCAB8);
   op_abs(0xAD, 0x6000 + NUMBER);
   op(0x85, 0x41);
   i = CODE + pc;
   op_abs(0x4C, i);
}

static unsigned polled; /* address that a program reads over and over */

static void poll_code(void)
{
   unsigned i;

   op(0x58, 0xEA);                              /* cli */
   i = CODE + pc;
   op_abs(0xAD, polled);
   op_abs(0x4C, i);
}

static int write_kind; /* what the loop below writes with */

/* Counts in X how often it writes until an interrupt, which then never ends */
static void writes_code(void)
{
   unsigned i;

   op(0xA2, 0x00);
   op(0x86, 0x51);
   store(0x0351, 0);
   store(0xC003, 0);
   op(0x58, 0xEA);                              /* cli */
   i = CODE + pc;
   if (write_kind == 1)
      op_abs(0xEE, 0x0351);                     /* inc: two */
   else if (write_kind == 2)
      op(0x86, 0x51);                           /* stx: one */
   else if (write_kind == 3)
      op(0x48, 0x68);                           /* pha, pla */
   else if (write_kind == 4)
      store(0x4014, 0x02);
   op(0xE8, 0xEA);
   op_abs(0x4C, i);
}

/* Clocked by 128 writes */
static void test_counted_writes(void)
{
   static const case_t t[] = {
      { "90: a counter of writes", 90, 0, 16, 16,
      { { 0xC002, 0 }, { 0xC001, 0x47 }, { 0xC006, 0 }, { 0xC004, 0 }, { 0xC005, 0xF0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 },
      { "394: a counter of writes", 394, 0, 32, 32,
      { { 0x5001, 0x1F }, { 0xC002, 0 }, { 0xC001, 0x47 }, { 0xC006, 0 }, { 0xC004, 0 }, { 0xC005, 0xF0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 } };
   unsigned i;
   int ok;

   own_code = writes_code;
   for (i = 0; i < 2; i++)
   {
      ok = 1;
      for (write_kind = 0; write_kind < 5; write_kind++)
      {
         ok = play(&t[i]) && ok;
         ok = ok && !ram(IRQ_SEEN) == !write_kind;
         if (write_kind == 1)
            ok = ok && ram(0x0351) == 64;
         if (write_kind == 2)
            ok = ok && ram(0x51) == 127;
         c.unload_game();
      }
      check(ok, t[i].name);
   }
   own_code = NULL;
}

/* The CPU reads $41xx, then a program follows whose bytes are what is taken */
static void run_after_read_code(void)
{
   unsigned i;

   op_abs(0x20, 0x8AB8);                        /* selects a game, */
   op_abs(0x20, 0x8AC8);                        /* and a bank of it */
   i = CODE + pc;
   op_abs(0xAD, 0x8000 + NUMBER);
   op_abs(0x8D, RESULT);
   ppu_addr(0);
   op_abs(0xAD, 0x2007);
   op_abs(0xAD, 0x2007);
   op_abs(0x8D, RESULT + 4);
   op_abs(0xAD, 0x2007);
   op_abs(0x8D, RESULT + 5);
   op_abs(0x4C, i);
}

static void test_boards_that_watch(void)
{
   static const case_t t383 = { "383: which running code does as well", 383, 0, 16, 16,
      { { 0x8100, 0 }, { 0x8000, 6 }, { 0x8001, 8 }, { 0x8000, 7 }, { 0x8001, 2 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t t554 = { "554: or that is run", 554, 0, 8, 16, { { 0x0041, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t t234 = { "234: the kind that reads $4100 first", 234, 1, 64, 16, { { 0x0041, 0 } },
      { 0x10, X, X, X }, { 0x30, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t t355 = { "355: its microcontroller sees addresses", 355, 0, 2, 0, { { 0x4017, 0x40 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   /* Makes the line of interrupts an output that is high, waits for $C000 to be
    * the address, then has it low */
   static const unsigned short program[] = { 0xC01, 0x025, 0xC0E, 0x005, 0x206, 0xF80, 0x743, 0xA04,
      0x405, 0xA09 };
   static unsigned char words[0x400];
   unsigned i;
   int ok;

   routines = 1;
   own_code = run_low_code;
   ok       = play(&t383) && ram(0x41) == 0x0F && ram(0x42) == 0x03;
   c.unload_game();
   check(ok, t383.name);

   own_code = run_at_code;
   ok       = play(&t554) && ram(0x41) == 0x0E;
   c.unload_game();
   check(ok, t554.name);
   own_code = run_after_read_code;
   ok       = play(&t234) && as_expected(&t234);
   c.unload_game();
   check(ok, t234.name);
   routines = 0;

   for (i = 0; i < sizeof(program) / sizeof(program[0]); i++)
   {
      words[i * 2]     = (unsigned char)program[i];
      words[i * 2 + 1] = (unsigned char)(program[i] >> 8);
   }
   words[0x3FF] = 0x0A;                         /* it starts at the last word */
   microcode    = words;
   samples      = sizeof(words);
   own_code     = poll_code;
   polled       = 0x0300;
   ok           = play(&t355) && !ram(IRQ_SEEN);
   c.unload_game();
   polled       = 0xC000;
   ok           = ok && play(&t355) && ram(IRQ_SEEN);
   c.unload_game();
   check(ok, t355.name);
   microcode    = NULL;
   samples      = 0;
   own_code     = NULL;
}

/* A DualSystem. The first half counts at $11. For each step it puts the number in
 * the RAM that both share and gives that to the second, which has an interrupt then.
 * The second adds the line that is only high there, leaves what is pressed as well,
 * and gives the first an interrupt. That takes the RAM back and counts at $12 if the
 * sum was wrong; $15 has what was pressed. Each has a background of its own. */
static int write_dual(int type)
{
   static const unsigned char first[] = {
      0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA9, 0x40, 0x8D, 0x17, 0x40, 0xA9, 0x00, 0x8D, 0x00,
      0x20, 0x8D, 0x01, 0x20, 0x85, 0x10, 0x85, 0x11, 0x85, 0x12, 0x85, 0x13, 0x2C, 0x02,
      0x20, 0x10, 0xFB, 0x2C, 0x02, 0x20, 0x10, 0xFB, 0xAD, 0x16, 0x40, 0x29, 0x80, 0x85,
      0x14, 0xA9, 0x3F, 0x8D, 0x06, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20, 0xA9, 0x16, 0x8D,
      0x07, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20, 0x8D, 0x06, 0x20, 0xA9, 0x0A, 0x8D, 0x01,
      0x20, 0xA9, 0x02, 0x8D, 0x16, 0x40, 0xA5, 0x11, 0x8D, 0x00, 0x60, 0xA9, 0x00, 0x85,
      0x10, 0x8D, 0x16, 0x40, 0x58, 0xA5, 0x10, 0xF0, 0xFC, 0xA9, 0x02, 0x8D, 0x16, 0x40,
      0xE6, 0x11, 0xAD, 0x02, 0x60, 0x85, 0x15, 0xAD, 0x01, 0x68, 0xC5, 0x11, 0xF0, 0x02,
      0xE6, 0x12, 0xA2, 0x64, 0xCA, 0xD0, 0xFD, 0x4C, 0x47, 0xE0, 0x48, 0xA9, 0x01, 0x85,
      0x10, 0x68, 0x68, 0x09, 0x04, 0x48, 0xA9, 0x00, 0x40 };
   static const unsigned char second[] = {
      0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA9, 0x40, 0x8D, 0x17, 0x40, 0xA9, 0x00, 0x8D, 0x00,
      0x20, 0x8D, 0x01, 0x20, 0x85, 0x10, 0x85, 0x11, 0x85, 0x12, 0x85, 0x13, 0x2C, 0x02,
      0x20, 0x10, 0xFB, 0x2C, 0x02, 0x20, 0x10, 0xFB, 0xAD, 0x16, 0x40, 0x29, 0x80, 0x85,
      0x14, 0xA9, 0x3F, 0x8D, 0x06, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20, 0xA9, 0x2A, 0x8D,
      0x07, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20, 0x8D, 0x06, 0x20, 0xA9, 0x0A, 0x8D, 0x01,
      0x20, 0xA9, 0x02, 0x8D, 0x16, 0x40, 0xA9, 0x0F, 0x8D, 0x15, 0x40, 0xA9, 0xBF, 0x8D,
      0x00, 0x40, 0xA9, 0x80, 0x8D, 0x02, 0x40, 0xA9, 0x08, 0x8D, 0x01, 0x40, 0xA9, 0x01,
      0x8D, 0x03, 0x40, 0xA9, 0x00, 0x85, 0x10, 0x58, 0xA5, 0x10, 0xF0, 0xFC, 0xA9, 0x03,
      0x8D, 0x16, 0x40, 0xA9, 0x02, 0x8D, 0x16, 0x40, 0xAD, 0x16, 0x40, 0x29, 0x65, 0x8D,
      0x02, 0x60, 0xAD, 0x16, 0x40, 0x0A, 0xAD, 0x00, 0x60, 0x69, 0x00, 0x8D, 0x01, 0x78,
      0xA9, 0x00, 0x8D, 0x16, 0x40, 0xA2, 0x28, 0xCA, 0xD0, 0xFD, 0xA9, 0x02, 0x8D, 0x16,
      0x40, 0x4C, 0x65, 0xE0, 0x48, 0xA9, 0x01, 0x85, 0x10, 0x68, 0x68, 0x09, 0x04, 0x48,
      0xA9, 0x00, 0x40 };
   enum { half = 0x8000, start = 0x6000, chr_size = 0x8000 };
   unsigned char *rom = (unsigned char *)calloc(1, 16 + half * 2 + chr_size);
   unsigned char *prg = rom + 16;
   unsigned size      = half * 2;
   unsigned i;
   int ok;

   if (!rom)
      return 0;
   memcpy(rom, "NES\x1A\4\4\x38\x61", 8);
   memcpy(prg + start, first, sizeof(first));
   memcpy(prg + half + start, second, sizeof(second));
   for (i = 0; i < 2; i++)
   {
      unsigned char *vectors = prg + half * i + 0x7FFA;
      vectors[1] = vectors[3] = vectors[5] = 0xE0;
      vectors[4] = i ? 158 : 122;
   }
   if (type)
   {
      rom[7]  = 0x69;
      rom[13] = (unsigned char)(type << 4);
   }
   if (type == 5)                               /* 24 KiB each */
   {
      size   = 0xC000;
      rom[4] = 3;
      memmove(prg, prg + 0x2000, 0x6000);
      memmove(prg + 0x6000, prg + half + 0x2000, 0x6000);
   }
   else if (type == 6)                          /* 32 and 8 */
   {
      size   = 0xA000;
      rom[4] = 13 << 2 | 2;
      rom[5] = 2;
      rom[9] = 0x0F;
      memmove(prg + half, prg + half + start, 0x2000);
   }
   memset(prg + size, 0, chr_size);
   ok = write_file(ROM_NAME, rom, 16 + size + (type == 6 ? 0x4000 : chr_size));
   free(rom);
   return ok;
}

static void run_frames(unsigned count)
{
   while (count--)
      c.run();
}

static void test_dual(void)
{
   static const struct { int type; const char *name; } t[] = {
      { 0, "99: a DualSystem" },
      { 5, "99: one with 24 KiB for each half" },
      { 6, "99: one with a helper that shows nothing" } };
   unsigned i;

   for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
   {
      unsigned const width = t[i].type == 6 ? 240 : 480;
      struct retro_system_av_info info;
      size_t size;
      unsigned char *states;
      int ok = write_dual(t[i].type) && load_game(ROM_NAME);

      if (!ok)
      {
         check(0, t[i].name);
         continue;
      }
      quietest = 0x7FFF;
      loudest  = -0x7FFF;
      run_frames(10);
      c.get_system_av_info(&info);
      ok = ram(0x11) > 50 && !ram(0x12) && !ram(0x15) && loudest - quietest > 4000
            && shown_width == width && info.geometry.base_width == width
            && (width == 240 || pixels[0] != right_pixel);

      /* the third and the fourth player, and their slots for coins */
      pressed[2] = 1 << RETRO_DEVICE_ID_JOYPAD_A | 1 << RETRO_DEVICE_ID_JOYPAD_R2;
      pressed[3] = 1 << RETRO_DEVICE_ID_JOYPAD_R2;
      run_frames(2);
      ok         = ok && ram(0x15) == 0x61;
      pressed[2] = pressed[3] = 0;
      run_frames(2);
      ok         = ok && !ram(0x15);

      /* what follows a state is the same each time */
      size   = c.serialize_size();
      states = (unsigned char *)calloc(size, 3);
      ok     = ok && states && c.serialize(states, size);
      run_frames(3);
      ok     = ok && c.serialize(states + size, size) && c.unserialize(states, size);
      run_frames(3);
      ok     = ok && c.serialize(states + size * 2, size) && !memcmp(states + size, states + size * 2, size);
      ok     = ok && !c.unserialize(states, size / 2);
      free(states);

      c.reset();
      run_frames(10);
      ok = ok && ram(0x11) > 50 && !ram(0x12);
      c.unload_game();
      check(ok, t[i].name);
   }
}

static void test_irq(void)
{
   unsigned i;
   int ok;

   wait_irq = 1;
   for (i = 0; i < sizeof(irqs) / sizeof(irqs[0]); i++)
   {
      ok = play(&irqs[i]) && !ram(IRQ_SEEN) == !irqs[i].prg_banks[0];
      c.unload_game();
      check(ok, irqs[i].name);
   }
   wait_irq = 0;

   ok = play(&mmc3a) && !ram(IRQ_SEEN);

   c.unload_game();
   check(ok, "12: no interrupts with a latch of 0");
   ok = play(&vrc2) && !ram(IRQ_SEEN);
   c.unload_game();
   check(ok, "116: no interrupts from a chip not in use");
   ok = play(&back) && ram(IRQ_SEEN);
   c.unload_game();
   check(ok, "116: but once it is again");
   ok = play(&mmc3) && ram(IRQ_SEEN);
   c.unload_game();
   check(ok, "4: interrupts, after a game without");
}

/* Does nothing for exactly n cycles, of which there have to be 50 or more */
static void wait_cycles(unsigned n)
{
   unsigned turns, last;
   while ((CODE + pc) % 0x100 > 0xE0)
   {
      code[pc++] = 0xEA;                        /* branches are not to cross a page */
      n -= 2;
   }
   turns = (n - 30) / 1281;
   n    -= turns * 1281;
   if (turns)
   {
      op(0xA0, turns);                          /* ldy; ldx #255; dex; bne; dey; bne */
      op(0xA2, 0xFF);
      op(0xCA, 0xD0);
      op(0xFD, 0x88);
      op(0xD0, 0xF8);
      n -= 1;
   }
   if (n & 1)
   {
      op(0xA5, 0x00);
      n -= 3;
   }
   last = n > 1286 ? 255 : (n - 11) / 5;
   last -= !(last & 1);                         /* an even number of cycles */
   op(0xA2, last);
   op(0xCA, 0xD0);
   code[pc++] = 0xFD;
   for (n -= last * 5 + 1; n; n -= 2)
      code[pc++] = 0xEA;
}

/* Reads the flag of the frame counter twice, a cycle later each time. The sprite DMA
 * before makes the counter start on the same half of the divider by two. */
static void frame_flag_code(void)
{
   unsigned i;
   for (i = 0; i < 8; i++)
   {
      store(0x4014, 0x02);
      store(0x4017, 0x40);
      store(0x4017, 0x00);
      wait_cycles(29823 + i);
      op_abs(0xAD, 0x4015);
      op_abs(0xAE, 0x4015);
      op(0x85, 0x50 + i);
      op(0x86, 0x58 + i);
   }
   stay();
}

/* Waits until a read sees the flag of the blanking just as it is set, then reads it
 * near its end, a pixel later each frame */
static void blank_end_code(void)
{
   unsigned loop, i;
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   loop = pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   wait_cycles(29771);
   op_abs(0x2C, 0x2002);
   op(0x30, 0x02);
   op(0xEA, 0xEA);
   while ((CODE + pc) % 0x100 > 0xD0)
      code[pc++] = 0xEA;
   for (i = 0; i < 12; i++)
      code[pc++] = 0xEA;
   loop = pc;
   for (i = 0; i < 8; i++)
      code[pc++] = 0xEA;
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0x00);
   code[pc - 1] = (unsigned char)(loop - pc);
   wait_cycles(29781 + 2266);
   for (i = 0; i < 9; i++)
   {
      op_abs(0xAD, 0x2002);
      op(0x85, 0x50 + i);
      if (i < 8)
         wait_cycles(29781 - 7);
   }
   stay();
}

/* Sprite DMA from the registers of the PPU, which reads $2007 every eight bytes */
static void register_dma_code(void)
{
   unsigned i;
   ppu_addr(0x2400);
   for (i = 0; i < 48; i += 16)
      store(0x2007, i);
   ppu_addr(0x2400);
   store(0x4014, 0x20);
   store(0x2003, 0x17);
   keep(0x2004, 0x41);
   store(0x2003, 0x1F);
   keep(0x2004, 0x42);
   stay();
}

/* 53 times the DMA of the sprites while the DMC reads a byte every 432 cycles, then what
 * is left until the frame counter sets its flag, in laps of nine cycles */
static void both_dma_code(void)
{
   unsigned i;
   store(0x4014, 0x02);
   store(0x4017, 0x40);
   store(0x4017, 0x00);
   store(0x4010, 0x4F);
   store(0x4012, 0x00);
   store(0x4013, 0x00);
   store(0x4015, 0x10);
   for (i = 0; i < 53; i++)
      store(0x4014, 0x02);
   while ((CODE + pc) % 0x100 > 0xE0)
      code[pc++] = 0xEA;
   op(0xA2, 0x00);                              /* ldx; inx; bit $4015; bvc */
   code[pc++] = 0xE8;
   op_abs(0x2C, 0x4015);
   op(0x50, 0xFA);
   op(0x86, 0x50);
   store(0x4015, 0x00);
   stay();
}

/* Handlers for both kinds, which put how they came to run in $41 and count BRKs in $42 */
static void own_handlers(void)
{
   static const unsigned char nmi[] = {
      0x85, 0x40, 0x68, 0x48, 0x85, 0x41,       /* sta; pla; pha; sta: the flags */
      0xA5, 0x40, 0x40 };
   static const unsigned char irq[] = { 0x38, 0xE6, 0x42, 0x40 };   /* sec; inc; rti */
   op_abs(0x4C, CODE + pc + 3 + sizeof(nmi) + sizeof(irq));
   nmi_vector = CODE + pc;
   memcpy(code + pc, nmi, sizeof(nmi));
   pc        += sizeof(nmi);
   irq_vector = CODE + pc;
   memcpy(code + pc, irq, sizeof(irq));
   pc        += sizeof(irq);
}

/* BRK 40 times, each a cycle later against the blanking, from before its NMI to after */
static void nmi_and_brk_code(void)
{
   unsigned loop, i;
   own_handlers();
   op(0x58, 0xEA);
   op(0xA9, 0x00);
   op(0x85, 0x43);
   op(0x85, 0x41);
   store(0x2000, 0x80);
   op(0xA5, 0x41);                              /* until there is one */
   op(0xF0, 0xFC);
   wait_cycles(29781 - 70);
   loop = CODE + pc;
   op(0xA9, 0x00);
   op(0x85, 0x41);
   op(0x85, 0x42);
   op(0x18, 0x00);                              /* clc; brk, which skips a byte */
   for (i = 0; i < 20; i++)
      code[pc++] = 0xEA;
   op(0xA5, 0x42);                              /* as long, whether BRK got its handler */
   op(0xD0, 0x0B);
   for (i = 0; i < 9; i++)
      code[pc++] = 0xEA;
   op(0xA5, 0x42);
   op(0xA6, 0x43);
   op(0xA5, 0x41);
   op(0x95, 0x50);
   op(0xE6, 0x43);
   /* three frames and a cycle in all, with the two NMIs that nothing meets */
   wait_cycles(89342 + 1 - 186);
   op(0xA5, 0x43);
   op(0xC9, 40);
   op(0xF0, 0x03);
   op_abs(0x4C, loop);
   store(0x2000, 0x00);
   op_abs(0x4C, CODE + pc);
}

/* The interrupt of the frame counter during a branch to another page, a cycle earlier
 * each time: the lower byte of where it came goes to $50 and on */
static void branch_irq_code(void)
{
   static const unsigned char irq[] = {
      0x85, 0x40, 0x68, 0x85, 0x44, 0x68,       /* sta; pla; sta; pla */
      0xA6, 0x43, 0x95, 0x50, 0xE6, 0x43,       /* ldx; sta $50,x; inc */
      0x48, 0xA5, 0x44, 0x48,                   /* pha; lda; pha */
      0xAD, 0x15, 0x40, 0xA5, 0x40, 0x40 };
   unsigned branch, i;
   op_abs(0x4C, CODE + pc + 3 + sizeof(irq));
   nmi_vector = irq_vector = CODE + pc;
   memcpy(code + pc, irq, sizeof(irq));
   pc        += sizeof(irq);
   branch     = (CODE + pc) | 0xFF;
   if (branch - (CODE + pc) < 16)
      branch += 0x100;
   branch    -= 5;
   op_abs(0x4C, branch + 16);
   pc         = branch - CODE;
   op(0x18, 0x90);                              /* clc; bcc */
   op(0x03, 0xEA);
   op(0xEA, 0xEA);
   for (i = 0; i < 9; i++)
      code[pc++] = 0xEA;
   code[pc++] = 0x60;
   op(0xA9, 0x00);
   op(0x85, 0x43);
   op(0x58, 0xEA);
   for (i = 0; i < 8; i++)
   {
      store(0x4014, 0x02);
      store(0x4017, 0x40);
      store(0x4017, 0x00);
      wait_cycles(29818 + i);
      op_abs(0x20, branch);
   }
   op_abs(0x4C, CODE + pc);
}

/* Turning the interrupts of samples off takes one that waits as well */
static void sample_irq_code(void)
{
   store(0x4010, 0x8F);
   store(0x4013, 0x00);
   store(0x4015, 0x10);
   wait_cycles(2000);
   op_abs(0xAD, 0x4015);
   op(0x85, 0x50);
   store(0x4010, 0x0F);
   op(0x58, 0xEA);
   op_abs(0x4C, CODE + pc);
}

/* The counter of the MMC3 goes to 0 when it's set to, when it was already, and when
 * it's set to again: what interrupted goes to $50-$52 */
static void mmc3_revision_code(void)
{
   unsigned i;
   store(0x4017, 0x40);
   op(0x58, 0xEA);
   store(0xC000, 0x00);
   for (i = 0; i < 3; i++)
   {
      op(0xA9, 0x00);
      op(0x85, IRQ_SEEN);
      if (i != 1)
         store(0xC001, 0x00);
      store(0xE001, 0x00);
      ppu_addr(0x0000);
      ppu_addr(0x1000);
      wait_cycles(30);
      op(0xA5, IRQ_SEEN);
      op(0x85, 0x50 + i);
   }
   op_abs(0x4C, CODE + pc);
}

/* An RTS in $2001, which reads $2002 as well: so what is written to $2006 after it is
 * the first half of an address again */
static void ppu_opcode_code(void)
{
   ppu_addr(0x2400);
   store(0x2007, 0x55);
   ppu_addr(0x2411);
   store(0x2007, 0xAA);
   ppu_addr(0x2400);
   store(0x2006, 0x24);
   store(0x2003, 0x60);
   op_abs(0x20, 0x2001);
   store(0x2006, 0x11);
   op_abs(0xAD, 0x2007);
   op_abs(0xAD, 0x2007);
   op(0x85, 0x50);
   store(0x2007, 0x5A);                         /* and what is written there is on the bus */
   op_abs(0xAD, 0x2000);
   op(0x85, 0x51);
   op_abs(0x4C, CODE + pc);
}

/* 13 colors of what is behind everything, each for 14 lines */
static void bars_code(void)
{
   unsigned loop, i;
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   wait_cycles(2600);
   for (i = 0; i < 13; i++)
   {
      ppu_addr(0x3F00);
      store(0x2007, 0x10 + i);
      ppu_addr(0x0000);
      wait_cycles(1550);
   }
   op_abs(0x4C, loop);
}

/* Sprite 0 has a pixel at its top left, over an empty tile with opaque ones below: $50
 * counts hits and $51 frames */
static void no_hit_code(void)
{
   static const unsigned char tiles[] = { 0x80, 0xFF };
   unsigned loop, i, n;
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   ppu_addr(0x0000);
   for (i = 0; i < 3; i++)                      /* empty, one pixel, opaque */
      for (n = 0; n < 2; n++)
      {
         store(0x2007, i ? tiles[i - 1] : 0x00);
         op(0xA2, 0x07);
         op(0xA9, i == 2 ? 0xFF : 0x00);
         op_abs(0x8D, 0x2007);
         code[pc++] = 0xCA;
         op(0xD0, 0xFA);
      }
   ppu_addr(0x2000);
   for (i = 0; i < 4; i++)
   {
      op(0xA9, i < 2 ? 0x00 : 0x02);
      op(0xA2, i == 2 ? 0x20 : 0x00);
      if (i < 2)
         op(0xA2, i ? 0x20 : 0x00);
      op_abs(0x8D, 0x2007);
      op_abs(0x8D, 0x2007);
      code[pc++] = 0xCA;
      op(0xD0, 0xF7);
   }
   store(0x0200, 0x7F);
   store(0x0201, 0x01);
   store(0x0202, 0x00);
   store(0x0203, 0x80);
   store(0x0050, 0x00);
   store(0x0051, 0x00);
   loop = CODE + pc;
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x4014, 0x02);
   store(0x2005, 0x00);
   store(0x2005, 0x00);
   store(0x2001, 0x1E);
   wait_cycles(2500);
   op(0xE6, 0x51);
   op_abs(0x2C, 0x2002);
   op(0x70, 0x05);
   op(0x10, 0xF9);
   op_abs(0x4C, loop);
   op(0xE6, 0x50);
   op_abs(0x4C, loop);
}

/* Two colors, $2001 and an address, with nothing on the screen */
static unsigned blank_colors[4];

static void blank_color_code(void)
{
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   ppu_addr(0x3F00);
   store(0x2007, blank_colors[0]);
   store(0x2007, blank_colors[1]);
   store(0x2001, blank_colors[2]);
   ppu_addr(blank_colors[3]);
   op_abs(0x4C, CODE + pc);
}

/* The lines are counted if there are only sprites as well */
static void sprites_only_code(void)
{
   store(0x4017, 0x40);
   store(0xC000, 0x01);
   store(0xC001, 0x00);
   store(0xE001, 0x00);
   op(0x58, 0xEA);
   store(0x2000, 0x08);
   store(0x2001, 0x10);
   op_abs(0x4C, CODE + pc);
}

/* Where in the second line the MMC5 interrupts: the lower byte of where that came
 * goes to $50 */
static void mmc5_line_code(void)
{
   static const unsigned char irq[] = {
      0x85, 0x40, 0x68, 0x85, 0x44, 0x68,       /* sta; pla; sta; pla */
      0xA6, 0x43, 0x95, 0x50, 0xE6, 0x43,       /* ldx; sta $50,x; inc */
      0x48, 0xA5, 0x44, 0x48,                   /* pha; lda; pha */
      0xAD, 0x04, 0x52, 0xA5, 0x40, 0x40 };
   unsigned slide, i;
   op_abs(0x4C, CODE + pc + 3 + sizeof(irq));
   nmi_vector = irq_vector = CODE + pc;
   memcpy(code + pc, irq, sizeof(irq));
   pc        += sizeof(irq);
   slide      = (CODE + pc + 0xFF) & ~0xFFu;
   op_abs(0x4C, slide + 100);
   pc         = slide - CODE;
   for (i = 0; i < 99; i++)
      code[pc++] = 0xEA;
   code[pc++] = 0x60;
   store(0x4017, 0x40);
   op(0xA9, 0x00);
   op(0x85, 0x43);
   op(0x58, 0xEA);
   store(0x2001, 0x00);
   store(0x5203, 0x01);
   store(0x5204, 0x80);
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2001, 0x18);
   wait_cycles(2370);
   op_abs(0x20, slide);
   op_abs(0x4C, CODE + pc);
}

/* $2004 is read 16 times during a line, all sprites being at $AA: they go to $50 on */
static void sprites_bus_code(void)
{
   unsigned i;
   op(0xA2, 0x00);
   op(0xA9, 0xAA);
   op_abs(0x9D, 0x0200);
   op(0xE8, 0xD0);
   code[pc++] = 0xFA;
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x4014, 0x02);
   store(0x2001, 0x1E);
   wait_cycles(3000);
   for (i = 0; i < 16; i++)
   {
      op_abs(0xAD, 0x2004);
      op(0x85, 0x50 + i);
   }
   store(0x2001, 0x00);
   op_abs(0x4C, CODE + pc);
}

static unsigned sprite_left, sprite_line;

/* $2002 is read 16 times during line 80, for which there are eight sprites, one that
 * isn't, and one with a second byte like an Y there: they go to $50 on. The first of
 * them is at the left edge, where only the background is shown.
 * $60 and $61 are from below in this frame and in the next one. */
static void sprite_flags_code(void)
{
   unsigned i;
   op(0xA2, 0x00);
   op(0xA9, 0xFF);
   op_abs(0x9D, 0x0200);
   op(0xE8, 0xD0);
   code[pc++] = 0xFA;
   for (i = 0; i < 8; i++)
      store(0x0200 + i * 4, 80);
   store(0x0200, sprite_line);
   store(0x0201, 0x00);
   store(0x0202, 0x00);
   store(0x0203, sprite_left);
   store(0x0225, 80);
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   ppu_addr(0x0000);
   op(0xA9, 0xFF);                              /* tile 0 is opaque, and it's everywhere */
   op(0xA2, 0x10);
   op_abs(0x8D, 0x2007);
   code[pc++] = 0xCA;
   op(0xD0, 0xFA);
   ppu_addr(0x2000);
   op(0xA9, 0x00);
   op(0xA0, 0x04);
   op_abs(0x8D, 0x2007);                        /* sta; inx; bne; dey; bne */
   op(0xE8, 0xD0);
   op(0xFA, 0x88);
   op(0xD0, 0xF7);
   ppu_addr(0x0000);
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x4014, 0x02);
   store(0x2001, 0x1A);
   wait_cycles(1841 + 80 * 341 / 3);
   for (i = 0; i < 16; i++)
   {
      op_abs(0xAD, 0x2002);
      op(0x85, 0x50 + i);
   }
   wait_cycles(1000);
   op_abs(0xAD, 0x2002);
   op(0x85, 0x60);
   wait_cycles(29781);
   op_abs(0xAD, 0x2002);
   op(0x85, 0x61);
   op_abs(0x4C, CODE + pc);
}

/* The length counter is loaded with 2 where it counts from 6, a cycle later each time;
 * how many are left then goes to $50 on. The sprite DMA makes it an even cycle. */
static void length_load_code(void)
{
   unsigned i, loop;
   store(0x4000, 0x10);
   store(0x4015, 0x01);
   for (i = 0; i < 8; i++)
   {
      store(0x4014, 0x02);
      store(0x4003, 0x38);
      store(0x4017, 0x40);
      wait_cycles((console_region == 1 ? 16619 : 14905) + i);
      store(0x4003, 0x18);
      op(0xA2, 0x00);
      loop = CODE + pc;
      code[pc++] = 0xE8;                        /* inx; count; is it 0? */
      store(0x4017, 0xC0);
      op(0xA5, 0x00);
      op(0xA5, 0x00);
      op_abs(0xAD, 0x4015);
      op(0x29, 0x01);
      op(0xF0, 0x03);
      op_abs(0x4C, loop);
      op(0x86, 0x50 + i);
   }
   op(0xA9, 0x01);
   op(0x85, 0x58);
   op_abs(0x4C, CODE + pc);
}

/* A frame with only the background leaves $2003 at 0 as well */
static void oam_address_code(void)
{
   op(0xA2, 0x00);
   op(0x8A, 0x9D);                              /* txa; sta $0200,x; inx; bne */
   code[pc++] = 0x00;
   code[pc++] = 0x02;
   op(0xE8, 0xD0);
   code[pc++] = 0xF9;
   store(0x2001, 0x00);
   store(0x2003, 0x00);
   store(0x4014, 0x02);
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x04);
   store(0x2001, 0x08);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   op_abs(0xAD, 0x2004);
   op(0x85, 0x50);
   op(0xA9, 0x01);
   op(0x85, 0x51);
   op_abs(0x4C, CODE + pc);
}

static void test_timing(void)
{
#define REVISION(name, sub) \
   { name, 4, sub, 2, 1, { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
#define TIMING(name) \
   { name, 0, -1, 2, 1, { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
   static const case_t flag  = TIMING("0: the frame counter sets its flag for three cycles");
   static const case_t blank = TIMING("0: when the flag of the blanking is cleared");
   static const case_t dma   = TIMING("0: sprite DMA from the registers of the PPU");
   static const case_t both  = TIMING("0: samples are read during sprite DMA");
   static const case_t brk   = TIMING("0: an NMI during BRK");
   static const case_t page  = TIMING("0: an IRQ during a branch to another page");
   static const case_t revision[] = {
      REVISION("4: every reload with 0 interrupts", -1),
      REVISION("4: ... of Sharp's", 0),
      REVISION("4: only one asked for does on the MMC6", 1),
      REVISION("4: ... and on NEC's", 4)
   };
   static const case_t taken = TIMING("0: the IRQ of a sample is taken back");
   static const case_t ppu   = TIMING("0: an opcode from the registers of the PPU");
   static const case_t bars  = TIMING("0: 13 palettes in a frame");
   static const case_t blank_color = { "0: a color that an address selects, and gray ones", 0, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t only  = { "4: lines are counted with only sprites", 4, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const unsigned colors[5][4] = {
      { 0x0F, 0x11, 0x00, 0x0000 }, { 0x0F, 0x11, 0x00, 0x3F01 }, { 0x11, 0x0F, 0x00, 0x0000 },
      { 0x11, 0x0F, 0x01, 0x0000 }, { 0x10, 0x0F, 0x00, 0x0000 }
   };
   unsigned long got[5];
   static const case_t line5 = { "5: where in a line it interrupts", 5, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t look  = { "0: $2004 while a line is drawn", 0, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned cleared = 0, looked = 0;
   static const case_t ninth = { "0: where in a line there are too many sprites", 0, -1, 2, 0,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t left  = { "0: sprite 0 doesn't hit where it's clipped", 0, -1, 2, 0,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t below = { "0: sprite 0 below the picture hits nothing", 0, -1, 2, 0,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t load  = { "0: a length isn't loaded where it counts", 0, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t reset = { "0: $2003 after a frame with only the background", 0, -1, 2, 1,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned hits[2], over = 0;
   static const case_t miss  = { "0: sprite 0 misses what is below it", 0, -1, 2, 0,
      { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
#undef TIMING
   unsigned i, first = 0, second = 0, hit = 0, early = 0, later = 0;
   int ok;

   own_code = frame_flag_code;
   ok       = play(&flag);
   for (i = 0; i < 20; i++)
      c.run();
   for (i = 0; i < 8; i++)
   {
      first  = first  << 1 | (ram(0x50 + i) >> 6 & 1);
      second = second << 1 | (ram(0x58 + i) >> 6 & 1);
   }
   c.unload_game();
   check(ok && first == 0x0F && second == 0xFC && goes_on(&flag, 8), flag.name);

   own_code = blank_end_code;
   ok       = play(&blank);
   for (i = 0; i < 1200; i++)
      c.run();
   for (first = i = 0; i < 9; i++)
      first = first << 1 | ram(0x50 + i) >> 7;
   c.unload_game();
   check(ok && first == 0x1C0, blank.name);

   own_code = register_dma_code;
   ok       = play(&dma);
   ok       = ok && ram(0x41) == 0x10 && ram(0x42) == 0x20;
   c.unload_game();
   check(ok, dma.name);

   own_code = both_dma_code;
   ok       = play(&both);
   ok       = ok && ram(0x50) == 234;       /* 220 if each took four */
   c.unload_game();
   check(ok, both.name);

   own_code = nmi_and_brk_code;
   ok       = play(&brk);
   for (i = 0; i < 130; i++)
      c.run();
   for (i = 0; i < 40; i++)
   {
      unsigned const flags = ram(0x50 + i);
      hit    += (flags & 0x10) != 0;            /* those that BRK put on the stack */
      early  += (flags & 0x15) == 0x04;         /* before the first opcode of its handler */
      later  += (flags & 0x15) == 0x05;
   }
   ok         = ok && ram(0x43) == 40 && hit == 5 && !early && later == 9;
   nmi_vector = irq_vector = 0;
   c.unload_game();
   check(ok, brk.name);

   own_code = branch_irq_code;
   ok       = play(&page);
   for (i = 0; i < 12; i++)
      c.run();
   for (i = 0; i < 8; i++)                      /* it lasts four cycles */
      ok = ok && (ram(0x50 + i) & 0xFF) == (i < 2 ? 0x01u : i < 6 ? 0x00u : 0xFBu);
   nmi_vector = irq_vector = 0;
   c.unload_game();
   check(ok, page.name);

   own_code = sample_irq_code;
   ok       = play(&taken) && (ram(0x50) & 0x80) && !ram(IRQ_SEEN);
   c.unload_game();
   check(ok, taken.name);

   own_code = ppu_opcode_code;
   ok       = play(&ppu) && ram(0x50) == 0x55 && ram(0x51) == 0x5A;
   c.unload_game();
   check(ok, ppu.name);

   own_code = bars_code;
   ok       = play(&bars) && colors_down >= 13;
   c.unload_game();
   check(ok, bars.name);

   own_code = no_hit_code;
   ok       = play(&miss) && ram(0x51) > 1 && !ram(0x50);
   c.unload_game();
   check(ok, miss.name);

   own_code = blank_color_code;
   ok       = 1;
   for (i = 0; i < 5; i++)
   {
      memcpy(blank_colors, colors[i], sizeof(blank_colors));
      ok     = play(&blank_color) && ok;
      got[i] = pixels[0];
      c.unload_game();
   }
   ok = ok && got[0] != got[1] && got[1] == got[2] && got[2] != got[3] && got[3] == got[4];
   check(ok, blank_color.name);

   own_code = sprites_only_code;
   ok       = play(&only) && ram(IRQ_SEEN);
   c.unload_game();
   check(ok, only.name);

   own_code = mmc5_line_code;
   ok       = play(&line5);
   ok       = ok && ram(0x50) >= 57 && ram(0x50) <= 59;
   nmi_vector = irq_vector = 0;
   c.unload_game();
   check(ok, line5.name);

   own_code = sprites_bus_code;
   ok       = play(&look);
   for (i = 0; i < 16; i++)
   {
      cleared += ram(0x50 + i) == 0xFF;
      looked  += ram(0x50 + i) == 0xAA;
   }
   ok = ok && cleared + looked == 16 && cleared > 3 && looked > 6;
   c.unload_game();
   check(ok, look.name);

   own_code    = sprite_flags_code;
   sprite_line = 80;
   for (sprite_left = 0; sprite_left < 2; sprite_left++)
   {
      ok = play(&ninth);
      for (over = i = 0; i < 16; i++)
         over += !(ram(0x50 + i) & 0x20);
      hits[sprite_left] = ram(0x60) & 0x40;
      c.unload_game();
   }
   check(ok && over > 4 && over < 9, ninth.name);
   check(ok && !hits[0] && hits[1], left.name);
   sprite_line = 239;
   sprite_left = 80;
   ok          = play(&below) && !(ram(0x60) & 0x40) && !(ram(0x61) & 0x40);
   c.unload_game();
   check(ok, below.name);

   own_code = oam_address_code;
   ok       = play(&reset) && ram(0x51) == 1 && !ram(0x50);
   c.unload_game();
   check(ok, reset.name);

   own_code = length_load_code;
   ok       = play(&load);
   for (i = 0; i < 12; i++)
      c.run();
   for (first = i = 0; i < 8; i++)
      first = first * 10 + ram(0x50 + i);
   c.unload_game();
   check(ok && first == 11115222, load.name);

   own_code = mmc3_revision_code;
   for (i = 0; i < 4; i++)
   {
      ok = play(&revision[i]) && ram(0x50) && !ram(0x51) == (i > 1) && ram(0x52);
      c.unload_game();
      check(ok, revision[i].name);
   }
   own_code = NULL;
}

/* Counts turns of 15 cycles while a flag of $2002 is as the branch says: $60 has them */
static void count_turns(unsigned branch)
{
   op(0xE6, 0x60);
   op(0xD0, 0x02);
   op(0xE6, 0x61);
   op_abs(0x2C, 0x2002);
   op(branch, 0xF5);
}

static void start_turns(void)
{
   store(0x0060, 0x00);
   store(0x0061, 0x00);
}

static void keep_turns(unsigned to)
{
   op(0xA5, 0x60);
   op(0x85, to);
   op(0xA5, 0x61);
   op(0x85, to + 1);
}

/* How long a frame takes goes to $50; to $52 when in it sprite 0 is hit in line 101,
 * and to $54 when an MMC3 interrupts at the end of line 100 */
static void region_code(void)
{
   static const unsigned char irq[] = { 0x48, 0xA9, 0x01, 0x85, 0x62, 0x8D, 0x00, 0xE0, 0x68, 0x40 };
   op_abs(0x4C, CODE + pc + 3 + sizeof(irq));
   nmi_vector = irq_vector = CODE + pc;
   memcpy(code + pc, irq, sizeof(irq));
   pc += sizeof(irq);
   store(0x4017, 0x40);
   op(0xA2, 0x00);
   op(0xA9, 0xFF);
   op_abs(0x9D, 0x0200);
   op(0xE8, 0xD0);
   code[pc++] = 0xFA;
   store(0x0200, 100);
   store(0x0201, 0x00);
   store(0x0202, 0x00);
   store(0x0203, 0x40);
   store(0x0062, 0x00);
   store(0x2000, 0x00);
   store(0x2001, 0x00);
   store(0x8000, 0x02);                         /* sprites have a pattern table of their own */
   store(0x8001, 0x00);
   ppu_addr(0x0000);
   op(0xA9, 0xFF);                              /* tile 0 is opaque, and it's everywhere */
   op(0xA2, 0x10);
   op_abs(0x8D, 0x2007);
   code[pc++] = 0xCA;
   op(0xD0, 0xFA);
   ppu_addr(0x2000);
   op(0xA9, 0x00);
   op(0xA0, 0x04);
   op_abs(0x8D, 0x2007);                        /* sta; inx; bne; dey; bne */
   op(0xE8, 0xD0);
   op(0xFA, 0x88);
   op(0xD0, 0xF7);
   ppu_addr(0x0000);
   op_abs(0x2C, 0x2002);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0x2003, 0x00);
   store(0x4014, 0x02);
   store(0x2000, 0x08);
   store(0x2001, 0x1E);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   start_turns();
   count_turns(0x10);
   keep_turns(0x50);
   start_turns();
   count_turns(0x70);
   count_turns(0x50);
   keep_turns(0x52);
   op_abs(0x2C, 0x2002);
   op(0x10, 0xFB);
   store(0xC000, 100);
   store(0xC001, 0x00);
   store(0xE000, 0x00);
   store(0xE001, 0x00);
   op(0x58, 0xEA);
   start_turns();
   op(0xE6, 0x60);                              /* inc; bne; inc; lda; nop; beq */
   op(0xD0, 0x02);
   op(0xE6, 0x61);
   op(0xA5, 0x62);
   op(0xF0, 0xF6);
   keep_turns(0x54);
   op(0xA9, 0x01);
   op(0x85, 0x63);
   op_abs(0x4C, CODE + pc);
}

static void test_regions(void)
{
   static const char *const names[4] = {
      "4: an NTSC console", "4: a PAL console", "4: one for both", "4: a Dendy"
   };
   /* turns of 15 cycles, and for the last one of 14 */
   static const unsigned lines[4]    = { 262, 312, 262, 312 };
   static const unsigned before[4]   = { 21, 71, 21, 21 };      /* the picture */
   static const case_t base = { NULL, 4, 0, 2, 0, { { 0x0040, 0 } }, { X, X, X, X },
      { X, X, X, X, X, X, X, X }, 0, 0 };
   static const case_t length = { "0: where a PAL console counts lengths", 0, 0, 2, 1, { { 0x0040, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   unsigned region, i;
   int ok;
   for (region = 0; region < 4; region++)
   {
      struct retro_system_av_info info;
      case_t t        = base;
      double const of = region == 1 ? 341 / 3.2 : 341 / 3.0; /* cycles in a line */
      double got[3];
      t.name         = names[region];
      console_region = (unsigned char)region;
      own_code       = region_code;
      ok             = play(&t);
      for (i = 0; i < 6; i++)
         c.run();
      ok = ok && ram(0x63) == 1;
      for (i = 0; i < 3; i++)
         got[i] = (ram(0x50 + i * 2) + ram(0x51 + i * 2) * 256.0) * (i == 2 ? 14 : 15) / of;
      c.get_system_av_info(&info);
      ok = ok && got[0] > lines[region] - 0.8 && got[0] < lines[region] + 0.5;
      ok = ok && got[1] > before[region] + 100.7 && got[1] < before[region] + 101.7;
      ok = ok && got[2] > before[region] + 99.0 && got[2] < before[region] + 101.2;
      ok = ok && (info.timing.fps < 55) == (lines[region] == 312);
      c.unload_game();
      check(ok, names[region]);
   }
   nmi_vector = irq_vector = 0;

   console_region = 1;
   own_code       = length_load_code;
   ok             = play(&length);
   for (i = 0; i < 12; i++)
      c.run();
   for (region = i = 0; i < 8; i++)
      region = region * 10 + ram(0x50 + i);
   c.unload_game();
   check(ok && region == 11115222, length.name);
   console_region = 0;
   own_code       = NULL;
}

static int level_kind;

static void vrc7(unsigned reg, unsigned data)
{
   store(0x9010, reg);
   wait_cycles(40);
   store(0x9030, data);
   wait_cycles(60);
}

static void levels_code(void)
{
   unsigned loop, i;
   store(0x4017, 0x40);
   store(0x4001, 0x08);
   store(0x4005, 0x08);
   store(0x4000, level_kind == 2 ? 0xB1 : 0xBF);
   store(0x4004, 0xBF);
   store(0x4002, 0x6F);
   store(0x4006, 0x6F);
   store(0x4015, level_kind > 3 ? 0x00 : level_kind == 1 ? 0x03 : level_kind == 3 ? 0x00 : 0x01);
   store(0x4003, 0x00);
   store(0x4007, 0x00);
   switch (level_kind)
   {
      case 3:                                   /* the DMC goes from 0 to 127 and back */
         loop = CODE + pc;
         store(0x4011, 0x7F);
         wait_cycles(890);
         store(0x4011, 0x00);
         wait_cycles(887);
         op_abs(0x4C, loop);
         return;
      case 4:                                   /* MMC5 */
         store(0x5015, 0x01);
         store(0x5000, 0xBF);
         store(0x5002, 0x6F);
         store(0x5003, 0x00);
         break;
      case 5:                                   /* VRC6 */
         store(0x9003, 0x00);
         store(0x9000, 0x7F);
         store(0x9001, 0x6F);
         store(0x9002, 0x80);
         break;
      case 6:                                   /* Sunsoft's at 12 and at 15 */
      case 7:
         store(0xC000, 0x07);
         store(0xE000, 0x3E);
         store(0xC000, 0x00);
         store(0xE000, 0x38);
         store(0xC000, 0x01);
         store(0xE000, 0x00);
         store(0xC000, 0x08);
         store(0xE000, level_kind == 6 ? 12 : 15);
         break;
      case 8:                                   /* one channel of Namco's, on each board */
      case 9:
      case 10:
      case 11:                                  /* and with three more that are silent */
      case 12:                                  /* and with a wave of 240 */
      case 13:                                  /* and turned off */
         store(0xE000, level_kind == 13 ? 0x40 : 0x00);
         store(0xF800, 0x80);
         op(0xA2, 0x80);
         op(0xA9, 0x00);
         op_abs(0x8D, 0x4800);
         code[pc++] = 0xCA;
         op(0xD0, 0xFA);
         for (loop = 0; loop < 128; loop++)
            if (loop < 4 || (level_kind == 12 && loop < 60))
            {
               store(0xF800, loop);
               store(0x4800, 0xFF);
            }
         store(0xF800, 0x7A);
         store(0x4800, level_kind == 12 ? 0xFF : 0x20);
         store(0xF800, 0x7C);
         store(0x4800, level_kind == 12 ? 0x10 : 0xF0);
         store(0xF800, 0x7F);
         store(0x4800, level_kind == 11 ? 0x3F : 0x0F);
         break;
      case 14:                                  /* VRC7, with an instrument like a square */
         store(0xE000, 0x40);
         store(0xE000, 0x00);
         vrc7(0x00, 0x22);
         vrc7(0x01, 0x21);
         vrc7(0x02, 0x20);
         vrc7(0x03, 0x07);
         vrc7(0x04, 0xF0);
         vrc7(0x05, 0xF0);
         vrc7(0x06, 0x0F);
         vrc7(0x07, 0x0F);
         vrc7(0x30, 0x00);
         vrc7(0x10, 0x22);
         vrc7(0x20, 0x19);
         break;
   }
   if (level_kind == 24)                        /* all three go to 15 and back */
   {
      store(0xC000, 0x07);
      store(0xE000, 0x3F);
      loop = CODE + pc;
      for (i = 0; i < 6; i++)
      {
         store(0xC000, 0x08 + i % 3);
         store(0xE000, i < 3 ? 0x0F : 0x00);
         if (i % 3 == 2)
            wait_cycles(850);
      }
      op_abs(0x4C, loop);
      return;
   }
   if (level_kind > 24)                         /* the VRC7's reset, test register and instruments */
   {
      static const unsigned char notes[6][3] = {
         { 0x22, 0x18, 0xC0 }, { 0x22, 0x18, 0xC0 }, { 0x22, 0x18, 0xCF }, { 0x43, 0x16, 0x70 },
         { 0x43, 0x16, 0xB0 }, { 0x43, 0x16, 0x20 } };
      const unsigned char *note = notes[level_kind - 25];
      store(0xE000, 0x40);
      store(0xE000, 0x00);
      if (level_kind == 26)
         store(0xE000, 0x40);
      if (level_kind == 27)
         vrc7(0x0F, 0x01);
      vrc7(0x30, note[2]);
      vrc7(0x10, note[0]);
      vrc7(0x20, note[1]);
      if (level_kind == 25)
         store(0xE000, 0x40);
      if (level_kind == 26)
         store(0xE000, 0x00);
      op_abs(0x4C, CODE + pc);
      return;
   }
   if (level_kind > 14)                         /* Sunsoft's noise and envelopes */
   {
      static const unsigned char regs[9][6] = { /* $00, $06, $07, $08, $0B, $0D */
         { 0x38, 0x08, 0x37, 0x0C, 0x00, 0x00 },
         { 0x38, 0x08, 0x36, 0x0C, 0x00, 0x00 },
         { 0x38, 0x00, 0x3F, 0x10, 0x04, 0x08 },
         { 0x38, 0x00, 0x3F, 0x10, 0x02, 0x0E },
         { 0x38, 0x00, 0x3E, 0x10, 0x04, 0x04 },
         { 0x38, 0x00, 0x3E, 0x10, 0x04, 0x0D },
         { 0x38, 0x00, 0x3E, 0x10, 0x04, 0x0F },
         { 0x38, 0x00, 0x3F, 0x0F, 0x04, 0x00 },
         { 0x38, 0x00, 0x3E, 0x0C, 0x00, 0x00 }
      };
      static const unsigned char numbers[6] = { 0x00, 0x06, 0x07, 0x08, 0x0B, 0x0D };
      for (loop = 0; loop < 14; loop++)
      {
         store(0xC000, loop);
         store(0xE000, 0x00);
      }
      for (loop = 0; loop < 6; loop++)
      {
         store(0xC000, numbers[loop]);
         store(0xE000, regs[level_kind - 15][loop]);
      }
      if (level_kind == 23)
      {
         store(0xC000, 0x18);
         store(0xE000, 0x0F);
      }
   }
   op_abs(0x4C, CODE + pc);
}

static void test_levels(void)
{
#define LEVEL(name, mapper, submapper) { name, mapper, submapper, 2, 1, { { 0x0040, 0 } }, { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 }
   static const case_t cases[31] = {
      LEVEL("levels: a square at 15", 0, -1),
      LEVEL("levels: two of them", 0, -1),
      LEVEL("levels: a square at 1", 0, -1),
      LEVEL("levels: the DMC", 0, -1),
      LEVEL("levels: a square of the MMC5", 5, -1),
      LEVEL("levels: a square of the VRC6", 24, -1),
      LEVEL("levels: Sunsoft's at 12", 69, -1),
      LEVEL("levels: Sunsoft's at 15", 69, -1),
      LEVEL("levels: Namco's on the first kind of board", 19, 3),
      LEVEL("levels: Namco's on an unknown board", 19, -1),
      LEVEL("levels: Namco's on the last kind of board", 19, 5),
      LEVEL("levels: Namco's with four channels", 19, -1),
      LEVEL("levels: Namco's with a long wave", 19, -1),
      LEVEL("levels: Namco's turned off", 19, -1),
      LEVEL("levels: a loud channel of the VRC7", 85, -1),
      LEVEL("levels: Sunsoft's noise", 69, -1),
      LEVEL("levels: Sunsoft's noise and tone at once", 69, -1),
      LEVEL("levels: Sunsoft's envelope as a saw", 69, -1),
      LEVEL("levels: Sunsoft's envelope as a triangle", 69, -1),
      LEVEL("levels: Sunsoft's envelope that ends", 69, -1),
      LEVEL("levels: Sunsoft's envelope that holds high", 69, -1),
      LEVEL("levels: Sunsoft's envelope that holds low", 69, -1),
      LEVEL("levels: Sunsoft's with neither tone nor noise", 69, -1),
      LEVEL("levels: Sunsoft's register that isn't there", 69, -1),
      LEVEL("levels: Sunsoft's amplifier with all it can get", 69, -1),
      LEVEL("levels: the VRC7 while it's reset", 85, -1),
      LEVEL("levels: the VRC7 written to while it's reset", 85, -1),
      LEVEL("levels: the VRC7 with its test register", 85, -1),
      LEVEL("levels: the VRC7's instrument 7 at a low note", 85, -1),
      LEVEL("levels: the VRC7's instrument 11 at a low note", 85, -1),
      LEVEL("levels: the VRC7's instrument 2 at a low note", 85, -1)
   };
#undef LEVEL
   /* by the formulas of the DACs, and then as they were measured */
   static const double expected[31] = {
      1.0, 1.732, 0.078, 2.905, 1.05, 0.96, 0.86, 2.10, 4.27, 6.84, 8.5, 1.71, 6.84, 0.0, 3.5,
      0.83, 0.64, 0.87, 0.89, 0.0, 2.10, 0.0, 0.0, 0.86, 3.02,
      0.0, 0.0, 1.91, 1.20, 0.437, 0.56
   };
   double first = 1.0, turns = 0;
   unsigned i;
   own_code = levels_code;
   for (level_kind = 0; level_kind < 31; level_kind++)
   {
      double level, margin;
      int ok = play(&cases[level_kind]);
      for (i = 0; i < 40; i++)
         c.run();
      sound_sum = sound_count = sound_turns = 0;
      for (i = 0; i < 40; i++)
         c.run();
      c.unload_game();
      level = sound_count ? sound_sum / sound_count : 0;
      if (!level_kind)
      {
         first = level;
         turns = sound_turns;
      }
      level /= first;
      margin = expected[level_kind] * 0.07 + 0.003;
      check(ok && level > expected[level_kind] - margin && level < expected[level_kind] + margin,
            cases[level_kind].name);
      /* these are as high as the APU's, or in the envelopes' case 56 / 64 of it */
      if (level_kind == 17 || level_kind == 18)
         sound_turns = sound_turns * 64 / 56;
      if (level_kind == 6 || level_kind == 7 || level_kind == 17 || level_kind == 18 || level_kind == 20)
         check(sound_turns > turns - 6 && sound_turns < turns + 6, cases[level_kind].name);
   }
   own_code = NULL;
}

/* Namco's sound RAM: $4800 at an address, and what is there to $00xx */
static void n163(unsigned addr, unsigned data)
{
   store(0xF800, addr);
   store(0x4800, data);
}

static void n163_read(unsigned addr, unsigned to)
{
   store(0xF800, addr);
   op_abs(0xAD, 0x4800);
   op(0x85, to);
}

static void n163_code(void)
{
   static const unsigned char regs[8] = { 0x00, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x05 };
   unsigned i;
   store(0xE000, 0x40);
   n163(0x00, 0x5A);
   store(0xF800, 0xFD);                         /* three more than there are */
   for (i = 0; i < 6; i++)
      store(0x4800, 0x11 + i);
   n163_read(0x7F, 0x50);
   n163_read(0x00, 0x51);
   for (i = 0; i < 8; i++)
      n163(0x78 + i, regs[i]);
   store(0xE000, 0x00);
   n163(0x7A, 0x10);                            /* a sample of 16 lasts 16 turns of 15 cycles */
   wait_cycles(2000);
   n163(0x7A, 0x00);
   n163_read(0x7D, 0x52);
   wait_cycles(2000);
   n163_read(0x7D, 0x53);
   n163(0x7B, 0x00);
   n163(0x7D, 0x0C);
   n163(0x7A, 0x10);
   wait_cycles(400);
   n163_read(0x7D, 0x54);
   op_abs(0x4C, CODE + pc);
}

static void test_n163(void)
{
   static const case_t t = { "19: the sound RAM's address and phases", 19, -1, 2, 1, { { 0x0040, 0 } },
      { X, X, X, X }, { X, X, X, X, X, X, X, X }, 0, 0 };
   int ok;
   own_code = n163_code;
   ok       = play(&t);
   check(ok && ram(0x50) == 0x16 && ram(0x51) == 0x5A, "19: the sound RAM's address ends at $7F");
   check(ok && ram(0x52) == 8 && ram(0x53) == 8 && ram(0x54) == 0x0D, "19: phases are in the sound RAM");
   if (ok)
      c.unload_game();
   own_code = NULL;
}

int main(int argc, char **argv)
{
   void *lib = LIB_OPEN(argc > 1 ? argv[1] : "./quicknes_libretro.so");
   unsigned i;

   if (!lib || !load_core(lib))
   {
      fprintf(stderr, "could not load the core\n");
      return 1;
   }
   c.set_environment(env_cb);
   c.set_video_refresh(video_cb);
   c.set_audio_sample(audio_cb);
   c.set_audio_sample_batch(audio_batch_cb);
   c.set_input_poll(input_poll_cb);
   c.set_input_state(input_state_cb);
   c.init();

   for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
   {
      int ok = play(&cases[i]);
      check(ok && as_expected(&cases[i]), cases[i].name);
      if (ok)
         c.unload_game();
   }
   test_state();
   test_code();
   test_save();
   test_state_ram();
   test_pictures();
   test_hit();
   test_eeprom();
   test_eeprom_words();
   test_speech();
   test_pads();
   test_vs_inputs();
   test_vs_ppu();
   test_reads();
   test_tablet();
   test_gun();
   test_flash();
   test_vs_gun();
   test_barcode();
   test_two_eeproms();
   test_latch();
   test_trainer();
   test_restart();
   test_shared();
   test_shared_rom();
   test_clock();
   test_jumpers();
   test_chr_ram();
   test_chr_as_prg();
   test_keyboards();
   test_nametable_tiles();
   test_large_ram();
   test_disk_sound();
   test_cycle_counters();
   test_key();
   test_queue();
   test_state_of_others();
   test_flash_commands();
   test_large_flash();
   test_samples_and_buttons();
   test_games();
   test_console_chips();
   test_more_colors();
   test_planes();
   test_going_on();
   test_mmc5();
   test_vt369();
   test_boards_that_watch();
   test_counted_writes();
   test_dual();
   test_irq();
   test_timing();
   test_regions();
   test_levels();
   test_n163();

   c.deinit();
   remove(ROM_NAME);
   printf("%s\n", failed ? "FAIL" : "PASS");
   return failed;
}
