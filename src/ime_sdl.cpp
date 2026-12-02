#include "ime_sdl.h"
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef SDL_VIDEO_DRIVER_X11
#include <X11/keysym.h>
#endif

namespace i18n
{
    void CancelImeComposition(SDL_Window* window)
    {
        SDL_StopTextInput();
        SDL_StartTextInput();
#ifdef SDL_VIDEO_DRIVER_X11
        SDL_SysWMinfo wm{};
        SDL_VERSION(&wm.version);
        if (!window || SDL_GetKeyboardFocus()!=window || !SDL_GetWindowWMInfo(window,&wm) || wm.subsystem!=SDL_SYSWM_X11)
            return;
        // IBus 1.5's Unicode/emoji panel extension can consume keys after the
        // engine acknowledges Reset. Cancel via the native key path as well.
        // XSendEvent targets ONLY our SDL window; it never changes global focus
        // or uses XTest. Other applications cannot receive this Escape.
        XEvent e{};
        e.xkey.display=wm.info.x11.display;
        e.xkey.window=wm.info.x11.window;
        e.xkey.root=DefaultRootWindow(e.xkey.display);
        e.xkey.same_screen=True;
        e.xkey.keycode=XKeysymToKeycode(e.xkey.display,XK_Escape);
        e.type=KeyPress;
        XSendEvent(e.xkey.display,e.xkey.window,False,KeyPressMask,&e);
        e.type=KeyRelease;
        XSendEvent(e.xkey.display,e.xkey.window,False,KeyReleaseMask,&e);
        XSync(e.xkey.display,False);
        // Process the targeted keys synchronously, then discard any unconsumed
        // Escape. It must never reach ImGui and revert a committed edit.
        SDL_PumpEvents();
        Uint32 windowId=SDL_GetWindowID(window);
        SDL_FilterEvents([](void* data,SDL_Event* event) {
            bool escape=(event->type==SDL_KEYDOWN || event->type==SDL_KEYUP) &&
                event->key.windowID==*static_cast<Uint32*>(data) && event->key.keysym.sym==SDLK_ESCAPE;
            return escape ? 0 : 1;
        },&windowId);
#endif
    }
}
