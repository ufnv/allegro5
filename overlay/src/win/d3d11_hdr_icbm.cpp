/*
 *    ICBM extension: Direct3D 11 display driver - HDR output.
 *
 *    The same API and output as the Direct3D 9 HDR path (d3d_hdr_icbm.inc):
 *    al_set_new_display_hdr() before al_create_display(), then
 *    al_get_display_hdr(), al_set_display_hdr_enabled(),
 *    al_get/set_display_hdr_levels(). The game draws as before into the
 *    backbuffer bitmap, which is an FP16 render target here: 0..1 is sRGB,
 *    whatever goes above 1 is extra light on top of SDR white. At the flip one
 *    pass of the Direct3D 9 path's output shader turns it into the swap
 *    chain's scRGB (FP16) or HDR10 (10-bit PQ, Rec.2020); while Windows HDR is
 *    off for the monitor showing the window, or after
 *    al_set_display_hdr_enabled(false), the output is SDR (white = 1.0,
 *    nothing above it). Natively Direct3D 11, so no shared surfaces, no
 *    second device and no present queue.
 *
 *    The backbuffer bitmap says ALLEGRO_PIXEL_FORMAT_ABGR_F32: a lock converts
 *    the half floats, so al_get_pixel() reads values above 1. The display's
 *    format stays XRGB_8888, so new bitmaps are SDR as before.
 *
 *    Whether Windows HDR is on for the monitor, and its levels, is checked
 *    from a timer of the window thread: right after a window message that can
 *    change it (moved, display change...), once more a second later, else
 *    every 5 seconds (the SDR brightness slider sends nothing). The next flip
 *    acts on it.
 */

#include "d3d11_icbm.h"

ALLEGRO_DEBUG_CHANNEL("d3d11")

#define HDR_RECHECK      1.0
#define HDR_CHECK_PERIOD 5.0

static __declspec(thread) ALLEGRO_DISPLAY_D3D11 *timer_display = NULL;


static bool query_monitor(HMONITOR m, ICBM_D3D11_MONITOR *out)
{
   out->monitor = m;
   return _al_icbm_hdr_query(m, &out->hdr, &out->sdr_white, &out->max_nits, &out->max_reported);
}


/* The mode for a display being created: ALLEGRO_HDR_AUTO = scRGB if Windows
 * HDR is on for any monitor. */
int _al_d3d11_hdr_requested(void)
{
   int mode = _al_icbm_hdr_new_mode();

   if (mode == ALLEGRO_HDR_AUTO) {
      bool any = _al_icbm_hdr_any_monitor();
      ALLEGRO_INFO("HDR auto: Windows HDR is %s for any monitor\n", any ? "on" : "off");
      mode = any ? ALLEGRO_HDR_SCRGB : ALLEGRO_HDR_OFF;
   }
   return mode;
}


DXGI_FORMAT _al_d3d11_hdr_swap_format(int mode)
{
   return mode == ALLEGRO_HDR_HDR10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
}


static DXGI_COLOR_SPACE_TYPE color_space(ALLEGRO_DISPLAY_D3D11 *d, bool shown)
{
   if (d->hdr_mode != ALLEGRO_HDR_HDR10)
      return DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709; /* scRGB; SDR monitors show 1.0 as white */
   return shown ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
}


static bool set_color_space(ALLEGRO_DISPLAY_D3D11 *d, bool shown)
{
   IDXGISwapChain3 *sc3 = NULL;
   DXGI_COLOR_SPACE_TYPE space = color_space(d, shown);
   UINT support = 0;
   bool ok;

   if (FAILED(d->swap->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&sc3)))
      return false;
   ok = SUCCEEDED(sc3->CheckColorSpaceSupport(space, &support)) &&
      (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
      SUCCEEDED(sc3->SetColorSpace1(space));
   sc3->Release();
   return ok;
}


/* As icbm_hdr_update_levels: the monitor's levels unless the game set its
 * own; while the output is SDR, white is scRGB 1.0 and nothing goes above. */
