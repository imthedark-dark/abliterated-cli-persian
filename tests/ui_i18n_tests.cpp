// Compile the real host/UI helpers into a fixture without starting an agent.
#ifdef _WIN32
#include "../main.cpp"
#else
#define main application_main
#include "../main_linux.cpp"
#undef main
#endif
#include "warp_button_fixture.h"
#define warp test_warp
#include "../ui/ui.cpp"
#undef warp
#include "imgui_internal.h"
#include "test_renderer.h"
#ifndef _WIN32
extern ImGuiKey ImGui_ImplSDL2_KeyEventToImGuiKey(SDL_Keycode, SDL_Scancode);
#endif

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
    g_input=u8"این متن هنوز ارسال نشده است؛ فارسی و English 456.\nمی‌توانم فارسی بنویسم و متن اصلی را کپی کنم.";
    int failures=0, frames=0;
    ImGuiID composerId=0;
    auto frame=[&]()
    {
        ++frames;
        renderer.NewFrame(false);ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(1000,700));
        ImGui::Begin("ui fixture",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        Text(ImGui::GetWindowDrawList(),semi,20,ImVec2(30,20),IM_COL32_WHITE,u8"آزمایش رابط واقعی — abliterated.cli");
        Messages(ImVec2(10,65),ImVec2(990,465),1,900);
        Composer(ImVec2(50,490),ImVec2(950,670),1);
        composerId=ImGui::GetID("##compose");
        ImGui::End();ImGui::Render();
        renderer.Render();
        if(!renderer.Healthy())++failures;
    };
    renderer.NewFrame();
    for(int i=0;i<3;++i)frame();
    if(argc>2 && !renderer.Save(argv[2]))++failures;
    if(st.msgs[0].text!=user.text)++failures;
    if(std::string(g_input)!=u8"این متن هنوز ارسال نشده است؛ فارسی و English 456.\nمی‌توانم فارسی بنویسم و متن اصلی را کپی کنم.")++failures;
    const auto ellipsis=Ellipsize(body,15,u8"این یک عنوان فارسی طولانی است",90);
    for(const char* p=ellipsis.c_str();*p;){unsigned cp;int n=ImTextCharFromUtf8(&cp,p,nullptr);if(cp==0xFFFD||n<=0){++failures;break;}p+=n;}
    // Exercise the real Composer callbacks, not just an isolated InputText.
    int composerChecks=0;
    auto check=[&](bool ok,const char* name){++composerChecks;if(!ok){++failures;fprintf(stderr,"FAIL: %s\n",name);}};
#ifndef _WIN32
    for(auto scan:{SDL_SCANCODE_A,SDL_SCANCODE_C,SDL_SCANCODE_V,SDL_SCANCODE_X,SDL_SCANCODE_Z,SDL_SCANCODE_Y})
        check(ImGui_ImplSDL2_KeyEventToImGuiKey(0x0634,scan)==ImGuiKey_A+scan-SDL_SCANCODE_A,
              "SDL non-Latin shortcut retains its physical letter key");
    check(ImGui_ImplSDL2_KeyEventToImGuiKey(SDLK_q,SDL_SCANCODE_A)==ImGuiKey_Q,
          "SDL Latin layouts retain their normal translated shortcuts");
