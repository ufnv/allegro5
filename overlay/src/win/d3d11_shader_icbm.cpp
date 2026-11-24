/*
 *    ICBM extension: Direct3D 11 display driver - shaders.
 *
 *    HLSL sources written for the Direct3D 9 driver (D3DX effects) compile
 *    unchanged: the vertex and pixel sources are joined as the Direct3D 9
 *    driver joins them, the entry points are vs_main and ps_main, and
 *    D3DCompile runs in Direct3D 9 compatibility mode (sampler2D, tex2D,
 *    POSITION/COLOR semantics; a technique block is ignored). Matrices are
 *    packed row-major, as D3DXSHADER_PACKMATRIX_ROWMAJOR did, so an
 *    ALLEGRO_TRANSFORM is copied as it is. Uniforms are found by reflection
 *    in every constant buffer of both stages; a D3D9 "texture = <name>" inside
 *    a sampler_state block makes al_set_shader_sampler(name) reach that
 *    sampler.
 */

#include "d3d11_icbm.h"
#include <d3d11shader.h>

#include "allegro5/internal/aintern_display.h"

ALLEGRO_DEBUG_CHANNEL("d3d11")

/* IID_ID3D11ShaderReflection of d3dcompiler_47 (the DirectX SDK headers may
 * carry the older one of d3dcompiler_43). */
static const GUID icbm_iid_reflection =
   { 0x8d536ca1, 0x0cca, 0x4956, { 0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84 } };

typedef HRESULT (WINAPI *ICBM_D3DREFLECT)(LPCVOID, SIZE_T, REFIID, void **);

static HMODULE compiler_dll = NULL;
static pD3DCompile compile_fn = NULL;
static ICBM_D3DREFLECT reflect_fn = NULL;

pD3DCompile _al_d3d11_compiler(void)
{
   if (!compiler_dll) {
      compiler_dll = LoadLibraryA("d3dcompiler_47.dll");
      if (compiler_dll) {
         compile_fn = (pD3DCompile)GetProcAddress(compiler_dll, "D3DCompile");
         reflect_fn = (ICBM_D3DREFLECT)GetProcAddress(compiler_dll, "D3DReflect");
      }
      else {
         ALLEGRO_ERROR("d3dcompiler_47.dll not found\n");
      }
   }
   return reflect_fn ? compile_fn : NULL;
}

static bool d3d11_attach_shader_source(ALLEGRO_SHADER *shader, ALLEGRO_SHADER_TYPE type, const char *source);
static bool d3d11_build_shader(ALLEGRO_SHADER *shader);
static bool d3d11_use_shader(ALLEGRO_SHADER *shader, ALLEGRO_DISPLAY *display, bool set_projview_matrix_from_display);
static void d3d11_unuse_shader(ALLEGRO_SHADER *shader, ALLEGRO_DISPLAY *display);
static void d3d11_destroy_shader(ALLEGRO_SHADER *shader);
static void d3d11_on_lost_device(ALLEGRO_SHADER *shader);
static void d3d11_on_reset_device(ALLEGRO_SHADER *shader);
static bool d3d11_set_shader_sampler(ALLEGRO_SHADER *shader, const char *name, ALLEGRO_BITMAP *bitmap, int unit);
static bool d3d11_set_shader_matrix(ALLEGRO_SHADER *shader, const char *name, const ALLEGRO_TRANSFORM *matrix);
static bool d3d11_set_shader_int(ALLEGRO_SHADER *shader, const char *name, int i);
static bool d3d11_set_shader_float(ALLEGRO_SHADER *shader, const char *name, float f);
static bool d3d11_set_shader_int_vector(ALLEGRO_SHADER *shader, const char *name, int elem_size, const int *i, int num_elems);
static bool d3d11_set_shader_float_vector(ALLEGRO_SHADER *shader, const char *name, int elem_size, const float *f, int num_elems);
static bool d3d11_set_shader_bool(ALLEGRO_SHADER *shader, const char *name, bool b);

static struct ALLEGRO_SHADER_INTERFACE shader_d3d11_vt =
{
   d3d11_attach_shader_source,
   d3d11_build_shader,
   d3d11_use_shader,
   d3d11_unuse_shader,
   d3d11_destroy_shader,
   d3d11_on_lost_device,
   d3d11_on_reset_device,
   d3d11_set_shader_sampler,
   d3d11_set_shader_matrix,
   d3d11_set_shader_int,
   d3d11_set_shader_float,
   d3d11_set_shader_int_vector,
   d3d11_set_shader_float_vector,
   d3d11_set_shader_bool
};


ALLEGRO_SHADER *_al_create_shader_d3d11(ALLEGRO_SHADER_PLATFORM platform)
{
   ALLEGRO_DISPLAY *display = al_get_current_display();
   ALLEGRO_SHADER_D3D11 *s;

   if (!display || !_al_d3d11_is_d3d11_display(display))
      return NULL;
   if (!_al_d3d11_compiler())
      return NULL;

   s = (ALLEGRO_SHADER_D3D11 *)al_calloc(1, sizeof(*s));
   if (!s)
      return NULL;
   s->shader.platform = (platform == ALLEGRO_SHADER_HLSL_SM_3_0) ? ALLEGRO_SHADER_HLSL : platform;
   s->shader.vt = &shader_d3d11_vt;
   s->shader.vertex_copy = al_ustr_new("");
   s->shader.pixel_copy = al_ustr_new("");
   _al_vector_init(&s->shader.bitmaps, sizeof(ALLEGRO_BITMAP *));
   s->display = (ALLEGRO_DISPLAY_D3D11 *)display;
   s->cbufs[0] = new std::vector<ICBM_D3D11_CBUF>();
   s->cbufs[1] = new std::vector<ICBM_D3D11_CBUF>();
   s->vars = new std::vector<ICBM_D3D11_VAR>();
   s->res = new std::vector<ICBM_D3D11_RES>();
   s->samplers = new std::vector<ICBM_D3D11_SAMPLER_INFO>();
   s->ps_src = new std::string();
   s->layouts = new std::vector<ICBM_D3D11_LAYOUT>();
   s->tex_slot[0] = s->tex_slot[1] = -1;
   s->max_slot[0] = s->max_slot[1] = -1;
   memset(s->std_var, 0xFF, sizeof(s->std_var));
   memset(s->smp_info, 0xFF, sizeof(s->smp_info));
   return (ALLEGRO_SHADER *)s;
}


static void set_log(ALLEGRO_SHADER *shader, const char *msg)
{
   if (shader->log) {
      al_ustr_truncate(shader->log, 0);
      al_ustr_append_cstr(shader->log, msg);
   }
   else {
      shader->log = al_ustr_new(msg);
   }
}


