#pragma once
#include <windows.h>
#include "imgui.h"

namespace i18n
{
    // Native Windows composition/candidate windows render their own preedit.
    // Committed text remains on ImGui's WM_IME_CHAR/WM_CHAR UTF-16 path.
    class Win32Ime
    {
    public:
        void Process(HWND window, UINT message, LPARAM flags);
        void UpdateFocus(HWND window);
        void Cancel(HWND window);
        bool FilterKey(UINT message, WPARAM key);
        bool Composing() const { return composing; }
    private:
        bool composing = false;
        bool consumedEnter = false;
        ImGuiID owner = 0;
    };
}
