/*
 *    ICBM extension: Direct3D 11 display driver - display, drawing,
 *    primitives and buffers.
 *
 *    Chosen with al_set_new_display_d3d11(true) and ALLEGRO_DIRECT3D (or
 *    [graphics] driver = d3d11 in allegro5.cfg); a display that cannot be made
 *    with Direct3D 11 is made by the Direct3D 9 driver instead.
 *
 *    The window lives in its own thread, as with the WGL driver; the device,
 *    the immediate context and the swap chain are used by the drawing thread.
 *    ALLEGRO_FULLSCREEN becomes ALLEGRO_FULLSCREEN_WINDOW (no exclusive mode).
 *    The swap chain uses the flip model (FLIP_DISCARD, else FLIP_SEQUENTIAL)
 *    and the blt model only where neither exists; without vsync it presents
 *    with tearing allowed when DXGI offers it.
 *
 *    allegro5.cfg, section [d3d11]: swap_effect = flip_discard |
 *    flip_sequential | discard (the default is the first that works);
 *    debug = true (the debug layer, if the SDK layers are installed);
 *    buffers = 2..4 (flip model back buffers, default 2).
 *
 *    A removed device (the GPU reset after a hang, the driver updated or
 *    crashed, the adapter disabled or gone) does not come back: every call
 *    fails from then on and the textures hold nothing. The first call that
 *    reports it (the flip checks the device's removal reason every frame)
 *    sends ALLEGRO_EVENT_DISPLAY_LOST once, al_is_d3d_device_lost() answers
 *    true for good, the flip presents nothing and locks reading a bitmap get
 *    zeros instead of failing. The program destroys the display and makes a
 *    new one (a new device, on another adapter if this one is gone).
 */

#include "d3d11_icbm.h"

#include "allegro5/internal/aintern_system.h"
#include "allegro5/internal/aintern_prim_soft.h"
#include "allegro5/internal/aintern_memblit.h"
#include "allegro5/platform/aintwin.h"
#include "allegro5/internal/aintern_wclipboard.h"

#include <process.h>
#include <float.h>

ALLEGRO_DEBUG_CHANNEL("d3d11")

static ALLEGRO_DISPLAY_INTERFACE vt;
static bool d3d11_wanted = false;
static HMODULE d3d11_dll = NULL;
static PFN_D3D11_CREATE_DEVICE create_device_fn = NULL;
static CRITICAL_SECTION buffer_cs;
static bool buffer_cs_ready = false;
static uintptr_t decl_serial = 0;

extern "C" ALLEGRO_DISPLAY_INTERFACE *_al_display_d3d_driver(void);
extern "C" ALLEGRO_DISPLAY_INTERFACE *_al_display_d3d11_driver(void);

typedef struct D3D11_WINDOW_PARAMETERS {
   ALLEGRO_DISPLAY_D3D11 *display;
   volatile bool init_failed;
   HANDLE AckEvent;
   int window_x, window_y;
   const char *window_title;
} D3D11_WINDOW_PARAMETERS;

/* A vertex or index buffer: the D3D11 buffer, a CPU copy for read-write
 * vertex buffers and every index buffer, and uploads waiting for the drawing
 * thread (an unlock on a thread without the display).
 * A write-only lock of the whole buffer (ICBM's explosion and scorch mark
 * buffers, tens of MB a frame, locked whole and written while drawn from the
 * other ones) maps a DYNAMIC twin with WRITE_DISCARD and hands its memory out,
 * as D3D9's lock does: no copies. Draws use the one written last (`active`).
 * The DEFAULT buffer of a DYNAMIC buffer without initial data is made at its
 * first lock of another kind (or draw), so one only ever locked whole has no
 * DEFAULT buffer. */
struct ICBM_D3D11_PENDING
{
   UINT offset;
   std::vector<unsigned char> data;
};

struct ICBM_D3D11_BUFFER
{
   ALLEGRO_DISPLAY_D3D11 *d;
   ID3D11Buffer *buf;      /* DEFAULT (NULL until needed, see above) */
   ID3D11Buffer *dyn;      /* DYNAMIC twin for whole write-only locks, NULL until one */
   ID3D11Buffer *active;   /* the one drawn from */
   UINT bind;
   unsigned char *shadow;
   unsigned char *temp;
   UINT bytes;
   bool dynamic;           /* made DYNAMIC or STREAM: whole write-only locks map dyn */
   bool mapped;            /* dyn is mapped (a whole write-only lock) */
   bool shadow_stale;      /* dyn was written directly: the CPU copy is older */
   std::vector<ICBM_D3D11_PENDING> pending;
};


/* --- public API ------------------------------------------------------- */

void al_set_new_display_d3d11(bool on)
{
   d3d11_wanted = on;
}

bool _al_icbm_d3d11_wanted(void)
{
   return d3d11_wanted;
}

bool al_get_display_d3d11(ALLEGRO_DISPLAY *display)
{
   return display && display->vt == &vt;
}

void *al_get_d3d11_device(ALLEGRO_DISPLAY *display)
{
   return al_get_display_d3d11(display) ? (void *)((ALLEGRO_DISPLAY_D3D11 *)display)->dev : NULL;
}

void *al_get_d3d11_context(ALLEGRO_DISPLAY *display)
{
   return al_get_display_d3d11(display) ? (void *)((ALLEGRO_DISPLAY_D3D11 *)display)->ctx : NULL;
}

void *al_get_d3d11_texture(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_DISPLAY *disp;
   if (!bitmap)
      return NULL;
   disp = _al_get_bitmap_display(bitmap);
   if (!al_get_display_d3d11(disp) || (al_get_bitmap_flags(bitmap) & ALLEGRO_MEMORY_BITMAP))
      return NULL;
   return _al_d3d11_extra(bitmap)->tex;
}

bool _al_d3d11_is_d3d11_display(ALLEGRO_DISPLAY *display)
{
   return al_get_display_d3d11(display);
}

/* Marks the device removed when `hr` says so (S_OK: asks the device for its
 * removal reason). Any thread; the event is sent once. */
void _al_d3d11_check_removed(ALLEGRO_DISPLAY_D3D11 *d, HRESULT hr, const char *where)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   HRESULT reason;

   if (!d || d->removed || !d->dev)
      return;
   if (hr == S_OK)
      hr = d->dev->GetDeviceRemovedReason();
   if (hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET && hr != DXGI_ERROR_DEVICE_HUNG &&
         hr != DXGI_ERROR_DRIVER_INTERNAL_ERROR)
      return;
   if (InterlockedExchange(&d->removed, 1) != 0)
      return;
   reason = d->dev->GetDeviceRemovedReason();
   d->removed_reason = FAILED(reason) ? reason : hr;
   ALLEGRO_ERROR("%s: device removed (0x%08X, reason 0x%08X)\n", where, (unsigned)hr, (unsigned)reason);

   _al_event_source_lock(&disp->es);
   if (_al_event_source_needs_to_generate_event(&disp->es)) {
      ALLEGRO_EVENT event;
      memset(&event, 0, sizeof(event));
      event.display.type = ALLEGRO_EVENT_DISPLAY_LOST;
      event.display.timestamp = al_get_time();
      _al_event_source_emit_event(&disp->es, &event);
   }
   _al_event_source_unlock(&disp->es);
}

/* For al_is_d3d_device_lost (d3d_disp.cpp). */
bool _al_d3d11_device_removed(ALLEGRO_DISPLAY *display)
{
   return al_get_display_d3d11(display) && ((ALLEGRO_DISPLAY_D3D11 *)display)->removed != 0;
}

ALLEGRO_DISPLAY_D3D11 *_al_d3d11_display_of(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_DISPLAY *disp = _al_get_bitmap_display(bitmap);
   return al_get_display_d3d11(disp) ? (ALLEGRO_DISPLAY_D3D11 *)disp : NULL;
}

/* For al_create_shader (src/shader.c): a shader for a Direct3D 11 display. */
ALLEGRO_SHADER *_al_icbm_d3d11_create_shader(ALLEGRO_SHADER_PLATFORM platform)
{
   ALLEGRO_DISPLAY *display = al_get_current_display();

   if (!al_get_display_d3d11(display))
      return NULL;
   if (platform != ALLEGRO_SHADER_HLSL && platform != ALLEGRO_SHADER_HLSL_MINIMAL &&
         platform != ALLEGRO_SHADER_HLSL_SM_3_0)
      return NULL;
   return _al_create_shader_d3d11(platform);
}


/* --- helpers ---------------------------------------------------------- */

static const char *cfg(const char *key)
{
   ALLEGRO_CONFIG *c = al_get_system_config();
   return c ? al_get_config_value(c, "d3d11", key) : NULL;
}

static bool load_d3d11(void)
{
   if (!buffer_cs_ready) {
      InitializeCriticalSection(&buffer_cs);
      buffer_cs_ready = true;
   }
   if (!d3d11_dll) {
      d3d11_dll = LoadLibraryA("d3d11.dll");
      if (d3d11_dll)
         create_device_fn = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(d3d11_dll, "D3D11CreateDevice");
   }
   return create_device_fn != NULL && _al_d3d11_compiler() != NULL;
}

void _al_d3d11_flush(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   if (disp->num_cache_vertices > 0)
      disp->vt->flush_vertex_cache(disp);
}

static ALLEGRO_BITMAP *root_of(ALLEGRO_BITMAP *b)
{
   return b->parent ? b->parent : b;
}


/* Scissor = the target's clipping rectangle, in the root bitmap. */
void _al_d3d11_apply_scissor(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_BITMAP *t = d->target;
   ALLEGRO_BITMAP *root;
   D3D11_RECT r;

   if (!t)
      return;
   _al_d3d11_flush(d);
   root = root_of(t);
   r.left = t->cl + (t->parent ? t->xofs : 0);
   r.top = t->ct + (t->parent ? t->yofs : 0);
   r.right = t->cr_excl + (t->parent ? t->xofs : 0);
   r.bottom = t->cb_excl + (t->parent ? t->yofs : 0);
   if (r.left < 0) r.left = 0;
   if (r.top < 0) r.top = 0;
   if (r.right > root->w) r.right = root->w;
   if (r.bottom > root->h) r.bottom = root->h;
   if (r.right < r.left) r.right = r.left;
   if (r.bottom < r.top) r.bottom = r.top;
   d->ctx->RSSetScissorRects(1, &r);
   d->cur_scissor = r;
}


