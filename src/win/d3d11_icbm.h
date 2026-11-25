/*
 *    ICBM extension: Direct3D 11 display driver (experimental).
 *
 *    A display driver next to the Direct3D 9 one, picked with
 *    al_set_new_display_d3d11(true) (or [graphics] driver = d3d11) together
 *    with ALLEGRO_DIRECT3D. It always runs the programmable pipeline: the
 *    display's default shader is Allegro's default HLSL shader compiled for
 *    shader model 4 (D3DCompile in Direct3D 9 compatibility mode), and user
 *    HLSL shaders written for the Direct3D 9 driver (vs_main / ps_main,
 *    sampler_state, the technique block ignored) compile the same way.
 *
 *    Bitmaps keep no RAM copy (like the Direct3D 9Ex lean bitmaps): a lock
 *    reads back through a staging texture and an unlock uploads the region.
 *    Nothing is lost on a device reset in Direct3D 11, so there is no backup.
 *
 *    Files: d3d11_disp_icbm.cpp (display, window, swap chain, states,
 *    drawing, primitives, buffers), d3d11_bmp_icbm.cpp (bitmaps),
 *    d3d11_shader_icbm.cpp (shaders).
 */

#ifndef __al_included_allegro5_d3d11_icbm_h
#define __al_included_allegro5_d3d11_icbm_h

/* As in d3d_hdr_icbm.inc: the Windows SDK's DXGI first; with the DirectX SDK
 * (June 2010) on the include path its d3d11.h is found next and redefines a
 * few error codes winerror.h already has (same values). */
#include <windows.h>
#ifdef _MSC_VER
   #pragma warning(push)
   #pragma warning(disable: 4005)
#endif
#include <dxgi1_6.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#ifdef _MSC_VER
   #pragma warning(pop)
#endif

/* not in the DirectX SDK (June 2010) headers */
#define ICBM_D3D_FEATURE_LEVEL_11_1 ((D3D_FEATURE_LEVEL)0xb100)

#include "allegro5/allegro.h"
#include "allegro5/allegro_direct3d.h"
#include "allegro5/internal/aintern_bitmap.h"
#include "allegro5/internal/aintern_display.h"
#include "allegro5/internal/aintern_shader.h"
#include "allegro5/internal/aintern_primitives.h"
#include "allegro5/platform/aintwin.h"

#include <vector>
#include <string>

#define ICBM_D3D11_MAX_TEX 16

struct ALLEGRO_DISPLAY_D3D11;

typedef struct ALLEGRO_BITMAP_EXTRA_D3D11
{
   ID3D11Texture2D *tex;
   ID3D11ShaderResourceView *srv;
   ID3D11RenderTargetView *rtv;
   ID3D11Texture2D *depth_tex;
   ID3D11DepthStencilView *dsv;
   DXGI_FORMAT dxgi_format;
   int texture_format;        /* the Allegro format of tex (may differ from the bitmap's) */
   bool is_backbuffer;
   bool mipmaps_dirty;
   int mip_levels;
   struct ALLEGRO_DISPLAY_D3D11 *display;
   /* lock */
   ID3D11Texture2D *staging;
   int staging_w, staging_h;
   unsigned char *lock_buffer; /* the region in texture_format while locked */
   int lock_pitch;
} ALLEGRO_BITMAP_EXTRA_D3D11;

/* One constant buffer of a shader stage, with its CPU copy. */
struct ICBM_D3D11_CBUF
{
   ID3D11Buffer *buf;
   std::vector<unsigned char> data;
   UINT slot;
   bool dirty;
};

/* A variable of a constant buffer. */
struct ICBM_D3D11_VAR
{
   std::string name;
   unsigned hash;      /* of the name (write_var) */
   int stage;          /* 0 vertex, 1 pixel */
   int cb;             /* index into cbufs[stage] */
   UINT offset, size;
   UINT rows, cols, elements;
   D3D_SHADER_VARIABLE_CLASS cls;
   D3D_SHADER_VARIABLE_TYPE type;
};

/* A texture or sampler binding of a stage. */
struct ICBM_D3D11_RES
{
   std::string name;
   int stage;
   D3D_SHADER_INPUT_TYPE type;
   UINT slot;
};

/* A D3D9 effects sampler: "sampler2D s = sampler_state { Texture = <t>;
 * AddressU = Wrap; MinFilter = LINEAR; ... }". The states it names win over
 * the bitmap's, as the effect's BeginPass set them after Allegro's. -1: not
 * named. */
struct ICBM_D3D11_SAMPLER_INFO
{
   std::string sampler, texture;
   int address_u, address_v;   /* D3D11_TEXTURE_ADDRESS_MODE */
   int min, mag, mip;          /* 0 point, 1 linear; mip 2 = none */
};

