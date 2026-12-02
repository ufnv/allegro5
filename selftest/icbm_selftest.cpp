// Runtime self-test for the ICBM Allegro patches (Windows: Direct3D and OpenGL).
// Usage: icbm_selftest <dir with plain.png, interlaced.png> <ttf font>
#define ALLEGRO_UNSTABLE /* (aintern_bitmap.h: the dirty flag, topic 18) */
#include <allegro5/allegro.h>
#include <allegro5/internal/aintern_bitmap.h>
#include <allegro5/allegro_image.h>
#include <allegro5/allegro_font.h>
#include <allegro5/allegro_ttf.h>
#include <allegro5/allegro_primitives.h>
#include <allegro5/allegro_direct3d.h>
#include <allegro5/allegro_opengl.h>
#include <allegro5/allegro_windows.h>
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <string>

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) printf("  ok   "); else { printf("  FAIL "); failures++; } \
   printf(__VA_ARGS__); printf("\n"); } while (0)

/* ---- symbols the game provides / uses ---- */
extern "C" bool StoreTUTVForGlyph;
extern "C" bool GlyphAlignCenter;
extern "C" bool SEND_REPEAT_EVENTS;
extern "C" float ALLEGRO_PRIMITIVE_STD_Z;
extern "C" int _al_icbm_get_indexed_vertex_count(void); /* src/primitives_icbm.inc */

static int glyph_calls = 0;
extern "C" void DrawGlyphCallback(ALLEGRO_BITMAP *Map, float gx, float gy, float gw, float gh, float xo, float yo)
{
   (void)Map; (void)gx; (void)gy; (void)gw; (void)gh; (void)xo; (void)yo;
   glyph_calls++;
}
/* C++ linkage, like ICBM's graph/Graph.cpp */
void ReleaseAllVideoMemoryPossible() {}
void DisplayResetFinished() {}


/* ------------------------------------------------------------------ png */

static void expected_pixel(int x, int y, unsigned char *r, unsigned char *g, unsigned char *b, unsigned char *a)
{
   *r = (x * 16) & 255; *g = (y * 32) & 255; *b = 200; *a = (x * 8 + y * 16) & 255;
}

static void test_png(const char *dir, const char *name)
{
   char path[1024];
   snprintf(path, sizeof path, "%s/%s", dir, name);
   printf("[png existing] %s\n", name);

   al_set_new_bitmap_flags(ALLEGRO_MEMORY_BITMAP);
   ALLEGRO_BITMAP *bmp = al_create_bitmap(32, 16); /* larger than the 16x8 image */
   al_set_target_bitmap(bmp);
   al_clear_to_color(al_map_rgba(1, 2, 3, 4));

   uint8_t alpha[16 * 8 + 16];
   memset(alpha, 0xCD, sizeof alpha);   /* canary after 128 bytes */

   ALLEGRO_FILE *f = al_fopen(path, "rb");
   ALLEGRO_BITMAP *ret = al_load_existing_bitmap_flags_f(f, bmp, ".png", ALLEGRO_NO_PREMULTIPLIED_ALPHA, alpha);
   al_fclose(f);
   CHECK(ret == bmp, "returns the existing bitmap");

   int bad = 0, bad_alpha = 0;
   for (int y = 0; y < 8; y++)
      for (int x = 0; x < 16; x++) {
         unsigned char r, g, b, a, er, eg, eb, ea;
         al_unmap_rgba(al_get_pixel(bmp, x, y), &r, &g, &b, &a);
         expected_pixel(x, y, &er, &eg, &eb, &ea);
         if (r != er || g != eg || b != eb || a != ea) bad++;
         if (alpha[y * 16 + x] != ea) bad_alpha++;
      }
   CHECK(bad == 0, "pixels match (%d wrong)", bad);
   CHECK(bad_alpha == 0, "alpha map matches (%d wrong)", bad_alpha);
   bool canary = true;
   for (int i = 128; i < (int)sizeof alpha; i++) if (alpha[i] != 0xCD) canary = false;
   CHECK(canary, "alpha map not overrun");
   unsigned char r, g, b, a;
   al_unmap_rgba(al_get_pixel(bmp, 20, 12), &r, &g, &b, &a);
   CHECK(r == 1 && g == 2 && b == 3 && a == 4, "pixels outside the image untouched");

   ALLEGRO_BITMAP *tiny_bmp = al_create_bitmap(8, 8);
   f = al_fopen(path, "rb");
   ret = al_load_existing_bitmap_flags_f(f, tiny_bmp, ".png", 0, NULL);
   al_fclose(f);
   CHECK(ret == NULL, "target smaller than the image rejected");
   al_destroy_bitmap(tiny_bmp);

   f = al_fopen(path, "rb");
   ret = al_load_existing_bitmap_flags_f(f, bmp, ".jpg", 0, NULL);
   al_fclose(f);
   CHECK(ret == NULL, "format without loader returns NULL (no crash)");
   al_destroy_bitmap(bmp);
}


/* Image loaders (upstream fixes taken into icbm-hdr): a CMYK JPEG loads with
 * its colour, an RLE TGA and a PCX cut off in their pixel data give NULL
 * (files from make_loader_files.py; skipped when missing). */
static void test_loaders(const char *dir)
{
   char path[1024];
   printf("[image loaders]\n");
   al_set_new_bitmap_flags(ALLEGRO_MEMORY_BITMAP);

   snprintf(path, sizeof path, "%s/cmyk.jpg", dir);
   if (!al_filename_exists(path))
      printf("  --   %s missing, run make_loader_files.py\n", path);
   else {
      ALLEGRO_BITMAP *b = al_load_bitmap(path);
      CHECK(b != NULL, "CMYK JPEG loads");
      if (b) {
         unsigned char r, g, bl;
         al_unmap_rgb(al_get_pixel(b, 16, 16), &r, &g, &bl);
         CHECK(al_get_bitmap_width(b) == 32 && abs(r - 200) < 12 && abs(g - 60) < 12 && abs(bl - 30) < 12,
            "CMYK JPEG colour: (%d,%d,%d) expected (200,60,30)", r, g, bl);
         al_destroy_bitmap(b);
      }
   }
   static const char *cut[] = { "cut.tga", "cut.pcx" };
   for (int i = 0; i < 2; i++) {
      snprintf(path, sizeof path, "%s/%s", dir, cut[i]);
      if (!al_filename_exists(path)) {
         printf("  --   %s missing, run make_loader_files.py\n", path);
         continue;
      }
      ALLEGRO_BITMAP *b = al_load_bitmap(path);
      CHECK(b == NULL, "%s cut off in its pixel data: NULL", cut[i]);
      if (b) al_destroy_bitmap(b);
   }
}


/* ---------------------------------------------------------------- blend */

static void test_blend(int bitmap_flags, const char *what)
{
   printf("[blend min/max] %s\n", what);
   al_set_new_bitmap_flags(bitmap_flags);
   al_set_new_bitmap_format((bitmap_flags & ALLEGRO_MEMORY_BITMAP) ? ALLEGRO_PIXEL_FORMAT_ABGR_8888 : ALLEGRO_PIXEL_FORMAT_ANY_32_WITH_ALPHA);
   ALLEGRO_BITMAP *dst = al_create_bitmap(4, 4);
   ALLEGRO_BITMAP *src = al_create_bitmap(4, 4);
   CHECK(dst && src, "bitmaps created");
   if (!dst || !src) return;
   al_set_target_bitmap(src);
   al_clear_to_color(al_map_rgba(150, 50, 100, 255));
   int ops[2] = { ALLEGRO_MAX, ALLEGRO_MIN };
   for (int i = 0; i < 2; i++) {
      al_set_target_bitmap(dst);
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO);
      al_clear_to_color(al_map_rgba(100, 200, 100, 255));
      /* factors deliberately "wrong": MIN/MAX must ignore them */
      al_set_blender(ops[i], ALLEGRO_ZERO, ALLEGRO_ZERO);
      al_draw_bitmap(src, 0, 0, 0);
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);
      unsigned char r, g, b, a;
      al_unmap_rgba(al_get_pixel(dst, 1, 1), &r, &g, &b, &a);
      if (ops[i] == ALLEGRO_MAX)
         CHECK(r == 150 && g == 200 && b == 100, "MAX -> (%d,%d,%d) expected (150,200,100)", r, g, b);
      else
         CHECK(r == 100 && g == 50 && b == 100, "MIN -> (%d,%d,%d) expected (100,50,100)", r, g, b);
   }
   al_destroy_bitmap(src);
   al_destroy_bitmap(dst);
   al_set_new_bitmap_format(ALLEGRO_PIXEL_FORMAT_ANY);
}


/* ----------------------------------------------------------- _TS buffers */

struct TsJob {
   ALLEGRO_VERTEX_BUFFER *vb; ALLEGRO_INDEX_BUFFER *ib;
   bool is_opengl, unlock_in_worker;
   bool had_display, had_gl_context, ok, crashed;
};

static void ts_fill(TsJob *job)
{
   ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer_TS(job->vb, 0, 3, ALLEGRO_LOCK_WRITEONLY, job->is_opengl);
   int *idx = (int *)al_lock_index_buffer_TS(job->ib, 0, 3, ALLEGRO_LOCK_WRITEONLY, job->is_opengl);
   job->ok = v && idx;
   const float k = job->unlock_in_worker ? 7.0f : 10.0f;   /* distinct data per case (GL may recycle freed buffers) */
   if (v) for (int i = 0; i < 3; i++) { v[i].x = k * i; v[i].y = 1; v[i].z = 0; }
   if (idx) for (int i = 0; i < 3; i++) idx[i] = (job->unlock_in_worker ? 5 : 2) - i;
   if (job->unlock_in_worker) {
      al_unlock_vertex_buffer_TS(job->vb, job->is_opengl);
      al_unlock_index_buffer_TS(job->ib, job->is_opengl);
   }
}

static void ts_fill_guarded(TsJob *job)
{
   __try { ts_fill(job); }
   __except (EXCEPTION_EXECUTE_HANDLER) { job->crashed = true; }
}

static void *ts_worker(ALLEGRO_THREAD *t, void *arg)
{
   (void)t;
   TsJob *job = (TsJob *)arg;
   job->had_display = al_get_current_display() != NULL;
   job->had_gl_context = wglGetCurrentContext() != NULL;
   ts_fill_guarded(job);
   return NULL;
}

/* Fill buffers on a worker thread; unlock there or on the main thread. */
static void ts_case(bool is_opengl, bool unlock_in_worker, bool must_reach_gpu)
{
   TsJob job;
   memset(&job, 0, sizeof job);
   job.is_opengl = is_opengl;
   job.unlock_in_worker = unlock_in_worker;
   job.vb = al_create_vertex_buffer(NULL, NULL, 3, ALLEGRO_PRIM_BUFFER_READWRITE);
   job.ib = al_create_index_buffer(4, NULL, 3, ALLEGRO_PRIM_BUFFER_READWRITE);
   const char *mode = unlock_in_worker ? "lock+unlock in worker" : "lock in worker, unlock on main";
   CHECK(job.vb && job.ib, "%s: buffers created", mode);
   if (!job.vb || !job.ib) return;

   ALLEGRO_THREAD *th = al_create_thread(ts_worker, &job);
   al_start_thread(th);
   al_join_thread(th, NULL);
   al_destroy_thread(th);
   if (!unlock_in_worker) {
      al_unlock_vertex_buffer_TS(job.vb, is_opengl);
      al_unlock_index_buffer_TS(job.ib, is_opengl);
   }

   CHECK(!job.had_display, "%s: worker thread has no current display", mode);
   CHECK(!job.crashed, "%s: no crash in the worker", mode);
   CHECK(job.ok, "%s: locked from the worker thread", mode);

   /* Read back from the GPU buffer (GL: glGetBufferSubData). */
   ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(job.vb, 0, 3, ALLEGRO_LOCK_READONLY);
   bool vok = v && v[2].x == (unlock_in_worker ? 14.0f : 20.0f);
   al_unlock_vertex_buffer(job.vb);
   int *idx = (int *)al_lock_index_buffer(job.ib, 0, 3, ALLEGRO_LOCK_READONLY);
   bool iok = idx && idx[0] == (unlock_in_worker ? 5 : 2) && idx[2] == (unlock_in_worker ? 3 : 0);
   al_unlock_index_buffer(job.ib);
   if (must_reach_gpu)
      CHECK(vok && iok, "%s: data reached the GPU buffer", mode);
   else
      printf("  info %s: data %s the GPU buffer (worker %s a GL context)\n", mode,
         (vok && iok) ? "reached" : "did NOT reach", job.had_gl_context ? "had" : "did not have");
   al_destroy_vertex_buffer_TS(job.vb, is_opengl);
   al_destroy_index_buffer_TS(job.ib, is_opengl);
}

static void test_ts_buffers(bool is_opengl)
{
   printf("[primitives _TS]\n");
   ts_case(is_opengl, false, true);
   /* D3D: unlocking in the worker works. OpenGL: the upload in unlock needs
    * the GL context, which only the display's thread has - informational. */
   ts_case(is_opengl, true, !is_opengl);

   ALLEGRO_VERTEX_ELEMENT el[] = {
      { ALLEGRO_PRIM_POSITION, ALLEGRO_PRIM_FLOAT_4, 0 },
      { ALLEGRO_PRIM_TEX_COORD_PIXEL, ALLEGRO_PRIM_FLOAT_3, 16 },
      { 0, 0, 0 } };
   ALLEGRO_VERTEX_DECL *decl = al_create_vertex_decl(el, 28);
   CHECK(decl != NULL, "vertex decl with FLOAT_4 position + FLOAT_3 texcoord accepted");
   al_destroy_vertex_decl(decl);
}


/* ----------------------------------------------------------------- font */

/* A solid box as high as the digits, one pixel from the pen, 3 pixels of advance after it. */
static int custom_glyph_calls = 0;

static bool custom_glyph(int32_t codepoint, ALLEGRO_TTF_CUSTOM_GLYPH *g, unsigned char *coverage)
{
   (void)codepoint;
   custom_glyph_calls++;
   if (!coverage) {
      g->width = g->height = g->digit_height;
      g->left = 1;
      g->advance = g->width + 4;
   }
   else
      memset(coverage, 255, g->width * g->height);
   return true;
}