static void set_viewport(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_BITMAP *t = d->target;
   D3D11_VIEWPORT vp;

   if (!t)
      return;
   vp.TopLeftX = (FLOAT)(t->parent ? t->xofs : 0);
   vp.TopLeftY = (FLOAT)(t->parent ? t->yofs : 0);
   vp.Width = (FLOAT)t->w;
   vp.Height = (FLOAT)t->h;
   vp.MinDepth = 0.0f;
   vp.MaxDepth = 1.0f;
   d->ctx->RSSetViewports(1, &vp);
}


/* Binds the target's render target, depth buffer, viewport and scissor. */
static void bind_target(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_BITMAP *t = d->target;
   ALLEGRO_BITMAP_EXTRA_D3D11 *e;

   if (!t)
      return;
   e = _al_d3d11_extra(t);
   if (!e || !e->rtv)
      return;
   d->ctx->OMSetRenderTargets(1, &e->rtv, e->dsv);
   _al_d3d11_forget_textures(d); /* views of the new target were unbound */
   if (e->mip_levels > 1)
      e->mipmaps_dirty = true;
   set_viewport(d);
   _al_d3d11_apply_scissor(d);
}


static D3D11_BLEND blend_factor(int f, bool alpha)
{
   switch (f) {
      case ALLEGRO_ZERO: return D3D11_BLEND_ZERO;
      case ALLEGRO_ONE: return D3D11_BLEND_ONE;
      case ALLEGRO_ALPHA: return D3D11_BLEND_SRC_ALPHA;
      case ALLEGRO_INVERSE_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
      case ALLEGRO_SRC_COLOR: return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
      case ALLEGRO_DEST_COLOR: return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
      case ALLEGRO_INVERSE_SRC_COLOR: return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
      case ALLEGRO_INVERSE_DEST_COLOR: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
      case ALLEGRO_CONST_COLOR: return D3D11_BLEND_BLEND_FACTOR;
      case ALLEGRO_INVERSE_CONST_COLOR: return D3D11_BLEND_INV_BLEND_FACTOR;
   }
   return D3D11_BLEND_ONE;
}

static D3D11_BLEND_OP blend_op(int op)
{
   switch (op) {
      case ALLEGRO_SRC_MINUS_DEST: return D3D11_BLEND_OP_SUBTRACT;
      case ALLEGRO_DEST_MINUS_SRC: return D3D11_BLEND_OP_REV_SUBTRACT;
      case ALLEGRO_MIN: return D3D11_BLEND_OP_MIN;
      case ALLEGRO_MAX: return D3D11_BLEND_OP_MAX;
   }
   return D3D11_BLEND_OP_ADD;
}

static ID3D11BlendState *blend_state(ALLEGRO_DISPLAY_D3D11 *d, int op, int src, int dst,
   int aop, int asrc, int adst, int mask)
{
   std::vector<ICBM_D3D11_BLEND_KEY> &v = *d->blend_states;
   ICBM_D3D11_BLEND_KEY k;
   D3D11_BLEND_DESC bd;
   size_t i;

   for (i = 0; i < v.size(); i++) {
      if (v[i].op == op && v[i].src == src && v[i].dst == dst && v[i].aop == aop &&
            v[i].asrc == asrc && v[i].adst == adst && v[i].mask == mask)
         return v[i].state;
   }
   memset(&bd, 0, sizeof(bd));
   bd.RenderTarget[0].BlendEnable = TRUE;
   bd.RenderTarget[0].BlendOp = blend_op(op);
   bd.RenderTarget[0].SrcBlend = blend_factor(src, false);
   bd.RenderTarget[0].DestBlend = blend_factor(dst, false);
   bd.RenderTarget[0].BlendOpAlpha = blend_op(aop);
   bd.RenderTarget[0].SrcBlendAlpha = blend_factor(asrc, true);
   bd.RenderTarget[0].DestBlendAlpha = blend_factor(adst, true);
   bd.RenderTarget[0].RenderTargetWriteMask = (UINT8)(mask & 0xF);
   k.op = op; k.src = src; k.dst = dst; k.aop = aop; k.asrc = asrc; k.adst = adst; k.mask = mask;
   k.state = NULL;
   d->dev->CreateBlendState(&bd, &k.state);
   v.push_back(k);
   return k.state;
}

static D3D11_COMPARISON_FUNC compare_func(int f)
{
   switch (f) {
      case ALLEGRO_RENDER_NEVER: return D3D11_COMPARISON_NEVER;
      case ALLEGRO_RENDER_ALWAYS: return D3D11_COMPARISON_ALWAYS;
      case ALLEGRO_RENDER_LESS: return D3D11_COMPARISON_LESS;
      case ALLEGRO_RENDER_EQUAL: return D3D11_COMPARISON_EQUAL;
      case ALLEGRO_RENDER_LESS_EQUAL: return D3D11_COMPARISON_LESS_EQUAL;
      case ALLEGRO_RENDER_GREATER: return D3D11_COMPARISON_GREATER;
      case ALLEGRO_RENDER_NOT_EQUAL: return D3D11_COMPARISON_NOT_EQUAL;
      case ALLEGRO_RENDER_GREATER_EQUAL: return D3D11_COMPARISON_GREATER_EQUAL;
   }
   return D3D11_COMPARISON_LESS;
}

static ID3D11DepthStencilState *depth_state(ALLEGRO_DISPLAY_D3D11 *d, int test, int func, int write)
{
   std::vector<ICBM_D3D11_DEPTH_KEY> &v = *d->depth_states;
   ICBM_D3D11_DEPTH_KEY k;
   D3D11_DEPTH_STENCIL_DESC dd;
   size_t i;

   if (!test)
      func = write = 0;
   for (i = 0; i < v.size(); i++) {
      if (v[i].test == test && v[i].func == func && v[i].write == write)
         return v[i].state;
   }
   memset(&dd, 0, sizeof(dd));
   dd.DepthEnable = test ? TRUE : FALSE;
   dd.DepthWriteMask = write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
   dd.DepthFunc = compare_func(func);
   dd.StencilEnable = FALSE;
   k.test = test; k.func = func; k.write = write; k.state = NULL;
   d->dev->CreateDepthStencilState(&dd, &k.state);
   v.push_back(k);
   return k.state;
}

static D3D11_TEXTURE_ADDRESS_MODE address_mode(ALLEGRO_BITMAP_WRAP w, bool prim)
{
   switch (w) {
      case ALLEGRO_BITMAP_WRAP_REPEAT: return D3D11_TEXTURE_ADDRESS_WRAP;
      case ALLEGRO_BITMAP_WRAP_CLAMP: return D3D11_TEXTURE_ADDRESS_CLAMP;
      case ALLEGRO_BITMAP_WRAP_MIRROR: return D3D11_TEXTURE_ADDRESS_MIRROR;
      default: break;
   }
   return prim ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
}

static bool drawing_prims = false;

/* The bitmap's filtering and wrapping, with what the shader's sampler_state
 * names instead (ov, may be NULL). */
ID3D11SamplerState *_al_d3d11_sampler_for(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *bmp,
   const ICBM_D3D11_SAMPLER_INFO *ov)
{
   std::vector<ICBM_D3D11_SAMPLER_KEY> &v = *d->samplers;
   int filter = 0, wu = D3D11_TEXTURE_ADDRESS_CLAMP, wv = D3D11_TEXTURE_ADDRESS_CLAMP;
   int no_mips = 0;
   ICBM_D3D11_SAMPLER_KEY k;
   D3D11_SAMPLER_DESC sd;
   size_t i;

   if (bmp) {
      int flags = al_get_bitmap_flags(bmp);
      ALLEGRO_BITMAP_WRAP u, w;
      _al_get_bitmap_wrap(bmp, &u, &w);
      if (flags & ALLEGRO_MIN_LINEAR) filter |= 0x10;
      if (flags & ALLEGRO_MAG_LINEAR) filter |= 0x04;
      if (flags & ALLEGRO_MIPMAP) filter |= 0x01;
      wu = address_mode(u, drawing_prims);
      wv = address_mode(w, drawing_prims);
   }
   if (ov) {
      if (ov->address_u >= 0) wu = ov->address_u;
      if (ov->address_v >= 0) wv = ov->address_v;
      if (ov->min >= 0) filter = (filter & ~0x10) | (ov->min ? 0x10 : 0);
      if (ov->mag >= 0) filter = (filter & ~0x04) | (ov->mag ? 0x04 : 0);
      if (ov->mip >= 0) {
         filter = (filter & ~0x01) | (ov->mip == 1 ? 0x01 : 0);
         no_mips = ov->mip == 2;
      }
   }
   for (i = 0; i < v.size(); i++) {
      if (v[i].filter == filter && v[i].wrap_u == wu && v[i].wrap_v == wv && v[i].no_mips == no_mips)
         return v[i].state;
   }
   memset(&sd, 0, sizeof(sd));
   sd.Filter = (D3D11_FILTER)filter;
   sd.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)wu;
   sd.AddressV = (D3D11_TEXTURE_ADDRESS_MODE)wv;
   sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
   sd.MaxAnisotropy = 1;
   sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
   sd.MinLOD = 0;
   sd.MaxLOD = no_mips ? 0.0f : D3D11_FLOAT32_MAX;  /* D3D9 MipFilter NONE: the top level only */
   k.filter = filter; k.wrap_u = wu; k.wrap_v = wv; k.no_mips = no_mips; k.state = NULL;
   d->dev->CreateSamplerState(&sd, &k.state);
   v.push_back(k);
   return k.state;
}


