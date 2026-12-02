#include "src/i18n_helper.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#include <SDL.h>
#include <SDL_opengl.h>
#include <hb.h>
#include <hb-ot.h>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>

static int failures = 0, checks = 0;
static std::string clipboard;
static void Check(bool ok, const char* name)
{
    ++checks;
    if (!ok) { ++failures; std::fprintf(stderr, "FAIL: %s\n", name); }
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    Check(!i18n::Init("/nonexistent/font.ttf"), "missing font fails explicitly");
    Check(i18n::Init(argv[1]), "font initialization");
    if (!i18n::Ready()) return 1;
    Check(FormatRTL("").empty(), "empty text");
    Check(FormatRTL("ABC 123 /tmp/a.cpp 100%\nnext") == "ABC 123 /tmp/a.cpp 100%\nnext", "ASCII unchanged");
    Check(!i18n::HasRTL("Привет"), "Cyrillic remains LTR");
    auto salam = i18n::LayoutText(u8"سلام", 24);
    Check(salam->lines.size()==1 && salam->lines[0].rtl, "RTL paragraph detection");
    Check(FormatRTL(u8"سلام") != u8"سلام", "shaped visual tokens");
    Check(FormatRTL(u8"می‌روم") != FormatRTL(u8"میروم"), "ZWNJ changes joining");
    Check(FormatRTL(u8"سَلَام") != FormatRTL(u8"سلام"), "diacritics retained");
    Check(i18n::LayoutText(u8"سلام\r\nدنیا\n",24)->lines.size()==3, "CRLF and trailing empty line");
    auto mixed=i18n::LayoutText(u8"سلام ABC 123",24);
    float a=-1,b=-1,c=-1,one=-1,two=-1,three=-1;
    for(auto cluster:mixed->lines[0].clusters)
    {
        switch(cluster.begin) {
            case 9:a=cluster.left;break;case 10:b=cluster.left;break;case 11:c=cluster.left;break;
            case 13:one=cluster.left;break;case 14:two=cluster.left;break;case 15:three=cluster.left;break;
        }
    }
    Check(a>=0 && a<b && b<c, "embedded Latin order");
    Check(one>=0 && one<two && two<three, "embedded number order");
    Check(i18n::LayoutText(u8"Hello سلام",24)->lines[0].rtl==false, "first strong Latin base");
    auto wrapped=i18n::LayoutText(u8"این یک متن فارسی طولانی برای بررسی شکستن خط است. نسخه ABC 123 آماده است.",24,170);
    Check(wrapped->lines.size()>3, "logical wrapping");
    for(auto& line:wrapped->lines) Check(line.width<=170.1f, "wrapped line fits");
    for(size_t row=1;row<wrapped->lines.size();++row)
    {
        auto caret=i18n::Caret(*wrapped,wrapped->lines[row].begin,170);
        Check(std::abs(caret.y-row*wrapped->lineHeight)<0.01f,"soft-wrap start belongs to following visual line");
    }
    auto longWord=i18n::LayoutText(u8"سسسسسسسسسسسسسسسسسسسسسسسسسسسسسسسس",24,40);
    Check(longWord->lines.size()>1, "long unbroken word wraps");
    for(auto& line:longWord->lines) Check(line.width<=40.1f, "long word fits");
    Check(i18n::LayoutText(u8"فارسی\tABC\t۱۲۳",24,80)->height>0, "tabs terminate");
    Check(!FormatRTL(std::string(u8"سلام ")+"\xFF").empty(), "invalid UTF-8 sanitized for rendering");
    const char* tricky[]={u8"سلام \u2066ABC 123\u2069 دنیا",u8"\u202Bفارسی\u202C ABC",
        u8"(سلام [۱۲۳])",u8"\u2067\u2069سلام",u8"فارسی\n\nEnglish",u8"اَُِ بّ کٔ",u8"فارسی 😀 test"};
    for(auto text:tricky)
    {
        auto layout=i18n::LayoutText(text,18,90);
        Check(std::isfinite(layout->width) && layout->height>0,"bidi controls and combining marks");
    }
    for(auto& cluster:salam->lines[0].clusters)
    {
        auto p=i18n::Caret(*salam,cluster.begin,240);
        Check(i18n::HitTest(*salam,ImVec2(p.x,p.y+1),240)==cluster.begin, "caret and hit test agree");
    }

    // Compare measured advances with an independent HarfBuzz run.
    auto* blob=hb_blob_create_from_file(argv[1]); auto* face=hb_face_create(blob,0);
    auto* hbfont=hb_font_create(face); hb_ot_font_set_funcs(hbfont);
    int upem=(int)hb_face_get_upem(face); hb_font_set_scale(hbfont,upem,upem);
    auto* buffer=hb_buffer_create(); hb_buffer_add_utf8(buffer,u8"سلام",-1,0,-1);
    hb_buffer_set_direction(buffer,HB_DIRECTION_RTL); hb_buffer_set_script(buffer,HB_SCRIPT_ARABIC);
    hb_buffer_set_language(buffer,hb_language_from_string("fa",-1)); hb_shape(hbfont,buffer,nullptr,0);
    unsigned count; auto* positions=hb_buffer_get_glyph_positions(buffer,&count);
    float expected=0;for(unsigned i=0;i<count;++i)expected+=positions[i].x_advance*24.0f/upem;
    Check(std::abs(salam->width-expected)<0.01f,"width agrees with HarfBuzz");
    hb_buffer_destroy(buffer);hb_font_destroy(hbfont);hb_face_destroy(face);hb_blob_destroy(blob);

    if(SDL_Init(SDL_INIT_VIDEO)!=0) { std::fprintf(stderr,"SDL: %s\n",SDL_GetError()); return 2; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    auto* window=SDL_CreateWindow("Persian rendering verification",0,0,960,720,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
    auto gl=window?SDL_GL_CreateContext(window):nullptr;
    if(!gl) { std::fprintf(stderr,"OpenGL: %s\n",SDL_GetError()); return 2; }
    ImGui::CreateContext(); ImGui::GetIO().IniFilename=nullptr;
    auto* f=ImGui::GetIO().Fonts->AddFontFromFileTTF(argv[1],24);
    Check(i18n::AttachFont(f,argv[1],24),"native glyph loader attachment");
    ImGui_ImplSDL2_InitForOpenGL(window,gl);ImGui_ImplOpenGL3_Init("#version 330 core");
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn=[](ImGuiContext*) { return clipboard.c_str(); };
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn=[](ImGuiContext*,const char* value) { clipboard=value; };
    ImGui_ImplOpenGL3_NewFrame();ImGui_ImplSDL2_NewFrame();ImGui::NewFrame();
    auto savedIme = GImGui->PlatformImeData;
    GImGui->PlatformImeData.WantVisible = true;
    GImGui->PlatformImeData.InputPos = ImVec2(700,640);
    GImGui->PlatformImeData.InputLineHeight = 24;
    auto* foreground = ImGui::GetForegroundDrawList();
    int beforePreview = foreground->VtxBuffer.Size;
    i18n::DrawImePreedit("",0,0);
    Check(foreground->VtxBuffer.Size==beforePreview,"empty preedit emits no geometry");
    i18n::DrawImePreedit("u06cc",5,0);
    Check(foreground->VtxBuffer.Size>beforePreview,"Latin IME preedit renders");
    beforePreview=foreground->VtxBuffer.Size;
    i18n::DrawImePreedit(u8"فارسی",2,2);
    Check(foreground->VtxBuffer.Size>beforePreview,"Persian IME preedit and selection render");
    GImGui->PlatformImeData.WantVisible=false;
    beforePreview=foreground->VtxBuffer.Size;
    i18n::DrawImePreedit(u8"فارسی",0,0);
    Check(foreground->VtxBuffer.Size==beforePreview,"unfocused IME preview stays hidden");
    GImGui->PlatformImeData=savedIme;
    auto visual=FormatRTL(u8"سلام دنیا؛ فارسی با OpenGL 123 و ۱۲۳ (آزمایش) — می‌روم");
    for(const char* p=visual.c_str();*p;)
    {
        unsigned cp;int len=ImTextCharFromUtf8(&cp,p,nullptr);p+=len;
        auto* glyph=f->GetFontBaked(24)->FindGlyphNoFallback(cp);
        Check(glyph!=nullptr,"shaped token has an atlas glyph");
    }
    Check(std::abs(f->CalcTextSizeA(24,FLT_MAX,0,FormatRTL(u8"سلام").c_str()).x-salam->width)<1.1f,
          "native ImGui measurement agrees with layout");
    ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(960,720));
    ImGui::Begin("verification",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted(FormatRTL(u8"سلام دنیا؛ فارسی با OpenGL 123 و ۱۲۳ (آزمایش)").c_str());
    ImGui::TextUnformatted(FormatRTL(u8"می‌روم  |  میروم  |  پ چ ژ گ ک ی  |  سَلَام").c_str());
    ImGui::Text("%s",FormatRTL(u8"پیشرفت 100% — مسیر /tmp/test.cpp").c_str());
    i18n::DrawWrapped(ImGui::GetWindowDrawList(),f,24,ImVec2(20,150),420,IM_COL32_WHITE,
        u8"این یک متن فارسی طولانی برای بررسی شکستن خط است. نسخه ABC 123 آماده است. حروف باید به هم متصل باشند و هر خط از سمت راست شروع شود.");
    i18n::DrawWrapped(ImGui::GetWindowDrawList(),f,24,ImVec2(490,150),430,IM_COL32_WHITE,
        u8"Hello فارسی and English (123) mixed.\nسلام (نسخه ۱۲۳) و [ABC 456]\nنامهٔ فارسی با اعراب و نیم‌فاصله");
    ImGui::SetCursorScreenPos(ImVec2(20,430));
    char preview[512]=u8"این متن در کادر نوشتن است.\nفارسی و English 123 با نیم‌فاصله";
    i18n::InputTextMultiline("preview",preview,sizeof(preview),ImVec2(900,180),0);
    ImGui::End();ImGui::Render();
    glViewport(0,0,960,720);glClearColor(.08f,.09f,.12f,1);glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glFinish();
    Check(glGetError()==GL_NO_ERROR,"OpenGL rendering");
    if(argc>2)
    {
        std::vector<unsigned char> pixels(960*720*3);glReadPixels(0,0,960,720,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
        FILE* out=std::fopen(argv[2],"wb");
        if(out) { std::fprintf(out,"P6\n960 720\n255\n"); for(int y=719;y>=0;--y)std::fwrite(pixels.data()+y*960*3,1,960*3,out);std::fclose(out); }
    }
    char input[1024]=u8"سلام";
    ImGuiID inputId=0;
    bool isActive=false;
    ImVec2 inputOrigin;
    float inputWidth=0;
    auto frame=[&](bool focus=false,bool single=false,bool autoSelect=false) {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::GetIO().DeltaTime=1.0f/60;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(960,720));
        ImGui::Begin("input verification",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        if(focus) ImGui::SetKeyboardFocusHere();
        const char* label=autoSelect ? "rename" : "input";
        inputId=ImGui::GetID(label);
        inputOrigin=ImGui::GetCursorScreenPos();
        inputOrigin.x+=ImGui::GetStyle().FramePadding.x;inputOrigin.y+=ImGui::GetStyle().FramePadding.y;
        inputWidth=600-ImGui::GetStyle().FramePadding.x*2;
        ImGui::SetNextItemWidth(600);
        bool committed=single ? i18n::InputText(label,input,sizeof(input),ImGuiInputTextFlags_EnterReturnsTrue |
                                              (autoSelect ? ImGuiInputTextFlags_AutoSelectAll : 0))
                              : i18n::InputTextMultiline(label,input,sizeof(input),ImVec2(600,160),0);
        isActive=ImGui::IsItemActive();
        ImGui::End();ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        return committed;
    };
    frame(true);frame();
    Check(isActive,"composer gains focus");
    auto* state=ImGui::GetInputTextState(inputId);
    if(state && isActive)
    {
        state->SetSelection(0,0);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,true);frame();
        Check(state->GetCursorPos()==2,"visual Left moves forward in Persian");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,false);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow,true);frame();
        Check(state->GetCursorPos()==0,"visual Right moves backward in Persian");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow,false);frame();
        state->SetSelection(state->TextLen,state->TextLen);
        ImGui::GetIO().AddInputCharactersUTF8(u8" دنیا");frame();
        Check(std::string(input)==u8"سلام دنیا","typing retains logical UTF-8");
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl,true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_A,true);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_A,false);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_C,true);frame();
        Check(clipboard==u8"سلام دنیا","copy contains original Unicode, not glyph tokens");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_C,false);frame();
        clipboard=u8"می‌روم 123";
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V,true);frame();
        Check(std::string(input)==clipboard,"paste replaces selection with logical UTF-8");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V,false);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Z,true);frame();
        Check(std::string(input).empty(),"native undo first removes the pasted insertion");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Z,false);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Z,true);frame();
        Check(std::string(input)==u8"سلام دنیا","undo restores logical text");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Z,false);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl,false);frame();
        auto layout=i18n::LayoutText(input,24,inputWidth);
        auto hit=i18n::Caret(*layout,2,inputWidth);
        ImGui::GetIO().AddMousePosEvent(inputOrigin.x+hit.x,inputOrigin.y+hit.y+10);
        ImGui::GetIO().AddMouseButtonEvent(0,true);frame();
        Check(state->GetCursorPos()==2,"mouse click follows shaped caret position");
        ImGui::GetIO().AddMouseButtonEvent(0,false);frame();
        state->SetSelection(2,8);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,true);frame();
        Check(!state->HasSelection() && state->GetCursorPos()==8,"Left collapses Persian selection without an extra step");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,false);frame();
        state->SetSelection(8,2);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow,true);frame();
        Check(!state->HasSelection() && state->GetCursorPos()==2,"Right collapses reversed Persian selection without an extra step");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow,false);frame();
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift,true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,true);frame();
        Check(state->GetSelectionStart()==2 && state->GetSelectionEnd()==4,"visual Shift+Left selects the next Persian letter");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,false);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift,false);frame();
        auto from=i18n::Caret(*layout,0,inputWidth), to=i18n::Caret(*layout,8,inputWidth);
        ImGui::GetIO().AddMousePosEvent(inputOrigin.x+from.x,inputOrigin.y+from.y+10);
        ImGui::GetIO().AddMouseButtonEvent(0,true);frame();
        ImGui::GetIO().AddMousePosEvent(inputOrigin.x+to.x,inputOrigin.y+to.y+10);frame();
        Check(std::min(state->GetSelectionStart(),state->GetSelectionEnd())==0 &&
              std::max(state->GetSelectionStart(),state->GetSelectionEnd())==8,"mouse drag selects logical Persian bytes");
        ImGui::GetIO().AddMouseButtonEvent(0,false);frame();
    }
    frame(true,true);frame(false,true);
    Check(isActive,"single-line rename input gains focus");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,true);
    Check(frame(false,true),"single-line Enter still commits");
    Check(std::string(input)==u8"سلام دنیا","single-line input retains logical text");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,false);frame(false,true);
    frame(false,true,true);
    ImGui::GetIO().AddMousePosEvent(inputOrigin.x+300,inputOrigin.y+10);
    ImGui::GetIO().AddMouseButtonEvent(0,true);frame(false,true,true);
    state=ImGui::GetInputTextState(inputId);
    Check(state && state->HasSelection() && std::abs(state->GetSelectionEnd()-state->GetSelectionStart())==(int)std::strlen(input),
          "clicking rename preserves AutoSelectAll for Persian");
    ImGui::GetIO().AddMouseButtonEvent(0,false);frame(false,true,true);
    Check(glGetError()==GL_NO_ERROR,"composer OpenGL rendering");
    ImGui_ImplOpenGL3_Shutdown();ImGui_ImplSDL2_Shutdown();ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl);SDL_DestroyWindow(window);SDL_Quit();i18n::Shutdown();
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures?1:0;
}