static void test_font(const char *ttf)
{
   printf("[font]\n");
   int x = 7, y = 7, w = 7, h = 7;
   CHECK(al_get_text_width(NULL, "abc") == 1, "NULL font width = 1");
   CHECK(al_get_font_ascent(NULL) == 0 && al_get_font_descent(NULL) == 0, "NULL font ascent/descent = 0");
   al_get_text_dimensions(NULL, "abc", &x, &y, &w, &h);
   CHECK(x == 0 && y == 0 && w == 0 && h == 0, "NULL font dimensions zeroed");
   al_draw_text(NULL, al_map_rgb(255, 255, 255), 0, 0, 0, "no crash");
   CHECK(true, "al_draw_text(NULL font) does not crash");

   ALLEGRO_FONT *font = al_load_ttf_font(ttf, 20, 0);
   CHECK(font != NULL, "ttf loaded");
   if (!font) return;

   glyph_calls = 0;
   StoreTUTVForGlyph = true;
   al_draw_text(font, al_map_rgb(255, 255, 255), 10, 10, 0, "Hello");
   StoreTUTVForGlyph = false;
   CHECK(glyph_calls == 5, "application's DrawGlyphCallback used (%d calls, expected 5)", glyph_calls);

   /* Normal drawing still produces pixels (border/offset math intact). */
   ALLEGRO_BITMAP *t = al_create_bitmap(64, 32);
   al_set_target_bitmap(t);
   al_clear_to_color(al_map_rgba(0, 0, 0, 0));
   al_draw_text(font, al_map_rgb(255, 255, 255), 2, 2, 0, "Hi");
   int lit = 0;
   for (int yy = 0; yy < 32; yy++)
      for (int xx = 0; xx < 64; xx++)
         if (al_get_pixel(t, xx, yy).r > 0.5f) lit++;
   CHECK(lit > 20 && lit < 400, "text renders (%d lit pixels, bitmap format %d)", lit, al_get_bitmap_format(t));
   al_set_target_backbuffer(al_get_current_display());
   al_destroy_bitmap(t);

   /* A character the application draws (U+1F552), in the font itself, colour and monochrome. */
   CHECK(al_set_ttf_custom_glyph(0x1F552, custom_glyph), "custom glyph registered");
   for (int mono = 0; mono < 2; mono++) {
      ALLEGRO_FONT *cf = al_load_ttf_font(ttf, 20, mono ? ALLEGRO_TTF_MONOCHROME : 0);
      custom_glyph_calls = 0;
      int gx = 0, gy = 0, gw = 0, gh = 0;
      al_get_glyph_dimensions(cf, 0x1F552, &gx, &gy, &gw, &gh);
      int advance = al_get_glyph_advance(cf, 0x1F552, '7');
      int wide = al_get_text_width(cf, "\xF0\x9F\x95\x92" "7:05"), digits = al_get_text_width(cf, "7:05");
      CHECK(gw > 8 && gh == gw && gx == 1 && advance == gw + 4, "custom glyph measured (%d x %d at %d, advance %d, mono %d)", gw, gh, gx, advance, mono);
      CHECK(wide == digits + advance, "text with it measured (%d = %d + %d)", wide, digits, advance);
      CHECK(gy + gh == al_get_font_ascent(cf), "it stands on the baseline (%d + %d, ascent %d)", gy, gh, al_get_font_ascent(cf));

      ALLEGRO_BITMAP *c = al_create_bitmap(64, 32);
      al_set_target_bitmap(c);
      al_clear_to_color(al_map_rgba(0, 0, 0, 0));
      al_draw_text(cf, al_map_rgb(255, 255, 255), 2, 2, 0, "\xF0\x9F\x95\x92");
      int on = 0;
      for (int yy = 0; yy < 32; yy++)
         for (int xx = 0; xx < 64; xx++)
            if (al_get_pixel(c, xx, yy).r > 0.9f) on++;
      CHECK(on == gw * gh, "it draws whole (%d pixels, expected %d)", on, gw * gh);
      CHECK(al_get_pixel(c, 2 + gx, 2 + gy).r > 0.9f && al_get_pixel(c, 2 + gx - 1, 2 + gy).r < 0.1f, "at its place");
      CHECK(custom_glyph_calls == 2, "asked for once per font (%d calls)", custom_glyph_calls);
      al_set_target_backbuffer(al_get_current_display());
      al_destroy_bitmap(c);
      al_destroy_font(cf);
   }
   al_set_ttf_custom_glyph(0x1F552, NULL);

   al_destroy_font(font);
}


/* --------------------------------------------------------------- shader */

static void test_shader(bool is_opengl)
{
   printf("[shader]\n");
   ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_AUTO);
   if (is_opengl)
      CHECK(sh && al_get_shader_platform(sh) == ALLEGRO_SHADER_GLSL, "AUTO on OpenGL reports ALLEGRO_SHADER_GLSL");
   else
      CHECK(sh && al_get_shader_platform(sh) == ALLEGRO_SHADER_HLSL, "AUTO on Direct3D reports ALLEGRO_SHADER_HLSL");
   bool ok = sh &&
      al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_AUTO, ALLEGRO_VERTEX_SHADER)) &&
      al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_AUTO, ALLEGRO_PIXEL_SHADER)) &&
      al_build_shader(sh);
   CHECK(ok, "default shader builds%s%s", ok ? "" : ": ", ok ? "" : (sh ? al_get_shader_log(sh) : "no shader"));
   if (ok) {
      CHECK(al_use_shader(sh), "shader can be used");
      al_use_shader(NULL);
   }
   if (sh) al_destroy_shader(sh);
}


/* ------------------------------------------------ ALLEGRO_PRIMITIVE_STD_Z */

/* Draws a rotated bitmap against a depth buffer cleared to 0.5 with the
 * given Z; returns whether it passed the depth test. */
static bool draw_rotated_at_z(ALLEGRO_BITMAP *sprite, float z)
{
   ALLEGRO_DISPLAY *d = al_get_current_display();
   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_clear_depth_buffer(0.5f);
   al_set_render_state(ALLEGRO_DEPTH_TEST, 1);
   al_set_render_state(ALLEGRO_DEPTH_FUNCTION, ALLEGRO_RENDER_LESS);
   ALLEGRO_PRIMITIVE_STD_Z = z;
   al_draw_rotated_bitmap(sprite, 8, 8, 40, 40, 0.1f, 0);
   ALLEGRO_PRIMITIVE_STD_Z = 0.0f;
   al_set_render_state(ALLEGRO_DEPTH_TEST, 0);
   unsigned char r, g, b;
   al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 40, 40), &r, &g, &b);
   return r > 128;
}

static void test_std_z(void)
{
   printf("[ALLEGRO_PRIMITIVE_STD_Z]\n");
   ALLEGRO_DISPLAY *d = al_get_current_display();
   if (al_get_display_option(d, ALLEGRO_DEPTH_SIZE) <= 0) {
      printf("  info no depth buffer, skipped\n");
      return;
   }
   ALLEGRO_BITMAP *sprite = al_create_bitmap(16, 16);
   al_set_target_bitmap(sprite);
   al_clear_to_color(al_map_rgb(255, 0, 0));
   bool near_drawn = draw_rotated_at_z(sprite, -0.9f);
   bool far_drawn = draw_rotated_at_z(sprite, 0.9f);
   CHECK(near_drawn != far_drawn, "Z of rotated bitmap reaches the depth test (z=-0.9: %s, z=+0.9: %s)",
      near_drawn ? "drawn" : "hidden", far_drawn ? "drawn" : "hidden");
   al_destroy_bitmap(sprite);
}


/* -------------------------------------------------------------- monitor */

static void test_monitors(void)
{
   printf("[monitors]\n");
   int n = al_get_num_video_adapters();
   for (int i = 0; i < n; i++) {
      ALLEGRO_MONITOR_INFO mi;
      al_get_monitor_info(i, &mi);
      printf("       adapter %d: (%d,%d)-(%d,%d)\n", i, mi.x1, mi.y1, mi.x2, mi.y2);
   }
   ALLEGRO_MONITOR_INFO mi;
   al_get_monitor_info(0, &mi);
   CHECK(mi.x1 == 0 && mi.y1 == 0, "adapter 0 is the primary monitor");

   /* The real bug: Allegro passes its adapter number straight to Direct3D
    * (CreateDevice) but positions the window with al_get_monitor_info().
    * Both must describe the same monitor for every adapter number. */
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (!d3d) {
      printf("  info Direct3D 9 not available, skipped D3D adapter check\n");
      return;
   }
   int d3d_count = (int)d3d->GetAdapterCount();
   CHECK(d3d_count == n, "Direct3D sees %d adapters, Allegro %d", d3d_count, n);
   for (int i = 0; i < n && i < d3d_count; i++) {
      MONITORINFO wmi;
      memset(&wmi, 0, sizeof wmi);
      wmi.cbSize = sizeof wmi;
      GetMonitorInfo(d3d->GetAdapterMonitor(i), &wmi);
      al_get_monitor_info(i, &mi);
      RECT r = wmi.rcMonitor;
      CHECK(r.left == mi.x1 && r.top == mi.y1 && r.right == mi.x2 && r.bottom == mi.y2,
         "adapter %d: Direct3D monitor (%ld,%ld)-(%ld,%ld) == Allegro monitor (%d,%d)-(%d,%d)",
         i, r.left, r.top, r.right, r.bottom, mi.x1, mi.y1, mi.x2, mi.y2);
   }
   d3d->Release();
}


/* ----------------------------------------------------------------- idle */

static double process_cpu_seconds(void)
{
   FILETIME c, e, k, u;
   GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
   ULONGLONG kk = ((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime;
   ULONGLONG uu = ((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime;
   return (kk + uu) / 1e7;
}

static void test_idle_cpu(void)
{
   printf("[display thread idle]\n");
   double t0 = process_cpu_seconds();
   al_rest(2.0);
   double used = process_cpu_seconds() - t0;
   CHECK(used < 0.5, "idle for 2 s used %.2f s CPU (a spinning thread would use ~2 s)", used);
}


/* ------------------------------------------------------------------ hdr */

static float half_to_float(unsigned short h)
{
   int e = (h >> 10) & 31, m = h & 1023;
   float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? INFINITY : ldexpf((float)(m | 1024), e - 25);
   return (h & 0x8000) ? -v : v;
}

/* Reads pixel (x, y) of the current D3D render target; false unless FP16. */
static bool read_fp16(ALLEGRO_DISPLAY *d, int x, int y, float out[4])
{
   IDirect3DDevice9 *dev = al_get_d3d_device(d);
   IDirect3DSurface9 *rt = NULL, *sys = NULL;
   D3DSURFACE_DESC desc;
   D3DLOCKED_RECT lr;
   bool ok = false;

   if (dev->GetRenderTarget(0, &rt) != D3D_OK)
      return false;
   rt->GetDesc(&desc);
   if (desc.Format == D3DFMT_A16B16G16R16F &&
       dev->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sys, NULL) == D3D_OK &&
       dev->GetRenderTargetData(rt, sys) == D3D_OK &&
       sys->LockRect(&lr, NULL, D3DLOCK_READONLY) == D3D_OK) {
      unsigned short *p = (unsigned short *)((char *)lr.pBits + y * lr.Pitch) + x * 4;
      for (int i = 0; i < 4; i++)
         out[i] = half_to_float(p[i]);
      sys->UnlockRect();
      ok = true;
   }
   if (sys) sys->Release();
   rt->Release();
   return ok;
}

static void rt_size(ALLEGRO_DISPLAY *d, int *w, int *h, D3DFORMAT *f)
{
   IDirect3DSurface9 *rt = NULL;
   D3DSURFACE_DESC desc;
   *w = *h = 0; *f = D3DFMT_UNKNOWN;
   if (al_get_d3d_device(d)->GetRenderTarget(0, &rt) == D3D_OK) {
      rt->GetDesc(&desc);
      *w = desc.Width; *h = desc.Height; *f = desc.Format;
      rt->Release();
   }
}

/* Colour from a uniform, like ICBM's ext_vertex_rd, passed in the given
 * interpolator (COLOR0 or TEXCOORD1).
 */
static ALLEGRO_SHADER *hdr_shader(const char *semantic)
{
   char vs[1024];
   snprintf(vs, sizeof vs,
      "struct VS_INPUT { float4 Position : POSITION0; float2 TexCoord : TEXCOORD0; float4 Color : TEXCOORD1; };\n"
      "struct VS_OUTPUT { float4 Position : POSITION0; float4 Color : %s; float2 TexCoord : TEXCOORD0; };\n"
      "float4x4 al_projview_matrix;\n"
      "float4 RangeColor;\n"
      "VS_OUTPUT vs_main(VS_INPUT Input) {\n"
      "   VS_OUTPUT Output;\n"
      "   Output.Position = mul(Input.Position, al_projview_matrix);\n"
      "   Output.Color = RangeColor;\n"
      "   Output.TexCoord = Input.TexCoord;\n"
      "   return Output;\n"
      "}\n", semantic);
   ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_AUTO);
   bool built = sh && al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, vs) &&
      al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER,
         "float4 ps_main(VS_OUTPUT Input) : COLOR0 { return Input.Color; }\n") &&
      al_build_shader(sh);
   CHECK(built, "%s test shader builds%s%s", semantic, built ? "" : ": ", built ? "" : (sh ? al_get_shader_log(sh) : ""));
   if (!built && sh) {
      al_destroy_shader(sh);
      sh = NULL;
   }
   return sh;
}

static void hdr_fill(ALLEGRO_COLOR c)
{
   al_draw_filled_rectangle(0, 0, 64, 64, c);
}

/* Draws with the shader and returns the red channel written. */
static float hdr_shader_red(ALLEGRO_DISPLAY *d, ALLEGRO_SHADER *sh)
{
   float c[4] = { 3, 2, 1.5f, 1 }, px[4] = {0};
   al_clear_to_color(al_map_rgba_f(0.25f, 0.25f, 0.25f, 1));
   al_use_shader(sh);
   al_set_shader_float_vector("RangeColor", 4, c, 1);
   hdr_fill(al_map_rgba_f(1, 1, 1, 1));
   al_use_shader(NULL);
   return read_fp16(d, 10, 10, px) ? px[0] : -1.0f;
}

/* Clears to c and flips twice (HDR shows a frame one flip late), then gives
 * the compositor time to show it.
 */
static void hdr_show(ALLEGRO_DISPLAY *d, ALLEGRO_COLOR c)
{
   al_set_target_backbuffer(d);
   for (int i = 0; i < 2; i++) {
      al_clear_to_color(c);
      al_flip_display();
   }
   al_rest(0.25);
}

/* Pixel of the screen inside the window (what the compositor shows). */
static void screen_pixel(ALLEGRO_DISPLAY *d, int *r, int *g, int *b)
{
   POINT p = { 20, 20 };
   HDC dc = GetDC(NULL);
   ClientToScreen(al_get_win_window_handle(d), &p);
   COLORREF c = GetPixel(dc, p.x, p.y);
   ReleaseDC(NULL, dc);
   *r = GetRValue(c);
   *g = GetGValue(c);
   *b = GetBValue(c);
}