/* Appends `bytes` to a dynamic ring buffer; returns the offset, or ~0u. */
static UINT ring_upload(ALLEGRO_DISPLAY_D3D11 *d, ID3D11Buffer **ring, UINT *size, UINT *pos,
   const void *data, UINT bytes, UINT bind)
{
   D3D11_MAPPED_SUBRESOURCE m;
   D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
   UINT off;

   if (bytes == 0)
      return ~0u;
   if (!*ring || bytes > *size) {
      D3D11_BUFFER_DESC bd;
      UINT want = *size ? *size : 4u << 20;
      while (want < bytes)
         want *= 2;
      if (*ring)
         (*ring)->Release();
      *ring = NULL;
      memset(&bd, 0, sizeof(bd));
      bd.ByteWidth = want;
      bd.Usage = D3D11_USAGE_DYNAMIC;
      bd.BindFlags = bind;
      bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      if (FAILED(d->dev->CreateBuffer(&bd, NULL, ring)))
         return ~0u;
      *size = want;
      *pos = want; /* forces a discard */
   }
   off = (*pos + 15) & ~15u;
   if (off + bytes > *size) {
      mode = D3D11_MAP_WRITE_DISCARD;
      off = 0;
   }
   if (FAILED(d->ctx->Map(*ring, 0, mode, 0, &m)))
      return ~0u;
   memcpy((unsigned char *)m.pData + off, data, bytes);
   d->ctx->Unmap(*ring, 0);
   *pos = off + bytes;
   return off;
}


static D3D11_PRIMITIVE_TOPOLOGY topology(int type)
{
   switch (type) {
      case ALLEGRO_PRIM_POINT_LIST: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
      case ALLEGRO_PRIM_LINE_LIST: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
      case ALLEGRO_PRIM_LINE_STRIP:
      case ALLEGRO_PRIM_LINE_LOOP: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
      case ALLEGRO_PRIM_TRIANGLE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
      case ALLEGRO_PRIM_TRIANGLE_LIST:
      case ALLEGRO_PRIM_TRIANGLE_FAN: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
   }
   return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

static int prim_count(int type, int n)
{
   switch (type) {
      case ALLEGRO_PRIM_POINT_LIST: return n;
      case ALLEGRO_PRIM_LINE_LIST: return n / 2;
      case ALLEGRO_PRIM_LINE_STRIP: return n > 1 ? n - 1 : 0;
      case ALLEGRO_PRIM_LINE_LOOP: return n > 1 ? n : 0;
      case ALLEGRO_PRIM_TRIANGLE_LIST: return n / 3;
      case ALLEGRO_PRIM_TRIANGLE_STRIP:
      case ALLEGRO_PRIM_TRIANGLE_FAN: return n > 2 ? n - 2 : 0;
   }
   return 0;
}

static bool needs_indices(int type)
{
   return type == ALLEGRO_PRIM_TRIANGLE_FAN || type == ALLEGRO_PRIM_LINE_LOOP;
}

/* Index list for a fan (as a triangle list) or a loop (as a strip), from
 * `src` (NULL: first .. first + n - 1), each minus `base`. */
static void build_indices(int type, const int *src, int n, int first, int base, std::vector<UINT> &out)
{
   int k;
   out.clear();
#define IDX(i) ((UINT)((src ? src[i] : first + (i)) - base))
   if (type == ALLEGRO_PRIM_TRIANGLE_FAN) {
      for (k = 1; k + 1 < n; k++) {
         out.push_back(IDX(0));
         out.push_back(IDX(k));
         out.push_back(IDX(k + 1));
      }
   }
   else {
      if (type == ALLEGRO_PRIM_LINE_LOOP) {
         for (k = 0; k < n; k++)
            out.push_back(IDX(k));
         if (n > 1)
            out.push_back(IDX(0));
      }
      else {
         for (k = 0; k < n; k++)
            out.push_back(IDX(k));
      }
   }
#undef IDX
}


/* Texture matrix of the D3D9 driver: texture coordinates in pixels of the
 * (sub-)bitmap, or normalized to the sub-bitmap with ALLEGRO_PRIM_TEX_COORD. */
static void texture_matrix(ALLEGRO_BITMAP *texture, const ALLEGRO_VERTEX_DECL *decl, float m[16])
{
   ALLEGRO_BITMAP *root = root_of(texture);
   float tw = (float)root->w, th = (float)root->h;
   int i;

   for (i = 0; i < 16; i++)
      m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
   if (decl && !decl->elements[ALLEGRO_PRIM_TEX_COORD_PIXEL].attribute &&
         decl->elements[ALLEGRO_PRIM_TEX_COORD].attribute) {
      m[0] = (float)al_get_bitmap_width(texture) / tw;
      m[5] = (float)al_get_bitmap_height(texture) / th;
   }
   else {
      m[0] = 1.0f / tw;
      m[5] = 1.0f / th;
   }
   if (texture->parent) {
      m[8] = (float)texture->xofs / tw;
      m[9] = (float)texture->yofs / th;
   }
}


static ALLEGRO_SHADER_D3D11 *current_shader(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   if (d->shader)
      return d->shader;
   return (ALLEGRO_SHADER_D3D11 *)disp->default_shader;
}


/* All state for one draw. `opaque`: clear (copy, no depth, default shader). */
static bool prepare_draw(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *texture, const ALLEGRO_VERTEX_DECL *decl,
   bool prim, bool opaque)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   ALLEGRO_SHADER_D3D11 *s = opaque ? (ALLEGRO_SHADER_D3D11 *)disp->default_shader : current_shader(d);
   ID3D11BlendState *bs;
   ID3D11DepthStencilState *ds;
   ID3D11InputLayout *layout;
   float tm[16];
   float factor[4];
   bool zero;
   int mask = disp->render_state.write_mask;

   if (!s || !s->vs || !d->target)
      return false;

   if (opaque) {
      bs = blend_state(d, ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO, ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO, mask);
      ds = depth_state(d, 0, 0, 0);
      factor[0] = factor[1] = factor[2] = factor[3] = 0.0f;
   }
   else {
      int op, src, dst, aop, asrc, adst;
      ALLEGRO_COLOR c;
      al_get_separate_bitmap_blender(&op, &src, &dst, &aop, &asrc, &adst);
      bs = blend_state(d, op, src, dst, aop, asrc, adst, mask);
      c = al_get_bitmap_blend_color();
      factor[0] = c.r; factor[1] = c.g; factor[2] = c.b; factor[3] = c.a;
      ds = depth_state(d, disp->render_state.depth_test, disp->render_state.depth_function,
         (mask & ALLEGRO_MASK_DEPTH) ? 1 : 0);
   }
   if (bs != d->cur_blend || memcmp(factor, d->cur_blend_factor, sizeof(factor)) != 0) {
      d->ctx->OMSetBlendState(bs, factor, 0xFFFFFFFF);
      d->cur_blend = bs;
      memcpy(d->cur_blend_factor, factor, sizeof(factor));
   }
   if (ds != d->cur_depth) {
      d->ctx->OMSetDepthStencilState(ds, 0);
      d->cur_depth = ds;
   }

   drawing_prims = prim;
   if (texture && prim)
      texture_matrix(texture, decl, tm);
   _al_d3d11_shader_prepare_draw(d, s, texture, (texture && prim) ? tm : NULL);

   layout = _al_d3d11_shader_layout(d, s, decl, &zero);
   if (!layout)
      return false;
   if (d->cur_layout != layout) {
      d->ctx->IASetInputLayout(layout);
      d->cur_layout = layout;
   }
   if (zero && !d->zero_bound) {
      UINT stride = 0, off = 0;
      d->ctx->IASetVertexBuffers(1, 1, &d->zero_vb, &stride, &off);
      d->zero_bound = true;
   }
   return true;
}


/* Draws `n` vertices from memory (and `idx`, if given, as 32-bit indices). */
static void draw_memory(ALLEGRO_DISPLAY_D3D11 *d, const void *vtx, UINT stride, int n,
   const UINT *idx, int nidx, D3D11_PRIMITIVE_TOPOLOGY topo)
{
   UINT voff, ioff;

   voff = ring_upload(d, &d->vb_ring, &d->vb_ring_size, &d->vb_ring_pos, vtx, stride * n,
      D3D11_BIND_VERTEX_BUFFER);
   if (voff == ~0u)
      return;
   d->ctx->IASetVertexBuffers(0, 1, &d->vb_ring, &stride, &voff);
   if (d->cur_topology != (int)topo) {
      d->ctx->IASetPrimitiveTopology(topo);
      d->cur_topology = (int)topo;
   }
   if (idx) {
      ioff = ring_upload(d, &d->ib_ring, &d->ib_ring_size, &d->ib_ring_pos, idx, 4 * nidx,
         D3D11_BIND_INDEX_BUFFER);
      if (ioff == ~0u)
         return;
      d->ctx->IASetIndexBuffer(d->ib_ring, DXGI_FORMAT_R32_UINT, ioff);
      d->ctx->DrawIndexed(nidx, 0, 0);
   }
   else {
      d->ctx->Draw(n, 0);
   }
}


/* --- the vertex cache (bitmap drawing) ------------------------------- */

static void *d3d11_prepare_vertex_cache(ALLEGRO_DISPLAY *disp, int num_new_vertices)
{
   disp->num_cache_vertices += num_new_vertices;
   if (!disp->vertex_cache) {
      disp->vertex_cache = al_malloc(num_new_vertices * sizeof(ALLEGRO_VERTEX));
      disp->vertex_cache_size = num_new_vertices;
   }
   else {
      if (disp->num_cache_vertices > disp->vertex_cache_size) {
         disp->vertex_cache = al_realloc(disp->vertex_cache,
            2 * disp->num_cache_vertices * sizeof(ALLEGRO_VERTEX));
         disp->vertex_cache_size = 2 * disp->num_cache_vertices;
      }
   }
   return (ALLEGRO_VERTEX *)disp->vertex_cache + (disp->num_cache_vertices - num_new_vertices);
}

static void d3d11_flush_vertex_cache(ALLEGRO_DISPLAY *disp)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   int n = disp->num_cache_vertices;

   if (!disp->vertex_cache || n == 0)
      return;
   disp->num_cache_vertices = 0;
   if (!prepare_draw(d, (ALLEGRO_BITMAP *)disp->cache_texture, NULL, false, false))
      return;
   draw_memory(d, disp->vertex_cache, sizeof(ALLEGRO_VERTEX), n, NULL, 0,
      D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}


/* --- display vtable: drawing ----------------------------------------- */