static bool d3d11_attach_shader_source(ALLEGRO_SHADER *shader, ALLEGRO_SHADER_TYPE type, const char *source)
{
   ALLEGRO_USTR *copy = (type == ALLEGRO_VERTEX_SHADER) ? shader->vertex_copy : shader->pixel_copy;

   al_ustr_truncate(copy, 0);
   if (source)
      al_ustr_append_cstr(copy, source);
   /* Compiled in al_build_shader, where both sources are known. */
   return true;
}


static void release_compiled(ALLEGRO_SHADER_D3D11 *s)
{
   int st;
   size_t i;

   if (s->vs) { s->vs->Release(); s->vs = NULL; }
   if (s->ps) { s->ps->Release(); s->ps = NULL; }
   if (s->ps_alpha) { s->ps_alpha->Release(); s->ps_alpha = NULL; }
   s->ps_alpha_state = 0;
   if (s->vs_code) { s->vs_code->Release(); s->vs_code = NULL; }
   for (st = 0; st < 2; st++) {
      for (i = 0; i < s->cbufs[st]->size(); i++) {
         if ((*s->cbufs[st])[i].buf)
            (*s->cbufs[st])[i].buf->Release();
      }
      s->cbufs[st]->clear();
   }
   s->vars->clear();
   s->res->clear();
   for (i = 0; i < s->layouts->size(); i++) {
      if ((*s->layouts)[i].layout)
         (*s->layouts)[i].layout->Release();
   }
   s->layouts->clear();
   s->tex_slot[0] = s->tex_slot[1] = -1;
   s->max_slot[0] = s->max_slot[1] = -1;
   memset(s->std_var, 0xFF, sizeof(s->std_var));
   memset(s->smp_info, 0xFF, sizeof(s->smp_info));
}


static bool is_ident_char(char c)
{
   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}


static std::string trim_lower(const std::string &t)
{
   size_t a = 0, b = t.size();
   std::string r;
   while (a < b && (isspace((unsigned char)t[a]) || t[a] == '<' || t[a] == '(')) a++;
   while (b > a && (isspace((unsigned char)t[b - 1]) || t[b - 1] == '>' || t[b - 1] == ')')) b--;
   for (; a < b; a++)
      r += (char)tolower((unsigned char)t[a]);
   return r;
}


static int address_value(const std::string &v)
{
   if (v == "wrap") return D3D11_TEXTURE_ADDRESS_WRAP;
   if (v == "clamp") return D3D11_TEXTURE_ADDRESS_CLAMP;
   if (v == "mirror") return D3D11_TEXTURE_ADDRESS_MIRROR;
   if (v == "border") return D3D11_TEXTURE_ADDRESS_BORDER;
   if (v == "mirroronce") return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
   return -1;
}


static int filter_value(const std::string &v)
{
   if (v == "none") return 2;
   if (v == "point") return 0;
   if (v == "linear" || v == "anisotropic" || v == "pyramidalquad" || v == "gaussianquad") return 1;
   return -1;
}


/* D3D9 effects: "sampler2D s = sampler_state { Texture = <al_tex>;
 * AddressU = Wrap; MinFilter = LINEAR; ... };" - the texture it reads (so
 * al_set_shader_sampler("al_tex") reaches sampler s) and the states it sets. */
static void find_samplers(ALLEGRO_SHADER_D3D11 *s, const std::string &src)
{
   size_t pos = 0;

   s->samplers->clear();
   while ((pos = src.find("sampler_state", pos)) != std::string::npos) {
      size_t p = pos;
      size_t open, close;
      ICBM_D3D11_SAMPLER_INFO info;

      info.address_u = info.address_v = info.min = info.mag = info.mip = -1;
      /* back: '=' then the sampler's name */
      while (p > 0 && isspace((unsigned char)src[p - 1])) p--;
      if (p > 0 && src[p - 1] == '=') {
         size_t e;
         p--;
         while (p > 0 && isspace((unsigned char)src[p - 1])) p--;
         e = p;
         while (p > 0 && is_ident_char(src[p - 1])) p--;
         info.sampler = src.substr(p, e - p);
      }
      open = src.find('{', pos);
      close = (open == std::string::npos) ? std::string::npos : src.find('}', open);
      if (!info.sampler.empty() && close != std::string::npos) {
         std::string block = src.substr(open + 1, close - open - 1);
         size_t st = 0;
         /* drop // comments */
         while ((st = block.find("//", st)) != std::string::npos) {
            size_t nl = block.find('\n', st);
            block.erase(st, nl == std::string::npos ? std::string::npos : nl - st);
         }
         st = 0;
         while (st < block.size()) {
            size_t semi = block.find(';', st);
            std::string stmt = block.substr(st, semi == std::string::npos ? std::string::npos : semi - st);
            size_t eq = stmt.find('=');
            if (eq != std::string::npos) {
               std::string key = trim_lower(stmt.substr(0, eq));
               std::string raw = stmt.substr(eq + 1);
               std::string val = trim_lower(raw);
               if (key == "texture") {
                  size_t q = 0, b0;
                  while (q < raw.size() && !is_ident_char(raw[q])) q++;
                  b0 = q;
                  while (q < raw.size() && is_ident_char(raw[q])) q++;
                  info.texture = raw.substr(b0, q - b0);
               }
               else {
                  if (key == "addressu") info.address_u = address_value(val);
                  if (key == "addressv") info.address_v = address_value(val);
                  if (key == "minfilter") info.min = filter_value(val) == 2 ? 0 : filter_value(val);
                  if (key == "magfilter") info.mag = filter_value(val) == 2 ? 0 : filter_value(val);
                  if (key == "mipfilter") info.mip = filter_value(val);
               }
            }
            if (semi == std::string::npos)
               break;
            st = semi + 1;
         }
      }
      if (!info.sampler.empty()) {
         /* the same sampler twice (vertex and pixel source joined): keep one */
         bool dup = false;
         size_t k;
         for (k = 0; k < s->samplers->size(); k++) {
            if ((*s->samplers)[k].sampler == info.sampler)
               dup = true;
         }
         if (!dup)
            s->samplers->push_back(info);
      }
      pos += 13;
   }
}


