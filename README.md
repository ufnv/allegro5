# ICBM modifications for Allegro 5

Everything ICBM needs from a patched Allegro, packaged so that a new Allegro
release only needs **copy `overlay/` + apply the small `hooks.patch`**.

- `overlay/` – new files (all ICBM code). Copied verbatim, never conflict.
- `hooks.patch` – small edits to upstream files: `#include "*_icbm.inc"`
  lines, prototypes in public headers, and the few lines that must sit inside
  upstream functions. Every hook line is marked `ICBM`.
- `BASE.txt` – the Allegro release the package was last made against.
- `tools/apply_icbm.py` – applies the package and verifies it.
- `tools/make_package.py` – regenerates `overlay/` + `hooks.patch` from a git branch.
- `tools/configure.cmd`, `tools/build.sh` – x64 static MSVC build like ICBM's.
- `selftest/` – runtime test of every change (Direct3D; see below).
- `deps/` – the third-party headers and static x64 `/MT` libraries Allegro is
  built with (zlib, png, jpeg, webp, freetype, ogg, vorbis, theora, FLAC, opus,
  dumb, physfs). The configure scripts, the self-test and `stage_for_icbm.py`
  find it next to themselves; staging copies it into `ICBM\allegro5\deps`.

Current state: made against **5.2.11.3** (`9e58c5e03`). The same changes are
committed topic by topic on branch `icbm-hdr` of `../allegro5_latest/allegro5`
(the older branch `icbm` lacks topics 11-14).

## Where it lives

Both are branches of the fork https://github.com/ufnv/allegro5 (`origin`;
liballeg/allegro5 is `upstream`):

- `icbm-hdr` – Allegro 5.2.11.3 with every topic, what ICBM is built from;
  checked out in `XCode\allegro5_latest\allegro5`.
- `icbm-package` – this folder (an orphan branch, a worktree of the same
  repository at `XCode\allegro5_icbm`). Stored byte for byte (`* -text`).

On another computer:

```bash
git clone https://github.com/ufnv/allegro5.git allegro5_latest/allegro5
git -C allegro5_latest/allegro5 switch icbm-hdr
git -C allegro5_latest/allegro5 worktree add ../../allegro5_icbm icbm-package
```

Then build and stage as below (needs VS 2026 and the DirectX SDK in
`C:\dxsdk`). To build ICBM only, copying a staged `ICBM\allegro5` folder is
enough.

## Apply to a new Allegro release

```bash
git -C <allegro> switch -c icbm-<version> <version-tag>
python tools/apply_icbm.py <allegro>
# conflicts? fix them (see topics below), then:
python tools/apply_icbm.py <allegro> --verify
```

Then build (`tools/configure.cmd`, `tools/build.sh`), run `selftest/`,
commit, and regenerate the package from the new branch:
`python tools/make_package.py <allegro> <version-tag> icbm-<version>`.

The `.inc` files are `#include`d into the upstream `.c` file that owns the
code, so they can use its `static` helpers and need no CMake changes.

## Topics

