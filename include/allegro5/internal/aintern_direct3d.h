#ifndef __al_included_allegro5_aintern_direct3d_h
#define __al_included_allegro5_aintern_direct3d_h

#include "allegro5/platform/alplatf.h"
#include "allegro5/allegro_direct3d.h"
#include "allegro5/platform/aintwin.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ALLEGRO_BITMAP_EXTRA_D3D
{
   /* Driver specifics. */

   unsigned int texture_w;
   unsigned int texture_h;

   LPDIRECT3DTEXTURE9 video_texture;
   LPDIRECT3DTEXTURE9 system_texture;
   int system_format;

   bool initialized;
   bool is_backbuffer;

   D3DLOCKED_RECT locked_rect;

   struct ALLEGRO_DISPLAY_D3D *display;

   IDirect3DSurface9 *render_target;

   bool dirty;
   bool icbm_lean; /* ICBM: no RAM copies, the system texture only while locked (src/win/d3d_bmp_icbm.inc) */
   int icbm_locks; /* ICBM: locks so far (a lean bitmap keeps its system texture from the second) */
} ALLEGRO_BITMAP_EXTRA_D3D;

typedef struct ALLEGRO_DISPLAY_D3D
{
   ALLEGRO_DISPLAY_WIN win_display; /* This must be the first member. */
   bool es_inited;

   /* Driver specifics */
   LPDIRECT3DDEVICE9 device;
   LPDIRECT3DSURFACE9 render_target;

   bool do_reset;
   bool reset_done;
   bool reset_success;

   ALLEGRO_BITMAP backbuffer_bmp;
   ALLEGRO_BITMAP_EXTRA_D3D backbuffer_bmp_extra;

   /* Contains the target video bitmap for this display. */
   ALLEGRO_BITMAP* target_bitmap;

   bool device_lost;
   bool suppress_lost_events;

   bool faux_fullscreen;

   bool supports_separate_alpha_blend;

   TCHAR *device_name;

   int format;
   D3DFORMAT depth_stencil_format;
   int samples;
   bool single_buffer;
   bool vsync;

   int blender_state_op;
   int blender_state_src;
   int blender_state_dst;
   int blender_state_alpha_op;
   int blender_state_alpha_src;
   int blender_state_alpha_dst;

   IDirect3DIndexBuffer9 *loop_index_buffer;

   RECT scissor_state;

#ifdef ALLEGRO_CFG_SHADER_HLSL
   LPD3DXEFFECT effect;
#endif
   LPDIRECT3DVERTEXSHADER9 primitives_shader;

   void *icbm_hdr; /* ICBM: HDR output state (src/win/d3d_hdr_icbm.inc) */
} ALLEGRO_DISPLAY_D3D;


AL_FUNC(void, _al_d3d_set_blender, (ALLEGRO_DISPLAY_D3D *disp));
AL_FUNC(void, _al_set_d3d_sampler_state, (IDirect3DDevice9* device,
   int sampler, ALLEGRO_BITMAP* bitmap, bool prim_default));

void _al_d3d_destroy_bitmap(ALLEGRO_BITMAP *bitmap);
/* ICBM: Direct3D 9Ex has no managed pool (src/win/d3d_hdr_icbm.inc). */
D3DPOOL _al_d3d_icbm_managed_pool(void);
DWORD _al_d3d_icbm_managed_texture_usage(void);
bool _al_d3d_icbm_is_9ex(void); /* ICBM: the Direct3D object (and so the device) is a 9Ex one */
bool _al_d3d_icbm_lean(int format, int flags); /* ICBM: a bitmap of these keeps no RAM copies (src/win/d3d_bmp_icbm.inc) */
void _al_d3d_update_render_state(ALLEGRO_DISPLAY *display);

bool _al_hlsl_set_projview_matrix(LPD3DXEFFECT effect,
   const ALLEGRO_TRANSFORM *t);

#ifdef ALLEGRO_CFG_D3DX9
   typedef HRESULT (WINAPI *_ALLEGRO_D3DXLSFLSPROC)(LPDIRECT3DSURFACE9, const PALETTEENTRY*,
      const RECT*, LPDIRECT3DSURFACE9, const PALETTEENTRY*, const RECT*,
      DWORD, D3DCOLOR);

   typedef HRESULT (WINAPI *_ALLEGRO_D3DXCREATEEFFECTPROC)(LPDIRECT3DDEVICE9, LPCVOID, UINT,
      CONST D3DXMACRO*, LPD3DXINCLUDE, DWORD, LPD3DXEFFECTPOOL, LPD3DXEFFECT*,
      LPD3DXBUFFER*);

   bool _al_load_d3dx9_module();
   void _al_unload_d3dx9_module();

   extern _ALLEGRO_D3DXLSFLSPROC _al_imp_D3DXLoadSurfaceFromSurface;
   extern _ALLEGRO_D3DXCREATEEFFECTPROC _al_imp_D3DXCreateEffect;
#endif

#ifdef __cplusplus
}
#endif

#endif