static void test_hdr(void)
{
   printf("\n===== Direct3D display with HDR (Direct3D 9Ex + D3D11 output) =====\n");
   al_set_new_display_hdr(ALLEGRO_HDR_SCRGB);
   /* Like ICBM: without the programmable pipeline Allegro packs vertex colours into 8 bits. */
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED | ALLEGRO_RESIZABLE | ALLEGRO_PROGRAMMABLE_PIPELINE);
   al_set_new_display_option(ALLEGRO_DEPTH_SIZE, 16, ALLEGRO_SUGGEST);
   ALLEGRO_DISPLAY *d = al_create_display(320, 200);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   CHECK(d != NULL, "display created");
   if (!d) return;

   /* Buffers/textures that used to be D3DPOOL_MANAGED must work on 9Ex. */
   test_blend(ALLEGRO_VIDEO_BITMAP, "video bitmap (Direct3D 9Ex)");
   test_ts_buffers(false);
   test_shader(false);
   al_set_new_bitmap_format(ALLEGRO_PIXEL_FORMAT_COMPRESSED_RGBA_DXT5);
   ALLEGRO_BITMAP *dxt = al_create_bitmap(64, 64);
   al_set_new_bitmap_format(ALLEGRO_PIXEL_FORMAT_ANY);
   bool dxt_ok = false;
   if (dxt) {
      ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap_blocked(dxt, ALLEGRO_LOCK_WRITEONLY);
      if (lr) { memset(lr->data, 0, 16); al_unlock_bitmap(dxt); dxt_ok = true; }
      al_destroy_bitmap(dxt);
   }
   CHECK(dxt_ok, "compressed (DXT5) bitmap created and locked on 9Ex");

   int mode = al_get_display_hdr(d);
   if (mode == ALLEGRO_HDR_OFF) {
      printf("  info HDR not active (Windows HDR off for this monitor, or no D3D11): HDR checks skipped\n");
      al_destroy_display(d);
      return;
   }
   CHECK(mode == ALLEGRO_HDR_SCRGB, "HDR active in scRGB");
   float white, peak;
   al_get_display_hdr_levels(d, &white, &peak);
   CHECK(white > 0 && peak >= white, "levels: SDR white %.0f nits, peak %.0f nits", white, peak);
   /* Windows HDR off for the monitor: the forced HDR path outputs SDR, no headroom, no override shown */
   bool windows_hdr = peak > white;
   if (!windows_hdr)
      printf("  info Windows HDR off for this monitor: the HDR path outputs SDR; the checks of Windows HDR on are skipped\n");
   al_set_display_hdr_levels(d, 0, 1000);
   float white2, peak2;
   al_get_display_hdr_levels(d, &white2, &peak2);
   if (windows_hdr)
      CHECK(white2 == white && peak2 == 1000, "levels can be overridden (peak %.0f)", peak2);

   al_set_target_backbuffer(d);
   int w, h; D3DFORMAT f;
   rt_size(d, &w, &h, &f);
   CHECK(f == D3DFMT_A16B16G16R16F && w == 320 && h == 200, "backbuffer is a %dx%d FP16 target (format %d)", w, h, (int)f);

   float px[4] = {0};
   al_clear_to_color(al_map_rgba_f(0.75f, 0.75f, 0.75f, 1));
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ONE);
   hdr_fill(al_map_rgba_f(1, 1, 1, 1));
   hdr_fill(al_map_rgba_f(1, 1, 1, 1));
   bool rd = read_fp16(d, 10, 10, px);
   CHECK(rd && fabsf(px[0] - 2.75f) < 0.01f, "additive blending goes past 1.0 (%.3f, expected 2.75)", px[0]);

   /* Colours above 1 reach the target: vertex colours (float4 with the
    * programmable pipeline) and uniforms, through COLOR0 (ext_vertex_rd,
    * Allegro's default shader) or TEXCOORD (ext_vertex_ee) interpolators.
    */
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO);
   al_clear_to_color(al_map_rgba_f(0.25f, 0.25f, 0.25f, 1));
   hdr_fill(al_map_rgba_f(3, 2, 1.5f, 1));
   rd = read_fp16(d, 10, 10, px);
   CHECK(rd && px[0] > 2.99f && fabsf(px[1] - 2) < 0.01f,
      "vertex colour 3.0 with Allegro's default shader is not clamped (%.2f %.2f %.2f)", px[0], px[1], px[2]);
   const char *semantics[] = { "COLOR0", "TEXCOORD1" };
   for (int i = 0; i < 2; i++) {
      ALLEGRO_SHADER *sh = hdr_shader(semantics[i]);
      if (sh) {
         float r = hdr_shader_red(d, sh);
         CHECK(r > 2.99f, "uniform colour 3.0 passed as %s is not clamped (%.2f)", semantics[i], r);
         al_destroy_shader(sh);
      }
   }
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);

   /* Targets rotate on flip; drawing continues in the next one. */
   IDirect3DSurface9 *before = NULL, *after = NULL;
   al_get_d3d_device(d)->GetRenderTarget(0, &before);
   al_flip_display();
   al_get_d3d_device(d)->GetRenderTarget(0, &after);
   CHECK(before && after && before != after, "flip moves drawing to the next shared target");
   if (before) before->Release();
   if (after) after->Release();

   double t0 = al_get_time();
   for (int i = 0; i < 60; i++) {
      al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ONE);
      al_draw_filled_circle(160, 100, 20 + i, al_map_rgba_f(1, 1, 0.8f, 1));
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);
      al_flip_display();
   }
   double ms = (al_get_time() - t0) * 1000 / 60;
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "60 frames presented, still HDR (%.2f ms per frame)", ms);

   /* A frame followed by no flip (loading screen) is presented by the display
    * thread after 50 ms; flipping afterwards must still work.
    */
   al_clear_to_color(al_map_rgba_f(0.5f, 0.2f, 0.2f, 1));
   al_flip_display();
   al_rest(0.3);
   for (int i = 0; i < 3; i++) {
      al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
      al_flip_display();
   }
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "idle 300 ms after a flip (display thread presents), then flips: still HDR");

   /* What the window shows: HDR output, SDR output (as with Windows HDR
    * off), HDR again. The HDR path (FP16 target, D3D11 present) stays.
    */
   int px_r, px_g, px_b;
   hdr_show(d, al_map_rgb(255, 0, 0));
   screen_pixel(d, &px_r, &px_g, &px_b);
   CHECK(px_r > 150 && px_g < 100 && px_b < 100, "HDR output: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);

   al_set_display_hdr_enabled(d, false);
   hdr_show(d, al_map_rgb(0, 255, 0));
   rt_size(d, &w, &h, &f);
   al_get_display_hdr_levels(d, &white2, &peak2);
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB && f == D3DFMT_A16B16G16R16F && white2 == peak2,
      "SDR output: HDR path kept, no headroom (SDR white %.0f, peak %.0f)", white2, peak2);
   screen_pixel(d, &px_r, &px_g, &px_b);
   CHECK(px_g > 150 && px_r < 100 && px_b < 100, "SDR output: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);

   al_set_display_hdr_enabled(d, true);
   hdr_show(d, al_map_rgb(0, 0, 255));
   screen_pixel(d, &px_r, &px_g, &px_b);
   CHECK(px_b > 150 && px_r < 100 && px_g < 100, "HDR output again: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);
   al_get_display_hdr_levels(d, &white2, &peak2);
   if (windows_hdr)
      CHECK(peak2 == 1000 && white2 == white, "level override kept through SDR output (SDR white %.0f, peak %.0f)", white2, peak2);

   CHECK(al_resize_display(d, 400, 300), "display resized");
   al_set_target_backbuffer(d);
   rt_size(d, &w, &h, &f);
   CHECK(f == D3DFMT_A16B16G16R16F && w == 400 && h == 300, "after resize: %dx%d FP16 target", w, h);
   for (int i = 0; i < 5; i++) {
      al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
      al_flip_display();
   }
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "frames after resize presented, still HDR");

   al_destroy_display(d);
   CHECK(true, "HDR display destroyed");

   /* ALLEGRO_HDR_AUTO: HDR if Windows HDR is on for a monitor; without it,
    * no HDR.
    */
   al_set_new_display_hdr(ALLEGRO_HDR_AUTO);
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED | ALLEGRO_PROGRAMMABLE_PIPELINE);
   d = al_create_display(320, 200);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   if (windows_hdr)
      CHECK(d && al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "ALLEGRO_HDR_AUTO on a monitor with Windows HDR on: scRGB");
   else
      CHECK(d && al_get_display_hdr(d) == ALLEGRO_HDR_OFF, "ALLEGRO_HDR_AUTO with Windows HDR off: no HDR");
   if (d) {
      hdr_show(d, al_map_rgb(255, 0, 0));
      al_destroy_display(d);
   }
}

/* topic 22: HDR on the Direct3D 11 driver - an FP16 backbuffer bitmap
 * (ABGR_F32 for Allegro), an FP16 or HDR10 swap chain, the output pass at
 * the flip; the same API and levels as the Direct3D 9 path. */
static float bb_red(ALLEGRO_DISPLAY *d)
{
   return al_get_pixel(al_get_backbuffer(d), 10, 10).r;
}

static void test_d3d11_hdr(void)
{
   printf("\n===== Direct3D 11 display with HDR =====\n");
   /* reference: can this session read the screen at all (an SDR display)?
    * Not with the monitor asleep (SMALL-TESTER reads black then): the screen
    * checks are info lines. */
   bool screen_ok = false;
#define SCREEN_CHECK(cond, ...) do { if (screen_ok) { CHECK(cond, __VA_ARGS__); } \
   else { printf("  info (screen not readable) "); printf(__VA_ARGS__); printf("\n"); } } while (0)
   {
      int rr, rg, rb;
      al_set_new_display_d3d11(true);
      al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED);
      ALLEGRO_DISPLAY *ref = al_create_display(320, 200);
      if (ref) {
         hdr_show(ref, al_map_rgb(255, 0, 0));
         screen_pixel(ref, &rr, &rg, &rb);
         screen_ok = rr > 150 && rg < 100 && rb < 100;
         printf("  info reference, an SDR Direct3D 11 display showing red: screen pixel %d,%d,%d\n", rr, rg, rb);
         al_destroy_display(ref);
      }
   }
   al_set_new_display_d3d11(true);
   al_set_new_display_hdr(ALLEGRO_HDR_SCRGB);
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED | ALLEGRO_RESIZABLE);
   ALLEGRO_DISPLAY *d = al_create_display(320, 200);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   al_set_new_display_d3d11(false);
   CHECK(d && al_get_display_d3d11(d), "Direct3D 11 display created");
   if (!d) return;
   int mode = al_get_display_hdr(d);
   CHECK(mode == ALLEGRO_HDR_SCRGB, "HDR active in scRGB (mode %d)", mode);
   if (mode == ALLEGRO_HDR_OFF) {
      al_destroy_display(d);
      return;
   }
   float white, peak, white2, peak2;
   al_get_display_hdr_levels(d, &white, &peak);
   CHECK(white > 0 && peak >= white, "levels: SDR white %.0f nits, peak %.0f nits", white, peak);
   bool windows_hdr = peak > white;
   if (!windows_hdr)
      printf("  info Windows HDR off for this monitor: SDR output; the checks of Windows HDR on are skipped\n");
   al_set_display_hdr_levels(d, 0, 1000);
   al_get_display_hdr_levels(d, &white2, &peak2);
   if (windows_hdr)
      CHECK(white2 == white && peak2 == 1000, "levels can be overridden (peak %.0f)", peak2);

   ALLEGRO_BITMAP *bb = al_get_backbuffer(d);
   CHECK(al_get_bitmap_format(bb) == ALLEGRO_PIXEL_FORMAT_ABGR_F32 && al_get_bitmap_width(bb) == 320,
      "backbuffer bitmap is FP16 (format %d, ABGR_F32 for Allegro)", al_get_bitmap_format(bb));
   ALLEGRO_BITMAP *nb = al_create_bitmap(8, 8);
   CHECK(nb && al_get_bitmap_format(nb) != ALLEGRO_PIXEL_FORMAT_ABGR_F32,
      "a new bitmap stays SDR (format %d, display format %d)", nb ? al_get_bitmap_format(nb) : -1, al_get_display_format(d));
   al_destroy_bitmap(nb);

   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgba_f(0.75f, 0.75f, 0.75f, 1));
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ONE);
   hdr_fill(al_map_rgba_f(1, 1, 1, 1));
   hdr_fill(al_map_rgba_f(1, 1, 1, 1));
   float r = bb_red(d);
   CHECK(fabsf(r - 2.75f) < 0.01f, "additive blending goes past 1.0 (%.3f, expected 2.75)", r);
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO);
   al_clear_to_color(al_map_rgba_f(0.25f, 0.25f, 0.25f, 1));
   hdr_fill(al_map_rgba_f(3, 2, 1.5f, 1));
   ALLEGRO_COLOR c = al_get_pixel(bb, 10, 10);
   CHECK(c.r > 2.99f && fabsf(c.g - 2) < 0.01f, "vertex colour 3.0 is not clamped (%.2f %.2f %.2f)", c.r, c.g, c.b);
   const char *semantics[] = { "COLOR0", "TEXCOORD1" };
   for (int i = 0; i < 2; i++) {
      ALLEGRO_SHADER *sh = hdr_shader(semantics[i]);
      if (sh) {
         float rc[4] = { 3, 2, 1.5f, 1 };
         al_clear_to_color(al_map_rgba_f(0.25f, 0.25f, 0.25f, 1));
         al_use_shader(sh);
         al_set_shader_float_vector("RangeColor", 4, rc, 1);
         hdr_fill(al_map_rgba_f(1, 1, 1, 1));
         al_use_shader(NULL);
         r = bb_red(d);
         CHECK(r > 2.99f, "uniform colour 3.0 passed as %s is not clamped (%.2f)", semantics[i], r);
         al_destroy_shader(sh);
      }
   }
   al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);
   ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap_region(bb, 4, 4, 2, 2, ALLEGRO_PIXEL_FORMAT_ABGR_F32, ALLEGRO_LOCK_WRITEONLY);
   if (lr) {
      for (int y = 0; y < 2; y++)
         for (int x = 0; x < 2; x++) {
            float *p = (float *)((char *)lr->data + y * lr->pitch) + x * 4;
            p[0] = 5.0f; p[1] = 0.5f; p[2] = 0.125f; p[3] = 1;
         }
      al_unlock_bitmap(bb);
   }
   c = al_get_pixel(bb, 5, 5);
   CHECK(lr && c.r == 5.0f && c.g == 0.5f && c.b == 0.125f, "backbuffer lock: floats in and out (%.3f %.3f %.3f)", c.r, c.g, c.b);

   double t0 = al_get_time();
   for (int i = 0; i < 60; i++) {
      al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ONE);
      al_draw_filled_circle(160, 100, 20 + i, al_map_rgba_f(1, 1, 0.8f, 1));
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);
      al_flip_display();
   }
   double ms = (al_get_time() - t0) * 1000 / 60;
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "60 frames presented, still HDR (%.2f ms per frame)", ms);

   int px_r, px_g, px_b;
   hdr_show(d, al_map_rgb(255, 0, 0));
   screen_pixel(d, &px_r, &px_g, &px_b);
   SCREEN_CHECK(px_r > 150 && px_g < 100 && px_b < 100, "HDR output: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);
   al_set_display_hdr_enabled(d, false);
   hdr_show(d, al_map_rgb(0, 255, 0));
   al_get_display_hdr_levels(d, &white2, &peak2);
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB && white2 == peak2,
      "SDR output: HDR path kept, no headroom (SDR white %.0f, peak %.0f)", white2, peak2);
   screen_pixel(d, &px_r, &px_g, &px_b);
   SCREEN_CHECK(px_g > 150 && px_r < 100 && px_b < 100, "SDR output: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);
   al_set_display_hdr_enabled(d, true);
   hdr_show(d, al_map_rgb(0, 0, 255));
   screen_pixel(d, &px_r, &px_g, &px_b);
   SCREEN_CHECK(px_b > 150 && px_r < 100 && px_g < 100, "HDR output again: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);
   al_get_display_hdr_levels(d, &white2, &peak2);
   if (windows_hdr)
      CHECK(peak2 == 1000 && white2 == white, "level override kept through SDR output (SDR white %.0f, peak %.0f)", white2, peak2);

   CHECK(al_resize_display(d, 400, 300), "display resized");
   al_set_target_backbuffer(d);
   bb = al_get_backbuffer(d);
   CHECK(al_get_bitmap_width(bb) == 400 && al_get_bitmap_height(bb) == 300 &&
      al_get_bitmap_format(bb) == ALLEGRO_PIXEL_FORMAT_ABGR_F32, "after resize: %dx%d FP16 backbuffer",
      al_get_bitmap_width(bb), al_get_bitmap_height(bb));
   al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
   hdr_fill(al_map_rgba_f(4, 0, 0, 1));
   r = bb_red(d);
   CHECK(r > 3.99f, "drawing above 1.0 after the resize (%.2f)", r);
   for (int i = 0; i < 5; i++) {
      al_clear_to_color(al_map_rgba_f(0.2f, 0.2f, 0.2f, 1));
      al_flip_display();
   }
   CHECK(al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "frames after resize presented, still HDR");
   al_destroy_display(d);
   CHECK(true, "HDR display destroyed");

   /* HDR10: 10-bit PQ swap chain (sRGB colour space while the output is SDR) */
   al_set_new_display_d3d11(true);
   al_set_new_display_hdr(ALLEGRO_HDR_HDR10);
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED);
   d = al_create_display(320, 200);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   al_set_new_display_d3d11(false);
   CHECK(d && al_get_display_hdr(d) == ALLEGRO_HDR_HDR10, "HDR10 display (mode %d)", d ? al_get_display_hdr(d) : -1);
   if (d) {
      hdr_show(d, al_map_rgb(255, 0, 0));
      screen_pixel(d, &px_r, &px_g, &px_b);
      SCREEN_CHECK(px_r > 150 && px_g < 100 && px_b < 100, "HDR10 output: the window shows the frame (screen pixel %d,%d,%d)", px_r, px_g, px_b);
      al_destroy_display(d);
   }

   al_set_new_display_d3d11(true);
   al_set_new_display_hdr(ALLEGRO_HDR_AUTO);
   d = al_create_display(320, 200);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   al_set_new_display_d3d11(false);
   if (windows_hdr)
      CHECK(d && al_get_display_hdr(d) == ALLEGRO_HDR_SCRGB, "ALLEGRO_HDR_AUTO on a monitor with Windows HDR on: scRGB");
   else
      CHECK(d && al_get_display_hdr(d) == ALLEGRO_HDR_OFF, "ALLEGRO_HDR_AUTO with Windows HDR off: no HDR");
   if (d) {
      hdr_show(d, al_map_rgb(255, 0, 0));
      al_destroy_display(d);
   }
}
#undef SCREEN_CHECK

/* ------------------------------------------------ indexed draw's range */

/* draw_prim_common finds the indices' lowest and highest (d3d_disp_icbm.inc,
 * four at a time): indices in the middle of a bigger vertex array, out of
 * order, a remainder after the groups of four. A wrong range loses the
 * quad at the lowest or the highest vertex.
 */
