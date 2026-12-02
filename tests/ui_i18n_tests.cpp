// Compile the real host/UI helpers into a fixture without starting an agent.
#ifdef _WIN32
#include "../main.cpp"
#else
#define main application_main
#include "../main_linux.cpp"
#undef main
#endif
#include "../ui/ui.cpp"
#include "imgui_internal.h"
#include "test_renderer.h"

int main(int argc, char** argv)
{
    TestRenderer renderer;
    if(!renderer.Create(1000,700)) return 2;
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;
#ifdef _WIN32
    auto* body=AddFont(L"fonts\\Poppins-Medium.ttf",true,15,"C:\\Windows\\Fonts\\segoeui.ttf");
    auto* mono=AddFont(L"CascadiaMono.ttf",false,13,"C:\\Windows\\Fonts\\consola.ttf");
    auto* semi=AddFont(L"fonts\\Poppins-SemiBold.ttf",true,15,"C:\\Windows\\Fonts\\seguisb.ttf");
#else
    auto* body=AddFont("fonts/Poppins-Medium.ttf",15,"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    auto* mono=AddFont("fonts/CascadiaMono.ttf",13,"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
    auto* semi=AddFont("fonts/Poppins-SemiBold.ttf",15,"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
#endif
    if(!i18n::Ready()) return 3;
    ui::SetFonts(body,mono,mono,semi);
    velo::Apply(velo::Preset::Mono);velo::ApplyToImGuiStyle();theme().Animations=false;
    velo::LoadIcons();g_viewAlpha=1;g_boot=0;
    renderer.Init();
    auto& st=chat::Get();st.running=true;st.ready=true;
    chat::Message user;user.role=chat::Message::User;user.appear=1;
    user.text=u8"سلام! این پیام فارسی با نیم‌فاصله و عبارت English 123 برای بررسی نمایش متن است. لطفاً اتصال حروف، عددهای ۱۲۳۴۵ و پرانتز (آزمایش) را بررسی کن.";
    st.msgs.push_back(user);
    chat::Message answer;answer.role=chat::Message::Assistant;answer.appear=1;
    chat::Block block;block.kind=chat::Block::Text;
    block.text=u8"## پاسخ فارسی\nحروف فارسی باید متصل باشند. می‌روم و میروم دو شکل متفاوت دارند.\nمتن ترکیبی با OpenGL 123 و سَلَام نیز نمایش داده می‌شود.\n```cpp\n// توضیح فارسی\nint count = 123;\n```";
    answer.blocks.push_back(block);st.msgs.push_back(answer);
    snprintf(g_input,sizeof(g_input),"%s",u8"این متن هنوز ارسال نشده است؛ فارسی و English 456.\nمی‌توانم فارسی بنویسم و متن اصلی را کپی کنم.");
    int failures=0;
    for(int frame=0;frame<3;++frame)
    {
        renderer.NewFrame();ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(1000,700));
        ImGui::Begin("ui fixture",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        Text(ImGui::GetWindowDrawList(),semi,20,ImVec2(30,20),IM_COL32_WHITE,u8"آزمایش رابط واقعی — abliterated.cli");
        Messages(ImVec2(10,65),ImVec2(990,465),1,900);
        Composer(ImVec2(50,490),ImVec2(950,670),1);
        ImGui::End();ImGui::Render();
        renderer.Render();
        if(!renderer.Healthy())++failures;
    }
    if(argc>2 && !renderer.Save(argv[2]))++failures;
    if(st.msgs[0].text!=user.text)++failures;
    if(std::string(g_input)!=u8"این متن هنوز ارسال نشده است؛ فارسی و English 456.\nمی‌توانم فارسی بنویسم و متن اصلی را کپی کنم.")++failures;
    const auto ellipsis=Ellipsize(body,15,u8"این یک عنوان فارسی طولانی است",90);
    for(const char* p=ellipsis.c_str();*p;){unsigned cp;int n=ImTextCharFromUtf8(&cp,p,nullptr);if(cp==0xFFFD||n<=0){++failures;break;}p+=n;}
    st.running=false;
    renderer.ShutdownBackends();ImGui::DestroyContext();i18n::Shutdown();
    printf("ui_frames=3 failures=%d logical_buffers_preserved=1\n",failures);
    return failures?1:0;
}