static void update_levels(ALLEGRO_DISPLAY_D3D11 *d)
{
   float *l = d->hdr_levels; /* sdr_white, max_nits, knee, hdr10 */

   if (!d->hdr_shown) {
      l[0] = l[1] = l[2] = 80.0f;
      l[3] = d->hdr_mode == ALLEGRO_HDR_HDR10 ? 2.0f : 0.0f;
   }
   else {
      l[0] = d->hdr_user_white > 0.0f ? d->hdr_user_white :
         d->hdr_cur.sdr_white > 0.0f ? d->hdr_cur.sdr_white : 200.0f;
      l[1] = d->hdr_user_max > 0.0f ? d->hdr_user_max :
         d->hdr_cur.max_nits > 0.0f ? d->hdr_cur.max_nits : 1000.0f;
      if (l[1] < l[0])
         l[1] = l[0];
      l[2] = l[0] + 0.75f * (l[1] - l[0]);
      l[3] = d->hdr_mode == ALLEGRO_HDR_HDR10 ? 1.0f : 0.0f;
   }
   d->hdr_levels_dirty = true;
}


static void set_shown(ALLEGRO_DISPLAY_D3D11 *d, bool shown)
{
   d->hdr_shown = shown;
   update_levels(d);
   if (d->hdr_mode == ALLEGRO_HDR_HDR10)
      set_color_space(d, shown);
   ALLEGRO_INFO("HDR output: %s (SDR white %.0f nits, peak %.0f nits)\n",
      shown ? "HDR" : "SDR, Windows HDR off or disabled", d->hdr_levels[0], d->hdr_levels[1]);
}


/* After the swap chain is made with the HDR format: its colour space, the
 * output shader, the monitor. False: no HDR (the caller makes an SDR swap
 * chain instead). */
bool _al_d3d11_hdr_setup(ALLEGRO_DISPLAY_D3D11 *d)
{
   pD3DCompile compile = _al_d3d11_compiler();
   const char *src = _al_icbm_hdr_output_shader();
   ID3DBlob *vcode = NULL, *pcode = NULL, *errors = NULL;
   D3D11_BUFFER_DESC bd;
   bool ok = false;

   if (!d->flip_model) {
      ALLEGRO_WARN("HDR needs a flip-model swap chain\n");
      return false;
   }
   if (!set_color_space(d, false) && !set_color_space(d, true)) {
      ALLEGRO_WARN("HDR colour space not supported\n");
      return false;
   }
   if (compile &&
       SUCCEEDED(compile(src, strlen(src), "icbm_hdr", NULL, NULL, "vs_main", "vs_4_0", 0, 0, &vcode, &errors)) &&
       SUCCEEDED(compile(src, strlen(src), "icbm_hdr", NULL, NULL, "ps_main", "ps_4_0", 0, 0, &pcode, &errors)) &&
       SUCCEEDED(d->dev->CreateVertexShader(vcode->GetBufferPointer(), vcode->GetBufferSize(), NULL, &d->hdr_vs)) &&
       SUCCEEDED(d->dev->CreatePixelShader(pcode->GetBufferPointer(), pcode->GetBufferSize(), NULL, &d->hdr_ps))) {
      memset(&bd, 0, sizeof(bd));
      bd.ByteWidth = 16;
      bd.Usage = D3D11_USAGE_DEFAULT;
      bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      ok = SUCCEEDED(d->dev->CreateBuffer(&bd, NULL, &d->hdr_cb));
   }
   if (errors) {
      ALLEGRO_ERROR("HDR shader: %s\n", (const char *)errors->GetBufferPointer());
      errors->Release();
   }
   if (vcode) vcode->Release();
   if (pcode) pcode->Release();
   if (!ok) {
      _al_d3d11_hdr_release(d);
      return false;
   }

   if (!d->hdr_cs_ready) {
      InitializeCriticalSection(&d->hdr_cs);
      d->hdr_cs_ready = true;
   }
   d->hdr_enabled = true;
   query_monitor(MonitorFromWindow(d->win_display.window, MONITOR_DEFAULTTONEAREST), &d->hdr_cur);
   d->hdr_output = d->hdr_cur;
   d->hdr_last_check = al_get_time();
   ALLEGRO_INFO("HDR path on (%s)\n", d->hdr_mode == ALLEGRO_HDR_HDR10 ? "HDR10" : "scRGB");
   set_shown(d, d->hdr_enabled && d->hdr_cur.hdr);
   return true;
}