| # | Topic | ICBM uses it in | New file | Hooks in |
|---|-------|-----------------|----------|----------|
| 1 | NULL-tolerant font functions | fonts released on D3D reset | – | `addons/font/text.c` |
| 2 | `al_load_existing_bitmap_flags_f` (PNG into an existing bitmap, optional alpha map) | `graph/BigTexture.cpp`, `LAZYGIF.CPP`, `GIF.CPP`, `webp.cpp`, `ICBM/wrk.cpp` | `src/bitmap_io_icbm.inc`, `addons/image/png_icbm.inc` | `bitmap_io.h/.c`, `png.c`, `iio.c`, `aintern_image.h` |
| 3 | `al_{lock,unlock,destroy}_{vertex,index}_buffer_TS` (worker threads); FLOAT_4 position, FLOAT_3 texcoord | `World/Occupation.cpp`, `MissileTrajectory.cpp`, `EmulatedExplosionBuffer.cpp`, `graph/BigTexture.cpp`, `BorderDrawing.cpp` | `addons/primitives/primitives_icbm.inc` | `allegro_primitives.h`, addon `primitives.c`, `src/primitives.c` |
| 4 | TTF: 4 px glyph border, `StoreTUTVForGlyph` + `DrawGlyphCallback`, `GlyphAlignCenter`; `al_set_ttf_custom_glyph`: a character the application draws itself, part of every scalable font (ICBM's clock before times, U+1F552). `ttf_icbm.inc` wraps `FT_Get_Char_Index`, `FT_Load_Glyph` and `FT_Get_Kerning` by macros for the rest of `ttf.c`: no edit there; a new FreeType call that takes a glyph index needs its wrapper | `graph/font.cpp`, `World/Map.cpp` | `addons/ttf/ttf_icbm.inc` | `addons/ttf/ttf.c`, `allegro_ttf.h` |
| 5 | `ALLEGRO_MIN` / `ALLEGRO_MAX` blend ops | `World/Map.cpp` (MAX) | `include/allegro5/internal/aintern_blend_icbm.h` | `blender.h`, `aintern_blend.h`, `ogl_draw.c`, `d3d_disp.cpp` |
| 6 | `ALLEGRO_PRIMITIVE_STD_Z` (Z of rotated/scaled bitmaps) | `graph/Vertex.cpp`, `LAZYGIF.CPP` | – | `src/bitmap_draw.c` |
| 7 | `ALLEGRO_SHADER_AUTO` → HLSL SM 3.0, reported as `ALLEGRO_SHADER_HLSL` | `graph/Vertex.cpp` (`InitShader`) | – | `src/shader.c` |
| 8 | `SEND_REPEAT_EVENTS` (drop auto-repeat KEY_CHAR) | `win/KEYB.CPP` | – | `src/win/wkeyboard.c` |
| 9 | D3D device reset hooks `ReleaseAllVideoMemoryPossible()` / `DisplayResetFinished()`; display-thread message pump | `graph/Graph.cpp` | `src/win/d3d_disp_icbm.inc` | `src/win/d3d_disp.cpp` |
| 10 | Adapter/monitor 0 = primary monitor (matches Direct3D) | `ICBM/ScreenCfg.cpp`, `graph/VIDEO.CPP` | `src/win/wsystem_icbm.inc` | `src/win/wsystem.c` |
| 11 | HDR output: `al_set_new_display_hdr` (scRGB/HDR10) switches to Direct3D 9Ex, renders into shared FP16 targets and presents them through a D3D11 swap chain; D3D9Ex has no managed pool, so `D3DPOOL_MANAGED` → `_al_d3d_icbm_managed_pool()` | `graph/VIDEO.CPP` (`Config::UseHDR`), `World/explosion.cpp`, `World/EmulatedExplosionElements.cpp`, `World/Range.cpp` | `src/win/d3d_hdr_icbm.inc` | `allegro_direct3d.h`, `aintern_direct3d.h`, `aintwin.h`, `d3d_disp.cpp`, `d3d_bmp.cpp`, `wwindow.c` |
| 12 | bstrlib `_al_bvcformata`: terminate the output after MSVC `_vsnprintf`, which leaves it unterminated on overflow, so the following `strlen` read past the buffer (crash in `al_ustr_newf` of a >4 KB shader source in `hlsl_attach_shader_source`) | `graph/Vertex.cpp` (`InitShader`), any `al_ustr_newf` | – | `src/misc/bstrlib.c` |
| 13 | Direct3D indexed draws: the index range (`DrawIndexedPrimitiveUP`'s lowest and highest vertex). `al_draw_indexed_prim_range(..., num_vertices)`: the caller gives it (vertices 0 .. num_vertices - 1), no scan; a per-thread hint set around `al_draw_indexed_prim` (`_al_icbm_set/get_indexed_vertex_count`), ignored by OpenGL. Otherwise found four indices at a time with SSE2 (`icbm_index_range`); upstream's loop branched on every index, 3.5% of ICBM's main thread with its big vertex batches. Same result | `graph/Vertex.cpp` (`DrawVertexBatch`: the range call), every `al_draw_indexed_prim` (the scan) | `src/win/d3d_disp_icbm.inc`, `src/primitives_icbm.inc` | `src/win/d3d_disp.cpp`, `src/primitives.c`, `aintern_primitives.h`, `allegro_primitives.h` |
| 14 | Direct3D object made again: a display created after all displays were destroyed gets a new IDirect3D9(Ex) (9Ex if the process is on it), because an IDirect3D9 knows only the adapters of its creation; after a remote desktop reconnect the old device stays lost for good (D3DERR_DEVICELOST) and no device can be made on the old object | `win/EVENTS.CPP` (lost-device watchdog, `ChangeDisplay` in `ICBM/ScreenCfg.cpp`) | `src/win/d3d_hdr_icbm.inc` (`icbm_d3d_refresh_object`) | `src/win/d3d_disp.cpp` |
| 15 | Faux-fullscreen device name copied as WCHAR (upstream bug since the switch to UNICODE: `strcpy` on the `DISPLAY_DEVICE` name copied one byte and left it unterminated, so `ChangeDisplaySettingsEx` at display destruction read past the 64-byte buffer and restored a garbage device; found by Polaris Sector's ASan build) | every D3D display (destruction) | - | `src/win/d3d_disp.cpp` |
| 16 | WGL display destruction waits for the window thread to end (its handle), not only for `thread_ended`: the thread sets the flag before its DLL_THREAD_DETACH notifications, and the NVIDIA driver's `wglDeleteContext` during the window thread's detach deadlocked, both spinning (ICBM and ICBM_MOD hung at exit in `al_uninstall_system` under OpenGL, intermittently) | every OpenGL display (destruction: exit, `ChangeDisplay` in `ICBM/ScreenCfg.cpp`) | `src/win/wgl_disp_icbm.inc` | `src/win/wgl_disp.c` |
| 17 | OpenGL: a draw disables its shader's user attribute arrays (`al_user_attr_N`) too. Upstream's `revert_state` turned off only position, colour and texcoord, and a later shader without that attribute (its location -1, or optimised out) could not turn it off, so the array stayed enabled on a stale vertex buffer; a later draw with more vertices than that buffer let the NVIDIA driver's thread read past it (ICBM_MOD crashed in nvoglv64 drawing the region borders: `border_edges_split` + `ext_vertex_border_edges_plain` after a `border_edges` draw). Direct3D is not affected | every OpenGL draw with a vertex declaration that has user attributes (`BorderDrawing.cpp`, `graph/font.cpp`, `LaserDraw.cpp`, `MissileTrajectory.cpp`, `EmulatedExplosion.cpp`, `fbx.cpp`, `BigTexture.cpp`) | `src/opengl/ogl_draw_icbm.inc` | `src/opengl/ogl_draw.c` |
| 18 | Direct3D: the flip's backup of dirty bitmaps returns before the lost-device mutex for a bitmap that is not dirty. `al_backup_dirty_bitmaps` calls it for every bitmap of the display at each flip (~800 in ICBM), and only the dirty preserved ones are read back; the mutex for each of the others was half of the loop's cost (profile on SAVE910). Same result | every Direct3D flip | – | `src/win/d3d_bmp.cpp` |
| 19 | OpenGL without vertex array objects: the bitmap vertex cache (`ogl_flush_vertex_cache`) uses a VAO only when `glGenVertexArrays` and `glBindVertexArray` exist, client-side attribute arrays otherwise. With the programmable pipeline and no `ALLEGRO_OPENGL_3_0`, WGL makes a plain `wglCreateContext` context; under Wine/CrossOver on macOS that is the legacy GL 2.1 one, without VAOs, and the first text draw called through a NULL pointer (1.2.0 beta 1 player crash). Windows drivers give a compatibility context with VAOs: same result there | every OpenGL draw of bitmaps and text (`Config::ForceOpenGL`) | – | `src/opengl/ogl_draw.c` |
| 20 | Direct3D: a failed `D3DXCreateEffect` without an error buffer no longer crashes. D3DX gives none when it cannot load its compiler (`d3dcompiler_NN.dll` missing, 32-bit or damaged: a player's new PC returned HRESULT 0x800700C1, and `hlsl_attach_shader_source` read the NULL buffer at display creation). The shader now fails with a message and the HRESULT in the log, so `al_create_display` returns NULL and ICBM shows its DirectX runtime message | display creation (`Video::InitSplash`), every HLSL shader | – | `src/win/d3d_shader.cpp` |
| 21 | Direct3D 9Ex by default and lean bitmaps. Upstream keeps two RAM copies of every video bitmap besides its texture, `bitmap->memory` and the `D3DPOOL_SYSTEMMEM` system texture (all locks go through it, a lost device's textures are filled again from it), and managed vertex/index buffers keep one more: ~3 GB in ICBM's big wars. `al_set_new_display_d3d9ex(bool)` (default true) switches the Direct3D object to 9Ex for the first display, HDR or not; if no display can be made on 9Ex, plain Direct3D 9 (and HDR off) for good. `al_get_d3d9ex()` tells which. A **lean** bitmap (9Ex: every uncompressed one; plain D3D9: `ALLEGRO_NO_PRESERVE_TEXTURE` ones, never refilled anyway) has no `bitmap->memory` and a system texture only while locked: made at the lock (filled from the texture by `GetRenderTargetData` unless the lock writes all of it, since a new system texture uploads as a whole), let go at the unlock after the bitmap's first lock, kept from the second (glyph sheets, atlases updated every frame). Its texture is cleared when made (as upstream's upload of a zeroed system texture left it), the flip backs it up no more, and an exclusive-fullscreen resize leaves it cleared. On 9Ex a reset releases and refills no texture (9Ex keeps the default pool). Stream and dynamic buffers on 9Ex are `D3DUSAGE_DYNAMIC`, and a write-only lock of a whole one `D3DLOCK_DISCARD`s it (a default-pool buffer the GPU still reads made the lock wait) | `graph/VIDEO.CPP` (`RequestHDR`: `Renderer direct3d9` = `al_set_new_display_d3d9ex(false)`; the Fatal.txt line "Display created with Direct3D 9Ex renderer"); every texture and stream/dynamic buffer | `src/win/d3d_bmp_icbm.inc` | `allegro_direct3d.h`, `aintern_direct3d.h`, `d3d_bmp.cpp`, `d3d_disp.cpp`, `d3d_hdr_icbm.inc`, `d3d_disp_icbm.inc` |
| 22 | Direct3D 11 display driver (experimental; made on branch `icbm-d3d11`, in `icbm-hdr` since Nov 25 2026). `al_set_new_display_d3d11(true)` with `ALLEGRO_DIRECT3D` (or `[graphics] driver = d3d11` in allegro5.cfg) picks it; a display it cannot make (no `d3d11.dll`, no `d3dcompiler_47.dll`, no feature level 10.0) is made by the Direct3D 9 driver. `al_get_display_d3d11`, `al_get_d3d11_device/context/texture` (`void *`). Always the programmable pipeline: the default shader is Allegro's default HLSL, and HLSL written for the Direct3D 9 driver compiles unchanged (D3DCompile in D3D9 compatibility mode for shader model 5 / 4.x, `vs_main`/`ps_main`, row-major matrices, a technique block ignored); uniforms are found by reflection in every constant buffer of both stages, `al_set_shader_sampler` also by the texture a `sampler_state` names, and the `AddressU/V` and `Min/Mag/MipFilter` a `sampler_state` sets win over the bitmap's wrap and filter (D3D9's effect applied them after Allegro's sampler states). The **alpha test** (none in D3D11) by a variant of the pixel stage made at its first use: `ps_main` renamed and called from a new one that discards what fails the test, function and reference in a constant buffer of its own (b13); for a `float4`/`half4` return or a struct's `COLOR0`/`SV_Target` member. Textures by name: compatibility mode numbers a sampler's texture and sampler apart, so each name binds its bitmap at its texture slot and its sampler state at its sampler slot; a name the shader lacks binds nothing (as D3D9's effect); without `al_tex` the drawn bitmap goes to the sampler in slot 0 unless the shader's own texture is set there; `s : register(s1) = sampler_state` is read. `VPOS` with the vertex output's `POSITION` (twice `SV_Position`): `ps_main` wrapped without it, the position less half a pixel passed. A pixel stage whose inputs sit in other registers than the vertex stage writes them (D3D9 linked by semantic): `ps_main` wrapped to take the vertex output struct and fill its inputs by semantic. Locks from threads without the display (ICBM's map tiles from TBB workers) leave the display's vertex cache alone, and the context is multithread-protected (`ID3D10Multithread`). Bitmaps are one texture each with no RAM copy (locks through a staging texture, unlocks by `UpdateSubresource`), mipmaps by `GenerateMips`, bitmap depth buffers, BC1-3 for the DXT formats. The window has its own thread as with WGL; `ALLEGRO_FULLSCREEN` becomes a fullscreen window; flip-model swap chain with tearing allowed when vsync is off (`[d3d11] swap_effect`, `buffers`, `debug` in allegro5.cfg). Fans and loops are drawn from built indices; vertex inputs a decl lacks read zeros; buffers unlocked on another thread are uploaded before the next draw. The Direct3D 9 getters and the HDR hooks answer NULL/false for it. **HDR** with the same API and output as topic 11 (`al_set_new_display_hdr`, `al_get_display_hdr`, `al_set_display_hdr_enabled`, the levels): the backbuffer bitmap is an FP16 render target (`ABGR_F32` for Allegro, locks convert the half floats; new bitmaps stay SDR), the swap chain FP16 scRGB or 10-bit HDR10, and the flip runs topic 11's output shader once into it; no shared surfaces, second device or present queue. A timer of the window thread checks the monitor (as topic 11's display thread); `d3d_hdr_icbm.inc` shares its mode request, monitor query and shader and routes the API to a Direct3D 11 display | `graph/VIDEO.CPP` (`Renderer direct3d11` in ICBM.CFG, opt-in), `graph/Graph.cpp` (`DisplayIsDirect3D9`, the DXGI adapter), `graph/GpuTimers.cpp` (timestamp queries) | `src/win/d3d11_icbm.h`, `d3d11_disp_icbm.cpp`, `d3d11_bmp_icbm.cpp`, `d3d11_shader_icbm.cpp`, `d3d11_hdr_icbm.cpp` | `allegro_direct3d.h`, `aintern_shader.h`, `aintwin.h`, `FileList.cmake`, `shader.c`, `wsystem.c`, `d3d_bmp.cpp`, `d3d_disp.cpp`, `d3d_hdr_icbm.inc` |

Conflict hints: topic 4 (`ttf.c`) is the usual one. Take upstream's new code,
then turn every 2 px border literal into `BORDER_SIZE` (`+ 2` → `+ BORDER_SIZE`,
`± 4` → `± 2 * BORDER_SIZE`) and route `render_glyph`'s draw call through
`icbm_draw_glyph()`. `apply_icbm.py` lists any leftover literals. For the other
topics, re-add the marked `ICBM` lines at the equivalent place.

## Upstream fixes taken in (Nov 25 2026)

Four commits from upstream `master` after 5.2.11.3, cherry-picked onto `icbm-hdr` with `-x` (they are in
`hooks.patch` as plain upstream edits, without `ICBM` marks; drop them when the base release has them):
- `59c2bc7a0` CMYK and YCCK JPEGs load (`addons/image/jpg.c`): a picture saved as CMYK, as Photoshop does for print, failed to load
- `e5a96a5c0`, `3d85b24a6` a PCX or RLE TGA file cut off in its pixel data gives NULL instead of reading past its end (`pcx.c`, `tga.c`)
- `32acef4e7` a scalable TTF font with embedded bitmap strikes (some CJK fonts) draws scaled, not from its first bitmap strike (`ttf.c`)

Upstream's test image `examples/data/alexlogo_cmyk.jpg` (2.7 MB) is left out of `overlay/`. The self-test checks the first three
with files from `selftest/make_loader_files.py` (Pillow); the TTF one is not covered (no font with bitmap strikes at hand).
Checked and not taken: `d2267972d` (bstrlib) and `0a2ae9600` (GL user attributes) are the same as fixes already here; the
rest is other platforms, CMake, docs, the MP3 and audio stream code ICBM does not use, and new APIs it does not call.

## Errors fixed compared with the original hand-made patch

- PNG alpha map was written once per Adam7 pass → buffer overrun on
  interlaced PNGs. Now written on the last pass only.
- PNG larger than the existing bitmap overran it → now rejected.
- `al_load_*_existing_*` crashed for formats without that loader → returns NULL.
- Failed bitmap lock in the PNG loader crashed → reported, returns NULL.
- `al_get_*_dimensions(NULL font)` left the outputs uninitialised → zeroed.
- TTF glyph callback and D3D hooks were hard external symbols, so every
  program linking Allegro had to define them (the examples needed stubs) →
  weak no-op defaults (`/alternatename` on MSVC, `weak` on GCC/Clang). The
  game's own definitions still win.
- D3D display thread: removing `al_rest(0.001)` made it spin a CPU core at
  100 % → now drains all messages and waits with `MsgWaitForMultipleObjects`
  (≤ 1 ms). Measured: 0.03 s CPU for 2 s idle.
- `ALLEGRO_MIN/MAX` only worked on GL/D3D → the software blender (memory
  bitmaps) supports them too, and no longer skips reading the destination.
- `_TS` functions: upstream moved buffer backends behind the display vtable,
  so they now use the backend that created the buffers (captured at creation).
- Faux-fullscreen `temp &= ~WS_EX_TOPMOST` cleared a bit in `GWL_STYLE` (an
  extended style in the wrong field; the window is never topmost anyway) → dropped.
- Primary monitor is detected with `DISPLAY_DEVICE_PRIMARY_DEVICE` instead of
  "the monitor at (0,0)".

## Dropped (not used by ICBM, or already fixed upstream)

- `ALLEGRO_PIXEL_FORMAT_GR_F16` + converters (`convert.c`,
  `aintern_convert.h`, `make_converters.py`, `pixels.c`, GL/D3D tables):
  never used by ICBM.
- `al_load_alpha_bitmap_flags_f`, `al_register_bitmap_loader_alpha_f`,
  `al_load_existing_bitmap_f`: unused.
- CMake 3.5 minimum: fixed upstream. (The bstrlib `vsnprintf` truncation
  fix was dropped here too as "fixed upstream", but it is not: back as topic 12.)
- `*_MINIMAL` shader platforms turned into full ones: unused, and wrong.
- `EXT_ALLEGRO_STORE_TEX_COORDS` / `TU_TV` blocks in `ogl_bitmap.c` and
  `d3d_bmp.cpp`: were `#if 0`.
- `prim_directx.cpp` min/max index loop: equivalent rewrite, no effect.
- Example/test edits and link stubs: no longer needed.
- **Video addon fork**: ICBM uses its own player, `graph/OGV_video.c`
  (Windows `graph/Graph.vcxproj` and Xcode). Its API is renamed to `icbm_*`
  (`ICBM_VIDEO`, `icbm_open_video_f`, …, declared in `graph/OGV_video.h`), so
  the stock `allegro_video` addon stays original and can be linked alongside.
  The old fork is kept in `../allegro5/addons/video_icbm_fork_backup/`.

## Using the build in ICBM

ICBM's projects (everything in `ICBMmber.sln`, plus e1p and LPNG; x64 only)
look for Allegro only in `ICBM\allegro5\include` and `ICBM\allegro5\lib`, and
for its third-party libraries (zlib, png, jpeg, webp, freetype, ogg, vorbis,
theora, FLAC, opus, dumb, physfs) only in `ICBM\allegro5\deps\{include,lib}`.
`ICBM\allegro5` is generated and git-ignored (`/allegro5/` in ICBM's `.gitignore`).

One step, in `XCode\allegro5_latest\allegro5` on branch `icbm-hdr`:

```
tools\configure_release.cmd <allegro5_latest\allegro5>    (once; makes build\ALLEGRO.slnx)
```

then build the project **`ICBM_STAGE`** in `build\ALLEGRO.slnx` (Visual Studio,
RelWithDebInfo) or `bash tools/build.sh <allegro>/build ICBM_STAGE`. It builds
the 13 libraries ICBM links, then runs `stage_for_icbm.py` into
`../../ICBM/allegro5` (cache variable `ICBM_DIR`), headers, libs and deps from
the same build. It refuses to stage from any branch but `ICBM_BRANCH`
(`icbm-hdr`). `tools/icbm_stage.cmake` adds the target through
`CMAKE_PROJECT_INCLUDE`; Allegro's CMake files are not changed.

ICBM's Debug configurations (/MTd) cannot link the /MT libraries: the
Direct3D 11 driver's C++ files use the STL, which records the CRT and the
iterator debug level in the objects (LNK2038). So `ICBM_STAGE` then builds the
same commit a second time in `build_mtd` (`configure_release.cmd <src> mtd` on
first use: the same options, still RelWithDebInfo and no DEBUGMODE, only /MTd)
and stages those libraries into `ICBM\allegro5\lib\mtd`, which the Debug
configurations of ICBM and EEViewer search first. GDI+ is off in both trees
(`CMAKE_DISABLE_FIND_PACKAGE_GDIPLUS`): the old tree never found it, and with it
the image addon would load PNG/JPEG through GDI+ instead of libpng/libjpeg.
By hand:

```
python tools/stage_for_icbm.py ../allegro5_latest/allegro5 ../ICBM --require-branch icbm-hdr
python tools/set_icbm_allegro_paths.py ../ICBM      # only if the paths were changed
```

## Notes for ICBM

- Direct3D 11 (topic 22) is not used by ICBM yet. What it would take: ICBM's
  `al_get_d3d_device` uses (NULL there), `Renderer d3d11` choosing
  `al_set_new_display_d3d11(true)`, its effect shaders checked under
  D3DCompile (`tools/check_shaders_d3d11.py`: the 40 pairs the game loads,
  `InitShaderExt`'s pixel shaders with std_vertex / ext_vertex and the four
  `water_effect` builds with their defines included, compile for shader model
  5 and with the alpha test's wrapper; `map_extender` (VPOS) only through the
  driver, which the self-test's `ICBM_SELFTEST_SHADERS=<list>` builds: 39
  build with their alpha variants; `ext_vertex_min` is missing from the data
  for D3D9 too). ICBM master (since 9f108944) has `Renderer direct3d11` (opt-in; `auto` stays Direct3D 9Ex);
  SAVE1 on SMALL-TESTER draws as on Direct3D 9Ex there, at about 80 frames a
  second against 9Ex's 63-72 in an RDP session (33 before whole write-only
  locks of dynamic buffers mapped a DYNAMIC buffer: ICBM's explosion and scorch
  mark buffers, locked whole every frame, were uploaded whole on unlock, 43 %
  of the main thread). A shader variable takes no more than its own components
  (ICBM sets a float2 from 3 floats; the third drew the sea white), and a value
  written as it is costs no flush. Integer vertex elements (SHORT_2/4,
  UBYTE_4, not normalized) reach the shader as the floats of their values, as
  on D3D9, through a vertex-stage variant per kind (ICBM's city models and
  units' bone index). `ICBM_D3D11_DUMP=<variable>` in the
  environment writes a shader's variables and bindings to `d3d11_dump.txt`. Sampler states and the alpha test work as on D3D9. The
  game's own D3D9 device calls (shadow depth surfaces, the scorch masks'
  depth unbind, the adapter lookup, the GPU timers) skip themselves on a
  Direct3D 11 display. HDR works there as with topic 11, so `UseHDR` carries
  over. A **removed device** (the GPU reset after a hang, its driver updated
  or crashed, the adapter gone; Direct3D 11 has no lost device otherwise: a
  locked console keeps drawing) is reported by `ALLEGRO_EVENT_DISPLAY_LOST`
  and `al_is_d3d_device_lost()`, and the display is kept usable (zeros read
  back, shaders built without GPU objects, nothing drawn) until the program
  destroys it; ICBM's lost-device watcher (`win/EVENTS.CPP`) then makes the
  display again a second later. Tested on SMALL-TESTER by restarting the
  GPU's driver (`pnputil /restart-device`) in the self-test
  (`ICBM_SELFTEST_D3D11_REMOVAL=<seconds>`) and in SAVE931: the same frame
  drawn 4 s later. The game's alpha-test references (0.5, 0.25,
  1.0 for `ALLEGRO_ALPHA_TEST_VALUE`, an int 0..255) truncate to 0 and 1, on
  D3D9 too; the driver compares as D3D9 did.
- Direct3D 9Ex is the default (topic 21). `Renderer direct3d9` in ICBM.CFG
  ("Legacy Direct3D 9" in ICBM_CFG.exe) keeps plain Direct3D 9: its preserved
  bitmaps keep both RAM copies, and it has no HDR. A lean bitmap's pixels are
  not kept over a lost plain-D3D9 device (as before for not-preserved ones), and
  the game's `ReleaseAllVideoMemoryPossible` reloads them anyway.
- macOS: `graph/stub.c` defines `ALLEGRO_PRIMITIVE_STD_Z`. Remove it once
  the Mac build links a patched Allegro (topic 6), or the link fails with a
  duplicate symbol.
- `allegro_video-static.lib` / `liballegro_video-static.a` no longer needs to be linked.
- `_TS` buffers on **OpenGL** (Windows OpenGL mode, macOS): a write-only
  `al_lock_*_buffer_TS` just returns CPU memory, so filling from a worker is
  fine. The unlock uploads with `glBufferSubData`, which needs the GL context,
  and only the display's thread has it. So unlock on the drawing thread.
  ICBM already does this: workers fill, and `Swap()` / `AquireDrawBuffer()` /
  `AquireEEDrawingBuffer()` unlock on the main thread. An unlock on a worker
  silently loses the upload on GL (verified by the self-test); on Direct3D it works.
- HDR (topic 11), Direct3D only, windowed or `ALLEGRO_FULLSCREEN_WINDOW`:
  - Everything drawn keeps its SDR meaning: 0..1 is sRGB, shown at Windows'
    "SDR content brightness". Values above 1 (additive blending, colours or
    uniforms > 1) are extra light: `max_nits / sdr_white_nits` reaches the peak
    (`Video::HDRHeadroom` in ICBM). Needs `ALLEGRO_PROGRAMMABLE_PIPELINE`
    (without it Allegro packs vertex colours into 8 bits); with it, colours
    above 1 survive both COLOR and TEXCOORD interpolators.
  - `ALLEGRO_HDR_AUTO` (ICBM's default, `UseHDR auto`) checks through DXGI
    before the display is created whether Windows HDR is on for any monitor
    (the window may start on an SDR monitor and be moved to the HDR one; the
    output is SDR there); if not, nothing changes (plain Direct3D 9, no 9Ex).
    `ALLEGRO_HDR_SCRGB` (`UseHDR true`) always switches to 9Ex, so HDR can
    start when Windows HDR is switched on later.
  - Once set up, the HDR path (FP16 targets, D3D11 present) stays for the
    display's life: after a flip-model swap chain has presented to a window,
    D3D9 Present no longer shows there (the picture froze when we went back).
    When Windows HDR is off for the monitor showing the window, or after
    `al_set_display_hdr_enabled(false)`, the output is SDR: white = scRGB 1.0,
    nothing above it, and `al_get_display_hdr_levels()` reports equal levels
    (no headroom). The check runs on `WM_DISPLAYCHANGE`, `WM_SETTINGCHANGE`,
    window moves/DPI changes and activation (hook in `wwindow.c`), again a
    second later, and every 5 s as a safety net. ICBM follows it after each
    flip (`Video::UpdateHDRState()`).
  - D3D11/d3dcompiler_47 missing or any setup/present failure: normal D3D9
    path for good; the device stays 9Ex then. ICBM code creating D3D
    resources itself must not use `D3DPOOL_MANAGED` on a 9Ex device (ICBM has
    no such code any more).
  - Three rotating targets, so neither GPU waits. A flipped frame is queued
    and presented as soon as the GPU has finished it: by the flip if it is
    done by then, otherwise by the display thread (every millisecond; this
    also shows a loading screen drawn once). The flip does not wait for the
    GPU, only when the game is two frames ahead (it waited for the previous
    frame before 2026-10-05, which made the frame pacing follow every slow GPU
    frame: a stepping inertial scroll in ICBM). Without `ALLEGRO_VSYNC` 1 it presents
    with tearing allowed; otherwise the flip model caps a borderless
    full-screen window at the refresh rate.
    Locking or drawing from the backbuffer bitmap is unsupported while HDR is on.
  - Monitors report unreliable peaks (6095 and 128000 nits seen on one
    monitor), so anything above 4000 nits becomes 1000; override with
    `al_set_display_hdr_levels()`.

## Self-test

```bat
python selftest\make_png.py selftest
py -3 selftest\make_loader_files.py selftest
selftest\build_selftest.cmd <allegro source dir> <allegro build dir>
selftest\icbm_selftest.exe selftest <allegro>\examples\data\DejaVuSans.ttf
```

Checks that need no display run once. These cover PNGs (plain and interlaced)
loaded into an existing bitmap with the alpha map and an overrun canary,
a CMYK JPEG's colour, cut-off TGA and PCX files refused,
software MIN/MAX, and monitor 0 = primary. They also check that, for every adapter number,
Direct3D's monitor (`GetAdapterMonitor`) is the same one as `al_get_monitor_info()`.
This is the "window opens on the wrong monitor" bug, which is still present in
stock Allegro 5.2.11.3, so run the self-test on a multi-monitor machine.

The display checks then run twice, on a **Direct3D** display and on an
**OpenGL** (WGL) display:
- MIN/MAX on video bitmaps
- `_TS` buffers filled from a thread without a display, unlocked on the main
  thread; also unlocked in the worker (must work on D3D, reported on GL)
- FLOAT_4/FLOAT_3 vertex decls
- NULL fonts
- the game's `DrawGlyphCallback` overriding the default
- text rendering
- the AUTO shader platform (HLSL on D3D, GLSL on GL), building and using it
- `ALLEGRO_PRIMITIVE_STD_Z` reaching the depth test
- idle CPU use

Then 20 OpenGL displays made and destroyed (topic 16): each window thread
must have ended when `al_destroy_display` returns.

The Direct3D display checks run first on plain Direct3D 9
(`al_set_new_display_d3d9ex(false)`) and, after the OpenGL ones, again on
Direct3D 9Ex (the default; from there on the process stays on 9Ex). Each also
checks lean bitmaps (topic 21): no memory copy and no system texture, a new
bitmap reading (0,0,0,0), a full write, a partial write keeping the rest, a
GPU-drawn bitmap read back, the system texture let go after the first lock and
kept from the second, a preserved bitmap after a flip and after a reset
(resize; on 9Ex a lean one keeps its pixels too), the private bytes of 32
lean 1024x1024 bitmaps (at most their textures, which an integrated GPU counts;
on plain Direct3D 9 the same preserved ones cost at least 128 MB more), and a
dynamic vertex buffer rewritten whole three frames running and then in part.

Last, an HDR Direct3D display (topic 11; it needs Direct3D 9Ex, so it runs
after the others). It repeats MIN/MAX, `_TS` buffers and
shaders on the 9Ex device, creates and locks a DXT5 bitmap, and, when Windows
HDR is on for the monitor, checks the FP16 backbuffer, additive blending and
colours above 1 (vertex colours, COLOR0 and TEXCOORD1 uniforms) reaching it,
target rotation on flip, 60 presented frames, an idle present, switching the
output to SDR and back (`al_set_display_hdr_enabled`, with the screen pixel
the window shows in each state), level overrides surviving that, a resize, and that
`ALLEGRO_HDR_AUTO` picks scRGB. With Windows HDR off those checks are skipped
with an `info` line (the forced HDR path then outputs SDR: no headroom, no level
override shown) and `ALLEGRO_HDR_AUTO` must give no HDR. On SMALL-TESTER (Arc
B390, Windows HDR off) the three screen-pixel checks of the forced HDR path read
near black (0..12; not a regression: the same with topic 21 only). Run it with the desktop unlocked: on the lock screen
plain Direct3D 9 devices cannot be created and screen pixels cannot be read.
`set ICBM_SELFTEST_HDR_ONLY=1`
runs only this part.

Then a **Direct3D 11** display (topic 22): the common checks above, then the
driver's own: device and context, the Direct3D 9 getters answering NULL, clear
and backbuffer read-back, render to texture, bitmaps drawn plain, flipped,
from a sub-bitmap, tinted and scaled, held drawing, clipping of draws and
clears, a sub-bitmap target, partial locks in another format and a whole
write-only lock, a fan, a line loop, circles and lines, vertex and index
buffers (also a buffer drawn as a fan), a custom decl with pixel texture
coordinates (also from a sub-bitmap) and one without colour, a D3D9-style
HLSL shader with float and vector uniforms and a second texture set by its
`sampler_state` name, `sampler_state` Wrap / Clamp / POINT winning over the
bitmap's wrap and filter, the alpha test (GREATER, EQUAL, through a user
shader with its uniform kept, through a shader returning a struct, ALWAYS,
off), textures and samplers numbered apart (each texture at its own sampler),
the `register(s1) = sampler_state` form, locks from a worker thread without a
display while the main thread holds batched quads, dynamic vertex and index
buffers locked whole every frame and a partial lock after them keeping the
rest, UBYTE_4 and SHORT_2 elements read by a shader as the floats of their
values, mipmaps, a bitmap depth buffer, a resize and drawing
after a flip. Then a Direct3D 11 display with HDR (scRGB): the levels and
their override, the FP16 backbuffer (`ABGR_F32`) while new bitmaps stay SDR,
additive blending, vertex colours and uniforms (COLOR0, TEXCOORD1) above 1.0,
a float lock of the backbuffer, 60 frames, what the window shows with HDR
output, SDR output (`al_set_display_hdr_enabled(false)`, no headroom) and HDR
again, the override kept, a resize, then an HDR10 display and
`ALLEGRO_HDR_AUTO`. The screen-pixel checks count only when an SDR display's
red reads back first (a reference `info` line); on SMALL-TESTER and ML-SERVER
the session's screen reads black or white whatever is shown, so they are
`info` lines there (this probably explains topic 11's three known
screen-pixel failures on SMALL-TESTER too). The ThinkPad (Windows HDR on)
passes all of them. `set ICBM_SELFTEST_SHADERS=<list file>` builds the game's shaders on
Direct3D 11 the driver's way (`tools/check_shaders_d3d11.py <HLSL dir> <list>`
writes the list), each with a draw under the alpha test for its variant.
`set ICBM_SELFTEST_D3D11_HDR_ONLY=1` runs only the HDR
part, `ICBM_SELFTEST_D3D11_ONLY=1` both Direct3D 11 parts; with
`[d3d11] debug = true` in an allegro5.cfg next to the exe it runs under the
debug layer (no message as of topic 22).
`set ICBM_SELFTEST_D3D11_REMOVAL=<seconds>` draws on a Direct3D 11 display
until its device is removed from outside within that time (run elevated
meanwhile: `pnputil /restart-device "<the GPU's instance ID>"`, from
`Get-PnpDevice -Class Display`; every program's device on that GPU goes),
then checks the lost event, locks, a shader build, the display destroyed and
a new one that draws.

`set ICBM_SELFTEST_BENCH=<seconds>` instead draws one scene (20000 held
sprites from an atlas, 2000 lines, 200 filled circles, 50 lines of text,
1280x720, vsync off) on Direct3D 9Ex, Direct3D 11 and OpenGL and prints the
frames a second and private memory; `ICBM_SELFTEST_BENCH_API=d3d9ex`,
`d3d11` or `opengl` runs one of them in its own process. SMALL-TESTER (Arc
B390, Nov 24 2026): Direct3D 9Ex 211 fps / 117 MB, Direct3D 11 375 fps / 71 MB,
OpenGL 329 fps / 135 MB. `ICBM_SELFTEST_BENCH_HDR=1` makes the Direct3D
displays scRGB HDR: SMALL-TESTER Direct3D 9Ex 210 fps / 139 MB, Direct3D 11
377 fps / 79 MB; ML-SERVER (RTX 4090, CPU-bound) 371 / 381 fps, without HDR
373 / 371 fps (there Direct3D 11 takes about 50 MB more private memory without
HDR, the NVIDIA driver's; the same with HDR).