static void d3d11_update_transformation(ALLEGRO_DISPLAY *disp, ALLEGRO_BITMAP *target)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   ALLEGRO_TRANSFORM proj, fix, projview;

   _al_d3d11_flush(d);
   /* clip space z: OpenGL's [-1, 1] -> Direct3D's [0, 1] */
   al_copy_transform(&proj, &target->proj_transform);
   al_identity_transform(&fix);
   al_scale_transform_3d(&fix, 1, 1, 0.5);
   al_translate_transform_3d(&fix, 0, 0, 0.5);
   al_compose_transform(&proj, &fix);
   al_copy_transform(&projview, &target->transform);
   al_compose_transform(&projview, &proj);
   al_copy_transform(&disp->projview_transform, &projview);
   if (target == d->target)
      set_viewport(d);
}

static void d3d11_set_target_bitmap(ALLEGRO_DISPLAY *disp, ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;

   _al_d3d11_flush(d);
   d->target = bitmap;
   bind_target(d);
}

static ALLEGRO_BITMAP *d3d11_get_backbuffer(ALLEGRO_DISPLAY *disp)
{
   return ((ALLEGRO_DISPLAY_D3D11 *)disp)->backbuffer;
}

static void d3d11_update_render_state(ALLEGRO_DISPLAY *disp)
{
   _al_d3d11_flush((ALLEGRO_DISPLAY_D3D11 *)disp);
}

/* A rectangle of the target in its own pixels, opaque, through the default
 * shader (a clear confined by the clipping rectangle). */
static void fill_rect_opaque(ALLEGRO_DISPLAY_D3D11 *d, float x1, float y1, float x2, float y2, ALLEGRO_COLOR c)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   ALLEGRO_BITMAP *t = d->target;
   ALLEGRO_TRANSFORM saved, p;
   ALLEGRO_VERTEX v[6];
   int i;

   memset(v, 0, sizeof(v));
   v[0].x = x1; v[0].y = y1;
   v[1].x = x2; v[1].y = y1;
   v[2].x = x2; v[2].y = y2;
   v[3] = v[0];
   v[4] = v[2];
   v[5].x = x1; v[5].y = y2;
   for (i = 0; i < 6; i++) {
      v[i].z = 0;
      v[i].color = c;
   }
   al_copy_transform(&saved, &disp->projview_transform);
   al_identity_transform(&p);
   al_orthographic_transform(&p, 0, 0, -1.0, (float)t->w, (float)t->h, 1.0);
   al_scale_transform_3d(&p, 1, 1, 0.5);
   al_translate_transform_3d(&p, 0, 0, 0.5);
   al_copy_transform(&disp->projview_transform, &p);
   if (prepare_draw(d, NULL, NULL, false, true))
      draw_memory(d, v, sizeof(ALLEGRO_VERTEX), 6, NULL, 0, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   al_copy_transform(&disp->projview_transform, &saved);
   /* the default shader's matrices were set for the fill */
}

static void d3d11_clear(ALLEGRO_DISPLAY *disp, ALLEGRO_COLOR *color)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   ALLEGRO_BITMAP *t = d->target;
   ALLEGRO_BITMAP_EXTRA_D3D11 *e;
   float c[4];

   _al_d3d11_flush(d);
   if (!t)
      return;
   e = _al_d3d11_extra(t);
   if (!e || !e->rtv)
      return;
   if (!t->parent && t->cl <= 0 && t->ct <= 0 && t->cr_excl >= t->w && t->cb_excl >= t->h &&
         (disp->render_state.write_mask & ALLEGRO_MASK_RGBA) == ALLEGRO_MASK_RGBA) {
      c[0] = color->r; c[1] = color->g; c[2] = color->b; c[3] = color->a;
      d->ctx->ClearRenderTargetView(e->rtv, c);
      if (e->mip_levels > 1)
         e->mipmaps_dirty = true;
      return;
   }
   fill_rect_opaque(d, (float)t->cl, (float)t->ct, (float)t->cr_excl, (float)t->cb_excl, *color);
}

static void d3d11_clear_depth_buffer(ALLEGRO_DISPLAY *disp, float z)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   ALLEGRO_BITMAP_EXTRA_D3D11 *e;

   _al_d3d11_flush(d);
   if (!d->target)
      return;
   e = _al_d3d11_extra(d->target);
   if (e && e->dsv)
      d->ctx->ClearDepthStencilView(e->dsv, D3D11_CLEAR_DEPTH, z, 0);
}


/* --- primitives ------------------------------------------------------- */

static int d3d11_draw_prim(ALLEGRO_BITMAP *target, ALLEGRO_BITMAP *texture, const void *vtxs,
   const ALLEGRO_VERTEX_DECL *decl, int start, int end, int type)
{
   ALLEGRO_DISPLAY_D3D11 *d = _al_d3d11_display_of(target);
   int stride = decl ? decl->stride : (int)sizeof(ALLEGRO_VERTEX);
   int n = end - start;
   std::vector<UINT> idx;

   if (!d || n <= 0)
      return 0;
   _al_d3d11_flush(d);
   if (!prepare_draw(d, texture, decl, true, false)) {
      return _al_draw_prim_soft(texture, vtxs, decl, start, end, type);
   }
   if (needs_indices(type)) {
      build_indices(type, NULL, n, 0, 0, idx);
      if (idx.empty())
         return 0;
      draw_memory(d, (const char *)vtxs + (size_t)start * stride, stride, n, &idx[0], (int)idx.size(), topology(type));
   }
   else {
      draw_memory(d, (const char *)vtxs + (size_t)start * stride, stride, n, NULL, 0, topology(type));
   }
   return prim_count(type, n);
}

static int d3d11_draw_prim_indexed(ALLEGRO_BITMAP *target, ALLEGRO_BITMAP *texture, const void *vtxs,
   const ALLEGRO_VERTEX_DECL *decl, const int *indices, int num_vtx, int type)
{
   ALLEGRO_DISPLAY_D3D11 *d = _al_d3d11_display_of(target);
   int stride = decl ? decl->stride : (int)sizeof(ALLEGRO_VERTEX);
   int lo = 0, hi = -1, k;
   int hint = _al_icbm_get_indexed_vertex_count();
   std::vector<UINT> idx;

   if (!d || num_vtx <= 0)
      return 0;
   _al_d3d11_flush(d);
   if (!prepare_draw(d, texture, decl, true, false))
      return _al_draw_prim_indexed_soft(texture, vtxs, decl, indices, num_vtx, type);

   if (hint > 0) {
      lo = 0;
      hi = hint - 1;
   }
   else {
      lo = indices[0];
      hi = indices[0];
      for (k = 1; k < num_vtx; k++) {
         if (indices[k] < lo) lo = indices[k];
         if (indices[k] > hi) hi = indices[k];
      }
   }
   if (needs_indices(type)) {
      build_indices(type, indices, num_vtx, 0, lo, idx);
   }
   else {
      idx.resize(num_vtx);
      for (k = 0; k < num_vtx; k++)
         idx[k] = (UINT)(indices[k] - lo);
   }
   if (idx.empty())
      return 0;
   draw_memory(d, (const char *)vtxs + (size_t)lo * stride, stride, hi - lo + 1, &idx[0], (int)idx.size(),
      topology(type));
   return prim_count(type, num_vtx);
}

static void d3d11_draw_pixel(ALLEGRO_DISPLAY *disp, float x, float y, ALLEGRO_COLOR *color)
{
   ALLEGRO_VERTEX v;
   ALLEGRO_BITMAP *target = al_get_target_bitmap();

   (void)disp;
   memset(&v, 0, sizeof(v));
   v.x = x;
   v.y = y;
   v.color = *color;
   d3d11_draw_prim(target, NULL, &v, NULL, 0, 1, ALLEGRO_PRIM_POINT_LIST);
}

static bool d3d11_create_vertex_decl(ALLEGRO_DISPLAY *display, ALLEGRO_VERTEX_DECL *decl)
{
   (void)display;
   /* a number for the input layout caches: a new decl at a freed one's
    * address gets layouts of its own */
   decl->d3d_decl = (void *)(++decl_serial);
   decl->d3d_dummy_shader = NULL;
   return true;
}


/* --- vertex and index buffers ---------------------------------------- */

static bool make_default(ICBM_D3D11_BUFFER *b)
{
   D3D11_BUFFER_DESC bd;
   D3D11_SUBRESOURCE_DATA init;

   if (b->buf)
      return true;
   memset(&bd, 0, sizeof(bd));
   bd.ByteWidth = b->bytes ? b->bytes : 16;
   bd.Usage = D3D11_USAGE_DEFAULT;
   bd.BindFlags = b->bind;
   init.pSysMem = b->shadow;
   init.SysMemPitch = 0;
   init.SysMemSlicePitch = 0;
   if (FAILED(b->d->dev->CreateBuffer(&bd, (b->shadow && b->bytes) ? &init : NULL, &b->buf)))
      return false;
   if (!b->active)
      b->active = b->buf;
   return true;
}

static ICBM_D3D11_BUFFER *create_buffer(ALLEGRO_DISPLAY_D3D11 *d, const void *initial, UINT bytes, UINT bind, bool shadow,
   bool dynamic)
{
   ICBM_D3D11_BUFFER *b = new ICBM_D3D11_BUFFER();

   b->d = d;
   b->buf = NULL;
   b->dyn = NULL;
   b->active = NULL;
   b->bind = bind;
   b->shadow = NULL;
   b->temp = NULL;
   b->bytes = bytes;
   b->dynamic = dynamic;
   b->mapped = false;
   b->shadow_stale = false;
   if (shadow) {
      b->shadow = (unsigned char *)al_calloc(1, bytes ? bytes : 16);
      if (initial && bytes)
         memcpy(b->shadow, initial, bytes);
   }
   if (!dynamic || (initial && bytes)) {
      D3D11_BUFFER_DESC bd;
      D3D11_SUBRESOURCE_DATA init;
      memset(&bd, 0, sizeof(bd));
      bd.ByteWidth = bytes ? bytes : 16;
      bd.Usage = D3D11_USAGE_DEFAULT;
      bd.BindFlags = bind;
      init.pSysMem = initial;
      init.SysMemPitch = 0;
      init.SysMemSlicePitch = 0;
      if (FAILED(d->dev->CreateBuffer(&bd, (initial && bytes) ? &init : NULL, &b->buf))) {
         al_free(b->shadow);
         delete b;
         return NULL;
      }
      b->active = b->buf;
   }
   return b;
}

