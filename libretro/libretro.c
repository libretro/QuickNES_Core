#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include <libretro.h>

#include "Nes_Emu.h"
#include "Nes_Buffer.h"
#include "nes_ntsc.h"
#include "nes_util.h"

#ifdef PSP
#include "pspkernel.h"
#include "pspgu.h"
#endif

#if defined(RENDER_GSKIT_PS2)
#include <libretro_gskit_ps2.h>
#endif

#include "libretro_core_options.h"

#ifdef HAVE_HDPACK
#include <compat/strl.h>
#include <file/file_path.h>
#include <streams/file_stream.h>
#include <retro_endianness.h>
#include "../hdpack/hdpack.h"
#endif

#define CORE_VERSION "1.0-WIP"

/* Aspect ratio is computed as an exact integer numerator:denominator in
 * get_aspect_ratio(); see there. The only floating point is the single
 * division at the libretro API boundary (retro_game_geometry.aspect_ratio
 * is a float). */

/* The emulator lives in static storage; 'emu' points at it while a game is
 * loaded and is NULL otherwise. */
static nes_emu_t emu_storage;
static nes_emu_t *emu;

/* Size reported by retro_serialize_size; measured when the game is loaded. */
static size_t state_size = 0;
static bool   flash_loaded = false; /* the frontend has had its chance to load a save */

static retro_video_refresh_t video_cb;
static retro_audio_sample_t audio_cb;
static retro_audio_sample_batch_t audio_batch_cb;

/* Resolved audio output rate (what Blip_Buffer renders to and what we report
 * in retro_get_system_av_info). Defaults to 44100 to preserve historical
 * QuickNES output until the option is first read. `samplerate_hint` holds the
 * user's explicit pick in Hz, or 0 for "Auto".
 *
 * Output rate is purely an output-side concern here: the serialized savestate
 * does not contain the Blip_Buffer sample data, so two netplay peers running
 * different output rates still produce identical state CRCs. The rate only
 * affects how the same APU deltas are resampled into the final int16 stream. */
static unsigned audio_sample_rate = 44100;
static unsigned samplerate_hint   = 0;
/* True until update_audio_mode() runs for the first time, so the initial rate
 * resolution does not fire a redundant SET_SYSTEM_AV_INFO before the frontend
 * has even read av_info. */
static bool audio_first_init = true;
static retro_environment_t environ_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static bool aspect_ratio_par;
#ifdef PSP
static bool use_overscan;
#else
static bool use_overscan_v;
static bool use_overscan_h;
#endif
static bool up_down_allowed = false;
static bool libretro_supports_bitmasks = false;

#define VIDEO_BUFFER_WIDTH  (nes_emu_image_width + 16)
#define VIDEO_BUFFER_HEIGHT (nes_emu_image_height + 2)

/* Graphics buffer the emulator renders its 8-bit pixels to */
#ifdef PSP
static uint8_t video_buffer[nes_emu_image_width * (nes_emu_image_height + 16)];
#else
static uint8_t video_buffer[VIDEO_BUFFER_WIDTH * VIDEO_BUFFER_HEIGHT];
#endif

#if !defined(PSP) && !defined(RENDER_GSKIT_PS2)
#define HAVE_SECOND_SCREEN
/* Allocated for a Vs. DualSystem whose halves both have a screen */
static uint16_t *dual_out = NULL;
#endif

static mono_buffer_t mono_buffer;
static nes_buffer_t nes_buffer;
static nes_effects_buffer_t effects_buffer;
static silent_buffer_t silent_buffer;
static bool sound_buffers_ready = false;
static multi_buffer_t *current_buffer = NULL;
static bool use_silent_buffer = false;

/* ========================================
 * Palette additions START
 * (lifted from libretro-fceumm)
 * ======================================== */

struct st_palettes {
   char name[32];
   char desc[32];
   unsigned data[64];
};

