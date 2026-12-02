#pragma once
// System queue -> TranslateMessage -> production WndProc -> ImGui. No direct
// AddInputCharacters/AddKeyEvent calls in these keyboard integration checks.
template<class Frame>
static void TestSystemInput(Frame frame, char* input, char* second, ImGuiID& id,
                            bool& submitted, bool& multiline, ImVec2& inputOrigin, float& inputWidth)
{
    const HKL previous=GetKeyboardLayout(0);
    const HWND foreground=GetForegroundWindow();
    const std::string clipboardBefore=ImGui::GetClipboardText();
    const HKL persian=LoadKeyboardLayoutW(L"00050429",0);
    const HKL english=LoadKeyboardLayoutW(L"00000409",0);
    Check(persian && english,"system: Persian and English keyboard layouts available");
    SetForegroundWindow(g_hwnd);SetFocus(g_hwnd);frame(1);frame();frame();
    bool inputOK=true;
    auto pump=[&]() { bool enter=false;for(int n=0;n<3;n++){Sleep(10);frame();enter|=submitted;}return enter; };
    auto event=[&](WORD vk,bool down) {
        if(GetForegroundWindow()!=g_hwnd || GetFocus()!=g_hwnd){inputOK=false;return;}
        INPUT e{};e.type=INPUT_KEYBOARD;
        UINT scan=MapVirtualKeyExW(vk,MAPVK_VK_TO_VSC_EX,GetKeyboardLayout(0));
        e.ki.wScan=(WORD)(scan&0xff);e.ki.dwFlags=KEYEVENTF_SCANCODE;
        if(scan&0xff00)e.ki.dwFlags|=KEYEVENTF_EXTENDEDKEY;
        if(!down)e.ki.dwFlags|=KEYEVENTF_KEYUP;
        if(SendInput(1,&e,sizeof(e))!=1)inputOK=false;
    };
    auto key=[&](WORD vk,int mods=0) {
        if(mods&1){event(VK_LSHIFT,true);pump();}
        if(mods&2){event(VK_LCONTROL,true);pump();}
        if(mods&4){event(VK_LMENU,true);pump();}
        event(vk,true);bool enter=pump();event(vk,false);enter|=pump();
        if(mods&4){event(VK_LMENU,false);pump();}
        if(mods&2){event(VK_LCONTROL,false);pump();}
        if(mods&1){event(VK_LSHIFT,false);pump();}
        return enter;
    };
    auto layout=[&](HKL value){ActivateKeyboardLayout(value,0);pump();};
    auto text=[&](const wchar_t* value) {
        for(;*value;++value){SHORT mapped=VkKeyScanExW(*value,GetKeyboardLayout(0));
            if(mapped==-1){inputOK=false;fprintf(stderr,"Unmapped keyboard character: %04x\n",(unsigned)*value);continue;}
            key(LOBYTE(mapped),HIBYTE(mapped));}
    };
    auto clear=[&](){key('A',2);key(VK_BACK);};
    auto mouse=[&](ImVec2 position,DWORD button) {
        if(GetForegroundWindow()!=g_hwnd){inputOK=false;return;}
        POINT pt{(LONG)position.x,(LONG)position.y};ClientToScreen(g_hwnd,&pt);
        INPUT e{};e.type=INPUT_MOUSE;
        e.mi.dx=(LONG)((pt.x-GetSystemMetrics(SM_XVIRTUALSCREEN))*65535.0/(GetSystemMetrics(SM_CXVIRTUALSCREEN)-1));
        e.mi.dy=(LONG)((pt.y-GetSystemMetrics(SM_YVIRTUALSCREEN))*65535.0/(GetSystemMetrics(SM_CYVIRTUALSCREEN)-1));
        e.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK|button;
        if(SendInput(1,&e,sizeof(e))!=1)inputOK=false;pump();
    };
    if(persian && english && GetForegroundWindow()==g_hwnd)
    {
        layout(english);clear();Check(!*input,"system: Ctrl+A and Backspace clear input");
        layout(persian);text(L"سلام");Check(std::string(input)==u8"سلام","system: Persian keyboard typing");
        text(L" می‌روم");fprintf(stderr,"ZWNJ actual: %s\n",input);Check(std::string(input)==u8"سلام می‌روم","system: keyboard ZWNJ");
        text(L" ۱۲۳");Check(std::string(input)==u8"سلام می‌روم ۱۲۳","system: Persian digits");
        layout(english);text(L" abc 123");
        const std::string mixed=u8"سلام می‌روم ۱۲۳ abc 123";
        Check(input==mixed,"system: mixed keyboard layouts preserve logical order");
        key('A',2);key('C',2);Check(std::string(ImGui::GetClipboardText())==mixed,"system: native copy preserves Unicode");
        frame(2);pump();key('A',2);key('V',2);Check(second==mixed,"system: paste into second input");
        frame(1);pump();clear();layout(persian);text(L"سلام");
        key(VK_RIGHT);text(L"ب");Check(std::string(input)==u8"سلابم","system: visual RTL caret insertion");
        key(VK_BACK);Check(std::string(input)==u8"سلام","system: Backspace removes whole Persian character");
        layout(english);key('Z',2);Check(std::string(input)==u8"سلابم","system: native undo");
        key('Z',3);Check(std::string(input)==u8"سلام","system: native redo");
        auto shaped=i18n::LayoutText(input,ImGui::GetFontSize(),inputWidth);
        auto at=[&](int byte){auto p=i18n::Caret(*shaped,byte,inputWidth);return ImVec2(inputOrigin.x+p.x,inputOrigin.y+p.y+8);};
        mouse(at(2),MOUSEEVENTF_LEFTDOWN);mouse(at(2),MOUSEEVENTF_LEFTUP);
        auto* clicked=ImGui::GetInputTextState(id);
        Check(clicked && clicked->GetCursorPos()==2,"system: native mouse follows shaped caret");
        mouse(at(0),MOUSEEVENTF_LEFTDOWN);mouse(at(8),0);mouse(at(8),MOUSEEVENTF_LEFTUP);
        clicked=ImGui::GetInputTextState(id);
        Check(clicked && abs(clicked->GetSelectionEnd()-clicked->GetSelectionStart())==8,
              "system: native mouse drag selects logical Persian");
        key(VK_HOME);pump();auto* state=ImGui::GetInputTextState(id);
        Check(state && state->GetCursorPos()==0,"system: Home reaches logical line start");
        key(VK_LEFT,1);state=ImGui::GetInputTextState(id);
        Check(state && state->HasSelection() && abs(state->GetSelectionEnd()-state->GetSelectionStart())==2,
              "system: Shift+Left selects one Persian character");
        key('C',2);Check(std::string(ImGui::GetClipboardText())==u8"س","system: copy visual selection");
        key(VK_DELETE);Check(std::string(input)==u8"لام","system: Delete removes selected character");
        key('Z',2);Check(std::string(input)==u8"سلام","system: undo selected deletion");
        key(VK_END);state=ImGui::GetInputTextState(id);
        Check(state && state->GetCursorPos()==state->TextLen,"system: End reaches logical line end");
        multiline=true;frame(1);pump();clear();layout(persian);text(L"سلام");key(VK_RETURN);text(L"دنیا");
        Check(std::string(input)==u8"سلام\nدنیا","system: multiline native Enter");
        layout(english);key('A',2);key('C',2);frame(2);pump();key('A',2);key('V',2);
        Check(std::string(second)==u8"سلام دنیا","system: single line paste normalizes newline");
        multiline=false;frame(1);pump();clear();layout(persian);text(L"سلام");layout(english);
        Check(key(VK_RETURN),"system: ordinary Enter submits through WndProc");
        Check(std::string(input)==u8"سلام","system: submission preserves logical text");
        frame(1);pump();
        const std::string before=input;
        SetFocus(nullptr);pump();SetFocus(g_hwnd);frame(1);pump();
        Check(input==before,"system: OS focus loss preserves committed text");
        key(VK_END);text(L" x");Check(std::string(input)==u8"سلام x","system: typing works after focus reset");
    }
    else inputOK=false;
    Check(inputOK,"system: all scan codes delivered to the intended foreground window");
    int count=GetKeyboardLayoutList(0,nullptr), imeCount=0;
    std::vector<HKL> layouts(count);GetKeyboardLayoutList(count,layouts.data());
    for(auto h:layouts) {
        wchar_t description[256]{};ImmGetDescriptionW(h,description,256);
        char utf8[1024]{};WideCharToMultiByte(CP_UTF8,0,description,-1,utf8,sizeof(utf8),nullptr,nullptr);
        printf("layout=%p imm_ime=%d description=%s\n",(void*)h,(int)ImmIsIME(h),utf8);
        if(ImmIsIME(h))++imeCount;
    }
    printf("native_ime_engine_test=NOT_RUN loaded_imm_ime_layouts=%d; lifecycle checks are synthetic\n",imeCount);
    ActivateKeyboardLayout(previous,0);ImGui::SetClipboardText(clipboardBefore.c_str());
    if(foreground && foreground!=g_hwnd)SetForegroundWindow(foreground);
}