static ID3DBlob *compile(ALLEGRO_SHADER_D3D11 *s, const std::string &src, const char *entry, const char *target)
{
   pD3DCompile fn = _al_d3d11_compiler();
   ID3DBlob *code = NULL, *errors = NULL;
   UINT flags = D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY | D3DCOMPILE_PACK_MATRIX_ROW_MAJOR |
      D3DCOMPILE_OPTIMIZATION_LEVEL3;
   HRESULT hr;

   hr = fn(src.c_str(), src.size(), "allegro_shader", NULL, NULL, entry, target, flags, 0, &code, &errors);
   if (FAILED(hr)) {
      const char *msg = errors ? (const char *)errors->GetBufferPointer() : "D3DCompile failed";
      ALLEGRO_ERROR("%s (%s): %s\n", entry, target, msg);
      set_log(&s->shader, msg);
      if (errors) errors->Release();
      if (code) code->Release();
      return NULL;
   }
   if (errors) errors->Release();
   return code;
}


static bool reflect(ALLEGRO_SHADER_D3D11 *s, ID3DBlob *code, int stage)
{
   ID3D11ShaderReflection *refl = NULL;
   D3D11_SHADER_DESC desc;
   UINT i, j;

   if (FAILED(reflect_fn(code->GetBufferPointer(), code->GetBufferSize(), icbm_iid_reflection, (void **)&refl)))
      return false;
   refl->GetDesc(&desc);

   for (i = 0; i < desc.BoundResources; i++) {
      D3D11_SHADER_INPUT_BIND_DESC bd;
      refl->GetResourceBindingDesc(i, &bd);
      if (bd.Type == D3D_SIT_CBUFFER) {
         ID3D11ShaderReflectionConstantBuffer *cb = refl->GetConstantBufferByName(bd.Name);
         D3D11_SHADER_BUFFER_DESC cbd;
         ICBM_D3D11_CBUF c;
         D3D11_BUFFER_DESC bdesc;
         int cb_index;

         if (FAILED(cb->GetDesc(&cbd)))
            continue;
         c.buf = NULL;
         c.slot = bd.BindPoint;
         c.dirty = true;
         c.data.assign((cbd.Size + 15) & ~15u, 0);
         memset(&bdesc, 0, sizeof(bdesc));
         bdesc.ByteWidth = (UINT)c.data.size();
         bdesc.Usage = D3D11_USAGE_DYNAMIC;
         bdesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
         bdesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
         if (FAILED(s->display->dev->CreateBuffer(&bdesc, NULL, &c.buf))) {
            refl->Release();
            return false;
         }
         cb_index = (int)s->cbufs[stage]->size();
         s->cbufs[stage]->push_back(c);

         for (j = 0; j < cbd.Variables; j++) {
            ID3D11ShaderReflectionVariable *v = cb->GetVariableByIndex(j);
            D3D11_SHADER_VARIABLE_DESC vd;
            D3D11_SHADER_TYPE_DESC td;
            ICBM_D3D11_VAR var;
            v->GetDesc(&vd);
            v->GetType()->GetDesc(&td);
            var.name = vd.Name;
            var.stage = stage;
            var.cb = cb_index;
            var.offset = vd.StartOffset;
            var.size = vd.Size;
            var.rows = td.Rows;
            var.cols = td.Columns;
            var.elements = td.Elements;
            var.cls = td.Class;
            var.type = td.Type;
            /* default values of the source (e.g. "float x = 2;") */
            if (vd.DefaultValue && vd.StartOffset + vd.Size <= cbd.Size)
               memcpy(&(*s->cbufs[stage])[cb_index].data[vd.StartOffset], vd.DefaultValue, vd.Size);
            s->vars->push_back(var);
         }
      }
      else {
         if (bd.Type == D3D_SIT_TEXTURE || bd.Type == D3D_SIT_SAMPLER) {
            ICBM_D3D11_RES r;
            r.name = bd.Name;
            r.stage = stage;
            r.type = bd.Type;
            r.slot = bd.BindPoint;
            if (r.slot < ICBM_D3D11_MAX_TEX)
               s->res->push_back(r);
         }
      }
   }
   refl->Release();
   return true;
}


/* Texture slot of `name` in `stage`: a texture of that name, the sampler a
 * D3D9 sampler_state block ties it to, or a sampler of that name. */
static int find_tex_slot(ALLEGRO_SHADER_D3D11 *s, const char *name, int stage)
{
   std::string n = name;
   size_t i;
   int pass;

   for (i = 0; i < s->samplers->size(); i++) {
      if (!(*s->samplers)[i].texture.empty() && (*s->samplers)[i].texture == n) {
         n = (*s->samplers)[i].sampler;
         break;
      }
   }
   for (pass = 0; pass < 2; pass++) {
      for (i = 0; i < s->res->size(); i++) {
         ICBM_D3D11_RES &r = (*s->res)[i];
         if (r.stage != stage || r.name != n)
            continue;
         if ((pass == 0 && r.type == D3D_SIT_TEXTURE) || (pass == 1 && r.type == D3D_SIT_SAMPLER))
            return (int)r.slot;
      }
   }
   return -1;
}


static const char *vs_target(ALLEGRO_DISPLAY_D3D11 *d)
{
   if (d->level >= D3D_FEATURE_LEVEL_11_0) return "vs_5_0";
   if (d->level >= D3D_FEATURE_LEVEL_10_1) return "vs_4_1";
   return "vs_4_0";
}


static const char *ps_target(ALLEGRO_DISPLAY_D3D11 *d)
{
   if (d->level >= D3D_FEATURE_LEVEL_11_0) return "ps_5_0";
   if (d->level >= D3D_FEATURE_LEVEL_10_1) return "ps_4_1";
   return "ps_4_0";
}


/* ---- the alpha test ------------------------------------------------ */

/* Direct3D 11 has no alpha test (Direct3D 9 applied D3DRS_ALPHATESTENABLE
 * whatever the shader). The pixel source again, its ps_main renamed and
 * called from a new ps_main that discards a pixel whose alpha (0..255, as
 * D3D9 compared it) fails the test against the reference. The test's
 * function and reference come from a constant buffer of their own (b13), so
 * the shader's own constants keep their places. Only for a ps_main that
 * returns float4 / half4, or a struct with a COLOR0 / SV_Target member. */