static const struct st_palettes extra_palettes[] = {
   { "asqrealc", "AspiringSquire's Real palette",
      { 0x6c6c6c, 0x00268e, 0x0000a8, 0x400094,
       0x700070, 0x780040, 0x700000, 0x621600,
       0x442400, 0x343400, 0x005000, 0x004444,
       0x004060, 0x000000, 0x101010, 0x101010,
       0xbababa, 0x205cdc, 0x3838ff, 0x8020f0,
       0xc000c0, 0xd01474, 0xd02020, 0xac4014,
       0x7c5400, 0x586400, 0x008800, 0x007468,
       0x00749c, 0x202020, 0x101010, 0x101010,
       0xffffff, 0x4ca0ff, 0x8888ff, 0xc06cff,
       0xff50ff, 0xff64b8, 0xff7878, 0xff9638,
       0xdbab00, 0xa2ca20, 0x4adc4a, 0x2ccca4,
       0x1cc2ea, 0x585858, 0x101010, 0x101010,
       0xffffff, 0xb0d4ff, 0xc4c4ff, 0xe8b8ff,
       0xffb0ff, 0xffb8e8, 0xffc4c4, 0xffd4a8,
       0xffe890, 0xf0f4a4, 0xc0ffc0, 0xacf4f0,
       0xa0e8ff, 0xc2c2c2, 0x202020, 0x101010 }
   },
   { "nintendo-vc", "Virtual Console palette",
      { 0x494949, 0x00006a, 0x090063, 0x290059,
        0x42004a, 0x490000, 0x420000, 0x291100,
        0x182700, 0x003010, 0x003000, 0x002910,
        0x012043, 0x000000, 0x000000, 0x000000,
        0x747174, 0x003084, 0x3101ac, 0x4b0194,
        0x64007b, 0x6b0039, 0x6b2101, 0x5a2f00,
        0x424900, 0x185901, 0x105901, 0x015932,
        0x01495a, 0x101010, 0x000000, 0x000000,
        0xadadad, 0x4a71b6, 0x6458d5, 0x8450e6,
        0xa451ad, 0xad4984, 0xb5624a, 0x947132,
        0x7b722a, 0x5a8601, 0x388e31, 0x318e5a,
        0x398e8d, 0x383838, 0x000000, 0x000000,
        0xb6b6b6, 0x8c9db5, 0x8d8eae, 0x9c8ebc,
        0xa687bc, 0xad8d9d, 0xae968c, 0x9c8f7c,
        0x9c9e72, 0x94a67c, 0x84a77b, 0x7c9d84,
        0x73968d, 0xdedede, 0x000000, 0x000000 }
   },
   { "rgb", "Nintendo RGB PPU palette",
      { 0x6D6D6D, 0x002492, 0x0000DB, 0x6D49DB,
        0x92006D, 0xB6006D, 0xB62400, 0x924900,
        0x6D4900, 0x244900, 0x006D24, 0x009200,
        0x004949, 0x000000, 0x000000, 0x000000,
        0xB6B6B6, 0x006DDB, 0x0049FF, 0x9200FF,
        0xB600FF, 0xFF0092, 0xFF0000, 0xDB6D00,
        0x926D00, 0x249200, 0x009200, 0x00B66D,
        0x009292, 0x242424, 0x000000, 0x000000,
        0xFFFFFF, 0x6DB6FF, 0x9292FF, 0xDB6DFF,
        0xFF00FF, 0xFF6DFF, 0xFF9200, 0xFFB600,
        0xDBDB00, 0x6DDB00, 0x00FF00, 0x49FFDB,
        0x00FFFF, 0x494949, 0x000000, 0x000000,
        0xFFFFFF, 0xB6DBFF, 0xDBB6FF, 0xFFB6FF,
        0xFF92FF, 0xFFB6B6, 0xFFDB92, 0xFFFF49,
        0xFFFF6D, 0xB6FF49, 0x92FF6D, 0x49FFDB,
        0x92DBFF, 0x929292, 0x000000, 0x000000 }
   },
   { "yuv-v3", "FBX's YUV-V3 palette",
      { 0x666666, 0x002A88, 0x1412A7, 0x3B00A4,
        0x5C007E, 0x6E0040, 0x6C0700, 0x561D00,
        0x333500, 0x0C4800, 0x005200, 0x004C18,
        0x003E5B, 0x000000, 0x000000, 0x000000,
        0xADADAD, 0x155FD9, 0x4240FF, 0x7527FE,
        0xA01ACC, 0xB71E7B, 0xB53120, 0x994E00,
        0x6B6D00, 0x388700, 0x0D9300, 0x008C47,
        0x007AA0, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x64B0FF, 0x9290FF, 0xC676FF,
        0xF26AFF, 0xFF6ECC, 0xFF8170, 0xEA9E22,
        0xBCBE00, 0x88D800, 0x5CE430, 0x45E082,
        0x48CDDE, 0x4F4F4F, 0x000000, 0x000000,
        0xFFFFFF, 0xC0DFFF, 0xD3D2FF, 0xE8C8FF,
        0xFAC2FF, 0xFFC4EA, 0xFFCCC5, 0xF7D8A5,
        0xE4E594, 0xCFEF96, 0xBDF4AB, 0xB3F3CC,
        0xB5EBF2, 0xB8B8B8, 0x000000, 0x000000 }
   },
   { "unsaturated-final", "FBX's Unsaturated-Final palette",
      { 0x676767, 0x001F8E, 0x23069E, 0x40008E,
        0x600067, 0x67001C, 0x5B1000, 0x432500,
        0x313400, 0x074800, 0x004F00, 0x004622,
        0x003A61, 0x000000, 0x000000, 0x000000,
        0xB3B3B3, 0x205ADF, 0x5138FB, 0x7A27EE,
        0xA520C2, 0xB0226B, 0xAD3702, 0x8D5600,
        0x6E7000, 0x2E8A00, 0x069200, 0x008A47,
        0x037B9B, 0x101010, 0x000000, 0x000000,
        0xFFFFFF, 0x62AEFF, 0x918BFF, 0xBC78FF,
        0xE96EFF, 0xFC6CCD, 0xFA8267, 0xE29B26,
        0xC0B901, 0x84D200, 0x58DE38, 0x46D97D,
        0x49CED2, 0x494949, 0x000000, 0x000000,
        0xFFFFFF, 0xC1E3FF, 0xD5D4FF, 0xE7CCFF,
        0xFBC9FF, 0xFFC7F0, 0xFFD0C5, 0xF8DAAA,
        0xEBE69A, 0xD1F19A, 0xBEF7AF, 0xB6F4CD,
        0xB7F0EF, 0xB2B2B2, 0x000000, 0x000000 }
   },
   { "sony-cxa2025as-us", "Sony CXA2025AS US palette",
      { 0x585858, 0x00238C, 0x00139B, 0x2D0585,
        0x5D0052, 0x7A0017, 0x7A0800, 0x5F1800,
        0x352A00, 0x093900, 0x003F00, 0x003C22,
        0x00325D, 0x000000, 0x000000, 0x000000,
        0xA1A1A1, 0x0053EE, 0x153CFE, 0x6028E4,
        0xA91D98, 0xD41E41, 0xD22C00, 0xAA4400,
        0x6C5E00, 0x2D7300, 0x007D06, 0x007852,
        0x0069A9, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x1FA5FE, 0x5E89FE, 0xB572FE,
        0xFE65F6, 0xFE6790, 0xFE773C, 0xFE9308,
        0xC4B200, 0x79CA10, 0x3AD54A, 0x11D1A4,
        0x06BFFE, 0x424242, 0x000000, 0x000000,
        0xFFFFFF, 0xA0D9FE, 0xBDCCFE, 0xE1C2FE,
        0xFEBCFB, 0xFEBDD0, 0xFEC5A9, 0xFED18E,
        0xE9DE86, 0xC7E992, 0xA8EEB0, 0x95ECD9,
        0x91E4FE, 0xACACAC, 0x000000, 0x000000 }
   },
   { "pal", "PAL palette",
      { 0x808080, 0x0000BA, 0x3700BF, 0x8400A6,
        0xBB006A, 0xB7001E, 0xB30000, 0x912600,
        0x7B2B00, 0x003E00, 0x00480D, 0x003C22,
        0x002F66, 0x000000, 0x050505, 0x050505,
        0xC8C8C8, 0x0059FF, 0x443CFF, 0xB733CC,
        0xFE33AA, 0xFE375E, 0xFE371A, 0xD54B00,
        0xC46200, 0x3C7B00, 0x1D8415, 0x009566,
        0x0084C4, 0x111111, 0x090909, 0x090909,
        0xFEFEFE, 0x0095FF, 0x6F84FF, 0xD56FFF,
        0xFE77CC, 0xFE6F99, 0xFE7B59, 0xFE915F,
        0xFEA233, 0xA6BF00, 0x51D96A, 0x4DD5AE,
        0x00D9FF, 0x666666, 0x0D0D0D, 0x0D0D0D,
        0xFEFEFE, 0x84BFFF, 0xBBBBFF, 0xD0BBFF,
        0xFEBFEA, 0xFEBFCC, 0xFEC4B7, 0xFECCAE,
        0xFED9A2, 0xCCE199, 0xAEEEB7, 0xAAF8EE,
        0xB3EEFF, 0xDDDDDD, 0x111111, 0x111111 }
   },
   { "bmf-final2", "BMF's Final 2 palette",
      { 0x525252, 0x000080, 0x08008A, 0x2C007E,
        0x4A004E, 0x500006, 0x440000, 0x260800,
        0x0A2000, 0x002E00, 0x003200, 0x00260A,
        0x001C48, 0x000000, 0x000000, 0x000000,
        0xA4A4A4, 0x0038CE, 0x3416EC, 0x5E04DC,
        0x8C00B0, 0x9A004C, 0x901800, 0x703600,
        0x4C5400, 0x0E6C00, 0x007400, 0x006C2C,
        0x005E84, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x4C9CFF, 0x7C78FF, 0xA664FF,
        0xDA5AFF, 0xF054C0, 0xF06A56, 0xD68610,
        0xBAA400, 0x76C000, 0x46CC1A, 0x2EC866,
        0x34C2BE, 0x3A3A3A, 0x000000, 0x000000,
        0xFFFFFF, 0xB6DAFF, 0xC8CAFF, 0xDAC2FF,
        0xF0BEFF, 0xFCBCEE, 0xFAC2C0, 0xF2CCA2,
        0xE6DA92, 0xCCE68E, 0xB8EEA2, 0xAEEABE,
        0xAEE8E2, 0xB0B0B0, 0x000000, 0x000000 }
   },
   { "bmf-final3", "BMF's Final 3 palette",
      { 0x686868, 0x001299, 0x1A08AA, 0x51029A,
        0x7E0069, 0x8E001C, 0x7E0301, 0x511800,
        0x1F3700, 0x014E00, 0x005A00, 0x00501C,
        0x004061, 0x000000, 0x000000, 0x000000,
        0xB9B9B9, 0x0C5CD7, 0x5035F0, 0x8919E0,
        0xBB0CB3, 0xCE0C61, 0xC02B0E, 0x954D01,
        0x616F00, 0x1F8B00, 0x01980C, 0x00934B,
        0x00819B, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x63B4FF, 0x9B91FF, 0xD377FF,
        0xEF6AFF, 0xF968C0, 0xF97D6C, 0xED9B2D,
        0xBDBD16, 0x7CDA1C, 0x4BE847, 0x35E591,
        0x3FD9DD, 0x606060, 0x000000, 0x000000,
        0xFFFFFF, 0xACE7FF, 0xD5CDFF, 0xEDBAFF,
        0xF8B0FF, 0xFEB0EC, 0xFDBDB5, 0xF9D28E,
        0xE8EB7C, 0xBBF382, 0x99F7A2, 0x8AF5D0,
        0x92F4F1, 0xBEBEBE, 0x000000, 0x000000 }
   },
   { "smooth-fbx", "FBX's Smooth palette",
      { 0x6A6D6A, 0x001380, 0x1E008A, 0x39007A,
        0x550056, 0x5A0018, 0x4F1000, 0x3D1C00,
        0x253200, 0x003D00, 0x004000, 0x003924,
        0x002E55, 0x000000, 0x000000, 0x000000,
        0xB9BCB9, 0x1850C7, 0x4B30E3, 0x7322D6,
        0x951FA9, 0x9D285C, 0x983700, 0x7F4C00,
        0x5E6400, 0x227700, 0x027E02, 0x007645,
        0x006E8A, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x68A6FF, 0x8C9CFF, 0xB586FF,
        0xD975FD, 0xE377B9, 0xE58D68, 0xD49D29,
        0xB3AF0C, 0x7BC211, 0x55CA47, 0x46CB81,
        0x47C1C5, 0x4A4D4A, 0x000000, 0x000000,
        0xFFFFFF, 0xCCEAFF, 0xDDDEFF, 0xECDAFF,
        0xF8D7FE, 0xFCD6F5, 0xFDDBCF, 0xF9E7B5,
        0xF1F0AA, 0xDAFAA9, 0xC9FFBC, 0xC3FBD7,
        0xC4F6F6, 0xBEC1BE, 0x000000, 0x000000 }
   },
   { "composite-direct-fbx", "FBX's Composite Direct palette",
      { 0x656565, 0x00127D, 0x18008E, 0x360082,
        0x56005D, 0x5A0018, 0x4F0500, 0x381900,
        0x1D3100, 0x003D00, 0x004100, 0x003B17,
        0x002E55, 0x000000, 0x000000, 0x000000,
        0xAFAFAF, 0x194EC8, 0x472FE3, 0x6B1FD7,
        0x931BAE, 0x9E1A5E, 0x993200, 0x7B4B00,
        0x5B6700, 0x267A00, 0x008200, 0x007A3E,
        0x006E8A, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x64A9FF, 0x8E89FF, 0xB676FF,
        0xE06FFF, 0xEF6CC4, 0xF0806A, 0xD8982C,
        0xB9B40A, 0x83CB0C, 0x5BD63F, 0x4AD17E,
        0x4DC7CB, 0x4C4C4C, 0x000000, 0x000000,
        0xFFFFFF, 0xC7E5FF, 0xD9D9FF, 0xE9D1FF,
        0xF9CEFF, 0xFFCCF1, 0xFFD4CB, 0xF8DFB1,
        0xEDEAA4, 0xD6F4A4, 0xC5F8B8, 0xBEF6D3,
        0xBFF1F1, 0xB9B9B9, 0x000000, 0x000000 }
   },
   { "pvm-style-d93-fbx", "FBX's PVM Style D93 palette",
      { 0x696B63, 0x001774, 0x1E0087, 0x340073,
        0x560057, 0x5E0013, 0x531A00, 0x3B2400,
        0x243000, 0x063A00, 0x003F00, 0x003B1E,
        0x00334E, 0x000000, 0x000000, 0x000000,
        0xB9BBB3, 0x1453B9, 0x4D2CDA, 0x671EDE,
        0x98189C, 0x9D2344, 0xA03E00, 0x8D5500,
        0x656D00, 0x2C7900, 0x008100, 0x007D42,
        0x00788A, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x69A8FF, 0x9691FF, 0xB28AFA,
        0xEA7DFA, 0xF37BC7, 0xF28E59, 0xE6AD27,
        0xD7C805, 0x90DF07, 0x64E53C, 0x45E27D,
        0x48D5D9, 0x4E5048, 0x000000, 0x000000,
        0xFFFFFF, 0xD2EAFF, 0xE2E2FF, 0xE9D8FF,
        0xF5D2FF, 0xF8D9EA, 0xFADEB9, 0xF9E89B,
        0xF3F28C, 0xD3FA91, 0xB8FCA8, 0xAEFACA,
        0xCAF3F3, 0xBEC0B8, 0x000000, 0x000000 }
   },
   { "ntsc-hardware-fbx", "FBX's NTSC Hardware palette",
      { 0x6A6D6A, 0x001380, 0x1E008A, 0x39007A,
        0x550056, 0x5A0018, 0x4F1000, 0x382100,
        0x213300, 0x003D00, 0x004000, 0x003924,
        0x002E55, 0x000000, 0x000000, 0x000000,
        0xB9BCB9, 0x1850C7, 0x4B30E3, 0x7322D6,
        0x951FA9, 0x9D285C, 0x963C00, 0x7A5100,
        0x5B6700, 0x227700, 0x027E02, 0x007645,
        0x006E8A, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x68A6FF, 0x9299FF, 0xB085FF,
        0xD975FD, 0xE377B9, 0xE58D68, 0xCFA22C,
        0xB3AF0C, 0x7BC211, 0x55CA47, 0x46CB81,
        0x47C1C5, 0x4A4D4A, 0x000000, 0x000000,
        0xFFFFFF, 0xCCEAFF, 0xDDDEFF, 0xECDAFF,
        0xF8D7FE, 0xFCD6F5, 0xFDDBCF, 0xF9E7B5,
        0xF1F0AA, 0xDAFAA9, 0xC9FFBC, 0xC3FBD7,
        0xC4F6F6, 0xBEC1BE, 0x000000, 0x000000 }
   },
   { "nes-classic-fbx-fs", "FBX's NES-Classic FS palette",
      { 0x60615F, 0x000083, 0x1D0195, 0x340875,
        0x51055E, 0x56000F, 0x4C0700, 0x372308,
        0x203A0B, 0x0F4B0E, 0x194C16, 0x02421E,
        0x023154, 0x000000, 0x000000, 0x000000,
        0xA9AAA8, 0x104BBF, 0x4712D8, 0x6300CA,
        0x8800A9, 0x930B46, 0x8A2D04, 0x6F5206,
        0x5C7114, 0x1B8D12, 0x199509, 0x178448,
        0x206B8E, 0x000000, 0x000000, 0x000000,
        0xFBFBFB, 0x6699F8, 0x8974F9, 0xAB58F8,
        0xD557EF, 0xDE5FA9, 0xDC7F59, 0xC7A224,
        0xA7BE03, 0x75D703, 0x60E34F, 0x3CD68D,
        0x56C9CC, 0x414240, 0x000000, 0x000000,
        0xFBFBFB, 0xBED4FA, 0xC9C7F9, 0xD7BEFA,
        0xE8B8F9, 0xF5BAE5, 0xF3CAC2, 0xDFCDA7,
        0xD9E09C, 0xC9EB9E, 0xC0EDB8, 0xB5F4C7,
        0xB9EAE9, 0xABABAB, 0x000000, 0x000000 }
   },
   { "nescap", "RGBSource's NESCAP palette",
      { 0x646365, 0x001580, 0x1D0090, 0x380082,
        0x56005D, 0x5A001A, 0x4F0900, 0x381B00,
        0x1E3100, 0x003D00, 0x004100, 0x003A1B,
        0x002F55, 0x000000, 0x000000, 0x000000,
        0xAFADAF, 0x164BCA, 0x472AE7, 0x6B1BDB,
        0x9617B0, 0x9F185B, 0x963001, 0x7B4800,
        0x5A6600, 0x237800, 0x017F00, 0x00783D,
        0x006C8C, 0x000000, 0x000000, 0x000000,
        0xFFFFFF, 0x60A6FF, 0x8F84FF, 0xB473FF,
        0xE26CFF, 0xF268C3, 0xEF7E61, 0xD89527,
        0xBAB307, 0x81C807, 0x57D43D, 0x47CF7E,
        0x4BC5CD, 0x4C4B4D, 0x000000, 0x000000,
        0xFFFFFF, 0xC2E0FF, 0xD5D2FF, 0xE3CBFF,
        0xF7C8FF, 0xFEC6EE, 0xFECEC6, 0xF6D7AE,
        0xE9E49F, 0xD3ED9D, 0xC0F2B2, 0xB9F1CC,
        0xBAEDED, 0xBAB9BB, 0x000000, 0x000000 }
   },
   { "wavebeam", "nakedarthur's Wavebeam palette",
      { 0X6B6B6B, 0X001B88, 0X21009A, 0X40008C,
        0X600067, 0X64001E, 0X590800, 0X481600,
        0X283600, 0X004500, 0X004908, 0X00421D,
        0X003659, 0X000000, 0X000000, 0X000000,
        0XB4B4B4, 0X1555D3, 0X4337EF, 0X7425DF,
        0X9C19B9, 0XAC0F64, 0XAA2C00, 0X8A4B00,
        0X666B00, 0X218300, 0X008A00, 0X008144,
        0X007691, 0X000000, 0X000000, 0X000000,
        0XFFFFFF, 0X63B2FF, 0X7C9CFF, 0XC07DFE,
        0XE977FF, 0XF572CD, 0XF4886B, 0XDDA029,
        0XBDBD0A, 0X89D20E, 0X5CDE3E, 0X4BD886,
        0X4DCFD2, 0X525252, 0X000000, 0X000000,
        0XFFFFFF, 0XBCDFFF, 0XD2D2FF, 0XE1C8FF,
        0XEFC7FF, 0XFFC3E1, 0XFFCAC6, 0XF2DAAD,
        0XEBE3A0, 0XD2EDA2, 0XBCF4B4, 0XB5F1CE,
        0XB6ECF1, 0XBFBFBF, 0X000000, 0X000000 }
   }
};

