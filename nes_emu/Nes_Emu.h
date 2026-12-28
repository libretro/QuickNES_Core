/* NES video game console emulator with snapshot support */

/* Nes_Emu 0.7.0 */

#ifndef NES_EMU_H
#define NES_EMU_H

#include "blargg_common.h"
#include "Multi_Buffer.h"
#include "Nes_Cart.h"
#include "Nes_Core.h"

/* Size and depth of graphics buffer required for rendering. Note that this
is larger than the actual image, with a temporary area around the edge
that gets filled with junk. */
enum { nes_emu_buffer_width = nes_ppu_buffer_width };
enum { nes_emu_bits_per_pixel = 8 };

/* Size of image generated in graphics buffer */
enum { nes_emu_image_width  = 256 };
enum { nes_emu_image_height = 240 };

/* Maximum size of palette that can be generated */
enum { nes_emu_max_palette_size = 256 };

/* Number of frames generated per second */
enum { nes_emu_frame_rate = 60 };

/* Size of fixed NES color table (including the 8 color emphasis modes) */
enum { nes_emu_color_table_size = 8 * 64 };

/* Host palette entries are used in blocks of this many */
enum { nes_emu_palette_alignment = 64 };

/* Built-in 2K memory and optional 8K memory */
enum { nes_emu_low_mem_size = 0x800 };
enum { nes_emu_high_mem_size = 0x2000 };

enum { nes_emu_frame_left = 8 };

/* Hide/show/enhance sprites. Sprite mode does not affect emulation accuracy. */
enum
{
	nes_emu_sprites_hidden = 0,
	nes_emu_sprites_visible = 8,  /* limit of 8 sprites per scanline as on NES (default) */
	nes_emu_sprites_enhanced = 64 /* unlimited sprites per scanline (no flickering) */
};

/* Result of current frame */
typedef struct nes_emu_frame
{
	unsigned char* pixels;  /* pointer to top-left pixel of image */
	ptrdiff_t pitch;        /* number of bytes to get to next row of image */
	
	int joypad_read_count;  /* number of times joypads were strobed (read) */
	int burst_phase;        /* NTSC burst phase for frame (0, 1, or 2) */
	
	int sample_count;       /* number of samples (always a multiple of chan_count) */
	int chan_count;         /* 1: mono, 2: stereo */
	
	int top;                /* top-left position of image in graphics buffer */
	
	int palette_begin;      /* first host palette entry, as set by set_palette_range() */
	int palette_size;       /* number of entries used for current frame */
	short palette [nes_emu_max_palette_size]; /* [palette_begin to palette_begin+palette_size-1] */
} nes_emu_frame_t;

/* Frequency equalizer parameters */
typedef struct nes_emu_equalizer
{
	int treble;   /* 5 = extra-crisp, -200 = muffled (integer dB) */
	int32_t bass; /* 0 = deep, 20000 = tinny */
} nes_emu_equalizer_t;

/* Equalizer presets */
extern nes_emu_equalizer_t const nes_emu_nes_eq;     /* NES */
extern nes_emu_equalizer_t const nes_emu_famicom_eq; /* Famicom */
extern nes_emu_equalizer_t const nes_emu_tv_eq;      /* TV speaker */
extern nes_emu_equalizer_t const nes_emu_flat_eq;    /* Flat EQ */
extern nes_emu_equalizer_t const nes_emu_crisp_eq;   /* Crisp EQ (Treble boost) */
extern nes_emu_equalizer_t const nes_emu_tinny_eq;   /* Tinny EQ (Like a handheld speaker) */

/* NES color lookup table based on standard NTSC TV decoder. Use nes_ntsc.h
to generate a palette with custom parameters. */
typedef struct nes_emu_rgb { unsigned char red, green, blue; } nes_emu_rgb_t;
extern nes_emu_rgb_t const nes_emu_colors [nes_emu_color_table_size];

typedef struct nes_emu
{
	nes_emu_frame_t frame; /* image and sound of the last emulated frame */
	
	/* sound */
	multi_buffer_t* sound_buf;
	unsigned sound_buf_changed_count;
	unsigned extra_sound_buf_changed_count;
	nes_emu_equalizer_t equalizer;
	int channel_count; /* number of sound channels for current cartridge */
	int sound_enabled;
	int fade_sound_in;
	int fade_sound_out;
	int extra_fade_sound_in;
	int extra_fade_sound_out;
	
	char* host_pixels;
	int host_palette_size;
	int buffer_height;
	
	silent_buffer_t silent_buffer;
	mono_buffer_t default_sound_buf; /* used when no buffer is supplied */
	nes_cart_t private_cart;
	nes_core_t emu; /* large; keep at end */
	
	/* The other half of a Vs. DualSystem, allocated for a game that needs it, else
	NULL. The functions here take care of it along with the first. */
	struct nes_emu_second* second;
	
	int region;
	int region_hint;
} nes_emu_t;

