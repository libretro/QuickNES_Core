/* Mesen HD texture pack support, brought over from libretro-fceumm.
 *
 * Implements the Mesen "hires.txt" HD pack format (versions <= 109):
 * replacement tiles (CHR ROM and CHR RAM), conditions, custom
 * backgrounds, additional sprites, fallback tiles, custom palettes and
 * the $4100-$4106 (or $3002-$3062/$4018-$4019 alternate range) HD audio
 * device with OGG/WAV BGM + SFX playback.
 *
 * As a libretro extension, tile sheets and backgrounds referenced by
 * <img>/<background> tags may be .png, .dds or .webp files (Mesen
 * itself only supports .png).  Image and audio decoding is provided by
 * libretro-common (rpng/rdds/rwebp, rvorbis/rwav).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef HDPACK_H
#define HDPACK_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct nes_core;
struct nes_ppu;

/* Nonzero while an HD pack is loaded and enabled. */
extern int hdnes_active;

/* ---- lifecycle (libretro.c) ------------------------------------- */

/* Parse <system_dir>/HdPacks/<rom base name>/hires.txt.  Only file
 * parsing and raw image loads happen here, so it
 * is safe to call before the game loads.  Returns 1 when a pack was
 * successfully loaded. */
int HDNes_LoadPack(const char *system_dir, const char *rom_path);

/* Nonzero between a successful HDNes_LoadPack and HDNes_Unload; used
 * by the loader to apply Mesen-parity initialisation (e.g. zeroed
 * CHR RAM) while a pack is in play. */
int HDNes_PackLoaded(void);

/* Receives a line for the log, without a newline. May be NULL. */
extern void (*hd_log_cb)(const char *line);

/* Must be called after the game was loaded: resolves CHR ROM information
 * and fallback tiles, allocates the screen-info buffers, decodes the
 * images and loads the audio files: a running game neither allocates nor
 * reads a file. The CHR ROM must stay where it is; its size is 0 for a
 * game with CHR RAM alone. */
void HDNes_PostLoadInit(const uint8_t *chr_rom, size_t chr_rom_size);

void HDNes_Unload(void);

/* Applies the pack's <patch> IPS to a malloc'd copy of the ROM when
 * its SHA-1 matches a <patch> entry.  Returns 1 and fills
 * patched/patched_size on success; the caller owns the buffer.
 * Returns 0 (outputs untouched NULL/0) when the pack has no patches,
 * no entry matches, or the patch is unusable. */
int HDNes_PatchRom(const uint8_t *rom, size_t rom_size,
      uint8_t **patched, size_t *patched_size);

uint32_t HDNes_GetScale(void);
int HDNes_HasAudio(void);

/* The pack asks for more than 8 sprites a line, whatever the option. */
int HDNes_NoSpriteLimit(void);

/* Frames run since load, for frameRange conditions. Serialized, or
 * run-ahead counts each frame more than once. */
uint32_t *HDNes_FrameNumber(void);

/* ---- video (libretro.c) ------------------------------------------ */

/* Compose the HD frame from the recorded PPU data, in XRGB8888. The
 * `count` screen lines from `top` on go to `lent`, a buffer of 256*scale
 * by count*scale pixels that must be fast to read as well; without one,
 * to a buffer of the HD pack module. Returns the first of them. */
const uint32_t *HDNes_ComposeFrame(uint32_t *lent, size_t lent_stride,
      int top, int count);

/* Must be fed all 64 colours, so HD output follows the user's palette
 * choice unless the pack ships its own palette.dat. */
void HDNes_SetPaletteColor(unsigned index, uint8_t r, uint8_t g, uint8_t b);

/* ---- audio (libretro.c) ------------------------------------------ */

/* The HD audio registers. To be called for addresses that nothing in the
 * console answers to; a read returns -1 where the pack has no register. */
void HDNes_BusWrite(unsigned addr, int data);
int HDNes_BusRead(unsigned addr);

/* Mix BGM/SFX into the core's post-stereo-filter sample buffer,
 * `frames` stereo pairs. */
void HDNes_MixAudio(int16_t *samples, size_t frames, unsigned out_rate);

/* Around the savestate calls: PreSave writes what the voices are doing
 * into the serialized blocks, PreLoad marks them unread and PostLoad puts
 * the voices where the loaded state had them. A state made before the
 * voice block existed resumes the BGM alone. */
void HDNes_AudioPreSave(void);
void HDNes_AudioPreLoad(void);
void HDNes_AudioPostLoad(int loaded);

/* HD audio registers, serialized by libretro.c. */
typedef struct hdnes_audio_state
{
   uint8_t album;
   uint8_t playback_options;
   uint8_t bgm_volume;
   uint8_t sfx_volume;
   int32_t last_bgm_track;
   int32_t bgm_offset;
} hdnes_audio_state;

extern hdnes_audio_state hdnes_audio_ss;

/* Every voice, packed little-endian: 4 bytes of flags, then BGM and the
 * 16 SFX voices. */
#define HDNES_VOICE_BYTES  36
#define HDNES_VOICES_BYTES (4 + 17 * HDNES_VOICE_BYTES)
extern uint8_t hdnes_audio_voices[HDNES_VOICES_BYTES];

/* ---- console ----------------------------------------------------- */

/* Write down what scanlines are made of. To be called right before the PPU
 * draws the background, or with `sprites` set the sprites, of `count`
 * lines from `start` on. Does not change the PPU. */
void HDNes_RecordLines(struct nes_ppu *ppu, int start, int count, int sprites);

/* Forget the lines that were recorded, as after a reset. */
void HDNes_BlankFrame(void);

/* End of emulated frame: captures watched memory and advances the HD
 * frame counter. */
void HDNes_FrameEnd(struct nes_core *core);

#ifdef __cplusplus
}
#endif

#endif /* HDPACK_H */
