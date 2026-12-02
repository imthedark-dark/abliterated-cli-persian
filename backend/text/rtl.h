//
// rtl.h — right-to-left text for abliterated.cli.
//
// Dear ImGui draws glyphs one codepoint at a time, left to right, in the order
// they appear in the string. That is fine for Latin and useless for Arabic,
// Persian, Hebrew or Urdu: the letters never join and every line reads
// backwards. This module fills the gap.
//
//   * bidi          — Unicode paragraph levels from FriBidi
//   * shaping       — HarfBuzz maps runs to contextual glyphs (init/medi/fina)
//   * rasterising   — stb_truetype (already vendored with ImGui) at real size
//   * caching       — glyph bitmaps live in an ImTextureData atlas the renderer
//                     uploads and keeps alive; layouts are cached per string
//
// HarfBuzz and FriBidi are loaded at run time (libharfbuzz.so.0 /
// libfribidi.so.0, or harfbuzz.dll / fribidi.dll). Nothing extra to link, and
// when either library is missing Ready() stays false so the app quietly falls
// back to stock ImGui text.
//
#pragma once
#include "imgui.h"
#include <string>

namespace rtl
{
    // Regular and semibold faces. Either may be null; semibold falls back to
    // regular. Returns false when shaping is unavailable.
    bool Init(const char* regularFont, const char* semiboldFont = nullptr);
    void Shutdown();
    bool Ready();

    // Cheap scan: does this UTF-8 text contain characters that need bidi?
    bool HasRtl(const char* s, int len = -1);
    // Which way the paragraph runs: the first strong character decides.
    bool IsRtlParagraph(const char* s, int len = -1);
    inline bool HasRtlN(const char* s, const char* e) { return HasRtl(s, e ? (int)(e - s) : -1); }

    // One line, no wrapping. `weight`: 0 regular, 1 semibold. Returns the width.
    float DrawLine(ImDrawList* dl, ImVec2 pos, float size, int weight, ImU32 col,
                   const char* s, int len = -1);

    // A paragraph block: newlines break, long lines wrap at `wrapW`. Lines whose
    // base direction is RTL sit flush right inside the block, the way a Persian
    // paragraph does next to a Latin one. Returns the height it took.
    float DrawWrapped(ImDrawList* dl, ImVec2 pos, float wrapW, float size, int weight,
                      ImU32 col, const char* s, int len = -1);

    float MeasureWrapped(float size, int weight, float wrapW, const char* s, int len = -1);
    float MeasureLine(float size, int weight, const char* s, int len = -1);

    // Composer support. Byte offsets index the same UTF-8 text that was laid
    // out. CaretAt writes the caret head relative to the block origin.
    bool  CaretAt(const char* s, int len, float size, int weight, float wrapW,
                  int byteOffset, ImVec2* out, float* lineH);
    // Fills up to `maxRects` (x0,y0,x1,y1) quads relative to the block origin.
    int   SelectionRects(const char* s, int len, float size, int weight, float wrapW,
                         int from, int to, ImVec2* out, int maxRects);

    // Diagnostics for `--rtl-test` / `--rtl-preview`.
    std::string SelfTest();
    std::string DebugAtlas();
    std::string DebugBidi(const char* s);
}
