#include "i18n_helper.h"
#include "imgui_internal.h"
#include <hb.h>
#include <hb-ot.h>
#include <fribidi.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace
{
    // Supplementary private-use plane: avoids real Persian Unicode and icons.
    constexpr unsigned kFirst = 0xF0000, kLast = 0xFFFFD;
    static_assert(sizeof(ImWchar) == 4, "All ImGui translation units require IMGUI_USE_WCHAR32");
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    std::vector<unsigned char> fontBytes;
    hb_font_t* font = nullptr;
    float upem = 1;
    using GlyphKey = std::tuple<unsigned, int, int, int>;
    std::map<GlyphKey, unsigned> tokens;
    std::vector<GlyphKey> glyphs;
    struct CacheEntry { std::string text; float size, wrap; std::shared_ptr<i18n::Layout> layout; };
    std::deque<CacheEntry> cache;
    size_t cacheBytes = 0;
    ImFont* imeFont = nullptr;
    float imeFontSize = 0;

    struct Character { uint32_t cp; int begin, end; };
    std::vector<Character> Decode(const std::string& text)
    {
        std::vector<Character> result;
        for (int p = 0; p < (int)text.size();)
        {
            unsigned cp;
            int n = ImTextCharFromUtf8(&cp, text.data() + p, text.data() + text.size());
            if (n <= 0) break;
            result.push_back({cp, p, p + n});
            p += n;
        }
        return result;
    }

    void Encode(std::string& text, unsigned cp)
    {
        char bytes[5];
        int n = ImTextCharToUtf8(bytes, cp);
        text.append(bytes, n);
    }

    unsigned Token(unsigned gid, const hb_glyph_position_t& p)
    {
        GlyphKey key{gid, p.x_advance, p.x_offset, p.y_offset};
        auto found = tokens.find(key);
        if (found != tokens.end()) return found->second;
        if (glyphs.size() > kLast - kFirst)
            throw std::runtime_error("Shaped glyph token capacity exceeded");
        unsigned cp = kFirst + (unsigned)glyphs.size();
        glyphs.push_back(key);
        tokens.emplace(key, cp);
        return cp;
    }

    bool Contains(ImFontAtlas*, ImFontConfig*, ImWchar cp)
    {
        return face && cp >= kFirst && cp - kFirst < glyphs.size();
    }

    bool LoadGlyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked,
                   void*, ImWchar cp, ImFontGlyph* out, float* advance)
    {
        if (!Contains(atlas, src, cp)) return false;
        auto [gid, adv, ox, oy] = glyphs[cp - kFirst];
        const float scale = baked->Size / upem;
        if (advance) { *advance = adv * scale; return true; }
        out->Codepoint = cp;
        out->AdvanceX = adv * scale;
        const float density = src->RasterizerDensity * baked->RasterizerDensity * 2.0f;
        if (FT_Set_Char_Size(face, 0, (FT_F26Dot6)std::lround(baked->Size * density * 64), 72, 72) ||
            FT_Load_Glyph(face, gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) ||
            FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL)) return false;
        const FT_Bitmap& bitmap = face->glyph->bitmap;
        if (!bitmap.width || !bitmap.rows) return true;
        if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) return false;
        auto id = ImFontAtlasPackAddRect(atlas, (int)bitmap.width, (int)bitmap.rows);
        if (id == ImFontAtlasRectId_Invalid) return false;
        auto* rect = ImFontAtlasPackGetRect(atlas, id);
        out->X0 = face->glyph->bitmap_left / density + ox * scale;
        out->Y0 = baked->Ascent - face->glyph->bitmap_top / density - oy * scale;
        out->X1 = out->X0 + bitmap.width / density;
        out->Y1 = out->Y0 + bitmap.rows / density;
        out->Visible = true;
        out->PackId = id;
        ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out, rect, bitmap.buffer,
                                         ImTextureFormat_Alpha8, bitmap.pitch);
        return true;
    }

    const ImFontLoader* Loader()
    {
        static const ImFontLoader loader = [] {
            ImFontLoader l{};
            l.Name = "HarfBuzz glyphs / FreeType";
            l.FontSrcContainsGlyph = Contains;
            l.FontBakedLoadGlyph = LoadGlyph;
            return l;
        }();
        return &loader;
    }

    struct Paragraph
    {
        std::vector<Character> chars;
        std::vector<FriBidiChar> cps;
        std::vector<FriBidiCharType> types;
        std::vector<FriBidiLevel> levels;
        std::vector<hb_script_t> scripts;
        std::vector<bool> insideIsolate;
        FriBidiParType base = FRIBIDI_PAR_ON;
        explicit Paragraph(std::vector<Character> c) : chars(std::move(c))
        {
            for (const auto& ch : chars) cps.push_back(ch.cp == '\t' ? ' ' : ch.cp);
            size_t n = cps.size();
            types.resize(n); levels.resize(n); scripts.resize(n); insideIsolate.resize(n);
            int depth = 0;
            for (size_t i = 0; i < n; ++i) {
                if (cps[i] >= 0x2066 && cps[i] <= 0x2068) ++depth;
                else if (cps[i] == 0x2069 && depth > 0) --depth;
                insideIsolate[i] = depth > 0;
            }
            if (!n) return;
            std::vector<FriBidiBracketType> brackets(n);
            fribidi_get_bidi_types(cps.data(), (int)n, types.data());
            fribidi_get_bracket_types(cps.data(), (int)n, types.data(), brackets.data());
            if (!fribidi_get_par_embedding_levels_ex(types.data(), brackets.data(), (int)n, &base, levels.data()))
                throw std::runtime_error("FriBidi paragraph resolution failed");
            hb_script_t previous = HB_SCRIPT_UNKNOWN;
            for (size_t i = 0; i < n; ++i)
            {
                auto script = hb_unicode_script(hb_unicode_funcs_get_default(), cps[i]);
                if (script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED) script = previous;
                scripts[i] = script;
                if (script != HB_SCRIPT_UNKNOWN) previous = script;
            }
            hb_script_t next = HB_SCRIPT_ARABIC;
            for (size_t i = n; i-- > 0;)
            {
                if (scripts[i] == HB_SCRIPT_UNKNOWN) scripts[i] = next;
                else next = scripts[i];
            }
        }
    };

    i18n::Line Shape(const Paragraph& p, int begin, int end, float size, bool emit)
    {
        i18n::Line line;
        line.rtl = FRIBIDI_IS_RTL(p.base);
        line.begin = begin < (int)p.chars.size() ? p.chars[begin].begin : 0;
        line.end = end > begin ? p.chars[end - 1].end : line.begin;
        int n = end - begin;
        if (!n) return line;
        std::vector<FriBidiLevel> levels(p.levels.begin() + begin, p.levels.begin() + end);
        std::vector<FriBidiStrIndex> order(n), visualIndex(n);
        std::iota(order.begin(), order.end(), 0);
        // HarfBuzz handles marks/mirroring; FriBidi supplies order and L1 only.
        if (!fribidi_reorder_line(0, p.types.data() + begin, n, 0, p.base,
                                 levels.data(), nullptr, order.data()))
            throw std::runtime_error("FriBidi line reordering failed");
        for (int i = 0; i < n; ++i) visualIndex[order[i]] = i;
        struct Run { int a, b, visual; };
        std::vector<Run> runs;
        for (int a = 0; a < n;)
        {
            int b = a + 1;
            while (b < n && levels[b] == levels[a] && p.scripts[begin + b] == p.scripts[begin + a]) ++b;
            int v = *std::min_element(visualIndex.begin() + a, visualIndex.begin() + b);
            runs.push_back({a, b, v}); a = b;
        }
        std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.visual < b.visual; });
        float scale = size / upem;
        for (auto run : runs)
        {
            const bool rtl = levels[run.a] & 1;
            int a = begin + run.a;
            hb_buffer_t* buffer = hb_buffer_create();
            // Add the line slice, so a hard wrap cannot join across lines.
            hb_buffer_add_utf32(buffer, p.cps.data() + begin, n, run.a, run.b - run.a);
            hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
            hb_buffer_set_script(buffer, p.scripts[a]);
            hb_buffer_set_language(buffer, hb_language_from_string("fa", -1));
            hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
            hb_buffer_set_flags(buffer, HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES);
            hb_shape(font, buffer, nullptr, 0);
            unsigned count = 0;
            auto* info = hb_buffer_get_glyph_infos(buffer, &count);
            auto* pos = hb_buffer_get_glyph_positions(buffer, &count);
            std::vector<unsigned> boundaries;
            for (unsigned i = 0; i < count; ++i) boundaries.push_back(info[i].cluster);
            boundaries.push_back(run.b);
            std::sort(boundaries.begin(), boundaries.end());
            boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
            for (unsigned i = 0; i < count;)
            {
                unsigned j = i + 1;
                while (j < count && info[j].cluster == info[i].cluster) ++j;
                float left = line.width;
                for (unsigned k = i; k < j; ++k)
                {
                    if (emit) Encode(line.visual, Token(info[k].codepoint, pos[k]));
                    line.width += pos[k].x_advance * scale;
                }
                if (emit)
                {
                    int c = begin + (int)info[i].cluster;
                    int after = begin + (int)*std::upper_bound(boundaries.begin(), boundaries.end(), info[i].cluster);
                    // One caret segment per grapheme, including ligature carets.
                    // Combining marks and joining controls stay with their base.
                    std::vector<int> stops{c};
                    for (int k = c + 1; k < after; ++k)
                    {
                        auto cat = hb_unicode_general_category(hb_unicode_funcs_get_default(), p.cps[k]);
                        if (cat != HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK &&
                            cat != HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK &&
                            cat != HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK &&
                            p.cps[k] != 0x200C && p.cps[k] != 0x200D)
                            stops.push_back(k);
                    }
                    stops.push_back(after);
                    float step = (line.width - left) / (stops.size() - 1);
                    for (size_t k = 0; k + 1 < stops.size(); ++k)
                    {
                        float x = rtl ? line.width - (k + 1) * step : left + k * step;
                        line.clusters.push_back({p.chars[stops[k]].begin, p.chars[stops[k+1]-1].end, x, x + step, rtl});
                    }
                }
                i = j;
            }
            hb_buffer_destroy(buffer);
        }
        return line;
    }

    bool BreakAfter(const Paragraph& p, int i)
    {
        uint32_t cp = p.cps[i];
        // Keep short isolated code/labels together. Oversized spans still use
        // the grapheme-safe hard-wrap path in LayoutText.
        return !p.insideIsolate[i] && (cp == ' ' || cp == '\t' || cp == '-');
    }

    bool ClusterBoundary(const Paragraph& p, int end)
    {
        if (end >= (int)p.cps.size()) return true;
        auto cat = hb_unicode_general_category(hb_unicode_funcs_get_default(), p.cps[end]);
        return cat != HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK &&
               cat != HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK &&
               cat != HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK &&
               p.cps[end] != 0x200C && p.cps[end] != 0x200D && p.cps[end - 1] != 0x200D;
    }

    float LineX(const i18n::Line& line, float width)
    {
        return line.rtl && width > 0 ? std::max(0.0f, width - line.width) : 0;
    }
}