void _al_d3d11_hdr_release(ALLEGRO_DISPLAY_D3D11 *d)
{
   if (d->hdr_vs) { d->hdr_vs->Release(); d->hdr_vs = NULL; }
   if (d->hdr_ps) { d->hdr_ps->Release(); d->hdr_ps = NULL; }
   if (d->hdr_cb) { d->hdr_cb->Release(); d->hdr_cb = NULL; }
}


void _al_d3d11_hdr_destroy(ALLEGRO_DISPLAY_D3D11 *d)
{
   _al_d3d11_hdr_release(d);
   if (d->hdr_cs_ready) {
      DeleteCriticalSection(&d->hdr_cs);
      d->hdr_cs_ready = false;
   }
}


/* At the flip, before Present: the output pass from the FP16 backbuffer into
 * the swap chain's buffer. Leaves the pipeline's bindings unknown. */
void _al_d3d11_hdr_output(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)d->backbuffer->extra;
   ID3D11ShaderResourceView *none = NULL;
   D3D11_VIEWPORT vp;
   D3D11_RECT r;
   bool changed = false, want;

   EnterCriticalSection(&d->hdr_cs);
   if (d->hdr_output_changed) {
      d->hdr_cur = d->hdr_output;
      d->hdr_output_changed = false;
      changed = true;
   }
   LeaveCriticalSection(&d->hdr_cs);
   want = d->hdr_enabled && d->hdr_cur.hdr;
   if (want != d->hdr_shown)
      set_shown(d, want);
   else {
      if (changed)
         update_levels(d);
   }
   if (d->hdr_levels_dirty) {
      d->ctx->UpdateSubresource(d->hdr_cb, 0, NULL, d->hdr_levels, 0, 0);
      d->hdr_levels_dirty = false;
   }

   vp.TopLeftX = 0; vp.TopLeftY = 0;
   vp.Width = (FLOAT)d->backbuffer->w; vp.Height = (FLOAT)d->backbuffer->h;
   vp.MinDepth = 0; vp.MaxDepth = 1;
   r.left = 0; r.top = 0; r.right = d->backbuffer->w; r.bottom = d->backbuffer->h;
   d->ctx->OMSetRenderTargets(1, &d->sc_rtv, NULL);
   d->ctx->OMSetBlendState(NULL, NULL, 0xFFFFFFFF);
   d->ctx->OMSetDepthStencilState(NULL, 0);
   d->ctx->RSSetViewports(1, &vp);
   d->ctx->RSSetScissorRects(1, &r);
   d->ctx->IASetInputLayout(NULL);
   d->ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   d->ctx->VSSetShader(d->hdr_vs, NULL, 0);
   d->ctx->PSSetShader(d->hdr_ps, NULL, 0);
   d->ctx->PSSetConstantBuffers(0, 1, &d->hdr_cb);
   d->ctx->PSSetShaderResources(0, 1, &e->srv);
   d->ctx->Draw(3, 0);
   d->ctx->PSSetShaderResources(0, 1, &none);
   _al_d3d11_forget_bindings(d);
}