#define NUM_EXTRA_PALETTES 16
#define NUM_PALETTES_TOTAL (NUM_EXTRA_PALETTES + 1)

/* 0: default palette (nes_emu_colors)
 * 1->(NUM_EXTRA_PALETTES+1): extra palettes */
static int palette_index = 0;
static int last_palette_index = -1;

/* Colors in use: the default table itself, or generated_nes_colors once an
 * extra palette has been expanded into it. */
static nes_emu_rgb_t generated_nes_colors[nes_emu_color_table_size];
static const nes_emu_rgb_t *current_nes_colors = nes_emu_colors;

/* Palette switching */
/*********************/

/* Period in frames between palette switches
 * when holding RetroPad L/R */
#define PALETTE_SWITCH_PERIOD 30

static bool libretro_supports_set_variable            = false;
static unsigned libretro_msg_interface_version        = 0;
static unsigned palette_switch_counter                = 0;
static struct retro_core_option_value *palette_opt_values = NULL;
static const char *palette_labels[NUM_PALETTES_TOTAL] = {0};

static void palette_switch_init(void)
{
   size_t i;
   struct retro_core_option_v2_definition *opt_defs      = option_defs_us;
   struct retro_core_option_v2_definition *opt_def       = NULL;
#ifndef HAVE_NO_LANGEXTRA
   struct retro_core_option_v2_definition *opt_defs_intl = NULL;
   struct retro_core_option_v2_definition *opt_def_intl  = NULL;
   unsigned language                                     = 0;
#endif

   libretro_supports_set_variable = false;
   if (environ_cb(RETRO_ENVIRONMENT_SET_VARIABLE, NULL))
      libretro_supports_set_variable = true;

   libretro_msg_interface_version = 0;
   environ_cb(RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION,
         &libretro_msg_interface_version);

   palette_switch_counter  = 0;

#ifndef HAVE_NO_LANGEXTRA
   if (environ_cb(RETRO_ENVIRONMENT_GET_LANGUAGE, &language) &&
       (language < RETRO_LANGUAGE_LAST) &&
       (language != RETRO_LANGUAGE_ENGLISH) &&
       options_intl[language])
      opt_defs_intl = options_intl[language]->definitions;
#endif

   /* Find option corresponding to palettes key */
   for (opt_def = opt_defs; opt_def->key; opt_def++)
      if (!strcmp(opt_def->key, "quicknes_palette"))
         break;

   /* Cache option values array for fast access
    * when setting palette index */
   palette_opt_values = opt_def->values;

   /* Loop over all palette values and fetch
    * palette labels for notification purposes */
   for (i = 0; i < NUM_PALETTES_TOTAL; i++)
   {
      const char *value       = opt_def->values[i].value;
      const char *value_label = NULL;

      /* Check if we have a localised palette label */
#ifndef HAVE_NO_LANGEXTRA
      if (opt_defs_intl)
      {
         /* Find localised option corresponding to key */
         for (opt_def_intl = opt_defs_intl;
              opt_def_intl->key;
              opt_def_intl++)
         {
            if (!strcmp(opt_def_intl->key, "quicknes_palette"))
            {
               size_t j = 0;

               /* Search for current option value */
               for (;;)
               {
                  const char *value_intl = opt_def_intl->values[j].value;

                  if (!value_intl)
                     break;

                  if (!strcmp(value, value_intl))
                  {
                     /* We have a match; fetch localised label */
                     value_label = opt_def_intl->values[j].label;
                     break;
                  }

                  j++;
               }

               break;
            }
         }
      }
#endif
      /* If localised palette label is unset,
       * use label from option_defs_us or fallback
       * to value itself */
      if (!value_label)
         value_label = opt_def->values[i].label;
      if (!value_label)
         value_label = value;

      palette_labels[i] = value_label;
   }
}

static void palette_switch_deinit(void)
{
   libretro_supports_set_variable = false;
   libretro_msg_interface_version = 0;
   palette_switch_counter         = 0;
   palette_opt_values             = NULL;
}

static void show_message(const char *text)
{
   if (libretro_msg_interface_version >= 1)
   {
      struct retro_message_ext msg;
      msg.msg      = text;
      msg.duration = 2000;
      msg.priority = 1;
      msg.level    = RETRO_LOG_INFO;
      msg.target   = RETRO_MESSAGE_TARGET_OSD;
      msg.type     = RETRO_MESSAGE_TYPE_NOTIFICATION_ALT;
      msg.progress = -1;
      environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &msg);
   }
   else
   {
      struct retro_message msg;
      msg.msg    = text;
      msg.frames = 120;
      environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
   }
}

static void palette_switch_set_index(int index)
{
   struct retro_variable var;

   if (index >= NUM_PALETTES_TOTAL)
      index = NUM_PALETTES_TOTAL - 1;
   if (index < 0)
      index = 0;

   /* Notify frontend of option value changes */
   var.key   = "quicknes_palette";
   var.value = palette_opt_values[index].value;
   environ_cb(RETRO_ENVIRONMENT_SET_VARIABLE, &var);

   show_message(palette_labels[index]);
}

/* ========================================
 * Palette additions END
 * ======================================== */

#define MAX_PLAYERS 4 /* the last two are those of the second half of a Vs. DualSystem */
#define PORT_COUNT  2 /* of one console */
#define NUM_TURBO_BUTTONS 2

static unsigned char turbo_enabled[MAX_PLAYERS] = {0};
static unsigned turbo_pulse_width = 0;
static unsigned char turbo_counter[MAX_PLAYERS][NUM_TURBO_BUTTONS] = { {0} };
static unsigned char turbo_state[MAX_PLAYERS][NUM_TURBO_BUTTONS] = { {1} };

/* ---- light gun ---- */

#define JOY_A           1
#define JOY_B           2
#define JOY_SELECT      4
#define JOY_START       8
#define JOY_UP       0x10
#define JOY_DOWN     0x20
#define JOY_LEFT     0x40
#define JOY_RIGHT    0x80

/* What a frontend selects by itself is 'Auto': a gun if the game has one */
#define DEVICE_AUTO    RETRO_DEVICE_JOYPAD
#define DEVICE_GAMEPAD RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0)
#define DEVICE_ZAPPER  RETRO_DEVICE_LIGHTGUN

static unsigned port_devices[PORT_COUNT] = { DEVICE_AUTO, DEVICE_AUTO };
static unsigned gun_player;   /* whose light gun it is */
static bool gun_is_pointer;
static bool gun_has_crosshair = true;
static int gun_x = -1;        /* on the screen of the console */
static int gun_y = -1;

static void set_input_descriptors(void);
static void show_gun_options(bool show);

/* Both ports can't have one; the second is where games expect it. */
static void plug_gun(void)
{
   const int wanted = nes_emu_cart(emu)->gun_port;
   int port;
   for (port = PORT_COUNT; port; port--)
      if (port_devices[port - 1] == DEVICE_ZAPPER)
         break;
   if (!port && wanted && port_devices[wanted - 1] == DEVICE_AUTO)
      port = wanted;
   nes_emu_plug_gun(emu, port);
   gun_player = port ? (unsigned)(emu->emu.gun_port - 1) : 0;
   gun_x = gun_y = -1;
   set_input_descriptors();
   show_gun_options(port != 0);
}

static bool gun_button(unsigned p, unsigned id)
{
   return input_state_cb(p, RETRO_DEVICE_LIGHTGUN, 0, id) != 0;
}

/* The start and select of the gun are those of the first pad, which has the
 * menus. */
static void update_gun(int *pad)
{
   const int left   = use_overscan_h ? 0 : 8;
   const int top    = use_overscan_v ? 0 : 8;
   const int width  = nes_emu_image_width  - left * 2;
   const int height = nes_emu_image_height - top  * 2;
   const unsigned other = !gun_player;
   bool trigger, away;
   int x, y;

   if (gun_is_pointer)
   {
      if (!input_state_cb(gun_player, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED)
            && input_state_cb(other, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED))
         gun_player = other;
      x       = input_state_cb(gun_player, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X);
      y       = input_state_cb(gun_player, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y);
      trigger = input_state_cb(gun_player, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
      away    = false;
      /* there's nowhere to point without a finger, but the shot isn't over yet */
      if (!trigger && !x && !y)
      {
         nes_emu_set_gun(emu, gun_x, gun_y, 0);
         return;
      }
   }
   else
   {
      /* the only gun or mouse there is can be that of the other player */
      if (!gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER)
            && !gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_RELOAD)
            && (gun_button(other, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER)
               || gun_button(other, RETRO_DEVICE_ID_LIGHTGUN_RELOAD)))
         gun_player = other;
      x       = input_state_cb(gun_player, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X);
      y       = input_state_cb(gun_player, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y);
      trigger = gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER);
      away    = gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN);
      if (gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_RELOAD))
         trigger = away = true;
      if (gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_START))
         *pad |= JOY_START;
      if (gun_button(gun_player, RETRO_DEVICE_ID_LIGHTGUN_SELECT))
         *pad |= JOY_SELECT;
   }
   if (x < -0x7FFF || y < -0x7FFF)
      away = true;
   gun_x = away ? -1 : left + (x + 0x8000) * width  / 0x10000;
   gun_y = away ? -1 : top  + (y + 0x8000) * height / 0x10000;
   nes_emu_set_gun(emu, gun_x, gun_y, trigger);
}

#if !defined(PSP) && !defined(RENDER_GSKIT_PS2)
/* Where the gun points, on the image that is shown, of which each pixel of the
 * console is 'scale' ones wide. It's black and white, so it is seen on any color. */
static void draw_crosshair(void *image, size_t pitch, unsigned bytes, unsigned scale)
{
   enum { arm = 5 };
   const int s = (int)scale;
   const int left   = use_overscan_h ? 0 : 8;
   const int top    = use_overscan_v ? 0 : 8;
   const int width  = nes_emu_image_width  - left * 2;
   const int height = nes_emu_image_height - top  * 2;
   int dx, dy;

   if (gun_x < 0)
      return;
   for (dy = -arm; dy <= arm; dy++)
      for (dx = -arm; dx <= arm; dx++)
      {
         const int px = gun_x - left + dx, py = gun_y - top + dy;
         int x, y;
         uint32_t color;
         if ((dx && dy) || (!dx && !dy) || px < 0 || px >= width || py < 0 || py >= height)
            continue;
         color = ((dx + dy) & 1) ? 0xFFFFFFFF : 0;
         for (y = py * s; y < (py + 1) * s; y++)
         {
            uint8_t *const row = (uint8_t*)image + pitch * (size_t)y;
            for (x = px * s; x < (px + 1) * s; x++)
               if (bytes == 2)
                  ((uint16_t*)row)[x] = (uint16_t)color;
               else
                  ((uint32_t*)row)[x] = color;
         }
      }
}
#endif

static void sound_buffers_free(void)
{
   if (!sound_buffers_ready)
      return;
   mono_buffer.base.vt->destroy(&mono_buffer.base);
   nes_buffer.base.vt->destroy(&nes_buffer.base);
   effects_buffer.base.base.vt->destroy(&effects_buffer.base.base);
   silent_buffer.base.vt->destroy(&silent_buffer.base);
   sound_buffers_ready = false;
   current_buffer      = NULL;
}