static void test_indexed_range(void)
{
   printf("[indexed draw range]\n");
   ALLEGRO_DISPLAY *d = al_get_current_display();
   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));

   ALLEGRO_VERTEX v[40];
   memset(v, 0, sizeof v);
   for (int i = 0; i < 40; i++) {
      v[i].x = -100; v[i].y = -100; v[i].color = al_map_rgb(0, 0, 255);
   }
   ALLEGRO_COLOR red = al_map_rgb(255, 0, 0);
   const float quad[4][2] = { {0, 0}, {20, 0}, {0, 20}, {20, 20} };
   for (int k = 0; k < 4; k++) {
      v[13 + k].x = 10 + quad[k][0]; v[13 + k].y = 10 + quad[k][1]; v[13 + k].color = red; /* the lowest: 13 */
      v[27 + k].x = 50 + quad[k][0]; v[27 + k].y = 50 + quad[k][1]; v[27 + k].color = red; /* the highest: 30 */
   }
   int idx[] = { 27, 28, 29, 29, 28, 30, 15, 14, 13, 15, 16, 14, 20, 20, 20 }; /* 15: groups of 4 and 3 left */
   al_draw_indexed_prim(v, NULL, NULL, idx, 15, ALLEGRO_PRIM_TRIANGLE_LIST);

   unsigned char r1, g1, b1, r2, g2, b2;
   al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 20, 20), &r1, &g1, &b1);
   al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 60, 60), &r2, &g2, &b2);
   CHECK(r1 > 200 && b1 < 50 && r2 > 200 && b2 < 50, "both quads drawn: at the lowest vertex (%d,%d,%d), at the highest (%d,%d,%d)",
      r1, g1, b1, r2, g2, b2);

   /* al_draw_indexed_prim_range: the vertices given (0 .. 39), no scan;
    * then a plain indexed draw scans again (the range is not left set).
    */
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_draw_indexed_prim_range(v, NULL, NULL, idx, 6, ALLEGRO_PRIM_TRIANGLE_LIST, 40);
   al_draw_indexed_prim(v, NULL, NULL, idx + 6, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
   al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 20, 20), &r1, &g1, &b1);
   al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 60, 60), &r2, &g2, &b2);
   CHECK(r1 > 200 && b1 < 50 && r2 > 200 && b2 < 50,
      "al_draw_indexed_prim_range draws its quad (%d,%d,%d), a plain indexed draw after it its own (%d,%d,%d)", r2, g2, b2, r1, g1, b1);
   CHECK(_al_icbm_get_indexed_vertex_count() == -1, "the range is reset after al_draw_indexed_prim_range (%d)",
      _al_icbm_get_indexed_vertex_count());
}

/* topic 18: the flip's backup of dirty bitmaps (Direct3D) returns early for a
 * bitmap that is not dirty; a dirty preserved bitmap is still read back and
 * cleared, and the clean ones stay clean. */
static void test_d3d_backup_skip(void)
{
   printf("[backup of dirty bitmaps at the flip]\n");
   ALLEGRO_DISPLAY *d = al_get_current_display();
   int old_flags = al_get_new_bitmap_flags();
   const int N = 300;
   ALLEGRO_BITMAP *clean[N];

   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
   ALLEGRO_BITMAP *kept = al_create_bitmap(8, 8);
   for (int i = 0; i < N; i++)
      clean[i] = al_create_bitmap(8, 8);
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP | ALLEGRO_NO_PRESERVE_TEXTURE);
   ALLEGRO_BITMAP *scratch = al_create_bitmap(8, 8);
   al_set_new_bitmap_flags(old_flags);

   al_set_target_backbuffer(d);
   al_flip_display(); /* the new preserved bitmaps start dirty: backed up here */

   int dirty_after_first = 0;
   for (int i = 0; i < N; i++)
      dirty_after_first += clean[i]->dirty ? 1 : 0;
   CHECK(!kept->dirty && dirty_after_first == 0, "new preserved bitmaps backed up at the first flip (%d of %d still dirty)",
      dirty_after_first + (kept->dirty ? 1 : 0), N + 1);

   al_set_target_bitmap(kept);
   al_clear_to_color(al_map_rgb(255, 0, 0));
   al_set_target_bitmap(scratch);
   al_clear_to_color(al_map_rgb(0, 255, 0));
   al_set_target_backbuffer(d);
   CHECK(kept->dirty && scratch->dirty, "drawn-into bitmaps marked dirty (preserved %d, not preserved %d)", kept->dirty, scratch->dirty);

   double t0 = al_get_time();
   al_flip_display();
   double t1 = al_get_time();

   int dirty_clean = 0;
   for (int i = 0; i < N; i++)
      dirty_clean += clean[i]->dirty ? 1 : 0;
   CHECK(!kept->dirty && !scratch->dirty && dirty_clean == 0, "after the flip: preserved %d, not preserved %d, clean ones dirty %d (flip %.2f ms)",
      kept->dirty, scratch->dirty, dirty_clean, (t1 - t0) * 1000.0);

   unsigned char r, g, b;
   al_unmap_rgb(al_get_pixel(kept, 4, 4), &r, &g, &b);
   CHECK(r > 200 && g < 50 && b < 50, "the preserved bitmap keeps its pixels (%d,%d,%d)", r, g, b);

   for (int i = 0; i < N; i++)
      al_destroy_bitmap(clean[i]);
   al_destroy_bitmap(kept);
   al_destroy_bitmap(scratch);
}

/* topic 21: lean bitmaps (src/win/d3d_bmp_icbm.inc) - no bitmap->memory, a
 * system texture only while locked (kept from the second lock) - on 9Ex for
 * every bitmap, on plain Direct3D 9 for ALLEGRO_NO_PRESERVE_TEXTURE ones;
 * stream/dynamic buffers on 9Ex (d3d_disp_icbm.inc). */
static size_t private_bytes(void)
{
   PROCESS_MEMORY_COUNTERS_EX pmc;
   memset(&pmc, 0, sizeof pmc);
   pmc.cb = sizeof pmc;
   GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof pmc);
   return pmc.PrivateUsage;
}

static void px(ALLEGRO_BITMAP *b, int x, int y, unsigned char *r, unsigned char *g, unsigned char *bl, unsigned char *a)
{
   al_unmap_rgba(al_get_pixel(b, x, y), r, g, bl, a);
}

static void fill_lock(ALLEGRO_BITMAP *b, int x, int y, int w, int h, unsigned int argb)
{
   ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap_region(b, x, y, w, h, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_LOCK_WRITEONLY);
   if (!lr) return;
   for (int j = 0; j < h; j++) {
      unsigned int *row = (unsigned int *)((char *)lr->data + lr->pitch * j);
      for (int i = 0; i < w; i++)
         row[i] = argb;
   }
   al_unlock_bitmap(b);
}

static void test_d3d_lean(bool ex)
{
   printf("[lean bitmaps and buffers, %s]\n", ex ? "Direct3D 9Ex" : "plain Direct3D 9");
   ALLEGRO_DISPLAY *d = al_get_current_display();
   int old_flags = al_get_new_bitmap_flags();
   int old_format = al_get_new_bitmap_format();
   unsigned char r, g, b, a, sr, sg, sb, sa;

   CHECK(al_get_d3d9ex() == ex, "al_get_d3d9ex() = %d", (int)al_get_d3d9ex());

   al_set_new_bitmap_format(ALLEGRO_PIXEL_FORMAT_ARGB_8888);
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
   ALLEGRO_BITMAP *kept = al_create_bitmap(64, 64);
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP | ALLEGRO_NO_PRESERVE_TEXTURE);
   ALLEGRO_BITMAP *b1 = al_create_bitmap(64, 64);
   ALLEGRO_BITMAP *b2 = al_create_bitmap(64, 64);
   ALLEGRO_BITMAP *b3 = al_create_bitmap(64, 64);
   ALLEGRO_BITMAP *b4 = al_create_bitmap(64, 64);
   CHECK(kept && b1 && b2 && b3 && b4, "bitmaps created");
   if (!(kept && b1 && b2 && b3 && b4)) return;

   CHECK(!b1->memory && !al_get_d3d_system_texture(b1), "not preserved: no memory copy, no system texture (memory %p, system %p)",
      (void *)b1->memory, (void *)al_get_d3d_system_texture(b1));
   if (ex)
      CHECK(!kept->memory && !al_get_d3d_system_texture(kept), "preserved on 9Ex: lean too (memory %p, system %p)",
         (void *)kept->memory, (void *)al_get_d3d_system_texture(kept));
   else
      CHECK(kept->memory && al_get_d3d_system_texture(kept), "preserved on plain Direct3D 9: both copies as upstream");

   /* a new lean bitmap is cleared */
   px(b4, 10, 10, &r, &g, &b, &a);
   CHECK(r == 0 && g == 0 && b == 0 && a == 0, "a new lean bitmap reads (0,0,0,0): (%d,%d,%d,%d)", r, g, b, a);
   CHECK(!al_get_d3d_system_texture(b4), "its system texture let go after the first lock (a read)");

   /* full write-only lock, then read */
   fill_lock(b1, 0, 0, 64, 64, 0xFFFF0000);
   CHECK(!al_get_d3d_system_texture(b1), "a full write: system texture let go after the unlock");
   px(b1, 30, 30, &r, &g, &b, &a);
   CHECK(r > 250 && g < 5 && b < 5 && a > 250, "full write reached the texture (%d,%d,%d,%d)", r, g, b, a);
   CHECK(al_get_d3d_system_texture(b1) != NULL, "system texture kept from the second lock");

   /* partial write-only lock keeps the rest */
   fill_lock(b2, 0, 0, 64, 64, 0xFF00FF00);
   fill_lock(b2, 10, 10, 20, 20, 0xFF0000FF);
   px(b2, 5, 5, &r, &g, &b, &a);
   px(b2, 15, 15, &sr, &sg, &sb, &sa);
   CHECK(g > 250 && r < 5 && b < 5 && sb > 250 && sr < 5 && sg < 5,
      "a partial write keeps the rest: outside (%d,%d,%d), inside (%d,%d,%d)", r, g, b, sr, sg, sb);

   /* drawn on the GPU, read back */
   al_set_target_bitmap(b3);
   al_clear_to_color(al_map_rgb(255, 255, 0));
   al_set_target_backbuffer(d);
   px(b3, 40, 40, &r, &g, &b, &a);
   CHECK(r > 250 && g > 250 && b < 5, "drawn into on the GPU, read back (%d,%d,%d)", r, g, b);

   /* the preserved one: drawn, flipped, read */
   al_set_target_bitmap(kept);
   al_clear_to_color(al_map_rgb(0, 255, 255));
   al_set_target_backbuffer(d);
   al_flip_display();
   px(kept, 1, 1, &r, &g, &b, &a);
   CHECK(r < 5 && g > 250 && b > 250 && !kept->dirty, "preserved bitmap after a flip (%d,%d,%d), dirty %d", r, g, b, (int)kept->dirty);

   /* a reset (resize): 9Ex keeps every texture; plain D3D9 refills the preserved one */
   CHECK(al_resize_display(d, 360, 220), "display resized (device reset)");
   al_acknowledge_resize(d);
   al_set_target_backbuffer(d);
   px(kept, 1, 1, &r, &g, &b, &a);
   CHECK(r < 5 && g > 250 && b > 250, "preserved bitmap after the reset (%d,%d,%d)", r, g, b);
   if (ex) {
      px(b2, 5, 5, &r, &g, &b, &a);
      px(b2, 15, 15, &sr, &sg, &sb, &sa);
      CHECK(g > 250 && sb > 250, "9Ex: a lean not-preserved bitmap keeps its pixels over the reset (%d,%d,%d / %d,%d,%d)",
         r, g, b, sr, sg, sb);
   }
   al_resize_display(d, 320, 200);
   al_acknowledge_resize(d);
   al_set_target_backbuffer(d);

   /* memory: 32 bitmaps of 1024 x 1024, 4 MB each. Upstream kept 8 MB more of
    * each in RAM (memory copy + system texture). On an integrated GPU the
    * textures themselves (128 MB) are process memory too: the lean ones may
    * grow by that, the preserved ones on plain Direct3D 9 (both copies) by
    * 256 MB more. */
   ALLEGRO_BITMAP *big[32];
   size_t before = private_bytes();
   for (int i = 0; i < 32; i++) {
      big[i] = al_create_bitmap(1024, 1024);
      if (big[i]) fill_lock(big[i], 0, 0, 1024, 1024, 0xFF808080);
   }
   double lean_mb = (double)(private_bytes() - before) / 1048576.0;
   for (int i = 0; i < 32; i++)
      if (big[i]) al_destroy_bitmap(big[i]);
   CHECK(lean_mb < 128 + 48, "32 lean 1024x1024 bitmaps filled: private bytes +%.0f MB (at most the textures, 128 MB)", lean_mb);
   if (!ex) {
      al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
      before = private_bytes();
      for (int i = 0; i < 32; i++) {
         big[i] = al_create_bitmap(1024, 1024);
         if (big[i]) fill_lock(big[i], 0, 0, 1024, 1024, 0xFF808080);
      }
      double kept_mb = (double)(private_bytes() - before) / 1048576.0;
      for (int i = 0; i < 32; i++)
         if (big[i]) al_destroy_bitmap(big[i]);
      al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP | ALLEGRO_NO_PRESERVE_TEXTURE);
      CHECK(kept_mb > lean_mb + 128, "the same preserved (upstream's two copies): +%.0f MB, %.0f MB more than lean", kept_mb, kept_mb - lean_mb);
   }

   /* a dynamic vertex buffer rewritten frame after frame (D3DLOCK_DISCARD on 9Ex), then a partial lock */
   ALLEGRO_VERTEX_BUFFER *vb = al_create_vertex_buffer(NULL, NULL, 6, ALLEGRO_PRIM_BUFFER_DYNAMIC);
   CHECK(vb != NULL, "dynamic vertex buffer created");
   if (vb) {
      int good = 0;
      const ALLEGRO_COLOR cols[3] = { al_map_rgb(255, 0, 0), al_map_rgb(0, 255, 0), al_map_rgb(0, 0, 255) };
      for (int f = 0; f < 3; f++) {
         ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(vb, 0, 6, ALLEGRO_LOCK_WRITEONLY);
         if (!v) break;
         const float tri[6][2] = { {0, 0}, {60, 0}, {0, 60}, {100, 100}, {160, 100}, {100, 160} };
         for (int k = 0; k < 6; k++) {
            memset(&v[k], 0, sizeof v[k]);
            v[k].x = tri[k][0]; v[k].y = tri[k][1]; v[k].color = cols[f];
         }
         al_unlock_vertex_buffer(vb);
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_draw_vertex_buffer(vb, NULL, 0, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
         ALLEGRO_COLOR c = al_get_pixel(al_get_backbuffer(d), 10, 10);
         al_unmap_rgb(c, &r, &g, &b);
         unsigned char er, eg, eb;
         al_unmap_rgb(cols[f], &er, &eg, &eb);
         if (abs(r - er) < 5 && abs(g - eg) < 5 && abs(b - eb) < 5) good++;
         al_flip_display();
      }
      CHECK(good == 3, "rewritten whole every frame: %d of 3 frames drew the new data", good);

      ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(vb, 3, 3, ALLEGRO_LOCK_WRITEONLY);
      if (v) {
         for (int k = 0; k < 3; k++) v[k].color = al_map_rgb(255, 255, 255);
         al_unlock_vertex_buffer(vb);
      }
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_draw_vertex_buffer(vb, NULL, 0, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
      al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 10, 10), &r, &g, &b);
      al_unmap_rgb(al_get_pixel(al_get_backbuffer(d), 110, 110), &sr, &sg, &sb);
      CHECK(v && b > 250 && r < 5 && sr > 250 && sg > 250 && sb > 250,
         "a partial lock keeps the rest: first triangle (%d,%d,%d), rewritten one (%d,%d,%d)", r, g, b, sr, sg, sb);
      al_destroy_vertex_buffer(vb);
   }

   al_destroy_bitmap(kept);
   al_destroy_bitmap(b1);
   al_destroy_bitmap(b2);
   al_destroy_bitmap(b3);
   al_destroy_bitmap(b4);
   al_set_new_bitmap_flags(old_flags);
   al_set_new_bitmap_format(old_format);
}

/* topic 17: after a draw on OpenGL the user attribute arrays are disabled too,
 * so a later shader that has no such attribute cannot leave one enabled on a
 * stale buffer (the NVIDIA driver read past it). */