static bool alpha_wrapper(const std::string &src, std::string *out)
{
   size_t pos = 0;

   while ((pos = src.find("ps_main", pos)) != std::string::npos) {
      size_t q = pos + 7, open, close, depth, r, e;
      std::string ret, params, semantic, names, member;
      if ((pos > 0 && is_ident_char(src[pos - 1])) || (q < src.size() && is_ident_char(src[q]))) {
         pos = q;
         continue;
      }
      while (q < src.size() && isspace((unsigned char)src[q])) q++;
      if (q >= src.size() || src[q] != '(') {
         pos = q;
         continue;
      }
      open = q;
      depth = 0;
      for (close = open; close < src.size(); close++) {
         if (src[close] == '(') depth++;
         if (src[close] == ')' && --depth == 0) break;
      }
      if (close >= src.size())
         return false;
      q = close + 1;
      while (q < src.size() && isspace((unsigned char)src[q])) q++;
      if (q >= src.size() || (src[q] != ':' && src[q] != '{')) {
         pos = close; /* a call (the technique's compile ps_main()) */
         continue;
      }
      /* a definition: the return type before it, the semantic after it */
      r = pos;
      while (r > 0 && isspace((unsigned char)src[r - 1])) r--;
      e = r;
      while (r > 0 && is_ident_char(src[r - 1])) r--;
      ret = src.substr(r, e - r);
      if (ret != "float4" && ret != "half4") {
         /* a struct: its COLOR0 / SV_Target member */
         size_t sp = src.find("struct " + ret);
         size_t sb = sp == std::string::npos ? sp : src.find('{', sp);
         size_t se = sb == std::string::npos ? sb : src.find('}', sb);
         size_t st;
         if (se == std::string::npos)
            return false;
         st = sb + 1;
         while (st < se && member.empty()) {
            size_t semi = src.find(';', st);
            std::string decl, sem;
            size_t colon, a2, b2;
            if (semi == std::string::npos || semi > se)
               break;
            decl = src.substr(st, semi - st);
            st = semi + 1;
            colon = decl.find(':');
            if (colon == std::string::npos)
               continue;
            sem = trim_lower(decl.substr(colon + 1));
            if (sem != "color0" && sem != "color" && sem != "sv_target" && sem != "sv_target0")
               continue;
            b2 = colon;
            while (b2 > 0 && !is_ident_char(decl[b2 - 1])) b2--;
            a2 = b2;
            while (a2 > 0 && is_ident_char(decl[a2 - 1])) a2--;
            member = "." + decl.substr(a2, b2 - a2);
         }
         if (member.empty())
            return false;
      }
      {
         size_t b = src.find('{', q);
         if (b == std::string::npos)
            return false;
         semantic = src.substr(q, b - q);
      }
      params = src.substr(open + 1, close - open - 1);
      /* the parameters' names: the last identifier before a ':' or the end */
      {
         size_t st = 0;
         int n = 0;
         while (st <= params.size()) {
            size_t comma = params.find(',', st);
            std::string one = params.substr(st, comma == std::string::npos ? std::string::npos : comma - st);
            size_t colon = one.find(':');
            size_t a2, b2;
            if (colon != std::string::npos)
               one = one.substr(0, colon);
            b2 = one.size();
            while (b2 > 0 && !is_ident_char(one[b2 - 1])) b2--;
            a2 = b2;
            while (a2 > 0 && is_ident_char(one[a2 - 1])) a2--;
            if (b2 > a2 && one.substr(a2, b2 - a2) != "void") {
               if (n++)
                  names += ", ";
               names += one.substr(a2, b2 - a2);
            }
            if (comma == std::string::npos)
               break;
            st = comma + 1;
         }
      }
      *out = "#define ps_main icbm_user_ps_main\n#line 1\n" + src +
         "\n#undef ps_main\n"
         "cbuffer icbm_alpha_test : register(b13) { float4 icbm_alpha; };\n" +
         ret + " ps_main(" + params + ") " + semantic + "\n{\n"
         /* "pass" is a keyword of the effects syntax; icbm_ names keep clear of the shader's */
         "   " + ret + " icbm_c = icbm_user_ps_main(" + names + ");\n"
         "   float icbm_a = floor(saturate(icbm_c" + member + ".a) * 255.0 + 0.5), icbm_v = icbm_alpha.y;\n"
         "   int icbm_f = (int)icbm_alpha.x;\n"
         "   bool icbm_ok = icbm_f == 1 || (icbm_f == 2 && icbm_a < icbm_v) || (icbm_f == 3 && icbm_a == icbm_v) ||\n"
         "      (icbm_f == 4 && icbm_a <= icbm_v) || (icbm_f == 5 && icbm_a > icbm_v) ||\n"
         "      (icbm_f == 6 && icbm_a != icbm_v) || (icbm_f == 7 && icbm_a >= icbm_v);\n"
         "   if (!icbm_ok) discard;\n"
         "   return icbm_c;\n"
         "}\n";
      return true;
   }
   return false;
}


static bool same_constants(ALLEGRO_SHADER_D3D11 *s, ID3DBlob *code)
{
   ID3D11ShaderReflection *refl = NULL;
   D3D11_SHADER_DESC desc;
   UINT i;
   int found = 0;
   bool ok = true;

   if (FAILED(reflect_fn(code->GetBufferPointer(), code->GetBufferSize(), icbm_iid_reflection, (void **)&refl)))
      return false;
   refl->GetDesc(&desc);
   for (i = 0; ok && i < desc.BoundResources; i++) {
      D3D11_SHADER_INPUT_BIND_DESC bd;
      size_t k;
      bool match = false;
      refl->GetResourceBindingDesc(i, &bd);
      if (bd.Type == D3D_SIT_CBUFFER) {
         D3D11_SHADER_BUFFER_DESC cbd;
         if (bd.BindPoint == 13)
            continue;
         refl->GetConstantBufferByName(bd.Name)->GetDesc(&cbd);
         for (k = 0; k < s->cbufs[1]->size(); k++) {
            ICBM_D3D11_CBUF &cb = (*s->cbufs[1])[k];
            if (cb.slot == bd.BindPoint && cb.data.size() == ((cbd.Size + 15) & ~15u))
               match = true;
         }
         ok = match;
         found++;
      }
      else {
         if (bd.Type == D3D_SIT_TEXTURE || bd.Type == D3D_SIT_SAMPLER) {
            for (k = 0; k < s->res->size(); k++) {
               ICBM_D3D11_RES &r = (*s->res)[k];
               if (r.stage == 1 && r.type == bd.Type && r.slot == bd.BindPoint && r.name == bd.Name)
                  match = true;
            }
            ok = match;
         }
      }
   }
   refl->Release();
   return ok && found == (int)s->cbufs[1]->size();
}


