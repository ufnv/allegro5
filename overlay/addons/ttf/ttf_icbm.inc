/*
 *    ICBM extension, included near the top of addons/ttf/ttf.c.
 *
 *    - Wider glyph border (BORDER_SIZE pixels on each side instead of 2), so
 *      glyphs stay clean when the text is scaled/rotated with linear filtering.
 *    - StoreTUTVForGlyph: instead of drawing, hand every glyph to the
 *      application's DrawGlyphCallback (ICBM batches glyphs with a shader).
 *    - GlyphAlignCenter: center each glyph on the pen position.
 */


/* Border around every glyph in the glyph cache, per side. */
#define BORDER_SIZE 4


/* Set by the application (declared extern "C" in ICBM's graph/FONT.H). */
bool StoreTUTVForGlyph = false;
bool GlyphAlignCenter = false;


/* Implemented by the application when it uses StoreTUTVForGlyph.
 * A no-op default is provided so that programs which do not define it
 * (e.g. the Allegro examples) still link.
 */
void DrawGlyphCallback(ALLEGRO_BITMAP *Map, float glyph_x, float glyph_y,
   float glyph_width, float glyph_height, float x_offset, float y_offset);

#if defined(_MSC_VER)
   void _al_icbm_default_draw_glyph_callback(ALLEGRO_BITMAP *Map,
      float glyph_x, float glyph_y, float glyph_width, float glyph_height,
      float x_offset, float y_offset)
   {
      (void)Map; (void)glyph_x; (void)glyph_y; (void)glyph_width;
      (void)glyph_height; (void)x_offset; (void)y_offset;
   }
   #if defined(_M_IX86)
      #pragma comment(linker, "/alternatename:_DrawGlyphCallback=__al_icbm_default_draw_glyph_callback")
   #else
      #pragma comment(linker, "/alternatename:DrawGlyphCallback=_al_icbm_default_draw_glyph_callback")
   #endif
#elif defined(__GNUC__) || defined(__clang__)
   __attribute__((weak)) void DrawGlyphCallback(ALLEGRO_BITMAP *Map,
      float glyph_x, float glyph_y, float glyph_width, float glyph_height,
      float x_offset, float y_offset)
   {
      (void)Map; (void)glyph_x; (void)glyph_y; (void)glyph_width;
      (void)glyph_height; (void)x_offset; (void)y_offset;
   }
#endif


/* Replaces the al_draw_tinted_bitmap_region call in render_glyph.
 * Includes BORDER_SIZE/2 pixels of the border, which improves results when
 * rotating and scaling.
 */
static void icbm_draw_glyph(ALLEGRO_FONT const *f, ALLEGRO_COLOR color,
   ALLEGRO_GLYPH const *glyph, float xpos, float ypos)
{
   const float half = BORDER_SIZE / 2;
   float dx = glyph->offset_x + glyph->kerning - half;
   float dy = glyph->offset_y - half;

   if (GlyphAlignCenter) {
      dx -= glyph->w / 2;
      dy -= f->height / 2;
   }

   if (StoreTUTVForGlyph) {
      DrawGlyphCallback(glyph->bitmap, glyph->x - half, glyph->y - half,
         glyph->w + BORDER_SIZE, glyph->h + BORDER_SIZE, dx, dy);
   }
   else {
      al_draw_tinted_bitmap_region(glyph->bitmap, color,
         glyph->x - half, glyph->y - half,
         glyph->w + BORDER_SIZE, glyph->h + BORDER_SIZE,
         xpos + dx, ypos + dy, 0);
   }
}

/* ---- Glyphs the application draws itself (al_set_ttf_custom_glyph) ----
 *
 * A registered code point gets a glyph index past the font's own ones in every
 * scalable font. FreeType's calls below are wrapped for the rest of ttf.c: the
 * look-up gives that index, the load puts the application's picture into the
 * face's glyph slot, as if FreeType had rendered it. Everything after that
 * (pages, border, measuring, drawing) is ttf.c's own code.
 */

#define ICBM_MAX_CUSTOM_GLYPHS 8

static struct {
   int32_t codepoint;
   ALLEGRO_TTF_CUSTOM_GLYPH_FUNC func;
} icbm_custom_glyphs[ICBM_MAX_CUSTOM_GLYPHS];

static int icbm_custom_glyph_count = 0;


/* Function: al_set_ttf_custom_glyph
 */
bool al_set_ttf_custom_glyph(int32_t codepoint, ALLEGRO_TTF_CUSTOM_GLYPH_FUNC func)
{
   int i;

   for (i = 0; i < icbm_custom_glyph_count; i++) {
      if (icbm_custom_glyphs[i].codepoint == codepoint)
         break;
   }

   if (i == ICBM_MAX_CUSTOM_GLYPHS) {
      ALLEGRO_ERROR("Too many custom glyphs.\n");
      return false;
   }

   icbm_custom_glyphs[i].codepoint = codepoint;
   icbm_custom_glyphs[i].func = func;

   if (i == icbm_custom_glyph_count)
      icbm_custom_glyph_count++;

   return true;
}