static void destroy_buffer(ICBM_D3D11_BUFFER *b)
{
   if (!b)
      return;
   if (b->mapped)
      b->d->ctx->Unmap(b->dyn, 0);
   if (b->buf)
      b->buf->Release();
   if (b->dyn)
      b->dyn->Release();
   al_free(b->shadow);
   al_free(b->temp);
   delete b;
}

static void *lock_buffer(_AL_BUFFER_COMMON *common)
{
   ICBM_D3D11_BUFFER *b = (ICBM_D3D11_BUFFER *)common->handle;
   void *p;

   if (!b)
      return NULL;
   if (b->dynamic && common->lock_flags == ALLEGRO_LOCK_WRITEONLY && common->lock_offset == 0 && common->lock_length == (int)b->bytes &&
         b->bytes > 0) {
      /* the whole buffer written: its DYNAMIC twin's memory (multithread
       * protected context: any thread may map it) */
      D3D11_MAPPED_SUBRESOURCE m;
      if (!b->dyn) {
         D3D11_BUFFER_DESC bd;
         memset(&bd, 0, sizeof(bd));
         bd.ByteWidth = b->bytes;
         bd.Usage = D3D11_USAGE_DYNAMIC;
         bd.BindFlags = b->bind;
         bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
         if (FAILED(b->d->dev->CreateBuffer(&bd, NULL, &b->dyn)))
            b->dyn = NULL;
      }
      if (b->dyn && SUCCEEDED(b->d->ctx->Map(b->dyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
         b->mapped = true;
         common->locked_memory = m.pData;
         return m.pData;
      }
   }
   if (b->shadow) {
      if (b->shadow_stale && !(common->lock_flags & ALLEGRO_LOCK_WRITEONLY))
         ALLEGRO_WARN("buffer read after a whole write-only lock: the CPU copy is older\n");
      p = b->shadow + common->lock_offset;
   }
   else {
      al_free(b->temp);
      b->temp = (unsigned char *)al_malloc(common->lock_length ? common->lock_length : 1);
      p = b->temp;
   }
   common->locked_memory = p;
   return p;
}

/* The DEFAULT buffer, made if needed, holding what is drawn now: after
 * whole write-only locks of the DYNAMIC twin, a copy of it on the GPU (a
 * partial lock then keeps the rest, as D3D9's does). Drawing thread only. */
static bool default_current(ICBM_D3D11_BUFFER *b)
{
   if (!make_default(b))
      return false;
   if (b->active == b->dyn && b->dyn && !b->mapped && b->dyn != b->buf) {
      b->d->ctx->CopyResource(b->buf, b->dyn);
      b->active = b->buf;
   }
   return true;
}

static void apply_pending(ICBM_D3D11_BUFFER *b)
{
   size_t i;

   if (b->pending.empty())
      return;
   if (!default_current(b))
      return;
   EnterCriticalSection(&buffer_cs);
   for (i = 0; i < b->pending.size(); i++) {
      ICBM_D3D11_PENDING &p = b->pending[i];
      D3D11_BOX box;
      box.left = p.offset; box.right = p.offset + (UINT)p.data.size();
      box.top = 0; box.bottom = 1; box.front = 0; box.back = 1;
      b->d->ctx->UpdateSubresource(b->buf, 0, &box, &p.data[0], 0, 0);
   }
   b->pending.clear();
   b->active = b->buf;
   LeaveCriticalSection(&buffer_cs);
}

static void unlock_buffer(_AL_BUFFER_COMMON *common)
{
   ICBM_D3D11_BUFFER *b = (ICBM_D3D11_BUFFER *)common->handle;
   const unsigned char *src;
   UINT off, len;

   if (!b)
      return;
   if (b->mapped) {
      b->d->ctx->Unmap(b->dyn, 0);
      b->mapped = false;
      b->active = b->dyn;
      b->shadow_stale = true;
      common->locked_memory = NULL;
      return;
   }
   off = common->lock_offset;
   len = common->lock_length;
   if (!(common->lock_flags & ALLEGRO_LOCK_READONLY) && len > 0) {
      src = b->shadow ? b->shadow + off : b->temp;
      if (al_get_current_display() == (ALLEGRO_DISPLAY *)b->d && default_current(b)) {
         D3D11_BOX box;
         apply_pending(b);
         box.left = off; box.right = off + len;
         box.top = 0; box.bottom = 1; box.front = 0; box.back = 1;
         b->d->ctx->UpdateSubresource(b->buf, 0, &box, src, 0, 0);
         b->active = b->buf;
      }
      else {
         /* another thread: uploaded by the drawing thread before the next draw */
         ICBM_D3D11_PENDING p;
         p.offset = off;
         EnterCriticalSection(&buffer_cs);
         b->pending.push_back(p);
         b->pending.back().data.assign(src, src + len);
         LeaveCriticalSection(&buffer_cs);
      }
   }
   if (b->temp) {
      al_free(b->temp);
      b->temp = NULL;
   }
   common->locked_memory = NULL;
}

static bool d3d11_create_vertex_buffer(ALLEGRO_VERTEX_BUFFER *buf, const void *initial_data, size_t num_vertices, int flags)
{
   ALLEGRO_DISPLAY *disp = al_get_current_display();
   int stride = buf->decl ? buf->decl->stride : (int)sizeof(ALLEGRO_VERTEX);
   ICBM_D3D11_BUFFER *b;

   if (!al_get_display_d3d11(disp))
      return false;
   b = create_buffer((ALLEGRO_DISPLAY_D3D11 *)disp, initial_data, (UINT)(num_vertices * stride),
      D3D11_BIND_VERTEX_BUFFER, !buf->common.write_only, (flags & (ALLEGRO_PRIM_BUFFER_DYNAMIC | ALLEGRO_PRIM_BUFFER_STREAM)) != 0);
   if (!b)
      return false;
   buf->common.handle = (uintptr_t)b;
   buf->common.local_buffer_length = 0;
   return true;
}

static bool d3d11_create_index_buffer(ALLEGRO_INDEX_BUFFER *buf, const void *initial_data, size_t num_indices, int flags)
{
   ALLEGRO_DISPLAY *disp = al_get_current_display();
   ICBM_D3D11_BUFFER *b;

   if (!al_get_display_d3d11(disp))
      return false;
   /* a CPU copy always: fans and loops are drawn from rebuilt indices */
   b = create_buffer((ALLEGRO_DISPLAY_D3D11 *)disp, initial_data, (UINT)(num_indices * buf->index_size),
      D3D11_BIND_INDEX_BUFFER, true, (flags & (ALLEGRO_PRIM_BUFFER_DYNAMIC | ALLEGRO_PRIM_BUFFER_STREAM)) != 0);
   if (!b)
      return false;
   buf->common.handle = (uintptr_t)b;
   buf->common.local_buffer_length = 0;
   return true;
}

static void d3d11_destroy_vertex_buffer(ALLEGRO_VERTEX_BUFFER *buf)
{
   destroy_buffer((ICBM_D3D11_BUFFER *)buf->common.handle);
   buf->common.handle = 0;
}

static void d3d11_destroy_index_buffer(ALLEGRO_INDEX_BUFFER *buf)
{
   destroy_buffer((ICBM_D3D11_BUFFER *)buf->common.handle);
   buf->common.handle = 0;
}

static void *d3d11_lock_vertex_buffer(ALLEGRO_VERTEX_BUFFER *buf) { return lock_buffer(&buf->common); }
static void *d3d11_lock_index_buffer(ALLEGRO_INDEX_BUFFER *buf) { return lock_buffer(&buf->common); }
static void d3d11_unlock_vertex_buffer(ALLEGRO_VERTEX_BUFFER *buf) { unlock_buffer(&buf->common); }
static void d3d11_unlock_index_buffer(ALLEGRO_INDEX_BUFFER *buf) { unlock_buffer(&buf->common); }

static int draw_buffers(ALLEGRO_BITMAP *target, ALLEGRO_BITMAP *texture, ALLEGRO_VERTEX_BUFFER *vb,
   ALLEGRO_INDEX_BUFFER *ib, int start, int end, int type)
{
   ALLEGRO_DISPLAY_D3D11 *d = _al_d3d11_display_of(target);
   ICBM_D3D11_BUFFER *vbo = (ICBM_D3D11_BUFFER *)vb->common.handle;
   ICBM_D3D11_BUFFER *ibo = ib ? (ICBM_D3D11_BUFFER *)ib->common.handle : NULL;
   UINT stride = vb->decl ? vb->decl->stride : (UINT)sizeof(ALLEGRO_VERTEX);
   UINT zero = 0;
   int n = end - start;
   std::vector<UINT> idx;

   if (!d || !vbo || n <= 0 || (ib && !ibo))
      return 0;
   _al_d3d11_flush(d);
   if (!prepare_draw(d, texture, vb->decl, true, false))
      return 0;
   apply_pending(vbo);
   if (ibo)
      apply_pending(ibo);
   /* never written nor made: the (zeroed) CPU copy */
   if ((!vbo->active && !make_default(vbo)) || (ibo && !ibo->active && !make_default(ibo)))
      return 0;
   if (vbo->mapped || (ibo && ibo->mapped))
      return 0;
   d->ctx->IASetVertexBuffers(0, 1, &vbo->active, &stride, &zero);
   if (d->cur_topology != (int)topology(type)) {
      d->ctx->IASetPrimitiveTopology(topology(type));
      d->cur_topology = (int)topology(type);
   }

   if (needs_indices(type)) {
      UINT ioff;
      if (ibo) {
         std::vector<int> src(n);
         int k;
         for (k = 0; k < n; k++) {
            if (ib->index_size == 2)
               src[k] = ((unsigned short *)ibo->shadow)[start + k];
            else
               src[k] = (int)((unsigned int *)ibo->shadow)[start + k];
         }
         build_indices(type, &src[0], n, 0, 0, idx);
      }
      else {
         build_indices(type, NULL, n, start, 0, idx);
      }
      if (idx.empty())
         return 0;
      ioff = ring_upload(d, &d->ib_ring, &d->ib_ring_size, &d->ib_ring_pos, &idx[0], 4 * (UINT)idx.size(),
         D3D11_BIND_INDEX_BUFFER);
      if (ioff == ~0u)
         return 0;
      d->ctx->IASetIndexBuffer(d->ib_ring, DXGI_FORMAT_R32_UINT, ioff);
      d->ctx->DrawIndexed((UINT)idx.size(), 0, 0);
   }
   else {
      if (ibo) {
         d->ctx->IASetIndexBuffer(ibo->active, ib->index_size == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
         d->ctx->DrawIndexed(n, start, 0);
      }
      else {
         d->ctx->Draw(n, start);
      }
   }
   return prim_count(type, n);
}

static int d3d11_draw_vertex_buffer(ALLEGRO_BITMAP *target, ALLEGRO_BITMAP *texture, ALLEGRO_VERTEX_BUFFER *vb,
   int start, int end, int type)
{
   return draw_buffers(target, texture, vb, NULL, start, end, type);
}

static int d3d11_draw_indexed_buffer(ALLEGRO_BITMAP *target, ALLEGRO_BITMAP *texture, ALLEGRO_VERTEX_BUFFER *vb,
   ALLEGRO_INDEX_BUFFER *ib, int start, int end, int type)
{
   return draw_buffers(target, texture, vb, ib, start, end, type);
}


/* --- window thread ---------------------------------------------------- */

static void window_thread_proc(void *arg)
{
   D3D11_WINDOW_PARAMETERS *p = (D3D11_WINDOW_PARAMETERS *)arg;
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)p->display;
   ALLEGRO_DISPLAY_WIN *win = (ALLEGRO_DISPLAY_WIN *)disp;
   MSG msg;

   al_set_new_display_flags(disp->flags);
   al_set_new_window_position(p->window_x, p->window_y);
   al_set_new_window_title(p->window_title);

   if (disp->flags & ALLEGRO_FULLSCREEN_WINDOW) {
      ALLEGRO_MONITOR_INFO mi;
      al_get_monitor_info(win->adapter, &mi);
      win->toggle_w = disp->w;
      win->toggle_h = disp->h;
      disp->w = mi.x2 - mi.x1;
      disp->h = mi.y2 - mi.y1;
   }
   else {
      win->toggle_w = disp->w;
      win->toggle_h = disp->h;
   }
   disp->refresh_rate = al_get_monitor_refresh_rate(win->adapter);

   win->window = _al_win_create_window(disp, disp->w, disp->h, disp->flags);
   if (!win->window) {
      win->thread_ended = true;
      SetEvent(p->AckEvent);
      return;
   }
   if (disp->flags & ALLEGRO_FULLSCREEN_WINDOW) {
      ALLEGRO_MONITOR_INFO mi;
      al_get_monitor_info(win->adapter, &mi);
      SetWindowPos(win->window, 0, mi.x1, mi.y1, disp->w, disp->h, SWP_NOZORDER | SWP_FRAMECHANGED);
      _al_win_set_window_frameless(disp, win->window, true);
   }
   ShowWindow(win->window, SW_SHOWNORMAL);
   SetForegroundWindow(win->window);
   UpdateWindow(win->window);

   win->thread_ended = false;
   win->end_thread = false;
   p->init_failed = false;
   if (p->display->hdr_requested)
      _al_d3d11_hdr_window_thread(p->display);
   SetEvent(p->AckEvent);

   while (!win->end_thread) {
      if (GetMessage(&msg, NULL, 0, 0) != 0)
         DispatchMessage(&msg);
      else
         break;
   }
   ALLEGRO_INFO("d3d11 window thread exits\n");
   win->thread_ended = true;
}

static void close_window(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_DISPLAY_WIN *win = &d->win_display;
   HANDLE thread = NULL;
   DWORD id;

   if (!win->window)
      return;
   id = GetWindowThreadProcessId(win->window, NULL);
   if (id != 0 && id != GetCurrentThreadId())
      thread = OpenThread(SYNCHRONIZE, FALSE, id);
   PostMessage(win->window, _al_win_msg_suicide, (WPARAM)win, 0);
   while (!win->thread_ended)
      al_rest(0.001);
   if (thread) {
      WaitForSingleObject(thread, 5000);
      CloseHandle(thread);
   }
   win->window = NULL;
}


/* --- device and swap chain ------------------------------------------- */

static bool create_device(ALLEGRO_DISPLAY_D3D11 *d)
{
   static const D3D_FEATURE_LEVEL levels[] = {
      ICBM_D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
   };
   const char *dbg = cfg("debug");
   UINT flags = 0;
   HRESULT hr;

   if (dbg && (!_stricmp(dbg, "true") || !strcmp(dbg, "1")))
      flags |= D3D11_CREATE_DEVICE_DEBUG;
   for (;;) {
      hr = create_device_fn(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels, 4,
         D3D11_SDK_VERSION, &d->dev, &d->level, &d->ctx);
      if (hr == E_INVALIDARG) /* a runtime without 11.1 */
         hr = create_device_fn(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels + 1, 3,
            D3D11_SDK_VERSION, &d->dev, &d->level, &d->ctx);
      if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG)) {
         ALLEGRO_WARN("No debug layer (0x%08X); without it\n", (unsigned)hr);
         flags &= ~D3D11_CREATE_DEVICE_DEBUG;
         continue;
      }
      break;
   }
   if (FAILED(hr)) {
      ALLEGRO_ERROR("D3D11CreateDevice failed: 0x%08X\n", (unsigned)hr);
      return false;
   }
   ALLEGRO_INFO("Direct3D 11 device, feature level %x\n", (unsigned)d->level);
   /* The immediate context is not thread-safe; Direct3D 9 took locks and
    * uploads from any thread (ICBM fills its map tiles from worker threads),
    * so the context takes its calls in turn. */
   {
      ID3D10Multithread *mt = NULL;
      if (SUCCEEDED(d->ctx->QueryInterface(__uuidof(ID3D10Multithread), (void **)&mt)) && mt) {
         mt->SetMultithreadProtected(TRUE);
         mt->Release();
      }
      else {
         ALLEGRO_WARN("no ID3D10Multithread: locks from other threads are not safe\n");
      }
   }
   return true;
}

