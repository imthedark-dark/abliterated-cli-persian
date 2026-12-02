// Native Win32/D3D11 fixture. No agent, VPN probe, settings, or network is started.
#include "../main.cpp"
#include "imgui_internal.h"
#include <imm.h>
#include <algorithm>
#include <cmath>

static int checks=0, failures=0;
static void Check(bool value,const char* name)
{
    ++checks;
    if(!value) { ++failures; fprintf(stderr,"FAIL: %s\n",name); }
}

static std::string ClipboardText()
{
    const char* value=ImGui::GetClipboardText();
    return value ? value : "";
}

#include "windows_system_input.h"

int main(int argc,char** argv)
{
    ::CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{};wc.lpfnWndProc=WndProc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"PersianTest";
    RegisterClassW(&wc);
    g_hwnd=CreateWindowW(wc.lpszClassName,L"Persian Windows verification",WS_OVERLAPPEDWINDOW,
                         0,0,1000,740,nullptr,nullptr,wc.hInstance,nullptr);
    Check(g_hwnd!=nullptr,"native Unicode window");
    Check(CreateDevice(g_hwnd),"D3D11 device (hardware or software WARP)");
    if(!g_hwnd||!g_device) return 2;
    ShowWindow(g_hwnd,SW_SHOW); SetFocus(g_hwnd);
    Check(LoadIconW(wc.hInstance,MAKEINTRESOURCEW(IDI_APP))!=nullptr,"bundled original Windows icon");
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;
    Check(!i18n::Init("nonexistent-font.ttf"),"missing font fails explicitly");
    auto* body=AddFont(L"fonts\\Poppins-Medium.ttf",true,20,"C:\\Windows\\Fonts\\segoeui.ttf");
    Check(body!=nullptr && i18n::Ready(),"host font loading and shaped loader");
    if(!body)return 2;
    ImGui_ImplWin32_Init(g_hwnd);ImGui_ImplDX11_Init(g_device,g_context);
    const std::string originalClipboard=ClipboardText();
    auto mixed=i18n::LayoutText(u8"سلام ABC 123",20);
    Check(mixed->lines.size()==1 && mixed->lines[0].rtl,"mixed RTL base");
    float a=-1,b=-1,c=-1;
    for(auto cluster:mixed->lines[0].clusters)
    { if(cluster.begin==9)a=cluster.left;if(cluster.begin==10)b=cluster.left;if(cluster.begin==11)c=cluster.left; }
    Check(a>=0 && a<b && b<c,"embedded English order");
    Check(FormatRTL(u8"می‌روم")!=FormatRTL(u8"میروم"),"ZWNJ changes shaping");
    Check(FormatRTL("English 123")=="English 123","English preserved");
    auto wrapped=i18n::LayoutText(u8"این یک متن فارسی طولانی برای بررسی شکستن خط است.",20,180);
    Check(wrapped->lines.size()>1,"Persian wraps");
    for(const auto& line:wrapped->lines)Check(line.width<=180.1f,"wrapped line fits");
    char input[1024]=u8"سلام";char second[128]=u8"نام دوم";ImGuiID id=0;bool submitted=false;bool multiline=false;ImVec2 inputOrigin;float inputWidth=0;
    auto frame=[&](int focus=0) {
        MSG message;
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE))
        { TranslateMessage(&message);DispatchMessageW(&message); }
        ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();
        ImGui::GetIO().DeltaTime=1.0f/60;ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(950,650));
        ImGui::Begin("fixture",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextUnformatted(FormatRTL(u8"سلام دنیا — نسخهٔ ویندوز فارسی و English 123").c_str());
        ImGui::TextUnformatted(FormatRTL(u8"پ چ ژ گ ک ی — می‌روم — سَلَام").c_str());
        if(focus==1)ImGui::SetKeyboardFocusHere();
        id=ImGui::GetID("input");ImGui::SetNextItemWidth(800);
        inputOrigin=ImGui::GetCursorScreenPos();
        inputOrigin.x+=ImGui::GetStyle().FramePadding.x;inputOrigin.y+=ImGui::GetStyle().FramePadding.y;
        inputWidth=800-ImGui::GetStyle().FramePadding.x*2;
        submitted=multiline ? i18n::InputTextMultiline("input",input,sizeof(input),ImVec2(800,80),0)
                            : i18n::InputText("input",input,sizeof(input),ImGuiInputTextFlags_EnterReturnsTrue);
        if(focus==2)ImGui::SetKeyboardFocusHere();
        i18n::InputText("second",second,sizeof(second),0);
        i18n::DrawWrapped(ImGui::GetWindowDrawList(),body,20,ImVec2(20,180),420,IM_COL32_WHITE,
            u8"این متن برای بررسی نمایش فارسی در Direct3D 11 است. حروف باید متصل باشند.\nHello فارسی and English 123");
        ImGui::End();g_ime.UpdateFocus(g_hwnd);ImGui::Render();
        const float clear[]={.05f,.05f,.05f,1};
        g_context->OMSetRenderTargets(1,&g_rtv,nullptr);g_context->ClearRenderTargetView(g_rtv,clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());g_context->Flush();
    };
    frame(1);frame();
    auto* state=ImGui::GetInputTextState(id);
    Check(state && i18n::ActiveInputId()==id,"input gets native focus");
    if(state)
    {
        state->SetSelection(state->TextLen,state->TextLen);
        for(wchar_t c:std::wstring(L" دنیا"))SendMessageW(g_hwnd,WM_CHAR,c,0);
        frame();Check(std::string(input)==u8"سلام دنیا","WM_CHAR produces logical Persian UTF-8");
        state->SetSelection(0,0);ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,true);frame();
        Check(state->GetCursorPos()==2,"visual Left navigates Persian");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,false);frame();
        state->SetSelection(2,8);ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,true);frame();
        Check(!state->HasSelection() && state->GetCursorPos()==8,"selection collapses at visual edge");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow,false);frame();
        state->SelectAll();
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl,true);ImGui::GetIO().AddKeyEvent(ImGuiKey_C,true);frame();
        Check(ClipboardText()==u8"سلام دنیا","native clipboard has logical Persian");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_C,false);frame();
        ImGui::SetClipboardText(u8"می‌روم 123");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V,true);frame();
        Check(std::string(input)==u8"می‌روم 123","native clipboard paste");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V,false);ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl,false);frame();
        state->SetSelection(state->TextLen,state->TextLen);
        SendMessageW(g_hwnd,WM_CHAR,0xD83D,0);SendMessageW(g_hwnd,WM_CHAR,0xDE00,0);frame();
        Check(std::string(input)==u8"می‌روم 123😀","UTF-16 surrogate commit preserved");
    }
    // This exercises Windows message lifecycle, not a real installed IME engine.
    const std::string before=input;
    g_ime.Process(g_hwnd,WM_IME_STARTCOMPOSITION,0);
    Check(g_ime.Composing(),"composition starts");frame();
    Check(g_ime.FilterKey(WM_KEYDOWN,VK_RETURN),"IME Enter withheld from editor");
    Check(g_ime.FilterKey(WM_CHAR,'\r'),"IME Enter does not insert newline");
    Check(g_ime.FilterKey(WM_KEYUP,VK_RETURN),"IME Enter release withheld");
    Check(g_ime.Composing() && std::string(input)==before,"preedit does not enter logical buffer");
    frame(2);frame();Check(!g_ime.Composing(),"field change cancels composition");
    g_ime.Process(g_hwnd,WM_IME_STARTCOMPOSITION,0);
    g_ime.Process(g_hwnd,WM_KILLFOCUS,0);Check(!g_ime.Composing(),"focus loss cancels composition");
    g_ime.Process(g_hwnd,WM_IME_STARTCOMPOSITION,0);
    g_ime.Process(g_hwnd,WM_LBUTTONDOWN,0);Check(!g_ime.Composing(),"pointer change cancels before input dispatch");
    g_ime.Process(g_hwnd,WM_IME_STARTCOMPOSITION,0);
    g_ime.Process(g_hwnd,WM_IME_COMPOSITION,GCS_RESULTSTR);Check(!g_ime.Composing(),"result ends composition state");
    Check(!g_ime.FilterKey(WM_KEYDOWN,VK_RETURN),"normal Enter reaches editor after composition");
    frame(1);frame();frame();
    Check(i18n::ActiveInputId()==id,"first input regains focus before Enter");
    SendMessageW(g_hwnd,WM_KEYDOWN,VK_RETURN,MapVirtualKeyW(VK_RETURN,MAPVK_VK_TO_VSC)<<16);
    frame();
    if(!submitted)fprintf(stderr,"Enter diagnostic: active=%u expected=%u keyDown=%d ctrl=%d alt=%d shift=%d queue=%d\n",
        i18n::ActiveInputId(),id,ImGui::IsKeyDown(ImGuiKey_Enter),ImGui::GetIO().KeyCtrl,
        ImGui::GetIO().KeyAlt,ImGui::GetIO().KeyShift,GImGui->InputEventsQueue.Size);
    Check(submitted,"normal Enter still submits");
    SendMessageW(g_hwnd,WM_KEYUP,VK_RETURN,(MapVirtualKeyW(VK_RETURN,MAPVK_VK_TO_VSC)<<16)|0xC0000000);
    frame();
    TestSystemInput(frame,input,second,id,submitted,multiline,inputOrigin,inputWidth);
    const auto visual=FormatRTL(u8"سلام فارسی ۱۲۳");
    for(const char* p=visual.c_str();*p;)
    { unsigned cp;int n=ImTextCharFromUtf8(&cp,p,nullptr);p+=n;
      Check(body->GetFontBaked(20)->FindGlyphNoFallback(cp)!=nullptr,"shaped glyph exists"); }
    Check(g_device->GetDeviceRemovedReason()==S_OK,"D3D11 device remains healthy");
    if(argc>1)
    {
        ID3D11Texture2D* back=nullptr;g_swapChain->GetBuffer(0,IID_PPV_ARGS(&back));
        D3D11_TEXTURE2D_DESC desc{};back->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;
        desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;
        ID3D11Texture2D* copy=nullptr;
        Check(SUCCEEDED(g_device->CreateTexture2D(&desc,nullptr,&copy)),"screenshot texture");
        if(copy){g_context->CopyResource(copy,back);D3D11_MAPPED_SUBRESOURCE mapped{};
            if(SUCCEEDED(g_context->Map(copy,0,D3D11_MAP_READ,0,&mapped))){
                FILE* f=fopen(argv[1],"wb");Check(f!=nullptr,"screenshot file");
                if(f){fprintf(f,"P6\n%u %u\n255\n",desc.Width,desc.Height);
                    for(UINT y=0;y<desc.Height;y++)for(UINT x=0;x<desc.Width;x++)
                        fwrite((unsigned char*)mapped.pData+y*mapped.RowPitch+x*4,1,3,f);
                    fclose(f);}
                g_context->Unmap(copy,0);}else Check(false,"screenshot readback");copy->Release();}
        back->Release();
    }
    ImGui::SetClipboardText(originalClipboard.c_str());
    ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();i18n::Shutdown();
    CleanupDevice();DestroyWindow(g_hwnd);UnregisterClassW(wc.lpszClassName,wc.hInstance);CoUninitialize();
    printf("windows_checks=%d failures=%d\n",checks,failures);
    return failures?1:0;
}
