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
static unsigned name_hash(const char *name);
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
   s->bindings = new std::vector<ICBM_D3D11_BINDING>();
   s->bind_names = new std::vector<std::string>();
   s->user_bmp = new std::vector<ALLEGRO_BITMAP *>();
   s->ps_src = new std::string();
   s->layouts = new std::vector<ICBM_D3D11_LAYOUT>();
   s->vs_vars = new std::vector<ICBM_D3D11_VSVAR>();
   s->vs_src = new std::string();
   s->drawn = -1;
   s->drawn_guess = false;
   memset(s->std_var, 0xFF, sizeof(s->std_var));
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
   for (i = 0; i < s->vs_vars->size(); i++) {
      if ((*s->vs_vars)[i].vs)
         (*s->vs_vars)[i].vs->Release();
      if ((*s->vs_vars)[i].code)
         (*s->vs_vars)[i].code->Release();
   }
   s->vs_vars->clear();
   s->vs_src->clear();
   s->drawn = -1;
   s->drawn_guess = false;
   memset(s->std_var, 0xFF, sizeof(s->std_var));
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
         /* "s : register(s1) = sampler_state": past the register to the name
          * (flat_range_f's RangeDataSampler) */
         if (p > 0 && src[p - 1] == ')') {
            int depth = 0;
            while (p > 0) {
               char c = src[--p];
               if (c == ')') depth++;
               if (c == '(' && --depth == 0) break;
            }
            while (p > 0 && isspace((unsigned char)src[p - 1])) p--;
            while (p > 0 && is_ident_char(src[p - 1])) p--;   /* register */
            while (p > 0 && isspace((unsigned char)src[p - 1])) p--;
            if (p > 0 && src[p - 1] == ':') p--;
            while (p > 0 && isspace((unsigned char)src[p - 1])) p--;
         }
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
         {
            HRESULT hr = s->display->dev->CreateBuffer(&bdesc, NULL, &c.buf);
            if (FAILED(hr)) {
               /* a removed device: the shader is kept without its buffers
                * (nothing draws until the display is made again) */
               _al_d3d11_check_removed(s->display, hr, "CreateBuffer (constants)");
               c.buf = NULL;
               if (!s->display->removed) {
                  refl->Release();
                  return false;
               }
            }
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
            var.hash = name_hash(vd.Name);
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


/* The bind_names index of `name`: the sampler a D3D9 sampler_state block
 * ties that texture variable to, or a texture or sampler of that name. -1:
 * the shader has none. */
static int resolve_name(ALLEGRO_SHADER_D3D11 *s, const char *name)
{
   std::string n = name;
   size_t i;

   for (i = 0; i < s->samplers->size(); i++) {
      if (!(*s->samplers)[i].texture.empty() && (*s->samplers)[i].texture == n) {
         n = (*s->samplers)[i].sampler;
         break;
      }
   }
   for (i = 0; i < s->bind_names->size(); i++) {
      if ((*s->bind_names)[i] == n)
         return (int)i;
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


/* ---- VPOS ------------------------------------------------------------ */

struct ICBM_PS_PARAM
{
   std::string text, type, name, semantic;  /* semantic upper case */
};

static std::string trim(const std::string &t)
{
   size_t a = 0, b = t.size();
   while (a < b && isspace((unsigned char)t[a])) a++;
   while (b > a && isspace((unsigned char)t[b - 1])) b--;
   return t.substr(a, b - a);
}

/* The definition of ps_main (not a call such as the technique's compile
 * ps_main()): where its name is, its return type, parameters and what
 * follows them up to the body (the return semantic). */
static bool find_entry(const std::string &src, const char *entry, size_t *name_pos, std::string *ret,
   std::string *params, std::string *semantic)
{
   size_t pos = 0, len = strlen(entry);

   while ((pos = src.find(entry, pos)) != std::string::npos) {
      size_t q = pos + len, open, close, depth = 0, r, e, b;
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
      for (close = open; close < src.size(); close++) {
         if (src[close] == '(') depth++;
         if (src[close] == ')' && --depth == 0) break;
      }
      if (close >= src.size())
         return false;
      q = close + 1;
      while (q < src.size() && isspace((unsigned char)src[q])) q++;
      if (q >= src.size() || (src[q] != ':' && src[q] != '{')) {
         pos = close;
         continue;
      }
      b = src.find('{', q);
      if (b == std::string::npos)
         return false;
      r = pos;
      while (r > 0 && isspace((unsigned char)src[r - 1])) r--;
      e = r;
      while (r > 0 && is_ident_char(src[r - 1])) r--;
      *name_pos = pos;
      *ret = src.substr(r, e - r);
      *params = src.substr(open + 1, close - open - 1);
      *semantic = src.substr(q, b - q);
      return true;
   }
   return false;
}

static bool find_ps_main(const std::string &src, size_t *name_pos, std::string *ret, std::string *params,
   std::string *semantic)
{
   return find_entry(src, "ps_main", name_pos, ret, params, semantic);
}

static std::vector<ICBM_PS_PARAM> split_params(const std::string &params)
{
   std::vector<ICBM_PS_PARAM> out;
   size_t st = 0;

   while (st <= params.size()) {
      size_t comma = params.find(',', st);
      ICBM_PS_PARAM p;
      std::string decl;
      size_t colon, a, b, k;
      p.text = trim(params.substr(st, comma == std::string::npos ? std::string::npos : comma - st));
      decl = p.text;
      colon = decl.find(':');
      if (colon != std::string::npos) {
         p.semantic = trim(decl.substr(colon + 1));
         for (k = 0; k < p.semantic.size(); k++)
            p.semantic[k] = (char)toupper((unsigned char)p.semantic[k]);
         decl = decl.substr(0, colon);
      }
      b = decl.size();
      while (b > 0 && !is_ident_char(decl[b - 1])) b--;
      a = b;
      while (a > 0 && is_ident_char(decl[a - 1])) a--;
      p.name = decl.substr(a, b - a);
      p.type = trim(decl.substr(0, a));
      /* drop in / uniform qualifiers from the type */
      if (p.type.compare(0, 3, "in ") == 0)
         p.type = trim(p.type.substr(3));
      if (!p.text.empty() && p.name != "void")
         out.push_back(p);
      if (comma == std::string::npos)
         break;
      st = comma + 1;
   }
   return out;
}

/* The member of `type` (a struct in src) with a position semantic, "" if none. */
static std::string position_member(const std::string &src, const std::string &type)
{
   size_t sp = src.find("struct " + type), sb, se, st;
   if (sp == std::string::npos)
      return "";
   sb = src.find('{', sp);
   se = sb == std::string::npos ? sb : src.find('}', sb);
   if (se == std::string::npos)
      return "";
   st = sb + 1;
   while (st < se) {
      size_t semi = src.find(';', st);
      std::vector<ICBM_PS_PARAM> m;
      if (semi == std::string::npos || semi > se)
         break;
      m = split_params(src.substr(st, semi - st));
      st = semi + 1;
      if (m.size() == 1 && (m[0].semantic == "POSITION" || m[0].semantic == "POSITION0" || m[0].semantic == "SV_POSITION"))
         return m[0].name;
   }
   return "";
}

/* D3D9's VPOS is the pixel's top-left corner; in compatibility mode it is
 * SV_Position (the pixel's centre), and a ps_main that also takes the vertex
 * output struct with its POSITION has SV_Position twice (error X4574;
 * D3D9's compiler dropped POSITION from a pixel shader's inputs). So the pixel
 * stage is compiled from the source with ps_main renamed, called from a new
 * ps_main without the VPOS parameter that passes the position less half a
 * pixel: the struct's own, or an SV_Position input of its own. */
static bool vpos_fix(const std::string &src, std::string *out)
{
   size_t name_pos;
   std::string ret, params, semantic, newparams, args, pos_expr, vpos_type;
   std::vector<ICBM_PS_PARAM> p;
   size_t i;
   int vpos = -1;

   if (!find_ps_main(src, &name_pos, &ret, &params, &semantic))
      return false;
   p = split_params(params);
   for (i = 0; i < p.size(); i++) {
      if (p[i].semantic == "VPOS")
         vpos = (int)i;
   }
   if (vpos < 0)
      return false;
   for (i = 0; i < p.size() && pos_expr.empty(); i++) {
      std::string member;
      if ((int)i == vpos)
         continue;
      if (p[i].semantic == "POSITION" || p[i].semantic == "POSITION0" || p[i].semantic == "SV_POSITION")
         pos_expr = p[i].name;
      else {
         member = position_member(src, p[i].type);
         if (!member.empty())
            pos_expr = p[i].name + "." + member;
      }
   }
   for (i = 0; i < p.size(); i++) {
      if ((int)i == vpos)
         continue;
      if (!newparams.empty())
         newparams += ", ";
      newparams += p[i].text;
   }
   if (pos_expr.empty()) {
      if (!newparams.empty())
         newparams += ", ";
      newparams += "float4 icbm_pos : SV_Position";
      pos_expr = "icbm_pos";
   }
   vpos_type = p[vpos].type;
   for (i = 0; i < p.size(); i++) {
      if (i)
         args += ", ";
      if ((int)i == vpos) {
         if (vpos_type == "float4" || vpos_type == "half4")
            args += "float4(" + pos_expr + ".xy - 0.5, " + pos_expr + ".zw)";
         else
            args += "(" + pos_expr + ".xy - 0.5)";
      }
      else {
         args += p[i].name;
      }
   }
   *out = src.substr(0, name_pos) + "icbm_vpos_ps_main" + src.substr(name_pos + 7) +
      "\n" + ret + " ps_main(" + newparams + ") " + semantic + "\n{\n"
      "   return icbm_vpos_ps_main(" + args + ");\n"
      "}\n";
   return true;
}


/* ---- linkage by semantic ------------------------------------------- */

/* Direct3D 9 joined the vertex stage's outputs to the pixel stage's inputs
 * by semantic; Direct3D 11 needs them in the same registers. flat_range_f's
 * PS_INPUT (TEXCOORD0 alone) against flat_range_v's VS_OUTPUT (POSITION0,
 * TEXCOORD0): TEXCOORD0 in another register, the draw refused. When the
 * reflected signatures do not line up, the pixel stage is compiled with
 * ps_main renamed, called from a new ps_main that takes the vertex stage's
 * output struct itself and fills the pixel stage's inputs from it by
 * semantic (vectors cut or padded with 0, inputs it lacks 0). */

static std::string norm_semantic(const std::string &s)
{
   std::string n = s;
   size_t k;
   for (k = 0; k < n.size(); k++)
      n[k] = (char)toupper((unsigned char)n[k]);
   if (n == "POSITION" || n == "POSITION0" || n == "SV_POSITION" || n == "SV_POSITION0")
      return "SV_POSITION0";
   if (!n.empty() && !isdigit((unsigned char)n[n.size() - 1]))
      n += "0";
   return n;
}

static std::vector<ICBM_PS_PARAM> struct_members(const std::string &src, const std::string &type)
{
   std::vector<ICBM_PS_PARAM> out;
   size_t sp = 0, sb, se, st;

   /* "struct TYPE" as a whole word */
   for (;;) {
      sp = src.find("struct " + type, sp);
      if (sp == std::string::npos)
         return out;
      if (sp + 7 + type.size() >= src.size() || !is_ident_char(src[sp + 7 + type.size()]))
         break;
      sp++;
   }
   sb = src.find('{', sp);
   se = sb == std::string::npos ? sb : src.find('}', sb);
   if (se == std::string::npos)
      return out;
   st = sb + 1;
   while (st < se) {
      size_t semi = src.find(';', st);
      std::vector<ICBM_PS_PARAM> m;
      std::string decl;
      size_t cm;
      if (semi == std::string::npos || semi > se)
         break;
      decl = src.substr(st, semi - st);
      st = semi + 1;
      /* drop // comments before the member */
      while ((cm = decl.find("//")) != std::string::npos) {
         size_t nl = decl.find('\n', cm);
         decl.erase(cm, nl == std::string::npos ? std::string::npos : nl - cm);
      }
      m = split_params(decl);
      if (m.size() == 1 && !m[0].semantic.empty())
         out.push_back(m[0]);
   }
   return out;
}

static int type_size(const std::string &t)
{
   char c = t.empty() ? 0 : t[t.size() - 1];
   return (c >= '1' && c <= '4') ? c - '0' : 1;
}

static std::string convert_value(const std::string &expr, int from_n, const std::string &to_type, int to_n)
{
   static const char *swz[] = { "", ".x", ".xy", ".xyz", "" };
   std::string r;
   int k;
   if (to_n <= from_n)
      return to_n == from_n ? expr : expr + swz[to_n];
   r = to_type + "(" + expr;
   for (k = from_n; k < to_n; k++)
      r += ", 0";
   return r + ")";
}

static const ICBM_PS_PARAM *member_by_semantic(const std::vector<ICBM_PS_PARAM> &m, const std::string &semantic)
{
   std::string n = norm_semantic(semantic);
   size_t i;
   for (i = 0; i < m.size(); i++) {
      if (norm_semantic(m[i].semantic) == n)
         return &m[i];
   }
   return NULL;
}

static bool link_fix(const std::string &src, std::string *out)
{
   size_t vpos, ppos, i, k;
   std::string vret, vparams, vsem, pret, pparams, psem, body, args;
   std::vector<ICBM_PS_PARAM> vout, p;

   if (!find_entry(src, "vs_main", &vpos, &vret, &vparams, &vsem))
      return false;
   vout = struct_members(src, vret);
   if (vout.empty() || !find_ps_main(src, &ppos, &pret, &pparams, &psem))
      return false;
   p = split_params(pparams);
   for (i = 0; i < p.size(); i++) {
      std::vector<ICBM_PS_PARAM> m;
      char local[32];
      if (i)
         args += ", ";
      if (p[i].type == vret) {
         args += "icbm_vs_out";
         continue;
      }
      m = p[i].semantic.empty() ? struct_members(src, p[i].type) : std::vector<ICBM_PS_PARAM>();
      if (!m.empty()) {
         snprintf(local, sizeof local, "icbm_in%d", (int)i);
         body += "   " + p[i].type + " " + local + " = (" + p[i].type + ")0;\n";
         for (k = 0; k < m.size(); k++) {
            const ICBM_PS_PARAM *v = member_by_semantic(vout, m[k].semantic);
            if (v)
               body += "   " + std::string(local) + "." + m[k].name + " = " +
                  convert_value("icbm_vs_out." + v->name, type_size(v->type), m[k].type, type_size(m[k].type)) + ";\n";
         }
         args += local;
      }
      else {
         const ICBM_PS_PARAM *v = member_by_semantic(vout, p[i].semantic);
         if (v)
            args += convert_value("icbm_vs_out." + v->name, type_size(v->type), p[i].type, type_size(p[i].type));
         else
            args += "(" + p[i].type + ")0";
      }
   }
   *out = src.substr(0, ppos) + "icbm_link_ps_main" + src.substr(ppos + 7) +
      "\n" + pret + " ps_main(" + vret + " icbm_vs_out) " + psem + "\n{\n" + body +
      "   return icbm_link_ps_main(" + args + ");\n"
      "}\n";
   return true;
}

/* The pixel stage reads an input the vertex stage does not write in the
 * same register. */
static bool linkage_mismatch(ID3DBlob *vcode, ID3DBlob *pcode)
{
   ID3D11ShaderReflection *vr = NULL, *pr = NULL;
   D3D11_SHADER_DESC vd, pd;
   bool bad = false;
   UINT i, j;

   if (FAILED(reflect_fn(vcode->GetBufferPointer(), vcode->GetBufferSize(), icbm_iid_reflection, (void **)&vr)))
      return false;
   if (FAILED(reflect_fn(pcode->GetBufferPointer(), pcode->GetBufferSize(), icbm_iid_reflection, (void **)&pr))) {
      vr->Release();
      return false;
   }
   vr->GetDesc(&vd);
   pr->GetDesc(&pd);
   for (i = 0; i < pd.InputParameters && !bad; i++) {
      D3D11_SIGNATURE_PARAMETER_DESC in;
      bool found = false;
      pr->GetInputParameterDesc(i, &in);
      if (in.SystemValueType != D3D_NAME_UNDEFINED)
         continue;
      for (j = 0; j < vd.OutputParameters; j++) {
         D3D11_SIGNATURE_PARAMETER_DESC o;
         vr->GetOutputParameterDesc(j, &o);
         if (_stricmp(o.SemanticName, in.SemanticName) == 0 && o.SemanticIndex == in.SemanticIndex) {
            found = true;
            if (o.Register != in.Register)
               bad = true;
         }
      }
      if (!found)
         bad = true;
   }
   vr->Release();
   pr->Release();
   return bad;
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


static bool same_constants(ALLEGRO_SHADER_D3D11 *s, ID3DBlob *code, int stage)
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
         for (k = 0; k < s->cbufs[stage]->size(); k++) {
            ICBM_D3D11_CBUF &cb = (*s->cbufs[stage])[k];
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
               if (r.stage == stage && r.type == bd.Type && r.slot == bd.BindPoint && r.name == bd.Name)
                  match = true;
            }
            ok = match;
         }
      }
   }
   refl->Release();
   return ok && found == (int)s->cbufs[stage]->size();
}