/* One texture name in one stage: compatibility mode gives a D3D9 sampler
 * (sampler2D s) a texture and a sampler of that name, numbered apart (in
 * water_effect_f the texture of NoiseSampler is t1, its sampler s0). */
struct ICBM_D3D11_BINDING
{
   int stage;
   int name;       /* index into bind_names */
   int tex_slot;   /* -1 none */
   int smp_slot;   /* -1 none */
   int info;       /* index into samplers (its sampler_state), -1 none */
};

struct ICBM_D3D11_LAYOUT
{
   const ALLEGRO_VERTEX_DECL *decl;
   uintptr_t serial;            /* decl->d3d_decl: a number given at creation */
   ID3D11InputLayout *layout;   /* NULL: the decl cannot feed this shader */
   bool uses_zero_stream;
   ID3D11VertexShader *vs;      /* the vertex stage drawn with it (s->vs or an integer-input variant) */
};

/* A vertex stage for a decl with integer elements (SHORT_2/4, UBYTE_4 not
 * normalized): D3D9 read them as floats of their values; Direct3D 11 has no
 * such format, so vs_main is wrapped to take them as int/uint and convert. */
struct ICBM_D3D11_VSVAR
{
   std::string key;             /* "TEXCOORD0=int;TEXCOORD3=uint;" */
   ID3D11VertexShader *vs;      /* NULL: could not be made (the plain one used) */
   ID3DBlob *code;
};

typedef struct ALLEGRO_SHADER_D3D11
{
   ALLEGRO_SHADER shader;
   struct ALLEGRO_DISPLAY_D3D11 *display;
   ID3D11VertexShader *vs;
   ID3D11PixelShader *ps;
   ID3DBlob *vs_code;
   std::vector<ICBM_D3D11_CBUF> *cbufs[2];
   std::vector<ICBM_D3D11_VAR> *vars;
   std::vector<ICBM_D3D11_RES> *res;
   /* D3D9 effects syntax: the sampler_state blocks */
   std::vector<ICBM_D3D11_SAMPLER_INFO> *samplers;
   /* textures by name: bind_names (the sampler's name in D3D9 syntax), the
    * bitmap set for each (al_set_shader_sampler), their slots per stage */
   std::vector<ICBM_D3D11_BINDING> *bindings;
   std::vector<std::string> *bind_names;
   std::vector<ALLEGRO_BITMAP *> *user_bmp;
   int drawn;          /* bind_names index of al_tex (the drawn bitmap), -1 none */
   bool drawn_guess;   /* no al_tex: the sampler in slot 0 (D3D9's stage 0), unless the shader's own texture is set */
   /* the alpha test (d3d11_shader_icbm.cpp): the pixel stage again, ps_main
    * wrapped to discard what fails the test; made at its first use */
   std::string *ps_src;
   ID3D11PixelShader *ps_alpha;
   int ps_alpha_state;   /* 0 not tried, 1 made, -1 cannot be made */
   std::vector<ICBM_D3D11_LAYOUT> *layouts;
   std::vector<ICBM_D3D11_VSVAR> *vs_vars;
   std::string *vs_src;
   /* Textures set with al_set_shader_sampler, by stage and slot. */
   /* the driver's per-draw uniforms (ICBM_D3D11_SV_*): index in vars per stage, -1 none */
   int std_var[7][2];
} ALLEGRO_SHADER_D3D11;

/* What the monitor showing the window can do (as ICBM_HDR_MONITOR). */
struct ICBM_D3D11_MONITOR
{
   HMONITOR monitor;
   bool hdr;           /* Windows HDR is on for it */
   float sdr_white;    /* nits */
   float max_nits;
   bool max_reported;  /* max_nits is the monitor's own, not the 1000 guess */
};

struct ICBM_D3D11_BLEND_KEY
{
   int op, src, dst, aop, asrc, adst, mask;
   ID3D11BlendState *state;
};

struct ICBM_D3D11_DEPTH_KEY
{
   int test, func, write;
   ID3D11DepthStencilState *state;
};

struct ICBM_D3D11_SAMPLER_KEY
{
   int filter, wrap_u, wrap_v, no_mips;
   ID3D11SamplerState *state;
};

