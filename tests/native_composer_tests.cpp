// Real chat composer fixture. No agent process, settings, network, or user history.
#define main application_main
#include "../main_linux.cpp"
#undef main
#include <SDL_syswm.h>
#undef None
#undef Bool
#undef Status
#include "imgui_internal.h"
#include "../ui/ui.cpp"
#include "../chat/json.h"
#include <fstream>

static int sendKeys=0,queueKeys=0,fullCalls=0,maxCalls=0;
static bool nativeUsed=false;
static bool ProbeCompose(ImVec2 pos,ImVec2 size,std::string& text,bool editable,bool focus,ui::ComposerEvents& events)
{
    nativeUsed=native_composer::Draw(pos,size,text,editable,focus,events);
    sendKeys+=events.send;queueKeys+=events.queue;
    // Only partial slash completion reaches the UI. No agent is ready and
    // ordinary Send/Queue requests are counted without submitting anything.
    if (text != "/h") events.send=false;
    events.queue=false;
    return nativeUsed;
}
int main(int argc,char** argv)
{
    if(argc!=2)return 2;
    const std::string dir=argv[1];
    const bool windowTest = std::getenv("ABLITERATED_WINDOW_TEST") != nullptr;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    g_window=SDL_CreateWindow("Native chat composer verification",20,20,1000,700,SDL_WINDOW_OPENGL|SDL_WINDOW_RESIZABLE|(windowTest ? SDL_WINDOW_BORDERLESS : 0));
    g_gl=g_window?SDL_GL_CreateContext(g_window):nullptr;if(!g_gl)return 3;
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto* font=AddFont("fonts/Poppins-Medium.ttf",15,"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    ui::SetFonts(font,font,font,font);velo::Apply(velo::Preset::Mono);velo::ApplyToImGuiStyle();theme().Animations=false;
    ImGui_ImplSDL2_InitForOpenGL(g_window,g_gl);ImGui_ImplOpenGL3_Init("#version 330 core");
    if(!native_composer::Init(g_window))return 4;
    ui::Host host;host.Compose=ProbeCompose;
    if (windowTest) {
        host.ToggleMaximize=[](){++maxCalls;window_sdl::ToggleMaximize();};host.ToggleFullscreen=[](){++fullCalls;window_sdl::ToggleFullscreen();};
        host.WindowMaximized=window_sdl::IsMaximized;host.IsFullscreen=window_sdl::IsFullscreen;
        host.Minimize=[](){SDL_MinimizeWindow(g_window);};
        g_chatMode=true;g_expand=1;g_boot=0;window_sdl::Init(g_window);
    }
    ui::SetHost(host);
    auto& st=chat::Get();st.running=true;st.ready=false;g_focusInput=true;
    st.commands={{"help","Help",""},{"history","History",""}};
    SDL_SysWMinfo wm{};SDL_VERSION(&wm.version);SDL_GetWindowWMInfo(g_window,&wm);
    {std::ofstream out(dir+"/window");out<<wm.info.x11.window;}
    bool running=true;float composerHeight=350;auto started=SDL_GetTicks();unsigned lastStatus=0;
    std::ofstream eventsLog(dir+"/events.log");
    while(running && SDL_GetTicks()-started<180000)
    {
        SDL_Event event;
        while(SDL_PollEvent(&event))
        {
            if(event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP)
                eventsLog<<"mouse "<<event.type<<" "<<event.button.x<<","<<event.button.y<<std::endl;
            native_composer::ProcessEvent(event);ProcessImeEvent(event);ImGui_ImplSDL2_ProcessEvent(&event);if(event.type==SDL_QUIT)running=false;
            if(windowTest)window_sdl::ProcessEvent(event,!g_imePreedit.empty());
            if(event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP)
                eventsLog<<"corrected "<<event.type<<" "<<event.button.x<<","<<event.button.y<<std::endl;
        }
        std::ifstream commandFile(dir+"/command.json");
        if(commandFile)
        {
            std::string line((std::istreambuf_iterator<char>(commandFile)),{});commandFile.close();std::remove((dir+"/command.json").c_str());
            auto command=json::Parse(line);
            if(command["text"].IsString())ComposerSet(command["text"].Str(),false);
            if(!command["running"].IsNull())st.running=command["running"].Truthy();
            if(!command["composerHeight"].IsNull())composerHeight=float(command["composerHeight"].Num());
            if(command["stop"].Truthy())running=false;
            if(windowTest) {
                auto action=command["windowAction"].Str();
                if(action=="maximize")window_sdl::ToggleMaximize();
                if(action=="fullscreen")window_sdl::ToggleFullscreen();
                if(action=="minimize")SDL_MinimizeWindow(g_window);
                if(action=="restore")SDL_RestoreWindow(g_window);
                if(action=="launcher")g_chatMode=false;
                if(action=="chat")g_chatMode=true;
                if(!command["width"].IsNull())SDL_SetWindowSize(g_window,int(command["width"].Num()),int(command["height"].Num()));
            }
        }
        if(windowTest)window_sdl::Sync();
        ImGui_ImplOpenGL3_NewFrame();ImGui_ImplSDL2_NewFrame();ImGui::NewFrame();native_composer::BeginFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("fixture",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings);
        if(windowTest) {
            TitleBar(ImGui::GetWindowDrawList(),ImVec2(0,0),ImGui::GetIO().DisplaySize.x);
            ImGui::SetCursorPosY(50);
        }
        ImGui::TextUnformatted("Native Linux chat editor / keyboard and clipboard verification");
        if(ImGui::Button("Outside editor"))ImGui::OpenPopup("fixture menu");
        ImVec2 buttonMin=ImGui::GetItemRectMin(),buttonMax=ImGui::GetItemRectMax();
        if(ImGui::BeginPopup("fixture menu"))
        { ImGui::TextUnformatted("Standard app popup remains usable");ImGui::EndPopup(); }
        ImGui::SetCursorPos(ImVec2(20,100));
        Composer(ImVec2(30,150),ImVec2(ImGui::GetIO().DisplaySize.x-30,150+composerHeight),1);
        bool popup=ImGui::IsPopupOpen("fixture menu");
        ImGui::End();native_composer::EndFrame();UpdateImeFocus();ImGui::Render();
        int w,h;SDL_GL_GetDrawableSize(g_window,&w,&h);glViewport(0,0,w,h);glClearColor(.04f,.04f,.04f,1);glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());SDL_GL_SwapWindow(g_window);
        if(windowTest)window_sdl::UpdateCursor();
        if(SDL_GetTicks()-lastStatus>40)
        {
            lastStatus=SDL_GetTicks();
            std::ofstream out(dir+"/status.tmp");
            int wx,wy,ww,wh;SDL_GetWindowPosition(g_window,&wx,&wy);SDL_GetWindowSize(g_window,&ww,&wh);
            out<<"{\"fullscreenCalls\":"<<fullCalls<<",\"maximizeCalls\":"<<maxCalls<<",\"geometry\":["<<wx<<","<<wy<<","<<ww<<","<<wh<<"],\"flags\":"<<SDL_GetWindowFlags(g_window)<<",\"native\":"<<(nativeUsed?"true":"false")<<",\"popup\":"<<(popup?"true":"false")<<",\"send\":"<<sendKeys<<",\"queue\":"<<queueKeys
               <<",\"slashSelection\":"<<g_slashSel<<",\"slashDismissed\":"<<(g_slashDismissed?"true":"false")
               <<",\"mouse\":["<<ImGui::GetIO().MousePos.x<<","<<ImGui::GetIO().MousePos.y<<"],\"button\":["<<buttonMin.x<<","<<buttonMin.y<<","<<buttonMax.x<<","<<buttonMax.y<<"],\"text\":"<<json::Quote(g_input)<<"}";
            out.close();rename((dir+"/status.tmp").c_str(),(dir+"/status.json").c_str());
        }
        SDL_Delay(5);
    }
    st.running=false;
    if(windowTest)window_sdl::Shutdown();
    native_composer::Shutdown();
    ImGui_ImplOpenGL3_Shutdown();ImGui_ImplSDL2_Shutdown();ImGui::DestroyContext();i18n::Shutdown();
    SDL_GL_DeleteContext(g_gl);SDL_DestroyWindow(g_window);SDL_Quit();
    return 0;
}
