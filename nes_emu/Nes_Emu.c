/* Nes_Emu 0.7.0. http://www.slack.net/~ant/ */

#include "Nes_Emu.h"
#include <stdlib.h>
#include <retro_endianness.h>

/* Copyright (C) 2004-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for
more details. You should have received a copy of the GNU Lesser General
Public License along with this module; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA */

enum { sound_fade_size = 384 };

nes_emu_equalizer_t const nes_emu_nes_eq     = {  -1,   80 };
nes_emu_equalizer_t const nes_emu_famicom_eq = { -15,   80 };
nes_emu_equalizer_t const nes_emu_tv_eq      = { -12,  180 };
nes_emu_equalizer_t const nes_emu_flat_eq    = {   0,    1 };
nes_emu_equalizer_t const nes_emu_crisp_eq   = {   5,    1 };
nes_emu_equalizer_t const nes_emu_tinny_eq   = { -47, 2000 };

nes_emu_rgb_t const nes_emu_colors [nes_emu_color_table_size] =
{
	/* generated with nes_ntsc default settings */
	{102,102,102},{  0, 42,136},{ 20, 18,168},{ 59,  0,164},
	{ 92,  0,126},{110,  0, 64},{108,  7,  0},{ 87, 29,  0},
	{ 52, 53,  0},{ 12, 73,  0},{  0, 82,  0},{  0, 79,  8},
	{  0, 64, 78},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{174,174,174},{ 21, 95,218},{ 66, 64,254},{118, 39,255},
	{161, 27,205},{184, 30,124},{181, 50, 32},{153, 79,  0},
	{108,110,  0},{ 56,135,  0},{ 13,148,  0},{  0,144, 50},
	{  0,124,142},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{254,254,254},{100,176,254},{147,144,254},{199,119,254},
	{243,106,254},{254,110,205},{254,130,112},{235,159, 35},
	{189,191,  0},{137,217,  0},{ 93,229, 48},{ 69,225,130},
	{ 72,206,223},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{254,254,254},{193,224,254},{212,211,254},{233,200,254},
	{251,195,254},{254,197,235},{254,205,198},{247,217,166},
	{229,230,149},{208,240,151},{190,245,171},{180,243,205},
	{181,236,243},{184,184,184},{  0,  0,  0},{  0,  0,  0},

	{114, 83, 79},{  0, 23,113},{ 32,  0,145},{ 71,  0,141},
	{104,  0,103},{122,  0, 41},{120,  0,  0},{ 99, 10,  0},
	{ 64, 34,  0},{ 24, 54,  0},{  0, 63,  0},{  0, 60,  0},
	{  0, 45, 54},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{190,148,143},{ 37, 69,187},{ 83, 38,228},{134, 13,224},
	{177,  1,174},{200,  4, 92},{198, 24,  1},{170, 53,  0},
	{124, 84,  0},{ 73,109,  0},{ 30,122,  0},{  6,118, 19},
	{  9, 98,110},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{254,222,215},{122,142,254},{168,110,254},{220, 85,254},
	{254, 72,247},{254, 76,164},{254, 96, 71},{254,125,  0},
	{210,157,  0},{158,183,  0},{114,195,  7},{ 90,191, 89},
	{ 93,172,182},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{254,222,215},{214,190,233},{233,177,250},{254,166,248},
	{254,161,228},{254,163,194},{254,171,157},{254,183,125},
	{250,196,108},{229,206,110},{211,211,130},{201,210,164},
	{203,202,202},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 75,106, 64},{  0, 46, 98},{  0, 22,130},{ 32,  3,126},
	{ 65,  0, 88},{ 82,  0, 26},{ 80, 11,  0},{ 59, 34,  0},
	{ 24, 58,  0},{  0, 77,  0},{  0, 86,  0},{  0, 83,  0},
	{  0, 68, 39},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{136,180,122},{  0,101,166},{ 29, 69,208},{ 80, 44,203},
	{123, 32,153},{146, 36, 72},{144, 55,  0},{116, 84,  0},
	{ 70,116,  0},{ 19,141,  0},{  0,153,  0},{  0,149,  0},
	{  0,130, 90},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{207,254,188},{ 51,183,233},{ 98,151,254},{150,126,254},
	{193,113,220},{217,117,137},{214,137, 45},{186,166,  0},
	{140,198,  0},{ 88,224,  0},{ 44,236,  0},{ 20,232, 63},
	{ 23,213,155},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{207,254,188},{144,231,207},{163,218,224},{184,207,222},
	{201,202,201},{211,204,168},{210,212,130},{198,224, 99},
	{180,237, 81},{159,247, 83},{141,252,104},{131,251,137},
	{132,243,175},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 83, 83, 55},{  0, 23, 89},{  0,  0,121},{ 40,  0,117},
	{ 73,  0, 79},{ 90,  0, 17},{ 88,  0,  0},{ 67, 10,  0},
	{ 32, 34,  0},{  0, 53,  0},{  0, 63,  0},{  0, 60,  0},
	{  0, 45, 30},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{147,148,110},{  0, 69,154},{ 40, 38,196},{ 91, 12,191},
	{134,  0,141},{157,  4, 60},{155, 23,  0},{127, 52,  0},
	{ 81, 84,  0},{ 30,109,  0},{  0,121,  0},{  0,117,  0},
	{  0, 98, 78},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{221,222,173},{ 65,142,217},{112,110,254},{164, 84,255},
	{208, 72,204},{231, 76,122},{229, 95, 29},{200,125,  0},
	{154,157,  0},{102,182,  0},{ 58,195,  0},{ 34,191, 47},
	{ 37,171,140},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{221,222,173},{158,189,191},{177,176,208},{198,166,206},
	{216,161,185},{225,163,152},{224,171,114},{213,183, 83},
	{194,195, 66},{173,206, 68},{155,211, 88},{145,209,122},
	{146,201,159},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 87, 87,133},{  0, 26,167},{  5,  2,198},{ 44,  0,195},
	{ 77,  0,157},{ 95,  0, 94},{ 93,  0, 25},{ 71, 14,  0},
	{ 36, 38,  0},{  0, 57,  0},{  0, 66,  0},{  0, 63, 38},
	{  0, 49,108},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{153,153,216},{  0, 74,254},{ 46, 43,254},{ 97, 17,254},
	{140,  5,247},{164,  9,165},{161, 28, 74},{133, 57,  0},
	{ 87, 89,  0},{ 36,114,  0},{  0,126, 10},{  0,122, 92},
	{  0,103,183},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{229,228,254},{ 74,148,254},{120,116,254},{172, 91,254},
	{216, 78,254},{239, 82,254},{237,102,166},{208,131, 89},
	{162,163, 46},{110,189, 51},{ 66,201,102},{ 42,197,184},
	{ 45,178,254},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{229,228,254},{166,196,254},{185,183,254},{206,172,254},
	{224,167,254},{233,169,254},{232,177,252},{221,189,220},
	{202,202,203},{181,212,205},{163,217,226},{153,216,254},
	{154,208,254},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 90, 71, 97},{  0, 11,130},{  8,  0,162},{ 47,  0,158},
	{ 80,  0,120},{ 98,  0, 58},{ 96,  0,  0},{ 74,  0,  0},
	{ 39, 22,  0},{  0, 42,  0},{  0, 51,  0},{  0, 48,  2},
	{  0, 33, 72},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{158,132,166},{  4, 53,210},{ 50, 22,252},{101,  0,247},
	{144,  0,197},{168,  0,116},{165,  7, 25},{137, 36,  0},
	{ 91, 68,  0},{ 40, 93,  0},{  0,105,  0},{  0,101, 42},
	{  0, 82,134},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{234,201,246},{ 79,121,254},{125, 89,254},{177, 63,254},
	{221, 51,254},{245, 55,195},{242, 74,102},{214,104, 24},
	{167,136,  0},{115,161,  0},{ 71,174, 37},{ 48,170,120},
	{ 50,150,213},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{234,201,246},{171,168,254},{190,155,254},{211,145,254},
	{229,140,254},{239,142,225},{237,150,187},{226,162,156},
	{207,174,139},{186,185,141},{168,190,161},{159,188,195},
	{160,180,232},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 66, 85, 88},{  0, 25,121},{  0,  1,153},{ 23,  0,149},
	{ 56,  0,111},{ 74,  0, 49},{ 72,  0,  0},{ 51, 12,  0},
	{ 16, 36,  0},{  0, 55,  0},{  0, 65,  0},{  0, 62,  0},
	{  0, 47, 63},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{125,151,154},{  0, 72,198},{ 17, 40,240},{ 69, 15,235},
	{112,  3,185},{135,  7,104},{132, 26, 12},{104, 55,  0},
	{ 59, 87,  0},{  7,112,  0},{  0,124,  0},{  0,120, 30},
	{  0,101,121},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{192,225,230},{ 37,145,254},{ 83,114,254},{135, 88,254},
	{179, 76,254},{202, 80,179},{200, 99, 86},{171,129,  8},
	{125,160,  0},{ 73,186,  0},{ 29,198, 21},{  5,194,104},
	{  8,175,197},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{192,225,230},{129,193,248},{148,180,254},{169,170,254},
	{187,165,242},{196,166,209},{195,174,171},{184,186,140},
	{165,199,123},{144,209,125},{126,214,145},{116,213,179},
	{118,205,216},{184,184,184},{  0,  0,  0},{  0,  0,  0},
	{ 69, 69, 69},{  0, 16,110},{  0,  0,142},{ 33,  0,138},
	{ 66,  0,100},{ 84,  0, 38},{ 82,  0,  0},{ 60,  3,  0},
	{ 25, 27,  0},{  0, 46,  0},{  0, 56,  0},{  0, 53,  0},
	{  0, 38, 51},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{134,134,134},{  0, 64,187},{ 35, 32,228},{ 86,  7,223},
	{129,  0,174},{153,  0, 92},{150, 18,  1},{122, 47,  0},
	{ 76, 79,  0},{ 25,104,  0},{  0,116,  0},{  0,112, 19},
	{  0, 93,110},{  0,  0,  0},{  0,  0,  0},{  0,  0,  0},
	{207,207,207},{ 60,136,254},{107,104,254},{159, 79,254},
	{203, 66,248},{226, 70,165},{224, 90, 72},{195,119,  0},
	{149,151,  0},{ 97,177,  0},{ 53,189,  8},{ 29,185, 91},
	{ 32,166,183},{ 79, 79, 79},{  0,  0,  0},{  0,  0,  0},
	{207,207,207},{148,178,229},{166,165,246},{188,155,244},
	{205,150,224},{215,152,190},{214,159,152},{202,171,121},
	{183,184,104},{162,195,106},{145,200,126},{135,198,160},
	{136,190,197},{184,184,184},{  0,  0,  0},{  0,  0,  0}
};

