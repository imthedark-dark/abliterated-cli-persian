#pragma once
#include "../ui/ui.h"
struct SDL_Window;
union SDL_Event;
namespace native_composer
{
    bool Init(SDL_Window* window);
    void BeginFrame();
    void EndFrame();
    void ProcessEvent(SDL_Event& event);
    bool Draw(ImVec2 pos, ImVec2 size, std::string& text, bool editable, bool focus, ui::ComposerEvents& events);
    void Shutdown();
}
