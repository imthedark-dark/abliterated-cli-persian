//
// rtl.cpp — bidi + shaping + rasterising for abliterated.cli.
//
// See rtl.h. Nothing here links at build time: HarfBuzz and FriBidi come out of
// the running system with dlopen/LoadLibrary, and stb_truetype (the rasteriser
// Dear ImGui already vendors) is compiled privately into this translation unit
// with STBTT_STATIC so its symbols never collide with the copy imgui_draw.cpp
// builds.
//
#include "rtl.h"

// From imgui_internal.h. Declared here so this file needs nothing but imgui.h.
namespace ImGui
{
    IMGUI_API void RegisterUserTexture(ImTextureData* tex);
    IMGUI_API void UnregisterUserTexture(ImTextureData* tex);
}
IMGUI_API void ImTextureDataQueueUpload(ImTextureData* tex, int x, int y, int w, int h);

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

// ---------------------------------------------------------------- rasteriser
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

namespace
{

// ================================================================ runtime libs
#ifdef _WIN32
typedef HMODULE LibHandle;
LibHandle LibOpen(const char* name) { return LoadLibraryA(name); }
void*     LibSym(LibHandle h, const char* s) { return reinterpret_cast<void*>(GetProcAddress(h, s)); }
#else
typedef void* LibHandle;
LibHandle LibOpen(const char* name) { return dlopen(name, RTLD_LAZY | RTLD_LOCAL); }
void*     LibSym(LibHandle h, const char* s) { return dlsym(h, s); }
#endif

// ---------------------------------------------------------------- HarfBuzz
struct hb_blob_t;
struct hb_face_t;
struct hb_font_t;
struct hb_buffer_t;
struct hb_feature_t;

struct hb_glyph_info_t
{
    uint32_t codepoint;
    uint32_t mask;
    uint32_t cluster;
    uint32_t var1;
    uint32_t var2;
};
struct hb_glyph_position_t
{
    int32_t x_advance, y_advance, x_offset, y_offset;
    uint32_t var;
};

typedef hb_blob_t*   (*PFN_hb_blob_create)(const char*, unsigned int, int, void*, void (*)(void*));
typedef hb_face_t*   (*PFN_hb_face_create)(hb_blob_t*, unsigned int);
typedef unsigned int (*PFN_hb_face_get_upem)(hb_face_t*);
typedef hb_font_t*   (*PFN_hb_font_create)(hb_face_t*);
typedef void         (*PFN_hb_font_set_scale)(hb_font_t*, int, int);
typedef void         (*PFN_hb_font_destroy)(hb_font_t*);
typedef void         (*PFN_hb_face_destroy)(hb_face_t*);
typedef void         (*PFN_hb_blob_destroy)(hb_blob_t*);
typedef hb_buffer_t* (*PFN_hb_buffer_create)();
typedef void         (*PFN_hb_buffer_destroy)(hb_buffer_t*);
typedef void         (*PFN_hb_buffer_clear_contents)(hb_buffer_t*);
typedef void         (*PFN_hb_buffer_set_direction)(hb_buffer_t*, int);
typedef void         (*PFN_hb_buffer_set_cluster_level)(hb_buffer_t*, int);
typedef void         (*PFN_hb_buffer_add_codepoints)(hb_buffer_t*, const uint32_t*, int, unsigned int, int);
typedef void         (*PFN_hb_buffer_guess_segment_properties)(hb_buffer_t*);
typedef void         (*PFN_hb_shape)(hb_font_t*, hb_buffer_t*, const hb_feature_t*, unsigned int);
typedef hb_glyph_info_t*     (*PFN_hb_buffer_get_glyph_infos)(hb_buffer_t*, unsigned int*);
typedef hb_glyph_position_t* (*PFN_hb_buffer_get_glyph_positions)(hb_buffer_t*, unsigned int*);

struct HB
{
    PFN_hb_blob_create                  blob_create = nullptr;
    PFN_hb_face_create                  face_create = nullptr;
    PFN_hb_face_get_upem                face_get_upem = nullptr;
    PFN_hb_font_create                  font_create = nullptr;
    PFN_hb_font_set_scale               font_set_scale = nullptr;
    PFN_hb_font_destroy                 font_destroy = nullptr;
    PFN_hb_face_destroy                 face_destroy = nullptr;
    PFN_hb_blob_destroy                 blob_destroy = nullptr;
    PFN_hb_buffer_create                buffer_create = nullptr;
    PFN_hb_buffer_destroy               buffer_destroy = nullptr;
    PFN_hb_buffer_clear_contents        buffer_clear = nullptr;
    PFN_hb_buffer_set_direction         buffer_set_direction = nullptr;
    PFN_hb_buffer_set_cluster_level     buffer_set_cluster_level = nullptr;
    PFN_hb_buffer_add_codepoints        buffer_add_codepoints = nullptr;
    PFN_hb_buffer_guess_segment_properties buffer_guess = nullptr;
    PFN_hb_shape                        shape = nullptr;
    PFN_hb_buffer_get_glyph_infos       glyph_infos = nullptr;
    PFN_hb_buffer_get_glyph_positions   glyph_positions = nullptr;

