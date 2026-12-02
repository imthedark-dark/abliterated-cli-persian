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
        bool Composing() const { return composing; }
    private:
        bool composing = false;
        ImGuiID owner = 0;
    };
}