static ID3D11PixelShader *alpha_variant(ALLEGRO_SHADER_D3D11 *s)
{
   ALLEGRO_DISPLAY_D3D11 *d = s->display;
   std::string src;
   ID3DBlob *code;

   if (s->ps_alpha_state)
      return s->ps_alpha;
   s->ps_alpha_state = -1;
   if (!alpha_wrapper(*s->ps_src, &src)) {
      ALLEGRO_WARN("alpha test: ps_main not found or not float4; the shader draws without it\n");
      return NULL;
   }
   code = compile(s, src, "ps_main", ps_target(d));
   if (!code)
      return NULL;
   if (same_constants(s, code) &&
         SUCCEEDED(d->dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &s->ps_alpha))) {
      s->ps_alpha_state = 1;
   }
   else {
      ALLEGRO_WARN("alpha test: the wrapped pixel shader differs; the shader draws without it\n");
   }
   code->Release();
   return s->ps_alpha;
}


static bool d3d11_build_shader(ALLEGRO_SHADER *shader)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   ALLEGRO_DISPLAY_D3D11 *d = s->display;
   std::string vsrc = al_cstr(shader->vertex_copy);
   std::string psrc = al_cstr(shader->pixel_copy);
   std::string def_v = al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_VERTEX_SHADER);
   std::string def_p = al_get_default_shader_source(ALLEGRO_SHADER_HLSL, ALLEGRO_PIXEL_SHADER);
   std::string vs_full, ps_full;
   ID3DBlob *vcode = NULL, *pcode = NULL;
   int st;

   if (vsrc.empty() && psrc.empty()) {
      set_log(shader, "No shader source");
      return false;
   }

   release_compiled(s);

   /* As the Direct3D 9 driver: one source, vertex part first. */
   if (vsrc.empty()) {
      vs_full = def_v;
      ps_full = psrc;
   }
   else {
      if (psrc.empty()) {
         vs_full = vsrc;
         ps_full = vsrc + "\n#line 1\n" + def_p;
      }
      else {
         vs_full = vsrc + "\n#line 1\n" + psrc;
         ps_full = vs_full;
      }
   }

   vcode = compile(s, vs_full, "vs_main", vs_target(d));
   if (!vcode)
      return false;
   pcode = compile(s, ps_full, "ps_main", ps_target(d));
   if (!pcode && psrc.empty()) {
      /* the user's VS_OUTPUT does not suit the default pixel shader */
      pcode = compile(s, def_v + "\n#line 1\n" + def_p, "ps_main", ps_target(d));
   }
   if (!pcode) {
      vcode->Release();
      return false;
   }

   if (FAILED(d->dev->CreateVertexShader(vcode->GetBufferPointer(), vcode->GetBufferSize(), NULL, &s->vs)) ||
       FAILED(d->dev->CreatePixelShader(pcode->GetBufferPointer(), pcode->GetBufferSize(), NULL, &s->ps))) {
      set_log(shader, "CreateVertexShader/CreatePixelShader failed");
      vcode->Release();
      pcode->Release();
      release_compiled(s);
      return false;
   }
   s->vs_code = vcode;
   *s->ps_src = ps_full;

   find_samplers(s, vs_full + "\n" + ps_full);
   if (!reflect(s, vcode, 0) || !reflect(s, pcode, 1)) {
      set_log(shader, "D3DReflect failed");
      pcode->Release();
      release_compiled(s);
      return false;
   }
   pcode->Release();

   {
      static const char *std_names[7] = {
         ALLEGRO_SHADER_VAR_PROJVIEW_MATRIX, ALLEGRO_SHADER_VAR_USE_TEX, ALLEGRO_SHADER_VAR_USE_TEX_MATRIX,
         ALLEGRO_SHADER_VAR_TEX_MATRIX, ALLEGRO_SHADER_VAR_ALPHA_TEST, ALLEGRO_SHADER_VAR_ALPHA_FUNCTION,
         ALLEGRO_SHADER_VAR_ALPHA_TEST_VALUE };
      int k;
      size_t i;
      for (k = 0; k < 7; k++) {
         s->std_var[k][0] = s->std_var[k][1] = -1;
         for (i = 0; i < s->vars->size(); i++) {
            if ((*s->vars)[i].name == std_names[k])
               s->std_var[k][(*s->vars)[i].stage] = (int)i;
         }
      }
   }
   for (st = 0; st < 2; st++) {
      s->tex_slot[st] = find_tex_slot(s, ALLEGRO_SHADER_VAR_TEX, st);
      if (s->tex_slot[st] < 0 && st == 1) {
         /* a shader that names its texture otherwise samples slot 0 */
         size_t i;
         for (i = 0; i < s->res->size(); i++) {
            if ((*s->res)[i].stage == 1 && (*s->res)[i].type == D3D_SIT_TEXTURE && (*s->res)[i].slot == 0)
               s->tex_slot[st] = 0;
         }
      }
      {
         /* which sampler_state block each sampler slot is */
         size_t i, k;
         for (k = 0; k < ICBM_D3D11_MAX_TEX; k++)
            s->smp_info[st][k] = -1;
         for (i = 0; i < s->res->size(); i++) {
            ICBM_D3D11_RES &r = (*s->res)[i];
            if (r.stage != st || r.type != D3D_SIT_SAMPLER)
               continue;
            for (k = 0; k < s->samplers->size(); k++) {
               if ((*s->samplers)[k].sampler == r.name)
                  s->smp_info[st][r.slot] = (int)k;
            }
         }
      }
      s->max_slot[st] = s->tex_slot[st];
      {
         size_t i;
         for (i = 0; i < s->res->size(); i++) {
            if ((*s->res)[i].stage == st && (int)(*s->res)[i].slot > s->max_slot[st])
               s->max_slot[st] = (int)(*s->res)[i].slot;
         }
      }
   }
   return true;
}


static bool d3d11_use_shader(ALLEGRO_SHADER *shader, ALLEGRO_DISPLAY *display, bool set_projview_matrix_from_display)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;
   (void)set_projview_matrix_from_display; /* set at every draw */

   if (!_al_d3d11_is_d3d11_display(display) || !s->vs || !s->ps)
      return false;
   if (d->shader != s)
      _al_d3d11_flush(d);
   d->shader = s;
   return true;
}


static void d3d11_unuse_shader(ALLEGRO_SHADER *shader, ALLEGRO_DISPLAY *display)
{
   ALLEGRO_DISPLAY_D3D11 *d = (ALLEGRO_DISPLAY_D3D11 *)display;

   if (!_al_d3d11_is_d3d11_display(display))
      return;
   if (d->shader == (ALLEGRO_SHADER_D3D11 *)shader) {
      _al_d3d11_flush(d);
      d->shader = NULL;
   }
}