static void test_gl_user_attr_off(void)
{
   printf("[user attribute arrays after a draw]\n");
   static const char *vs =
      "attribute vec4 al_pos;\n"
      "attribute vec4 al_user_attr_0;\n"
      "uniform mat4 al_projview_matrix;\n"
      "varying vec4 col;\n"
      "void main() { col = al_user_attr_0; gl_Position = al_projview_matrix * al_pos; }\n";
   static const char *ps =
      "#ifdef GL_ES\nprecision mediump float;\n#endif\n"
      "varying vec4 col;\n"
      "void main() { gl_FragColor = col; }\n";
   ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_GLSL);
   bool ok = sh && al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, vs) &&
      al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER, ps) && al_build_shader(sh);
   CHECK(ok, "shader with al_user_attr_0 builds%s%s", ok ? "" : ": ", ok ? "" : (sh ? al_get_shader_log(sh) : "no shader"));
   if (!ok) { if (sh) al_destroy_shader(sh); return; }

   struct V { float x, y; float c[4]; } v[3] = { {10, 10, {1, 0, 0, 1}}, {40, 10, {1, 0, 0, 1}}, {10, 40, {1, 0, 0, 1}} };
   ALLEGRO_VERTEX_ELEMENT el[] = {
      {ALLEGRO_PRIM_POSITION, ALLEGRO_PRIM_FLOAT_2, offsetof(V, x)},
      {ALLEGRO_PRIM_USER_ATTR, ALLEGRO_PRIM_FLOAT_4, offsetof(V, c)},
      {0, 0, 0}
   };
   ALLEGRO_VERTEX_DECL *decl = al_create_vertex_decl(el, sizeof(V));
   al_set_target_backbuffer(al_get_current_display());
   al_use_shader(sh);
   typedef GLint (APIENTRY *GetAttribLocation)(GLuint, const char *);
   typedef void (APIENTRY *GetVertexAttribiv)(GLuint, GLenum, GLint *);
   GetAttribLocation get_loc = (GetAttribLocation)al_get_opengl_proc_address("glGetAttribLocation");
   GetVertexAttribiv get_attr = (GetVertexAttribiv)al_get_opengl_proc_address("glGetVertexAttribiv");
   GLint loc = get_loc ? get_loc(al_get_opengl_program_object(sh), "al_user_attr_0") : -1;
   al_draw_prim(v, decl, NULL, 0, 3, ALLEGRO_PRIM_TRIANGLE_LIST);
   GLint enabled = 1;
   if (loc >= 0 && get_attr)
      get_attr(loc, 0x8622 /* GL_VERTEX_ATTRIB_ARRAY_ENABLED */, &enabled);
   al_use_shader(NULL);
   CHECK(loc >= 0 && !enabled, "al_user_attr_0 (location %d) disabled after the draw", loc);
   al_destroy_vertex_decl(decl);
   al_destroy_shader(sh);
}

/* ----------------------------------------------------------------- main */

/* topic 16: al_destroy_display of a WGL display returns only after its window
 * thread has ended (with the NVIDIA driver, wglDeleteContext during the
 * thread's DLL detach deadlocked at exit). Displays made and destroyed again,
 * each time the window thread's handle opened before the destroy. */
static void test_gl_destroy_waits(void)
{
   const int rounds = 20;
   int ended = 0, made = 0;
   double worst = 0;
   printf("\n===== OpenGL display destroy =====\n");
   for (int i = 0; i < rounds; i++) {
      al_set_new_display_flags(ALLEGRO_OPENGL | ALLEGRO_WINDOWED);
      ALLEGRO_DISPLAY *d = al_create_display(160, 100);
      if (!d) continue;
      made++;
      al_clear_to_color(al_map_rgb(i * 10, 0, 0));
      al_flip_display();
      DWORD id = GetWindowThreadProcessId(al_get_win_window_handle(d), NULL);
      HANDLE h = OpenThread(SYNCHRONIZE, FALSE, id);
      double t0 = al_get_time();
      al_destroy_display(d);
      double t = al_get_time() - t0;
      if (t > worst) worst = t;
      if (h) {
         if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) ended++;
         CloseHandle(h);
      }
   }
   CHECK(made == rounds, "%d of %d OpenGL displays made", made, rounds);
   CHECK(ended == made, "window thread ended when al_destroy_display returned: %d of %d", ended, made);
   CHECK(worst < 3.0, "slowest destroy %.3f s", worst);
}

/* ------------------------------------------------------- Direct3D 11 */

static void rgb_at(ALLEGRO_BITMAP *b, int x, int y, int *r, int *g, int *bl)
{
   unsigned char rr, gg, bb;
   al_unmap_rgb(al_get_pixel(b, x, y), &rr, &gg, &bb);
   *r = rr; *g = gg; *bl = bb;
}

static bool near_rgb(ALLEGRO_BITMAP *b, int x, int y, int r, int g, int bl, int tol = 3)
{
   int rr, gg, bb;
   rgb_at(b, x, y, &rr, &gg, &bb);
   return abs(rr - r) <= tol && abs(gg - g) <= tol && abs(bb - bl) <= tol;
}

#define RGB_CHECK(b, x, y, r, g, bl, what) do { int r_, g_, b_; rgb_at(b, x, y, &r_, &g_, &b_); \
   CHECK(near_rgb(b, x, y, r, g, bl), "%s: (%d,%d,%d) expected (%d,%d,%d)", what, r_, g_, b_, r, g, bl); } while (0)

struct WorkerLockJob {
   ALLEGRO_BITMAP *fill, *read;
   bool had_display, crashed, locked;
   unsigned read_value;
};

static void worker_lock_body(WorkerLockJob *job)
{
   ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap(job->fill, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_LOCK_WRITEONLY);
   if (lr) {
      for (int y = 0; y < 16; y++)
         for (int x = 0; x < 16; x++)
            *(uint32_t *)((char *)lr->data + y * lr->pitch + x * 4) = 0xFF4080C0;
      al_unlock_bitmap(job->fill);
      job->locked = true;
   }
   lr = al_lock_bitmap(job->read, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_LOCK_READONLY);
   if (lr) {
      job->read_value = *(uint32_t *)((char *)lr->data + 9 * lr->pitch + 9 * 4);
      al_unlock_bitmap(job->read);
   }
}

static void *worker_lock(ALLEGRO_THREAD *t, void *arg)
{
   (void)t;
   WorkerLockJob *job = (WorkerLockJob *)arg;
   job->had_display = al_get_current_display() != NULL;
   __try { worker_lock_body(job); }
   __except (EXCEPTION_EXECUTE_HANDLER) { job->crashed = true; }
   return NULL;
}

