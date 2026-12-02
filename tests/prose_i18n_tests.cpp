// Render the production message path without agents, history or clipboard access.
#ifdef _WIN32
#define wWinMain application_wWinMain
#include "../main.cpp"
#undef wWinMain
#else
#define main application_main
#include "../main_linux.cpp"
#undef main
#endif
#include "../ui/ui.cpp"
#include "test_renderer.h"
#include <cstdio>
int main(int argc,char** argv)
{
    TestRenderer renderer;if(!renderer.Create(1100,720))return 2;
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;
#ifdef _WIN32
    auto* body=AddFont(L"fonts\\Poppins-Medium.ttf",true,15,"C:\\Windows\\Fonts\\segoeui.ttf");
#else
    auto* body=AddFont("fonts/Poppins-Medium.ttf",15,"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
#endif
    ui::SetFonts(body,body,body,body);velo::Apply(velo::Preset::Mono);velo::ApplyToImGuiStyle();theme().Animations=false;
    renderer.Init();g_viewAlpha=1;
    const std::string message=u8"## فارسی و English در یک پیام\n`Bun` از `getaddrinfo()` استفاده می‌کند؛ زمان پاسخ `(379 ms)` است. مسیر قدیمی DNS را بررسی کردم.\n- فایل `/tmp/report-123.txt` را با دستور `cat report.txt` باز کنید.\n12. مقدار `version=2.0` را تغییر ندهید؛ نتیجه باید ۱۲۳ باشد.\n> متن فارسی با `OpenGL 3.3` و پرانتز (آزمایش).\nEnglish comes first here, with Persian (سلام) and version 123.\n```cpp\n// توضیح فارسی\nint count = 123;\n```";
    for(int frame=0;frame<3;++frame) {
        renderer.NewFrame();ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(1100,720));
        ImGui::Begin("prose",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove);
        Prose(ImGui::GetWindowDrawList(),ImVec2(25,30),640,message,1,1);
        Prose(ImGui::GetWindowDrawList(),ImVec2(720,30),355,message,1,2);
        ImGui::End();ImGui::Render();renderer.Render();
    }
    bool ok=renderer.Healthy() && argc>2 && renderer.Save(argv[2]);
    int checks=0;
    auto check=[&](bool condition,const char* name){++checks;if(!condition){ok=false;fprintf(stderr,"FAIL: %s\n",name);}};
    const auto clean=CleanInline(u8"`Bun` از `getaddrinfo()` استفاده می‌کند؛ زمان پاسخ `(379 ms)` است.");
    auto layout=i18n::LayoutText(clean,15);
    check(layout->lines.front().rtl,"leading inline code does not force Persian prose to LTR");
    auto english=i18n::LayoutText(CleanInline(u8"English with `سلام` and version 123."),15);
    check(!english->lines.front().rtl,"Persian inline code does not force English prose to RTL");
    const auto& line=layout->lines.front();
    for (const std::string token : {"Bun", "getaddrinfo()", "(379 ms)"}) {
        size_t begin=clean.find(token);float previous=-1;
        for(size_t i=begin;i<begin+token.size();++i) {
            auto cluster=std::find_if(line.clusters.begin(),line.clusters.end(),[&](const i18n::Cluster& c){return c.begin==int(i);});
            check(cluster!=line.clusters.end(),"every inline-code character has a visual cluster");
            if(cluster!=line.clusters.end()){check(cluster->left>=previous,"inline-code punctuation and letters retain LTR order");previous=cluster->left;}
        }
    }
    for(float width:{120.0f,355.0f,640.0f}) {
        auto wrapped=i18n::LayoutText(clean,15,width);
        for(const auto& row:wrapped->lines){check(row.rtl,"wrapped lines inherit Persian paragraph direction");check(row.width<=width+0.1f,"mixed prose fits narrow and wide windows");}
    }
    auto compact=i18n::LayoutText(clean,15,355);
    size_t unit=clean.find("(379 ms)");bool unitTogether=false;
    for(const auto& row:compact->lines) if(row.begin<=int(unit) && row.end>=int(unit+8))unitTogether=true;
    check(unitTogether,"short code expression and parentheses stay on the same wrapped line");
    auto longCode=i18n::LayoutText(CleanInline(u8"فارسی `"+std::string(200,'x')+"`"),15,120);
    check(longCode->lines.size()>1,"oversized code spans still wrap");
    for(const auto& row:longCode->lines)check(row.width<=120.1f,"oversized code spans fit the viewport");
    check(CleanInline("**English** `x_y**z`")=="English x_y**z","code contents survive formatting cleanup");
    check(CleanInline(u8"فارسی `cat file") == u8"فارسی \u2068cat file\u2069","streaming code span has a balanced display isolate");
    check(CleanInline(u8"فارسی ``a`b``") == u8"فارسی \u2068a`b\u2069","double backticks preserve embedded backtick");
    check(message.find(u8"\u2068")==std::string::npos,"display isolation never mutates original message");
    fprintf(stdout,"Prose: %d checks, %s\n",checks,ok?"PASS":"FAIL");
    renderer.ShutdownBackends();ImGui::DestroyContext();i18n::Shutdown();
    return ok?0:1;
}