static void d3d11_destroy_shader(ALLEGRO_SHADER *shader)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   ALLEGRO_SYSTEM *sys = al_get_system_driver();
   unsigned i;

   /* any display still using it goes back to its default shader */
   for (i = 0; sys && i < _al_vector_size(&sys->displays); i++) {
      ALLEGRO_DISPLAY **dp = (ALLEGRO_DISPLAY **)_al_vector_ref(&sys->displays, i);
      if (_al_d3d11_is_d3d11_display(*dp) && ((ALLEGRO_DISPLAY_D3D11 *)*dp)->shader == s) {
         _al_d3d11_flush((ALLEGRO_DISPLAY_D3D11 *)*dp);
         ((ALLEGRO_DISPLAY_D3D11 *)*dp)->shader = NULL;
      }
   }
   release_compiled(s);
   delete s->cbufs[0];
   delete s->cbufs[1];
   delete s->vars;
   delete s->res;
   delete s->samplers;
   delete s->ps_src;
   delete s->layouts;
   al_free(s);
}


static void d3d11_on_lost_device(ALLEGRO_SHADER *shader) { (void)shader; }
static void d3d11_on_reset_device(ALLEGRO_SHADER *shader) { (void)shader; }


static void flush_if_current(ALLEGRO_SHADER_D3D11 *s)
{
   if (s->display && s->display->shader == s)
      _al_d3d11_flush(s->display);
}


/* Writes `count` 4-byte values per element into every variable named `name`. */
static bool write_var(ALLEGRO_SHADER_D3D11 *s, const char *name, const void *src,
   int comps, int num_elems, bool matrix)
{
   bool found = false;
   size_t i;

   flush_if_current(s);
   for (i = 0; i < s->vars->size(); i++) {
      ICBM_D3D11_VAR &v = (*s->vars)[i];
      ICBM_D3D11_CBUF &cb = (*s->cbufs[v.stage])[v.cb];
      int n, elems;
      if (v.name != name)
         continue;
      found = true;
      elems = v.elements > 0 ? (int)v.elements : 1;
      if (num_elems > elems)
         num_elems = elems;
      if (matrix) {
         /* row-major float4x4 (or smaller), 16 bytes a row */
         UINT r;
         for (n = 0; n < num_elems; n++) {
            const float *m = (const float *)src + n * 16;
            for (r = 0; r < v.rows && r < 4; r++) {
               UINT off = v.offset + n * 16 * v.rows + r * 16;
               UINT bytes = (v.cols < 4 ? v.cols : 4) * 4;
               if (off + bytes <= cb.data.size())
                  memcpy(&cb.data[off], m + r * 4, bytes);
            }
         }
      }
      else {
         for (n = 0; n < num_elems; n++) {
            /* array elements start on a 16 byte register */
            UINT off = v.offset + (v.elements > 0 ? n * 16 : 0);
            UINT bytes = (UINT)comps * 4;
            if (off + bytes > cb.data.size())
               break;
            memcpy(&cb.data[off], (const char *)src + n * comps * 4, bytes);
         }
      }
      cb.dirty = true;
   }
   return found;
}


static bool d3d11_set_shader_sampler(ALLEGRO_SHADER *shader, const char *name, ALLEGRO_BITMAP *bitmap, int unit)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   bool found = false;
   int st;

   if (bitmap && (al_get_bitmap_flags(bitmap) & ALLEGRO_MEMORY_BITMAP)) {
      ALLEGRO_WARN("Cannot use memory bitmap for sampler\n");
      return false;
   }
   flush_if_current(s);
   for (st = 0; st < 2; st++) {
      int slot = find_tex_slot(s, name, st);
      if (slot >= 0) {
         s->user_tex[st][slot] = bitmap;
         found = true;
      }
   }
   if (!found && unit >= 0 && unit < ICBM_D3D11_MAX_TEX) {
      s->user_tex[1][unit] = bitmap;
      found = true;
   }
   return found;
}


static bool d3d11_set_shader_matrix(ALLEGRO_SHADER *shader, const char *name, const ALLEGRO_TRANSFORM *matrix)
{
   return write_var((ALLEGRO_SHADER_D3D11 *)shader, name, matrix->m, 16, 1, true);
}


static bool d3d11_set_shader_int(ALLEGRO_SHADER *shader, const char *name, int i)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   size_t k;
   float f = (float)i;

   /* an int uniform declared as float in the HLSL gets the float */
   for (k = 0; k < s->vars->size(); k++) {
      if ((*s->vars)[k].name == name && (*s->vars)[k].type == D3D_SVT_FLOAT)
         return write_var(s, name, &f, 1, 1, false);
   }
   return write_var(s, name, &i, 1, 1, false);
}


static bool d3d11_set_shader_float(ALLEGRO_SHADER *shader, const char *name, float f)
{
   return write_var((ALLEGRO_SHADER_D3D11 *)shader, name, &f, 1, 1, false);
}


static bool d3d11_set_shader_int_vector(ALLEGRO_SHADER *shader, const char *name, int elem_size, const int *i, int num_elems)
{
   return write_var((ALLEGRO_SHADER_D3D11 *)shader, name, i, elem_size, num_elems, false);
}


static bool d3d11_set_shader_float_vector(ALLEGRO_SHADER *shader, const char *name, int elem_size, const float *f, int num_elems)
{
   return write_var((ALLEGRO_SHADER_D3D11 *)shader, name, f, elem_size, num_elems, false);
}


static bool d3d11_set_shader_bool(ALLEGRO_SHADER *shader, const char *name, bool b)
{
   int i = b ? 1 : 0;
   return write_var((ALLEGRO_SHADER_D3D11 *)shader, name, &i, 1, 1, false);
}


static void set_std_var(ALLEGRO_SHADER_D3D11 *s, int sv, const void *src, UINT bytes)
{
   int st;
   for (st = 0; st < 2; st++) {
      int i = s->std_var[sv][st];
      if (i < 0)
         continue;
      ICBM_D3D11_VAR &v = (*s->vars)[i];
      ICBM_D3D11_CBUF &cb = (*s->cbufs[v.stage])[v.cb];
      UINT n = bytes < v.size ? bytes : v.size;
      if (v.offset + n <= cb.data.size() && memcmp(&cb.data[v.offset], src, n) != 0) {
         memcpy(&cb.data[v.offset], src, n);
         cb.dirty = true;
      }
   }
}


static ID3D11ShaderResourceView *srv_of(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_BITMAP *bmp)
{
   ALLEGRO_BITMAP_EXTRA_D3D11 *e;

   if (!bmp || (al_get_bitmap_flags(bmp) & ALLEGRO_MEMORY_BITMAP))
      return NULL;
   e = _al_d3d11_extra(bmp);
   if (!e || !e->srv)
      return NULL;
   if (e->mipmaps_dirty && e->mip_levels > 1 && e->rtv) {
      d->ctx->GenerateMips(e->srv);
      e->mipmaps_dirty = false;
   }
   return e->srv;
}


