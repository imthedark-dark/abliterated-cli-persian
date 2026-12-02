#pragma once
#include "imgui.h"
#include <memory>
#include <string>
#include <vector>

// Render-only UTF-8. Shaped glyphs use private-use codepoints understood by
// AttachFont(), not ordinary Unicode letters. Never save/copy/send this value.
#ifdef ABLITERATED_I18N
std::string FormatRTL(const std::string& input);
namespace i18n
{
    bool Init(const char* fontPath);
    bool Ready();
    void Shutdown(); // Call after destroying the ImGui context.
    bool AttachFont(ImFont* font, const char* fontPath, float size);
    bool HasRTL(const std::string& text);

    struct Cluster { int begin, end; float left, right; bool rtl; };
    struct Line
    {
        std::string visual;
        std::vector<Cluster> clusters;
        float width = 0;
        int begin = 0, end = 0;
        bool rtl = false;
    };
    struct Layout
    {
        std::vector<Line> lines;
        float width = 0, height = 0, lineHeight = 0;
    };
    std::shared_ptr<const Layout> LayoutText(const std::string& text, float size, float wrapWidth = 0);
    ImVec2 Measure(ImFont* font, float size, float wrapWidth, const char* text, const char* end = nullptr);
    float DrawWrapped(ImDrawList* draw, ImFont* font, float size, ImVec2 pos,
                      float wrapWidth, ImU32 color, const char* text, const char* end = nullptr);
    ImVec2 Caret(const Layout& layout, int byteOffset, float width);
    int HitTest(const Layout& layout, ImVec2 point, float width);
    // SDL preedit is transient: draw separately, never insert into edit buffers.
    void DrawImePreedit(const std::string& text, int cursor, int selectionLength);
    ImGuiID ActiveInputId();
    bool InputTextMultiline(const char* label, char* buffer, size_t capacity, ImVec2 size,
                            ImGuiInputTextFlags flags, ImGuiInputTextCallback callback = nullptr,
                            void* userData = nullptr);
    bool InputTextMultiline(const char* label, std::string& buffer, ImVec2 size,
                            ImGuiInputTextFlags flags, ImGuiInputTextCallback callback = nullptr,
                            void* userData = nullptr);
    bool InputText(const char* label, char* buffer, size_t capacity, ImGuiInputTextFlags flags);
}
#else
inline std::string FormatRTL(const std::string& input) { return input; }
#endif