typedef struct ALLEGRO_DISPLAY_D3D11
{
   ALLEGRO_DISPLAY_WIN win_display; /* must be first */

   ID3D11Device *dev;
   ID3D11DeviceContext *ctx;
   IDXGISwapChain *swap;
   D3D_FEATURE_LEVEL level;
   bool flip_model;
   bool allow_tearing;
   int vsync;                      /* ALLEGRO_VSYNC: 0 default, 1 on, 2 off */
   bool occluded;
   /* the device removed (GPU reset, driver updated or crashed, adapter
    * gone): 1 from the first call that reports it, for good */
   volatile LONG removed;
   HRESULT removed_reason;

   ALLEGRO_BITMAP *backbuffer;
   DXGI_FORMAT bb_format;
   int depth_bits;

   /* streaming vertex/index ring buffers */
   ID3D11Buffer *vb_ring;
   UINT vb_ring_size, vb_ring_pos;
   ID3D11Buffer *ib_ring;
   UINT ib_ring_size, ib_ring_pos;
   ID3D11Buffer *zero_vb;          /* zeros for vertex inputs a decl lacks */

   ID3D11RasterizerState *rasterizer;
   std::vector<ICBM_D3D11_BLEND_KEY> *blend_states;
   std::vector<ICBM_D3D11_DEPTH_KEY> *depth_states;
   std::vector<ICBM_D3D11_SAMPLER_KEY> *samplers;

   /* current state */
   ALLEGRO_BITMAP *target;          /* the target as set (may be a sub-bitmap) */
   ALLEGRO_SHADER_D3D11 *shader;    /* the shader in use */
   ID3D11BlendState *cur_blend;
   float cur_blend_factor[4];
   ID3D11DepthStencilState *cur_depth;
   D3D11_RECT cur_scissor;
   /* what is bound, to skip binding it again */
   ID3D11VertexShader *cur_vs;
   ID3D11PixelShader *cur_ps;
   ID3D11InputLayout *cur_layout;
   int cur_topology;
   ID3D11Buffer *cur_cb[2][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
   ID3D11ShaderResourceView *cur_srv[2][ICBM_D3D11_MAX_TEX];
   ID3D11SamplerState *cur_smp[2][ICBM_D3D11_MAX_TEX];
   bool zero_bound;

   /* HDR (d3d11_hdr_icbm.cpp): the backbuffer bitmap is an FP16 texture,
    * the swap chain FP16 (scRGB) or 10-bit (HDR10) */
   int hdr_requested;              /* mode asked for at creation */
   int hdr_mode;                   /* ALLEGRO_HDR_SCRGB / _HDR10 while on, else OFF */
   bool hdr_shown;                 /* HDR output now (else SDR) */
   volatile bool hdr_enabled;      /* al_set_display_hdr_enabled() */
   float hdr_user_white, hdr_user_max;  /* al_set_display_hdr_levels(), 0 = the monitor's */
   float hdr_levels[4];            /* sdr_white, max_nits, knee, hdr10: the output shader's */
   bool hdr_levels_dirty;
   ICBM_D3D11_MONITOR hdr_cur;     /* drawing thread's copy */
   ICBM_D3D11_MONITOR hdr_output;  /* the window thread's checks, under hdr_cs */
   volatile bool hdr_output_changed;
   volatile bool hdr_check_requested;
   double hdr_last_check, hdr_recheck_at;  /* window thread */
   CRITICAL_SECTION hdr_cs;
   bool hdr_cs_ready;
   ID3D11RenderTargetView *sc_rtv;  /* the swap chain's buffer */
   ID3D11VertexShader *hdr_vs;
   ID3D11PixelShader *hdr_ps;
   ID3D11Buffer *hdr_cb;

   /* the alpha test's function and reference for the pixel stage (b13) */
   ID3D11Buffer *alpha_cb;
   float alpha_cb_data[4];
} ALLEGRO_DISPLAY_D3D11;

/* d3d11_disp_icbm.cpp */
ALLEGRO_DISPLAY_D3D11 *_al_d3d11_display_of(ALLEGRO_BITMAP *bitmap);
void _al_d3d11_flush(ALLEGRO_DISPLAY_D3D11 *d);
ID3D11SamplerState *_al_d3d11_sampler_for(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *bmp,
   const ICBM_D3D11_SAMPLER_INFO *ov);
void _al_d3d11_apply_scissor(ALLEGRO_DISPLAY_D3D11 *d);
bool _al_d3d11_is_d3d11_display(ALLEGRO_DISPLAY *display);
void _al_d3d11_check_removed(ALLEGRO_DISPLAY_D3D11 *d, HRESULT hr, const char *where);
/* _al_d3d11_device_removed: aintwin.h (C linkage, for d3d_disp.cpp) */

/* Flushes the display's vertex cache only on a thread that has the display
 * current (the one drawing): a lock on a worker thread must not touch it. */
static inline void _al_d3d11_flush_if_current(ALLEGRO_DISPLAY_D3D11 *d)
{
   if (al_get_current_display() == (ALLEGRO_DISPLAY *)d)
      _al_d3d11_flush(d);
}

/* d3d11_bmp_icbm.cpp */
ALLEGRO_BITMAP *_al_d3d11_create_bitmap(ALLEGRO_DISPLAY *d, int w, int h, int format, int flags);
ALLEGRO_BITMAP *_al_d3d11_create_backbuffer(ALLEGRO_DISPLAY_D3D11 *d);
bool _al_d3d11_backbuffer_attach(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_backbuffer_detach(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_destroy_bitmap_resources(ALLEGRO_BITMAP *bitmap);
ALLEGRO_BITMAP_INTERFACE *_al_bitmap_d3d11_driver(void);
DXGI_FORMAT _al_d3d11_dxgi_format(ALLEGRO_DISPLAY_D3D11 *d, int format, int *texture_format);
bool _al_d3d11_bitmap_depth(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *bitmap);

static inline ALLEGRO_BITMAP_EXTRA_D3D11 *_al_d3d11_extra(ALLEGRO_BITMAP *bitmap)
{
   if (bitmap->parent)
      bitmap = bitmap->parent;
   return (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
}

enum { ICBM_D3D11_SV_PROJVIEW, ICBM_D3D11_SV_USE_TEX, ICBM_D3D11_SV_USE_TEX_MATRIX, ICBM_D3D11_SV_TEX_MATRIX,
   ICBM_D3D11_SV_ALPHA_TEST, ICBM_D3D11_SV_ALPHA_FUNC, ICBM_D3D11_SV_ALPHA_VAL };

/* Binding caches: forget the textures (a new render target unbinds its own
 * views) or everything. */
static inline void _al_d3d11_forget_textures(ALLEGRO_DISPLAY_D3D11 *d)
{
   memset(d->cur_srv, 0xFF, sizeof(d->cur_srv));
}

static inline void _al_d3d11_forget_bindings(ALLEGRO_DISPLAY_D3D11 *d)
{
   d->cur_vs = (ID3D11VertexShader *)(intptr_t)-1;
   d->cur_ps = (ID3D11PixelShader *)(intptr_t)-1;
   d->cur_layout = (ID3D11InputLayout *)(intptr_t)-1;
   d->cur_topology = -1;
   memset(d->cur_cb, 0xFF, sizeof(d->cur_cb));
   memset(d->cur_srv, 0xFF, sizeof(d->cur_srv));
   memset(d->cur_smp, 0xFF, sizeof(d->cur_smp));
   d->zero_bound = false;
   d->cur_blend = NULL;
   d->cur_depth = NULL;
}

/* d3d11_hdr_icbm.cpp */
int _al_d3d11_hdr_requested(void);
DXGI_FORMAT _al_d3d11_hdr_swap_format(int mode);
bool _al_d3d11_hdr_setup(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_hdr_release(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_hdr_destroy(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_hdr_output(ALLEGRO_DISPLAY_D3D11 *d);
void _al_d3d11_hdr_window_thread(ALLEGRO_DISPLAY_D3D11 *d);
/* for d3d_hdr_icbm.inc: the HDR API on a Direct3D 11 display */
void _al_d3d11_hdr_window_message(ALLEGRO_DISPLAY *display, UINT message);
int _al_d3d11_hdr_mode(ALLEGRO_DISPLAY *display);
void _al_d3d11_hdr_set_enabled(ALLEGRO_DISPLAY *display, bool enabled);
void _al_d3d11_hdr_get_levels(ALLEGRO_DISPLAY *display, float *sdr_white_nits, float *max_nits);
void _al_d3d11_hdr_set_levels(ALLEGRO_DISPLAY *display, float sdr_white_nits, float max_nits);
/* from d3d_hdr_icbm.inc: the Direct3D 9 path's mode request, monitor query and output shader */
int _al_icbm_hdr_new_mode(void);
bool _al_icbm_hdr_any_monitor(void);
bool _al_icbm_hdr_query(HMONITOR monitor, bool *hdr, float *sdr_white, float *max_nits, bool *max_reported);
const char *_al_icbm_hdr_output_shader(void);

/* d3d11_shader_icbm.cpp */
ALLEGRO_SHADER *_al_create_shader_d3d11(ALLEGRO_SHADER_PLATFORM platform);
void _al_d3d11_shader_prepare_draw(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_SHADER_D3D11 *s,
   ALLEGRO_BITMAP *texture, const float *tex_matrix);
ID3D11InputLayout *_al_d3d11_shader_layout(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_SHADER_D3D11 *s,
   const ALLEGRO_VERTEX_DECL *decl, bool *uses_zero_stream);
pD3DCompile _al_d3d11_compiler(void);

#endif

/* vim: set sts=3 sw=3 et: */
