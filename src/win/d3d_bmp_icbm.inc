/*
 *    ICBM extension, included by src/win/d3d_bmp.cpp: lean bitmaps.
 *
 *    Upstream keeps two copies of every video bitmap in RAM besides its
 *    texture: bitmap->memory (al_malloc, w x h) and the system texture
 *    (D3DPOOL_SYSTEMMEM), which every lock goes through and from which the
 *    textures of a lost device are filled again. A game with many big
 *    textures pays their size three times (ICBM: ~3 GB).
 *
 *    A lean bitmap keeps neither copy. Lean: an uncompressed bitmap on a
 *    Direct3D 9Ex device (nothing is lost: default-pool textures survive a
 *    reset, d3d_hdr_icbm.inc), or with ALLEGRO_NO_PRESERVE_TEXTURE on any
 *    device (never filled again after a loss anyway). Decided when the
 *    bitmap is made (ALLEGRO_BITMAP_EXTRA_D3D.icbm_lean).
 *    - bitmap->memory stays NULL;
 *    - its texture is cleared when made (upstream uploaded its zeroed system
 *      texture);
 *    - a lock makes the system texture ("staging"), reading the texture into
 *      it first unless the lock writes all of it (a new staging texture is
 *      dirty as a whole: the upload at the unlock copies all of it); the
 *      unlock uploads it as upstream and lets it go after the bitmap's first
 *      lock. From the second lock on the bitmap keeps it, as upstream: a
 *      bitmap locked again and again (glyph sheets, atlases updated every
 *      frame) pays no allocation and read-back each time.
 *    - the flip backs nothing up (d3d_backup_dirty_bitmap);
 *    - on 9Ex a reset releases and refills no texture;
 *    - an exclusive-fullscreen resize, which makes the device again, leaves
 *      its texture cleared.
 */

static bool _al_d3d_sync_bitmap(ALLEGRO_BITMAP *dest);

extern "C" bool _al_d3d_icbm_lean(int format, int flags)
{
   if (flags & ALLEGRO_MEMORY_BITMAP)
      return false;
   if (_al_pixel_format_is_compressed(format))
      return false;
   if (!_al_d3d_render_to_texture_supported())
      return false;
   return _al_d3d_icbm_is_9ex() || (flags & ALLEGRO_NO_PRESERVE_TEXTURE);
}

/* The staging (system) texture of a lean bitmap, made if it has none. */
static bool icbm_make_staging(ALLEGRO_BITMAP_EXTRA_D3D *extra)
{
   if (extra->system_texture)
      return true;
   if (extra->display->device->CreateTexture(extra->texture_w, extra->texture_h, 1, 0,
         (D3DFORMAT)_al_pixel_format_to_d3d(extra->system_format), D3DPOOL_SYSTEMMEM,
         &extra->system_texture, NULL) != D3D_OK) {
      extra->system_texture = NULL;
      ALLEGRO_ERROR("icbm_make_staging: CreateTexture failed.\n");
      return false;
   }
   return true;
}

static void icbm_drop_staging(ALLEGRO_BITMAP_EXTRA_D3D *extra)
{
   if (extra->system_texture) {
      extra->system_texture->Release();
      extra->system_texture = NULL;
   }
}

/* A new lean texture: cleared, as upstream's upload of a zeroed system
 * texture left it.
 */
static void icbm_clear_texture(ALLEGRO_BITMAP *bitmap, ALLEGRO_BITMAP_EXTRA_D3D *extra)
{
   LPDIRECT3DSURFACE9 surface = NULL;

   if (!extra->video_texture)
      return;
   if (extra->video_texture->GetSurfaceLevel(0, &surface) == D3D_OK) {
      if (extra->display->device->ColorFill(surface, NULL, D3DCOLOR_ARGB(0, 0, 0, 0)) != D3D_OK)
         ALLEGRO_WARN("icbm_clear_texture: ColorFill failed.\n");
      surface->Release();
   }
   if (al_get_bitmap_flags(bitmap) & ALLEGRO_MIPMAP)
      extra->video_texture->GenerateMipSubLevels();
}

/* Before a lock of a lean bitmap: its staging texture, filled from the
 * texture if the lock keeps any of it (a read is filled by the caller).
 * Counts the lock for every bitmap.
 */
static bool icbm_lock_prepare(ALLEGRO_BITMAP *bitmap, int x, int y, int w, int h, int flags)
{
   ALLEGRO_BITMAP_EXTRA_D3D *extra = get_extra(bitmap);
   bool fresh;

   extra->icbm_locks++;
   if (!extra->icbm_lean)
      return true;
   fresh = !extra->system_texture;
   if (!icbm_make_staging(extra))
      return false;
   if (fresh && (flags & ALLEGRO_LOCK_WRITEONLY) &&
         !(x == 0 && y == 0 && w == (int)extra->texture_w && h == (int)extra->texture_h))
      return _al_d3d_sync_bitmap(bitmap);
   return true;
}

/* After an unlock (uploaded): a lean bitmap lets its staging texture go
 * after its first lock.
 */
static void icbm_after_unlock(ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D *extra = get_extra(bitmap);

   if (extra->icbm_lean && extra->icbm_locks <= 1)
      icbm_drop_staging(extra);
}

/* _al_d3d_recreate_bitmap_textures for a lean bitmap: a new cleared texture,
 * no staging (there is no memory copy to fill it from).
 */
static bool icbm_recreate_lean(ALLEGRO_DISPLAY_D3D *disp, ALLEGRO_BITMAP *bitmap)
{
   ALLEGRO_BITMAP_EXTRA_D3D *extra = get_extra(bitmap);

   icbm_drop_staging(extra);
   extra->icbm_locks = 0;
   if (!d3d_create_textures(disp, extra->texture_w, extra->texture_h, al_get_bitmap_flags(bitmap),
         &extra->video_texture, NULL, al_get_bitmap_format(bitmap), extra->system_format))
      return false;
   icbm_clear_texture(bitmap, extra);
   return true;
}
