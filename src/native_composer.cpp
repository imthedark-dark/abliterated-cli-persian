#include "native_composer.h"
#include "window_sdl.h"
#include "../backend/platform/platform.h"
#include "../chat/json.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <X11/XKBlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <spawn.h>
#include <cerrno>
#include <cstdio>
#include <utility>
extern char** environ;

namespace native_composer
{
    namespace
    {
        int channel = -1;
        pid_t child = -1;
        Display* display = nullptr;
        Uint32 windowId = 0;
        Window parent = 0, plug = 0;
        bool used = false, visible = false, remotePending = false, focused = false;
        unsigned epoch = 0;
        std::string incoming, outgoing, mirrored, remote, configuration, shortcuts = "{}";
        ui::ComposerEvents pending;

        void Focus()
        {
            if (!visible || !plug) return;
            XSetInputFocus(display, plug, RevertToParent, CurrentTime);
            XFlush(display); focused = true;
        }
        void Send(const std::string& message) { outgoing += message + '\n'; }
        void Pump()
        {
            if (channel < 0) return;
            char buffer[65536];
            for (;;)
            {
                ssize_t n = recv(channel, buffer, sizeof(buffer), 0);
                if (n > 0) incoming.append(buffer, size_t(n));
                else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                { close(channel); channel = -1; plug = 0; visible = false; return; }
                else break;
            }
            size_t start = 0, end;
            while ((end = incoming.find('\n', start)) != std::string::npos)
            {
                auto packet = json::Parse(incoming.substr(start, end - start)); start = end + 1;
                auto type = packet["type"].Str();
                if (type == "ready")
                {
                    plug = Window(packet["window"].Num());
                    XReparentWindow(display, plug, parent, 0, 0);
                    XFlush(display);
                }
                else if (type == "focus-request") Focus();
                else if (type == "focus") focused = packet["active"].Truthy();
                else if (type == "text" && unsigned(packet["epoch"].Num()) == epoch)
                { remote = packet["text"].Str(); remotePending = true; }
                else if (type == "key")
                {
                    auto key = packet["key"].Str();
                    if (key == "send") pending.send = true;
                    if (key == "queue") pending.queue = true;
                    if (key == "paste-image") pending.pasteImage = true;
                    if (key == "up") pending.up = true;
                    if (key == "down") pending.down = true;
                    if (key == "escape") pending.escape = true;
                    if (key == "fullscreen") pending.fullscreen = true;
                    if (key == "exit-fullscreen") pending.exitFullscreen = true;
                }
                else if (type == "files")
                {
                    std::vector<std::string> paths;
                    for (const auto& path : packet["paths"].arr) paths.push_back(path.Str());
                    ui::OnFilesDropped(paths);
                }
            }
            incoming.erase(0, start);
            while (!outgoing.empty())
            {
                ssize_t n = send(channel, outgoing.data(), outgoing.size(), MSG_NOSIGNAL);
                if (n <= 0) break;
                outgoing.erase(0, size_t(n));
            }
        }
    }

