/*         ______   ___    ___
 *        /\  _  \ /\_ \  /\_ \
 *        \ \ \L\ \\//\ \ \//\ \      __     __   _ __   ___
 *         \ \  __ \ \ \ \  \ \ \   /'__`\ /'_ `\/\`'__\/ __`\
 *          \ \ \/\ \ \_\ \_ \_\ \_/\  __//\ \L\ \ \ \//\ \L\ \
 *           \ \_\ \_\/\____\/\____\ \____\ \____ \ \_\\ \____/
 *            \/_/\/_/\/____/\/____/\/____/\/___L\ \/_/ \/___/
 *                                           /\____/
 *                                           \_/__/
 *
 *      Header file for Direct3D specific API.
 *
 *      By Milan Mimica.
 *
 */

#ifndef __al_included_allegro5_allegro_direct3d_h
#define __al_included_allegro5_allegro_direct3d_h

#include <d3d9.h>
#if defined ALLEGRO_CFG_D3DX9 && defined __cplusplus
#include <d3dx9.h>
#endif

#include "allegro5/base.h"
#include "allegro5/display.h"
#include "allegro5/bitmap.h"

/* Display creation flag. */
#define ALLEGRO_DIRECT3D     ALLEGRO_DIRECT3D_INTERNAL

#ifdef __cplusplus
   extern "C" {
#endif

/*
 *  Public Direct3D-related API
 */

AL_FUNC(LPDIRECT3DDEVICE9,  al_get_d3d_device,         (ALLEGRO_DISPLAY *));
/* ICBM: HDR output (src/win/d3d_hdr_icbm.inc) */
enum { ALLEGRO_HDR_OFF = 0, ALLEGRO_HDR_SCRGB = 1, ALLEGRO_HDR_HDR10 = 2, ALLEGRO_HDR_AUTO = 3 };
AL_FUNC(void, al_set_new_display_hdr, (int mode));
AL_FUNC(int,  al_get_display_hdr, (ALLEGRO_DISPLAY *display));
AL_FUNC(void, al_set_display_hdr_enabled, (ALLEGRO_DISPLAY *display, bool enabled));
AL_FUNC(void, al_get_display_hdr_levels, (ALLEGRO_DISPLAY *display, float *sdr_white_nits, float *max_nits));
AL_FUNC(void, al_set_display_hdr_levels, (ALLEGRO_DISPLAY *display, float sdr_white_nits, float max_nits));
/* ICBM: Direct3D 9Ex unless switched off (src/win/d3d_hdr_icbm.inc); lean bitmaps without RAM copies (src/win/d3d_bmp_icbm.inc) */
AL_FUNC(void, al_set_new_display_d3d9ex, (bool on));
AL_FUNC(bool, al_get_d3d9ex, (void));
/* ICBM: Direct3D 11 display driver, experimental (src/win/d3d11_*_icbm.cpp): with ALLEGRO_DIRECT3D */
AL_FUNC(void, al_set_new_display_d3d11, (bool on));
AL_FUNC(bool, al_get_display_d3d11, (ALLEGRO_DISPLAY *display));
AL_FUNC(void *, al_get_d3d11_device, (ALLEGRO_DISPLAY *display));   /* ID3D11Device * */
AL_FUNC(void *, al_get_d3d11_context, (ALLEGRO_DISPLAY *display));  /* ID3D11DeviceContext * */
AL_FUNC(void *, al_get_d3d11_texture, (ALLEGRO_BITMAP *bitmap));    /* ID3D11Texture2D * */
AL_FUNC(LPDIRECT3DTEXTURE9, al_get_d3d_system_texture, (ALLEGRO_BITMAP *));
AL_FUNC(LPDIRECT3DTEXTURE9, al_get_d3d_video_texture,  (ALLEGRO_BITMAP *));
AL_FUNC(bool,               al_have_d3d_non_pow2_texture_support,   (void));
AL_FUNC(bool,               al_have_d3d_non_square_texture_support, (void));
AL_FUNC(void,               al_get_d3d_texture_position, (ALLEGRO_BITMAP *bitmap, int *u, int *v));
AL_FUNC(bool,               al_get_d3d_texture_size, (ALLEGRO_BITMAP *bitmap, int *width, int *height));
AL_FUNC(bool,               al_is_d3d_device_lost, (ALLEGRO_DISPLAY *display));
AL_FUNC(void,               al_set_d3d_device_release_callback, (void (*callback)(ALLEGRO_DISPLAY *display)));
AL_FUNC(void,               al_set_d3d_device_restore_callback, (void (*callback)(ALLEGRO_DISPLAY *display)));

#ifdef __cplusplus
   }
#endif

#endif

/* vim: set ts=8 sts=3 sw=3 et: */