    bool ok = false;
} hb;

enum { HB_DIR_LTR = 4, HB_DIR_RTL = 5 };

// ---------------------------------------------------------------- FriBidi
typedef uint32_t FriBidiChar;
typedef uint32_t FriBidiCharType;
typedef int32_t  FriBidiStrIndex;
typedef int8_t   FriBidiLevel;
typedef uint32_t FriBidiParType;

typedef uint32_t FriBidiBracketType;

typedef FriBidiCharType*    (*PFN_fribidi_get_bidi_types)(const FriBidiChar*, FriBidiStrIndex, FriBidiCharType*);
typedef FriBidiBracketType* (*PFN_fribidi_get_bracket_types)(const FriBidiChar*, FriBidiStrIndex,
                                                            const FriBidiCharType*, FriBidiBracketType*);
typedef FriBidiLevel        (*PFN_fribidi_get_par_embedding_levels)(const FriBidiCharType*, FriBidiStrIndex,
                                                                    FriBidiParType*, FriBidiLevel*);
typedef FriBidiLevel        (*PFN_fribidi_get_par_embedding_levels_ex)(const FriBidiCharType*, const FriBidiBracketType*,
                                                                       FriBidiStrIndex, FriBidiParType*, FriBidiLevel*);

struct FB
{
    PFN_fribidi_get_bidi_types             get_bidi_types = nullptr;
    PFN_fribidi_get_bracket_types          get_bracket_types = nullptr;
    PFN_fribidi_get_par_embedding_levels   get_levels = nullptr;
    PFN_fribidi_get_par_embedding_levels_ex get_levels_ex = nullptr;
    bool ok = false;
} fb;

// Bidi levels with bracket pairs resolved (N0). Falls back to the legacy call.
void ResolveLevels(const uint32_t* cps, int n, FriBidiParType* base,
                   std::vector<FriBidiCharType>& types, std::vector<FriBidiLevel>& levels)
{
    types.resize((size_t)n);
    levels.resize((size_t)n);
    fb.get_bidi_types(cps, (FriBidiStrIndex)n, types.data());
    if (fb.get_levels_ex && fb.get_bracket_types)
    {
        std::vector<FriBidiBracketType> brackets((size_t)n);
        fb.get_bracket_types(cps, (FriBidiStrIndex)n, types.data(), brackets.data());
        fb.get_levels_ex(types.data(), brackets.data(), (FriBidiStrIndex)n, base, levels.data());
    }
    else
        fb.get_levels(types.data(), (FriBidiStrIndex)n, base, levels.data());
}

enum { FRIBIDI_PAR_LTR = 0, FRIBIDI_PAR_RTL = 1 };

// ================================================================ faces
struct Face
{
    std::vector<unsigned char> data;
    stbtt_fontinfo             info = {};
    hb_font_t*                 font = nullptr;
    float                      upem = 1000.0f;
    bool                       ok = false;
};

Face g_face[2];      // 0 regular, 1 semibold
bool g_ready = false;

// ================================================================ glyph atlas
const int kAtlasW = 1024;
const int kAtlasH = 1024;
const float kSuper = 2.0f;      // rasterise at 2x and scale down: even strokes

struct GlyphBmp
{
    int   atlas = -1;
    int   w = 0, h = 0;         // bitmap size in raster pixels
    float ox = 0, oy = 0;       // offset from the pen position / baseline
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
};

struct Page
{
    ImTextureData* tex = nullptr;
    int penX = 1, penY = 1, rowH = 0;
};

std::vector<Page>   g_pages;
std::unordered_map<uint64_t, GlyphBmp> g_glyphs;

// A fresh atlas page: white RGB with the coverage in alpha, so the font shader
// multiplies it by the draw colour exactly like ImGui's own font atlas.
void NewPage()
{
    Page p;
    p.tex = new ImTextureData();
    p.tex->Create(ImTextureFormat_RGBA32, kAtlasW, kAtlasH);
    unsigned char* px = p.tex->Pixels;
    for (int i = 0; i < kAtlasW * kAtlasH; i++)
    {
        px[i * 4 + 0] = 255;
        px[i * 4 + 1] = 255;
        px[i * 4 + 2] = 255;
        px[i * 4 + 3] = 0;
    }
    ImGui::RegisterUserTexture(p.tex);      // backend creates the GPU texture
    p.penX = 1;
    p.penY = 1;
    p.rowH = 0;
    g_pages.push_back(p);
}

// Reserves a w*h cell, opening a new page when the current one is full.
void PlaceRect(int w, int h, int* outPage, int* outX, int* outY)
{
    if (g_pages.empty()) NewPage();
    Page& p = g_pages.back();
    if (p.penX + w + 1 > kAtlasW)
    {
        p.penX = 1;
        p.penY += p.rowH + 1;
        p.rowH = 0;
    }
    if (p.penY + h + 1 > kAtlasH) NewPage();

    Page& c = g_pages.back();
    *outPage = (int)g_pages.size() - 1;
    *outX = c.penX;
    *outY = c.penY;
    c.penX += w + 1;
    c.rowH = std::max(c.rowH, h);
}

// Coverage curve. Rendering at 2x and scaling down loses a little body, and
// Vazirmatn is thinner than Poppins at the same size, so lift the low end.
unsigned char Ink(unsigned char a)
{
    static unsigned char lut[256];
    static bool init = false;
    if (!init)
    {
        init = true;
        for (int i = 0; i < 256; i++)
        {
            const float v = (float)i / 255.0f;
            int o = (int)(powf(v, 0.80f) * 255.0f + 0.5f);
            if (o > 255) o = 255;
            lut[i] = (unsigned char)o;
        }
    }
    return lut[a];
}

const GlyphBmp* GetGlyph(int weight, uint32_t gid, float size, float dpr)
{    if (weight < 0 || weight > 1) weight = 0;
    if (!g_face[weight].ok) weight = 0;
    if (!g_face[weight].ok) return nullptr;

    int px = (int)(size * dpr * kSuper + 0.5f);
    if (px < 1) px = 1;
    if (px > 255) px = 255;

    const uint64_t key = ((uint64_t)weight << 56) | ((uint64_t)px << 32) | (uint64_t)gid;
    auto it = g_glyphs.find(key);
    if (it != g_glyphs.end()) return &it->second;

    Face& f = g_face[weight];
    GlyphBmp g;
    const float sc = (float)px / f.upem;

    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(&f.info, (int)gid, sc, sc, 0.0f, 0.0f, &x0, &y0, &x1, &y1);
    const int w = x1 - x0, h = y1 - y0;
    if (w > 0 && h > 0 && w < kAtlasW && h < kAtlasH)
    {
        std::vector<unsigned char> bmp((size_t)w * h, 0);
        stbtt_MakeGlyphBitmapSubpixel(&f.info, bmp.data(), w, h, w, sc, sc, 0.0f, 0.0f, (int)gid);

        int page = 0, ax = 0, ay = 0;
        PlaceRect(w, h, &page, &ax, &ay);
        Page& pg = g_pages[page];
        unsigned char* dst = pg.tex->Pixels;
        for (int y = 0; y < h; y++)
        {
            unsigned char* drow = dst + ((size_t)(ay + y) * kAtlasW + ax) * 4;
            const unsigned char* srow = bmp.data() + (size_t)y * w;
            for (int x = 0; x < w; x++)
                drow[x * 4 + 3] = Ink(srow[x]);
        }

        // Tell the renderer about the freshly written block.
        ImTextureDataQueueUpload(pg.tex, ax, ay, w, h);

        g.atlas = page;
        g.w = w;
        g.h = h;
        g.ox = (float)x0;
        g.oy = (float)y0;
        g.u0 = (float)ax / (float)kAtlasW;
        g.v0 = (float)ay / (float)kAtlasH;
        g.u1 = (float)(ax + w) / (float)kAtlasW;
        g.v1 = (float)(ay + h) / (float)kAtlasH;
    }

    auto res = g_glyphs.emplace(key, g);
    return &res.first->second;
}

// ================================================================ text model
struct Char
{
    uint32_t cp;
    int b0, b1;         // byte range in the source UTF-8
};

struct GlyphPlace
{
    uint32_t gid;
    float x;            // pen position relative to the line origin
    float xoff, yoff;   // HarfBuzz offsets
    float adv;
    int b0, b1;         // logical byte range
    bool rtl;
};

struct Line
{
    int b0 = 0, b1 = 0;
    float w = 0;
    float top = 0;
    float baseline = 0;
    bool rtl = false;
    std::vector<GlyphPlace> g;
};

struct Layout
{
    std::vector<Line> lines;
    float w = 0, h = 0, lineH = 0, ascent = 0;
    bool anyRtl = false;
};

// ================================================================ utf-8
int Utf8Len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

void Decode(const char* s, int len, std::vector<Char>& out)
{
    out.clear();
    out.reserve((size_t)len);
    int i = 0;
    while (i < len)
    {
        unsigned char c = (unsigned char)s[i];
        int n = Utf8Len(c);
        if (i + n > len) n = 1;
        uint32_t cp = 0;
        switch (n)
        {
        case 1: cp = c; break;
        case 2: cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F); break;
        case 3: cp = ((uint32_t)(c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) |
                     ((unsigned char)s[i + 2] & 0x3F); break;
        default: cp = ((uint32_t)(c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) |
                      (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F); break;
        }
        Char ch;
        ch.cp = cp;
        ch.b0 = i;
        ch.b1 = i + n;
        out.push_back(ch);
        i += n;
    }
}

bool IsRtlCp(uint32_t cp)
{
    return (cp >= 0x0590 && cp <= 0x05FF) ||   // Hebrew
           (cp >= 0x0600 && cp <= 0x06FF) ||   // Arabic
           (cp >= 0x0700 && cp <= 0x074F) ||   // Syriac
           (cp >= 0x0750 && cp <= 0x077F) ||   // Arabic supplement
           (cp >= 0x0780 && cp <= 0x07BF) ||   // Thaana
           (cp >= 0x07C0 && cp <= 0x08FF) ||   // NKo .. Arabic extended-A
           (cp >= 0xFB1D && cp <= 0xFDFF) ||   // Hebrew/Arabic presentation forms
           (cp >= 0xFE70 && cp <= 0xFEFF) ||   // Arabic presentation forms-B
           (cp >= 0x10800 && cp <= 0x10FFF) ||
           (cp >= 0x1E800 && cp <= 0x1EFFF);
}

bool IsLatinStrong(uint32_t cp)
{
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 0x00C0 && cp <= 0x02AF);
}

uint32_t MirrorCp(uint32_t cp)
{
    switch (cp)
    {
    case '(': return ')'; case ')': return '(';
    case '[': return ']'; case ']': return '[';
    case '{': return '}'; case '}': return '{';
    case '<': return '>'; case '>': return '<';
    case 0x00AB: return 0x00BB; case 0x00BB: return 0x00AB;
    case 0x2039: return 0x203A; case 0x203A: return 0x2039;
    default: return cp;
    }
}

// ================================================================ shaping
// Shapes chars[a,b) and lays the glyphs out left-to-right in visual order.
// Returns the advance width in pixels.
float ShapeRange(const std::vector<Char>& chars, int a, int b, float size, bool rtlPar,
                 Face& face, std::vector<GlyphPlace>* out, bool* outRtl)
{
    if (b <= a) return 0.0f;

    const int n = b - a;
    std::vector<uint32_t>      cps((size_t)n);
    std::vector<FriBidiCharType> types((size_t)n);
    std::vector<FriBidiLevel>  levels((size_t)n);
    for (int i = 0; i < n; i++) cps[(size_t)i] = chars[a + i].cp;

    FriBidiParType base = rtlPar ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
    if (fb.get_bidi_types && fb.get_levels)
    {
        types.resize((size_t)n);
        levels.resize((size_t)n);
        ResolveLevels(cps.data(), n, &base, types, levels);
        types.resize((size_t)n);
        levels.resize((size_t)n);
    }
    else
    {
        for (int i = 0; i < n; i++) levels[(size_t)i] = 0;
        base = rtlPar ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
    }

    if (outRtl) *outRtl = (base == FRIBIDI_PAR_RTL);

    // L2: reorder into visual order.
    std::vector<int> order((size_t)n);
    for (int i = 0; i < n; i++) order[(size_t)i] = i;
    int maxLevel = 0, minOdd = 1000;
    for (int i = 0; i < n; i++)
    {
        int l = levels[(size_t)i];
        maxLevel = std::max(maxLevel, l);
        if (l & 1) minOdd = std::min(minOdd, l);
    }
    if (maxLevel > 0)
    {
        for (int L = maxLevel; L >= 1; L--)
        {
            int i = 0;
            while (i < n)
            {
                if (levels[(size_t)order[(size_t)i]] >= L)
                {
                    int j = i;
                    while (j < n && levels[(size_t)order[(size_t)j]] >= L) j++;
                    std::reverse(order.begin() + i, order.begin() + j);
                    i = j;
                }
                else i++;
            }
        }
    }

    const float scale = size / face.upem;
    float pen = 0.0f;

    // Walk the visual order in runs of equal direction.
    int k = 0;
    while (k < n)
    {
        const bool runRtl = (levels[(size_t)order[(size_t)k]] & 1) != 0;
        int e = k;
        while (e < n && ((levels[(size_t)order[(size_t)e]] & 1) != 0) == runRtl) e++;

        std::vector<uint32_t> rc;
        std::vector<int>      logi;
        rc.reserve((size_t)(e - k));
        logi.reserve((size_t)(e - k));
        if (runRtl)
        {
            // Feed logical order; HarfBuzz reverses for RTL and, with the default
            // `rtlm` feature, mirrors brackets/quotes itself. Mirroring here too
            // would undo it (paris came out as ")composer(").
            for (int q = e - 1; q >= k; q--)
            {
                const int c = order[(size_t)q];
                logi.push_back(c);
                rc.push_back(cps[(size_t)c]);
            }
        }
        else
        {
            for (int q = k; q < e; q++)
            {
                const int c = order[(size_t)q];
                logi.push_back(c);
                rc.push_back(cps[(size_t)c]);
            }
        }

        if (hb.buffer_create && face.font)
        {
            hb_buffer_t* buf = hb.buffer_create();
            hb.buffer_add_codepoints(buf, rc.data(), (int)rc.size(), 0, (int)rc.size());
            hb.buffer_set_direction(buf, runRtl ? HB_DIR_RTL : HB_DIR_LTR);
            hb.buffer_set_cluster_level(buf, 1);   // monotone characters
            hb.buffer_guess(buf);
            hb.shape(face.font, buf, nullptr, 0);

            unsigned int count = 0;
            hb_glyph_info_t*     info = hb.glyph_infos(buf, &count);
            hb_glyph_position_t* pos = hb.glyph_positions(buf, &count);
            for (unsigned int i = 0; i < count; i++)
            {
                const unsigned int ci = info[i].cluster;
                const int logical = (ci < logi.size()) ? logi[ci] : logi.back();
                const float adv = (float)pos[i].x_advance * scale;
                if (out)
                {
                    GlyphPlace g;
                    g.gid = info[i].codepoint;
                    g.x = pen;
                    g.xoff = (float)pos[i].x_offset * scale;
                    g.yoff = (float)pos[i].y_offset * scale;
                    g.adv = adv;
                    g.b0 = chars[a + logical].b0;
                    g.b1 = chars[a + logical].b1;
                    g.rtl = runRtl;
                    out->push_back(g);
                }
                pen += adv;
            }
            hb.buffer_destroy(buf);
        }
        else
        {
            // No HarfBuzz: isolated glyphs in visual order. Better than nothing.
            for (int q = k; q < e; q++)
            {
                const int c = order[(size_t)q];
                const float adv = 0.5f * size;
                if (out)
                {
                    GlyphPlace g;
                    g.gid = 0;
                    g.x = pen;
                    g.xoff = g.yoff = 0.0f;
                    g.adv = adv;
                    g.b0 = chars[a + c].b0;
                    g.b1 = chars[a + c].b1;
                    g.rtl = runRtl;
                    out->push_back(g);
                }
                pen += adv;
            }
        }
        k = e;
    }

    return pen;
}

float ParagraphWidth(const std::vector<Char>& chars, int a, int b, float size, bool rtlPar, Face& face)
{
    return ShapeRange(chars, a, b, size, rtlPar, face, nullptr, nullptr);
}

bool IsWordBreak(uint32_t cp)
{
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r';
}

// ================================================================ layout
struct CacheEntry
{
    std::string text;
    float size = 0, wrap = 0;
    int weight = 0;
    Layout layout;
};
std::unordered_map<uint64_t, CacheEntry> g_cache;
const size_t kCacheMax = 192;

uint64_t Hash64(const char* s, int len)
{
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < len; i++)
    {
        h ^= (unsigned char)s[i];
        h *= 1099511628211ull;
    }
    return h;
}