/* Sets the shader, its per-draw uniforms, constant buffers, textures and
 * samplers, binding only what changed. `texture` is the drawn bitmap
 * (al_tex), `tex_matrix` its texture matrix (NULL: texture coordinates as
 * they are). */
void _al_d3d11_shader_prepare_draw(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_SHADER_D3D11 *s,
   ALLEGRO_BITMAP *texture, const float *tex_matrix)
{
   ALLEGRO_DISPLAY *disp = (ALLEGRO_DISPLAY *)d;
   int use_tex = texture ? 1 : 0;
   int use_tex_matrix = tex_matrix ? 1 : 0;
   int st, slot;
   size_t i;

   set_std_var(s, ICBM_D3D11_SV_PROJVIEW, disp->projview_transform.m, 64);
   set_std_var(s, ICBM_D3D11_SV_USE_TEX, &use_tex, 4);
   set_std_var(s, ICBM_D3D11_SV_USE_TEX_MATRIX, &use_tex_matrix, 4);
   if (tex_matrix)
      set_std_var(s, ICBM_D3D11_SV_TEX_MATRIX, tex_matrix, 64);
   if (s->std_var[ICBM_D3D11_SV_ALPHA_TEST][0] >= 0 || s->std_var[ICBM_D3D11_SV_ALPHA_TEST][1] >= 0) {
      int at = disp->render_state.alpha_test ? 1 : 0;
      int af = disp->render_state.alpha_function;
      int av = disp->render_state.alpha_test_value;
      set_std_var(s, ICBM_D3D11_SV_ALPHA_TEST, &at, 4);
      set_std_var(s, ICBM_D3D11_SV_ALPHA_FUNC, &af, 4);
      set_std_var(s, ICBM_D3D11_SV_ALPHA_VAL, &av, 4);
   }

   if (d->cur_vs != s->vs) {
      d->ctx->VSSetShader(s->vs, NULL, 0);
      d->cur_vs = s->vs;
   }
   {
      ID3D11PixelShader *ps = s->ps;
      ALLEGRO_DISPLAY *disp2 = (ALLEGRO_DISPLAY *)d;
      if (disp2->render_state.alpha_test && disp2->render_state.alpha_function != ALLEGRO_RENDER_ALWAYS) {
         ID3D11PixelShader *pa = alpha_variant(s);
         if (pa) {
            float v[4] = { (float)disp2->render_state.alpha_function, (float)disp2->render_state.alpha_test_value, 0, 0 };
            ps = pa;
            if (memcmp(v, d->alpha_cb_data, sizeof(v)) != 0) {
               d->ctx->UpdateSubresource(d->alpha_cb, 0, NULL, v, 0, 0);
               memcpy(d->alpha_cb_data, v, sizeof(v));
            }
            if (d->cur_cb[1][13] != d->alpha_cb) {
               d->ctx->PSSetConstantBuffers(13, 1, &d->alpha_cb);
               d->cur_cb[1][13] = d->alpha_cb;
            }
         }
      }
      if (d->cur_ps != ps) {
         d->ctx->PSSetShader(ps, NULL, 0);
         d->cur_ps = ps;
      }
   }

   for (st = 0; st < 2; st++) {
      std::vector<ICBM_D3D11_CBUF> &cbs = *s->cbufs[st];

      for (i = 0; i < cbs.size(); i++) {
         ICBM_D3D11_CBUF &cb = cbs[i];
         if (cb.dirty) {
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(d->ctx->Map(cb.buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
               memcpy(m.pData, &cb.data[0], cb.data.size());
               d->ctx->Unmap(cb.buf, 0);
               cb.dirty = false;
            }
         }
         if (cb.slot < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT && d->cur_cb[st][cb.slot] != cb.buf) {
            if (st == 0)
               d->ctx->VSSetConstantBuffers(cb.slot, 1, &cb.buf);
            else
               d->ctx->PSSetConstantBuffers(cb.slot, 1, &cb.buf);
            d->cur_cb[st][cb.slot] = cb.buf;
         }
      }

      for (slot = 0; slot <= s->max_slot[st]; slot++) {
         ALLEGRO_BITMAP *b = s->user_tex[st][slot];
         ID3D11ShaderResourceView *srv;
         ID3D11SamplerState *smp;
         if (slot == s->tex_slot[st] && texture)
            b = texture;
         srv = srv_of(d, b);
         smp = _al_d3d11_sampler_for(d, b, s->smp_info[st][slot] >= 0 ? &(*s->samplers)[s->smp_info[st][slot]] : NULL);
         if (d->cur_srv[st][slot] != srv) {
            if (st == 0)
               d->ctx->VSSetShaderResources(slot, 1, &srv);
            else
               d->ctx->PSSetShaderResources(slot, 1, &srv);
            d->cur_srv[st][slot] = srv;
         }
         if (d->cur_smp[st][slot] != smp) {
            if (st == 0)
               d->ctx->VSSetSamplers(slot, 1, &smp);
            else
               d->ctx->PSSetSamplers(slot, 1, &smp);
            d->cur_smp[st][slot] = smp;
         }
      }
   }
}


static DXGI_FORMAT element_format(int storage, bool *ok)
{
   *ok = true;
   switch (storage) {
      case ALLEGRO_PRIM_FLOAT_1: return DXGI_FORMAT_R32_FLOAT;
      case ALLEGRO_PRIM_FLOAT_2: return DXGI_FORMAT_R32G32_FLOAT;
      case ALLEGRO_PRIM_FLOAT_3: return DXGI_FORMAT_R32G32B32_FLOAT;
      case ALLEGRO_PRIM_FLOAT_4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
      case ALLEGRO_PRIM_SHORT_2: return DXGI_FORMAT_R16G16_SINT;
      case ALLEGRO_PRIM_SHORT_4: return DXGI_FORMAT_R16G16B16A16_SINT;
      case ALLEGRO_PRIM_UBYTE_4: return DXGI_FORMAT_R8G8B8A8_UINT;
      case ALLEGRO_PRIM_NORMALIZED_UBYTE_4: return DXGI_FORMAT_R8G8B8A8_UNORM;
      case ALLEGRO_PRIM_NORMALIZED_SHORT_2: return DXGI_FORMAT_R16G16_SNORM;
      case ALLEGRO_PRIM_NORMALIZED_SHORT_4: return DXGI_FORMAT_R16G16B16A16_SNORM;
      case ALLEGRO_PRIM_NORMALIZED_USHORT_2: return DXGI_FORMAT_R16G16_UNORM;
      case ALLEGRO_PRIM_NORMALIZED_USHORT_4: return DXGI_FORMAT_R16G16B16A16_UNORM;
      case ALLEGRO_PRIM_HALF_FLOAT_2: return DXGI_FORMAT_R16G16_FLOAT;
      case ALLEGRO_PRIM_HALF_FLOAT_4: return DXGI_FORMAT_R16G16B16A16_FLOAT;
   }
   *ok = false;
   return DXGI_FORMAT_UNKNOWN;
}


/* The input layout of `decl` (NULL: ALLEGRO_VERTEX) for the shader's vertex
 * inputs, with the D3D9 driver's semantics: POSITION0, TEXCOORD0 (texture
 * coordinates), TEXCOORD1 (colour, float4), TEXCOORD2+n (user attribute n).
 * Inputs the decl lacks read zeros from stream 1. */
ID3D11InputLayout *_al_d3d11_shader_layout(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_SHADER_D3D11 *s,
   const ALLEGRO_VERTEX_DECL *decl, bool *uses_zero_stream)
{
   D3D11_INPUT_ELEMENT_DESC el[ALLEGRO_PRIM_ATTR_NUM + 16];
   int n = 0;
   size_t i;
   ID3D11ShaderReflection *refl = NULL;
   D3D11_SHADER_DESC sd;
   ICBM_D3D11_LAYOUT entry;
   bool zero = false;

   for (i = 0; i < s->layouts->size(); i++) {
      if ((*s->layouts)[i].decl == decl && (*s->layouts)[i].serial == (decl ? (uintptr_t)decl->d3d_decl : 0)) {
         *uses_zero_stream = (*s->layouts)[i].uses_zero_stream;
         return (*s->layouts)[i].layout;
      }
   }

   memset(el, 0, sizeof(el));
   if (!decl) {
      el[0].SemanticName = "POSITION"; el[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
      el[0].AlignedByteOffset = offsetof(ALLEGRO_VERTEX, x);
      el[1].SemanticName = "TEXCOORD"; el[1].SemanticIndex = 0; el[1].Format = DXGI_FORMAT_R32G32_FLOAT;
      el[1].AlignedByteOffset = offsetof(ALLEGRO_VERTEX, u);
      el[2].SemanticName = "TEXCOORD"; el[2].SemanticIndex = 1; el[2].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
      el[2].AlignedByteOffset = offsetof(ALLEGRO_VERTEX, color);
      n = 3;
   }
   else {
      const ALLEGRO_VERTEX_ELEMENT *e;
      bool ok;
      int u;

      e = &decl->elements[ALLEGRO_PRIM_POSITION];
      if (e->attribute) {
         el[n].SemanticName = "POSITION"; el[n].Format = element_format(e->storage, &ok);
         el[n].AlignedByteOffset = e->offset; n++;
      }
      e = &decl->elements[ALLEGRO_PRIM_TEX_COORD];
      if (!e->attribute)
         e = &decl->elements[ALLEGRO_PRIM_TEX_COORD_PIXEL];
      if (e->attribute) {
         el[n].SemanticName = "TEXCOORD"; el[n].SemanticIndex = 0; el[n].Format = element_format(e->storage, &ok);
         el[n].AlignedByteOffset = e->offset; n++;
      }
      e = &decl->elements[ALLEGRO_PRIM_COLOR_ATTR];
      if (e->attribute) {
         el[n].SemanticName = "TEXCOORD"; el[n].SemanticIndex = 1; el[n].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
         el[n].AlignedByteOffset = e->offset; n++;
      }
      for (u = 0; u < ALLEGRO_PRIM_MAX_USER_ATTR; u++) {
         e = &decl->elements[ALLEGRO_PRIM_USER_ATTR + u];
         if (e->attribute) {
            el[n].SemanticName = "TEXCOORD"; el[n].SemanticIndex = 2 + u; el[n].Format = element_format(e->storage, &ok);
            el[n].AlignedByteOffset = e->offset; n++;
         }
      }
   }

   /* zeros for the shader's inputs the decl does not give */
   if (SUCCEEDED(reflect_fn(s->vs_code->GetBufferPointer(), s->vs_code->GetBufferSize(),
         icbm_iid_reflection, (void **)&refl))) {
      UINT p;
      refl->GetDesc(&sd);
      for (p = 0; p < sd.InputParameters; p++) {
         D3D11_SIGNATURE_PARAMETER_DESC pd;
         bool have = false;
         int k;
         refl->GetInputParameterDesc(p, &pd);
         if (pd.SystemValueType != D3D_NAME_UNDEFINED)
            continue;
         for (k = 0; k < n; k++) {
            if (_stricmp(el[k].SemanticName, pd.SemanticName) == 0 && el[k].SemanticIndex == pd.SemanticIndex)
               have = true;
         }
         if (!have && n < (int)(sizeof(el) / sizeof(el[0]))) {
            /* a name that stays valid: the reflection's string dies with refl */
            static const char *names[] = { "POSITION", "TEXCOORD", "COLOR", "NORMAL", "BINORMAL", "TANGENT", "BLENDWEIGHT", "BLENDINDICES", "PSIZE", "FOG" };
            const char *name = NULL;
            int q;
            for (q = 0; q < (int)(sizeof(names) / sizeof(names[0])); q++) {
               if (_stricmp(names[q], pd.SemanticName) == 0)
                  name = names[q];
            }
            if (!name)
               continue;
            el[n].SemanticName = name;
            el[n].SemanticIndex = pd.SemanticIndex;
            el[n].Format = DXGI_FORMAT_R32_FLOAT;  /* reads (0, 0, 0, 1) */
            el[n].InputSlot = 1;
            el[n].AlignedByteOffset = 0;
            n++;
            zero = true;
         }
      }
      refl->Release();
   }

   entry.decl = decl;
   entry.serial = decl ? (uintptr_t)decl->d3d_decl : 0;
   entry.layout = NULL;
   entry.uses_zero_stream = zero;
   if (FAILED(d->dev->CreateInputLayout(el, n, s->vs_code->GetBufferPointer(), s->vs_code->GetBufferSize(), &entry.layout))) {
      ALLEGRO_ERROR("CreateInputLayout failed for a vertex declaration (%d elements)\n", n);
      entry.layout = NULL;
   }
   s->layouts->push_back(entry);
   *uses_zero_stream = zero;
   return entry.layout;
}

/* vim: set sts=3 sw=3 et: */
