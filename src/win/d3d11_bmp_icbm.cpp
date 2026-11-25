/*
 *    ICBM extension: Direct3D 11 display driver - bitmaps.
 *
 *    A video bitmap is one texture (render target and shader resource; BC1-3
 *    for the compressed formats) and nothing in RAM. A lock reads the region
 *    back through a staging texture (none for a write-only lock) into a buffer
 *    in the texture's format; the unlock uploads it with UpdateSubresource.
 */

#include "d3d11_icbm.h"
#include <math.h>

#include "allegro5/internal/aintern_pixels.h"
#include "allegro5/internal/aintern_memblit.h"

ALLEGRO_DEBUG_CHANNEL("d3d11")

static ALLEGRO_BITMAP_INTERFACE vt;


static bool format_usable(ALLEGRO_DISPLAY_D3D11 *d, DXGI_FORMAT f, bool render_target)
{
   UINT support = 0;
   UINT need = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;

   if (render_target)
      need |= D3D11_FORMAT_SUPPORT_RENDER_TARGET;
   if (FAILED(d->dev->CheckFormatSupport(f, &support)))
      return false;
   return (support & need) == need;
}


/* The DXGI format for an Allegro format and the Allegro format that texture
 * really holds (the closest one Direct3D 11 has). */
DXGI_FORMAT _al_d3d11_dxgi_format(ALLEGRO_DISPLAY_D3D11 *d, int format, int *texture_format)
{
   switch (format) {
      case ALLEGRO_PIXEL_FORMAT_ARGB_8888:
      case ALLEGRO_PIXEL_FORMAT_XRGB_8888:
         *texture_format = format;
         return DXGI_FORMAT_B8G8R8A8_UNORM;
      case ALLEGRO_PIXEL_FORMAT_ABGR_8888:
      case ALLEGRO_PIXEL_FORMAT_XBGR_8888:
      case ALLEGRO_PIXEL_FORMAT_ABGR_8888_LE:
         *texture_format = format;
         return DXGI_FORMAT_R8G8B8A8_UNORM;
      case ALLEGRO_PIXEL_FORMAT_ABGR_F32:
         *texture_format = format;
         return DXGI_FORMAT_R32G32B32A32_FLOAT;
      case ALLEGRO_PIXEL_FORMAT_SINGLE_CHANNEL_8:
         *texture_format = format;
         return DXGI_FORMAT_R8_UNORM;
      case ALLEGRO_PIXEL_FORMAT_RGB_565:
         if (d && format_usable(d, DXGI_FORMAT_B5G6R5_UNORM, true)) {
            *texture_format = format;
            return DXGI_FORMAT_B5G6R5_UNORM;
         }
         break;
      case ALLEGRO_PIXEL_FORMAT_COMPRESSED_RGBA_DXT1:
         *texture_format = format;
         return DXGI_FORMAT_BC1_UNORM;
      case ALLEGRO_PIXEL_FORMAT_COMPRESSED_RGBA_DXT3:
         *texture_format = format;
         return DXGI_FORMAT_BC2_UNORM;
      case ALLEGRO_PIXEL_FORMAT_COMPRESSED_RGBA_DXT5:
         *texture_format = format;
         return DXGI_FORMAT_BC3_UNORM;
      default:
         break;
   }
   *texture_format = ALLEGRO_PIXEL_FORMAT_ARGB_8888;
   return DXGI_FORMAT_B8G8R8A8_UNORM;
}


ALLEGRO_BITMAP *_al_d3d11_create_bitmap(ALLEGRO_DISPLAY *display, int w, int h, int format, int flags)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;
   ALLEGRO_BITMAP *bitmap;
   ALLEGRO_BITMAP_EXTRA_D3D11 *extra;
   int texture_format;
   DXGI_FORMAT dxgi;

   if (!_al_pixel_format_is_real(format))
      format = _al_get_real_pixel_format(display, format);
   dxgi = _al_d3d11_dxgi_format(d, format, &texture_format);

   bitmap = (ALLEGRO_BITMAP *)al_calloc(1, sizeof(*bitmap));
   extra = (ALLEGRO_BITMAP_EXTRA_D3D11 *)al_calloc(1, sizeof(*extra));
   if (!bitmap || !extra) {
      al_free(bitmap);
      al_free(extra);
      return NULL;
   }
   bitmap->vt = _al_bitmap_d3d11_driver();
   bitmap->_format = texture_format;
   bitmap->_memory_format = texture_format;
   bitmap->_flags = flags | ALLEGRO_VIDEO_BITMAP;
   bitmap->pitch = w * al_get_pixel_size(texture_format);
   if (_al_pixel_format_is_compressed(texture_format))
      bitmap->pitch = w * 4; /* the core's assert wants pitch >= w * pixel size */
   bitmap->memory = NULL;
   bitmap->extra = extra;
   extra->display = d;
   extra->dxgi_format = dxgi;
   extra->texture_format = texture_format;
   return bitmap;
}