static bool icbm_is_custom_index(FT_Face face, int ft_index)
{
   return ft_index >= (int)face->num_glyphs && ft_index < (int)face->num_glyphs + icbm_custom_glyph_count;
}


static FT_UInt icbm_get_char_index(FT_Face face, FT_ULong ch)
{
   int i;

   for (i = 0; i < icbm_custom_glyph_count; i++) {
      if ((FT_ULong)icbm_custom_glyphs[i].codepoint == ch && icbm_custom_glyphs[i].func && FT_IS_SCALABLE(face))
         return (FT_UInt)(face->num_glyphs + i);
   }

   return FT_Get_Char_Index(face, ch);
}


static FT_Error icbm_get_kerning(FT_Face face, FT_UInt left, FT_UInt right, FT_UInt mode, FT_Vector *delta)
{
   delta->x = 0;
   delta->y = 0;

   if (icbm_is_custom_index(face, (int)left) || icbm_is_custom_index(face, (int)right))
      return 0;

   return FT_Get_Kerning(face, left, right, mode, delta);
}


static void icbm_free_custom_picture(void *object)
{
   FT_Face face = object;
   al_free(face->generic.data);
   face->generic.data = NULL;
}


static FT_Error icbm_load_glyph(FT_Face face, FT_UInt ft_index, FT_Int32 flags)
{
   ALLEGRO_TTF_CUSTOM_GLYPH g;
   ALLEGRO_TTF_CUSTOM_GLYPH_FUNC func;
   FT_GlyphSlot slot;
   FT_Error e;
   unsigned char *picture;
   bool mono = (flags & FT_LOAD_TARGET_MONO) == FT_LOAD_TARGET_MONO;
   int i, x, y, pitch;

   if (!icbm_is_custom_index(face, (int)ft_index))
      return FT_Load_Glyph(face, ft_index, flags);

   i = (int)ft_index - (int)face->num_glyphs;
   func = icbm_custom_glyphs[i].func;

   /* The digit the picture is sized by. Not rendered: the slot is left without
    * a bitmap of its own, so FreeType does not free the one put there. */
   e = FT_Load_Glyph(face, FT_Get_Char_Index(face, '0'), (flags & ~FT_LOAD_RENDER) | FT_LOAD_NO_BITMAP);
   slot = face->glyph;

   memset(&g, 0, sizeof g);
   g.ascent = face->size->metrics.ascender >> 6;
   g.descent = (-face->size->metrics.descender) >> 6;
   g.digit_height = e ? g.ascent : (int)((slot->metrics.horiBearingY + 32) >> 6);
   g.digit_advance = e ? g.ascent / 2 : (int)(slot->advance.x >> 6);
   g.top = g.digit_height;

   slot->bitmap.width = 0;
   slot->bitmap.rows = 0;
   slot->bitmap.pitch = 0;
   slot->bitmap.buffer = NULL;
   slot->bitmap_left = 0;
   slot->bitmap_top = 0;
   slot->advance.x = 0;

   if (!func(icbm_custom_glyphs[i].codepoint, &g, NULL) || g.width <= 0 || g.height <= 0) {
      slot->advance.x = g.advance * 64;
      return 0;
   }

   /* One picture per face: it is copied to the page before the next load. */
   picture = al_realloc(face->generic.data, g.width * g.height);
   if (!picture)
      return FT_Err_Out_Of_Memory;

   face->generic.data = picture;
   face->generic.finalizer = icbm_free_custom_picture;

   memset(picture, 0, g.width * g.height);
   func(icbm_custom_glyphs[i].codepoint, &g, picture);
   pitch = g.width;

   if (mono) {
      /* 8 pixels a byte, in place: a row's bytes are never written past the pixels read */
      pitch = (g.width + 7) / 8;
      for (y = 0; y < g.height; y++) {
         for (x = 0; x < g.width; x++) {
            unsigned char bit = picture[y * g.width + x] >= 128 ? (unsigned char)(128 >> (x & 7)) : 0;
            unsigned char *dst = &picture[y * pitch + x / 8];
            *dst = (unsigned char)(((x & 7) ? *dst : 0) | bit);
         }
      }
   }

   slot->bitmap.width = g.width;
   slot->bitmap.rows = g.height;
   slot->bitmap.pitch = pitch;
   slot->bitmap.buffer = picture;
   slot->bitmap.pixel_mode = mono ? FT_PIXEL_MODE_MONO : FT_PIXEL_MODE_GRAY;
   slot->bitmap.num_grays = 256;
   slot->bitmap_left = g.left;
   slot->bitmap_top = g.top;
   slot->advance.x = g.advance * 64;

   return 0;
}


/* From here on ttf.c's own calls go through the wrappers. */
#define FT_Get_Char_Index icbm_get_char_index
#define FT_Get_Kerning icbm_get_kerning
#define FT_Load_Glyph icbm_load_glyph

/* vim: set sts=3 sw=3 et: */
