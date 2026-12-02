// Interactive X11/IBus integration probe. No synthetic ImGui/SDL text events.
#define main application_main
#include "../main_linux.cpp"
#undef main
#include <SDL_syswm.h>
#include <fstream>

int main(int argc, char** argv)
{
    if(argc!=2)return 2;
    const std::string dir=argv[1];
    SDL_SetHint(SDL_HINT_IME_SHOW_UI,"1");
    SDL_SetHint(SDL_HINT_IME_INTERNAL_EDITING,"0");
    if(SDL_Init(SDL_INIT_VIDEO)!=0)return 2;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    auto* w=SDL_CreateWindow("Persian system keyboard verification",80,80,900,500,SDL_WINDOW_OPENGL);
    auto gl=w?SDL_GL_CreateContext(w):nullptr;if(!gl)return 3;
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;
    AddFont("fonts/Poppins-Medium.ttf",24,"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    if(!i18n::Ready())return 4;
    ImGui_ImplSDL2_InitForOpenGL(w,gl);ImGui_ImplOpenGL3_Init("#version 330 core");
    SDL_SysWMinfo wm{};SDL_VERSION(&wm.version);SDL_GetWindowWMInfo(w,&wm);
    {std::ofstream out(dir+"/window");out<<wm.info.x11.window;}
    std::ofstream events(dir+"/events.txt");
    char* oldClipboard=SDL_GetClipboardText();
    char multi[4096]={},single[4096]={};bool run=true;int frame=0;
    auto started=SDL_GetTicks();int committed=0,editing=0,submissions=0;
    while(run && SDL_GetTicks()-started<90000)
    {
        SDL_Event e;
        while(SDL_PollEvent(&e))
        {
            if(e.type==SDL_QUIT)run=false;
            if(e.type==SDL_TEXTINPUT){++committed;events<<"commit: "<<e.text.text<<std::endl;}
            if(e.type==SDL_TEXTEDITING){++editing;events<<"preedit: "<<e.edit.text<<std::endl;}
            if(e.type==SDL_KEYDOWN)events<<"key: "<<SDL_GetKeyName(e.key.keysym.sym)<<" text_input="<<SDL_IsTextInputActive()<<std::endl;
            ProcessImeEvent(e);ImGui_ImplSDL2_ProcessEvent(&e);
        }
        if(std::ifstream(dir+"/stop").good())run=false;
        ImGui_ImplOpenGL3_NewFrame();ImGui_ImplSDL2_NewFrame();ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(900,500));
        ImGui::Begin("system probe",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextUnformatted(FormatRTL(u8"آزمایش ورود فارسی با کیبورد سیستم و IBus").c_str());
        ImGui::SetCursorPos(ImVec2(30,90));
        i18n::InputTextMultiline("##multi",multi,sizeof(multi),ImVec2(840,180),0);
        bool multiActive=ImGui::IsItemActive();
        ImGui::SetCursorPos(ImVec2(30,330));ImGui::SetNextItemWidth(840);
        if(i18n::InputText("##single",single,sizeof(single),ImGuiInputTextFlags_EnterReturnsTrue))++submissions;
        bool singleActive=ImGui::IsItemActive();
        ImGui::End();UpdateImeFocus();i18n::DrawImePreedit(g_imePreedit,g_imeCursor,g_imeSelection);ImGui::Render();
        glViewport(0,0,900,500);glClearColor(.06f,.07f,.09f,1);glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glFinish();
        if(!run)
        {
            std::vector<unsigned char> pixels(900*500*3);glReadPixels(0,0,900,500,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
            std::ofstream out(dir+"/screen.ppm",std::ios::binary);out<<"P6\n900 500\n255\n";
            for(int y=499;y>=0;--y)out.write((char*)pixels.data()+y*900*3,900*3);
        }
        SDL_GL_SwapWindow(w);
        if(frame++%3==0)
        {
            {std::ofstream out(dir+"/multi.tmp");out<<multi;}rename((dir+"/multi.tmp").c_str(),(dir+"/multi.txt").c_str());
            {std::ofstream out(dir+"/single.tmp");out<<single;}rename((dir+"/single.tmp").c_str(),(dir+"/single.txt").c_str());
            {std::ofstream out(dir+"/preedit.tmp");out<<g_imePreedit;}rename((dir+"/preedit.tmp").c_str(),(dir+"/preedit.txt").c_str());
            {std::ofstream out(dir+"/active.txt");out<<"multi="<<multiActive<<" single="<<singleActive;}
            {std::ofstream out(dir+"/submissions.txt");out<<submissions;}
            {char* text=SDL_GetClipboardText();std::ofstream out(dir+"/clipboard.txt");if(text)out<<text;SDL_free(text);}
        }
        SDL_Delay(10);
    }
    SDL_SetClipboardText(oldClipboard?oldClipboard:"");SDL_free(oldClipboard);
    ImGui_ImplOpenGL3_Shutdown();ImGui_ImplSDL2_Shutdown();ImGui::DestroyContext();i18n::Shutdown();
    SDL_GL_DeleteContext(gl);SDL_DestroyWindow(w);SDL_Quit();
    printf("SDL text commits=%d preedit_events=%d frames=%d\n",committed,editing,frame);
    return 0;
}