static void release_lock_resources(ALLEGRO_BITMAP_EXTRA_D3D11 *e)
{
   if (e->staging) { e->staging->Release(); e->staging = NULL; }
   e->staging_w = e->staging_h = 0;
}


void _al_d3d11_destroy_bitmap_resources(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;

   if (!e)
      return;
   if (e->srv) { e->srv->Release(); e->srv = NULL; }
   if (e->rtv) { e->rtv->Release(); e->rtv = NULL; }
   if (e->dsv) { e->dsv->Release(); e->dsv = NULL; }
   if (e->depth_tex) { e->depth_tex->Release(); e->depth_tex = NULL; }
   if (e->tex) { e->tex->Release(); e->tex = NULL; }
   release_lock_resources(e);
}


/* A depth buffer for a bitmap with al_set_new_bitmap_depth, or the
 * backbuffer's with ALLEGRO_DEPTH_SIZE. */
bool _al_d3d11_bitmap_depth(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   D3D11_TEXTURE2D_DESC td;

   memset(&td, 0, sizeof(td));
   td.Width = bitmap->w;
   td.Height = bitmap->h;
   td.MipLevels = 1;
   td.ArraySize = 1;
   td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
   td.SampleDesc.Count = 1;
   td.Usage = D3D11_USAGE_DEFAULT;
   td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
   if (FAILED(d->dev->CreateTexture2D(&td, NULL, &e->depth_tex)))
      return false;
   if (FAILED(d->dev->CreateDepthStencilView(e->depth_tex, NULL, &e->dsv))) {
      e->depth_tex->Release();
      e->depth_tex = NULL;
      return false;
   }
   d->ctx->ClearDepthStencilView(e->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
   return true;
}


static bool d3d11_upload_bitmap(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d = e->display;
   bool compressed = _al_pixel_format_is_compressed(e->texture_format);
   bool mip = (bitmap->_flags & ALLEGRO_MIPMAP) && !compressed;
   D3D11_TEXTURE2D_DESC td;
   HRESULT hr;

   if (e->tex || e->is_backbuffer)
      return true;

   memset(&td, 0, sizeof(td));
   td.Width = bitmap->w > 0 ? bitmap->w : 1;
   td.Height = bitmap->h > 0 ? bitmap->h : 1;
   if (compressed) {
      /* block compressed textures are whole blocks */
      td.Width = (td.Width + 3) & ~3u;
      td.Height = (td.Height + 3) & ~3u;
   }
   td.MipLevels = mip ? 0 : 1;
   td.ArraySize = 1;
   td.Format = e->dxgi_format;
   td.SampleDesc.Count = 1;
   td.Usage = D3D11_USAGE_DEFAULT;
   td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (compressed ? 0 : D3D11_BIND_RENDER_TARGET);
   td.MiscFlags = mip ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;

   hr = d->dev->CreateTexture2D(&td, NULL, &e->tex);
   if (FAILED(hr)) {
      ALLEGRO_ERROR("CreateTexture2D %dx%d format %d failed: 0x%08X\n", td.Width, td.Height,
         (int)td.Format, (unsigned)hr);
      _al_d3d11_check_removed(d, hr, "CreateTexture2D");
      return false;
   }
   e->tex->GetDesc(&td);
   e->mip_levels = td.MipLevels;
   if (FAILED(d->dev->CreateShaderResourceView(e->tex, NULL, &e->srv))) {
      _al_d3d11_destroy_bitmap_resources(bitmap);
      return false;
   }
   if (!compressed) {
      D3D11_RENDER_TARGET_VIEW_DESC rd;
      memset(&rd, 0, sizeof(rd));
      rd.Format = td.Format;
      rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      rd.Texture2D.MipSlice = 0;
      if (FAILED(d->dev->CreateRenderTargetView(e->tex, &rd, &e->rtv))) {
         _al_d3d11_destroy_bitmap_resources(bitmap);
         return false;
      }
      {
         float zero[4] = { 0, 0, 0, 0 };
         d->ctx->ClearRenderTargetView(e->rtv, zero);
      }
   }
   if (bitmap->_depth > 0 && !compressed) {
      if (!_al_d3d11_bitmap_depth(d, bitmap))
         ALLEGRO_WARN("No depth buffer for a %dx%d bitmap\n", bitmap->w, bitmap->h);
   }
   e->mipmaps_dirty = mip;
   return true;
}


static void d3d11_destroy_bitmap(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d;

   if (!e)
      return;
   d = e->display;
   if (d) {
      ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
      if (disp->cache_texture == (uintptr_t)bitmap)
         _al_d3d11_flush_if_current(d);
      if (d->target == bitmap || (d->target && d->target->parent == bitmap)) {
         _al_d3d11_flush_if_current(d);
         d->ctx->OMSetRenderTargets(0, NULL, NULL);
         d->target = NULL;
      }
   }
   if (e->is_backbuffer) {
      /* the swap chain's buffer views belong to the display */
      release_lock_resources(e);
   }
   else {
      _al_d3d11_destroy_bitmap_resources(bitmap);
   }
   al_free(e->lock_buffer);
   al_free(e);
   bitmap->extra = NULL;
}


static ID3D11Texture2D *staging_for(ALLEGRO_BITMAP_EXTRA_D3D11 *e, int w, int h)
{
   ALLEGRO_DISPLAY_D3D11 *d = e->display;
   D3D11_TEXTURE2D_DESC td;

   if (e->staging && e->staging_w >= w && e->staging_h >= h)
      return e->staging;
   release_lock_resources(e);
   memset(&td, 0, sizeof(td));
   td.Width = w;
   td.Height = h;
   td.MipLevels = 1;
   td.ArraySize = 1;
   td.Format = e->dxgi_format;
   td.SampleDesc.Count = 1;
   td.Usage = D3D11_USAGE_STAGING;
   td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   if (FAILED(d->dev->CreateTexture2D(&td, NULL, &e->staging)))
      return NULL;
   e->staging_w = w;
   e->staging_h = h;
   return e->staging;
}


/* Copies the texture's region into `dst` (rows of `row_bytes`, `rows` of them;
 * for a compressed format rows of blocks). */
static bool read_back(ALLEGRO_BITMAP_EXTRA_D3D11 *e, int x, int y, int w, int h,
   unsigned char *dst, int pitch, int row_bytes, int rows)
{
   ALLEGRO_DISPLAY_D3D11 *d = e->display;
   ID3D11Texture2D *st = staging_for(e, w, h);
   D3D11_BOX box;
   D3D11_MAPPED_SUBRESOURCE m;
   HRESULT hr;
   int r;

   if (!d->removed && st) {
      box.left = x; box.right = x + w;
      box.top = y; box.bottom = y + h;
      box.front = 0; box.back = 1;
      d->ctx->CopySubresourceRegion(st, 0, 0, 0, 0, e->tex, 0, &box);
      hr = d->ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
      if (FAILED(hr))
         _al_d3d11_check_removed(d, hr, "Map (read back)");
      else
         goto mapped;
   }
   else if (!st)
      _al_d3d11_check_removed(d, S_OK, "staging texture");
   /* the device removed: the texture holds nothing any more, the lock reads
    * zeros (as a lost plain-D3D9 device's not preserved bitmaps) */
   if (d->removed) {
      for (r = 0; r < rows; r++)
         memset(dst + r * pitch, 0, row_bytes);
      return true;
   }
   return false;

mapped:
   for (r = 0; r < rows; r++)
      memcpy(dst + r * pitch, (unsigned char *)m.pData + r * m.RowPitch, row_bytes);
   d->ctx->Unmap(st, 0);
   /* a staging texture is kept for bitmaps locked again (as the D3D9 lean
    * bitmaps from their second lock); a big one only while in use */
   if ((size_t)e->staging_w * e->staging_h > 1024 * 1024)
      release_lock_resources(e);
   return true;
}


/* The HDR backbuffer: FP16 texels, ABGR_F32 for Allegro. */
static bool is_half(ALLEGRO_BITMAP_EXTRA_D3D11 *e)
{
   return e->dxgi_format == DXGI_FORMAT_R16G16B16A16_FLOAT && e->texture_format == ALLEGRO_PIXEL_FORMAT_ABGR_F32;
}

static float half_to_float(unsigned short h)
{
   unsigned int s = (h >> 15) & 1, ex = (h >> 10) & 31, m = h & 1023, bits;
   float f;
   if (ex == 0) {
      f = ldexpf((float)m, -24);
      return s ? -f : f;
   }
   if (ex == 31)
      bits = (s << 31) | 0x7F800000u | (m << 13);
   else
      bits = (s << 31) | ((ex + 112) << 23) | (m << 13);
   memcpy(&f, &bits, 4);
   return f;
}

static unsigned short float_to_half(float f)
{
   unsigned int bits, s, m;
   int ex;
   memcpy(&bits, &f, 4);
   s = (bits >> 16) & 0x8000;
   ex = (int)((bits >> 23) & 255) - 127 + 15;
   m = bits & 0x7FFFFF;
   if (((bits >> 23) & 255) == 255)
      return (unsigned short)(s | 0x7C00 | (m ? 0x200 : 0));
   if (ex >= 31)
      return (unsigned short)(s | 0x7C00);
   if (ex <= 0) {
      if (ex < -10)
         return (unsigned short)s;
      m |= 0x800000;
      return (unsigned short)(s | ((m >> (14 - ex)) + ((m >> (13 - ex)) & 1)));
   }
   return (unsigned short)(s + (ex << 10) + (m >> 13) + ((m >> 12) & 1));
}

static ALLEGRO_LOCKED_REGION *d3d11_lock_region(ALLEGRO_BITMAP *bitmap, int x, int y, int w, int h,
   int format, int flags)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d = e->display;
   int tf = e->texture_format;
   int psize = al_get_pixel_size(tf);
   int f;

   if (_al_pixel_format_is_compressed(tf))
      return NULL;
   f = _al_get_real_pixel_format(al_get_current_display(), format);
   if (f < 0)
      return NULL;

   /* the display's batched quads first - by the thread drawing them only:
    * ICBM fills video bitmaps from worker threads (BigTextureHandler) */
   _al_d3d11_flush_if_current(d);

   e->lock_pitch = w * psize;
   e->lock_buffer = (unsigned char *)al_malloc((size_t)e->lock_pitch * h);
   if (!e->lock_buffer)
      return NULL;
   if (!(flags & ALLEGRO_LOCK_WRITEONLY) && is_half(e)) {
      unsigned short *tmp = (unsigned short *)al_malloc((size_t)w * h * 8);
      bool ok = tmp && read_back(e, x, y, w, h, (unsigned char *)tmp, w * 8, w * 8, h);
      int i;
      for (i = 0; ok && i < w * h * 4; i++)
         ((float *)e->lock_buffer)[i] = half_to_float(tmp[i]);
      al_free(tmp);
      if (!ok) {
         al_free(e->lock_buffer);
         e->lock_buffer = NULL;
         return NULL;
      }
      flags |= ALLEGRO_LOCK_WRITEONLY; /* read */
   }
   if (!(flags & ALLEGRO_LOCK_WRITEONLY)) {
      if (!read_back(e, x, y, w, h, e->lock_buffer, e->lock_pitch, e->lock_pitch, h)) {
         ALLEGRO_ERROR("Reading back a %dx%d region failed\n", w, h);
         al_free(e->lock_buffer);
         e->lock_buffer = NULL;
         return NULL;
      }
   }

   if (format == ALLEGRO_PIXEL_FORMAT_ANY || f == tf) {
      bitmap->locked_region.data = e->lock_buffer;
      bitmap->locked_region.format = tf;
      bitmap->locked_region.pitch = e->lock_pitch;
      bitmap->locked_region.pixel_size = psize;
   }
   else {
      bitmap->locked_region.pitch = al_get_pixel_size(f) * w;
      bitmap->locked_region.data = al_malloc((size_t)bitmap->locked_region.pitch * h);
      bitmap->locked_region.format = f;
      bitmap->locked_region.pixel_size = al_get_pixel_size(f);
      if (!(bitmap->lock_flags & ALLEGRO_LOCK_WRITEONLY)) {
         _al_convert_bitmap_data(e->lock_buffer, tf, e->lock_pitch,
            bitmap->locked_region.data, f, bitmap->locked_region.pitch,
            0, 0, 0, 0, w, h);
      }
   }
   return &bitmap->locked_region;
}