/* topic 22: the Direct3D 11 display driver */
static void test_d3d11(void)
{
   printf("[Direct3D 11 driver]\n");
   ALLEGRO_DISPLAY *d = al_get_current_display();
   ALLEGRO_BITMAP *bb = al_get_backbuffer(d);
   CHECK(al_get_display_d3d11(d) && al_get_d3d11_device(d) && al_get_d3d11_context(d),
      "Direct3D 11 display with device and context");
   CHECK(al_get_d3d_device(d) == NULL && !al_is_d3d_device_lost(d) && al_get_display_hdr(d) == ALLEGRO_HDR_OFF,
      "the Direct3D 9 getters answer NULL / not lost / no HDR");
   CHECK(al_get_display_flags(d) & ALLEGRO_PROGRAMMABLE_PIPELINE, "always the programmable pipeline");

   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(10, 20, 30));
   RGB_CHECK(bb, 5, 5, 10, 20, 30, "clear + backbuffer read back");

   /* bitmaps: red left half, green right half */
   ALLEGRO_BITMAP *src = al_create_bitmap(8, 8);
   CHECK(src && al_get_d3d11_texture(src) != NULL, "video bitmap with a texture");
   al_set_target_bitmap(src);
   al_clear_to_color(al_map_rgb(255, 0, 0));
   al_draw_filled_rectangle(4, 0, 8, 8, al_map_rgb(0, 255, 0));
   RGB_CHECK(src, 1, 1, 255, 0, 0, "render to texture: clear");
   RGB_CHECK(src, 6, 1, 0, 255, 0, "render to texture: filled rectangle");

   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_draw_bitmap(src, 10, 10, 0);
   al_draw_bitmap(src, 30, 10, ALLEGRO_FLIP_HORIZONTAL);
   ALLEGRO_BITMAP *sub = al_create_sub_bitmap(src, 4, 0, 4, 8);
   al_draw_bitmap(sub, 50, 10, 0);
   al_draw_tinted_bitmap(src, al_map_rgba_f(0.5f, 0.5f, 0.5f, 1.0f), 70, 10, 0);
   al_draw_scaled_bitmap(src, 0, 0, 8, 8, 90, 10, 32, 32, 0);
   RGB_CHECK(bb, 11, 11, 255, 0, 0, "al_draw_bitmap left");
   RGB_CHECK(bb, 15, 11, 0, 255, 0, "al_draw_bitmap right");
   RGB_CHECK(bb, 31, 11, 0, 255, 0, "flipped horizontally");
   RGB_CHECK(bb, 51, 11, 0, 255, 0, "sub-bitmap source");
   RGB_CHECK(bb, 71, 11, 128, 0, 0, "tinted");
   RGB_CHECK(bb, 95, 20, 255, 0, 0, "scaled (left)");
   RGB_CHECK(bb, 115, 20, 0, 255, 0, "scaled (right)");

   /* held drawing: the transform is applied on the CPU */
   al_clear_to_color(al_map_rgb(0, 0, 0));
   ALLEGRO_TRANSFORM t, old;
   al_copy_transform(&old, al_get_current_transform());
   al_hold_bitmap_drawing(true);
   for (int i = 0; i < 10; i++) {
      al_identity_transform(&t);
      al_translate_transform(&t, 10.0f + i * 10, 40);
      al_use_transform(&t);
      al_draw_bitmap(src, 0, 0, 0);
   }
   al_hold_bitmap_drawing(false);
   al_use_transform(&old);
   RGB_CHECK(bb, 11, 41, 255, 0, 0, "held drawing, first");
   RGB_CHECK(bb, 105, 41, 0, 255, 0, "held drawing, last");

   /* clipping confines clears and drawing */
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_set_clipping_rectangle(20, 20, 20, 20);
   al_clear_to_color(al_map_rgb(255, 255, 255));
   al_draw_filled_rectangle(0, 0, 100, 100, al_map_rgb(0, 0, 255));
   al_reset_clipping_rectangle();
   RGB_CHECK(bb, 25, 25, 0, 0, 255, "inside the clip");
   RGB_CHECK(bb, 45, 45, 0, 0, 0, "outside the clip");
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_set_clipping_rectangle(20, 20, 20, 20);
   al_clear_to_color(al_map_rgb(255, 255, 255));
   al_reset_clipping_rectangle();
   RGB_CHECK(bb, 25, 25, 255, 255, 255, "a clear inside the clip");
   RGB_CHECK(bb, 45, 45, 0, 0, 0, "a clear stops at the clip");

   /* sub-bitmap target */
   ALLEGRO_BITMAP *tgt = al_create_bitmap(32, 32);
   ALLEGRO_BITMAP *tsub = al_create_sub_bitmap(tgt, 8, 8, 16, 16);
   al_set_target_bitmap(tgt);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_set_target_bitmap(tsub);
   al_clear_to_color(al_map_rgb(0, 0, 255));
   al_draw_filled_rectangle(0, 0, 4, 4, al_map_rgb(255, 0, 0));
   RGB_CHECK(tgt, 9, 9, 255, 0, 0, "sub-bitmap target: drawing offset");
   RGB_CHECK(tgt, 20, 20, 0, 0, 255, "sub-bitmap target: clear inside");
   RGB_CHECK(tgt, 2, 2, 0, 0, 0, "sub-bitmap target: nothing outside");

   /* locks: format conversion, partial read-write */
   ALLEGRO_BITMAP *lk = al_create_bitmap(16, 16);
   al_set_target_bitmap(lk);
   al_clear_to_color(al_map_rgb(50, 60, 70));
   ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap_region(lk, 4, 4, 2, 2, ALLEGRO_PIXEL_FORMAT_ABGR_8888_LE, ALLEGRO_LOCK_READWRITE);
   CHECK(lr != NULL, "partial lock in another format");
   if (lr) {
      unsigned char *p = (unsigned char *)lr->data;
      CHECK(p[0] == 50 && p[1] == 60 && p[2] == 70, "read back converted (%d,%d,%d)", p[0], p[1], p[2]);
      p[0] = 1; p[1] = 2; p[2] = 3; p[3] = 255;
      al_unlock_bitmap(lk);
   }
   RGB_CHECK(lk, 4, 4, 1, 2, 3, "written pixel uploaded");
   RGB_CHECK(lk, 5, 4, 50, 60, 70, "the rest of the region kept");
   lr = al_lock_bitmap(lk, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_LOCK_WRITEONLY);
   if (lr) {
      for (int y = 0; y < 16; y++)
         for (int x = 0; x < 16; x++)
            *(uint32_t *)((char *)lr->data + y * lr->pitch + x * 4) = 0xFF102030;
      al_unlock_bitmap(lk);
   }
   RGB_CHECK(lk, 9, 9, 0x10, 0x20, 0x30, "write-only lock of the whole bitmap");

   /* a worker thread without a display fills one video bitmap and reads
    * another while the main thread holds batched quads (ICBM's
    * BigTextureHandler loads its map tiles so) */
   {
      WorkerLockJob job;
      memset(&job, 0, sizeof job);
      job.fill = al_create_bitmap(16, 16);
      job.read = lk;
      al_set_target_backbuffer(d);
      al_hold_bitmap_drawing(true);
      al_draw_bitmap(src, 0, 0, 0); /* a quad waiting in the cache */
      ALLEGRO_THREAD *th = al_create_thread(worker_lock, &job);
      al_start_thread(th);
      al_join_thread(th, NULL);
      al_destroy_thread(th);
      al_hold_bitmap_drawing(false);
      CHECK(!job.had_display && !job.crashed && job.locked,
         "locks from a worker thread without a display (no crash, locked: %d)", job.locked);
      RGB_CHECK(job.fill, 3, 3, 0x40, 0x80, 0xC0, "the worker's write-only fill reached the texture");
      CHECK(job.read_value == 0xFF102030u, "the worker read the other bitmap (0x%08X)", job.read_value);
      al_destroy_bitmap(job.fill);
   }

   /* primitives: fan, loop, indexed, buffers, custom decl with a texture */
   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   ALLEGRO_VERTEX q[4];
   memset(q, 0, sizeof q);
   const float qx[4] = { 10, 40, 40, 10 }, qy[4] = { 10, 10, 40, 40 };
   for (int i = 0; i < 4; i++) { q[i].x = qx[i]; q[i].y = qy[i]; q[i].color = al_map_rgb(255, 255, 0); }
   al_draw_prim(q, NULL, NULL, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
   RGB_CHECK(bb, 25, 25, 255, 255, 0, "triangle fan");
   for (int i = 0; i < 4; i++) { q[i].x = qx[i] + 50.5f; q[i].y = qy[i] + 0.5f; q[i].color = al_map_rgb(0, 255, 255); }
   al_draw_prim(q, NULL, NULL, 0, 4, ALLEGRO_PRIM_LINE_LOOP);
   RGB_CHECK(bb, 60, 25, 0, 255, 255, "line loop: the closing edge");
   RGB_CHECK(bb, 75, 25, 0, 0, 0, "line loop: not filled");
   al_draw_filled_circle(150, 25, 10, al_map_rgb(255, 0, 255));
   RGB_CHECK(bb, 150, 25, 255, 0, 255, "al_draw_filled_circle");
   al_draw_line(10, 60.5f, 100, 60.5f, al_map_rgb(255, 128, 0), 1);
   RGB_CHECK(bb, 50, 60, 255, 128, 0, "al_draw_line");

   for (int i = 0; i < 4; i++) { q[i].x = qx[i] + 100; q[i].y = qy[i] + 60; q[i].color = al_map_rgb(0, 128, 255); }
   ALLEGRO_VERTEX_BUFFER *vb = al_create_vertex_buffer(NULL, q, 4, ALLEGRO_PRIM_BUFFER_STATIC);
   int ind[6] = { 0, 1, 2, 0, 2, 3 };
   ALLEGRO_INDEX_BUFFER *ib = al_create_index_buffer(4, ind, 6, ALLEGRO_PRIM_BUFFER_STATIC);
   CHECK(vb && ib, "vertex and index buffers");
   if (vb && ib) {
      al_draw_indexed_buffer(vb, NULL, ib, 0, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
      RGB_CHECK(bb, 125, 85, 0, 128, 255, "indexed buffer draw");
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_draw_vertex_buffer(vb, NULL, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
      RGB_CHECK(bb, 125, 85, 0, 128, 255, "vertex buffer as a fan");
   }
   al_destroy_vertex_buffer(vb);
   al_destroy_index_buffer(ib);

   /* dynamic buffers locked whole and write-only every frame (ICBM's
    * explosion buffers): mapped with WRITE_DISCARD, no copies; a partial lock
    * after them keeps the rest (copied on the GPU), indices too */
   {
      ALLEGRO_VERTEX_BUFFER *dvb = al_create_vertex_buffer(NULL, NULL, 6, ALLEGRO_PRIM_BUFFER_DYNAMIC);
      ALLEGRO_INDEX_BUFFER *dib = al_create_index_buffer(4, NULL, 6, ALLEGRO_PRIM_BUFFER_DYNAMIC);
      CHECK(dvb && dib, "dynamic vertex and index buffers");
      if (dvb && dib) {
         const ALLEGRO_COLOR cols[3] = { al_map_rgb(255, 0, 0), al_map_rgb(0, 255, 0), al_map_rgb(0, 0, 255) };
         const float tri[6][2] = { {0, 100}, {60, 100}, {0, 160}, {100, 100}, {160, 100}, {100, 160} };
         int good = 0;
         unsigned char r, g, b, sr, sg, sb;
         for (int f = 0; f < 3; f++) {
            ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(dvb, 0, 6, ALLEGRO_LOCK_WRITEONLY);
            int *ix = (int *)al_lock_index_buffer(dib, 0, 6, ALLEGRO_LOCK_WRITEONLY);
            if (!v || !ix) break;
            for (int k = 0; k < 6; k++) {
               memset(&v[k], 0, sizeof v[k]);
               v[k].x = tri[k][0]; v[k].y = tri[k][1]; v[k].color = cols[f];
               ix[k] = k;
            }
            al_unlock_vertex_buffer(dvb);
            al_unlock_index_buffer(dib);
            al_clear_to_color(al_map_rgb(0, 0, 0));
            al_draw_indexed_buffer(dvb, NULL, dib, 0, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
            al_unmap_rgb(al_get_pixel(bb, 10, 110), &r, &g, &b);
            unsigned char er, eg, eb;
            al_unmap_rgb(cols[f], &er, &eg, &eb);
            if (abs(r - er) < 5 && abs(g - eg) < 5 && abs(b - eb) < 5) good++;
            al_flip_display();
         }
         CHECK(good == 3, "dynamic buffers rewritten whole every frame: %d of 3 frames drew the new data", good);
         ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(dvb, 3, 3, ALLEGRO_LOCK_WRITEONLY);
         if (v) {
            for (int k = 0; k < 3; k++) {
               memset(&v[k], 0, sizeof v[k]);
               v[k].x = tri[3 + k][0]; v[k].y = tri[3 + k][1]; v[k].color = al_map_rgb(255, 255, 255);
            }
            al_unlock_vertex_buffer(dvb);
         }
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_draw_indexed_buffer(dvb, NULL, dib, 0, 6, ALLEGRO_PRIM_TRIANGLE_LIST);
         al_unmap_rgb(al_get_pixel(bb, 10, 110), &r, &g, &b);
         al_unmap_rgb(al_get_pixel(bb, 110, 110), &sr, &sg, &sb);
         CHECK(v && b > 250 && r < 5 && sr > 250 && sg > 250 && sb > 250,
            "a partial lock after them keeps the rest: first triangle (%d,%d,%d), rewritten one (%d,%d,%d)", r, g, b, sr, sg, sb);
      }
      al_destroy_vertex_buffer(dvb);
      al_destroy_index_buffer(dib);
   }

   /* integer elements (UBYTE_4, SHORT_2, not normalized) read by a shader as
    * floats of their values, as D3D9 did (ICBM: the units' bone index, the
    * city models' pixel texture coordinates) */
   {
      struct IV { float x, y, z; unsigned char b[4]; short sh[2]; };
      ALLEGRO_VERTEX_ELEMENT eli[] = {
         { ALLEGRO_PRIM_POSITION, ALLEGRO_PRIM_FLOAT_3, 0 },
         { ALLEGRO_PRIM_USER_ATTR, ALLEGRO_PRIM_UBYTE_4, 12 },
         { ALLEGRO_PRIM_USER_ATTR + 1, ALLEGRO_PRIM_SHORT_2, 16 },
         { 0, 0, 0 } };
      ALLEGRO_VERTEX_DECL *decli = al_create_vertex_decl(eli, sizeof(IV));
      static const char *ivs =
         "struct VS_INPUT { float4 Position : POSITION0; float4 Bytes : TEXCOORD2; float2 Shorts : TEXCOORD3; };\n"
         "struct VS_OUTPUT { float4 Position : POSITION0; float4 Color : COLOR0; };\n"
         "float4x4 al_projview_matrix;\n"
         "VS_OUTPUT vs_main(VS_INPUT Input)\n"
         "{\n"
         "   VS_OUTPUT o;\n"
         "   o.Position = mul(Input.Position, al_projview_matrix);\n"
         "   o.Color = float4(Input.Bytes.x / 255.0, Input.Bytes.y / 255.0, Input.Shorts.x / 255.0, 1.0);\n"
         "   return o;\n"
         "}\n";
      static const char *ips =
         "float4 ps_main(float4 c : COLOR0) : COLOR0 { return c; }\n";
      ALLEGRO_SHADER *ish = al_create_shader(ALLEGRO_SHADER_HLSL);
      bool built = ish && al_attach_shader_source(ish, ALLEGRO_VERTEX_SHADER, ivs) &&
         al_attach_shader_source(ish, ALLEGRO_PIXEL_SHADER, ips) && al_build_shader(ish);
      CHECK(decli && built, "integer-input test shader builds");
      if (decli && built) {
         IV iv[4];
         const float px[4] = { 10, 50, 50, 10 }, py[4] = { 100, 100, 140, 140 };
         for (int k = 0; k < 4; k++) {
            iv[k].x = px[k]; iv[k].y = py[k]; iv[k].z = 0;
            iv[k].b[0] = 255; iv[k].b[1] = 128; iv[k].b[2] = 7; iv[k].b[3] = 1;
            iv[k].sh[0] = 64; iv[k].sh[1] = -3;
         }
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(ish);
         al_draw_prim(iv, decli, NULL, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
         al_use_shader(NULL);
         RGB_CHECK(bb, 30, 120, 255, 128, 64, "UBYTE_4 and SHORT_2 read as the floats of their values");

         /* a bool set with al_set_shader_bool, in a compound test and turned
          * into a float (ICBM: al_use_tex in ee_material), and a global's
          * initial value used when the program never sets it */
         static const char *bps =
            "bool b_flag;\n"
            "float init_a = 0.75;\n"
            "float4 ps_main(float4 c : COLOR0) : COLOR0\n"
            "{\n"
            "   float r = 0.0;\n"
            "   [branch] if (b_flag && c.x > 0.9 && c.y < 0.6) r = 1.0;\n"
            "   return float4(r, (float)b_flag * 0.5, init_a, 1.0);\n"
            "}\n";
         ALLEGRO_SHADER *bsh = al_create_shader(ALLEGRO_SHADER_HLSL);
         bool bbuilt = bsh && al_attach_shader_source(bsh, ALLEGRO_VERTEX_SHADER, ivs) &&
            al_attach_shader_source(bsh, ALLEGRO_PIXEL_SHADER, bps) && al_build_shader(bsh);
         CHECK(bbuilt, "bool and initial-value test shader builds");
         if (bbuilt) {
            al_clear_to_color(al_map_rgb(0, 0, 0));
            al_use_shader(bsh);
            al_set_shader_bool("b_flag", true);
            al_draw_prim(iv, decli, NULL, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
            al_use_shader(NULL);
            RGB_CHECK(bb, 30, 120, 255, 128, 191, "bool true in a compound test and as a float, initial value 0.75");
            al_clear_to_color(al_map_rgb(0, 0, 0));
            al_use_shader(bsh);
            al_set_shader_bool("b_flag", false);
            al_draw_prim(iv, decli, NULL, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
            al_use_shader(NULL);
            RGB_CHECK(bb, 30, 120, 0, 0, 191, "bool false in a compound test and as a float");
         }
         if (bsh) al_destroy_shader(bsh);
      }
      if (ish) al_destroy_shader(ish);
      if (decli) al_destroy_vertex_decl(decli);
   }

   struct TVC { float x, y; float u, v; ALLEGRO_COLOR c; };
   ALLEGRO_VERTEX_ELEMENT elc[] = {
      { ALLEGRO_PRIM_POSITION, ALLEGRO_PRIM_FLOAT_2, 0 },
      { ALLEGRO_PRIM_TEX_COORD_PIXEL, ALLEGRO_PRIM_FLOAT_2, 8 },
      { ALLEGRO_PRIM_COLOR_ATTR, 0, 16 },
      { 0, 0, 0 } };
   ALLEGRO_VERTEX_DECL *declc = al_create_vertex_decl(elc, sizeof(TVC));
   ALLEGRO_COLOR w = al_map_rgb(255, 255, 255);
   TVC tvc[4] = { { 200, 10, 0, 0, w }, { 232, 10, 8, 0, w }, { 232, 42, 8, 8, w }, { 200, 42, 0, 8, w } };
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_draw_prim(tvc, declc, src, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
   RGB_CHECK(bb, 205, 20, 255, 0, 0, "custom decl, pixel texture coordinates (left)");
   RGB_CHECK(bb, 227, 20, 0, 255, 0, "custom decl, pixel texture coordinates (right)");
   /* the right half of src through a sub-bitmap: offsets in the texture matrix */
   al_draw_prim(tvc, declc, sub, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
   RGB_CHECK(bb, 205, 20, 0, 255, 0, "custom decl, sub-bitmap texture");
   /* a decl without colour: the colour input reads zeros (0,0,0,1) */
   struct TV { float x, y; float u, v; };
   ALLEGRO_VERTEX_ELEMENT el[] = {
      { ALLEGRO_PRIM_POSITION, ALLEGRO_PRIM_FLOAT_2, 0 },
      { ALLEGRO_PRIM_TEX_COORD_PIXEL, ALLEGRO_PRIM_FLOAT_2, 8 },
      { 0, 0, 0 } };
   ALLEGRO_VERTEX_DECL *decl = al_create_vertex_decl(el, sizeof(TV));
   TV tv[4] = { { 250, 10, 0, 0 }, { 282, 10, 8, 0 }, { 282, 42, 8, 8 }, { 250, 42, 0, 8 } };
   int drawn = al_draw_prim(tv, decl, src, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
   CHECK(drawn == 2, "a decl without colour draws (%d primitives)", drawn);
   al_destroy_vertex_decl(decl);
   al_destroy_vertex_decl(declc);

   /* a user shader in the Direct3D 9 driver's dialect */
   ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_HLSL);
   static const char *ps =
      "bool al_use_tex;\n"
      "texture al_tex;\n"
      "sampler2D s = sampler_state { texture = <al_tex>; };\n"
      "float k;\n"
      "float3 add_col;\n"
      "float4 ps_main(VS_OUTPUT Input) : COLOR0\n"
      "{\n"
      "   float4 c = Input.Color * tex2D(s, Input.TexCoord);\n"
      "   return float4(c.rgb * k + add_col, c.a);\n"
      "}\n";
   bool ok = sh &&
      al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
      al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER, ps) && al_build_shader(sh);
   CHECK(ok, "D3D9-style HLSL shader builds%s%s", ok ? "" : ": ", ok ? "" : (sh ? al_get_shader_log(sh) : "none"));
   if (ok) {
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_use_shader(sh);
      CHECK(al_set_shader_float("k", 0.5f), "al_set_shader_float finds the uniform");
      float add[3] = { 0, 0, 0.25f };
      CHECK(al_set_shader_float_vector("add_col", 3, add, 1), "al_set_shader_float_vector");
      CHECK(!al_set_shader_float("not_there", 1), "an unknown uniform is reported");
      al_draw_bitmap(src, 10, 10, 0);
      al_use_shader(NULL);
      RGB_CHECK(bb, 11, 11, 128, 0, 64, "shader output (red * 0.5 + blue 0.25)");
      /* a second texture by the sampler_state name */
      ALLEGRO_SHADER *sh2 = al_create_shader(ALLEGRO_SHADER_HLSL);
      static const char *ps2 =
         "texture al_tex;\n"
         "sampler2D s = sampler_state { texture = <al_tex>; };\n"
         "texture other_tex;\n"
         "sampler2D s2 : register(s1) = sampler_state { texture = <other_tex>; };\n" /* flat_range_f's form */
         "float4 ps_main(VS_OUTPUT Input) : COLOR0\n"
         "{\n"
         "   return tex2D(s, Input.TexCoord) * 0.5 + tex2D(s2, float2(0.1, 0.1)) * 0.5;\n"
         "}\n";
      bool ok2 = sh2 &&
         al_attach_shader_source(sh2, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
         al_attach_shader_source(sh2, ALLEGRO_PIXEL_SHADER, ps2) && al_build_shader(sh2);
      CHECK(ok2, "two-texture shader builds%s%s", ok2 ? "" : ": ", ok2 ? "" : (sh2 ? al_get_shader_log(sh2) : "none"));
      if (ok2) {
         ALLEGRO_BITMAP *blue = al_create_bitmap(4, 4);
         al_set_target_bitmap(blue);
         al_clear_to_color(al_map_rgb(0, 0, 255));
         al_set_target_backbuffer(d);
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(sh2);
         CHECK(al_set_shader_sampler("other_tex", blue, 1), "al_set_shader_sampler by the sampler_state texture name");
         al_draw_bitmap(src, 10, 10, 0);
         al_use_shader(NULL);
         RGB_CHECK(bb, 11, 11, 128, 0, 128, "two textures mixed");
         al_destroy_bitmap(blue);
      }
      if (sh2) al_destroy_shader(sh2);

      /* textures and samplers numbered apart: sa declared first, sb sampled
       * first - compatibility mode gives sa sampler s0 / texture t1, sb
       * sampler s1 / texture t0 (as water_effect_f's NoiseSampler and s) */
      ALLEGRO_SHADER *sh3 = al_create_shader(ALLEGRO_SHADER_HLSL);
      static const char *ps3 =
         "texture tex_a;\n"
         "sampler2D sa = sampler_state { texture = <tex_a>; };\n"
         "texture tex_b;\n"
         "sampler2D sb = sampler_state { texture = <tex_b>; };\n"
         "float4 ps_main(VS_OUTPUT Input) : COLOR0\n"
         "{\n"
         "   float4 b = tex2D(sb, float2(0.5, 0.5));\n"
         "   float4 a = tex2D(sa, float2(0.5, 0.5));\n"
         "   return float4(a.r, 0, b.b, 1);\n"
         "}\n";
      bool ok3 = sh3 &&
         al_attach_shader_source(sh3, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
         al_attach_shader_source(sh3, ALLEGRO_PIXEL_SHADER, ps3) && al_build_shader(sh3);
      CHECK(ok3, "shader with textures and samplers numbered apart builds");
      if (ok3) {
         ALLEGRO_BITMAP *ra = al_create_bitmap(4, 4), *bb2 = al_create_bitmap(4, 4);
         al_set_target_bitmap(ra);
         al_clear_to_color(al_map_rgb(255, 0, 0));
         al_set_target_bitmap(bb2);
         al_clear_to_color(al_map_rgb(0, 0, 255));
         al_set_target_backbuffer(d);
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(sh3);
         al_set_shader_sampler("tex_a", ra, 0);
         al_set_shader_sampler("tex_b", bb2, 1);
         al_draw_filled_rectangle(10, 10, 20, 20, al_map_rgb(255, 255, 255));
         al_use_shader(NULL);
         RGB_CHECK(bb, 15, 15, 255, 0, 255, "each texture reaches its own sampler (tex_a red, tex_b blue)");
         al_destroy_bitmap(ra);
         al_destroy_bitmap(bb2);
      }
      if (sh3) al_destroy_shader(sh3);
   }
   if (sh) al_destroy_shader(sh);

   /* sampler_state values win over the bitmap's wrap and filter, as the
    * effect's BeginPass set them after Allegro's sampler states (Direct3D 9) */
   {
      static const char *ps_fmt =
         "texture al_tex;\n"
         "sampler2D s = sampler_state { texture = <al_tex>; AddressU = %s; AddressV = Clamp; %s };\n"
         "float4 ps_main(VS_OUTPUT Input) : COLOR0 { return Input.Color * tex2D(s, Input.TexCoord); }\n";
      char ps_wrap[512], ps_clamp[512], ps_point[512];
      snprintf(ps_wrap, sizeof ps_wrap, ps_fmt, "Wrap", "");
      snprintf(ps_clamp, sizeof ps_clamp, ps_fmt, "CLAMP", "");
      snprintf(ps_point, sizeof ps_point, ps_fmt, "Clamp", "MinFilter = POINT; MagFilter = POINT; MipFilter = NONE;");
      const char *srcs[3] = { ps_wrap, ps_clamp, ps_point };
      ALLEGRO_SHADER *shs[3] = { NULL, NULL, NULL };
      bool built = true;
      for (int i = 0; i < 3; i++) {
         shs[i] = al_create_shader(ALLEGRO_SHADER_HLSL);
         built = built && shs[i] &&
            al_attach_shader_source(shs[i], ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
            al_attach_shader_source(shs[i], ALLEGRO_PIXEL_SHADER, srcs[i]) && al_build_shader(shs[i]);
      }
      CHECK(built, "sampler_state test shaders build");
      /* red left half, green right half; clamped and linear by its flags */
      al_set_new_bitmap_wrap(ALLEGRO_BITMAP_WRAP_CLAMP, ALLEGRO_BITMAP_WRAP_CLAMP);
      al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP | ALLEGRO_MIN_LINEAR | ALLEGRO_MAG_LINEAR);
      ALLEGRO_BITMAP *cl = al_create_bitmap(8, 8);
      al_set_new_bitmap_wrap(ALLEGRO_BITMAP_WRAP_REPEAT, ALLEGRO_BITMAP_WRAP_REPEAT);
      ALLEGRO_BITMAP *rp = al_create_bitmap(8, 8);
      al_set_new_bitmap_wrap(ALLEGRO_BITMAP_WRAP_DEFAULT, ALLEGRO_BITMAP_WRAP_DEFAULT);
      al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
      ALLEGRO_BITMAP *both[2] = { cl, rp };
      for (int i = 0; i < 2; i++) {
         al_set_target_bitmap(both[i]);
         al_clear_to_color(al_map_rgb(255, 0, 0));
         al_draw_filled_rectangle(4, 0, 8, 8, al_map_rgb(0, 255, 0));
      }
      al_set_target_backbuffer(d);
      /* 32 pixels wide, texture u 0..16 texels: the right half is past the edge */
      ALLEGRO_VERTEX qv[4];
      memset(qv, 0, sizeof qv);
      const float px4[4] = { 10, 42, 42, 10 }, py4[4] = { 10, 10, 18, 18 }, pu[4] = { 0, 16, 16, 0 }, pv[4] = { 0, 0, 8, 8 };
      for (int i = 0; i < 4; i++) {
         qv[i].x = px4[i]; qv[i].y = py4[i]; qv[i].u = pu[i]; qv[i].v = pv[i];
         qv[i].color = al_map_rgb(255, 255, 255);
      }
      if (built) {
         /* texel 10.25 (screen 30): Wrap -> texel 2 (red), clamp -> the edge (green) */
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(shs[0]);
         al_draw_prim(qv, NULL, cl, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
         al_use_shader(NULL);
         RGB_CHECK(bb, 30, 14, 255, 0, 0, "sampler_state AddressU = Wrap on a clamped bitmap");
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(shs[1]);
         al_draw_prim(qv, NULL, rp, 0, 4, ALLEGRO_PRIM_TRIANGLE_FAN);
         al_use_shader(NULL);
         RGB_CHECK(bb, 30, 14, 0, 255, 0, "sampler_state AddressU = CLAMP on a repeating bitmap");
         /* 8 texels over 64 pixels, linear by the bitmap: next to the colour edge
          * a blend, with MagFilter = POINT pure red */
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_use_shader(shs[2]);
         al_draw_scaled_bitmap(cl, 0, 0, 8, 8, 10, 30, 64, 64, 0);
         al_use_shader(NULL);
         RGB_CHECK(bb, 10 + 30, 40, 255, 0, 0, "sampler_state MagFilter = POINT on a linear bitmap");
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_draw_scaled_bitmap(cl, 0, 0, 8, 8, 10, 30, 64, 64, 0);
         int r_, g_, b_;
         rgb_at(bb, 10 + 30, 40, &r_, &g_, &b_);
         CHECK(g_ > 30, "the same without the shader blends (linear: %d,%d,%d)", r_, g_, b_);
      }
      for (int i = 0; i < 3; i++)
         if (shs[i]) al_destroy_shader(shs[i]);
      al_destroy_bitmap(cl);
      al_destroy_bitmap(rp);
   }

   /* the alpha test (Direct3D 11 has none: a wrapped pixel shader) */
   {
      al_set_target_backbuffer(d);
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ZERO);
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_set_render_state(ALLEGRO_ALPHA_TEST, 1);
      al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_GREATER);
      al_set_render_state(ALLEGRO_ALPHA_TEST_VALUE, 128);
      al_draw_filled_rectangle(10, 10, 20, 20, al_map_rgba(255, 0, 0, 100));
      al_draw_filled_rectangle(30, 10, 40, 20, al_map_rgba(0, 255, 0, 200));
      al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_EQUAL);
      al_draw_filled_rectangle(50, 10, 60, 20, al_map_rgba(0, 0, 255, 128));
      al_draw_filled_rectangle(70, 10, 80, 20, al_map_rgba(0, 0, 255, 129));
      RGB_CHECK(bb, 15, 15, 0, 0, 0, "alpha test GREATER 128: alpha 100 discarded");
      RGB_CHECK(bb, 35, 15, 0, 255, 0, "alpha test GREATER 128: alpha 200 drawn");
      RGB_CHECK(bb, 55, 15, 0, 0, 255, "alpha test EQUAL 128: alpha 128 drawn");
      RGB_CHECK(bb, 75, 15, 0, 0, 0, "alpha test EQUAL 128: alpha 129 discarded");
      /* through a user shader too */
      ALLEGRO_SHADER *ash = al_create_shader(ALLEGRO_SHADER_HLSL);
      bool aok = ash &&
         al_attach_shader_source(ash, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
         al_attach_shader_source(ash, ALLEGRO_PIXEL_SHADER,
            "float k;\nfloat4 ps_main(VS_OUTPUT Input) : COLOR0 { return float4(Input.Color.rgb, Input.Color.a * k); }\n") &&
         al_build_shader(ash);
      CHECK(aok, "alpha test: user shader builds");
      if (aok) {
         al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_GREATER);
         al_use_shader(ash);
         al_set_shader_float("k", 0.25f);
         al_draw_filled_rectangle(10, 30, 20, 40, al_map_rgba(255, 255, 0, 255)); /* 64: discarded */
         al_set_shader_float("k", 1.0f);
         al_draw_filled_rectangle(30, 30, 40, 40, al_map_rgba(255, 255, 0, 255)); /* 255: drawn */
         al_use_shader(NULL);
         RGB_CHECK(bb, 15, 35, 0, 0, 0, "alpha test through a user shader: discarded");
         RGB_CHECK(bb, 35, 35, 255, 255, 0, "alpha test through a user shader: drawn (its uniform kept)");
      }
      if (ash) al_destroy_shader(ash);
      /* a pixel shader returning a struct (flat_range_f's PS_OUTPUT) */
      ALLEGRO_SHADER *ssh = al_create_shader(ALLEGRO_SHADER_HLSL);
      bool sok = ssh &&
         al_attach_shader_source(ssh, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
         al_attach_shader_source(ssh, ALLEGRO_PIXEL_SHADER,
            "struct PS_OUTPUT { float4 Color : COLOR0; };\n"
            "PS_OUTPUT ps_main(VS_OUTPUT Input) { PS_OUTPUT o; o.Color = Input.Color; return o; }\n") &&
         al_build_shader(ssh);
      CHECK(sok, "alpha test: struct-returning shader builds");
      if (sok) {
         al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_GREATER);
         al_use_shader(ssh);
         al_draw_filled_rectangle(50, 30, 60, 40, al_map_rgba(0, 255, 255, 50));
         al_draw_filled_rectangle(70, 30, 80, 40, al_map_rgba(0, 255, 255, 250));
         al_use_shader(NULL);
         RGB_CHECK(bb, 55, 35, 0, 0, 0, "alpha test through a PS_OUTPUT shader: discarded");
         RGB_CHECK(bb, 75, 35, 0, 255, 255, "alpha test through a PS_OUTPUT shader: drawn");
      }
      if (ssh) al_destroy_shader(ssh);
      al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_ALWAYS);
      al_draw_filled_rectangle(10, 50, 20, 60, al_map_rgba(255, 0, 0, 10));
      RGB_CHECK(bb, 15, 55, 255, 0, 0, "alpha test ALWAYS: drawn");
      al_set_render_state(ALLEGRO_ALPHA_TEST, 0);
      al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_GREATER);
      al_draw_filled_rectangle(30, 50, 40, 60, al_map_rgba(0, 255, 0, 10));
      RGB_CHECK(bb, 35, 55, 0, 255, 0, "alpha test off: drawn");
      al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_ALWAYS);
      al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_INVERSE_ALPHA);
   }

   /* mipmaps: a 1-pixel checkerboard shrunk to 1/16 is grey */
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP | ALLEGRO_MIPMAP | ALLEGRO_MIN_LINEAR | ALLEGRO_MAG_LINEAR);
   ALLEGRO_BITMAP *chk = al_create_bitmap(64, 64);
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
   lr = al_lock_bitmap(chk, ALLEGRO_PIXEL_FORMAT_ARGB_8888, ALLEGRO_LOCK_WRITEONLY);
   if (lr) {
      for (int y = 0; y < 64; y++)
         for (int x = 0; x < 64; x++)
            *(uint32_t *)((char *)lr->data + y * lr->pitch + x * 4) = ((x + y) & 1) ? 0xFFFFFFFF : 0xFF000000;
      al_unlock_bitmap(chk);
   }
   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_draw_scaled_bitmap(chk, 0, 0, 64, 64, 10, 10, 4, 4, 0);
   int r_, g_, b_;
   rgb_at(bb, 11, 11, &r_, &g_, &b_);
   CHECK(r_ > 90 && r_ < 165, "mipmapped bitmap shrunk 16x: grey %d (white or black without mipmaps)", r_);
   al_destroy_bitmap(chk);

   /* depth buffer of a bitmap */
   al_set_new_bitmap_depth(16);
   ALLEGRO_BITMAP *db = al_create_bitmap(32, 32);
   al_set_new_bitmap_depth(0);
   al_set_target_bitmap(db);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_clear_depth_buffer(1);
   al_set_render_state(ALLEGRO_DEPTH_TEST, 1);
   ALLEGRO_VERTEX tri[3];
   memset(tri, 0, sizeof tri);
   tri[0].x = 0; tri[0].y = 0; tri[1].x = 32; tri[1].y = 0; tri[2].x = 0; tri[2].y = 64;
   for (int i = 0; i < 3; i++) { tri[i].z = 0.0f; tri[i].color = al_map_rgb(255, 0, 0); }
   al_draw_prim(tri, NULL, NULL, 0, 3, ALLEGRO_PRIM_TRIANGLE_LIST);
   for (int i = 0; i < 3; i++) { tri[i].z = 0.5f; tri[i].color = al_map_rgb(0, 255, 0); }
   al_draw_prim(tri, NULL, NULL, 0, 3, ALLEGRO_PRIM_TRIANGLE_LIST);
   al_set_render_state(ALLEGRO_DEPTH_TEST, 0);
   RGB_CHECK(db, 4, 4, 255, 0, 0, "bitmap depth buffer keeps the nearer triangle");
   al_destroy_bitmap(db);

   /* resize */
   al_set_target_backbuffer(d);
   bool rs = al_resize_display(d, 400, 240);
   CHECK(rs && al_get_display_width(d) == 400 && al_get_display_height(d) == 240,
      "al_resize_display to 400x240 (%dx%d)", al_get_display_width(d), al_get_display_height(d));
   bb = al_get_backbuffer(d);
   al_set_target_backbuffer(d);
   al_clear_to_color(al_map_rgb(0, 0, 0));
   al_draw_filled_rectangle(380, 220, 400, 240, al_map_rgb(200, 100, 50));
   RGB_CHECK(bb, 390, 230, 200, 100, 50, "drawing in the resized backbuffer");
   al_flip_display();
   al_clear_to_color(al_map_rgb(0, 50, 0));
   RGB_CHECK(bb, 390, 230, 0, 50, 0, "drawing after a flip (the flip model unbinds the back buffer)");
   al_resize_display(d, 320, 200);

   al_destroy_bitmap(tsub);
   al_destroy_bitmap(tgt);
   al_destroy_bitmap(lk);
   al_destroy_bitmap(sub);
   al_destroy_bitmap(src);
   al_set_target_backbuffer(d);
}


/* ICBM_SELFTEST_SHADERS=<list file>: the game's HLSL shaders built on a
 * Direct3D 11 display, the driver's own way (D3D9 dialect, VPOS, the
 * alpha test's variant forced by a draw). Each line: pixel file TAB vertex
 * file TAB defines ("\n" for newlines, may be empty) - tools/check_shaders_d3d11.py
 * writes it. */
static std::string read_file(const char *path)
{
   std::string s;
   FILE *f = fopen(path, "rb");
   char buf[4096];
   size_t n;
   if (!f)
      return s;
   while ((n = fread(buf, 1, sizeof buf, f)) > 0)
      s.append(buf, n);
   fclose(f);
   return s;
}

static void test_shader_list(const char *list)
{
   printf("[the game's shaders on Direct3D 11: %s]\n", list);
   al_set_new_display_d3d11(true);
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED);
   ALLEGRO_DISPLAY *d = al_create_display(320, 200);
   al_set_new_display_d3d11(false);
   CHECK(d && al_get_display_d3d11(d), "Direct3D 11 display");
   if (!d) return;
   std::string all = read_file(list);
   size_t pos = 0;
   while (pos < all.size()) {
      size_t nl = all.find('\n', pos);
      std::string line = all.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
      pos = nl == std::string::npos ? all.size() : nl + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty() || line[0] == '#') continue;
      size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
      if (t2 == std::string::npos) continue;
      std::string pf = line.substr(0, t1), vf = line.substr(t1 + 1, t2 - t1 - 1), defs = line.substr(t2 + 1), defines;
      for (size_t k = 0; k < defs.size(); k++) {
         if (defs[k] == '\\' && k + 1 < defs.size() && defs[k + 1] == 'n') { defines += '\n'; k++; }
         else defines += defs[k];
      }
      std::string ps = defines + read_file(pf.c_str()), vs = defines + read_file(vf.c_str());
      const char *pn = strrchr(pf.c_str(), '\\') ? strrchr(pf.c_str(), '\\') + 1 : pf.c_str();
      const char *vn = strrchr(vf.c_str(), '\\') ? strrchr(vf.c_str(), '\\') + 1 : vf.c_str();
      ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_HLSL);
      bool ok = sh && al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, vs.c_str()) &&
         al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER, ps.c_str()) && al_build_shader(sh);
      CHECK(ok, "%s + %s%s%s%s", vn, pn, defines.empty() ? "" : " (defines)", ok ? "" : ": ", ok ? "" : (sh ? al_get_shader_log(sh) : ""));
      if (ok) {
         /* a draw with the alpha test on makes its variant; a failed compile leaves a log */
         ALLEGRO_VERTEX v[3];
         memset(v, 0, sizeof v);
         v[1].x = 10; v[2].y = 10;
         for (int i = 0; i < 3; i++) v[i].color = al_map_rgb(255, 255, 255);
         al_set_target_backbuffer(d);
         al_use_shader(sh);
         al_set_render_state(ALLEGRO_ALPHA_TEST, 1);
         al_set_render_state(ALLEGRO_ALPHA_FUNCTION, ALLEGRO_RENDER_GREATER);
         al_draw_prim(v, NULL, NULL, 0, 3, ALLEGRO_PRIM_TRIANGLE_LIST);
         al_set_render_state(ALLEGRO_ALPHA_TEST, 0);
         al_use_shader(NULL);
         const char *log = al_get_shader_log(sh);
         CHECK(!log || !log[0], "   its alpha test variant%s%s", log && log[0] ? ": " : "", log && log[0] ? log : "");
      }
      if (sh) al_destroy_shader(sh);
   }
   al_destroy_display(d);
}