typedef struct nes_emu_second
{
	nes_emu_t emu;
	uint8_t pixels [(nes_emu_image_width + 16) * (nes_emu_image_height + 2)];
	short samples [8192]; /* to be mixed with those of the first */
	int pads [2];
} nes_emu_second_t;

/* What the second half shows, NULL if there is none or it shows nothing */
nes_emu_frame_t const* nes_emu_second_frame( nes_emu_t const* );


void nes_emu_init( nes_emu_t* );

/* Free any memory held by the emulator and its cartridge */
void nes_emu_destroy( nes_emu_t* );

/* Basic setup */

/* Load iNES file image into emulator. With 'borrow' set, the image must stay
valid and unchanged until the cartridge is closed, and is read in place
where possible. */
nes_err_t nes_emu_load_ines( nes_emu_t*, const void* data, size_t size, int borrow );

/* Set sample rate for sound generation and the sound buffer to use; a NULL
buffer selects the built-in mono buffer. */
nes_err_t nes_emu_set_sample_rate( nes_emu_t*, int32_t rate, multi_buffer_t* );

/* Set graphics buffer to render pixels to. Pixels points to top-left pixel
and row_bytes is the number of bytes to get to the next line (positive or
negative). */
#define nes_emu_set_pixels( e, p, n ) \
	((void) ((e)->host_pixels = (char*) (p) + (n), (e)->emu.ppu.host_row_bytes = (n)))

/* Basic emulation */

/* Emulate one video frame using joypad1 and joypad2 as input. Afterwards,
image and sound are available for output using the accessors below. */
void nes_emu_emulate_frame( nes_emu_t*, int joypad1, int joypad2 );

/* The two sticks of the second half, for the frames that follow */
void nes_emu_set_second_pads( nes_emu_t*, int joypad1, int joypad2 );

/* Same, but skips drawing. Afterwards, audio is available for output. */
void nes_emu_emulate_skip_frame( nes_emu_t*, int joypad1, int joypad2 );

/* Read samples for the current frame in the sound buffer's own layout.
Returns number of samples read into buffer. A NULL 'out' discards them.
All samples must be read in one call. */
int32_t nes_emu_read_samples( nes_emu_t*, short* out, int32_t max_samples );

/* Read the current frame's sound straight into 'out' as interleaved stereo
frames, whatever the sound buffer's layout. Returns number of frames read. */
int32_t nes_emu_read_frames( nes_emu_t*, short* out, int32_t max_frames );

/* Additional features */

/* Use already-loaded cartridge. Retains pointer, so it must be kept around
until closed. */
nes_err_t nes_emu_set_cart( nes_emu_t*, nes_cart_t const* );

/* Pointer to current cartridge, or NULL if none is loaded */
#define nes_emu_cart( e ) ((e)->emu.cart)

/* What cartridges are loaded for from then on: a nes_region_ value, or -1 to go by the
file, which 'hint' stands in for if it doesn't say. Vs. games are always NTSC. */
void nes_emu_set_region( nes_emu_t*, int region, int hint );

/* That of the current cartridge */
#define nes_emu_region( e ) ((e)->emu.ppu.region)

/* Free any memory and close cartridge, if one was currently open. A new
cartridge must be opened before further emulation can take place. */
void nes_emu_close( nes_emu_t* );

/* Emulate powering NES off and then back on. If full_reset is false,
emulates pressing the reset button only, which doesn't affect memory,
otherwise emulates powering system off then on. */
void nes_emu_reset( nes_emu_t*, int full_reset, int erase_battery_ram );

/* Number of undefined CPU instructions encountered. Cleared after reset and
load_state. A non-zero value indicates that cartridge is probably
incompatible. */
#define nes_emu_error_count( e ) ((e)->emu.error_count)

/* Sound */

/* Adjust effective frame rate by changing how many samples are generated
each frame. Allows fine tuning of frame rate to improve synchronization. The console's
own is nes_emu_frame_rate, also if that is 50 frames a second. */
void nes_emu_set_frame_rate( nes_emu_t*, int rate );

/* Change frequency equalization */
void nes_emu_set_equalizer( nes_emu_t*, nes_emu_equalizer_t const* );

/* Snapshot and restore the sound buffer contents, which a state doesn't hold */
void nes_emu_save_audio_buffer_state( nes_emu_t* );
void nes_emu_restore_audio_buffer_state( nes_emu_t* );

/* State save/load */

/* Write state to 'out' and return its size, or with a NULL 'out' only
return the size. Returns 0 if out_size is too small. */
size_t nes_emu_save_state( nes_emu_t*, void* out, size_t out_size );

/* Load state into emulator, reading it in place */
nes_err_t nes_emu_load_state( nes_emu_t*, const void* in, size_t size );

/* True if current cartridge claims it uses battery-backed memory */
#define nes_emu_has_battery_ram( e ) nes_cart_has_battery_ram( nes_emu_cart( e ) )

