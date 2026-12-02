#pragma once
#include <SDL.h>
namespace window_sdl {
void Init(SDL_Window* window);
void Shutdown();
void Sync();
void ProcessEvent(const SDL_Event& event, bool composing = false);
void UpdateCursor();
void ToggleMaximize();
void ToggleFullscreen();
bool IsMaximized();
bool IsFullscreen();
}
