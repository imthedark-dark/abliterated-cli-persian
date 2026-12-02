#include "ime_win32.h"
#include "i18n_helper.h"
#include <imm.h>

namespace i18n
{
    bool Win32Ime::FilterKey(UINT message, WPARAM key)
    {
        if (message == WM_KEYDOWN && key == VK_RETURN && (composing || consumedEnter))
            return consumedEnter = true;
        if (message == WM_KEYUP && key == VK_RETURN && consumedEnter)
        {
            consumedEnter = false;
            return true;
        }
        return message == WM_CHAR && (key == '\r' || key == '\n') && (composing || consumedEnter);
    }

    void Win32Ime::Cancel(HWND window)
    {
        const bool pending = composing;
        composing = false;
        owner = 0; // Clear before ImmNotifyIME: it may synchronously re-enter WndProc.
        if (pending)
            if (HIMC context = ImmGetContext(window))
            {
                ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(window, context);
            }
    }

    void Win32Ime::Process(HWND window, UINT message, LPARAM flags)
    {
        if (!ImGui::GetCurrentContext()) return;
        if (message == WM_IME_STARTCOMPOSITION ||
            (message == WM_IME_COMPOSITION && (flags & GCS_COMPSTR)))
        {
            if (!composing || message == WM_IME_STARTCOMPOSITION) owner = ActiveInputId();
            composing = true;
        }
        if (message == WM_IME_ENDCOMPOSITION ||
            (message == WM_IME_COMPOSITION && (flags == 0 ||
             ((flags & GCS_RESULTSTR) && !(flags & GCS_COMPSTR)))))
        {
            composing = false;
            owner = 0;
        }
        if (message == WM_KILLFOCUS || message == WM_INPUTLANGCHANGE || message == WM_DESTROY)
        {
            Cancel(window);
            consumedEnter = false;
        }
        // Cancel before ImGui processes a pointer-driven caret/focus change;
        // a delayed native commit must not land in the newly clicked input.
        if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN) Cancel(window);
    }

    void Win32Ime::UpdateFocus(HWND window)
    {
        if (composing && owner != ActiveInputId()) Cancel(window);
    }
}