static void d3d11_unlock_region(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d = e->display;
   int tf = e->texture_format;

   if (bitmap->locked_region.format != tf) {
      if (!(bitmap->lock_flags & ALLEGRO_LOCK_READONLY)) {
         _al_convert_bitmap_data(bitmap->locked_region.data, bitmap->locked_region.format,
            bitmap->locked_region.pitch, e->lock_buffer, tf, e->lock_pitch,
            0, 0, 0, 0, bitmap->lock_w, bitmap->lock_h);
      }
      al_free(bitmap->locked_region.data);
   }
   if (!(bitmap->lock_flags & ALLEGRO_LOCK_READONLY)) {
      D3D11_BOX box;
      box.left = bitmap->lock_x; box.right = bitmap->lock_x + bitmap->lock_w;
      box.top = bitmap->lock_y; box.bottom = bitmap->lock_y + bitmap->lock_h;
      box.front = 0; box.back = 1;
      if (is_half(e)) {
         int n = bitmap->lock_w * bitmap->lock_h * 4, i;
         unsigned short *tmp = (unsigned short *)al_malloc((size_t)n * 2);
         if (tmp) {
            for (i = 0; i < n; i++)
               tmp[i] = float_to_half(((float *)e->lock_buffer)[i]);
            d->ctx->UpdateSubresource(e->tex, 0, &box, tmp, bitmap->lock_w * 8, 0);
            al_free(tmp);
         }
      }
      else {
         d->ctx->UpdateSubresource(e->tex, 0, &box, e->lock_buffer, e->lock_pitch, 0);
      }
      if (e->mip_levels > 1)
         e->mipmaps_dirty = true;
   }
   al_free(e->lock_buffer);
   e->lock_buffer = NULL;
}