/* Save memory of a cartridge that writes to its own flash (nes_emu_flash_size
bytes), NULL if it doesn't. Call nes_emu_flash_loaded after changing it. */
#define nes_emu_flash( e ) ((e)->emu.cart ? (e)->emu.cart->flash : NULL)
#define nes_emu_flash_size( e ) ((e)->emu.cart->flash_size)
#define nes_emu_flash_loaded( e ) nes_cart_restore_flash( (e)->emu.cart )

/* The PPU of the Vs. System the game is for, nes_vs_none if it isn't */
#define nes_emu_vs_ppu( e ) ((e)->emu.cart ? (e)->emu.cart->vs.ppu : nes_vs_none)

/* Set the switches and what is pressed of nes_vs_coin_1, nes_vs_coin_2 and
nes_vs_service, for the frames that follow. Only for a game for the Vs. System.
The second half of a DualSystem has slots and a button of its own. */
void nes_emu_set_vs( nes_emu_t*, int switches, int pressed, int second_pressed );

/* Whether the game is that of a contest, whose rounds take a time that is set by four
switches; they are used from the next round on */
#define nes_emu_is_contest( e ) ((e)->emu.cart && nes_cart_mapper_code( (e)->emu.cart ) == 105)
#define nes_emu_set_contest( e, switches ) ((void) ((e)->emu.contest_switches = (switches) & 0x0F))

/* Whether the game has a drawing tablet, or a barcode reader */
#define nes_emu_has_tablet( e ) (nes_cart_mapper_code( nes_emu_cart( e ) ) == 96)
#define nes_emu_has_barcodes( e ) (nes_cart_mapper_code( nes_emu_cart( e ) ) == 157)

/* Plug a light gun in at port 1 or 2 ($4016 or $4017) in place of the pad, or none
with 0; a game for the Vs. System always has it at the first. gun_port of the
cartridge is what a game needs. For every frame then, set where it points on the
screen (0 to 255, 0 to 239, or -1 if elsewhere) and whether the trigger is held.
It sees what is drawn, so frames can't be skipped. */
void nes_emu_plug_gun( nes_emu_t*, int port );
void nes_emu_set_gun( nes_emu_t*, int x, int y, int trigger );

/* Where the pen is on the screen (0 to 255, 0 to 239) and whether it's pressed */
void nes_emu_set_pen( nes_emu_t*, int x, int y, int pressed );

/* See nes_mapper_scan_barcode() */
#define nes_emu_scan_barcode( e, digits ) nes_mapper_scan_barcode( &(e)->emu.mapper, digits )

/* Size of the EEPROM that takes the place of battery RAM, or 0 */
#define nes_emu_eeprom_size( e ) (nes_cart_eeprom_size( nes_emu_cart( e ) ))

/* The same for CHR RAM. The first frame decodes all of its tiles, so a save can
be loaded until then. */
#define nes_emu_saved_chr_size( e ) (nes_cart_saved_chr_size( nes_emu_cart( e ) ))
#define nes_emu_saved_chr( e ) \
	((e)->emu.ppu.chr_data + (e)->emu.ppu.chr_size - nes_emu_saved_chr_size( e ))

/* Copy current battery RAM to 'out', which holds nes_emu_high_mem_size bytes */
void nes_emu_save_battery_ram( const nes_emu_t*, void* out );

/* Load battery RAM. Best called just after reset or loading cartridge. */
void nes_emu_load_battery_ram( nes_emu_t*, const void* in, size_t size );

/* Graphics */

void nes_emu_set_sprite_mode( nes_emu_t*, int limit );

/* Set range of host palette entries to use in graphics buffer; default uses
all of them. Begin will be rounded up to next multiple of palette_alignment.
Use frame.palette_begin to find the adjusted beginning entry used. */
void nes_emu_set_palette_range( nes_emu_t*, int begin, int end );

/* Access to emulated memory, for viewer/cheater/debugger */

/* CHR */
#define nes_emu_chr_mem( e )  ((uint8_t const*) (e)->emu.ppu.chr_data)
#define nes_emu_chr_size( e ) ((e)->emu.ppu.chr_size)

/* Change CHR RAM contents; has no effect on a cartridge with CHR ROM */
void nes_emu_write_chr( nes_emu_t*, void const*, int32_t count, int32_t offset );

/* Nametable */
#define nes_emu_nametable_mem( e )  ((e)->emu.ppu.nt_ram)
#define nes_emu_nametable_size( e ) 0x1000

#define nes_emu_low_mem( e )  ((e)->emu.cpu.low_mem)
#define nes_emu_high_mem( e ) \
	(nes_core_saves_extra_ram( &(e)->emu ) ? (e)->emu.extra_ram : (e)->emu.sram)

/* How much of it a battery keeps */
#define nes_emu_battery_ram_size( e ) \
	(nes_core_saves_extra_ram( &(e)->emu ) ? (size_t) NES_MAX( (e)->emu.extra_ram_size, nes_core_large_ram_size ) : \
			(size_t) nes_emu_high_mem_size)

#endif