/* ICBM_SELFTEST_BENCH=<seconds>: frames a second of one scene on Direct3D
 * 9Ex, Direct3D 11 and OpenGL (vsync off, 1280x720): 20000 held sprites
 * from one atlas, 2000 lines, 200 filled circles, 50 lines of text. */
static void bench_api(int api_flag, bool d3d11, const char *api, const char *ttf, double seconds)
{
   al_set_new_display_d3d11(d3d11);
   al_set_new_display_flags(api_flag | ALLEGRO_WINDOWED);
   al_set_new_display_option(ALLEGRO_VSYNC, 2, ALLEGRO_REQUIRE);
   al_set_new_display_option(ALLEGRO_DEPTH_SIZE, 0, ALLEGRO_DONTCARE);
   size_t mem0 = private_bytes();
   /* ICBM_SELFTEST_BENCH_HDR=1: scRGB HDR displays (Direct3D only) */
   if (getenv("ICBM_SELFTEST_BENCH_HDR"))
      al_set_new_display_hdr(ALLEGRO_HDR_SCRGB);
   ALLEGRO_DISPLAY *d = al_create_display(1280, 720);
   al_set_new_display_hdr(ALLEGRO_HDR_OFF);
   al_set_new_display_d3d11(false);
   if (!d) { printf("  %-14s no display\n", api); return; }
   if (d3d11 && !al_get_display_d3d11(d))
      printf("  %-14s (fell back to Direct3D 9)\n", api);
   if (getenv("ICBM_SELFTEST_BENCH_HDR"))
      printf("  %-14s HDR mode %d\n", api, al_get_display_hdr(d));
   ALLEGRO_BITMAP *atlas = al_create_bitmap(256, 256);
   al_set_target_bitmap(atlas);
   for (int i = 0; i < 64; i++)
      al_draw_filled_rectangle((float)((i % 8) * 32), (float)((i / 8) * 32), (float)((i % 8) * 32 + 32), (float)((i / 8) * 32 + 32),
         al_map_rgba(i * 4, 255 - i * 4, (i * 37) & 255, 200));
   ALLEGRO_BITMAP *spr[64];
   for (int i = 0; i < 64; i++)
      spr[i] = al_create_sub_bitmap(atlas, (i % 8) * 32, (i / 8) * 32, 32, 32);
   ALLEGRO_FONT *font = al_load_ttf_font(ttf, 16, 0);
   al_set_target_backbuffer(d);
   int frames = 0;
   double t0 = al_get_time(), worst = 0, last = t0;
   while (al_get_time() - t0 < seconds) {
      al_clear_to_color(al_map_rgb(20, 20, 40));
      al_hold_bitmap_drawing(true);
      for (int i = 0; i < 20000; i++)
         al_draw_bitmap(spr[i & 63], (float)((i * 37 + frames) % 1248), (float)((i * 91) % 688), 0);
      al_hold_bitmap_drawing(false);
      for (int i = 0; i < 2000; i++)
         al_draw_line((float)(i % 1280), 0, (float)((i * 7 + frames) % 1280), 720, al_map_rgba(255, 255, 255, 80), 1);
      for (int i = 0; i < 200; i++)
         al_draw_filled_circle((float)((i * 61) % 1280), (float)((i * 29) % 720), 12, al_map_rgba(255, 0, 0, 128));
      if (font)
         for (int i = 0; i < 50; i++)
            al_draw_textf(font, al_map_rgb(255, 255, 0), 10, (float)(i * 14), 0, "Frame %d line %d of the benchmark text", frames, i);
      al_flip_display();
      frames++;
      double now = al_get_time();
      if (frames > 1 && now - last > worst) worst = now - last;
      last = now;
   }
   double el = al_get_time() - t0;
   printf("  %-14s %7.1f fps  (%d frames, slowest %.1f ms, private memory %.0f MB, +%.0f MB for the display)\n",
      api, frames / el, frames, worst * 1000.0, (double)private_bytes() / 1048576.0,
      ((double)private_bytes() - (double)mem0) / 1048576.0);
   if (font) al_destroy_font(font);
   for (int i = 0; i < 64; i++) al_destroy_bitmap(spr[i]);
   al_destroy_bitmap(atlas);
   al_destroy_display(d);
}