const Layout& BuildLayout(const char* s, int len, float size, int weight, float wrapW)
{
    if (len < 0) len = (int)strlen(s);

    const uint64_t key = Hash64(s, len) ^ (((uint64_t)(int)(size * 8.0f)) << 40) ^
                         ((uint64_t)(int)(wrapW * 8.0f) << 12) ^ (uint64_t)weight;
    auto it = g_cache.find(key);
    if (it != g_cache.end() && it->second.text.size() == (size_t)len &&
        memcmp(it->second.text.data(), s, (size_t)len) == 0 &&
        it->second.size == size && it->second.wrap == wrapW && it->second.weight == weight)
        return it->second.layout;

    if (g_cache.size() > kCacheMax) g_cache.clear();

    CacheEntry entry;
    entry.text.assign(s, (size_t)len);
    entry.size = size;
    entry.wrap = wrapW;
    entry.weight = weight;
    Layout& L = entry.layout;

    Face& face = g_face[(weight == 1 && g_face[1].ok) ? 1 : 0];
    if (!face.ok)
    {
        auto res = g_cache.emplace(key, std::move(entry));
        return res.first->second.layout;
    }

    std::vector<Char> chars;
    Decode(s, len, chars);

    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&face.info, &ascent, &descent, &gap);
    const float scale = size / face.upem;
    L.ascent = (float)ascent * scale;
    L.lineH = (float)(ascent - descent + gap) * scale;
    if (L.lineH <= 0.0f) L.lineH = size * 1.25f;
    // Vazirmatn's hhea metrics are generous (1.56x). Chat rows aren't a book,
    // so cap it; descenders still fit.
    if (L.lineH > size * 1.45f) L.lineH = size * 1.45f;

    const size_t N = chars.size();

    auto emit = [&](size_t p, size_t e, bool rtlPar)
    {
        Line ln;
        ln.b0 = (p < N) ? chars[p].b0 : (N ? chars[N - 1].b1 : 0);
        ln.b1 = (e < N) ? chars[e].b0 : (N ? chars[N - 1].b1 : 0);
        ln.top = L.h;
        ln.baseline = L.h + L.ascent;
        ln.rtl = rtlPar;
        if (e > p)
            ln.w = ShapeRange(chars, (int)p, (int)e, size, rtlPar, face, &ln.g, nullptr);
        L.lines.push_back(ln);
        L.h += L.lineH;
        if (ln.w > L.w) L.w = ln.w;
    };

    size_t i = 0;
    for (;;)
    {
        size_t paraEnd = i;
        while (paraEnd < N && chars[paraEnd].cp != '\n') paraEnd++;

        // Paragraph direction: the first strong character wins.
        bool rtlPar = false;
        for (size_t q = i; q < paraEnd; q++)
        {
            if (IsRtlCp(chars[q].cp)) { rtlPar = true; break; }
            if (IsLatinStrong(chars[q].cp)) { rtlPar = false; break; }
        }
        if (rtlPar) L.anyRtl = true;

        if (i == paraEnd)
        {
            emit(i, i, rtlPar);
        }
        else if (wrapW <= 0.0f)
        {
            emit(i, paraEnd, rtlPar);                 // single line, no wrapping
        }
        else
        {
            size_t p = i;
            while (p < paraEnd)
            {
                size_t lineEnd = p;
                size_t q = p;
                while (q < paraEnd)
                {
                    // One word plus the spaces that trail it.
                    size_t wEnd = q;
                    while (wEnd < paraEnd && !IsWordBreak(chars[wEnd].cp)) wEnd++;
                    size_t trail = wEnd;
                    while (trail < paraEnd && chars[trail].cp == ' ') trail++;

                    const float w = ParagraphWidth(chars, (int)p, (int)trail, size, rtlPar, face);
                    if (w > wrapW && lineEnd != p) break;      // wrap before this word
                    lineEnd = trail;
                    q = trail;
                    if (w > wrapW) break;                      // a single word wider than the line
                    if (q >= paraEnd) break;
                }
                if (lineEnd == p) lineEnd = std::min(paraEnd, p + 1);

                emit(p, lineEnd, rtlPar);
                p = lineEnd;
                while (p < paraEnd && chars[p].cp == ' ') p++;
            }
        }

        if (paraEnd >= N) break;
        i = paraEnd + 1;
    }

    auto res = g_cache.emplace(key, std::move(entry));
    return res.first->second.layout;
}