/* Window thread: a timer to check the monitor. */
static void CALLBACK hdr_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
   ALLEGRO_DISPLAY_D3D11 *d = timer_display;
   ICBM_D3D11_MONITOR m;
   double now;
   (void)hwnd; (void)msg; (void)id; (void)time;

   if (!d || !d->hdr_mode || !d->hdr_cs_ready)
      return;
   now = al_get_time();
   if (d->hdr_check_requested) {
      d->hdr_check_requested = false;
      d->hdr_recheck_at = now + HDR_RECHECK;
      d->hdr_last_check = 0.0;
   }
   else {
      if (d->hdr_recheck_at > 0.0 && now >= d->hdr_recheck_at) {
         d->hdr_recheck_at = 0.0;
         d->hdr_last_check = 0.0;
      }
   }
   if (now - d->hdr_last_check < HDR_CHECK_PERIOD)
      return;
   d->hdr_last_check = now;
   if (!query_monitor(MonitorFromWindow(d->win_display.window, MONITOR_DEFAULTTONEAREST), &m))
      return;

   EnterCriticalSection(&d->hdr_cs);
   if (m.hdr != d->hdr_output.hdr)
      ALLEGRO_INFO("HDR: Windows HDR is now %s for the monitor showing the window\n", m.hdr ? "on" : "off");
   /* as the Direct3D 9 path: keep the first peak a monitor reported while HDR
    * stays on (laptop panels report another one when dimmed), unless that
    * was the 1000 nits guess */
   if (m.hdr && d->hdr_output.hdr && m.monitor == d->hdr_output.monitor &&
         (d->hdr_output.max_reported || !m.max_reported)) {
      m.max_nits = d->hdr_output.max_nits;
      m.max_reported = d->hdr_output.max_reported;
   }
   if (m.monitor != d->hdr_output.monitor || m.hdr != d->hdr_output.hdr ||
         m.sdr_white != d->hdr_output.sdr_white || m.max_nits != d->hdr_output.max_nits) {
      d->hdr_output = m;
      d->hdr_output_changed = true;
   }
   LeaveCriticalSection(&d->hdr_cs);
}


void _al_d3d11_hdr_window_thread(ALLEGRO_DISPLAY_D3D11 *d)
{
   timer_display = d;
   SetTimer(NULL, 0, 200, hdr_timer);
}


/* ---- the HDR API for a Direct3D 11 display (called from d3d_hdr_icbm.inc) */

void _al_d3d11_hdr_window_message(ALLEGRO_DISPLAY *display, UINT message)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;

   if (!d->hdr_mode)
      return;
   switch (message) {
      case WM_DISPLAYCHANGE:
      case WM_SETTINGCHANGE:
      case WM_EXITSIZEMOVE:
      case WM_WINDOWPOSCHANGED:
      case WM_DPICHANGED:
      case WM_ACTIVATEAPP:
         d->hdr_check_requested = true;
         break;
   }
}

int _al_d3d11_hdr_mode(ALLEGRO_DISPLAY *display)
{
   return ((ALLEGRO_DISPLAY_D3D11 *)display)->hdr_mode;
}

void _al_d3d11_hdr_set_enabled(ALLEGRO_DISPLAY *display, bool enabled)
{
   ((ALLEGRO_DISPLAY_D3D11 *)display)->hdr_enabled = enabled;
}

void _al_d3d11_hdr_get_levels(ALLEGRO_DISPLAY *display, float *sdr_white_nits, float *max_nits)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;
   bool on = d->hdr_mode != ALLEGRO_HDR_OFF;

   if (sdr_white_nits)
      *sdr_white_nits = on ? d->hdr_levels[0] : 0.0f;
   if (max_nits)
      *max_nits = on ? d->hdr_levels[1] : 0.0f;
}

void _al_d3d11_hdr_set_levels(ALLEGRO_DISPLAY *display, float sdr_white_nits, float max_nits)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;

   if (!d->hdr_mode)
      return;
   d->hdr_user_white = sdr_white_nits > 0.0f ? sdr_white_nits : 0.0f;
   d->hdr_user_max = max_nits > 0.0f ? max_nits : 0.0f;
   update_levels(d);
}

/* vim: set sts=3 sw=3 et: */