#define CLEAR_SOUND_BUF( e ) {\
	(e)->fade_sound_out = 0;\
	(e)->fade_sound_in = 1;\
	(e)->sound_buf->vt->clear( (e)->sound_buf ); }

void nes_emu_init( nes_emu_t* e )
{
	memset( &e->frame, 0, sizeof e->frame );
	e->buffer_height = nes_ppu_buffer_height + 2;
	silent_buffer_init( &e->silent_buffer );
	mono_buffer_init( &e->default_sound_buf );
	e->sound_buf = &e->silent_buffer.base;
	e->sound_buf_changed_count = 0;
	e->equalizer = nes_emu_nes_eq;
	e->channel_count = 0;
	e->sound_enabled = 0;
	e->fade_sound_in = 0;
	e->fade_sound_out = 0;
	e->host_pixels = NULL;
	e->host_palette_size = 0;
	nes_cart_init( &e->private_cart );
	nes_core_init( &e->emu );
	nes_emu_set_palette_range( e, 0, 256 );
	e->extra_fade_sound_in = 0;
	e->extra_fade_sound_out = 0;
	e->extra_sound_buf_changed_count = 0;
	e->second = NULL;
	e->region      = -1;
	e->region_hint = nes_region_ntsc;
}

static nes_err_t start_cart( nes_emu_t*, nes_cart_t const* );