static ALLEGRO_LOCKED_REGION *d3d11_lock_compressed_region(ALLEGRO_BITMAP *bitmap, int x, int y,
   int w, int h, int flags)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   int tf = e->texture_format;
   int bw = al_get_pixel_block_width(tf), bh = al_get_pixel_block_height(tf);
   int bsize = al_get_pixel_block_size(tf);
   int rows = (h + bh - 1) / bh;

   if (!_al_pixel_format_is_compressed(tf))
      return NULL;
   _al_d3d11_flush_if_current(e->display);
   e->lock_pitch = ((w + bw - 1) / bw) * bsize;
   e->lock_buffer = (unsigned char *)al_malloc((size_t)e->lock_pitch * rows);
   if (!e->lock_buffer)
      return NULL;
   if (!(flags & ALLEGRO_LOCK_WRITEONLY)) {
      if (!read_back(e, x, y, w, h, e->lock_buffer, e->lock_pitch, e->lock_pitch, rows)) {
         al_free(e->lock_buffer);
         e->lock_buffer = NULL;
         return NULL;
      }
   }
   bitmap->locked_region.data = e->lock_buffer;
   bitmap->locked_region.format = tf;
   bitmap->locked_region.pitch = e->lock_pitch;
   bitmap->locked_region.pixel_size = bsize;
   return &bitmap->locked_region;
}