static void sound_buffers_init(void)
{
   sound_buffers_free();
   mono_buffer_init(&mono_buffer);
   nes_buffer_init(&nes_buffer);
   nes_effects_buffer_init(&effects_buffer);
   silent_buffer_init(&silent_buffer);
   sound_buffers_ready = true;
}

#ifdef HAVE_HDPACK

/* What an HD pack adds to the end of a savestate: a tag, the frame number,
 * the audio registers and what the voices are doing. */
#define HD_STATE_TAG   0x4B504448u /* "HDPK" */
#define HD_STATE_SIZE  (4 + 4 + 12 + HDNES_VOICES_BYTES)

static retro_log_printf_t log_cb;

static void hd_pack_log(const char *line)
{
   if (log_cb)
      log_cb(RETRO_LOG_INFO, "[QuickNES] HD pack: %s\n", line);
}

/* <system>/HdPacks/<rom name>/hires.txt, unless the option is off */
static bool hd_pack_find(const struct retro_game_info *info,
      const struct retro_game_info_ext *info_ext)
{
   struct retro_variable var;
   struct retro_log_callback log;
   struct retro_vfs_interface_info vfs;
   const char *system_dir = NULL;
   char path[2048];

   var.key   = "quicknes_hdpacks";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value &&
         !strcmp(var.value, "disabled"))
      return false;

   path[0] = '\0';
   if (info_ext && info_ext->name && info_ext->ext)
   {
      /* also right for a file in an archive */
      strlcpy(path, info_ext->name, sizeof(path));
      strlcat(path, ".", sizeof(path));
      strlcat(path, info_ext->ext, sizeof(path));
   }
   else if (info && info->path)
      strlcpy(path, info->path, sizeof(path));
   if (!path[0] || !environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY,
            &system_dir) || !system_dir)
      return false;

   log.log = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;
   hd_log_cb = hd_pack_log;

   vfs.required_interface_version = 1;
   vfs.iface                      = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs))
      filestream_vfs_init(&vfs);

   return HDNes_LoadPack(system_dir, path) != 0;
}

static void hd_pack_set_palette(void)
{
   unsigned i;
   for (i = 0; i < 64; i++)
      HDNes_SetPaletteColor(i, current_nes_colors[i].red,
            current_nes_colors[i].green, current_nes_colors[i].blue);
}

/* The game is loaded: decode the pack's files and connect it. */
static void hd_pack_start(void)
{
   HDNes_PostLoadInit(nes_emu_cart(emu)->chr,
         (size_t)nes_emu_cart(emu)->chr_size);
   if (!hdnes_active)
      return;
   emu->emu.ppu.record_lines = HDNes_RecordLines;
   if (HDNes_HasAudio())
   {
      emu->emu.unmapped_write = HDNes_BusWrite;
      emu->emu.unmapped_read  = HDNes_BusRead;
   }
   hd_pack_set_palette();
}

static void hd_pack_save_state(uint8_t *out)
{
   HDNes_AudioPreSave();
   retro_set_unaligned_32le(out, HD_STATE_TAG);
   retro_set_unaligned_32le(out + 4, *HDNes_FrameNumber());
   out[8]  = hdnes_audio_ss.album;
   out[9]  = hdnes_audio_ss.playback_options;
   out[10] = hdnes_audio_ss.bgm_volume;
   out[11] = hdnes_audio_ss.sfx_volume;
   retro_set_unaligned_32le(out + 12, (uint32_t)hdnes_audio_ss.last_bgm_track);
   retro_set_unaligned_32le(out + 16, (uint32_t)hdnes_audio_ss.bgm_offset);
   memcpy(out + 20, hdnes_audio_voices, HDNES_VOICES_BYTES);
}

static void hd_pack_load_state(const uint8_t *in)
{
   /* made without a pack: the voices go on as they are */
   if (retro_get_unaligned_32le(in) != HD_STATE_TAG)
      return;
   HDNes_AudioPreLoad();
   *HDNes_FrameNumber()            = retro_get_unaligned_32le(in + 4);
   hdnes_audio_ss.album            = in[8];
   hdnes_audio_ss.playback_options = in[9];
   hdnes_audio_ss.bgm_volume       = in[10];
   hdnes_audio_ss.sfx_volume       = in[11];
   hdnes_audio_ss.last_bgm_track   = (int32_t)retro_get_unaligned_32le(in + 12);
   hdnes_audio_ss.bgm_offset       = (int32_t)retro_get_unaligned_32le(in + 16);
   memcpy(hdnes_audio_voices, in + 20, HDNES_VOICES_BYTES);
   HDNes_AudioPostLoad(1);
}

static void hd_pack_present(void)
{
   const unsigned scale  = HDNes_GetScale();
   const unsigned left   = use_overscan_h ? 0 : 8;
   const unsigned top    = use_overscan_v ? 0 : 8;
   const unsigned width  = (nes_emu_image_width  - left * 2) * scale;
   const unsigned height = (nes_emu_image_height - top  * 2) * scale;
   size_t pitch          = (size_t)nes_emu_image_width * scale * sizeof(uint32_t);
   uint32_t *lent        = NULL;
   uint32_t *out;

   /* Whole lines are composed, and blended where they are. */
   if (!left)
   {
      struct retro_framebuffer fb;
      memset(&fb, 0, sizeof(fb));
      fb.width        = width;
      fb.height       = height;
      fb.access_flags = RETRO_MEMORY_ACCESS_WRITE | RETRO_MEMORY_ACCESS_READ;
      if (environ_cb(RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER, &fb)
            && fb.format == RETRO_PIXEL_FORMAT_XRGB8888
            && fb.data
            && (fb.memory_flags & RETRO_MEMORY_TYPE_CACHED)
            && (fb.pitch % sizeof(uint32_t)) == 0)
      {
         lent  = (uint32_t*)fb.data;
         pitch = fb.pitch;
      }
   }

   out = HDNes_ComposeFrame(lent, pitch / sizeof(uint32_t),
         (int)top, (int)(nes_emu_image_height - top * 2));
   if (out && emu->emu.gun_port && gun_has_crosshair)
      draw_crosshair(out + (size_t)left * scale, pitch, sizeof(uint32_t), scale);
   if (out)
      video_cb(out + (size_t)left * scale, width, height, pitch);
}

#endif

static void close_game(void)
{
#ifdef HAVE_HDPACK
   HDNes_Unload();
#endif
   if (emu)
      nes_emu_destroy(emu);
   emu        = NULL;
#ifdef HAVE_SECOND_SCREEN
   free(dual_out);
   dual_out   = NULL;
#endif
   state_size = 0;
   /* a later game gets a fresh emulator, which has to be handed its sound
    * buffer and equalizer again */
   current_buffer = NULL;
}

void retro_init(void)
{
   sound_buffers_init();
   palette_switch_init();

   if (environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL))
      libretro_supports_bitmasks = true;
}

void retro_deinit(void)
{
   libretro_supports_bitmasks = false;

   close_game();
   sound_buffers_free();
   palette_switch_deinit();
}

unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
   if (port >= PORT_COUNT)
      return;
   port_devices[port] = device;
   if (emu && nes_emu_cart(emu))
      plug_gun();
}

void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name     = "QuickNES";
#ifdef GIT_VERSION
   info->library_version  = CORE_VERSION GIT_VERSION;
#else
   info->library_version  = CORE_VERSION;
#endif
   info->need_fullpath    = false;
   info->valid_extensions = "nes"; /* Anything is fine, we don't care. */
}

static float get_aspect_ratio(unsigned width, unsigned height)
{
   /* Exact integer ratio: NES pixels are 8:7, so the pixel aspect ratio is
      (width*8):(height*7); otherwise the fixed 4:3. The lone float division is
      the API boundary (retro_game_geometry.aspect_ratio is a float) and is more
      accurate than a chained float computation would be. */
   unsigned num, den;
   if (aspect_ratio_par)
   {
      num = width  * 8;
      den = height * 7;
   }
   else
   {
      num = 4;
      den = 3;
   }
   return (float) num / (float) den;
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
#ifdef PSP
   unsigned width  = nes_emu_image_width  - (use_overscan   ? 0 : 16);
   unsigned height = nes_emu_image_height - (use_overscan   ? 0 : 16);
#else
   unsigned width  = nes_emu_image_width  - (use_overscan_h ? 0 : 16);
   unsigned height = nes_emu_image_height - (use_overscan_v ? 0 : 16);
#endif

   /* 1662607 Hz / 33247.5, and with a Dendy 1773448 Hz / 35464 */
   info->timing.fps            = (emu && nes_emu_region(emu) != nes_region_ntsc) ?
         1662607.0 / 33247.5 : nes_emu_frame_rate;
   info->timing.sample_rate    = (double)audio_sample_rate;

   info->geometry.base_width   = width;
   info->geometry.base_height  = height;
   info->geometry.max_width    = nes_emu_image_width;
   info->geometry.max_height   = nes_emu_image_height;
   info->geometry.aspect_ratio = get_aspect_ratio(width, height);

#ifdef HAVE_SECOND_SCREEN
   if (dual_out)
   {
      /* side by side */
      info->geometry.base_width   *= 2;
      info->geometry.max_width    *= 2;
      info->geometry.aspect_ratio *= 2;
   }
#endif

#ifdef HAVE_HDPACK
   if (hdnes_active)
   {
      const unsigned scale = HDNes_GetScale();
      info->geometry.base_width  *= scale;
      info->geometry.base_height *= scale;
      info->geometry.max_width   *= scale;
      info->geometry.max_height  *= scale;
   }
#endif
}

void retro_set_environment(retro_environment_t cb)
{
   /* Ask for the ROM image to stay valid for as long as the game is loaded,
    * so that it can be read in place instead of being copied. */
   static const struct retro_system_content_info_override content_overrides[] = {
      { "nes", false, true },
      { NULL,  false, false }
   };
   static const struct retro_controller_description devices[] = {
      { "Auto",    DEVICE_AUTO },
      { "Gamepad", DEVICE_GAMEPAD },
      { "Zapper",  DEVICE_ZAPPER },
      { NULL, 0 }
   };
   static const struct retro_controller_info ports[] = {
      { devices, 3 },
      { devices, 3 },
      { NULL, 0 }
   };
   bool categories_supported;

   environ_cb = cb;
   environ_cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);
   libretro_set_core_options(environ_cb,
      &categories_supported);
   environ_cb(RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE,
      (void*)content_overrides);
}

void retro_set_audio_sample(retro_audio_sample_t cb)
{
   audio_cb = cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
   audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb)
{
   input_poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb)
{
   input_state_cb = cb;
}

void retro_set_video_refresh(retro_video_refresh_t cb)
{
   video_cb = cb;
}

void retro_reset(void)
{
   if (emu)
      nes_emu_reset(emu, false, false);
}

static int vs_switches;
static int vs_coin_frames[4]; /* how long each button has been held */

static const char *const vs_switch_keys[8] = {
   "quicknes_vs_switch_1", "quicknes_vs_switch_2", "quicknes_vs_switch_3", "quicknes_vs_switch_4",
   "quicknes_vs_switch_5", "quicknes_vs_switch_6", "quicknes_vs_switch_7", "quicknes_vs_switch_8"
};

static void check_vs_switches(void)
{
   unsigned i;
   if (!emu || !nes_emu_vs_ppu(emu))
      return;
   vs_switches = nes_emu_cart(emu)->vs.switches;
   for (i = 0; i < 8; i++)
   {
      struct retro_variable var;
      var.key   = vs_switch_keys[i];
      var.value = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) || !var.value)
         continue;
      if (!strcmp(var.value, "on"))
         vs_switches |= 1 << i;
      else if (!strcmp(var.value, "off"))
         vs_switches &= ~(1 << i);
   }
}

/* The options of a Vs. System are for its games only, and that of the palette
 * for the others. */