/* The second half has a linear mono buffer, whatever the first has */
static nes_err_t open_second( nes_emu_t* e )
{
	nes_emu_t* second;
	nes_err_t err;
	if ( !(e->second = (nes_emu_second_t*) malloc( sizeof *e->second )) )
		return "Out of memory";
	e->second->pads [0] = 0;
	e->second->pads [1] = 0;
	second = &e->second->emu;
	nes_emu_init( second );
	nes_emu_set_pixels( second, e->second->pixels, nes_emu_image_width + 16 );
	second->emu.ppu.sprite_limit = e->emu.ppu.sprite_limit;
	second->equalizer            = e->equalizer;
	if ( (err = nes_emu_set_sample_rate( second, e->sound_buf->sample_rate ? e->sound_buf->sample_rate : 44100, NULL )) != 0 )
		return err;
	nes_cart_split( &e->private_cart, &second->private_cart );
	nes_core_join( &e->emu, &second->emu );
	return start_cart( second, &second->private_cart );
}

nes_emu_frame_t const* nes_emu_second_frame( nes_emu_t const* e )
{
	return (e->second && e->emu.cart->vs.dual == nes_vs_two_screens) ? &e->second->emu.frame : NULL;
}

void nes_emu_destroy( nes_emu_t* e )
{
	nes_emu_close( e );
	nes_cart_clear( &e->private_cart );
	e->default_sound_buf.base.vt->destroy( &e->default_sound_buf.base );
}

