#include "window_sdl.h"
#include "../ui/ui.h"
#include <algorithm>

namespace window_sdl {
namespace {
SDL_Window* window = nullptr;
SDL_Rect normal{};
bool lastChat = false, drag = false, wasMaximized = false;
int dragX = 0, dragY = 0, startX = 0, startY = 0;
// Do not save intermediate ConfigureNotify geometry during a WM transition.
Uint32 settleUntil = 0;
SDL_Cursor* cursors[4]{};
bool Windowed() { return !(SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED)); }
void Remember() {
    if (!Windowed()) return;
    SDL_GetWindowPosition(window, &normal.x, &normal.y);
    SDL_GetWindowSize(window, &normal.w, &normal.h);
}
SDL_Rect WorkArea() {
    SDL_Rect area{0, 0, 1920, 1080};
    int display = SDL_GetWindowDisplayIndex(window);
    if (display >= 0) SDL_GetDisplayUsableBounds(display, &area);
    return area;
}
void RestoreBounds() {
    SDL_RestoreWindow(window);
    SDL_SetWindowSize(window, normal.w, normal.h);
    SDL_SetWindowPosition(window, normal.x, normal.y);
}
SDL_HitTestResult HitTest(SDL_Window* w, const SDL_Point* p, void*) {
    if (SDL_GetWindowFlags(w) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)) return SDL_HITTEST_NORMAL;
    int width, height; SDL_GetWindowSize(w, &width, &height);
    const int edge = 6;
    bool l = p->x < edge, r = p->x >= width-edge, t = p->y < edge, b = p->y >= height-edge;
    if (t && l) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (t && r) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (b && l) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    if (b && r) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (l) return SDL_HITTEST_RESIZE_LEFT;
    if (r) return SDL_HITTEST_RESIZE_RIGHT;
    if (t) return SDL_HITTEST_RESIZE_TOP;
    if (b) return SDL_HITTEST_RESIZE_BOTTOM;
    return SDL_HITTEST_NORMAL;
}
}
bool IsFullscreen() { return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN); }
bool IsMaximized() { return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED); }
void Init(SDL_Window* w) {
    window = w; lastChat = ui::IsChatView(); Remember();
    SDL_SetWindowHitTest(window, HitTest, nullptr);
    const SDL_SystemCursor kinds[] = {SDL_SYSTEM_CURSOR_SIZENS, SDL_SYSTEM_CURSOR_SIZEWE, SDL_SYSTEM_CURSOR_SIZENWSE, SDL_SYSTEM_CURSOR_SIZENESW};
    for (int i=0;i<4;++i) cursors[i]=SDL_CreateSystemCursor(kinds[i]);
    float mw,mh;ui::MinWindowSize(&mw,&mh);
    SDL_SetWindowMinimumSize(window,int(mw),int(mh));
}
void Shutdown() {
    SDL_CaptureMouse(SDL_FALSE);
    for (auto*& cursor:cursors) { if(cursor) SDL_FreeCursor(cursor);cursor=nullptr; }
    if (window) SDL_SetWindowHitTest(window,nullptr,nullptr);
    window=nullptr;drag=false;
}
void ToggleMaximize() {
    if (!window) return;
    drag=false;SDL_CaptureMouse(SDL_FALSE);
    if (IsFullscreen()) { ToggleFullscreen();return; }
    if (IsMaximized()) RestoreBounds();
    else { Remember();SDL_MaximizeWindow(window); }
    settleUntil=SDL_GetTicks()+300;
}
void ToggleFullscreen() {
    if (!window) return;
    drag=false;SDL_CaptureMouse(SDL_FALSE);
    if (!IsFullscreen()) {
        wasMaximized=IsMaximized();Remember();
        SDL_SetWindowFullscreen(window,SDL_WINDOW_FULLSCREEN_DESKTOP);
    } else {
        SDL_SetWindowFullscreen(window,0);
        if (wasMaximized) SDL_MaximizeWindow(window);
        else RestoreBounds();
    }
    settleUntil=SDL_GetTicks()+300;
}
void Sync() {
    bool chat=ui::IsChatView();
    if (chat!=lastChat) {
        SDL_Rect area=WorkArea();float mw,mh;ui::MinWindowSize(&mw,&mh);
        SDL_SetWindowMinimumSize(window,std::min(int(mw),area.w),std::min(int(mh),area.h));
        if (Windowed()) {
            float pw,ph;ui::PreferredWindowSize(&pw,&ph);
            int w=std::min(int(pw),area.w),h=std::min(int(ph),area.h);
            int x,y,oldW,oldH;SDL_GetWindowPosition(window,&x,&y);SDL_GetWindowSize(window,&oldW,&oldH);
            x=std::clamp(x+(oldW-w)/2,area.x,area.x+area.w-w);
            y=std::clamp(y+(oldH-h)/2,area.y,area.y+area.h-h);
            SDL_SetWindowSize(window,w,h);SDL_SetWindowPosition(window,x,y);
            settleUntil=SDL_GetTicks()+300;
        }
        lastChat=chat;
    }
    // A window manager resize, snap, maximize or fullscreen must not be
    // overwritten by the UI's old preferred size on the next render frame.
    if (Windowed() && SDL_TICKS_PASSED(SDL_GetTicks(),settleUntil)) {
        Remember();ui::SetWindowSize(float(normal.w),float(normal.h));
    }
}
void ProcessEvent(const SDL_Event& e, bool composing) {
    if (e.type==SDL_KEYDOWN && !e.key.repeat) {
        if (e.key.keysym.sym==SDLK_F11) ToggleFullscreen();
        else if(e.key.keysym.sym==SDLK_ESCAPE && IsFullscreen() && !composing) ToggleFullscreen();
    }
    if (e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT &&
        ui::HitTestCaption(float(e.button.x),float(e.button.y)) && !IsFullscreen()) {
        if (e.button.clicks==2) ToggleMaximize();
        else if (!IsMaximized()) {
            drag=true;SDL_GetGlobalMouseState(&dragX,&dragY);
            SDL_GetWindowPosition(window,&startX,&startY);SDL_CaptureMouse(SDL_TRUE);
        }
    }
    if (e.type==SDL_MOUSEBUTTONUP && e.button.button==SDL_BUTTON_LEFT) {
        drag=false;SDL_CaptureMouse(SDL_FALSE);
    }
    if (e.type==SDL_MOUSEMOTION && drag) {
        int x,y;SDL_GetGlobalMouseState(&x,&y);
        SDL_SetWindowPosition(window,startX+x-dragX,startY+y-dragY);
    }
    if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_LOST) {
        drag=false;SDL_CaptureMouse(SDL_FALSE);
    }
}
void UpdateCursor() {
    if (!window || SDL_GetMouseFocus()!=window) return;
    int x,y,wx,wy;SDL_GetGlobalMouseState(&x,&y);SDL_GetWindowPosition(window,&wx,&wy);
    SDL_Point p{x-wx,y-wy};auto hit=HitTest(window,&p,nullptr);int cursor=-1;
    if(hit==SDL_HITTEST_RESIZE_TOP || hit==SDL_HITTEST_RESIZE_BOTTOM)cursor=0;
    if(hit==SDL_HITTEST_RESIZE_LEFT || hit==SDL_HITTEST_RESIZE_RIGHT)cursor=1;
    if(hit==SDL_HITTEST_RESIZE_TOPLEFT || hit==SDL_HITTEST_RESIZE_BOTTOMRIGHT)cursor=2;
    if(hit==SDL_HITTEST_RESIZE_TOPRIGHT || hit==SDL_HITTEST_RESIZE_BOTTOMLEFT)cursor=3;
    if(cursor>=0 && cursors[cursor])SDL_SetCursor(cursors[cursor]);
}
}
