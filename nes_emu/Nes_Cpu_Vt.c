/* The CPU of the consoles on a chip, compiled apart so that others don't pay for
what it has: registers above those of the PPU, and with some, opcodes that are read
with bits swapped. Only the first byte of an instruction is; operands and data
are not.

Boards on which reads do something use it as well. It tells them of each
instruction, and keeps the address that the CPU had last. */

#define NES_CPU_VT

#include "Nes_Cpu.c"