/* Emulation */

void nes_emu_close( nes_emu_t* e )
{
	if ( e->second )
	{
		nes_emu_destroy( &e->second->emu );
		free( e->second );
		e->second = NULL;
	}
	e->emu.dual.other = NULL;
	if ( nes_emu_cart( e ) )
	{
		nes_core_close( &e->emu );
		nes_cart_clear( &e->private_cart );
	}
}

static void enable_sound( nes_emu_t* e, int enabled )
{
	nes_mapper_t* const mapper = &e->emu.mapper;
	int i;
	if ( enabled )
	{
		for ( i = e->channel_count; i-- > 0; )
		{
			multi_channel_t ch;
			int mapper_index = i - nes_apu_osc_count;
			e->sound_buf->vt->channel( e->sound_buf, i, &ch );
			if ( mapper_index < 0 )
				nes_apu_osc_output( &e->emu.apu, i, ch.center );
			else
				mapper->set_channel_buf( mapper, mapper_index, ch.center );
		}
	}
	else
	{
		nes_apu_output( &e->emu.apu, NULL );
		for ( i = e->channel_count - nes_apu_osc_count; i-- > 0; )
			mapper->set_channel_buf( mapper, i, NULL );
	}
}

void nes_emu_set_equalizer( nes_emu_t* e, nes_emu_equalizer_t const* eq )
{
	e->equalizer = *eq;
	if ( e->second )
		nes_emu_set_equalizer( &e->second->emu, eq );
	if ( nes_emu_cart( e ) )
	{
		blip_eq_t blip_eq;
		blip_eq.treble = eq->treble;
		blip_eq.rolloff_freq = 0;
		blip_eq.sample_rate = e->sound_buf->sample_rate;
		blip_eq.cutoff_freq = 0;
		nes_apu_treble_eq( &e->emu.apu, &blip_eq );
		if ( e->emu.mapper.set_treble )
			e->emu.mapper.set_treble( &e->emu.mapper, &blip_eq );
		e->sound_buf->vt->bass_freq( e->sound_buf, e->equalizer.bass );
	}
}

void nes_emu_reset( nes_emu_t* e, int full_reset, int erase_battery_ram )
{
	CLEAR_SOUND_BUF( e )
	e->emu.nes.frame_count = 0;
	nes_core_reset( &e->emu, full_reset, erase_battery_ram );
	if ( e->second ) /* after the first, which says who has the RAM */
		nes_emu_reset( &e->second->emu, full_reset, erase_battery_ram );
}

static nes_err_t start_cart( nes_emu_t* e, nes_cart_t const* new_cart )
{
	nes_err_t err;
	nes_emu_equalizer_t eq;
	
	if ( (err = nes_core_open( &e->emu, new_cart )) != 0 )
		return err;
	
	e->channel_count = nes_apu_osc_count + e->emu.mapper.channel_count;
	
	eq = e->equalizer;
	nes_emu_set_equalizer( e, &eq );
	enable_sound( e, 1 );
	if ( e->sound_buf )
		nes_emu_set_frame_rate( e, nes_emu_frame_rate );
	
	nes_emu_reset( e, 1, 0 );
	
	return 0;
}