static void d3d11_unlock_compressed_region(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d = e->display;

   if (!(bitmap->lock_flags & ALLEGRO_LOCK_READONLY)) {
      D3D11_BOX box;
      int tf = e->texture_format;
      int bw = al_get_pixel_block_width(tf), bh = al_get_pixel_block_height(tf);
      box.left = bitmap->lock_x;
      box.right = bitmap->lock_x + ((bitmap->lock_w + bw - 1) / bw) * bw;
      box.top = bitmap->lock_y;
      box.bottom = bitmap->lock_y + ((bitmap->lock_h + bh - 1) / bh) * bh;
      box.front = 0; box.back = 1;
      d->ctx->UpdateSubresource(e->tex, 0, &box, e->lock_buffer, e->lock_pitch, 0);
   }
   al_free(e->lock_buffer);
   e->lock_buffer = NULL;
}


static void d3d11_update_clipping_rectangle(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = _al_d3d11_extra(bitmap);
   ALLEGRO_DISPLAY_D3D11 *d = e ? e->display : NULL;

   if (d && d->target == bitmap)
      _al_d3d11_apply_scissor(d);
}


static void d3d11_draw_quad(ALLEGRO_DISPLAY *disp, ALLEGRO_BITMAP *bitmap, ALLEGRO_COLOR tint,
   float sx, float sy, float sw, float sh)
{
   ALLEGRO_VERTEX *v;
   float tw = (float)bitmap->w, th = (float)bitmap->h;
   float u0 = sx / tw, v0 = sy / th, u1 = (sx + sw) / tw, v1 = (sy + sh) / th;
   int i;

   if (disp->num_cache_vertices != 0 && (uintptr_t)bitmap != disp->cache_texture)
      disp->vt->flush_vertex_cache(disp);
   disp->cache_texture = (uintptr_t)bitmap;

   v = (ALLEGRO_VERTEX *)disp->vt->prepare_vertex_cache(disp, 6);
   v[0].x = 0;  v[0].y = 0;  v[0].u = u0; v[0].v = v0;
   v[1].x = sw; v[1].y = 0;  v[1].u = u1; v[1].v = v0;
   v[2].x = sw; v[2].y = sh; v[2].u = u1; v[2].v = v1;
   v[5].x = 0;  v[5].y = sh; v[5].u = u0; v[5].v = v1;
   for (i = 0; i < 6; i++) {
      if (i == 3 || i == 4)
         continue;
      v[i].z = 0;
      v[i].color = tint;
      if (disp->cache_enabled)
         al_transform_coordinates_3d(al_get_current_transform(), &v[i].x, &v[i].y, &v[i].z);
   }
   v[3] = v[0];
   v[4] = v[2];

   if (!disp->cache_enabled)
      disp->vt->flush_vertex_cache(disp);
}