#endif
    static std::string clipboard;
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn=[](ImGuiContext*){return clipboard.c_str();};
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn=[](ImGuiContext*,const char* s){clipboard=s;};
    st.ready=false; // A test must never send to an agent, including on accidental Enter.
    g_focusInput=true;frame();frame();
    auto* state=ImGui::GetInputTextState(composerId);
    check(state && i18n::ActiveInputId()==composerId,"real composer accepts focus");
    auto key=[&](ImGuiKey k,bool down){ImGui::GetIO().AddKeyEvent(k,down);frame();};
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_A,true);key(ImGuiKey_A,false);
    check(state && state->HasSelection(),"real composer Ctrl+A selects");
    key(ImGuiKey_C,true);key(ImGuiKey_C,false);
    check(clipboard==g_input,"real composer copies logical Unicode");
    clipboard=u8"خط اول فارسی\nSecond line 123\nخط سوم";
    key(ImGuiKey_V,true);
    check(std::string(g_input)==clipboard,"real composer pastes every line unchanged");
    check(!g_enterHit,"pasted newlines never act as Send");
    key(ImGuiKey_V,false);key(ImGuiMod_Ctrl,false);
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_A,true);key(ImGuiKey_A,false);key(ImGuiMod_Ctrl,false);
    key(ImGuiMod_Shift,true);key(ImGuiKey_Insert,true);
    check(std::string(g_input)==clipboard && !g_enterHit,"Shift+Insert preserves multiline clipboard text");
    key(ImGuiKey_Insert,false);key(ImGuiMod_Shift,false);
    const std::string pasted=g_input;
    key(ImGuiKey_Enter,true);
    check(g_enterHit && std::string(g_input)==pasted,"plain Enter still requests Send without inserting a newline");
    key(ImGuiKey_Enter,false);
    key(ImGuiMod_Shift,true);key(ImGuiKey_Enter,true);
    check(!g_enterHit && std::string(g_input)==pasted+"\n","Shift+Enter inserts one newline without sending");
    key(ImGuiKey_Enter,false);key(ImGuiMod_Shift,false);
    auto mouse=[&](float x,float y,int button){
        ImGui::GetIO().AddMousePosEvent(x,y);frame();
        ImGui::GetIO().AddMouseButtonEvent(button,true);frame();
        ImGui::GetIO().AddMouseButtonEvent(button,false);frame();
    };
    auto menu=[&](int row){
        mouse(500,525,1);frame();
        auto* popup=GImGui->OpenPopupStack.empty()?nullptr:GImGui->OpenPopupStack.back().Window;
        check(popup!=nullptr,"composer right-click opens editing menu");
        if(popup) mouse(popup->Pos.x+35,popup->Pos.y+ImGui::GetStyle().WindowPadding.y+
                        (14.5f+ImGui::GetStyle().ItemSpacing.y)*(row+0.5f),0);
        frame();frame();
    };
    menu(3);
    state=ImGui::GetInputTextState(composerId);
    check(state && state->HasSelection() && abs(state->GetSelectionEnd()-state->GetSelectionStart())==int(g_input.size()),
          "context menu Select all selects the full draft");
    menu(0);
    check(clipboard==g_input,"context menu Copy preserves the selected draft");
    menu(1);
    check(!g_input[0],"context menu Cut removes only selected text");
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_Z,true);key(ImGuiKey_Z,false);key(ImGuiMod_Ctrl,false);
    check(std::string(g_input)==pasted+"\n","context menu cut can be undone");
    menu(3);
    clipboard=u8"چسباندن از منو\nMenu paste";
    menu(2);
    check(std::string(g_input)==clipboard && !g_enterHit,"context menu Paste replaces selection and preserves lines");
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_Z,true);key(ImGuiKey_Z,false);key(ImGuiMod_Ctrl,false);
    check(std::string(g_input)==pasted+"\n","context menu paste can be undone");
    ComposerSet("",false);frame();frame();
    clipboard=u8"اولین متن\nFirst paste";menu(2);
    check(std::string(g_input)==clipboard,"context menu pastes Persian into an empty composer");
    std::string longText;
    for(int i=0;i<1200;++i)longText+=u8"متن بلند فارسی با نیم‌فاصله و English 123\n";
    ComposerSet("",false);frame();frame();clipboard=longText;
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_V,true);key(ImGuiKey_V,false);key(ImGuiMod_Ctrl,false);
    check(g_input==longText,"keyboard paste preserves a complete Persian draft larger than 64 KiB");
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_A,true);key(ImGuiKey_A,false);key(ImGuiKey_C,true);key(ImGuiKey_C,false);key(ImGuiMod_Ctrl,false);
    check(clipboard==longText,"large draft selection and copy preserve every byte");
    clipboard=longText+u8"پایان متن";menu(2);
    check(g_input==clipboard,"context paste grows an already large draft without truncation");
    // A real drag through the shaped composer must produce a logical selection.
    ComposerSet(u8"سلام فارسی",false);frame();frame();
    auto layout=i18n::LayoutText(g_input,14.5f,870);
    auto from=i18n::Caret(*layout,0,870),to=i18n::Caret(*layout,8,870);
    ImGui::GetIO().AddMousePosEvent(65+from.x,503+from.y+7);frame();
    ImGui::GetIO().AddMouseButtonEvent(0,true);frame();
    ImGui::GetIO().AddMousePosEvent(65+to.x,503+to.y+7);frame();
    state=ImGui::GetInputTextState(composerId);
    check(state && state->HasSelection(),"dragging in the real Persian composer selects text");
    ImGui::GetIO().AddMouseButtonEvent(0,false);frame();
    st.running=false;g_focusInput=true;frame();frame();
    key(ImGuiMod_Ctrl,true);key(ImGuiKey_A,true);key(ImGuiKey_A,false);key(ImGuiKey_C,true);key(ImGuiKey_C,false);key(ImGuiMod_Ctrl,false);
    check(clipboard==g_input,"ended session still allows draft selection and copying");
    const std::string ended=g_input;
    ImGui::GetIO().AddInputCharactersUTF8("blocked");frame();
    check(std::string(g_input)==ended,"ended session draft stays read-only");
    mouse(100,110,1);frame();
    auto* popup=GImGui->OpenPopupStack.empty()?nullptr:GImGui->OpenPopupStack.back().Window;
    check(popup!=nullptr,"message right-click opens selectable text");
    if(popup)
    {
        mouse(popup->Pos.x+35,popup->Pos.y+ImGui::GetStyle().WindowPadding.y+8,0);
        check(clipboard==user.text,"message Copy all preserves logical Persian Unicode");
        mouse(popup->Pos.x+150,popup->Pos.y+65,0);
        key(ImGuiMod_Ctrl,true);key(ImGuiKey_A,true);key(ImGuiKey_A,false);
        auto* selected=ImGui::GetInputTextState(i18n::ActiveInputId());
        check(selected && selected->HasSelection(),"message viewer supports text selection");
        key(ImGuiKey_C,true);key(ImGuiKey_C,false);key(ImGuiMod_Ctrl,false);
        check(clipboard==user.text,"message selection copies original text");
        if(argc>2 && !renderer.Save((std::string(argv[2])+".selection.ppm").c_str()))++failures;
        ImGui::GetIO().AddInputCharactersUTF8("blocked");frame();
        check(st.msgs[0].text==user.text,"message selection never edits chat history");
    }
    check(MessageCopyText(answer)==block.text,"assistant copy includes text and code without altering Markdown");
    check(ToolBackend(ui::Tool_Claude)==chat::Backend::Claude &&
          ToolBackend(ui::Tool_OpenCode)==chat::Backend::OpenCode &&
          ToolBackend(ui::Tool_Antigravity)==chat::Backend::Antigravity &&
          ToolBackend(ui::Tool_DeepSeek)==chat::Backend::DeepSeek,
          "all launcher cards route to the correct backend");
    st.backend=chat::Backend::DeepSeek;st.ready=true;st.busy=false;
    Submit(u8"تصویر من",{chat::Attachment{{1,2,3},"image/png"}});
    check(g_input==u8"تصویر من" && g_pendingAtts.size()==1 && st.msgs.back().error,
          "unsupported DeepSeek attachment preserves draft and image with a visible error");
    printf("composer_checks=%d\n",composerChecks);
    // Exercise the real launcher at its minimum size. All WARP actions above
    // are replaced with counted asynchronous states, never host commands.
    int warpChecks=0;
    auto warpCheck=[&](bool ok,const char* name){++warpChecks;if(!ok){++failures;fprintf(stderr,"FAIL: %s\n",name);}};
    ImRect warpRect, warpClip;
    g_set.tool=ui::Tool_OpenCode;g_set.ocRotateIp=false;g_promptOpen=false;
    g_models={"Default"};g_modelPtrs={g_models[0].c_str()};g_modelsReady=true;
    auto launcherFrame=[&]()
    {
        ++frames;PumpWarpButton();
        renderer.NewFrame(false);ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(10,10));ImGui::SetNextWindowSize(kLauncherSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::Begin("warp launcher fixture",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        LauncherView(ImGui::GetWindowDrawList(),ImGui::GetWindowPos(),kLauncherSize.x,kLauncherSize.y);
        ImGui::End();ImGui::PopStyleVar();
        for(auto* window:GImGui->Windows)
            if(window->Active && strstr(window->Name,"##ocrotstatus"))
            {
                warpRect=ImRect(window->DC.CursorStartPos,ImVec2(window->DC.CursorStartPos.x+254,window->DC.CursorStartPos.y+30));
                warpClip=window->ClipRect;
            }
        ImGui::Render();renderer.Render();
        if(!renderer.Healthy())++failures;
    };
    auto clickWarp=[&]()
    {
        const auto centre=warpRect.GetCenter();
        ImGui::GetIO().AddMousePosEvent(centre.x,centre.y);launcherFrame();
        ImGui::GetIO().AddMouseButtonEvent(0,true);launcherFrame();
        ImGui::GetIO().AddMouseButtonEvent(0,false);launcherFrame();
    };
    // Close the selection popup left by the composer fixture.
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,true);frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,false);frame();
    launcherFrame();launcherFrame();
    warpCheck(warpClip.Contains(warpRect),"WARP button is fully visible at 560x404");
    warpCheck(warpRect.Max.y<10+kLauncherSize.y-30-16-kBtnH,"WARP row does not overlap Launch");
    clickWarp();
    warpCheck(test_warp::connects==0 && test_warp::installs==0,"checking state rejects clicks");
    test_warp::installed=true;test_warp::state=warp::State::Disconnected;launcherFrame();
    ImGui::GetIO().AddMousePosEvent(580,20);launcherFrame();
    if(argc>2 && !renderer.Save((std::string(argv[2])+".warp-disconnected.ppm").c_str()))++failures;
    clickWarp();
    warpCheck(test_warp::connects==1 && !WarpReady(),"disconnected button starts connection without a premature tick");
    clickWarp();
    warpCheck(test_warp::connects==1,"connecting rejects duplicate clicks");
    test_warp::state=warp::State::Failed;test_warp::error="Simulated connection failure";
    launcherFrame();clickWarp();
    warpCheck(test_warp::connects==2,"failed connection can be retried");
    test_warp::state=warp::State::Connected;test_warp::proxyReady=false;launcherFrame();
    warpCheck(!WarpReady(),"unverified proxy cannot show a connected tick");
    clickWarp();warpCheck(test_warp::connects==3,"connected daemon with unready proxy can be retried");
    test_warp::state=warp::State::Connected;test_warp::proxyReady=true;test_warp::error.clear();test_warp::ip="192.0.2.1";
    ImGui::GetIO().AddMousePosEvent(580,20);
    launcherFrame();
    warpCheck(WarpReady(),"confirmed proxy connection shows the ready state");
    if(argc>2 && !renderer.Save((std::string(argv[2])+".warp-connected.ppm").c_str()))++failures;
    clickWarp();warpCheck(test_warp::connects==3,"connected button never disconnects or reconnects");
    test_warp::state=warp::State::Disconnected;
    warpCheck(!WarpReady(),"disconnected state clears tick even with cached proxy success");
    test_warp::installed=false;test_warp::state=warp::State::NotInstalled;test_warp::proxyReady=false;
    launcherFrame();clickWarp();
    warpCheck(test_warp::installs==1 && g_warpConnectAfterInstall && test_warp::connects==3,"missing WARP starts installation before connection");
    clickWarp();warpCheck(test_warp::installs==1,"downloading rejects duplicate installs");
    test_warp::install=warp::Install::Installing;test_warp::installed=true;launcherFrame();
    warpCheck(test_warp::connects==3,"binary appearing before installer completion does not connect early");
    g_set.tool=ui::Tool_Claude;test_warp::install=warp::Install::Done;launcherFrame();launcherFrame();
    warpCheck(test_warp::connects==4 && !g_warpConnectAfterInstall,"finished install connects exactly once even after changing tools");
    g_set.tool=ui::Tool_OpenCode;test_warp::state=warp::State::NotInstalled;test_warp::installed=false;
    launcherFrame();clickWarp();
    test_warp::install=warp::Install::Failed;test_warp::error="Simulated permission denial";launcherFrame();
    warpCheck(!g_warpConnectAfterInstall && test_warp::connects==4 && !WarpReady(),"install failure clears pending action without connection or tick");
    clickWarp();warpCheck(test_warp::installs==3,"failed installer can be retried");
    test_warp::install=warp::Install::Done;launcherFrame();
    warpCheck(!g_warpButtonError.empty() && test_warp::connects==4,"missing binary after install reports failure instead of connecting");
    clickWarp();warpCheck(test_warp::installs==4 && g_warpButtonError.empty(),"retry clears stale install error");
    test_warp::install=warp::Install::Failed;launcherFrame();
    test_warp::installed=true;test_warp::state=warp::State::Disconnected;test_warp::install=warp::Install::Idle;
    g_set.ocRotateIp=true;launcherFrame();clickWarp();
    warpCheck(test_warp::connects==5 && g_set.ocRotateIp,"connect button preserves enabled rotation setting");
    warpCheck(test_warp::rotations==0 && test_warp::ensures==0 && test_warp::installAll==0,"new button never invokes rotation or installs another agent");
    g_set.ocRotateIp=false;test_warp::state=warp::State::Disconnected;launcherFrame();clickWarp();
    warpCheck(test_warp::connects==6 && !g_set.ocRotateIp,"connect button also preserves disabled rotation setting");
    printf("warp_button_checks=%d\n",warpChecks);
    st.running=false;
    renderer.ShutdownBackends();ImGui::DestroyContext();i18n::Shutdown();
    printf("ui_frames=%d failures=%d logical_buffers_preserved=1\n",frames,failures);
    return failures?1:0;
}
