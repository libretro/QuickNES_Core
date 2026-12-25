/* NES NTSC palette generator */

/* nes_ntsc 0.2.2 */
#ifndef NES_NTSC_H
#define NES_NTSC_H

/* Colors generated: the 64 base colors under each of the 8 emphasis modes */
enum { nes_ntsc_palette_size = 64 * 8 };

/* Generates the RGB palette, 3 bytes per color, that the standard NES decoder
gives for a base palette of 64 0xRRGGBB colors, with color emphasis applied
and no hue/saturation/contrast/brightness/gamma adjustment. The base palette
is read in place. Fixed-point throughout: byte-exact to the exact rational
result of the reference pipeline and the same on every platform. */
void nes_ntsc_palette( unsigned const* base_palette, unsigned char* palette_out );

#endif
