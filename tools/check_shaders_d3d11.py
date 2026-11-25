# check_shaders_d3d11.py [shaders\HLSL dir] [list file for the self-test's ICBM_SELFTEST_SHADERS]:
# compiles ICBM's HLSL shader pairs the way the Allegro Direct3D 11 driver does
# (d3d11_shader_icbm.cpp): vertex source + "#line 1" + pixel source, vs_main /
# ps_main for shader model 5 in D3D9 compatibility mode, row-major matrices;
# then the alpha test's wrapped pixel stage. Also lists the sampler_state
# blocks the driver now applies.
import ctypes, os, re, sys
from ctypes import c_void_p, c_char_p, c_size_t, c_uint, POINTER, byref

HLSL = sys.argv[1] if len(sys.argv) > 1 else r'C:\Users\Vi\Documents\Temp\Remember\ICBM\shaders\HLSL'
DETAIL = "#ifndef TERRAIN_DETAIL\n#define TERRAIN_DETAIL 1\n#endif\n"
NIGHT = "#ifndef DAY_NIGHT\n#define DAY_NIGHT 1\n#endif\n"
UNDERLAY = "#ifndef MAP_UNDERLAY\n#define MAP_UNDERLAY 1\n#endif\n"
PAIRS = [
    ("relief_overlay_f", "relief_overlay_v", ""), ("map_normal_lights", "ext_vertex_min", ""),
    ("occupation_area_f", "occupation_area_v", ""), ("ee_material", "ext_vertex_ee_material", ""), ("ee_plain", "ext_vertex_ee_material", ""),
    ("exhaust_f", "exhaust_v", ""), ("shadow_f_s", "shadow_v", ""), ("shadow_obj_f_s", "shadow_obj_v", ""),
    ("shadow_f_m", "shadow_v", ""), ("shadow_mask_obj_f_s", "shadow_obj_v", ""),
    ("simple_rd", "ext_vertex_rd", ""), ("flat_range_f", "flat_range_v", ""),
    ("fbx_f", "fbx_v", "#define UNITS_SUN_AS_MAPS\n"), ("fbx_f", "fbx_v", ""),
    ("water_effect_f", "water_effect_v_mod", ""), ("water_effect_f", "water_effect_v_mod", DETAIL),
    ("water_effect_f", "water_effect_v_mod", NIGHT), ("water_effect_f", "water_effect_v_mod", DETAIL + NIGHT),
    ("water_effect_f", "water_effect_v_mod", UNDERLAY), ("water_effect_f", "water_effect_v_mod", UNDERLAY + NIGHT),
    ("simple_tr", "ext_vertex_tr", ""), ("simple_border", "ext_vertex_border", ""),
    ("simple_default", "ext_vertex_ee", ""), ("ScalableText_f", "ScalableText_v", ""),
    ("shadow_mask_obj_f_s", "ext_vertex_ee_skorch", ""), ("border_edges", "ext_vertex_border_edges", ""),
    ("border_edges_dimmable", "ext_vertex_border_edges_dimmable", ""),
    ("border_edges_dimmable_simple", "ext_vertex_border_edges_dimmable", ""),
    ("border_edges_split", "ext_vertex_border_edges_plain", ""),
    ("border_edges_split", "ext_vertex_border_edges_split", ""), ("laser_f", "laser_v", ""),
    ("CompressedMesh_f", "CompressedMesh_v", ""), ("shadow_obj_f_s", "city_shadow_v", ""),
    # InitShaderExt (graph/Vertex.cpp): the pixel shader with std_vertex, or ext_vertex
    ("null", "ext_vertex", ""), ("color_black", "std_vertex", ""), ("multiplier", "std_vertex", ""),
    ("icon_tint", "std_vertex", ""), ("silhouette", "std_vertex", ""), ("simple_silhouette", "std_vertex", ""),
    ("silhouette_vc", "std_vertex", ""), ("cutter", "std_vertex", ""), ("map_extender", "std_vertex", ""),
    ("grayscale", "std_vertex", ""),
]

d = ctypes.WinDLL("d3dcompiler_47.dll")
D3DCompile = d.D3DCompile
D3DCompile.argtypes = [c_char_p, c_size_t, c_char_p, c_void_p, c_void_p, c_char_p, c_char_p, c_uint, c_uint,
                       POINTER(c_void_p), POINTER(c_void_p)]
D3DCompile.restype = ctypes.c_long

def blob_str(p):
    if not p:
        return ""
    vt = ctypes.cast(p, POINTER(POINTER(c_void_p))).contents
    ptr = ctypes.WINFUNCTYPE(c_void_p, c_void_p)(vt[3])(p)
    size = ctypes.WINFUNCTYPE(c_size_t, c_void_p)(vt[4])(p)
    return ctypes.string_at(ptr, size).decode(errors="replace")

def compile_(src, entry, target):
    code = c_void_p(); err = c_void_p()
    flags = (1 << 12) | (1 << 3) | (1 << 15)  # BACKWARDS_COMPATIBILITY | PACK_MATRIX_ROW_MAJOR | OPTIMIZATION_LEVEL3
    b = src.encode()
    hr = D3DCompile(b, len(b), b"allegro_shader", None, None, entry.encode(), target.encode(), flags, 0,
                    byref(code), byref(err))
    msg = blob_str(err.value)
    errs = [l for l in msg.splitlines() if "error" in l]
    return hr & 0xffffffff, errs