nes_err_t nes_emu_set_cart( nes_emu_t* e, nes_cart_t const* new_cart )
{
	nes_emu_close( e );
	return start_cart( e, new_cart );
}

void nes_emu_set_palette_range( nes_emu_t* e, int begin, int end )
{
	/* round up to alignment */
	e->emu.ppu.palette_begin = (begin + nes_emu_palette_alignment - 1) & ~(nes_emu_palette_alignment - 1);
	e->host_palette_size = end - e->emu.ppu.palette_begin;
}

void nes_emu_plug_gun( nes_emu_t* e, int port )
{
	nes_core_t* const core = &e->emu;
	uint8_t vs_colors [nes_vs_palette_size];
	uint8_t const* rgb = vs_colors;
	int const vs_ppu = core->cart->vs.ppu;
	int i;
	if ( port && vs_ppu )
		port = 1;
	core->gun_port = port;
	core->joypad.gun_trigger = 0;
	
	if ( vs_ppu )
		nes_vs_palette( vs_ppu, vs_colors );
	for ( i = 0; i < 512; i++, rgb += 3 )
	{
		nes_emu_rgb_t const* const c = &nes_emu_colors [i];
		int const luma = vs_ppu ? rgb [0] * 77 + rgb [1] * 150 + rgb [2] * 29 :
				c->red * 77 + c->green * 150 + c->blue * 29;
		int const level = luma >> 8;
		core->gun_light [i] = (level < 85) ? 0 : (level < 130) ? 19 : (level < 200) ? 24 : 26;
	}
}

void nes_emu_set_gun( nes_emu_t* e, int x, int y, int trigger )
{
	/* the switch opens again when the trigger is pulled further, which a capacitor
	delays; so games get a pulse, however long it's held */
	enum { pulse = 5 };
	enum { held = 0x80 };
	uint8_t* const state = &e->emu.joypad.gun_trigger;
	int frames = *state & ~held;
	if ( frames )
		frames--;
	if ( trigger && !(*state & held) )
		frames = pulse;
	*state = (uint8_t) ((trigger ? held : 0) | frames);
	e->emu.gun_x = x;
	e->emu.gun_y = y;
}

void nes_emu_set_pen( nes_emu_t* e, int x, int y, int pressed )
{
	uint8_t* const pen = e->emu.tablet;
	int const down = y * 256 / 240 - 12;
	/* above this is the frame of the tablet, which only gives presses */
	int const touches = y >= 48 || pressed;
	pen [0] = (uint8_t) (x * 240 / 256 + 8);
	pen [1] = (uint8_t) ((down < 0) ? 0 : down);
	pen [2] = (uint8_t) ((touches ? 0x80 : 0) | (pressed ? 0x40 : 0));
}

static void begin_frame( nes_emu_t* e, int joypad1, int joypad2 )
{
	nes_emu_frame_t* const f = &e->frame;
	nes_ppu_t* const ppu = &e->emu.ppu;
	unsigned changed_count = e->sound_buf->channels_changed_count;
	
	if ( e->emu.cart->vs.reversed )
	{
		/* all but the start buttons, which are next to the sticks */
		int const others = (joypad1 ^ joypad2) & ~0x0C;
		joypad1 ^= others;
		joypad2 ^= others;
	}
	e->emu.current_joypad [0] = (uint32_t) (joypad1 | ~0xFF);
	e->emu.current_joypad [1] = (uint32_t) (joypad2 | ~0xFF);
	
	ppu->host_pixels = NULL;
	
	if ( e->sound_buf_changed_count != changed_count || !e->sound_enabled )
	{
		e->sound_buf_changed_count = changed_count;
		e->sound_enabled = 1;
		enable_sound( e, 1 );
	}
	
	ppu->max_palette_size = e->host_palette_size;
	ppu->host_palette = f->palette + ppu->palette_begin;
	/* add black and white for emulator to use (unless emulator uses entire
	palette for frame) */
	f->palette [252] = 0x0F;
	f->palette [254] = 0x30;
	f->palette [255] = 0x0F;
	if ( e->host_pixels )
		ppu->host_pixels = (uint8_t*) e->host_pixels + ppu->host_row_bytes * f->top;
	
	if ( e->sound_buf->vt->samples_avail( e->sound_buf ) )
		CLEAR_SOUND_BUF( e )
}