static void show_vs_options(bool show)
{
   struct retro_core_option_display display;
   unsigned i;
   display.visible = show;
   for (i = 0; i < 8; i++)
   {
      display.key = vs_switch_keys[i];
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
   }
   display.key     = "quicknes_palette";
   display.visible = !show;
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
}

static void show_contest_option(bool show)
{
   struct retro_core_option_display display;
   display.visible = show;
   display.key     = "quicknes_contest_time";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
}

static void show_gun_options(bool show)
{
   struct retro_core_option_display display;
   display.visible = show;
   display.key     = "quicknes_zapper_mode";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
#if !defined(PSP) && !defined(RENDER_GSKIT_PS2)
   display.key     = "quicknes_zapper_crosshair";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
#endif
}

/* A Vs. System has its own colors, whatever the option says. These numbers
 * follow those of the palettes. */
#define VS_PALETTE_INDEX(ppu) (NUM_PALETTES_TOTAL - 1 + (int)(ppu))

/* The RGB of a color of a frame. Some consoles on a chip have more than the NES. */
static const nes_emu_rgb_t *frame_color(int color)
{
   static nes_emu_rgb_t others[nes_vt_color_count];
   static int others_of = -1;
   static nes_emu_rgb_t rgb;
   int console;
   if (color < 0)
   {
      color    -= nes_vt_first_rgb;
      rgb.red   = (uint8_t)((color >> 10 << 3) | (color >> 12));
      rgb.green = (uint8_t)((color >> 5 & 31) * 0x21 >> 2);
      rgb.blue  = (uint8_t)((color & 31) * 0x21 >> 2);
      return &rgb;
   }
   if (color < nes_emu_color_table_size)
      return &current_nes_colors[color];
   console = nes_emu_cart(emu)->console;
   if (others_of != console)
   {
      nes_vt_colors(console, (uint8_t*)others);
      others_of = console;
   }
   return &others[color - nes_vt_first_color];
}

static void set_current_palette(void)
{
   if (palette_index > NUM_EXTRA_PALETTES)
   {
      nes_vs_palette(palette_index - VS_PALETTE_INDEX(0), (uint8_t*)generated_nes_colors);
      current_nes_colors = generated_nes_colors;
   }
   else if (palette_index <= 0)
   {
      /* The default internal palette is used where it lies */
      current_nes_colors = nes_emu_colors;
   }
   else
   {
      /* Generate the complete palette data set (including emphasis modes)
       * from the external palette, straight into the color table */
      nes_ntsc_palette(extra_palettes[palette_index - 1].data,
            (unsigned char*)generated_nes_colors);
      current_nes_colors = generated_nes_colors;
   }

   last_palette_index = palette_index;

#ifdef HAVE_HDPACK
   if (hdnes_active)
      hd_pack_set_palette();
#endif
}

/* Cached audio equalizer state. set_equalizer() recomputes the impulse
 * response on every Blip_Synth in the APU and every mapper sound chip, so we
 * avoid calling it unless the user's choice or the active output buffer
 * actually changed. -1 is a sentinel meaning "never applied yet". */
enum {
   QUICKNES_EQ_NES = 0,
   QUICKNES_EQ_FAMICOM,
   QUICKNES_EQ_TV,
   QUICKNES_EQ_FLAT,
   QUICKNES_EQ_CRISP,
   QUICKNES_EQ_TINNY
};
static int cached_eq_choice = -1;

/* Mirrors fceumm's resolve_samplerate_hint(): an explicit pick always wins;
 * "Auto" asks the frontend for its target rate and snaps to the nearest
 * supported rate. */
static unsigned resolve_samplerate_hint(void)
{
   static const unsigned supported[4] = { 32000, 44100, 48000, 96000 };
   unsigned target = 0;

   if (samplerate_hint != 0)
      return samplerate_hint;

   if (environ_cb(RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE, &target) &&
         target >= 8000 && target <= 384000)
   {
      int i;
      unsigned best      = supported[0];
      unsigned best_dist = (target > supported[0]) ?
            (target - supported[0]) : (supported[0] - target);
      for (i = 1; i < 4; i++)
      {
         unsigned dist = (target > supported[i]) ?
               (target - supported[i]) : (supported[i] - target);
         if (dist < best_dist)
         {
            best_dist = dist;
            best      = supported[i];
         }
      }
      return best;
   }

#ifdef GEKKO
   return 32000;
#else
   return 48000;
#endif
}

/* Reads the rate option and updates audio_sample_rate. Returns true if the
 * resolved output rate changed (so the caller can force the Blip_Buffer /
 * equalizer to rebuild and, at runtime, push fresh av_info to the frontend). */
static bool update_sample_rate(void)
{
   struct retro_variable var;
   unsigned old_rate = audio_sample_rate;

   var.key   = "quicknes_audio_samplerate";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if      (0 == strcmp(var.value, "32000")) samplerate_hint = 32000;
      else if (0 == strcmp(var.value, "44100")) samplerate_hint = 44100;
      else if (0 == strcmp(var.value, "48000")) samplerate_hint = 48000;
      else if (0 == strcmp(var.value, "96000")) samplerate_hint = 96000;
      else                                      samplerate_hint = 0; /* auto */
   }

   audio_sample_rate = resolve_samplerate_hint();
   return (audio_sample_rate != old_rate);
}

/* Makes 'buffer' the one the emulator renders sound to. Returns true if it
 * was not already. */
static bool select_buffer(multi_buffer_t *buffer)
{
   if (current_buffer == buffer)
      return false;
   nes_emu_set_sample_rate(emu, (int32_t)audio_sample_rate, buffer);
   current_buffer = buffer;
   return true;
}

static void update_audio_mode(void)
{
   struct retro_variable var;
   bool buffer_changed = false;
   int new_eq_choice   = QUICKNES_EQ_NES;

   /* Resolve the output rate first; everything below renders to it. A rate
    * change must force every set_sample_rate() branch to re-run (the buffer
    * pointer may be unchanged) and the equalizer impulse to rebuild, so we
    * invalidate the cached buffer/eq sentinels. */
   bool rate_changed = update_sample_rate();
   if (rate_changed)
   {
      current_buffer   = NULL;
      cached_eq_choice = -1;
   }

   if (use_silent_buffer)
   {
      select_buffer(&silent_buffer.base);
      return;
   }

   var.key   = "quicknes_audio_nonlinear";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (0 == strcmp(var.value, "nonlinear"))
         buffer_changed = select_buffer(&nes_buffer.base);
      else if (0 == strcmp(var.value, "stereo panning"))
      {
         effects_config_t c;

         buffer_changed = select_buffer(&effects_buffer.base.base);

         c.pan_1             = -19661; /* TO_FIXED(-0.6); no full panning */
         c.pan_2             =  19661; /* TO_FIXED( 0.6) */
         c.delay_variance    =  18;    /* msec */
         c.reverb_delay      =  88;    /* msec */
         c.echo_delay        =  61;    /* msec */
         c.reverb_level      =  6554;  /* TO_FIXED(0.2); adds a bit of "depth" instead of being dry per channel */
         c.echo_level        =  6554;  /* TO_FIXED(0.2) */
         c.effects_enabled   =  1;
         nes_effects_buffer_config(&effects_buffer, &c);
      }
      else
         buffer_changed = select_buffer(&mono_buffer.base);
   }
   else
   {
      /* if the environment callback failed (won't happen), just set the nonlinear buffer */
      buffer_changed = select_buffer(&nes_buffer.base);
   }

   var.key   = "quicknes_audio_eq";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if      (0 == strcmp(var.value, "famicom")) new_eq_choice = QUICKNES_EQ_FAMICOM;
      else if (0 == strcmp(var.value, "tv"))      new_eq_choice = QUICKNES_EQ_TV;
      else if (0 == strcmp(var.value, "flat"))    new_eq_choice = QUICKNES_EQ_FLAT;
      else if (0 == strcmp(var.value, "crisp"))   new_eq_choice = QUICKNES_EQ_CRISP;
      else if (0 == strcmp(var.value, "tinny"))   new_eq_choice = QUICKNES_EQ_TINNY;
      /* "default", "nes", or any unrecognized value falls through to NES. */
   }

   /* set_sample_rate() above re-initialises the underlying Blip_Buffer's
    * impulse response, so any buffer change forces a re-apply regardless of
    * whether the user's EQ choice is the same string as last time. */
   if (buffer_changed || new_eq_choice != cached_eq_choice)
   {
      switch (new_eq_choice)
      {
         case QUICKNES_EQ_FAMICOM: nes_emu_set_equalizer(emu, &nes_emu_famicom_eq); break;
         case QUICKNES_EQ_TV:      nes_emu_set_equalizer(emu, &nes_emu_tv_eq);      break;
         case QUICKNES_EQ_FLAT:    nes_emu_set_equalizer(emu, &nes_emu_flat_eq);    break;
         case QUICKNES_EQ_CRISP:   nes_emu_set_equalizer(emu, &nes_emu_crisp_eq);   break;
         case QUICKNES_EQ_TINNY:   nes_emu_set_equalizer(emu, &nes_emu_tinny_eq);   break;
         default:                  nes_emu_set_equalizer(emu, &nes_emu_nes_eq);     break;
      }
      cached_eq_choice = new_eq_choice;
   }

   /* If the resolved output rate changed at runtime (user toggled the option
    * or the frontend target moved under "Auto"), tell the frontend the new
    * sample_rate so it re-opens its audio path. retro_get_system_av_info now
    * reports audio_sample_rate, so this stays consistent. Suppressed during
    * initial load: there, the frontend reads av_info itself after load_game. */
   if (rate_changed && !audio_first_init)
   {
      struct retro_system_av_info av;
      memset(&av, 0, sizeof(av));
      retro_get_system_av_info(&av);
      environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
   }
   audio_first_init = false;
}

static void check_variables(void)
{
   static const char *const palette_names[NUM_PALETTES_TOTAL] = {
      "default", "asqrealc", "nintendo-vc", "rgb", "yuv-v3",
      "unsaturated-final", "sony-cxa2025as-us", "pal", "bmf-final2",
      "bmf-final3", "smooth-fbx", "composite-direct-fbx",
      "pvm-style-d93-fbx", "ntsc-hardware-fbx", "nes-classic-fbx-fs",
      "nescap", "wavebeam"
   };
   struct retro_variable var;
   bool video_changed = false;
   unsigned i, j;

   var.key   = "quicknes_no_sprite_limit";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "enabled"))
         nes_emu_set_sprite_mode(emu, nes_emu_sprites_enhanced);
      else
         nes_emu_set_sprite_mode(emu, nes_emu_sprites_visible);
   }
#ifdef HAVE_HDPACK
   if (HDNes_NoSpriteLimit())
      nes_emu_set_sprite_mode(emu, nes_emu_sprites_enhanced);
#endif

   var.key = "quicknes_aspect_ratio_par";

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      bool newval = (!strcmp(var.value, "PAR"));
      if (newval != aspect_ratio_par)
      {
         aspect_ratio_par = newval;
         video_changed = true;
      }
   }

   var.key = "quicknes_up_down_allowed";

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      up_down_allowed = (!strcmp(var.value, "enabled")) ? true : false;
   else
      up_down_allowed = false;

#ifndef PSP
   var.key = "quicknes_use_overscan_h";

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      bool newval = (!strcmp(var.value, "enabled"));
      if (newval != use_overscan_h)
      {
         use_overscan_h = newval;
         video_changed = true;
      }
   }

   var.key = "quicknes_use_overscan_v";

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      bool newval = (!strcmp(var.value, "enabled"));
      if (newval != use_overscan_v)
      {
         use_overscan_v = newval;
         video_changed = true;
      }
   }