static void d3d11_draw_bitmap_region(ALLEGRO_BITMAP *bitmap, ALLEGRO_COLOR tint,
   float sx, float sy, float sw, float sh, int flags)
{
   ALLEGRO_BITMAP *target = al_get_target_bitmap();
   ALLEGRO_DISPLAY *disp = _al_get_bitmap_display(target);
   ALLEGRO_BITMAP *root = target->parent ? target->parent : target;
   ALLEGRO_BITMAP_EXTRA_D3D11 *se = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   (void)flags;

   if (!disp || !_al_d3d11_is_d3d11_display(disp) || bitmap->locked || root->locked ||
         !se || !se->srv || _al_get_bitmap_display(bitmap) != disp) {
      _al_draw_bitmap_region_memory(bitmap, tint, (int)sx, (int)sy, (int)sw, (int)sh, 0, 0, flags);
      return;
   }
   d3d11_draw_quad(disp, bitmap, tint, sx, sy, sw, sh);
}


static void d3d11_bitmap_pointer_changed(ALLEGRO_BITMAP *bitmap, ALLEGRO_BITMAP *old)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bitmap->extra;
   ALLEGRO_DISPLAY_D3D11 *d = e ? e->display : NULL;

   if (!d)
      return;
   if (d->target == old)
      d->target = bitmap;
   if (d->backbuffer == old)
      d->backbuffer = bitmap;
   if (((ALLEGRO_DISPLAY *)d)->cache_texture == (uintptr_t)old)
      ((ALLEGRO_DISPLAY *)d)->cache_texture = (uintptr_t)bitmap;
}


static void d3d11_backup_dirty_bitmap(ALLEGRO_BITMAP *bitmap)
{
   /* Direct3D 11 loses no textures. */
   bitmap->dirty = false;
}


ALLEGRO_BITMAP_INTERFACE *_al_bitmap_d3d11_driver(void)
{
   if (vt.draw_bitmap_region)
      return &vt;
   vt.id = 0x0D311;
   vt.draw_bitmap_region = d3d11_draw_bitmap_region;
   vt.upload_bitmap = d3d11_upload_bitmap;
   vt.update_clipping_rectangle = d3d11_update_clipping_rectangle;
   vt.destroy_bitmap = d3d11_destroy_bitmap;
   vt.lock_region = d3d11_lock_region;
   vt.unlock_region = d3d11_unlock_region;
   vt.lock_compressed_region = d3d11_lock_compressed_region;
   vt.unlock_compressed_region = d3d11_unlock_compressed_region;
   vt.bitmap_pointer_changed = d3d11_bitmap_pointer_changed;
   vt.backup_dirty_bitmap = d3d11_backup_dirty_bitmap;
   return &vt;
}


/* The backbuffer bitmap: its texture and views are the swap chain's buffer,
 * set by _al_d3d11_backbuffer_attach (again after every resize). */