// ================================================================ drawing
void DrawLayout(ImDrawList* dl, const Layout& L, ImVec2 pos, float size, int weight, ImU32 col,
                float availW, bool alignRtl)
{
    if (!dl || L.lines.empty()) return;
    const ImVec2 p(floorf(pos.x), floorf(pos.y));
    const float dpr = ImGui::GetIO().DisplayFramebufferScale.y > 0.0f
                          ? ImGui::GetIO().DisplayFramebufferScale.y : 1.0f;
    const float inv = 1.0f / (dpr * kSuper);

    int pushedAtlas = -1;
    for (const Line& ln : L.lines)
    {
        if (ln.g.empty()) continue;
        float x = p.x;
        if (alignRtl && ln.rtl && availW > 0.0f)
        {
            x = p.x + (availW - ln.w);
            if (x < p.x) x = p.x;
        }
        const float baseline = p.y + ln.baseline;
        for (const GlyphPlace& g : ln.g)
        {
            const GlyphBmp* b = GetGlyph(weight, g.gid, size, dpr);
            if (!b || b->w <= 0 || b->h <= 0 || b->atlas < 0) continue;
            if (b->atlas != pushedAtlas)
            {
                if (pushedAtlas >= 0) dl->PopTextureID();
                dl->PushTextureID(g_pages[(size_t)b->atlas].tex->GetTexRef());
                pushedAtlas = b->atlas;
            }
            const float gx = x + g.x + g.xoff + b->ox * inv;
            const float gy = baseline - g.yoff + b->oy * inv;
            const ImVec2 a(gx, gy);
            const ImVec2 c(gx + b->w * inv, gy + b->h * inv);
            dl->AddImage(g_pages[(size_t)b->atlas].tex->GetTexRef(), a, c,
                         ImVec2(b->u0, b->v0), ImVec2(b->u1, b->v1), col);
        }
    }
    if (pushedAtlas >= 0) dl->PopTextureID();
}

} // namespace