#endif

   update_audio_mode();

   var.key = "quicknes_palette";
   palette_index = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      for (i = 0; i < NUM_PALETTES_TOTAL; i++)
      {
         if (!strcmp(var.value, palette_names[i]))
         {
            palette_index = (int)i;
            break;
         }
      }
   }
   if (emu && nes_emu_vs_ppu(emu))
      palette_index = VS_PALETTE_INDEX(nes_emu_vs_ppu(emu));
   if (palette_index != last_palette_index)
      set_current_palette();
   check_vs_switches();

   var.key   = "quicknes_contest_time";
   var.value = NULL;
   if (emu && nes_emu_is_contest(emu) && environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      nes_emu_set_contest(emu, atoi(var.value));

   var.key   = "quicknes_zapper_mode";
   var.value = NULL;
   gun_is_pointer = environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
         && !strcmp(var.value, "touchscreen");

   var.key   = "quicknes_zapper_crosshair";
   var.value = NULL;
   gun_has_crosshair = !(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
         && !strcmp(var.value, "disabled"));

   var.key = "quicknes_turbo_enable";
   for (i = 0; i < MAX_PLAYERS; i++)
      turbo_enabled[i] = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "player 1"))
         turbo_enabled[0] = 1;
      else if (!strcmp(var.value, "player 2"))
         turbo_enabled[1] = 1;
      else if (!strcmp(var.value, "both"))
      {
         for (i = 0; i < MAX_PLAYERS; i++)
            turbo_enabled[i] = 1;
      }
   }

   var.key = "quicknes_turbo_pulse_width";
   turbo_pulse_width = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      turbo_pulse_width = (unsigned)atoi(var.value);

   /* This is also a good place to reset the turbo
    * counter/state arrays... */
   for (i = 0; i < MAX_PLAYERS; i++)
   {
      for (j = 0; j < NUM_TURBO_BUTTONS; j++)
      {
         turbo_counter[i][j] = 0;
         turbo_state[i][j] = 1;
         /* 'state' starts at 1 -> turbo engaged as soon as button is pressed */
      }
   }

   if (video_changed)
   {
      struct retro_system_av_info info;
      retro_get_system_av_info(&info);
      environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info);
   }
}


typedef struct
{
   unsigned retro;
   unsigned nes;
} keymap;

static const keymap bindmap[] = {
   { RETRO_DEVICE_ID_JOYPAD_A, JOY_A },
   { RETRO_DEVICE_ID_JOYPAD_B, JOY_B },
   { RETRO_DEVICE_ID_JOYPAD_SELECT, JOY_SELECT },
   { RETRO_DEVICE_ID_JOYPAD_START, JOY_START },
   { RETRO_DEVICE_ID_JOYPAD_UP, JOY_UP },
   { RETRO_DEVICE_ID_JOYPAD_DOWN, JOY_DOWN },
   { RETRO_DEVICE_ID_JOYPAD_LEFT, JOY_LEFT },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT, JOY_RIGHT }
};

static const keymap turbomap[] = {
   { RETRO_DEVICE_ID_JOYPAD_X, JOY_A },
   { RETRO_DEVICE_ID_JOYPAD_Y, JOY_B }
};

/* What is pressed besides the sticks of a Vs. System. A slot gives a pulse for
 * each coin, however long the button is held. */
static int vs_buttons(unsigned half)
{
   enum { pulse = 3 }; /* frames */
   static const uint8_t slots[2] = { nes_vs_coin_1, nes_vs_coin_2 };
   int pressed = 0;
   unsigned slot;

   for (slot = 0; slot < 2; slot++)
   {
      const unsigned p = half * 2 + slot;
      if (!input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2))
         vs_coin_frames[p] = 0;
      else if (vs_coin_frames[p] <= pulse)
         vs_coin_frames[p]++;
      if (vs_coin_frames[p] && vs_coin_frames[p] <= pulse)
         pressed |= slots[slot];
   }
   if (input_state_cb(half * 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2))
      pressed |= nes_vs_service;
   return pressed;
}

/* The pen of a drawing tablet is a mouse or a finger on the screen. */
static void update_pen(void)
{
   const int left   = use_overscan_h ? 0 : 8;
   const int top    = use_overscan_v ? 0 : 8;
   const int width  = nes_emu_image_width  - left * 2;
   const int height = nes_emu_image_height - top  * 2;
   const int x = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X) + 0x8000;
   const int y = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y) + 0x8000;
   nes_emu_set_pen(emu, left + x * width / 0x10000, top + y * height / 0x10000,
         input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED) != 0);
}

/* The digits of a barcode are typed, then sent with return. */
static char barcode[13 + 1];

static void RETRO_CALLCONV keyboard_cb(bool down, unsigned key, uint32_t character, uint16_t modifiers)
{
   size_t const length = strlen(barcode);
   int digit = -1;
   (void)character;
   (void)modifiers;

   if (!down || !emu || !nes_emu_cart(emu) || !nes_emu_has_barcodes(emu))
      return;

   if (key >= RETROK_0 && key <= RETROK_9)
      digit = (int)(key - RETROK_0);
   else if (key >= RETROK_KP0 && key <= RETROK_KP9)
      digit = (int)(key - RETROK_KP0);

   if (digit >= 0 && length < sizeof(barcode) - 1)
   {
      barcode[length]     = (char)('0' + digit);
      barcode[length + 1] = '\0';
      show_message(barcode);
   }
   else if (key == RETROK_BACKSPACE && length)
   {
      barcode[length - 1] = '\0';
      show_message(length > 1 ? barcode : "-");
   }
   else if ((key == RETROK_RETURN || key == RETROK_KP_ENTER) && length)
   {
      show_message(nes_emu_scan_barcode(emu, barcode) ? "Barcode scanned" : "Not a barcode: 7, 8, 12 or 13 digits");
      barcode[0] = '\0';
   }
}

static void update_input(int pads[MAX_PLAYERS])
{
   unsigned p;
   bool palette_prev = false;
   bool palette_next = false;
   const unsigned players = emu->second ? MAX_PLAYERS : PORT_COUNT;

   memset(pads, 0, MAX_PLAYERS * sizeof(*pads));
   input_poll_cb();

   for (p = 0; p < players; p++)
   {
      unsigned bind;
      bool turbo_btn[2] = { false, false };

      if (libretro_supports_bitmasks)
      {
         int16_t ret = input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK);
         for (bind = 0; bind < sizeof(bindmap) / sizeof(bindmap[0]); bind++)
            if (ret & (1 << bindmap[bind].retro))
               pads[p] |= bindmap[bind].nes;
         turbo_btn[0] = (ret & (1 << RETRO_DEVICE_ID_JOYPAD_X)) != 0;
         turbo_btn[1] = (ret & (1 << RETRO_DEVICE_ID_JOYPAD_Y)) != 0;

         if (libretro_supports_set_variable && (p == 0))
         {
            palette_prev = (ret & (1 << RETRO_DEVICE_ID_JOYPAD_L)) != 0;
            palette_next = (ret & (1 << RETRO_DEVICE_ID_JOYPAD_R)) != 0;
         }
      }
      else
      {
         for (bind = 0; bind < sizeof(bindmap) / sizeof(bindmap[0]); bind++)
            pads[p] |= input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, bindmap[bind].retro) ? bindmap[bind].nes : 0;
         if (turbo_enabled[p])
         {
            turbo_btn[0] = input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X) != 0;
            turbo_btn[1] = input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y) != 0;
         }

         if (libretro_supports_set_variable && (p == 0))
         {
            palette_prev = input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L) != 0;
            palette_next = input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R) != 0;
         }
      }

      /* Handle turbo buttons */
      if (turbo_enabled[p])
      {
         unsigned i;
         for (i = 0; i < NUM_TURBO_BUTTONS; i++)
         {
            if (turbo_btn[i])
            {
               if (turbo_state[p][i] == 1)
                  pads[p] |= turbomap[i].nes;

               turbo_counter[p][i] += 1;
               if (turbo_counter[p][i] >= turbo_pulse_width)
               {
                  turbo_state[p][i] = !turbo_state[p][i];
                  turbo_counter[p][i] = 0;
               }
            }
            else
            {
               turbo_state[p][i]   = 1;
               turbo_counter[p][i] = 0;
            }
         }
      }

      /* Prevent opposing directions, if required */
      if (!up_down_allowed)
      {
         if ((pads[p] & JOY_UP) && (pads[p] & JOY_DOWN))
            pads[p] &= ~(JOY_UP | JOY_DOWN);

         if ((pads[p] & JOY_LEFT) && (pads[p] & JOY_RIGHT))
            pads[p] &= ~(JOY_LEFT | JOY_RIGHT);
      }
   }

   if (nes_emu_has_tablet(emu))
      update_pen();
   if (emu->emu.gun_port)
      update_gun(&pads[0]);

   if (nes_emu_vs_ppu(emu))
   {
      const int pressed = vs_buttons(0);
      nes_emu_set_vs(emu, vs_switches, pressed, emu->second ? vs_buttons(1) : 0);
      nes_emu_set_second_pads(emu, pads[2], pads[3]);
      return; /* with its own palette */
   }

   /* Handle internal palette switching */
   if (palette_prev || palette_next)
   {
      if (palette_switch_counter == 0)
      {
         int new_palette_index = palette_index;

         if (palette_prev)
         {
            if (new_palette_index > 0)
               new_palette_index--;
            else
               new_palette_index = NUM_PALETTES_TOTAL - 1;
         }
         else /* palette_next */
         {
            if (new_palette_index < NUM_PALETTES_TOTAL - 1)
               new_palette_index++;
            else
               new_palette_index = 0;
         }

         palette_switch_set_index(new_palette_index);
      }

      palette_switch_counter++;
      if (palette_switch_counter >= PALETTE_SWITCH_PERIOD)
         palette_switch_counter = 0;
   }
   else
      palette_switch_counter = 0;
}


/* The image handed to the frontend. Only the part of it that is shown gets
 * filled in. */
#ifdef HAVE_SECOND_SCREEN
static uint16_t video_out[nes_emu_image_width * nes_emu_image_height];

/* The 256-entry retro_palette only needs to be rebuilt when either
 * (a) the user picked a different palette (changes current_nes_colors,
 * which we track via palette_index), or (b) the game wrote to PPU
 * palette RAM (changes frame.palette[]). Most frames neither happens,
 * so cache and compare to skip ~256 RGB->RGB565 conversions per frame. */
typedef struct
{
   uint16_t colors[256];
   short    from[nes_emu_max_palette_size];
   int      index;
   bool     initialized;
} palette_cache_t;
static palette_cache_t palette_caches[2]; /* of each screen */

/* Converts the part of a frame that is shown. 'pitch' is in pixels. */
static INLINE void convert_frame(const nes_emu_frame_t *frame, palette_cache_t *cache,
      uint16_t *out, unsigned pitch)
{
   const unsigned left    = use_overscan_h ? 0 : 8;
   const unsigned top     = use_overscan_v ? 0 : 8;
   const unsigned width   = nes_emu_image_width  - left * 2;
   const unsigned height  = nes_emu_image_height - top  * 2;
   const uint8_t *in      = frame->pixels + frame->pitch * (ptrdiff_t)top + left;
   const uint16_t *const pal = cache->colors;
   unsigned y;

   if ( !cache->initialized
        || palette_index != cache->index
        || memcmp(cache->from, frame->palette, sizeof(cache->from)) != 0 )
   {
      unsigned i;
      for (i = 0; i < 256; i++)
      {
         const nes_emu_rgb_t *rgb = frame_color(frame->palette[i]);
#if defined(ABGR1555)
         cache->colors[i] = (uint16_t)(((rgb->blue & 0xf8) << 7) | ((rgb->green & 0xf8) << 2) | ((rgb->red & 0xf8) >> 3));
#else
         cache->colors[i] = (uint16_t)(((rgb->red & 0xf8) << 8) | ((rgb->green & 0xfc) << 3) | ((rgb->blue & 0xf8) >> 3));
#endif
      }
      memcpy(cache->from, frame->palette, sizeof(cache->from));
      cache->index       = palette_index;
      cache->initialized = true;
   }

   /* width is 256 or 240, so rows convert in whole groups of eight */
   for (y = height; y; y--)
   {
      unsigned x;
      for (x = 0; x < width; x += 8)
      {
         uint16_t p0 = pal[in[x    ]];
         uint16_t p1 = pal[in[x + 1]];
         uint16_t p2 = pal[in[x + 2]];
         uint16_t p3 = pal[in[x + 3]];
         uint16_t p4 = pal[in[x + 4]];
         uint16_t p5 = pal[in[x + 5]];
         uint16_t p6 = pal[in[x + 6]];
         uint16_t p7 = pal[in[x + 7]];
         out[x    ] = p0;
         out[x + 1] = p1;
         out[x + 2] = p2;
         out[x + 3] = p3;
         out[x + 4] = p4;
         out[x + 5] = p5;
         out[x + 6] = p6;
         out[x + 7] = p7;
      }
      in  += frame->pitch;
      out += pitch;
   }
}