def ident(c):
    return c.isalnum() or c == '_'

def alpha_wrapper(src):
    """The driver's alpha_wrapper (d3d11_shader_icbm.cpp), in Python."""
    pos = 0
    while True:
        pos = src.find("ps_main", pos)
        if pos < 0:
            return None
        q = pos + 7
        if (pos > 0 and ident(src[pos - 1])) or (q < len(src) and ident(src[q])):
            pos = q; continue
        while q < len(src) and src[q].isspace(): q += 1
        if q >= len(src) or src[q] != '(':
            pos = q; continue
        open_ = q; depth = 0; close = open_
        while close < len(src):
            if src[close] == '(': depth += 1
            if src[close] == ')':
                depth -= 1
                if depth == 0: break
            close += 1
        q = close + 1
        while q < len(src) and src[q].isspace(): q += 1
        if q >= len(src) or src[q] not in ':{':
            pos = close; continue
        r = pos
        while r > 0 and src[r - 1].isspace(): r -= 1
        e = r
        while r > 0 and ident(src[r - 1]): r -= 1
        ret = src[r:e]
        member = ""
        if ret not in ("float4", "half4"):
            m = re.search(r'struct\s+' + ret + r'\s*\{([^}]*)\}', src)
            if m:
                for decl in m.group(1).split(';'):
                    if ':' in decl and decl.split(':')[1].strip().lower() in ("color0", "color", "sv_target", "sv_target0"):
                        member = "." + re.findall(r'[A-Za-z_][A-Za-z0-9_]*', decl.split(':')[0])[-1]
            if not member:
                return "RET:" + ret
        b = src.find('{', q)
        semantic = src[q:b]
        params = src[open_ + 1:close]
        names = []
        for one in params.split(','):
            one = one.split(':')[0]
            m = re.findall(r'[A-Za-z_][A-Za-z0-9_]*', one)
            if m and m[-1] != "void":
                names.append(m[-1])
        return ("#define ps_main icbm_user_ps_main\n#line 1\n" + src + "\n#undef ps_main\n"
                "cbuffer icbm_alpha_test : register(b13) { float4 icbm_alpha; };\n" +
                ret + " ps_main(" + params + ") " + semantic + "\n{\n"
                "   " + ret + " icbm_c = icbm_user_ps_main(" + ", ".join(names) + ");\n"
                "   float icbm_a = floor(saturate(icbm_c" + member + ".a) * 255.0 + 0.5), icbm_v = icbm_alpha.y;\n"
                "   int icbm_f = (int)icbm_alpha.x;\n"
                "   bool icbm_ok = icbm_f == 1 || (icbm_f == 2 && icbm_a < icbm_v);\n"
                "   if (!icbm_ok) discard;\n   return icbm_c;\n}\n")

bad = 0
# the list for the self-test (ICBM_SELFTEST_SHADERS): pixel file TAB vertex file TAB defines
LIST = sys.argv[2] if len(sys.argv) > 2 else None
if LIST:
    with open(LIST, "w") as out:
        for f, v, defines in PAIRS:
            out.write(os.path.join(HLSL, f + ".hlsl") + chr(9) + os.path.join(HLSL, v + ".hlsl") + chr(9) +
                      defines.replace(chr(10), chr(92) + "n") + chr(10))
for f, v, defines in PAIRS:
    if not (os.path.exists(os.path.join(HLSL, v + ".hlsl")) and os.path.exists(os.path.join(HLSL, f + ".hlsl"))):
        print("%-4s %-62s %s" % ("--", "%s + %s" % (v, f), "file missing (the game cannot load it on D3D9 either)"))
        continue
    vs = defines + open(os.path.join(HLSL, v + ".hlsl")).read()
    ps = defines + open(os.path.join(HLSL, f + ".hlsl")).read()
    full = vs + "\n#line 1\n" + ps
    tag = "%s + %s%s" % (v, f, " (+defines)" if defines else "")
    hv, ev = compile_(full, "vs_main", "vs_5_0")
    hp, ep = compile_(full, "ps_main", "ps_5_0")
    if "VPOS" in full:
        print("%-4s %-62s %s" % ("--", tag, "VPOS: the driver rewrites ps_main, check with the self-test (ICBM_SELFTEST_SHADERS)"))
        continue
    w = alpha_wrapper(full)
    if w is None or w.startswith("RET:"):
        alpha = "alpha wrapper: " + ("no ps_main definition" if w is None else "returns " + w[4:])
    else:
        ha, ea = compile_(w, "ps_main", "ps_5_0")
        alpha = "alpha variant ok" if ha == 0 else "alpha variant FAILED " + (ea[0] if ea else "")
    ok = hv == 0 and hp == 0
    bad += 0 if ok else 1
    print("%-4s %-62s %s" % ("ok" if ok else "FAIL", tag, alpha))
    for l in (ev + ep)[:2]:
        print("       ", l[-160:])
print("\n%d of %d pairs fail" % (bad, len(PAIRS)))