namespace i18n
{
    bool Init(const char* path)
    {
        if (font) return true;
        // ImGui opens UTF-8 paths with the wide Windows API. The C file APIs
        // in FreeType/HarfBuzz otherwise fail under Persian user/folder names.
        size_t length = 0;
        void* data = ImFileLoadToMemory(path, "rb", &length);
        if (!data || !length) { if (data) IM_FREE(data); return false; }
        fontBytes.assign((unsigned char*)data, (unsigned char*)data + length);
        IM_FREE(data);
        if (FT_Init_FreeType(&library) ||
            FT_New_Memory_Face(library, fontBytes.data(), (FT_Long)fontBytes.size(), 0, &face))
        { Shutdown(); return false; }
        hb_blob_t* blob = hb_blob_create((const char*)fontBytes.data(), (unsigned)fontBytes.size(),
                                        HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        hb_face_t* hbFace = hb_face_create(blob, 0);
        font = hb_font_create(hbFace);
        hb_ot_font_set_funcs(font);
        upem = (float)hb_face_get_upem(hbFace);
        hb_font_set_scale(font, (int)upem, (int)upem);
        bool valid = hb_face_get_glyph_count(hbFace) != 0;
        hb_face_destroy(hbFace); hb_blob_destroy(blob);
        if (!valid) Shutdown();
        return valid;
    }

    bool Ready() { return font && face; }
    void Shutdown()
    {
        imeFont = nullptr; imeFontSize = 0;
        cache.clear(); cacheBytes = 0; tokens.clear(); glyphs.clear();
        if (font) hb_font_destroy(font);
        if (face) FT_Done_Face(face);
        if (library) FT_Done_FreeType(library);
        fontBytes.clear();
        font = nullptr; face = nullptr; library = nullptr;
    }

    bool AttachFont(ImFont* target, const char* path, float size)
    {
        if (!Init(path)) return false;
        static const ImWchar range[] = {kFirst, kLast, 0};
        ImFontConfig cfg;
        cfg.MergeMode = true; cfg.DstFont = target; cfg.FontLoader = Loader();
        return ImGui::GetIO().Fonts->AddFontFromFileTTF(path, size, &cfg, range) != nullptr;
    }

    bool HasRTL(const std::string& text)
    {
        for (const auto& ch : Decode(text))
        {
            auto type = fribidi_get_bidi_type(ch.cp);
            if (FRIBIDI_IS_RTL(type) || FRIBIDI_IS_ISOLATE(type) || FRIBIDI_IS_EXPLICIT(type)) return true;
        }
        return false;
    }

    std::shared_ptr<const Layout> LayoutText(const std::string& text, float size, float wrap)
    {
        if (!Ready()) throw std::runtime_error("Persian text engine is not initialized");
        for (const auto& e : cache)
            if (e.size == size && e.wrap == wrap && e.text == text) return e.layout;
        auto result = std::make_shared<Layout>();
        result->lineHeight = size * 1.45f;
        auto chars = Decode(text);
        size_t first = 0;
        for (size_t last = 0; last <= chars.size(); ++last)
        {
            if (last < chars.size() && chars[last].cp != '\n') continue;
            size_t end = last;
            if (end > first && chars[end - 1].cp == '\r') --end;
            Paragraph p(std::vector<Character>(chars.begin() + first, chars.begin() + end));
            int n = (int)p.chars.size();
            if (!n)
            {
                Line empty; empty.begin = empty.end = first < chars.size() ? chars[first].begin : (int)text.size();
                result->lines.push_back(empty);
            }
            for (int start = 0; start < n;)
            {
                int stop = n;
                if (wrap > 0)
                {
                    int lastFit = start;
                    for (int candidate = start + 1; candidate <= n; ++candidate)
                    {
                        if (candidate != n && !BreakAfter(p, candidate - 1)) continue;
                        if (Shape(p, start, candidate, size, false).width > wrap)
                        {
                            if (lastFit > start) stop = lastFit;
                            else
                            {
                                stop = start + 1;
                                while (stop < candidate && !ClusterBoundary(p, stop)) ++stop;
                                for (int k = stop + 1; k <= candidate; ++k)
                                    if (ClusterBoundary(p, k))
                                    {
                                        if (Shape(p, start, k, size, false).width > wrap) break;
                                        stop = k;
                                    }
                            }
                            break;
                        }
                        lastFit = candidate;
                    }
                }
                auto line = Shape(p, start, stop, size, true);
                result->width = std::max(result->width, line.width);
                result->lines.push_back(std::move(line));
                start = stop;
            }
            first = last + 1;
        }
        result->height = result->lines.size() * result->lineHeight;
        // Streaming chats cannot retain an unbounded history of layout copies.
        if (text.size() <= 65536)
        {
            while (!cache.empty() && (cache.size() >= 64 || cacheBytes + text.size() > 262144))
            { cacheBytes -= cache.front().text.size(); cache.pop_front(); }
            cache.push_back({text, size, wrap, result}); cacheBytes += text.size();
        }
        return result;
    }

    ImVec2 Measure(ImFont* f, float size, float wrap, const char* s, const char* e)
    {
        if (!s || s == e || !*s) return ImVec2(0,0);
        std::string text = e ? std::string(s,e) : std::string(s);
        if (!Ready() || !HasRTL(text)) return f->CalcTextSizeA(size, FLT_MAX, wrap, s, e);
        auto layout = LayoutText(text, size, wrap);
        return ImVec2(layout->width, layout->height);
    }

    float DrawWrapped(ImDrawList* draw, ImFont* f, float size, ImVec2 pos,
                      float wrap, ImU32 color, const char* s, const char* e)
    {
        if (!s || s == e || !*s) return 0;
        std::string text = e ? std::string(s,e) : std::string(s);
        if (!Ready() || !HasRTL(text))
        {
            draw->AddText(f,size,pos,color,s,e,wrap);
            return f->CalcTextSizeA(size,FLT_MAX,wrap,s,e).y;
        }
        auto layout = LayoutText(text,size,wrap);
        for (size_t i=0;i<layout->lines.size();++i)
        {
            const auto& line=layout->lines[i];
            draw->AddText(f,size,ImVec2(pos.x+LineX(line,wrap),pos.y+i*layout->lineHeight),color,line.visual.c_str());
        }
        return layout->height;
    }

    ImVec2 Caret(const Layout& layout, int byte, float width)
    {
        for (size_t i=0;i<layout.lines.size();++i)
        {
            const auto& line=layout.lines[i];
            if (byte > line.end && i+1<layout.lines.size()) continue;
            // A soft-wrap boundary is also the next line's first byte. Use
            // downstream affinity so clicking or entering that line can reach it.
            if (i+1<layout.lines.size() && byte==line.end && byte==layout.lines[i+1].begin) continue;
            float origin=LineX(line,width);
            for (const auto& c:line.clusters)
                if (byte>=c.begin && byte<c.end)
                    return ImVec2(origin+(c.rtl?c.right:c.left),i*layout.lineHeight);
            for (const auto& c:line.clusters)
                if (byte==c.end) return ImVec2(origin+(c.rtl?c.left:c.right),i*layout.lineHeight);
            return ImVec2(origin+(line.rtl?line.width:0),i*layout.lineHeight);
        }
        return ImVec2(0,0);
    }

    int HitTest(const Layout& layout, ImVec2 point, float width)
    {
        if (layout.lines.empty()) return 0;
        int row=std::clamp((int)std::floor(point.y/layout.lineHeight),0,(int)layout.lines.size()-1);
        const auto& line=layout.lines[row];
        float x=point.x-LineX(line,width), best=FLT_MAX;
        int byte=line.begin;
        for (const auto& c:line.clusters)
            for (int edge=0;edge<2;++edge)
            {
                float px=edge?c.right:c.left;
                if (std::abs(px-x)<best) { best=std::abs(px-x); byte=(bool(edge)==c.rtl)?c.begin:c.end; }
            }
        return byte;
    }

    static bool InputWidget(const char* label, char* buffer, size_t capacity, ImVec2 box,
                            ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* userData, bool multiline,
                            std::string* dynamicBuffer = nullptr)
    {
        ImGuiIO& io = ImGui::GetIO();
        ImGuiID id = ImGui::GetID(label);
        ImGuiStorage* storage = ImGui::GetStateStorage();
        const ImGuiID modeId = id ^ 0x3914C062;
        bool rtl = Ready() && HasRTL(buffer);
        if (Ready())
        {
            for (ImWchar cp : io.InputQueueCharacters)
                if (FRIBIDI_IS_RTL(fribidi_get_bidi_type(cp))) rtl = true;
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V))
            {
                const char* pasted = ImGui::GetClipboardText();
                if (pasted && HasRTL(pasted)) rtl = true;
            }
        }
        // Undo may temporarily leave an empty buffer. Keep the visual editor
        // active until focus leaves, so restoring Persian has no raw-text flash.
        if (Ready() && GImGui->ActiveId == id && storage->GetBool(modeId)) rtl = true;
        storage->SetBool(modeId, rtl);
        if (!rtl)
        {
            bool changed = multiline ? ImGui::InputTextMultiline(label, buffer, capacity, box, flags, callback, userData)
                                     : ImGui::InputText(label, buffer, capacity, flags, callback, userData);
            if (ImGui::IsItemActive()) { imeFont=ImGui::GetFont(); imeFontSize=ImGui::GetFontSize(); }
            return changed;
        }