/* Lines of a VT369 that can have more colors than a frame */
static void convert_rgb_lines(const nes_vt369_t *chip, uint16_t *out, unsigned pitch)
{
   const unsigned left  = use_overscan_h ? 0 : 8;
   const unsigned top   = use_overscan_v ? 0 : 8;
   const unsigned width = nes_emu_image_width - left * 2;
   unsigned y, x;
   for (y = top; y < nes_emu_image_height - top; y++, out += pitch)
   {
      const uint16_t *const in = chip->rgb[y] + left;
      if (!chip->has_rgb[y])
         continue;
      for (x = 0; x < width; x++)
      {
         const unsigned n = in[x];
#if defined(ABGR1555)
         out[x] = (uint16_t)((n >> 10) | (n & 0x3e0) | (n & 0x1f) << 10);
#else
         out[x] = (uint16_t)((n & 0x7fe0) << 1 | (n >> 4 & 0x20) | (n & 0x1f));
#endif
      }
   }
}

static void video_present(const nes_emu_frame_t *frame)
{
   const unsigned left    = use_overscan_h ? 0 : 8;
   const unsigned top     = use_overscan_v ? 0 : 8;
   const unsigned width   = nes_emu_image_width  - left * 2;
   const unsigned height  = nes_emu_image_height - top  * 2;
   uint16_t *const first  = video_out + nes_emu_image_width * top + left;

   if (dual_out)
   {
      convert_frame(frame, &palette_caches[0], dual_out, width * 2);
      convert_frame(nes_emu_second_frame(emu), &palette_caches[1], dual_out + width, width * 2);
      video_cb(dual_out, width * 2, height, width * 2 * sizeof(uint16_t));
      return;
   }

   convert_frame(frame, &palette_caches[0], first, nes_emu_image_width);
   if (emu->emu.vt.late)
      convert_rgb_lines(emu->emu.vt.late, first, nes_emu_image_width);

   if (emu->emu.gun_port && gun_has_crosshair)
      draw_crosshair(first, nes_emu_image_width * sizeof(uint16_t), sizeof(uint16_t), 1);

   video_cb(first, width, height, nes_emu_image_width * sizeof(uint16_t));
}
#endif

#ifdef PSP
static void video_present(const nes_emu_frame_t *frame)
{
   static uint16_t     __attribute__((aligned(16))) retro_palette[256];
   static unsigned int __attribute__((aligned(16))) d_list[128];
   void* const texture_vram_p =
      (void*)(0x44200000 - (nes_emu_image_width * nes_emu_image_height)); /* max VRAM address - frame size */
   unsigned i;

   sceGuSync(0, 0);

   for (i = 0; i < 256; i++)
   {
      const nes_emu_rgb_t *rgb = frame_color(frame->palette[i]);
      retro_palette[i] = ((rgb->blue & 0xf8) << 8) | ((rgb->green & 0xfc) << 3) | ((rgb->red & 0xf8) >> 3);
   }

   sceKernelDcacheWritebackRange(retro_palette, sizeof(retro_palette));
   sceKernelDcacheWritebackRange(frame->pixels, nes_emu_image_width * nes_emu_image_height);

   sceGuStart(GU_DIRECT, d_list);

   /* sceGuCopyImage doesnt seem to work correctly with GU_PSM_T8
    * so we use GU_PSM_4444 ( 2 Bytes per pixel ) instead
    * with half the values for pitch / width / x offset
    */

   sceGuCopyImage(GU_PSM_4444,
      (use_overscan ? 0 : 4) + ((u32)frame->pixels & 0xF) / 2,
      (use_overscan ? 0 : 4),
      nes_emu_image_width / 2 - (use_overscan ? 0 : 8),
      nes_emu_image_height - (use_overscan ? 0 : 16),
      nes_emu_image_width / 2, (void*)((u32)frame->pixels & ~0xF), 0, 0,
      nes_emu_image_width / 2, texture_vram_p);

   sceGuTexSync();
   sceGuTexImage(0, 256, 256, 256, texture_vram_p);
   sceGuTexMode(GU_PSM_T8, 0, 0, GU_FALSE);
   sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
   sceGuDisable(GU_BLEND);
   sceGuClutMode(GU_PSM_5650, 0, 0xFF, 0);
   sceGuClutLoad(32, retro_palette);

   sceGuFinish();

   video_cb(texture_vram_p,
      nes_emu_image_width - (use_overscan ? 0 : 16),
      nes_emu_image_height - (use_overscan ? 0 : 16),
      256);
}
#endif

#if defined(RENDER_GSKIT_PS2) && !defined(PSP)
static void video_present(const nes_emu_frame_t *frame)
{
   static __attribute__((aligned(16))) uint16_t retro_palette[256];
   RETRO_HW_RENDER_INTEFACE_GSKIT_PS2 *ps2 = NULL;
   uint32_t *buf = (uint32_t *)RETRO_HW_FRAME_BUFFER_VALID;
   unsigned i;

   if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void **)&ps2) || !ps2) {
      printf("Failed to get HW rendering interface!\n");
      return;
   }

   if (ps2->interface_version != RETRO_HW_RENDER_INTERFACE_GSKIT_PS2_VERSION) {
      printf("HW render interface mismatch, expected %u, got %u!\n",
               RETRO_HW_RENDER_INTERFACE_GSKIT_PS2_VERSION, ps2->interface_version);
      return;
   }

   for (i = 0; i < 256; i++) {
      const nes_emu_rgb_t *rgb = frame_color(frame->palette[i]);
      int dest_index = i;
      int modi = i & 63;
      if ((modi >= 8 && modi < 16) || (modi >= 40 && modi < 48)) {
         dest_index += 8;
      } else if ((modi >= 16 && modi < 24) || (modi >= 48 && modi < 56)) {
         dest_index -= 8;
      }

      retro_palette[dest_index] = (rgb->blue << 16) | (rgb->green << 8) | rgb->red;
   }

   ps2->coreTexture->Width = VIDEO_BUFFER_WIDTH;
   ps2->coreTexture->Height = VIDEO_BUFFER_HEIGHT;
   ps2->coreTexture->PSM = GS_PSM_T8;
   ps2->coreTexture->ClutPSM = GS_PSM_CT32;
   ps2->coreTexture->Filter = GS_FILTER_LINEAR;
   ps2->coreTexture->Clut = (u32*)retro_palette;
   ps2->padding.top    = 8.0f;
   ps2->padding.left   = 8.0f;
   ps2->padding.bottom = 8.0f;
   ps2->padding.right  = 8.0f;

   ps2->coreTexture->Mem = (u32*)frame->pixels;

   video_cb(buf,
         VIDEO_BUFFER_WIDTH,
         VIDEO_BUFFER_HEIGHT,
         VIDEO_BUFFER_WIDTH * sizeof(uint16_t));
}
#endif

void retro_run(void)
{
   bool updated = false;
   int  pads[MAX_PLAYERS];
   bool audio_disabled = false;
   bool video_disabled = false;
   bool hard_disable_audio = false;
   int flags;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
      check_variables();

   if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &flags))
   {
      video_disabled     = !(flags & 1);
      audio_disabled     = !(flags & 2);
      hard_disable_audio = !!(flags & 8);
   }

   if (hard_disable_audio != use_silent_buffer)
   {
      use_silent_buffer = hard_disable_audio;
      update_audio_mode();
   }

   if (!flash_loaded)
   {
      flash_loaded = true;
      nes_emu_flash_loaded(emu);
   }

   update_input(pads);

   /* a light gun sees what is drawn, shown or not */
   if (!video_disabled || emu->emu.gun_port)
   {
      nes_emu_emulate_frame(emu, pads[0], pads[1]);
#ifdef HAVE_HDPACK
      if (hdnes_active)
      {
         HDNes_FrameEnd(&emu->emu);
         if (!video_disabled)
            hd_pack_present();
      }
      else
#endif
      if (!video_disabled)
         video_present(&emu->frame);
   }
   else
   {
      nes_emu_emulate_skip_frame(emu, pads[0], pads[1]);
#ifdef HAVE_HDPACK
      HDNes_FrameEnd(&emu->emu);
#endif
   }

#ifdef HAVE_HDPACK
   /* the pack's voices move on with what is mixed */
   if (!audio_disabled || HDNes_HasAudio())
#else
   if (!audio_disabled)
#endif
   {
      /* The sound buffer writes interleaved stereo frames straight into the
       * block handed to the frontend. Sized for the highest supported
       * output rate (96 kHz): a frame at 96 kHz is ~1600 sample frames,
       * plus headroom for frame-time jitter. A mono buffer may fill all
       * 4096 frames; a stereo one produces at most 4096 samples. */
      int16_t out_samples[8192];
      int32_t max_frames = 4096 / emu->sound_buf->samples_per_frame;
      int32_t frames     = nes_emu_read_frames(emu, out_samples, max_frames);
#ifdef HAVE_HDPACK
      if (HDNes_HasAudio())
         HDNes_MixAudio(out_samples, (size_t)frames, audio_sample_rate);
      if (!audio_disabled)
#endif
         audio_batch_cb(out_samples, (size_t)frames);
   }
   else
      nes_emu_read_samples(emu, NULL, 4096);
}

/* What the buttons do for the game that's loaded, with those of the light gun
 * when there is one */
static void set_input_descriptors(void)
{
   static const struct retro_input_descriptor desc[] = {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },

      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },

      { 0, 0, 0, 0, NULL }
   };

   static const struct retro_input_descriptor desc_ps[] = { /* ps: palette switch */
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      "Prev. Color Palette" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      "Next Color Palette" },

      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },

      { 0, 0, 0, 0, NULL }
   };
   static const struct retro_input_descriptor desc_vs[] = { /* Vs. System */
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "Insert Coin 1" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     "Service Button" },

      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Turbo B" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Turbo A" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "Insert Coin 2" },

      { 0, 0, 0, 0, NULL }
   };
   static const struct retro_input_descriptor desc_gun[] = {
      { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER, "Zapper Trigger" },
      { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_RELOAD,  "Zapper Shot Off-Screen" },
      { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SELECT,  "Select" },
      { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_START,   "Start" }
   };
   enum { gun_count = sizeof(desc_gun) / sizeof(desc_gun[0]) };
   enum { dual_count = sizeof(desc_vs) / sizeof(desc_vs[0]) - 1 };
   static struct retro_input_descriptor all[sizeof(desc_vs) / sizeof(desc_vs[0]) + gun_count * PORT_COUNT + dual_count];
   const struct retro_input_descriptor *in =
         nes_emu_vs_ppu(emu) ? desc_vs : libretro_supports_set_variable ? desc_ps : desc;
   unsigned count = 0;
   unsigned p, i;

   for (; in->description; in++)
      all[count++] = *in;
   if (emu->emu.gun_port)
      for (p = 0; p < PORT_COUNT; p++)
         for (i = 0; i < gun_count; i++)
         {
            all[count]        = desc_gun[i];
            all[count++].port = p;
         }
   if (emu->second)
      for (i = 0; i < dual_count; i++) /* the same for the other two players */
      {
         all[count]         = desc_vs[i];
         all[count++].port += 2;
      }
   memset(&all[count], 0, sizeof(all[count]));
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, all);
}