    bool Init(SDL_Window* window)
    {
        SDL_SysWMinfo wm{}; SDL_VERSION(&wm.version);
        if (!SDL_GetWindowWMInfo(window, &wm) || wm.subsystem != SDL_SYSWM_X11) return false;
        display = wm.info.x11.display; parent = wm.info.x11.window;
        windowId = SDL_GetWindowID(window);
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        if (auto* keyboard = XkbGetKeyboard(display, XkbAllComponentsMask, XkbUseCoreKbd))
        {
            shortcuts = "{";
            const std::pair<const char*, const char*> positions[] = {
                {"AC01", "a"}, {"AB03", "c"}, {"AB04", "v"}, {"AB02", "x"}, {"AB01", "z"}, {"AD06", "y"}};
            if (keyboard->names && keyboard->names->keys)
                for (unsigned code = keyboard->min_key_code; code <= keyboard->max_key_code; ++code)
                    for (const auto& position : positions)
                        if (std::string(keyboard->names->keys[code].name, 4) == position.first)
                        {
                            if (shortcuts.size() > 1) shortcuts += ',';
                            shortcuts += json::Quote(std::to_string(code)) + ":" + json::Quote(position.second);
                        }
            shortcuts += '}'; XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
        }
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets)) return false;
        std::string script = platform::Join(platform::ExeDir(), "native_editor.py");
        // posix_spawn avoids running Python/GTK initialization in a fork of the
        // multithreaded host. The helper communicates through a private IPC FD.
        posix_spawn_file_actions_t actions; posix_spawn_file_actions_init(&actions);
        int ipc = 198;
        while (ipc == sockets[0] || ipc == sockets[1]) ++ipc;
        std::string ipcId = std::to_string(ipc);
        posix_spawn_file_actions_adddup2(&actions, sockets[1], ipc);
        posix_spawn_file_actions_addclose(&actions, sockets[0]);
        char* args[] = {const_cast<char*>("/usr/bin/python3"), script.data(),
                       ipcId.data(), nullptr};
        int result = posix_spawn(&child, args[0], &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions); close(sockets[1]);
        if (result) { close(sockets[0]); child = -1; return false; }
        channel = sockets[0]; fcntl(channel, F_SETFL, fcntl(channel, F_GETFL) | O_NONBLOCK);
        return true;
    }

    void ProcessEvent(SDL_Event& event)
    {
        if (!plug) return;
        if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP)
        {
            if (event.button.windowID != windowId) return;
            // SDL 2.0 can retain the last parent-window mouse position while
            // the pointer visits a foreign child. Read the actual client point
            // before dispatching the returning click (also used by caption drag).
            Window root, under; int rootX, rootY, clientX, clientY; unsigned mask;
            if (XQueryPointer(display, parent, &root, &under, &rootX, &rootY, &clientX, &clientY, &mask))
            {
                event.button.x = clientX; event.button.y = clientY;
                ImGui::GetIO().AddMousePosEvent(float(clientX), float(clientY));
            }
            if (event.type == SDL_MOUSEBUTTONDOWN) XSetInputFocus(display, parent, RevertToParent, CurrentTime);
            // SDL's focus notification can arrive after this click when focus
            // was in the foreign child. Keep ImGui's queued click usable now.
            ImGui::GetIO().AddFocusEvent(true);
            XFlush(display); focused = false;
        }
    }

    void BeginFrame()
    {
        used = false; Pump();
    }
    void EndFrame()
    {
        if ((!used || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) && visible)
        {
            Send("{\"type\":\"hide\"}");
            XUnmapWindow(display, plug); XFlush(display);
            visible = false; focused = false; configuration.clear();
        }
        Pump();
    }

    bool Draw(ImVec2 pos, ImVec2 size, std::string& text, bool editable, bool focus, ui::ComposerEvents& events)
    {
        Pump();
        if (!plug || channel < 0) return false;
        used = true;
        if (text != mirrored)
        {
            ++epoch; mirrored = text; remotePending = false;
            Send("{\"type\":\"set\",\"epoch\":" + std::to_string(epoch) + ",\"text\":" + json::Quote(text) + "}");
        }
        else if (remotePending) { text = mirrored = remote; remotePending = false; }
        std::string next = "{\"type\":\"configure\",\"fullscreen\":" + std::string(window_sdl::IsFullscreen() ? "true" : "false") + ",\"editable\":" + std::string(editable ? "true" : "false") +
                           ",\"width\":" + std::to_string(int(size.x)) + ",\"height\":" + std::to_string(int(size.y)) +
                           ",\"shortcuts\":" + shortcuts + "}";
        if (next != configuration)
        { configuration = next; Send(next); }
        XMoveResizeWindow(display, plug, int(pos.x), int(pos.y), std::max(1, int(size.x)), std::max(1, int(size.y)));
        if (!visible) { XMapWindow(display, plug); visible = true; }
        if (focus) { Send("{\"type\":\"focus\"}"); Focus(); }
        events = pending; pending = {}; events.active = focused;
        Pump();
        return true;
    }

    void Shutdown()
    {
        if (channel >= 0) { close(channel); channel = -1; }
        if (child > 0)
        {
            for (int i = 0; i < 20; ++i)
            { if (waitpid(child, nullptr, WNOHANG) == child) { child = -1; break; } usleep(10000); }
            if (child > 0) { kill(child, SIGTERM); waitpid(child, nullptr, 0); child = -1; }
        }
        plug = 0; visible = false; focused = false;
        incoming.clear(); outgoing.clear(); mirrored.clear(); configuration.clear(); remotePending = false; epoch = 0;
    }
}