static void end_frame( nes_emu_t* e, nes_time_t frame_len )
{
	nes_emu_frame_t* const f = &e->frame;
	nes_ppu_t* const ppu = &e->emu.ppu;
	
	e->sound_buf->vt->end_frame( e->sound_buf, frame_len, 0 );
	
	f->sample_count      = e->sound_buf->vt->samples_avail( e->sound_buf );
	f->chan_count        = e->sound_buf->samples_per_frame;
	f->palette_begin     = ppu->palette_begin;
	f->palette_size      = ppu->palette_size;
	f->joypad_read_count = e->emu.joypad_read_count;
	f->burst_phase       = ppu->burst_phase;
	f->pitch             = ppu->host_row_bytes;
	f->pixels            = ppu->host_pixels + nes_emu_frame_left;
}

void nes_emu_set_second_pads( nes_emu_t* e, int joypad1, int joypad2 )
{
	if ( e->second )
	{
		e->second->pads [0] = joypad1;
		e->second->pads [1] = joypad2;
	}
}

void nes_emu_emulate_frame( nes_emu_t* e, int joypad1, int joypad2 )
{
	nes_emu_second_t* const second = e->second;
	begin_frame( e, joypad1, joypad2 );
	if ( second )
	{
		nes_time_t frame_len;
		char* const pixels = second->emu.host_pixels;
		if ( !e->host_pixels )
			second->emu.host_pixels = NULL;
		begin_frame( &second->emu, second->pads [0], second->pads [1] );
		second->emu.host_pixels = pixels;
		frame_len = nes_core_emulate_two( &e->emu );
		end_frame( e, frame_len );
		end_frame( &second->emu, frame_len ); /* as many samples as the first */
	}
	else
	{
		end_frame( e, nes_core_emulate_frame( &e->emu ) );
	}
}

void nes_emu_emulate_skip_frame( nes_emu_t* e, int joypad1, int joypad2 )
{
	char* old_host_pixels = e->host_pixels;
	e->host_pixels = NULL;
	nes_emu_emulate_frame( e, joypad1, joypad2 );
	e->host_pixels = old_host_pixels;
}

/* Extras */

void nes_emu_set_region( nes_emu_t* e, int region, int hint )
{
	e->region      = region;
	e->region_hint = hint;
}

nes_err_t nes_emu_load_ines( nes_emu_t* e, const void* data, size_t size, int borrow )
{
	nes_err_t err;
	nes_emu_close( e );
	if ( (err = nes_cart_load_ines( &e->private_cart, data, size, borrow )) != 0 )
		return err;
	if ( e->private_cart.vs.ppu )
		e->private_cart.region = nes_region_ntsc;
	else if ( e->region >= 0 )
		e->private_cart.region = e->region;
	else if ( !e->private_cart.region_known )
		e->private_cart.region = e->region_hint;
	if ( e->private_cart.vs.dual && (err = open_second( e )) != 0 )
		return err;
	return start_cart( e, &e->private_cart );
}

void nes_emu_set_vs( nes_emu_t* e, int switches, int pressed, int second_pressed )
{
	e->emu.port_lines [0] = (uint8_t) (NES_VS_SWITCHES_4016( switches ) | pressed);
	e->emu.port_lines [1] = (uint8_t) NES_VS_SWITCHES_4017( switches );
	if ( e->second )
	{
		e->second->emu.emu.port_lines [0] = (uint8_t) (NES_VS_SWITCHES_4016( switches ) |
				second_pressed | nes_vs_is_second);
		e->second->emu.emu.port_lines [1] = e->emu.port_lines [1];
	}
}