/* The type of an input taken as an integer: "int2" for float2 and so on
 * ("int" or "uint" given), the original's component count kept. */
static std::string int_type(const std::string &type, const char *base)
{
   std::string t = trim(type);
   char last = t.empty() ? 0 : t[t.size() - 1];
   if (last >= '1' && last <= '4')
      return std::string(base) + last;
   return base;
}

/* vs_main wrapped so that the inputs named in `ints` (normalized semantic ->
 * "int" / "uint") come in as integers and go to the user's vs_main as the
 * floats of their values, as D3D9's SHORT2/SHORT4/UBYTE4 did. Inputs as
 * parameters with semantics or in a struct parameter. */
static bool int_input_wrapper(const std::string &src, const std::vector<std::pair<std::string, std::string> > &ints,
   std::string *out)
{
   size_t name_pos, i, k, j;
   std::string ret, params, semantic, members, fill, args;
   std::vector<ICBM_PS_PARAM> p;
   int m = 0;
   char num[32];

   if (!find_entry(src, "vs_main", &name_pos, &ret, &params, &semantic))
      return false;
   p = split_params(params);
   for (i = 0; i < p.size(); i++) {
      std::vector<ICBM_PS_PARAM> sm;
      bool direct = !p[i].semantic.empty();
      if (direct)
         sm.push_back(p[i]);
      else {
         sm = struct_members(src, p[i].type);
         if (sm.empty())
            return false;
         snprintf(num, sizeof(num), "%d", (int)i);
         fill += "   " + p[i].type + " icbm_p" + num + ";\n";
      }
      for (k = 0; k < sm.size(); k++) {
         std::string type = sm[k].type, sem = norm_semantic(sm[k].semantic), name;
         if (sm[k].semantic.empty())
            return false;
         for (j = 0; j < ints.size(); j++) {
            if (ints[j].first == sem)
               type = int_type(sm[k].type, ints[j].second.c_str());
         }
         snprintf(num, sizeof(num), "icbm_m%d", m++);
         name = num;
         members += "   " + type + " " + name + " : " + sm[k].semantic + ";\n";
         if (direct)
            args += std::string(args.empty() ? "" : ", ") + "(" + sm[k].type + ")icbm_in." + name;
         else {
            snprintf(num, sizeof(num), "%d", (int)i);
            fill += "   icbm_p" + std::string(num) + "." + sm[k].name + " = (" + sm[k].type + ")icbm_in." + name + ";\n";
         }
      }
      if (!direct) {
         snprintf(num, sizeof(num), "%d", (int)i);
         args += std::string(args.empty() ? "" : ", ") + "icbm_p" + num;
      }
   }
   *out = "#define vs_main icbm_user_vs_main\n" + src + "\n#undef vs_main\nstruct icbm_vs_in\n{\n" + members + "};\n" +
      ret + " vs_main(icbm_vs_in icbm_in) " + trim(semantic) + "\n{\n" + fill + "   return icbm_user_vs_main(" + args + ");\n}\n";
   return true;
}