        // Native InputText owns logical UTF-8, clipboard, undo and edit callbacks.
        // Only presentation, visual navigation and hit testing are replaced.
        auto* oldState = ImGui::GetInputTextState(id);
        bool hadFocus = oldState && GImGui->ActiveId == id;
        int oldCursor = hadFocus ? oldState->GetCursorPos() : 0;
        int oldAnchor = hadFocus ? oldState->GetSelectionStart() : 0;
        ImVec2 origin = ImGui::GetCursorScreenPos();
        ImVec2 padding = ImGui::GetStyle().FramePadding;
        ImVec2 content(origin.x + padding.x, origin.y + padding.y);
        float width = std::max(1.0f, box.x - padding.x * 2);
        float height = std::max(1.0f, box.y - padding.y * 2);
        float size = ImGui::GetFontSize();
        ImFont* drawingFont = ImGui::GetFont();
        ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
        ImU32 selectionColor = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        ImU32 cursorColor = ImGui::GetColorU32(ImGuiCol_InputTextCursor);
        const ImGuiID scrollId = id ^ 0x5E16A020, anchorId = id ^ 0x4E15B031;
        const ImGuiID horizontalId = id ^ 0x2A13D094;
        float scroll = storage->GetFloat(scrollId);
        float scrollX = multiline ? 0 : storage->GetFloat(horizontalId);
        const ImGuiKey keys[] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow,
                                ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End};
        ImGuiKeyData saved[6];
        bool pressed[6] = {};
        bool visualKeys = hadFocus && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper;
        if (visualKeys)
            for (int i = 0; i < 6; ++i)
            {
                pressed[i] = ImGui::IsKeyPressed(keys[i]);
                auto* data = ImGui::GetKeyData(keys[i]); saved[i] = *data;
                data->Down = false; data->DownDuration = data->DownDurationPrev = -1;
            }
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, IM_COL32(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_InputTextCursor, IM_COL32(0,0,0,0));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 0);
        bool result = multiline
            ? ImGui::InputTextMultiline(label, buffer, capacity, box,
                flags | ImGuiInputTextFlags_NoHorizontalScroll | ImGuiInputTextFlags_WordWrap, callback, userData)
            : ImGui::InputText(label, buffer, capacity, flags | ImGuiInputTextFlags_NoHorizontalScroll, callback, userData);
        ImGui::PopStyleVar(); ImGui::PopStyleColor(3);
        if (visualKeys)
            for (int i = 0; i < 6; ++i) *ImGui::GetKeyData(keys[i]) = saved[i];

        bool active = ImGui::IsItemActive();
        bool hover = ImGui::IsItemHovered();
        auto* state = ImGui::GetInputTextState(id);
        // CallbackResize may have reallocated the caller's string during input.
        if (dynamicBuffer) buffer = dynamicBuffer->data();
        auto layout = LayoutText(buffer, size, multiline ? width : 0);
        bool moved = false;
        if (active && state)
        {
            int cursor = state->GetCursorPos();
            int anchor = state->GetSelectionStart();
            auto point = Caret(*layout, oldCursor, width);
            int row = std::clamp((int)std::lround(point.y / layout->lineHeight), 0, (int)layout->lines.size()-1);
            const auto& line = layout->lines[row];
            if (pressed[2] || pressed[3])
            {
                cursor = HitTest(*layout, ImVec2(point.x, point.y + (pressed[2] ? -1 : 1)*layout->lineHeight + 1), width);
                moved = true;
            }
            if (pressed[4] || pressed[5]) { cursor = pressed[4] ? line.begin : line.end; moved = true; }
            if (pressed[0] || pressed[1])
            {
                const bool left = pressed[0];
                if (state->HasSelection() && !io.KeyShift)
                {
                    const int a=state->GetSelectionStart(), b=state->GetSelectionEnd();
                    const auto pa=Caret(*layout,a,width), pb=Caret(*layout,b,width);
                    const bool aLeft=pa.y==pb.y ? pa.x<pb.x : (line.rtl ? pa.y>pb.y : pa.y<pb.y);
                    cursor=(left==aLeft) ? a : b;
                }
                else
                {
                    float nearest = FLT_MAX;
                    for (const auto& cluster : line.clusters)
                        for (int byte : {cluster.begin, cluster.end})
                        {
                            auto candidate = Caret(*layout, byte, width);
                            float delta = candidate.x - point.x;
                            if (candidate.y == point.y && (left ? delta < -0.01f : delta > 0.01f) && std::abs(delta) < nearest)
                            { nearest = std::abs(delta); cursor = byte; }
                        }
                    if (nearest == FLT_MAX)
                    {
                        int next = row + ((left == line.rtl) ? 1 : -1);
                        if (next >= 0 && next < (int)layout->lines.size())
                            cursor = HitTest(*layout, ImVec2(left ? width : 0, next*layout->lineHeight + 1), width);
                    }
                }
                moved = true;
            }
            if (moved) anchor = io.KeyShift ? oldAnchor : cursor;

            bool click = hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
            bool drag = hadFocus && io.MouseDown[0] && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
            // Let native activation retain the rename field's select-all state.
            if (click && !hadFocus && (flags & ImGuiInputTextFlags_AutoSelectAll)) click = false;
            if (click || drag)
            {
                cursor = HitTest(*layout, ImVec2(io.MousePos.x-content.x+scrollX,io.MousePos.y-content.y+scroll),width);
                if (click)
                {
                    anchor = io.KeyShift && hadFocus ? oldAnchor : cursor;
                    storage->SetInt(anchorId, anchor);
                    if (ImGui::GetMouseClickedCount(ImGuiMouseButton_Left) == 2)
                    {
                        std::string text(buffer);
                        size_t start = text.find_last_of(" \t\r\n", cursor > 0 ? cursor-1 : 0);
                        size_t end = text.find_first_of(" \t\r\n", cursor);
                        anchor = start == std::string::npos ? 0 : (int)start+1;
                        cursor = end == std::string::npos ? (int)text.size() : (int)end;
                        storage->SetInt(anchorId, anchor);
                    }
                }
                else anchor = storage->GetInt(anchorId);
                moved = true;
            }
            if (moved) { state->SetSelection(anchor, cursor); state->CursorAnimReset(); }
            auto caret = Caret(*layout, state->GetCursorPos(), width);
            if (moved || state->EditedThisFrame || !hadFocus)
            {
                if (multiline)
                {
                    if (caret.y < scroll) scroll = caret.y;
                    if (caret.y + layout->lineHeight > scroll + height) scroll = caret.y + layout->lineHeight - height;
                }
                else
                {
                    if (caret.x < scrollX) scrollX = caret.x;
                    if (caret.x > scrollX + width - 1) scrollX = caret.x - width + 1;
                }
            }
        }
        if (multiline && hover && io.MouseWheel != 0) scroll -= io.MouseWheel * layout->lineHeight * 3;
        scroll = multiline ? std::clamp(scroll, 0.0f, std::max(0.0f, layout->height-height)) : 0;
        scrollX = std::clamp(scrollX, 0.0f, std::max(0.0f, layout->width-width+1));
        storage->SetFloat(scrollId, scroll);
        storage->SetFloat(horizontalId, scrollX);
        if (active && state)
        {
            // Use the final scroll, including mouse-wheel/clamping, for IME.
            const auto caret=Caret(*layout,state->GetCursorPos(),width);
            GImGui->PlatformImeData.InputPos=ImVec2(content.x+std::clamp(caret.x-scrollX,0.0f,width),
                content.y+std::clamp(caret.y-scroll,0.0f,std::max(0.0f,height-size)));
            GImGui->PlatformImeData.InputLineHeight=size;
            // InputText may not emit native IME data on its activation frame.
            // Any shaped-caret update must still identify the owning viewport.
            GImGui->PlatformImeData.ViewportId=ImGui::GetWindowViewport()->ID;
            imeFont=drawingFont; imeFontSize=size;
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(content, ImVec2(content.x+width,content.y+height), true);
        for (size_t i=0;i<layout->lines.size();++i)
        {
            const auto& line=layout->lines[i];
            float x=content.x+LineX(line,width)-scrollX, y=content.y+i*layout->lineHeight-scroll;
            if (active && state && state->HasSelection())
            {
                int a=std::min(state->GetSelectionStart(),state->GetSelectionEnd());
                int b=std::max(state->GetSelectionStart(),state->GetSelectionEnd());
                for (const auto& c:line.clusters)
                    if (c.begin<b && c.end>a)
                        draw->AddRectFilled(ImVec2(x+c.left,y),ImVec2(x+c.right,y+layout->lineHeight),selectionColor);
            }
            draw->AddText(drawingFont,size,ImVec2(x,y),color,line.visual.c_str());
        }
        if (active && state && (!io.ConfigInputTextCursorBlink || std::fmod(state->CursorAnim,1.2f)<0.8f))
        {
            auto p=Caret(*layout,state->GetCursorPos(),width);
            draw->AddLine(ImVec2(content.x+p.x-scrollX,content.y+p.y-scroll),
                          ImVec2(content.x+p.x-scrollX,content.y+p.y+layout->lineHeight-scroll),cursorColor);
        }
        draw->PopClipRect();
        return result;
    }

    ImGuiID ActiveInputId()
    {
        if (!GImGui || !GImGui->ActiveId || GImGui->ActiveId != GImGui->InputTextState.ID) return 0;
        return GImGui->ActiveIdIsAlive == GImGui->ActiveId ? GImGui->ActiveId : 0;
    }

    void DrawImePreedit(const std::string& text, int cursor, int selectionLength)
    {
        if (text.empty() || !Ready() || !GImGui->PlatformImeData.WantVisible) return;
        auto& io = ImGui::GetIO();
        auto* f = imeFont ? imeFont : ImGui::GetFont();
        float size = imeFontSize > 0 ? imeFontSize : ImGui::GetFontSize();
        auto layout = LayoutText(text, size, std::max(20.0f, io.DisplaySize.x - 32));
        float width = std::max(24.0f, layout->width);
        ImVec2 pos = GImGui->PlatformImeData.InputPos;
        pos.y += GImGui->PlatformImeData.InputLineHeight + 4;
        pos.x = std::clamp(pos.x, 8.0f, std::max(8.0f, io.DisplaySize.x - width - 16));
        pos.y = std::clamp(pos.y, 8.0f, std::max(8.0f, io.DisplaySize.y - layout->height - 16));
        auto* draw = ImGui::GetForegroundDrawList();
        draw->AddRectFilled(ImVec2(pos.x-6,pos.y-4),ImVec2(pos.x+width+6,pos.y+layout->height+4),
                            IM_COL32(28,32,40,255),4);
        auto chars = Decode(text);
        auto byteAt = [&](int n) {return n <= 0 ? 0 : n >= (int)chars.size() ? (int)text.size() : chars[n].begin;};
        cursor=std::clamp(cursor,0,(int)chars.size());
        selectionLength=std::clamp(selectionLength,0,(int)chars.size()-cursor);
        int begin = byteAt(cursor), end = byteAt(cursor + selectionLength);
        for (size_t l=0;l<layout->lines.size();++l)
        {
            auto& line = layout->lines[l];float offset = LineX(line,width);
            for (const auto& cluster : line.clusters)
                if (cluster.begin < end && cluster.end > begin)
                    draw->AddRectFilled(ImVec2(pos.x+offset+cluster.left,pos.y+l*layout->lineHeight),
                                        ImVec2(pos.x+offset+cluster.right,pos.y+(l+1)*layout->lineHeight),IM_COL32(45,90,150,255));
            // Use the same shaped advances for Latin and RTL preedit, even if
            // the widget's Latin font differs from the shaping face.
            draw->AddText(f,size,ImVec2(pos.x+offset,pos.y+l*layout->lineHeight),IM_COL32_WHITE,line.visual.c_str());
        }
        draw->AddLine(ImVec2(pos.x,pos.y+layout->height),ImVec2(pos.x+width,pos.y+layout->height),IM_COL32(130,185,255,255));
        auto caret = Caret(*layout,begin,width);
        draw->AddLine(ImVec2(pos.x+caret.x,pos.y+caret.y),ImVec2(pos.x+caret.x,pos.y+caret.y+size),IM_COL32_WHITE);
    }

    bool InputTextMultiline(const char* label, char* buffer, size_t capacity, ImVec2 size,
                            ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* userData)
    {
        return InputWidget(label,buffer,capacity,size,flags,callback,userData,true);
    }

    bool InputText(const char* label, char* buffer, size_t capacity, ImGuiInputTextFlags flags)
    {
        return InputWidget(label,buffer,capacity,ImVec2(ImGui::CalcItemWidth(),ImGui::GetFrameHeight()),flags,nullptr,nullptr,false);
    }

    bool InputTextMultiline(const char* label, std::string& buffer, ImVec2 size,
                            ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* userData)
    {
        struct Context { std::string* text; ImGuiInputTextCallback callback; void* user; } context{&buffer, callback, userData};
        auto adapter = [](ImGuiInputTextCallbackData* data) -> int {
            auto* c = static_cast<Context*>(data->UserData);
            if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
            {
                c->text->resize(data->BufTextLen);
                data->Buf = c->text->data();
                return 0;
            }
            data->UserData = c->user;
            return c->callback ? c->callback(data) : 0;
        };
        return InputWidget(label, buffer.data(), buffer.capacity() + 1, size,
                           flags | ImGuiInputTextFlags_CallbackResize, adapter, &context, true, &buffer);
    }
}

std::string FormatRTL(const std::string& input)
{
    if (!i18n::Ready() || !i18n::HasRTL(input)) return input;
    auto layout=i18n::LayoutText(input,1,0);
    std::string output;
    for (size_t i=0;i<layout->lines.size();++i)
    {
        if (i) output+='\n';
        output+=layout->lines[i].visual;
    }
    return output;
}
