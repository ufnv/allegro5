#ifndef __al_included_allegro5_allegro_ttf_h
#define __al_included_allegro5_allegro_ttf_h

#include "allegro5/allegro.h"
#include "allegro5/allegro_font.h"

#ifdef __cplusplus
   extern "C" {
#endif

#define ALLEGRO_TTF_NO_KERNING  1
#define ALLEGRO_TTF_MONOCHROME  2
#define ALLEGRO_TTF_NO_AUTOHINT 4

#if (defined ALLEGRO_MINGW32) || (defined ALLEGRO_MSVC) || (defined ALLEGRO_BCC32)
   #ifndef ALLEGRO_STATICLINK
      #ifdef ALLEGRO_TTF_SRC
         #define _ALLEGRO_TTF_DLL __declspec(dllexport)
      #else
         #define _ALLEGRO_TTF_DLL __declspec(dllimport)
      #endif
   #else
      #define _ALLEGRO_TTF_DLL
   #endif
#endif

#if defined ALLEGRO_MSVC
   #define ALLEGRO_TTF_FUNC(type, name, args)      _ALLEGRO_TTF_DLL type __cdecl name args
#elif defined ALLEGRO_MINGW32
   #define ALLEGRO_TTF_FUNC(type, name, args)      extern type name args
#elif defined ALLEGRO_BCC32
   #define ALLEGRO_TTF_FUNC(type, name, args)      extern _ALLEGRO_TTF_DLL type name args
#else
   #define ALLEGRO_TTF_FUNC      AL_FUNC
#endif

ALLEGRO_TTF_FUNC(ALLEGRO_FONT *, al_load_ttf_font, (char const *filename, int size, int flags));
ALLEGRO_TTF_FUNC(ALLEGRO_FONT *, al_load_ttf_font_f, (ALLEGRO_FILE *file, char const *filename, int size, int flags));
ALLEGRO_TTF_FUNC(ALLEGRO_FONT *, al_load_ttf_font_stretch, (char const *filename, int w, int h, int flags));
ALLEGRO_TTF_FUNC(ALLEGRO_FONT *, al_load_ttf_font_stretch_f, (ALLEGRO_FILE *file, char const *filename, int w, int h, int flags));
ALLEGRO_TTF_FUNC(bool, al_init_ttf_addon, (void));
ALLEGRO_TTF_FUNC(bool, al_is_ttf_addon_initialized, (void));
ALLEGRO_TTF_FUNC(void, al_shutdown_ttf_addon, (void));
ALLEGRO_TTF_FUNC(uint32_t, al_get_allegro_ttf_version, (void));

/* ICBM: a character the application draws itself, part of every scalable TTF font (addons/ttf/ttf_icbm.inc).
 * The function is called twice per glyph and font: with coverage NULL to set the sizes (the font's are given), then to
 * fill coverage (width * height bytes, 0 .. 255, cleared before). False or no size: an empty glyph. The character
 * replaces the font's own. Register before fonts use it; a NULL function takes it back.
 */
typedef struct ALLEGRO_TTF_CUSTOM_GLYPH {
   int ascent, descent;             /* given: the font's, in pixels */
   int digit_height, digit_advance; /* given: the digit 0's top above the baseline, its advance */
   int width, height;               /* the picture */
   int left, top;                   /* its left edge from the pen; its top above the baseline (starts as digit_height) */
   int advance;
} ALLEGRO_TTF_CUSTOM_GLYPH;

typedef bool (*ALLEGRO_TTF_CUSTOM_GLYPH_FUNC)(int32_t codepoint, ALLEGRO_TTF_CUSTOM_GLYPH *glyph, unsigned char *coverage);

ALLEGRO_TTF_FUNC(bool, al_set_ttf_custom_glyph, (int32_t codepoint, ALLEGRO_TTF_CUSTOM_GLYPH_FUNC func));

#ifdef __cplusplus
   }
#endif

#endif