/* The vertex stage for these integer inputs (made once per kind), NULL: the
 * plain one (the variant could not be made). *code: its bytecode for the
 * input layout. */
static ID3D11VertexShader *int_variant(ALLEGRO_SHADER_D3D11 *s, const std::vector<std::pair<std::string, std::string> > &ints,
   ID3DBlob **code)
{
   ALLEGRO_DISPLAY_D3D11 *d = s->display;
   std::string key, src;
   ICBM_D3D11_VSVAR v;
   size_t i;

   for (i = 0; i < ints.size(); i++)
      key += ints[i].first + "=" + ints[i].second + ";";
   for (i = 0; i < s->vs_vars->size(); i++) {
      if ((*s->vs_vars)[i].key == key) {
         *code = (*s->vs_vars)[i].code;
         return (*s->vs_vars)[i].vs;
      }
   }
   v.key = key;
   v.vs = NULL;
   v.code = NULL;
   if (int_input_wrapper(*s->vs_src, ints, &src)) {
      v.code = compile(s, src, "vs_main", vs_target(d));
      if (v.code && (!same_constants(s, v.code, 0) ||
            FAILED(d->dev->CreateVertexShader(v.code->GetBufferPointer(), v.code->GetBufferSize(), NULL, &v.vs)))) {
         v.code->Release();
         v.code = NULL;
         v.vs = NULL;
      }
   }
   if (!v.vs)
      ALLEGRO_WARN("integer vertex inputs (%s): vs_main could not be wrapped; they read as raw bits\n", key.c_str());
   s->vs_vars->push_back(v);
   *code = v.code;
   return v.vs;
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
   if (same_constants(s, code, 1) &&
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
   if (ps_full.find("VPOS") != std::string::npos) {
      std::string fixed;
      if (vpos_fix(ps_full, &fixed))
         ps_full = fixed;
   }
   pcode = compile(s, ps_full, "ps_main", ps_target(d));
   if (!pcode && psrc.empty()) {
      /* the user's VS_OUTPUT does not suit the default pixel shader */
      pcode = compile(s, def_v + "\n#line 1\n" + def_p, "ps_main", ps_target(d));
   }
   if (!pcode) {
      vcode->Release();
      return false;
   }
   if (!vsrc.empty() && !psrc.empty() && linkage_mismatch(vcode, pcode)) {
      std::string fixed;
      if (link_fix(ps_full, &fixed)) {
         ID3DBlob *again = compile(s, fixed, "ps_main", ps_target(d));
         if (again) {
            pcode->Release();
            pcode = again;
            ps_full = fixed;
         }
      }
      else {
         ALLEGRO_WARN("vertex and pixel stages do not line up, and ps_main could not be wrapped\n");
      }
   }

   {
      HRESULT hr = d->dev->CreateVertexShader(vcode->GetBufferPointer(), vcode->GetBufferSize(), NULL, &s->vs);
      if (SUCCEEDED(hr))
         hr = d->dev->CreatePixelShader(pcode->GetBufferPointer(), pcode->GetBufferSize(), NULL, &s->ps);
      if (FAILED(hr)) {
         _al_d3d11_check_removed(d, hr, "CreateVertexShader/CreatePixelShader");
         if (!d->removed) {
            set_log(shader, "CreateVertexShader/CreatePixelShader failed");
            vcode->Release();
            pcode->Release();
            release_compiled(s);
            return false;
         }
         /* the device removed: the shader builds without its GPU objects, so
          * a program that stops on a failed build goes on until it makes the
          * display again (nothing draws on this one any more) */
         if (s->vs) { s->vs->Release(); s->vs = NULL; }
         if (s->ps) { s->ps->Release(); s->ps = NULL; }
      }
   }
   s->vs_code = vcode;
   *s->ps_src = ps_full;
   *s->vs_src = vs_full;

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
   /* the textures by name, their texture and sampler slots per stage */
   s->bindings->clear();
   s->bind_names->clear();
   s->user_bmp->clear();
   {
      size_t i, k;
      for (i = 0; i < s->res->size(); i++) {
         ICBM_D3D11_RES &r = (*s->res)[i];
         int ni = -1;
         ICBM_D3D11_BINDING *bd = NULL;
         for (k = 0; k < s->bind_names->size(); k++) {
            if ((*s->bind_names)[k] == r.name)
               ni = (int)k;
         }
         if (ni < 0) {
            ni = (int)s->bind_names->size();
            s->bind_names->push_back(r.name);
            s->user_bmp->push_back(NULL);
         }
         for (k = 0; k < s->bindings->size(); k++) {
            if ((*s->bindings)[k].stage == r.stage && (*s->bindings)[k].name == ni)
               bd = &(*s->bindings)[k];
         }
         if (!bd) {
            ICBM_D3D11_BINDING nb;
            nb.stage = r.stage;
            nb.name = ni;
            nb.tex_slot = nb.smp_slot = nb.info = -1;
            for (k = 0; k < s->samplers->size(); k++) {
               if ((*s->samplers)[k].sampler == r.name)
                  nb.info = (int)k;
            }
            s->bindings->push_back(nb);
            bd = &s->bindings->back();
         }
         if (r.type == D3D_SIT_TEXTURE)
            bd->tex_slot = (int)r.slot;
         else
            bd->smp_slot = (int)r.slot;
      }
      s->drawn = resolve_name(s, ALLEGRO_SHADER_VAR_TEX);
      s->drawn_guess = false;
      if (s->drawn < 0) {
         /* no al_tex: Direct3D 9 put the drawn bitmap in stage 0, which the
          * effect's own texture of sampler register 0 took over */
         for (k = 0; k < s->bindings->size(); k++) {
            ICBM_D3D11_BINDING &bd2 = (*s->bindings)[k];
            if (bd2.stage == 1 && (bd2.smp_slot == 0 || (bd2.smp_slot < 0 && bd2.tex_slot == 0))) {
               s->drawn = bd2.name;
               s->drawn_guess = true;
            }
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

   if (!_al_d3d11_is_d3d11_display(display) || ((!s->vs || !s->ps) && !d->removed))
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
   delete s->bindings;
   delete s->bind_names;
   delete s->user_bmp;
   delete s->ps_src;
   delete s->layouts;
   delete s->vs_vars;
   delete s->vs_src;
   al_free(s);
}


static void d3d11_on_lost_device(ALLEGRO_SHADER *shader) { (void)shader; }
static void d3d11_on_reset_device(ALLEGRO_SHADER *shader) { (void)shader; }


/* FNV-1a */
static unsigned name_hash(const char *name)
{
   unsigned h = 2166136261u;
   for (; *name; name++)
      h = (h ^ (unsigned char)*name) * 16777619u;
   return h;
}


static void flush_if_current(ALLEGRO_SHADER_D3D11 *s)
{
   if (s->display && s->display->shader == s)
      _al_d3d11_flush(s->display);
}


/* Writes `count` 4-byte values per element into every variable named `name`.
 * The game sets the same values again and again, and on whatever shader is
 * current: the batched vertices are flushed and the buffer marked for upload
 * only when a value changes (D3D9's effect did no work for those either). */
static bool write_var(ALLEGRO_SHADER_D3D11 *s, const char *name, const void *src,
   int comps, int num_elems, bool matrix)
{
   bool found = false, flushed = false;
   unsigned h = name_hash(name);
   size_t i;

   for (i = 0; i < s->vars->size(); i++) {
      ICBM_D3D11_VAR &v = (*s->vars)[i];
      int n, elems, count;
      if (v.hash != h || v.name != name)
         continue;
      ICBM_D3D11_CBUF &cb = (*s->cbufs[v.stage])[v.cb];
      found = true;
      elems = v.elements > 0 ? (int)v.elements : 1;
      count = num_elems > elems ? elems : num_elems;
      for (n = 0; n < count; n++) {
         UINT r, rows = matrix ? (v.rows < 4 ? v.rows : 4) : 1;
         for (r = 0; r < rows; r++) {
            UINT off, bytes;
            const char *from;
            if (matrix) {
               /* row-major float4x4 (or smaller), 16 bytes a row */
               off = v.offset + n * 16 * v.rows + r * 16;
               bytes = (v.cols < 4 ? v.cols : 4) * 4;
               from = (const char *)((const float *)src + n * 16 + r * 4);
            }
            else {
               /* array elements start on a 16 byte register; no more than
                * the variable's own components (ICBM sets a float2 from 3
                * floats: the third went into the next variable, D3D9's
                * effect dropped it) */
               UINT limit = (v.elements > 0 || v.rows <= 1) ? v.cols * 4 : v.size;
               off = v.offset + (v.elements > 0 ? n * 16 : 0);
               bytes = (UINT)comps * 4;
               if (bytes > limit)
                  bytes = limit;
               from = (const char *)src + n * comps * 4;
            }
            if (off + bytes > cb.data.size())
               break;
            if (memcmp(&cb.data[off], from, bytes) == 0)
               continue;
            if (!flushed) {
               flush_if_current(s);
               flushed = true;
            }
            memcpy(&cb.data[off], from, bytes);
            cb.dirty = true;
         }
      }
   }
   return found;
}


static bool d3d11_set_shader_sampler(ALLEGRO_SHADER *shader, const char *name, ALLEGRO_BITMAP *bitmap, int unit)
{
   ALLEGRO_SHADER_D3D11 *s = (ALLEGRO_SHADER_D3D11 *)shader;
   bool found = false;

   if (bitmap && (al_get_bitmap_flags(bitmap) & ALLEGRO_MEMORY_BITMAP)) {
      ALLEGRO_WARN("Cannot use memory bitmap for sampler\n");
      return false;
   }
   {
      int ni = resolve_name(s, name);
      if (ni >= 0) {
         flush_if_current(s);
         (*s->user_bmp)[ni] = bitmap;
         found = true;
      }
   }
   /* a name the shader does not have binds nothing (D3D9's effect ignored it;
    * the game sets its samplers on whatever shader is current) */
   (void)unit;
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


/* Diagnostics: with ICBM_D3D11_DUMP=<variable name> in the environment, a
 * shader having that variable writes its variables (the values its next draw
 * uses), its bindings and the drawn bitmap to d3d11_dump.txt in the working
 * folder, at its first draw and then at most every 15 seconds, 8 times. */
static void dump_shader(ALLEGRO_DISPLAY_D3D11 *d, ALLEGRO_SHADER_D3D11 *s, ALLEGRO_BITMAP *texture)
{
   static int state = -1;          /* -1 not read, 0 off, 1 on */
   static char want[128];
   static double next_time[2] = { 0, 0 };
   static int count = 0;
   size_t i;
   int st;
   FILE *f;
   (void)d;

   if (state < 0) {
      const char *e = getenv("ICBM_D3D11_DUMP");
      state = (e && *e) ? 1 : 0;
      if (state)
         snprintf(want, sizeof(want), "%s", e);
   }
   if (state == 0 || count >= 8)
      return;
   for (i = 0; i < s->vars->size(); i++) {
      if ((*s->vars)[i].name == want)
         break;
   }
   if (i == s->vars->size())
      return;
   if (al_get_time() < next_time[0])
      return;
   next_time[0] = al_get_time() + 15.0;
   count++;
   f = fopen("d3d11_dump.txt", "a");
   if (!f)
      return;
   fprintf(f, "=== dump %d at %.1f s, shader %p, drawn bitmap %p", count, al_get_time(), (void *)s, (void *)texture);
   if (texture)
      fprintf(f, " %dx%d format %d", al_get_bitmap_width(texture), al_get_bitmap_height(texture), al_get_bitmap_format(texture));
   fprintf(f, ", alpha test %d func %d value %d\n", ((ALLEGRO_DISPLAY *)d)->render_state.alpha_test,
      ((ALLEGRO_DISPLAY *)d)->render_state.alpha_function, ((ALLEGRO_DISPLAY *)d)->render_state.alpha_test_value);
   for (i = 0; i < s->vars->size(); i++) {
      ICBM_D3D11_VAR &v = (*s->vars)[i];
      ICBM_D3D11_CBUF &cb = (*s->cbufs[v.stage])[v.cb];
      UINT n, words = v.size / 4;
      if (words > 24)
         words = 24;
      fprintf(f, "%s %s cb%u+%u size %u %ux%u[%u] type %d:", v.stage ? "ps" : "vs", v.name.c_str(), cb.slot, v.offset,
         v.size, v.rows, v.cols, v.elements, (int)v.type);
      for (n = 0; n < words && v.offset + n * 4 + 4 <= cb.data.size(); n++) {
         float fv;
         int iv;
         memcpy(&fv, &cb.data[v.offset + n * 4], 4);
         memcpy(&iv, &cb.data[v.offset + n * 4], 4);
         if (v.type == D3D_SVT_FLOAT)
            fprintf(f, " %g", fv);
         else
            fprintf(f, " %d", iv);
      }
      fprintf(f, "%s\n", cb.dirty ? " (dirty)" : "");
   }
   for (st = 0; st < 2; st++) {
      for (i = 0; i < s->bindings->size(); i++) {
         ICBM_D3D11_BINDING &bd = (*s->bindings)[i];
         ALLEGRO_BITMAP *b;
         if (bd.stage != st)
            continue;
         b = (*s->user_bmp)[bd.name];
         if (bd.name == s->drawn && texture && !(s->drawn_guess && b))
            b = texture;
         fprintf(f, "%s bind %s t%d s%d info %d bitmap %p", st ? "ps" : "vs", (*s->bind_names)[bd.name].c_str(),
            bd.tex_slot, bd.smp_slot, bd.info, (void *)b);
         if (b)
            fprintf(f, " %dx%d format %d", al_get_bitmap_width(b), al_get_bitmap_height(b), al_get_bitmap_format(b));
         if (bd.info >= 0) {
            ICBM_D3D11_SAMPLER_INFO &si = (*s->samplers)[bd.info];
            fprintf(f, " sampler %s texture %s address %d %d filter %d %d %d", si.sampler.c_str(), si.texture.c_str(),
               si.address_u, si.address_v, si.min, si.mag, si.mip);
         }
         fprintf(f, "\n");
      }
   }
   for (i = 0; i < s->res->size(); i++) {
      ICBM_D3D11_RES &r = (*s->res)[i];
      fprintf(f, "res %s %s type %d slot %u\n", r.stage ? "ps" : "vs", r.name.c_str(), (int)r.type, r.slot);
   }
   fclose(f);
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
   int st;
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

   /* the vertex stage: set with the input layout (_al_d3d11_shader_layout),
    * which may need a variant for integer inputs */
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
         if (!cb.buf)
            continue; /* built on a removed device */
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

      for (i = 0; i < s->bindings->size(); i++) {
         ICBM_D3D11_BINDING &bd = (*s->bindings)[i];
         ALLEGRO_BITMAP *b;
         if (bd.stage != st)
            continue;
         b = (*s->user_bmp)[bd.name];
         if (bd.name == s->drawn && texture && !(s->drawn_guess && b))
            b = texture;
         if (bd.tex_slot >= 0) {
            ID3D11ShaderResourceView *srv = srv_of(d, b);
            if (d->cur_srv[st][bd.tex_slot] != srv) {
               if (st == 0)
                  d->ctx->VSSetShaderResources(bd.tex_slot, 1, &srv);
               else
                  d->ctx->PSSetShaderResources(bd.tex_slot, 1, &srv);
               d->cur_srv[st][bd.tex_slot] = srv;
            }
         }
         if (bd.smp_slot >= 0) {
            ID3D11SamplerState *smp = _al_d3d11_sampler_for(d, b, bd.info >= 0 ? &(*s->samplers)[bd.info] : NULL);
            if (d->cur_smp[st][bd.smp_slot] != smp) {
               if (st == 0)
                  d->ctx->VSSetSamplers(bd.smp_slot, 1, &smp);
               else
                  d->ctx->PSSetSamplers(bd.smp_slot, 1, &smp);
               d->cur_smp[st][bd.smp_slot] = smp;
            }
         }
      }
   }
   dump_shader(d, s, texture);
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
   int storage[ALLEGRO_PRIM_ATTR_NUM + 16];
   int n = 0, n_decl, k;
   size_t i;
   ID3D11ShaderReflection *refl = NULL;
   D3D11_SHADER_DESC sd;
   ICBM_D3D11_LAYOUT entry;
   bool zero = false;
   bool reads[ALLEGRO_PRIM_ATTR_NUM + 16];
   std::vector<std::pair<std::string, std::string> > ints;
   ID3DBlob *code = s->vs_code;

   for (i = 0; i < s->layouts->size(); i++) {
      if ((*s->layouts)[i].decl == decl && (*s->layouts)[i].serial == (decl ? (uintptr_t)decl->d3d_decl : 0)) {
         ICBM_D3D11_LAYOUT &l = (*s->layouts)[i];
         *uses_zero_stream = l.uses_zero_stream;
         if (l.layout && d->cur_vs != l.vs) {
            d->ctx->VSSetShader(l.vs, NULL, 0);
            d->cur_vs = l.vs;
         }
         return l.layout;
      }
   }
   memset(storage, 0xFF, sizeof(storage));
   memset(reads, 0, sizeof(reads));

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
         storage[n] = e->storage;
         el[n].AlignedByteOffset = e->offset; n++;
      }
      e = &decl->elements[ALLEGRO_PRIM_TEX_COORD];
      if (!e->attribute)
         e = &decl->elements[ALLEGRO_PRIM_TEX_COORD_PIXEL];
      if (e->attribute) {
         el[n].SemanticName = "TEXCOORD"; el[n].SemanticIndex = 0; el[n].Format = element_format(e->storage, &ok);
         storage[n] = e->storage;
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
            storage[n] = e->storage;
            el[n].AlignedByteOffset = e->offset; n++;
         }
      }
   }

   n_decl = n;

   /* zeros for the shader's inputs the decl does not give */
   if (SUCCEEDED(reflect_fn(s->vs_code->GetBufferPointer(), s->vs_code->GetBufferSize(),
         icbm_iid_reflection, (void **)&refl))) {
      UINT p;
      refl->GetDesc(&sd);
      for (p = 0; p < sd.InputParameters; p++) {
         D3D11_SIGNATURE_PARAMETER_DESC pd;
         bool have = false;
         refl->GetInputParameterDesc(p, &pd);
         if (pd.SystemValueType != D3D_NAME_UNDEFINED)
            continue;
         for (k = 0; k < n; k++) {
            if (_stricmp(el[k].SemanticName, pd.SemanticName) == 0 && el[k].SemanticIndex == pd.SemanticIndex) {
               have = true;
               reads[k] = true;
            }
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

   /* integer elements the shader reads: its variant taking them as integers */
   for (k = 0; k < n_decl; k++) {
      const char *base = NULL;
      char sem[48];
      if (!reads[k])
         continue;
      if (storage[k] == ALLEGRO_PRIM_SHORT_2 || storage[k] == ALLEGRO_PRIM_SHORT_4)
         base = "int";
      if (storage[k] == ALLEGRO_PRIM_UBYTE_4)
         base = "uint";
      if (!base)
         continue;
      snprintf(sem, sizeof(sem), "%s%u", el[k].SemanticName, el[k].SemanticIndex);
      ints.push_back(std::make_pair(norm_semantic(sem), std::string(base)));
   }

   entry.decl = decl;
   entry.serial = decl ? (uintptr_t)decl->d3d_decl : 0;
   entry.layout = NULL;
   entry.uses_zero_stream = zero;
   entry.vs = s->vs;
   if (!ints.empty()) {
      ID3DBlob *vcode = NULL;
      ID3D11VertexShader *vs = int_variant(s, ints, &vcode);
      if (vs && vcode) {
         entry.vs = vs;
         code = vcode;
      }
   }
   if (FAILED(d->dev->CreateInputLayout(el, n, code->GetBufferPointer(), code->GetBufferSize(), &entry.layout))) {
      ALLEGRO_ERROR("CreateInputLayout failed for a vertex declaration (%d elements)\n", n);
      entry.layout = NULL;
   }
   s->layouts->push_back(entry);
   *uses_zero_stream = zero;
   if (entry.layout && d->cur_vs != entry.vs) {
      d->ctx->VSSetShader(entry.vs, NULL, 0);
      d->cur_vs = entry.vs;
   }
   return entry.layout;
}

/* vim: set sts=3 sw=3 et: */