static bool create_swap_chain(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   IDXGIDevice *xdev = NULL;
   IDXGIAdapter *adapter = NULL;
   IDXGIFactory *factory = NULL;
   IDXGIFactory5 *f5 = NULL;
   const char *se = cfg("swap_effect");
   const char *nb = cfg("buffers");
   int buffers = nb ? atoi(nb) : 2;
   struct { DXGI_SWAP_EFFECT effect; const char *name; } tries[3] = {
      { (DXGI_SWAP_EFFECT)4, "flip_discard" },     /* DXGI_SWAP_EFFECT_FLIP_DISCARD */
      { (DXGI_SWAP_EFFECT)3, "flip_sequential" },  /* DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL */
      { DXGI_SWAP_EFFECT_DISCARD, "discard" }
   };
   int first = 0, t, srv;
   HRESULT hr = E_FAIL;

   if (buffers < 2) buffers = 2;
   if (buffers > 4) buffers = 4;
   if (se) {
      for (t = 0; t < 3; t++) {
         if (!_stricmp(se, tries[t].name))
            first = t;
      }
   }
   if (FAILED(d->dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&xdev)) ||
       FAILED(xdev->GetAdapter(&adapter)) ||
       FAILED(adapter->GetParent(__uuidof(IDXGIFactory), (void **)&factory))) {
      if (xdev) xdev->Release();
      if (adapter) adapter->Release();
      return false;
   }
   if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), (void **)&f5))) {
      BOOL allow = FALSE;
      if (SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))))
         d->allow_tearing = allow != FALSE;
      f5->Release();
   }
   {
      DXGI_ADAPTER_DESC ad;
      if (SUCCEEDED(adapter->GetDesc(&ad)))
         ALLEGRO_INFO("Adapter: %ls\n", ad.Description);
   }

   d->bb_format = d->hdr_mode ? _al_d3d11_hdr_swap_format(d->hdr_mode) : DXGI_FORMAT_B8G8R8A8_UNORM;
   if (d->hdr_mode && first > 1)
      first = 1; /* HDR needs the flip model */
   for (t = first; t < (d->hdr_mode ? 2 : 3) && FAILED(hr); t++) {
      for (srv = 1; srv >= 0 && FAILED(hr); srv--) {
         DXGI_SWAP_CHAIN_DESC sd;
         bool flip = t < 2;
         memset(&sd, 0, sizeof(sd));
         sd.BufferDesc.Width = disp->w;
         sd.BufferDesc.Height = disp->h;
         sd.BufferDesc.Format = d->bb_format;
         sd.SampleDesc.Count = 1;
         sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | (srv ? DXGI_USAGE_SHADER_INPUT : 0);
         sd.BufferCount = flip ? buffers : 1;
         sd.OutputWindow = d->win_display.window;
         sd.Windowed = TRUE;
         sd.SwapEffect = tries[t].effect;
         sd.Flags = (flip && d->allow_tearing) ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
         hr = factory->CreateSwapChain(d->dev, &sd, &d->swap);
         if (SUCCEEDED(hr)) {
            d->flip_model = flip;
            if (!flip)
               d->allow_tearing = false;
            ALLEGRO_INFO("Swap chain: %s, %d buffers%s%s\n", tries[t].name, sd.BufferCount,
               d->allow_tearing ? ", tearing allowed" : "", srv ? "" : ", no shader input");
         }
      }
   }
   if (SUCCEEDED(hr))
      factory->MakeWindowAssociation(d->win_display.window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
   factory->Release();
   adapter->Release();
   xdev->Release();
   if (FAILED(hr)) {
      ALLEGRO_ERROR("CreateSwapChain failed: 0x%08X\n", (unsigned)hr);
      return false;
   }
   if (d->hdr_mode && !_al_d3d11_hdr_setup(d)) {
      /* SDR swap chain instead */
      ALLEGRO_WARN("HDR not available: SDR\n");
      d->swap->Release();
      d->swap = NULL;
      d->hdr_mode = ALLEGRO_HDR_OFF;
      return create_swap_chain(d);
   }
   return true;
}