void nes_emu_set_sprite_mode( nes_emu_t* e, int limit )
{
	e->emu.ppu.sprite_limit = limit;
	if ( e->second )
		e->second->emu.emu.ppu.sprite_limit = limit;
}

void nes_emu_save_battery_ram( const nes_emu_t* e, void* out )
{
	memcpy( out, e->emu.sram, nes_core_sram_size );
}

void nes_emu_load_battery_ram( nes_emu_t* e, const void* in, size_t size )
{
	e->emu.sram_present = 1;
	memcpy( e->emu.sram, in, NES_MIN( size, (size_t) nes_core_sram_size ) );
}

/* A DualSystem has the size of the first half's state, then both */
size_t nes_emu_save_state( nes_emu_t* e, void* out, size_t out_size )
{
	enum { size_size = 4 };
	uint8_t* const p = (uint8_t*) out;
	size_t first, second;
	if ( !e->second )
		return nes_core_save_state( &e->emu, out, out_size );
	if ( !p )
		return size_size + nes_core_save_state( &e->emu, NULL, 0 ) +
				nes_core_save_state( &e->second->emu.emu, NULL, 0 );
	if ( out_size < size_size )
		return 0;
	first = nes_core_save_state( &e->emu, p + size_size, out_size - size_size );
	if ( !first )
		return 0;
	retro_set_unaligned_32le( p, (uint32_t) first );
	second = nes_core_save_state( &e->second->emu.emu, p + size_size + first, out_size - size_size - first );
	return second ? size_size + first + second : 0;
}

static nes_err_t load_both( nes_emu_t* e, uint8_t const* in, size_t size )
{
	enum { size_size = 4 };
	size_t first;
	nes_err_t err;
	if ( size < size_size )
		return "Truncated file";
	first = retro_get_unaligned_32le( in );
	in   += size_size;
	size -= size_size;
	if ( first > size )
		return "Truncated file";
	/* see that the second is fine before the first is changed */
	if ( (err = nes_core_check_state( in + first, size - first )) != 0 ||
			(err = nes_core_load_state( &e->emu, in, first )) != 0 ||
			(err = nes_emu_load_state( &e->second->emu, in + first, size - first )) != 0 )
		return err;
	/* what each has at $6000 depended on the other */
	e->emu.mapper.apply_mapping( &e->emu.mapper );
	e->second->emu.emu.mapper.apply_mapping( &e->second->emu.emu.mapper );
	return 0;
}

nes_err_t nes_emu_load_state( nes_emu_t* e, const void* in, size_t size )
{
	nes_err_t err = e->second ? load_both( e, (uint8_t const*) in, size ) :
			nes_core_load_state( &e->emu, in, size );
	/* an unusable snapshot leaves the emulator and its sound untouched */
	if ( !err )
		CLEAR_SOUND_BUF( e )
	return err;
}

void nes_emu_write_chr( nes_emu_t* e, void const* p, int32_t count, int32_t offset )
{
	nes_ppu_t* const ppu = &e->emu.ppu;
	if ( offset < ppu->chr_ram_start || count < 0 || offset > ppu->chr_size - count )
		return;
	memcpy( ppu->chr_data + offset, p, (size_t) count );
	nes_ppu_rebuild_chr( ppu, offset, offset + count );
}

/* Sound */

void nes_emu_set_frame_rate( nes_emu_t* e, int rate )
{
	static int32_t const clock_rates [3] = { 1789773, 1662607, 1773448 };
	if ( e->second )
		nes_emu_set_frame_rate( &e->second->emu, rate );
	e->sound_buf->vt->clock_rate( e->sound_buf, (int32_t) ((int64_t) clock_rates [nes_emu_region( e )] * rate / 60) );
}

nes_err_t nes_emu_set_sample_rate( nes_emu_t* e, int32_t rate, multi_buffer_t* new_buf )
{
	nes_err_t err;
	
	if ( !new_buf )
		new_buf = &e->default_sound_buf.base;
	
	if ( new_buf->vt->set_apu )
		new_buf->vt->set_apu( new_buf, &e->emu.apu );
	
	nes_apu_volume( &e->emu.apu ); /* cancel any previous non-linearity */
	if ( (err = new_buf->vt->set_sample_rate( new_buf, rate, 1200 / 50 )) != 0 )
		return err;
	e->sound_buf = new_buf;
	if ( e->second && (err = nes_emu_set_sample_rate( &e->second->emu, rate, NULL )) != 0 )
		return err;
	e->sound_buf_changed_count = 0;
	nes_emu_set_frame_rate( e, nes_emu_frame_rate );
	return 0;
}