// ================================================================ public API
namespace rtl
{

bool Init(const char* regularFont, const char* semiboldFont)
{
    if (g_ready) return true;
    if (!regularFont) return false;

    // ---- libraries
#ifdef _WIN32
    LibHandle hbLib = LibOpen("harfbuzz.dll");
    if (!hbLib) hbLib = LibOpen("libharfbuzz-0.dll");
    LibHandle fbLib = LibOpen("fribidi.dll");
    if (!fbLib) fbLib = LibOpen("libfribidi-0.dll");
#else
    LibHandle hbLib = LibOpen("libharfbuzz.so.0");
    if (!hbLib) hbLib = LibOpen("libharfbuzz.so");
    LibHandle fbLib = LibOpen("libfribidi.so.0");
    if (!fbLib) fbLib = LibOpen("libfribidi.so");
#endif

    if (hbLib)
    {
        hb.blob_create      = (PFN_hb_blob_create)LibSym(hbLib, "hb_blob_create");
        hb.face_create      = (PFN_hb_face_create)LibSym(hbLib, "hb_face_create");
        hb.face_get_upem    = (PFN_hb_face_get_upem)LibSym(hbLib, "hb_face_get_upem");
        hb.font_create      = (PFN_hb_font_create)LibSym(hbLib, "hb_font_create");
        hb.font_set_scale   = (PFN_hb_font_set_scale)LibSym(hbLib, "hb_font_set_scale");
        hb.font_destroy     = (PFN_hb_font_destroy)LibSym(hbLib, "hb_font_destroy");
        hb.face_destroy     = (PFN_hb_face_destroy)LibSym(hbLib, "hb_face_destroy");
        hb.blob_destroy     = (PFN_hb_blob_destroy)LibSym(hbLib, "hb_blob_destroy");
        hb.buffer_create    = (PFN_hb_buffer_create)LibSym(hbLib, "hb_buffer_create");
        hb.buffer_destroy   = (PFN_hb_buffer_destroy)LibSym(hbLib, "hb_buffer_destroy");
        hb.buffer_clear     = (PFN_hb_buffer_clear_contents)LibSym(hbLib, "hb_buffer_clear_contents");
        hb.buffer_set_direction = (PFN_hb_buffer_set_direction)LibSym(hbLib, "hb_buffer_set_direction");
        hb.buffer_set_cluster_level = (PFN_hb_buffer_set_cluster_level)LibSym(hbLib, "hb_buffer_set_cluster_level");
        hb.buffer_add_codepoints = (PFN_hb_buffer_add_codepoints)LibSym(hbLib, "hb_buffer_add_codepoints");
        hb.buffer_guess     = (PFN_hb_buffer_guess_segment_properties)LibSym(hbLib, "hb_buffer_guess_segment_properties");
        hb.shape            = (PFN_hb_shape)LibSym(hbLib, "hb_shape");
        hb.glyph_infos      = (PFN_hb_buffer_get_glyph_infos)LibSym(hbLib, "hb_buffer_get_glyph_infos");
        hb.glyph_positions  = (PFN_hb_buffer_get_glyph_positions)LibSym(hbLib, "hb_buffer_get_glyph_positions");
        hb.ok = hb.blob_create && hb.face_create && hb.font_create && hb.font_set_scale &&
                hb.buffer_create && hb.buffer_add_codepoints && hb.shape &&
                hb.glyph_infos && hb.glyph_positions;
    }
    if (fbLib)
    {
        fb.get_bidi_types    = (PFN_fribidi_get_bidi_types)LibSym(fbLib, "fribidi_get_bidi_types");
        fb.get_bracket_types = (PFN_fribidi_get_bracket_types)LibSym(fbLib, "fribidi_get_bracket_types");
        fb.get_levels        = (PFN_fribidi_get_par_embedding_levels)LibSym(fbLib, "fribidi_get_par_embedding_levels");
        fb.get_levels_ex     = (PFN_fribidi_get_par_embedding_levels_ex)LibSym(fbLib, "fribidi_get_par_embedding_levels_ex");
        fb.ok = fb.get_bidi_types && fb.get_levels;
    }

    // ---- faces
    const char* paths[2] = { regularFont, semiboldFont };
    for (int w = 0; w < 2; w++)
    {
        Face& f = g_face[w];
        if (w == 1 && !paths[1]) { f.ok = false; continue; }
        const char* path = paths[w] ? paths[w] : paths[0];
        FILE* fp = fopen(path, "rb");
        if (!fp) { f.ok = false; continue; }
        fseek(fp, 0, SEEK_END);
        long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (n <= 0) { fclose(fp); f.ok = false; continue; }
        f.data.resize((size_t)n);
        size_t got = fread(f.data.data(), 1, (size_t)n, fp);
        fclose(fp);
        if (got != (size_t)n) { f.ok = false; continue; }

        int offset = stbtt_GetFontOffsetForIndex(f.data.data(), 0);
        if (offset < 0 || !stbtt_InitFont(&f.info, f.data.data(), offset)) { f.ok = false; continue; }

        // stb_truetype has no unitsPerEm accessor; read it out of `head`.
        int upem = 0;
        {
            const unsigned char* p = f.data.data() + offset;
            uint16_t numTables = (uint16_t)((p[4] << 8) | p[5]);
            for (uint16_t t = 0; t < numTables; t++)
            {
                const unsigned char* rec = p + 12 + t * 16;
                if (memcmp(rec, "head", 4) == 0)
                {
                    uint32_t off = ((uint32_t)rec[8] << 24) | ((uint32_t)rec[9] << 16) |
                                   ((uint32_t)rec[10] << 8) | rec[11];
                    if (off + 20 < (uint32_t)n)
                        upem = (p[off + 18] << 8) | p[off + 19];
                    break;
                }
            }
        }
        if (upem < 16 || upem > 16384) upem = 1000;
        f.upem = (float)upem;

        if (hb.ok)
        {
            hb_blob_t* blob = hb.blob_create((const char*)f.data.data(), (unsigned int)f.data.size(), 1, nullptr, nullptr);
            hb_face_t* hbface = hb.face_create(blob, 0);
            f.font = hb.font_create(hbface);
            hb.font_set_scale(f.font, (int)f.upem, (int)f.upem);
            hb.face_destroy(hbface);
            hb.blob_destroy(blob);
        }
        f.ok = true;
    }

    g_ready = g_face[0].ok;
    return g_ready;
}

void Shutdown()
{
    for (Page& p : g_pages)
    {
        if (!p.tex) continue;
        ImGui::UnregisterUserTexture(p.tex);
        p.tex->SetStatus(ImTextureStatus_WantDestroy);
        p.tex->WantDestroyNextFrame = true;
    }
    g_pages.clear();
    g_glyphs.clear();
    g_cache.clear();
    for (int w = 0; w < 2; w++)
    {
        if (g_face[w].font && hb.font_destroy) hb.font_destroy(g_face[w].font);
        g_face[w].font = nullptr;
        g_face[w].ok = false;
    }
    g_ready = false;
}

bool Ready() { return g_ready; }

bool HasRtl(const char* s, int len)
{
    if (!s) return false;
    if (len < 0) len = (int)strlen(s);
    int i = 0;
    while (i < len)
    {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { i++; continue; }
        const int n = Utf8Len(c);
        if (i + n > len) break;
        uint32_t cp = 0;
        switch (n)
        {
        case 2: cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F); break;
        case 3: cp = ((uint32_t)(c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) |
                     ((unsigned char)s[i + 2] & 0x3F); break;
        case 4: cp = ((uint32_t)(c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) |
                     (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F); break;
        default: cp = c; break;
        }
        if (IsRtlCp(cp)) return true;
        i += n;
    }
    return false;
}

bool IsRtlParagraph(const char* s, int len)
{
    if (!s) return false;
    if (len < 0) len = (int)strlen(s);
    std::vector<Char> chars;
    Decode(s, len, chars);
    for (const Char& c : chars)
    {
        if (IsRtlCp(c.cp)) return true;
        if (IsLatinStrong(c.cp)) return false;
    }
    return false;
}

float DrawLine(ImDrawList* dl, ImVec2 pos, float size, int weight, ImU32 col, const char* s, int len)
{
    if (!g_ready || !s) return 0.0f;
    if (len < 0) len = (int)strlen(s);
    if (len == 0) return 0.0f;
    const Layout& L = BuildLayout(s, len, size, weight, 0.0f);
    DrawLayout(dl, L, pos, size, weight, col, 0.0f, false);
    return L.lines.empty() ? 0.0f : L.lines[0].w;
}

float DrawWrapped(ImDrawList* dl, ImVec2 pos, float wrapW, float size, int weight, ImU32 col,
                  const char* s, int len)
{
    if (!g_ready || !s) return 0.0f;
    if (len < 0) len = (int)strlen(s);
    if (len == 0) return 0.0f;
    const Layout& L = BuildLayout(s, len, size, weight, wrapW);
    DrawLayout(dl, L, pos, size, weight, col, wrapW, true);
    return L.h;
}

float MeasureWrapped(float size, int weight, float wrapW, const char* s, int len)
{
    if (!g_ready || !s) return 0.0f;
    if (len < 0) len = (int)strlen(s);
    if (len == 0) return 0.0f;
    return BuildLayout(s, len, size, weight, wrapW).h;
}

float MeasureLine(float size, int weight, const char* s, int len)
{
    if (!g_ready || !s) return 0.0f;
    if (len < 0) len = (int)strlen(s);
    if (len == 0) return 0.0f;
    const Layout& L = BuildLayout(s, len, size, weight, 0.0f);
    return L.lines.empty() ? 0.0f : L.lines[0].w;
}

bool CaretAt(const char* s, int len, float size, int weight, float wrapW, int byteOffset,
             ImVec2* out, float* lineH)
{
    if (!g_ready || !s || !out) return false;
    if (len < 0) len = (int)strlen(s);
    const Layout& L = BuildLayout(s, len, size, weight, wrapW);

    if (L.lines.empty()) { *out = ImVec2(0, 0); if (lineH) *lineH = size * 1.25f; return true; }

    const Line* line = &L.lines.back();
    for (const Line& ln : L.lines)
    {
        if (byteOffset >= ln.b0 && byteOffset <= ln.b1) { line = &ln; break; }
    }

    float avail = (wrapW > 0.0f) ? wrapW : L.w;
    float x0 = line->rtl ? (avail - line->w) : 0.0f;
    if (x0 < 0.0f) x0 = 0.0f;
    float x = x0;

    if (!line->g.empty())
    {
        if (byteOffset <= line->b0)
            x = line->rtl ? x0 + line->w : x0;
        else if (byteOffset >= line->b1)
            x = line->rtl ? x0 : x0 + line->w;
        else
        {
            const GlyphPlace* best = nullptr;
            bool atStart = false;
            for (const GlyphPlace& g : line->g)
                if (g.b0 <= byteOffset && byteOffset < g.b1) { best = &g; atStart = (byteOffset == g.b0); break; }
            if (!best)
            {
                // Between clusters (a space, a mark): sit after the closest one
                // in logical order.
                int bestB0 = -1;
                for (const GlyphPlace& g : line->g)
                    if (g.b0 <= byteOffset && g.b0 > bestB0) { bestB0 = g.b0; best = &g; atStart = false; }
            }
            if (best)
            {
                if (best->rtl) x = x0 + best->x + (atStart ? best->adv : 0.0f);
                else           x = x0 + best->x + (atStart ? 0.0f : best->adv);
            }
        }
    }

    *out = ImVec2(floorf(x), line->top);
    if (lineH) *lineH = L.lineH;
    return true;
}

int SelectionRects(const char* s, int len, float size, int weight, float wrapW, int from, int to,
                   ImVec2* out, int maxRects)
{
    if (!g_ready || !s || !out || maxRects <= 0) return 0;
    if (len < 0) len = (int)strlen(s);
    if (from > to) std::swap(from, to);

    ImVec2 a, b;
    float lh = 0.0f;
    const Layout& L = BuildLayout(s, len, size, weight, wrapW);

    int n = 0;
    for (const Line& ln : L.lines)
    {
        if (n >= maxRects) break;
        if (to < ln.b0 || from > ln.b1) continue;
        const int s0 = std::max(from, ln.b0);
        const int s1 = std::min(to, ln.b1);
        if (s0 == s1) continue;
        if (!CaretAt(s, len, size, weight, wrapW, s0, &a, &lh)) continue;
        if (!CaretAt(s, len, size, weight, wrapW, s1, &b, &lh)) continue;
        const float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x);
        out[n * 4 + 0] = ImVec2(x0, ln.top);
        out[n * 4 + 1] = ImVec2(x1, ln.top + lh);
        out[n * 4 + 2] = ImVec2(x1, ln.top + lh);
        out[n * 4 + 3] = ImVec2(x0, ln.top);
        n++;
    }
    return n;
}

std::string DebugAtlas()
{
    std::string r;
    char buf[256];
    snprintf(buf, sizeof(buf), "pages=%d glyphs=%d", (int)g_pages.size(), (int)g_glyphs.size());
    r += buf;
    for (size_t i = 0; i < g_pages.size(); i++)
    {
        ImTextureData* t = g_pages[i].tex;
        int maxR = 0, maxA = 0, live = 0;
        const unsigned char* px = t->Pixels;
        if (px)
            for (int y = 0; y < kAtlasH; y++)
                for (int x = 0; x < kAtlasW; x++)
                {
                    const unsigned char* q = px + ((size_t)y * kAtlasW + x) * 4;
                    if (q[3])
                    {
                        live++;
                        if (q[0] > maxR) maxR = q[0];
                        if (q[3] > maxA) maxA = q[3];
                    }
                }
        snprintf(buf, sizeof(buf), " | page%zu status=%d texid=%lld rgbMax=%d aMax=%d px=%d",
                 i, (int)t->Status, (long long)(intptr_t)t->TexID, maxR, maxA, live);
        r += buf;
    }
    return r;
}

// Debug: dump bidi levels and the visual order for a string.
std::string DebugBidi(const char* s)
{
    std::string r;
    std::vector<Char> chars;
    Decode(s, (int)strlen(s), chars);
    const int n = (int)chars.size();
    std::vector<uint32_t> cps(n);
    std::vector<FriBidiCharType> types(n);
    std::vector<FriBidiLevel> levels(n);
    for (int i = 0; i < n; i++) cps[i] = chars[i].cp;
    FriBidiParType base = FRIBIDI_PAR_RTL;
    ResolveLevels(cps.data(), n, &base, types, levels);
    char buf[1024];
    snprintf(buf, sizeof(buf), "levels:");
    r += buf;
    for (int i = 0; i < n; i++) { snprintf(buf, sizeof(buf), " %d", (int)levels[i]); r += buf; }
    r += "\n";

    std::vector<int> order((size_t)n);
    for (int i = 0; i < n; i++) order[(size_t)i] = i;
    int maxLevel = 0, minOdd = 1000;
    for (int i = 0; i < n; i++) { maxLevel = std::max(maxLevel, (int)levels[i]); if (levels[i] & 1) minOdd = std::min(minOdd, (int)levels[i]); }
    for (int L = maxLevel; L >= 1; L--)
    {
        int i = 0;
        while (i < n)
        {
            if (levels[(size_t)order[(size_t)i]] >= L)
            {
                int j = i;
                while (j < n && levels[(size_t)order[(size_t)j]] >= L) j++;
                std::reverse(order.begin() + i, order.begin() + j);
                i = j;
            }
            else i++;
        }
    }
    r += "visual:";
    for (int i = 0; i < n; i++)
    {
        uint32_t cp = cps[(size_t)order[(size_t)i]];
        if (levels[(size_t)order[(size_t)i]] & 1) cp = MirrorCp(cp);
        snprintf(buf, sizeof(buf), " %c(%04X)", (cp < 128 ? (char)cp : '.'), cp);
        r += buf;
    }
    r += "\n";
    return r;
}

std::string SelfTest()
{
    std::string r;
    char buf[512];
    snprintf(buf, sizeof(buf), "ready=%d harfbuzz=%d fribidi=%d face0=%d face1=%d upem=%.0f\n",
             (int)g_ready, (int)hb.ok, (int)fb.ok, (int)g_face[0].ok, (int)g_face[1].ok,
             (double)g_face[0].upem);
    r += buf;

    const char* samples[] = {
        "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85",                                  // سلام
        "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 \xD8\xAF\xD9\x86\xDB\x8C\xD8\xA7", // سلام دنیا
        "hello \xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 world",                      // mixed
        "\xD9\x85\xD9\x86 \xD9\x85\xDB\x8C\xD8\xAE\xD9\x88\xD8\xA7\xD9\x85 \xD8\xA8\xD8\xA7 opencode \xD8\xAD\xD8\xB1\xD9\x81 \xD8\xA8\xD8\xB2\xD9\x86\xD9\x85",
    };
    for (int i = 0; i < 4; i++)
    {
        const char* s = samples[i];
        const int len = (int)strlen(s);
        const float one = MeasureLine(14.0f, 0, s, len);
        const float wrapped = MeasureWrapped(14.0f, 0, 120.0f, s, len);
        snprintf(buf, sizeof(buf), "sample %d: hasRtl=%d width=%.2f wrappedH=%.2f\n",
                 i, (int)HasRtl(s, len), (double)one, (double)wrapped);
        r += buf;
    }
    return r;
}

} // namespace rtl