/* Headers mostly don't say what console a game is for, but names do. */
static bool is_named_pal(const struct retro_game_info *info,
      const struct retro_game_info_ext *info_ext)
{
   static const char *const marks[] = {
      "(E)", "(Europe)", "(PAL)", "(F)", "(France)", "(G)", "(Germany)", "(I)", "(Italy)",
      "(S)", "(Spain)", "(Sw)", "(Sweden)", "(A)", "(Australia)"
   };
   const char *name = NULL;
   size_t i;

   if (info_ext && info_ext->name)
      name = info_ext->name;
   else if (info && info->path)
   {
      /* without folders, which are often named after regions */
      const char *p = name = info->path;
      for (; *p; p++)
         if (*p == '/' || *p == '\\')
            name = p + 1;
   }
   for (i = 0; name && i < sizeof(marks) / sizeof(marks[0]); i++)
      if (strstr(name, marks[i]))
         return true;
   return false;
}

static void set_region(const struct retro_game_info *info,
      const struct retro_game_info_ext *info_ext)
{
   struct retro_variable var;
   int region = -1;

   var.key   = "quicknes_region";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "ntsc"))
         region = nes_region_ntsc;
      else if (!strcmp(var.value, "pal"))
         region = nes_region_pal;
      else if (!strcmp(var.value, "dendy"))
         region = nes_region_dendy;
   }
   nes_emu_set_region(emu, region, is_named_pal(info, info_ext) ? nes_region_pal : nes_region_ntsc);
}

bool retro_load_game(const struct retro_game_info *info)
{
   const struct retro_game_info_ext *info_ext = NULL;
   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_RGB565;
   struct retro_memory_descriptor descs[2];
   struct retro_memory_map retromap;
   const void *rom_data = NULL;
   size_t rom_size      = 0;
   int rom_borrowed     = 0;
   nes_err_t load_error;
#ifdef HAVE_HDPACK
   bool hd_pack         = false;
   uint8_t *hd_rom      = NULL; /* the ROM as patched by the pack */
#endif

   /* Guard against a frontend that calls retro_load_game without a matching
    * retro_unload_game. The spec disallows it but well-behaved cores are
    * defensive about it anyway. */
   close_game();

   if (info)
   {
      rom_data = info->data;
      rom_size = info->size;
   }

   /* A ROM image that the frontend keeps alive for us is read in place */
   if (!environ_cb(RETRO_ENVIRONMENT_GET_GAME_INFO_EXT, &info_ext))
      info_ext = NULL;
   if (info_ext && info_ext->persistent_data && info_ext->data)
   {
      rom_data     = info_ext->data;
      rom_size     = info_ext->size;
      rom_borrowed = 1;
   }

   if (!rom_data)
      return false;

#ifdef HAVE_HDPACK
   if (hd_pack_find(info, info_ext))
   {
      fmt     = RETRO_PIXEL_FORMAT_XRGB8888;
      hd_pack = environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt);
      if (hd_pack)
      {
         size_t size = 0;
         if (HDNes_PatchRom((const uint8_t*)rom_data, rom_size, &hd_rom, &size))
         {
            rom_data     = hd_rom;
            rom_size     = size;
            rom_borrowed = 0;
         }
      }
      else
      {
         hd_pack_log("the frontend has no XRGB8888 output");
         HDNes_Unload();
         fmt = RETRO_PIXEL_FORMAT_RGB565;
      }
   }
   if (!hd_pack)
#endif
   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
      return false;

   if (!sound_buffers_ready)
      sound_buffers_init();

   emu = &emu_storage;
   nes_emu_init(emu);
   cached_eq_choice = -1;
   check_variables();

   update_audio_mode(); /* calls set_sample_rate and set_equalizer */
   nes_emu_set_palette_range(emu, 0, 256);

#ifdef PSP
   /* TODO: fix overscan setting for PSP */
   use_overscan = false;
   nes_emu_set_pixels(emu, video_buffer + (8 * nes_emu_image_width), nes_emu_image_width);
#else
   nes_emu_set_pixels(emu, video_buffer, VIDEO_BUFFER_WIDTH);
#endif

   memset(descs, 0, sizeof(descs));

   descs[0].ptr    = nes_emu_low_mem(emu);   /* System RAM */
   descs[0].start  = 0x00000000;
   descs[0].len    = nes_emu_low_mem_size;
   descs[0].select = 0;

   descs[1].ptr    = nes_emu_high_mem(emu);  /* WRAM */
   descs[1].start  = 0x00006000;
   descs[1].len    = nes_emu_high_mem_size;
   descs[1].select = 0;

   retromap.descriptors       = descs;
   retromap.num_descriptors   = sizeof(descs) / sizeof(*descs);

   environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &retromap);

#ifdef HAVE_HDPACK
   /* Packs are made with an emulator that clears video RAM, and know tiles by
    * what is in it. */
   if (hd_pack)
      emu->emu.ppu.vram_fill = 0;
#endif

   set_region(info, info_ext);
   load_error = nes_emu_load_ines(emu, rom_data, rom_size, rom_borrowed);
#ifdef HAVE_HDPACK
   free(hd_rom);
#endif
   if (load_error)
   {
      close_game();
      return false;
   }

   barcode[0] = '\0';
   if (nes_emu_has_barcodes(emu))
   {
      struct retro_keyboard_callback keyboard;
      keyboard.callback = keyboard_cb;
      environ_cb(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &keyboard);
   }

   memset(vs_coin_frames, 0, sizeof(vs_coin_frames));
   show_vs_options(nes_emu_vs_ppu(emu) != nes_vs_none);
   show_contest_option(nes_emu_is_contest(emu));
   if (nes_emu_vs_ppu(emu) || nes_emu_is_contest(emu))
      check_variables();
   plug_gun(); /* or not */

#ifdef HAVE_SECOND_SCREEN
#ifdef HAVE_HDPACK
   if (nes_emu_second_frame(emu) && !hd_pack) /* a pack draws the first alone */
#else
   if (nes_emu_second_frame(emu))
#endif
   {
      dual_out = (uint16_t*)malloc(nes_emu_image_width * 2 * nes_emu_image_height * sizeof(*dual_out));
      if (!dual_out)
      {
         close_game();
         return false;
      }
   }
#endif

   /* The serialized size is determined by the loaded cart (mapper state
    * size varies per mapper), so it is measured once here. */
   state_size = nes_emu_save_state(emu, NULL, 0);
#ifdef HAVE_HDPACK
   if (hd_pack)
   {
      hd_pack_start();
      if (hdnes_active)
      {
         state_size += HD_STATE_SIZE;
         check_variables(); /* the pack can lift the sprite limit */
      }
      else
      {
         fmt = RETRO_PIXEL_FORMAT_RGB565;
         if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
         {
            close_game();
            return false;
         }
      }
   }
#endif
   flash_loaded = false;
   return true;
}

void retro_unload_game(void)
{
   close_game();
}

unsigned retro_get_region(void)
{
   return (emu && nes_emu_region(emu) != nes_region_ntsc) ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t num)
{
   (void)type;
   (void)info;
   (void)num;
   return false;
}

size_t retro_serialize_size(void)
{
   return state_size;
}

bool retro_serialize(void *data, size_t size)
{
   /* The state is written straight into the frontend's block. A state can
    * come out shorter than the size reported at load; the rest of the block
    * is then cleared so that equal states give equal blocks. */
   size_t written;
#ifdef HAVE_HDPACK
   if (hdnes_active)
   {
      if (size < state_size)
         return false;
      hd_pack_save_state((uint8_t*)data + state_size - HD_STATE_SIZE);
      memset((uint8_t*)data + state_size, 0, size - state_size);
      size = state_size - HD_STATE_SIZE;
   }
#endif
   written = emu ? nes_emu_save_state(emu, data, size) : 0;
   if (!written)
      return false;
   memset((uint8_t*)data + written, 0, size - written);
   /* Always snapshot audio buffer state. The snapshot is stored in
    * process-local memory inside each Blip_Buffer (and friends), not in
    * `data`, so within-session save->load round-trips preserve audio
    * exactly. Cross-session loads (close emulator, reopen, load file)
    * still fall back to the fade-in path because the snapshot doesn't
    * persist in the user buffer -- restore is gated by an extra_valid
    * sentinel that is false on a freshly initialized Blip_Buffer, so it
    * becomes a no-op and the existing clear-and-fade path kicks in. */
   nes_emu_save_audio_buffer_state(emu);
   return true;
}

bool retro_unserialize(const void *data, size_t size)
{
   bool okay;
   if (!emu)
      return false;
   /* The state is read in place from the frontend's block */
   okay = !nes_emu_load_state(emu, data, size);
#ifdef HAVE_HDPACK
   if (okay && hdnes_active && size >= state_size)
      hd_pack_load_state((const uint8_t*)data + state_size - HD_STATE_SIZE);
#endif
   nes_emu_restore_audio_buffer_state(emu);
   return okay;
}

void *retro_get_memory_data(unsigned id)
{
   if (!emu)
      return NULL;
   switch (id)
   {
      case RETRO_MEMORY_SAVE_RAM:
         if (nes_emu_flash(emu))
            return nes_emu_flash(emu);
         if (nes_emu_saved_chr_size(emu))
            return nes_emu_saved_chr(emu);
         if (nes_emu_has_battery_ram(emu) || nes_emu_eeprom_size(emu))
             return nes_emu_high_mem(emu);
         break;
      case RETRO_MEMORY_SYSTEM_RAM:
         return nes_emu_low_mem(emu);
      default:
         break;
   }

   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   if (!emu)
      return 0;
   switch (id)
   {
      case RETRO_MEMORY_SAVE_RAM:
         if (nes_emu_flash(emu))
            return nes_emu_flash_size(emu);
         if (nes_emu_saved_chr_size(emu))
            return nes_emu_saved_chr_size(emu);
         if (nes_emu_eeprom_size(emu)) /* whether or not the header has the battery bit */
            return nes_emu_eeprom_size(emu);
         if (nes_emu_has_battery_ram(emu))
            return nes_emu_battery_ram_size(emu);
         break;
      case RETRO_MEMORY_SYSTEM_RAM:
         return nes_emu_low_mem_size;
      default:
         break;
   }

   return 0;
}

void retro_cheat_reset(void)
{
   if (emu)
      nes_core_clear_cheats(&emu->emu);
}

/* Reads 'digits' hexadecimal digits; returns -1 if there are fewer. */
static int cheat_hex(const char *s, int digits)
{
   int value = 0;
   while (digits--)
   {
      int c = *s++;
      if (c >= '0' && c <= '9')
         c -= '0';
      else if (c >= 'a' && c <= 'f')
         c -= 'a' - 10;
      else if (c >= 'A' && c <= 'F')
         c -= 'A' - 10;
      else
         return -1;
      value = value << 4 | c;
   }
   return value;
}

/* One code: Game Genie (6 or 8 letters), AAAA:VV or AAAA?CC:VV */
static bool cheat_decode(const char *code, size_t len, nes_cheat_t *cheat)
{
   int addr, value;
   int compare = -1;

   if (len == 7 && code[4] == ':')
      value = cheat_hex(code + 5, 2);
   else if (len == 10 && code[4] == '?' && code[7] == ':')
   {
      if ((compare = cheat_hex(code + 5, 2)) < 0)
         return false;
      value = cheat_hex(code + 8, 2);
   }
   else
   {
      game_genie_patch_t patch;
      char letters[9];
      if (len >= sizeof(letters))
         return false;
      memcpy(letters, code, len);
      letters[len] = '\0';
      if (game_genie_patch_decode(&patch, letters))
         return false;
      cheat->addr    = (uint16_t)patch.addr;
      cheat->value   = (uint8_t)patch.change_to;
      cheat->compare = (int16_t)patch.compare_with;
      return true;
   }

   addr = cheat_hex(code, 4);
   if (addr < 0 || value < 0)
      return false;
   cheat->addr    = (uint16_t)addr;
   cheat->value   = (uint8_t)value;
   cheat->compare = (int16_t)compare;
   return true;
}

void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
   static const char separators[] = "+,;._ \t\r\n";

   if (!emu)
      return;

   nes_core_remove_cheats(&emu->emu, index);
   if (!enabled || !code)
      return;

   while (*(code += strspn(code, separators)))
   {
      nes_cheat_t cheat;
      size_t len = strcspn(code, separators);
      cheat.id   = index;
      if (cheat_decode(code, len, &cheat))
         nes_core_add_cheat(&emu->emu, &cheat);
      code += len;
   }
}