ALLEGRO_BITMAP *_al_d3d11_create_backbuffer(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   ALLEGRO_BITMAP *bb;
   ALLEGRO_BITMAP_EXTRA_D3D11 *e;

   bb = _al_d3d11_create_bitmap(disp, disp->w, disp->h, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_VIDEO_BITMAP);
   if (!bb)
      return NULL;
   e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bb->extra;
   e->is_backbuffer = true;
   if (d->hdr_mode) {
      /* FP16; locks convert to and from 32-bit floats */
      bb->_format = ALLEGRO_PIXEL_FORMAT_ABGR_F32;
      e->dxgi_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
   }
   else {
      bb->_format = disp->backbuffer_format;
      e->dxgi_format = d->bb_format;
   }
   bb->_memory_format = bb->_format;
   e->texture_format = bb->_format;
   bb->_display = disp;
   bb->w = disp->w;
   bb->h = disp->h;
   bb->cl = 0; bb->ct = 0;
   bb->cr_excl = disp->w; bb->cb_excl = disp->h;
   bb->_depth = 0;
   al_identity_transform(&bb->transform);
   al_identity_transform(&bb->inverse_transform);
   al_identity_transform(&bb->proj_transform);
   al_orthographic_transform(&bb->proj_transform, 0, 0, -1.0, disp->w, disp->h, 1.0);
   bb->_flags |= ALLEGRO_VIDEO_BITMAP | ALLEGRO_NO_PRESERVE_TEXTURE;
   bb->blender.blend_color = al_map_rgba(0, 0, 0, 0);
   return bb;
}


bool _al_d3d11_backbuffer_attach(ALLEGRO_DISPLAY_D3D11 *d)
{
   ALLEGRO_BITMAP *bb = d->backbuffer;
   ALLEGRO_BITMAP_EXTRA_D3D11 *e = (ALLEGRO_BITMAP_EXTRA_D3D11 *)bb->extra;
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;

   if (d->hdr_mode) {
      /* the swap chain's buffer only for the output pass; drawing goes into
       * an FP16 texture of the window's size */
      ID3D11Texture2D *sc = NULL;
      D3D11_TEXTURE2D_DESC td;
      if (FAILED(d->swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&sc)))
         return false;
      if (FAILED(d->dev->CreateRenderTargetView(sc, NULL, &d->sc_rtv))) {
         sc->Release();
         return false;
      }
      sc->Release();
      memset(&td, 0, sizeof(td));
      td.Width = disp->w;
      td.Height = disp->h;
      td.MipLevels = 1;
      td.ArraySize = 1;
      td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      td.SampleDesc.Count = 1;
      td.Usage = D3D11_USAGE_DEFAULT;
      td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
      if (FAILED(d->dev->CreateTexture2D(&td, NULL, &e->tex)) ||
          FAILED(d->dev->CreateRenderTargetView(e->tex, NULL, &e->rtv)) ||
          FAILED(d->dev->CreateShaderResourceView(e->tex, NULL, &e->srv)))
         return false;
      {
         float zero[4] = { 0, 0, 0, 1 };
         d->ctx->ClearRenderTargetView(e->rtv, zero);
      }
      bb->pitch = disp->w * 16;
   }
   else {
      if (FAILED(d->swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&e->tex)))
         return false;
      if (FAILED(d->dev->CreateRenderTargetView(e->tex, NULL, &e->rtv)))
         return false;
      /* readable as a texture when the swap chain allows it */
      if (FAILED(d->dev->CreateShaderResourceView(e->tex, NULL, &e->srv)))
         e->srv = NULL;
      bb->pitch = disp->w * 4;
   }
   e->mip_levels = 1;
   bb->w = disp->w;
   bb->h = disp->h;
   if (d->depth_bits > 0) {
      if (!_al_d3d11_bitmap_depth(d, bb))
         ALLEGRO_WARN("No depth buffer for the backbuffer\n");
   }
   return true;
}


void _al_d3d11_backbuffer_detach(ALLEGRO_DISPLAY_D3D11 *d)
{
   if (d->backbuffer)
      _al_d3d11_destroy_bitmap_resources(d->backbuffer);
   if (d->sc_rtv) {
      d->sc_rtv->Release();
      d->sc_rtv = NULL;
   }
}

/* vim: set sts=3 sw=3 et: */