/* A removed Direct3D 11 device (ICBM_SELFTEST_D3D11_REMOVAL=<seconds>): draws
 * and flips until the device is removed from outside within that time (the
 * GPU driver restarted: pnputil /restart-device, or dxcap -forcetdr), then
 * checks what the program sees and does: the lost event, reads, writes and
 * draws that do not fail or crash, the display destroyed and a new one made
 * that draws. */
static void test_d3d11_removal(double wait)
{
   printf("\n===== Direct3D 11 device removal (waiting up to %.0f s) =====\n", wait);
   al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED);
   al_set_new_display_d3d11(true);
   ALLEGRO_DISPLAY *d = al_create_display(320, 200);
   al_set_new_display_d3d11(false);
   CHECK(d && al_get_display_d3d11(d), "Direct3D 11 display");
   if (!d || !al_get_display_d3d11(d))
      return;
   ALLEGRO_EVENT_QUEUE *q = al_create_event_queue();
   al_register_event_source(q, al_get_display_event_source(d));
   al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
   ALLEGRO_BITMAP *vb = al_create_bitmap(64, 64);
   ALLEGRO_VERTEX_BUFFER *buf = al_create_vertex_buffer(NULL, NULL, 3000, ALLEGRO_PRIM_BUFFER_DYNAMIC);
   CHECK(vb && buf, "video bitmap and dynamic vertex buffer");

   double start = al_get_time(), removed_at = 0;
   int frames = 0;
   bool lost_event = false;
   printf("       drawing; restart the GPU driver now\n");
   while (al_get_time() - start < wait) {
      al_set_target_bitmap(vb);
      al_clear_to_color(al_map_rgb(frames & 255, 40, 80));
      al_set_target_backbuffer(d);
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_draw_bitmap(vb, 10, 10, 0);
      if (buf) {
         ALLEGRO_VERTEX *v = (ALLEGRO_VERTEX *)al_lock_vertex_buffer(buf, 0, 3000, ALLEGRO_LOCK_WRITEONLY);
         if (v) {
            for (int i = 0; i < 3000; i++) {
               v[i].x = 100 + (i % 3) * 20; v[i].y = 100 + (i % 3 == 2) * 20; v[i].z = 0;
               v[i].u = v[i].v = 0; v[i].color = al_map_rgb(255, 255, 255);
            }
            al_unlock_vertex_buffer(buf);
         }
         al_draw_vertex_buffer(buf, NULL, 0, 3, ALLEGRO_PRIM_TRIANGLE_LIST);
      }
      al_flip_display();
      frames++;
      ALLEGRO_EVENT ev;
      while (al_get_next_event(q, &ev))
         if (ev.type == ALLEGRO_EVENT_DISPLAY_LOST)
            lost_event = true;
      if (al_is_d3d_device_lost(d)) {
         removed_at = al_get_time();
         break;
      }
   }
   CHECK(removed_at > 0, "device removed after %.1f s (%d frames)", removed_at > 0 ? removed_at - start : 0.0, frames);
   if (removed_at > 0) {
      /* go on as a program would until it acts: none of this may crash */
      for (int k = 0; k < 30; k++) {
         al_set_target_backbuffer(d);
         al_clear_to_color(al_map_rgb(0, 0, 0));
         al_draw_bitmap(vb, 10, 10, 0);
         al_flip_display();
         ALLEGRO_EVENT ev;
         while (al_get_next_event(q, &ev))
            if (ev.type == ALLEGRO_EVENT_DISPLAY_LOST)
               lost_event = true;
      }
      CHECK(lost_event, "ALLEGRO_EVENT_DISPLAY_LOST sent");
      CHECK(al_is_d3d_device_lost(d), "al_is_d3d_device_lost stays true");
      ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap(vb, ALLEGRO_PIXEL_FORMAT_ANY, ALLEGRO_LOCK_READONLY);
      CHECK(lr != NULL, "reading lock of a video bitmap does not fail");
      if (lr) al_unlock_bitmap(vb);
      lr = al_lock_bitmap(vb, ALLEGRO_PIXEL_FORMAT_ANY, ALLEGRO_LOCK_WRITEONLY);
      CHECK(lr != NULL, "write-only lock of a video bitmap does not fail");
      if (lr) al_unlock_bitmap(vb);
      void *p = buf ? al_lock_vertex_buffer(buf, 0, 3000, ALLEGRO_LOCK_WRITEONLY) : NULL;
      CHECK(p != NULL, "whole write-only lock of the dynamic vertex buffer does not fail");
      if (p) al_unlock_vertex_buffer(buf);
      ALLEGRO_BITMAP *nb = al_create_bitmap(32, 32);
      printf("       a new video bitmap: %s\n", nb ? "made" : "NULL");
      if (nb) al_destroy_bitmap(nb);
      /* ICBM stops on a failed shader build: on a removed device it builds
       * without GPU objects and draws nothing */
      ALLEGRO_SHADER *sh = al_create_shader(ALLEGRO_SHADER_HLSL);
      bool built = sh &&
         al_attach_shader_source(sh, ALLEGRO_VERTEX_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER)) &&
         al_attach_shader_source(sh, ALLEGRO_PIXEL_SHADER, al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_PIXEL_SHADER)) &&
         al_build_shader(sh);
      CHECK(built, "a shader builds on the removed device%s", built ? "" : sh ? al_get_shader_log(sh) : "");
      if (built) {
         al_set_target_backbuffer(d);
         CHECK(al_use_shader(sh), "and can be used");
         al_draw_bitmap(vb, 10, 10, 0);
         al_set_shader_float("al_dummy", 1.0f);
         al_flip_display();
         al_use_shader(NULL);
      }
      if (sh) al_destroy_shader(sh);
   }
   if (buf) al_destroy_vertex_buffer(buf);
   if (vb) al_destroy_bitmap(vb);
   al_destroy_event_queue(q);
   al_destroy_display(d);
   CHECK(true, "the display destroyed");

   /* a new display, as the program makes it: the GPU may still be restarting */
   ALLEGRO_DISPLAY *d2 = NULL;
   double t0 = al_get_time();
   while (al_get_time() - t0 < 20) {
      al_set_new_display_flags(ALLEGRO_DIRECT3D | ALLEGRO_WINDOWED);
      al_set_new_display_d3d11(true);
      d2 = al_create_display(320, 200);
      al_set_new_display_d3d11(false);
      if (d2 && al_get_display_d3d11(d2) && !al_is_d3d_device_lost(d2))
         break;
      if (d2) al_destroy_display(d2);
      d2 = NULL;
      al_rest(1.0);
   }
   CHECK(d2 != NULL, "a new Direct3D 11 display after %.1f s", al_get_time() - t0);
   if (d2) {
      al_set_target_backbuffer(d2);
      al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);
      ALLEGRO_BITMAP *b = al_create_bitmap(32, 32);
      al_set_target_bitmap(b);
      al_clear_to_color(al_map_rgb(30, 160, 220));
      al_set_target_backbuffer(d2);
      al_clear_to_color(al_map_rgb(0, 0, 0));
      al_draw_bitmap(b, 0, 0, 0);
      unsigned char r, g, bl;
      al_unmap_rgb(al_get_pixel(al_get_backbuffer(d2), 16, 16), &r, &g, &bl);
      CHECK(r == 30 && g == 160 && bl == 220, "it draws: (%d,%d,%d) expected (30,160,220)", r, g, bl);
      al_flip_display();
      al_destroy_bitmap(b);
      al_destroy_display(d2);
   }
}


static void run_display_tests(int api_flag, const char *api, const char *ttf, bool d3d9ex = false, bool d3d11 = false)
{
   bool is_opengl = api_flag == ALLEGRO_OPENGL;
   if (!is_opengl)
      al_set_new_display_d3d9ex(d3d9ex);
   al_set_new_display_d3d11(d3d11);
   printf("\n===== %s display =====\n", api);
   al_set_new_display_flags(api_flag | ALLEGRO_WINDOWED);
   al_set_new_display_option(ALLEGRO_DEPTH_SIZE, 16, ALLEGRO_SUGGEST);
   ALLEGRO_DISPLAY *d = al_create_display(320, 200);
   al_set_new_display_d3d11(false);
   CHECK(d != NULL, "%s display created", api);
   if (!d) return;
   CHECK(((al_get_display_flags(d) & ALLEGRO_OPENGL) != 0) == is_opengl, "display really uses %s", api);
   if (is_opengl)
      printf("       OpenGL version 0x%08x\n", al_get_opengl_version());

   char what[64];
   snprintf(what, sizeof what, "video bitmap (%s)", api);
   test_blend(ALLEGRO_VIDEO_BITMAP, what);
   test_ts_buffers(is_opengl);
   test_font(ttf);
   test_shader(is_opengl);
   test_std_z();
   test_indexed_range();
   if (is_opengl)
      test_gl_user_attr_off();
   else {
      if (d3d11) {
         test_d3d11();
      }
      else {
         test_d3d_backup_skip();
         test_d3d_lean(d3d9ex);
      }
   }
   test_idle_cpu();
   al_destroy_display(d);
}

int main(int argc, char **argv)
{
   setvbuf(stdout, NULL, _IONBF, 0);
   if (argc < 3) { printf("usage: %s <png dir> <ttf>\n", argv[0]); return 2; }
   al_init(); al_init_image_addon(); al_init_font_addon(); al_init_ttf_addon(); al_init_primitives_addon();

   SEND_REPEAT_EVENTS = true; GlyphAlignCenter = false; /* symbols exist */

   if (getenv("ICBM_SELFTEST_BENCH")) {
      double secs = atof(getenv("ICBM_SELFTEST_BENCH"));
      if (secs <= 0) secs = 10;
      printf("benchmark, %.0f s each (vsync off, 1280x720)\n", secs);
      /* ICBM_SELFTEST_BENCH_API=d3d9ex|d3d11|opengl: that one only (memory from process start) */
      const char *only = getenv("ICBM_SELFTEST_BENCH_API");
      if (!only || !strcmp(only, "d3d9ex")) bench_api(ALLEGRO_DIRECT3D, false, "Direct3D 9Ex", argv[2], secs);
      if (!only || !strcmp(only, "d3d11")) bench_api(ALLEGRO_DIRECT3D, true, "Direct3D 11", argv[2], secs);
      if (!only || !strcmp(only, "opengl")) bench_api(ALLEGRO_OPENGL, false, "OpenGL", argv[2], secs);
      return 0;
   }
   if (getenv("ICBM_SELFTEST_SHADERS")) {
      test_shader_list(getenv("ICBM_SELFTEST_SHADERS"));
      printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
      return failures ? 1 : 0;
   }
   if (getenv("ICBM_SELFTEST_D3D11_REMOVAL")) {
      double wait = atof(getenv("ICBM_SELFTEST_D3D11_REMOVAL"));
      test_d3d11_removal(wait > 0 ? wait : 60);
      printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
      return failures ? 1 : 0;
   }
   if (getenv("ICBM_SELFTEST_D3D11_HDR_ONLY")) {
      test_d3d11_hdr();
      printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
      return failures ? 1 : 0;
   }
   if (getenv("ICBM_SELFTEST_D3D11_ONLY")) {
      run_display_tests(ALLEGRO_DIRECT3D, "Direct3D 11", argv[2], true, true);
      test_d3d11_hdr();
      printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
      return failures ? 1 : 0;
   }
   if (getenv("ICBM_SELFTEST_HDR_ONLY")) {
      test_hdr();
      printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
      return failures ? 1 : 0;
   }

   test_png(argv[1], "plain.png");
   test_png(argv[1], "interlaced.png");
   test_loaders(argv[1]);
   test_blend(ALLEGRO_MEMORY_BITMAP, "memory bitmap (software blender)");
   test_monitors();

   run_display_tests(ALLEGRO_DIRECT3D, "Direct3D (plain 9: al_set_new_display_d3d9ex(false))", argv[2], false);
   run_display_tests(ALLEGRO_OPENGL, "OpenGL", argv[2]);
   test_gl_destroy_waits();
   run_display_tests(ALLEGRO_DIRECT3D, "Direct3D 9Ex (the default)", argv[2], true); /* from here on the process is on 9Ex */
   test_hdr();
   run_display_tests(ALLEGRO_DIRECT3D, "Direct3D 11", argv[2], true, true);
   test_d3d11_hdr();

   printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
   return failures ? 1 : 0;
}