static void release_device(ALLEGRO_DISPLAY_D3D11 *d)
{
   size_t i;

   if (d->ctx) {
      d->ctx->ClearState();
      d->ctx->Flush();
   }
   if (d->backbuffer) {
      _al_d3d11_backbuffer_detach(d);
      al_free(d->backbuffer->extra);
      al_free(d->backbuffer);
      d->backbuffer = NULL;
   }
   if (d->blend_states) {
      for (i = 0; i < d->blend_states->size(); i++)
         if ((*d->blend_states)[i].state) (*d->blend_states)[i].state->Release();
      delete d->blend_states;
      d->blend_states = NULL;
   }
   if (d->depth_states) {
      for (i = 0; i < d->depth_states->size(); i++)
         if ((*d->depth_states)[i].state) (*d->depth_states)[i].state->Release();
      delete d->depth_states;
      d->depth_states = NULL;
   }
   if (d->samplers) {
      for (i = 0; i < d->samplers->size(); i++)
         if ((*d->samplers)[i].state) (*d->samplers)[i].state->Release();
      delete d->samplers;
      d->samplers = NULL;
   }
   _al_d3d11_hdr_destroy(d);
   if (d->alpha_cb) { d->alpha_cb->Release(); d->alpha_cb = NULL; }
   if (d->rasterizer) { d->rasterizer->Release(); d->rasterizer = NULL; }
   if (d->vb_ring) { d->vb_ring->Release(); d->vb_ring = NULL; }
   if (d->ib_ring) { d->ib_ring->Release(); d->ib_ring = NULL; }
   if (d->zero_vb) { d->zero_vb->Release(); d->zero_vb = NULL; }
   if (d->swap) { d->swap->Release(); d->swap = NULL; }
   if (d->ctx) { d->ctx->Release(); d->ctx = NULL; }
   if (d->dev) { d->dev->Release(); d->dev = NULL; }
}

static bool create_resources(ALLEGRO_DISPLAY_D3D11 *d)
{
   D3D11_RASTERIZER_DESC rd;
   D3D11_BUFFER_DESC bd;
   D3D11_SUBRESOURCE_DATA init;
   static const float zeros[16] = { 0 };

   d->blend_states = new std::vector<ICBM_D3D11_BLEND_KEY>();
   d->depth_states = new std::vector<ICBM_D3D11_DEPTH_KEY>();
   d->samplers = new std::vector<ICBM_D3D11_SAMPLER_KEY>();

   memset(&rd, 0, sizeof(rd));
   rd.FillMode = D3D11_FILL_SOLID;
   rd.CullMode = D3D11_CULL_NONE;
   rd.DepthClipEnable = TRUE;
   rd.ScissorEnable = TRUE;
   if (FAILED(d->dev->CreateRasterizerState(&rd, &d->rasterizer)))
      return false;
   d->ctx->RSSetState(d->rasterizer);
   _al_d3d11_forget_bindings(d);

   memset(&bd, 0, sizeof(bd));
   bd.ByteWidth = sizeof(zeros);
   bd.Usage = D3D11_USAGE_IMMUTABLE;
   bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
   init.pSysMem = zeros;
   init.SysMemPitch = 0;
   init.SysMemSlicePitch = 0;
   if (FAILED(d->dev->CreateBuffer(&bd, &init, &d->zero_vb)))
      return false;

   memset(&bd, 0, sizeof(bd));
   bd.ByteWidth = 16;
   bd.Usage = D3D11_USAGE_DEFAULT;
   bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
   if (FAILED(d->dev->CreateBuffer(&bd, NULL, &d->alpha_cb)))
      return false;
   d->alpha_cb_data[0] = -1.0f; /* uploaded at the first use */

   d->backbuffer = _al_d3d11_create_backbuffer(d);
   if (!d->backbuffer || !_al_d3d11_backbuffer_attach(d))
      return false;
   return true;
}


/* --- display vtable: creation and the rest ---------------------------- */

static ALLEGRO_DISPLAY *fall_back_to_d3d9(int w, int h)
{
   ALLEGRO_DISPLAY_INTERFACE *iface = _al_display_d3d_driver();
   ALLEGRO_WARN("Direct3D 11 display not created; Direct3D 9 instead\n");
   return iface ? iface->create_display(w, h) : NULL;
}

static ALLEGRO_DISPLAY *d3d11_create_display(int w, int h)
{
   ALLEGRO_SYSTEM_WIN *system = (ALLEGRO_SYSTEM_WIN *)al_get_system_driver();
   ALLEGRO_DISPLAY_D3D11 *d;
   ALLEGRO_DISPLAY *disp;
   ALLEGRO_DISPLAY_WIN *win;
   ALLEGRO_DISPLAY_D3D11 **add;
   ALLEGRO_EXTRA_DISPLAY_SETTINGS *eds;
   D3D11_WINDOW_PARAMETERS params;
   int flags;

   if (!load_d3d11())
      return fall_back_to_d3d9(w, h);

   d = (ALLEGRO_DISPLAY_D3D11 *)al_calloc(1, sizeof(*d));
   disp = (ALLEGRO_DISPLAY *)d;
   win = (ALLEGRO_DISPLAY_WIN *)d;

   win->adapter = _al_win_determine_adapter();
   disp->w = w;
   disp->h = h;
   disp->refresh_rate = al_get_new_display_refresh_rate();
   flags = al_get_new_display_flags();
   if (flags & ALLEGRO_FULLSCREEN) {
      flags &= ~ALLEGRO_FULLSCREEN;
      flags |= ALLEGRO_FULLSCREEN_WINDOW;
   }
   flags &= ~(ALLEGRO_OPENGL | ALLEGRO_OPENGL_3_0 | ALLEGRO_OPENGL_FORWARD_COMPATIBLE | ALLEGRO_OPENGL_ES_PROFILE);
   flags |= ALLEGRO_DIRECT3D_INTERNAL | ALLEGRO_PROGRAMMABLE_PIPELINE;
   disp->flags = flags;
   disp->vt = _al_display_d3d11_driver();

   eds = _al_get_new_display_settings();
   memcpy(&disp->extra_settings, eds, sizeof(*eds));
   d->vsync = al_get_new_display_option(ALLEGRO_VSYNC, NULL);
   d->hdr_requested = _al_d3d11_hdr_requested();
   d->hdr_mode = d->hdr_requested;
   d->depth_bits = al_get_new_display_option(ALLEGRO_DEPTH_SIZE, NULL);
   _al_set_color_components(ALLEGRO_PIXEL_FORMAT_XRGB_8888, &disp->extra_settings, ALLEGRO_REQUIRE);
   disp->backbuffer_format = ALLEGRO_PIXEL_FORMAT_XRGB_8888;

   al_get_new_window_position(&params.window_x, &params.window_y);
   params.window_title = al_get_new_window_title();
   params.display = d;
   params.init_failed = true;
   params.AckEvent = CreateEvent(NULL, false, false, NULL);
   _beginthread(window_thread_proc, 0, &params);
   WaitForSingleObject(params.AckEvent, 10 * 1000);
   CloseHandle(params.AckEvent);
   if (params.init_failed) {
      ALLEGRO_ERROR("Window not created\n");
      close_window(d);
      al_free(d);
      return NULL;
   }

   if (!create_device(d) || !create_swap_chain(d) || !create_resources(d)) {
      release_device(d);
      close_window(d);
      _al_vector_free(&win->msg_callbacks);
      al_free(d);
      return fall_back_to_d3d9(w, h);
   }

   {
      ALLEGRO_EXTRA_DISPLAY_SETTINGS *s = &disp->extra_settings;
      s->settings[ALLEGRO_COMPATIBLE_DISPLAY] = 1;
      s->settings[ALLEGRO_RENDER_METHOD] = 1;
      s->settings[ALLEGRO_SINGLE_BUFFER] = 0;
      s->settings[ALLEGRO_VSYNC] = d->vsync;
      s->settings[ALLEGRO_DEPTH_SIZE] = d->depth_bits > 0 ? 24 : 0;
      s->settings[ALLEGRO_STENCIL_SIZE] = d->depth_bits > 0 ? 8 : 0;
      s->settings[ALLEGRO_SAMPLE_BUFFERS] = 0;
      s->settings[ALLEGRO_SAMPLES] = 0;
      s->settings[ALLEGRO_MAX_BITMAP_SIZE] = d->level >= D3D_FEATURE_LEVEL_11_0 ? 16384 : 8192;
      s->settings[ALLEGRO_SUPPORT_NPOT_BITMAP] = 1;
      s->settings[ALLEGRO_CAN_DRAW_INTO_BITMAP] = 1;
      s->settings[ALLEGRO_SUPPORT_SEPARATE_ALPHA] = 1;
      s->settings[ALLEGRO_FLOAT_COLOR] = 0;
   }

   add = (ALLEGRO_DISPLAY_D3D11 **)_al_vector_alloc_back(&system->system.displays);
   *add = d;
   _al_event_source_init(&disp->es);
   win->mouse_selected_hcursor = 0;
   win->mouse_cursor_shown = false;
   win->hide_mouse_on_move = false;
   _al_win_set_system_mouse_cursor(disp, ALLEGRO_SYSTEM_MOUSE_CURSOR_ARROW);
   _al_win_show_mouse_cursor(disp);
   _al_win_post_create_window(disp);
   _al_win_grab_input(win);
   return disp;
}

static void d3d11_destroy_display(ALLEGRO_DISPLAY *disp)
{
   ALLEGRO_SYSTEM_WIN *system = (ALLEGRO_SYSTEM_WIN *)al_get_system_driver();
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   ALLEGRO_DISPLAY *old = al_get_current_display();

   if (old != disp)
      _al_set_current_display_only(disp);
   if (system->mouse_grab_display == disp)
      system->mouse_grab_display = NULL;
   _al_win_destroy_display_icons(disp);

   _al_d3d11_flush(d);
   /* no sharing between devices: the display's bitmaps become memory bitmaps */
   while (_al_vector_size(&disp->bitmaps) > 0) {
      ALLEGRO_BITMAP **bptr = (ALLEGRO_BITMAP **)_al_vector_ref_back(&disp->bitmaps);
      _al_convert_to_memory_bitmap(*bptr);
   }
   d->target = NULL;
   d->shader = NULL;
   release_device(d);
   close_window(d);

   _al_event_source_free(&disp->es);
   _al_vector_find_and_delete(&system->system.displays, &disp);
   _al_vector_free(&disp->bitmaps);
   _al_vector_free(&((ALLEGRO_DISPLAY_WIN *)disp)->msg_callbacks);
   if (old != disp)
      _al_set_current_display_only(old);
   else
      _al_set_current_display_only(NULL);
   al_free(disp->vertex_cache);
   al_free(d);
}