/* Fades 'size' samples in (step 1) or out (step -1) over sound_fade_size of
them. With 'stereo_dup' set the buffer holds a mono signal as interleaved
stereo frames, 'size' counts frames and both channels get the same gain. */
static void fade_samples( blip_sample_t* p, int size, int step, int stereo_dup )
{
	if ( size >= sound_fade_size )
	{
		enum { shift = 15 };
		int mul = (1 - step) << (shift - 1);
		int n;
		
		if ( step < 0 )
			p += (size - sound_fade_size) << stereo_dup;
		step *= (1 << shift) / sound_fade_size;
		
		if ( stereo_dup )
		{
			for ( n = sound_fade_size; n--; )
			{
				p [0] = (blip_sample_t) ((p [0] * mul) >> 15);
				p [1] = p [0];
				p += 2;
				mul += step;
			}
		}
		else
		{
			for ( n = sound_fade_size; n--; )
			{
				*p = (blip_sample_t) ((*p * mul) >> 15);
				++p;
				mul += step;
			}
		}
	}
}

#define FADE_READ( e, out, count, stereo_dup ) {\
	if ( (e)->fade_sound_in )\
	{\
		(e)->fade_sound_in = 0;\
		if ( out )\
			fade_samples( out, count, 1, stereo_dup );\
	}\
	if ( (e)->fade_sound_out )\
	{\
		(e)->fade_sound_out = 0;\
		(e)->fade_sound_in = 1; /* next buffer should be faded in */\
		if ( out )\
			fade_samples( out, count, -1, stereo_dup );\
	} }

int32_t nes_emu_read_samples( nes_emu_t* e, short* out, int32_t out_size )
{
	int32_t count = e->sound_buf->vt->read_samples( e->sound_buf, out, out_size );
	FADE_READ( e, out, (int) count, 0 )
	if ( e->second && !out )
		nes_emu_read_samples( &e->second->emu, NULL, out_size );
	return count;
}

/* Both buffers have as many for a frame, as they were given the same length */
static void mix_second( nes_emu_second_t* second, short* out, int32_t count )
{
	short const* const in = second->samples;
	int32_t i;
	count = nes_emu_read_frames( &second->emu, second->samples, count );
	for ( i = 0; i < count * 2; i++ )
	{
		int const n = out [i] + in [i];
		out [i] = (short) ((n > 0x7FFF) ? 0x7FFF : (n < -0x8000) ? -0x8000 : n);
	}
}

int32_t nes_emu_read_frames( nes_emu_t* e, short* out, int32_t max_frames )
{
	int32_t count = e->sound_buf->vt->read_frames( e->sound_buf, out, max_frames );
	if ( e->sound_buf->samples_per_frame == 1 )
		FADE_READ( e, out, (int) count, 1 )
	else
		FADE_READ( e, out, (int) count * 2, 0 )
	if ( e->second )
		mix_second( e->second, out, count );
	return count;
}

void nes_emu_save_audio_buffer_state( nes_emu_t* e )
{
	e->extra_fade_sound_in = e->fade_sound_in;
	e->extra_fade_sound_out = e->fade_sound_out;
	e->extra_sound_buf_changed_count = e->sound_buf_changed_count;
	e->sound_buf->vt->save_audio_state( e->sound_buf );
	if ( e->second )
		nes_emu_save_audio_buffer_state( &e->second->emu );
}

void nes_emu_restore_audio_buffer_state( nes_emu_t* e )
{
	e->fade_sound_in = e->extra_fade_sound_in;
	e->fade_sound_out = e->extra_fade_sound_out;
	e->sound_buf_changed_count = e->extra_sound_buf_changed_count;
	e->sound_buf->vt->restore_audio_state( e->sound_buf );
	if ( e->second )
		nes_emu_restore_audio_buffer_state( &e->second->emu );
}