static bool d3d11_set_current_display(ALLEGRO_DISPLAY *disp)
{
   (void)disp;
   return true;
}

static void d3d11_unset_current_display(ALLEGRO_DISPLAY *disp)
{
   _al_d3d11_flush((ALLEGRO_DISPLAY_D3D11 *)disp);
}

static void d3d11_flip_display(ALLEGRO_DISPLAY *disp)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   UINT interval = d->vsync == 1 ? 1 : 0;
   UINT pflags = (interval == 0 && d->allow_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
   HRESULT hr;

   _al_d3d11_flush(d);
   _al_d3d11_check_removed(d, S_OK, "flip");
   if (d->removed)
      return;
   if (d->hdr_mode)
      _al_d3d11_hdr_output(d);
   hr = d->swap->Present(interval, pflags);
   _al_d3d11_check_removed(d, hr, "Present");
   d->occluded = (hr == DXGI_STATUS_OCCLUDED);
   /* the flip model unbinds the back buffer; the HDR pass bound its own */
   if ((d->flip_model || d->hdr_mode) && d->target)
      bind_target(d);
}

static void d3d11_update_display_region(ALLEGRO_DISPLAY *disp, int x, int y, int width, int height)
{
   (void)x; (void)y; (void)width; (void)height;
   d3d11_flip_display(disp);
}

static bool d3d11_acknowledge_resize(ALLEGRO_DISPLAY *disp)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)disp;
   ALLEGRO_DISPLAY_WIN *win = (ALLEGRO_DISPLAY_WIN *)disp;
   WINDOWINFO wi;
   int w, h;
   HRESULT hr;
   ALLEGRO_BITMAP *bb = d->backbuffer;
   ALLEGRO_STATE state;
   bool target_bb = d->target && root_of(d->target) == bb;

   wi.cbSize = sizeof(WINDOWINFO);
   GetWindowInfo(win->window, &wi);
   w = wi.rcClient.right - wi.rcClient.left;
   h = wi.rcClient.bottom - wi.rcClient.top;
   if (w <= 0 || h <= 0)
      return true; /* minimized: keep the buffers */

   _al_d3d11_flush(d);
   d->ctx->OMSetRenderTargets(0, NULL, NULL);
   _al_d3d11_backbuffer_detach(d);
   d->ctx->Flush();
   hr = d->swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN,
      (d->flip_model && d->allow_tearing) ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
   if (FAILED(hr)) {
      ALLEGRO_ERROR("ResizeBuffers %dx%d failed: 0x%08X\n", w, h, (unsigned)hr);
      _al_d3d11_check_removed(d, hr, "ResizeBuffers");
   }
   else {
      disp->w = w;
      disp->h = h;
   }
   _al_d3d11_backbuffer_attach(d);
   bb->cl = 0; bb->ct = 0;
   bb->cr_excl = disp->w; bb->cb_excl = disp->h;
   al_identity_transform(&bb->proj_transform);
   al_orthographic_transform(&bb->proj_transform, 0, 0, -1.0, disp->w, disp->h, 1.0);
   if (target_bb)
      bind_target(d);

   al_store_state(&state, ALLEGRO_STATE_DISPLAY | ALLEGRO_STATE_TARGET_BITMAP);
   al_set_target_bitmap(bb);
   al_set_clipping_rectangle(0, 0, disp->w, disp->h);
   al_restore_state(&state);
   return SUCCEEDED(hr);
}

static bool d3d11_resize_display(ALLEGRO_DISPLAY *disp, int width, int height)
{
   ALLEGRO_DISPLAY_WIN *win = (ALLEGRO_DISPLAY_WIN *)disp;
   bool ret = true;

   win->ignore_resize = true;
   if (!(disp->flags & ALLEGRO_FULLSCREEN_WINDOW)) {
      RECT r;
      WINDOWINFO wi;
      r.left = 0; r.top = 0; r.right = width; r.bottom = height;
      wi.cbSize = sizeof(WINDOWINFO);
      GetWindowInfo(win->window, &wi);
      AdjustWindowRectEx(&r, wi.dwStyle, GetMenu(win->window) ? TRUE : FALSE, wi.dwExStyle);
      ret = SetWindowPos(win->window, HWND_TOP, 0, 0, r.right - r.left, r.bottom - r.top,
         SWP_NOMOVE | SWP_NOZORDER) != 0;
      win->toggle_w = width;
      win->toggle_h = height;
   }
   else {
      ALLEGRO_MONITOR_INFO mi;
      al_get_monitor_info(win->adapter, &mi);
      if (width != mi.x2 - mi.x1 || height != mi.y2 - mi.y1) {
         win->toggle_w = width;
         win->toggle_h = height;
      }
      SetWindowPos(win->window, HWND_TOP, mi.x1, mi.y1, mi.x2 - mi.x1, mi.y2 - mi.y1, SWP_NOZORDER);
   }
   if (ret)
      ret = d3d11_acknowledge_resize(disp);
   win->ignore_resize = false;
   return ret;
}

static bool d3d11_is_compatible_bitmap(ALLEGRO_DISPLAY *display, ALLEGRO_BITMAP *bitmap)
{
   return display == _al_get_bitmap_display(bitmap);
}

static void d3d11_switch_out(ALLEGRO_DISPLAY *display) { (void)display; }
static void d3d11_switch_in(ALLEGRO_DISPLAY *display) { (void)display; }

static bool d3d11_wait_for_vsync(ALLEGRO_DISPLAY *display)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;
   IDXGIOutput *out = NULL;
   bool ok = false;

   if (d->swap && SUCCEEDED(d->swap->GetContainingOutput(&out))) {
      ok = SUCCEEDED(out->WaitForVBlank());
      out->Release();
   }
   return ok;
}

static void d3d11_set_window_position(ALLEGRO_DISPLAY *display, int x, int y)
{
   _al_win_set_window_position(((ALLEGRO_DISPLAY_WIN *)display)->window, x, y);
}

static void d3d11_get_window_position(ALLEGRO_DISPLAY *display, int *x, int *y)
{
   _al_win_get_window_position(((ALLEGRO_DISPLAY_WIN *)display)->window, x, y);
}


ALLEGRO_DISPLAY_INTERFACE *_al_display_d3d11_driver(void)
{
   if (vt.create_display)
      return &vt;

   vt.id = 0x0D311;
   vt.create_display = d3d11_create_display;
   vt.destroy_display = d3d11_destroy_display;
   vt.set_current_display = d3d11_set_current_display;
   vt.unset_current_display = d3d11_unset_current_display;
   vt.clear = d3d11_clear;
   vt.draw_pixel = d3d11_draw_pixel;
   vt.flip_display = d3d11_flip_display;
   vt.update_display_region = d3d11_update_display_region;
   vt.acknowledge_resize = d3d11_acknowledge_resize;
   vt.resize_display = d3d11_resize_display;
   vt.create_bitmap = _al_d3d11_create_bitmap;
   vt.set_target_bitmap = d3d11_set_target_bitmap;
   vt.get_backbuffer = d3d11_get_backbuffer;
   vt.is_compatible_bitmap = d3d11_is_compatible_bitmap;
   vt.switch_out = d3d11_switch_out;
   vt.switch_in = d3d11_switch_in;
   vt.wait_for_vsync = d3d11_wait_for_vsync;

   vt.set_mouse_cursor = _al_win_set_mouse_cursor;
   vt.set_system_mouse_cursor = _al_win_set_system_mouse_cursor;
   vt.show_mouse_cursor = _al_win_show_mouse_cursor;
   vt.hide_mouse_cursor = _al_win_hide_mouse_cursor;
   vt.set_icons = _al_win_set_display_icons;
   vt.set_window_position = d3d11_set_window_position;
   vt.get_window_position = d3d11_get_window_position;
   vt.get_window_borders = _al_win_get_window_borders;
   vt.set_window_constraints = _al_win_set_window_constraints;
   vt.get_window_constraints = _al_win_get_window_constraints;
   vt.apply_window_constraints = _al_win_apply_window_constraints;
   vt.set_display_flag = _al_win_set_display_flag;
   vt.set_window_title = _al_win_set_window_title;

   vt.flush_vertex_cache = d3d11_flush_vertex_cache;
   vt.prepare_vertex_cache = d3d11_prepare_vertex_cache;
   vt.update_transformation = d3d11_update_transformation;
   vt.update_render_state = d3d11_update_render_state;
   vt.clear_depth_buffer = d3d11_clear_depth_buffer;

   vt.draw_prim = d3d11_draw_prim;
   vt.draw_prim_indexed = d3d11_draw_prim_indexed;
   vt.create_vertex_decl = d3d11_create_vertex_decl;
   vt.create_vertex_buffer = d3d11_create_vertex_buffer;
   vt.destroy_vertex_buffer = d3d11_destroy_vertex_buffer;
   vt.lock_vertex_buffer = d3d11_lock_vertex_buffer;
   vt.unlock_vertex_buffer = d3d11_unlock_vertex_buffer;
   vt.create_index_buffer = d3d11_create_index_buffer;
   vt.destroy_index_buffer = d3d11_destroy_index_buffer;
   vt.lock_index_buffer = d3d11_lock_index_buffer;
   vt.unlock_index_buffer = d3d11_unlock_index_buffer;
   vt.draw_vertex_buffer = d3d11_draw_vertex_buffer;
   vt.draw_indexed_buffer = d3d11_draw_indexed_buffer;

   _al_win_add_clipboard_functions(&vt);
   return &vt;
}

/* vim: set sts=3 sw=3 et: */
