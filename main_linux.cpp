//
// abliterated.cli Linux host: SDL2 + OpenGL3 instead of Win32 + D3D11.
// The UI, chat engine and WARP facade are shared with the Windows build.
//
#include "imgui.h"
#include "src/native_composer.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#include "velo.h"
#include "ui.h"
#include "chat/session.h"
#include "backend/warp/warp.h"
#include "backend/platform/platform.h"
#include "src/i18n_helper.h"
#include "src/ime_sdl.h"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

static SDL_Window*   g_window = nullptr;
static SDL_GLContext g_gl = nullptr;
static bool          g_running = true;
static bool          g_closing = false;
static float         g_alpha = 0.0f;
static GLuint        g_blurTex = 0;
static std::string   g_imePreedit;
static int           g_imeCursor = 0, g_imeSelection = 0;
static ImGuiID       g_imeOwner = 0;

static void ProcessImeEvent(const SDL_Event& e)
{
    if (e.type == SDL_TEXTEDITING)
    {
        g_imePreedit = e.edit.text;
        g_imeCursor = e.edit.start;
        g_imeSelection = e.edit.length;
        g_imeOwner = i18n::ActiveInputId();
    }
    else if (e.type == SDL_TEXTINPUT ||
             (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST))
        g_imePreedit.clear();
}

static void UpdateImeFocus()
{
    if (!g_imePreedit.empty() && g_imeOwner != i18n::ActiveInputId())
    {
        // Widget focus changes do not change SDL's window focus. Reset the
        // native composition too, so its next commit cannot enter another field.
        i18n::CancelImeComposition(SDL_GetKeyboardFocus());
        g_imePreedit.clear();
        g_imeOwner = 0;
    }
}

static const int kW = 560, kH = 404;

// ---------------------------------------------------------------- helpers
static void SleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static void SetWindowOpacity(float a)
{
#if SDL_VERSION_ATLEAST(2, 0, 5)
    SDL_SetWindowOpacity(g_window, a);
#else
    (void)a;
#endif
}

static ImFont* AddFont(const char* file, float size, const char* fallback)
{
    ImGuiIO& io = ImGui::GetIO();
    // ImGui keeps these pointers: ranges must outlive every loaded font.
    static ImVector<ImWchar> ranges;
    static const ImWchar persianRanges[] = {
        0x0600, 0x06FF, 0xFB50, 0xFDFF, 0xFE70, 0xFEFF, 0
    };
    if (ranges.empty())
    {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
        builder.AddRanges(persianRanges);
        builder.BuildRanges(&ranges);
    }
    ImFontConfig cfg;
    cfg.RasterizerMultiply = 1.1f;
    std::string dir = platform::ExeDir();
    const char* up[] = { "", "..", "../..", "../../.." };
    auto mergePersian = [&](ImFont* font) {
        std::string path = platform::Join(dir, "Vazirmatn-Regular.ttf");
        if (!platform::FileExists(path))
            for (const char* u : up)
            {
                std::string base = u[0] ? platform::Join(dir, u) : dir;
                std::string candidate = platform::Join(base, "assets/fonts/Vazirmatn-Regular.ttf");
                if (platform::FileExists(candidate)) { path = candidate; break; }
            }
        if (platform::FileExists(path))
        {
            ImFontConfig persianCfg;
            persianCfg.MergeMode = true;
            persianCfg.DstFont = font;
            persianCfg.RasterizerMultiply = cfg.RasterizerMultiply;
            // Existing Latin/monospace glyphs retain their original font.
            if (io.Fonts->AddFontFromFileTTF(path.c_str(), size, &persianCfg, persianRanges) &&
                i18n::AttachFont(font, path.c_str(), size))
                return font;
        }
        fprintf(stderr, "Persian font unavailable: %s\n", path.c_str());
        return font;
    };
    for (const char* u : up)
    {
        std::string base = u[0] ? platform::Join(dir, u) : dir;
        std::string path = platform::Join(platform::Join(base, "assets"), file);
        if (platform::FileExists(path))
        {
            if (ImFont* f = io.Fonts->AddFontFromFileTTF(path.c_str(), size, &cfg, ranges.Data)) return mergePersian(f);
        }
    }
    if (fallback && platform::FileExists(fallback))
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(fallback, size, &cfg, ranges.Data)) return mergePersian(f);
    return mergePersian(io.Fonts->AddFontDefault());
}

static void SettingsPath(std::string& out)
{
    out = platform::Join(platform::ConfigDir(), "settings.txt");
}

static void LoadSettings()
{
    std::string path;
    SettingsPath(path);
    std::ifstream f(path);
    if (!f) return;
    ui::Settings& s = ui::GetSettings();
    bool sawIntro = false;
    std::string line;
    while (std::getline(f, line))
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.compare(0, 7, "folder=") == 0) snprintf(s.folder, sizeof(s.folder), "%s", line.c_str() + 7);
        else if (line.compare(0, 5, "tool=") == 0) s.tool = atoi(line.c_str() + 5);
        else if (line.compare(0, 14, "opencodeModel=") == 0) snprintf(s.opencodeModel, sizeof(s.opencodeModel), "%s", line.c_str() + 14);
        else if (line.compare(0, 9, "planMode=") == 0) s.planMode = atoi(line.c_str() + 9) != 0;
        else if (line.compare(0, 11, "skipPrompt=") == 0) s.skipPrompt = atoi(line.c_str() + 11) != 0;
        else if (line.compare(0, 11, "introDone=") == 0) { s.introDone = atoi(line.c_str() + 11) != 0; sawIntro = true; }
        else if (line.compare(0, 12, "claudeModel=") == 0) s.claudeModel = atoi(line.c_str() + 12);
        else if (line.compare(0, 12, "acceptEdits=") == 0) s.acceptEdits = atoi(line.c_str() + 12) != 0;
        else if (line.compare(0, 6, "chatW=") == 0) s.chatW = atoi(line.c_str() + 6);
        else if (line.compare(0, 6, "chatH=") == 0) s.chatH = atoi(line.c_str() + 6);
        else if (line.compare(0, 11, "ocRotateIp=") == 0) s.ocRotateIp = atoi(line.c_str() + 11) != 0;
        else if (line.compare(0, 11, "ocClientUA=") == 0) snprintf(s.ocClientUA, sizeof(s.ocClientUA), "%s", line.c_str() + 11);
        else if (line.compare(0, 7, "effort:") == 0)
        {
            size_t eq = line.rfind('=');
            if (eq != std::string::npos && eq > 7)
                s.efforts.emplace_back(line.substr(7, eq - 7), line.substr(eq + 1));
        }
    }
    if (!sawIntro) s.introDone = true;
}

static void SaveSettings()
{
    std::string path;
    SettingsPath(path);
    platform::MakeDirs(platform::ConfigDir());
    std::ofstream f(path, std::ios::trunc);
    if (!f) return;
    const ui::Settings& s = ui::GetSettings();
    f << "tool=" << s.tool << "\n"
      << "opencodeModel=" << s.opencodeModel << "\n"
      << "planMode=" << (s.planMode ? 1 : 0) << "\n"
      << "skipPrompt=" << (s.skipPrompt ? 1 : 0) << "\n"
      << "introDone=" << (s.introDone ? 1 : 0) << "\n"
      << "claudeModel=" << s.claudeModel << "\n"
      << "acceptEdits=" << (s.acceptEdits ? 1 : 0) << "\n"
      << "chatW=" << s.chatW << "\n"
      << "chatH=" << s.chatH << "\n"
      << "folder=" << s.folder << "\n"
      << "ocRotateIp=" << (s.ocRotateIp ? 1 : 0) << "\n"
      << "ocClientUA=" << s.ocClientUA << "\n";
    for (const auto& e : s.efforts) f << "effort:" << e.first << '=' << e.second << "\n";
}

// ---------------------------------------------------------------- blur
static void BoxPass(const unsigned char* src, unsigned char* dst, int w, int h, int r, bool horizontal)
{
    int n = horizontal ? w : h, lines = horizontal ? h : w;
    int step = horizontal ? 4 : w * 4;
    int div = r * 2 + 1;
    for (int line = 0; line < lines; line++)
    {
        const unsigned char* s = src + (horizontal ? line * w * 4 : line * 4);
        unsigned char* d = dst + (horizontal ? line * w * 4 : line * 4);
        for (int c = 0; c < 3; c++)
        {
            int sum = 0;
            for (int k = -r; k <= r; k++)
            {
                int i = k < 0 ? 0 : (k >= n ? n - 1 : k);
                sum += s[i * step + c];
            }
            for (int i = 0; i < n; i++)
            {
                d[i * step + c] = (unsigned char)(sum / div);
                int add = i + r + 1; if (add >= n) add = n - 1;
                int sub = i - r;     if (sub < 0)  sub = 0;
                sum += s[add * step + c] - s[sub * step + c];
            }
        }
        for (int i = 0; i < n; i++) d[i * step + 3] = 255;
    }
}

static void MakeBlurSnapshot()
{
    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(g_window, &w, &h);
    if (w <= 0 || h <= 0) return;

    std::vector<unsigned char> a((size_t)w * h * 4), b((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, a.data());

    // OpenGL origin is bottom-left; flip rows so the texture is top-left.
    for (int y = 0; y < h / 2; y++)
        for (int x = 0; x < w * 4; x++)
            std::swap(a[(size_t)y * w * 4 + x], a[(size_t)(h - 1 - y) * w * 4 + x]);

    for (int pass = 0; pass < 3; pass++)
    {
        BoxPass(a.data(), b.data(), w, h, 9, true);
        BoxPass(b.data(), a.data(), w, h, 9, false);
    }

    if (g_blurTex) { glDeleteTextures(1, &g_blurTex); g_blurTex = 0; }
    glGenTextures(1, &g_blurTex);
    glBindTexture(GL_TEXTURE_2D, g_blurTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, a.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    ui::SetBlur((ImTextureID)(intptr_t)g_blurTex, ImVec2((float)w, (float)h));
}

// ---------------------------------------------------------------- host
static void HostMinimize() { SDL_MinimizeWindow(g_window); }
static void HostClose()    { g_closing = true; }
static void HostOpenUrl(const char* url) { platform::OpenUrl(url ? url : ""); }
static bool HostPickFolder(char* out, int outSize)
{
    std::string p;
    if (!platform::PickFolder(p)) return false;
    snprintf(out, outSize, "%s", p.c_str());
    return true;
}

// ---------------------------------------------------------------- window
struct ResizeState
{
    bool active = false;
    int dir = 0;         // bit 1 left, 2 right, 4 top, 8 bottom
    int startW = 0, startH = 0, startX = 0, startY = 0;
    int startMouseX = 0, startMouseY = 0;
};
static ResizeState g_resize;
static bool g_drag = false;
static int g_dragOffX = 0, g_dragOffY = 0;
static bool g_selfResize = false;

static void RenderFrame()
{
    // Follow the size the UI asks for, around the current centre.
    float tw = 0.0f, th = 0.0f;
    ui::WindowSize(&tw, &th);
    int ww = 0, wh = 0;
    SDL_GetWindowSize(g_window, &ww, &wh);
    if (!g_resize.active && ((int)tw != ww || (int)th != wh))
    {
        int px = 0, py = 0;
        SDL_GetWindowPosition(g_window, &px, &py);
        int nx = px + (ww - (int)tw) / 2;
        int ny = py + (wh - (int)th) / 2;
        g_selfResize = true;
        SDL_SetWindowSize(g_window, (int)tw, (int)th);
        SDL_SetWindowPosition(g_window, nx, ny);
        g_selfResize = false;
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    velo::NewFrame();
    native_composer::BeginFrame();
    ui::Draw();
    native_composer::EndFrame();
    UpdateImeFocus();
    i18n::DrawImePreedit(g_imePreedit, g_imeCursor, g_imeSelection);
    ImGui::Render();

    int dw = 0, dh = 0;
    SDL_GL_GetDrawableSize(g_window, &dw, &dh);
    glViewport(0, 0, dw, dh);
    glClearColor(0.035f, 0.035f, 0.035f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    if (ui::WantsSnapshot()) MakeBlurSnapshot();
    SDL_GL_SwapWindow(g_window);
}

static void ApplyResize(int mx, int my)
{
    if (!g_resize.active) return;
    int dx = mx - g_resize.startMouseX;
    int dy = my - g_resize.startMouseY;
    int w = g_resize.startW, h = g_resize.startH;
    int x = g_resize.startX, y = g_resize.startY;
    if (g_resize.dir & 1) { w -= dx; x += dx; }
    if (g_resize.dir & 2) { w += dx; }
    if (g_resize.dir & 4) { h -= dy; y += dy; }
    if (g_resize.dir & 8) { h += dy; }
    float minW = 0, minH = 0;
    ui::MinChatSize(&minW, &minH);
    if (w < (int)minW) { if (g_resize.dir & 1) x -= (int)minW - w; w = (int)minW; }
    if (h < (int)minH) { if (g_resize.dir & 4) y -= (int)minH - h; h = (int)minH; }
    g_selfResize = true;
    SDL_SetWindowSize(g_window, w, h);
    SDL_SetWindowPosition(g_window, x, y);
    g_selfResize = false;
    ui::SetChatSize((float)w, (float)h);
}

static int Run(int argc, char** argv)
{
    int frameLimit = 0;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frameLimit = atoi(argv[i + 1]);

    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    // Render SDL_TEXTEDITING ourselves: native IBus preedit can be invisible
    // on this SDL2/GNOME combination. Candidate UI remains enabled above.
    SDL_SetHint(SDL_HINT_IME_INTERNAL_EDITING, "0");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    g_window = SDL_CreateWindow("abliterated.cli", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                kW, kH, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS);
    if (!g_window) { SDL_Quit(); return 1; }

    std::string glsl = "#version 330 core";
    g_gl = SDL_GL_CreateContext(g_window);
    if (!g_gl)
    {
        // Fallback to a 2.1 context for older Mesa / software drivers.
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0);
        g_gl = SDL_GL_CreateContext(g_window);
        glsl = "#version 120";
    }
    if (!g_gl)
    {
        SDL_DestroyWindow(g_window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    SetWindowOpacity(0.0f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImFont* body = AddFont("fonts/Poppins-Medium.ttf", 15.0f, "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    ImFont* mono = AddFont("fonts/CascadiaMono.ttf", 13.0f, "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
    ImFont* semi = AddFont("fonts/Poppins-SemiBold.ttf", 15.0f, "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
    ui::SetFonts(body, mono, mono, semi);
    velo::LoadIcons();

    ImGui_ImplSDL2_InitForOpenGL(g_window, g_gl);
    ImGui_ImplOpenGL3_Init(glsl.c_str());

    velo::Apply(velo::Preset::Mono);
    velo::ApplyToImGuiStyle();

    LoadSettings();
    if (!ui::GetSettings().folder[0])
        snprintf(ui::GetSettings().folder, sizeof(ui::GetSettings().folder), "%s", platform::HomeDir().c_str());

    warp::Probe();

    ui::Host host;
    host.Minimize = HostMinimize;
    host.Close = HostClose;
    host.OpenUrl = HostOpenUrl;
    host.PickFolder = HostPickFolder;
    native_composer::Init(g_window);
    host.Compose = native_composer::Draw;
    ui::SetHost(host);

    int frame = 0;
    while (g_running)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            native_composer::ProcessEvent(e);
            ProcessImeEvent(e);
            ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT) g_running = false;

            if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_RESIZED && !g_selfResize)
            {
                if (ui::Resizable())
                {
                    ui::SetChatSize((float)e.window.data1, (float)e.window.data2);
                }
            }
            if (e.type == SDL_DROPFILE)
            {
                std::vector<std::string> paths = { e.drop.file ? e.drop.file : "" };
                ui::OnFilesDropped(paths);
                if (e.drop.file) SDL_free(e.drop.file);
            }
            if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT)
            {
                int mx = e.button.x, my = e.button.y;
                if (ui::Resizable())
                {
                    int ww = 0, wh = 0;
                    SDL_GetWindowSize(g_window, &ww, &wh);
                    const int b = 6;
                    int dir = 0;
                    if (mx < b) dir |= 1;
                    if (mx >= ww - b) dir |= 2;
                    if (my < b) dir |= 4;
                    if (my >= wh - b) dir |= 8;
                    if (dir)
                    {
                        g_resize.active = true;
                        g_resize.dir = dir;
                        g_resize.startW = ww;
                        g_resize.startH = wh;
                        SDL_GetWindowPosition(g_window, &g_resize.startX, &g_resize.startY);
                        g_resize.startMouseX = mx;
                        g_resize.startMouseY = my;
                        continue;
                    }
                }
                if (ui::HitTestCaption((float)mx, (float)my))
                {
                    g_drag = true;
                    int px = 0, py = 0;
                    SDL_GetWindowPosition(g_window, &px, &py);
                    g_dragOffX = px - mx;
                    g_dragOffY = py - my;
                }
            }
            if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT)
            {
                g_resize.active = false;
                g_drag = false;
            }
            if (e.type == SDL_MOUSEMOTION)
            {
                if (g_resize.active) ApplyResize(e.motion.x, e.motion.y);
                else if (g_drag)
                    SDL_SetWindowPosition(g_window, e.motion.x + g_dragOffX, e.motion.y + g_dragOffY);
            }
        }
        if (!g_running) break;

        if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED) { SDL_Delay(50); continue; }

        float dt = io.DeltaTime > 0.0f ? io.DeltaTime : 1.0f / 60.0f;
        g_alpha += (g_closing ? -dt / 0.15f : dt / 0.22f);
        if (g_alpha > 1.0f) g_alpha = 1.0f;
        if (g_closing && g_alpha <= 0.0f) break;
        SetWindowOpacity(g_alpha < 0.0f ? 0.0f : g_alpha);

        RenderFrame();

        frame++;
        if (frameLimit > 0 && frame >= frameLimit) break;
    }

    chat::Stop();
    auto t0 = std::chrono::steady_clock::now();
    while (chat::Get().running &&
           std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() < 3500)
    {
        chat::Pump();
        SleepMs(20);
    }

    SaveSettings();
    native_composer::Shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    i18n::Shutdown();
    if (g_blurTex) { glDeleteTextures(1, &g_blurTex); g_blurTex = 0; }
    SDL_GL_DeleteContext(g_gl);
    SDL_DestroyWindow(g_window);
    SDL_Quit();
    return 0;
}

int main(int argc, char** argv)
{
    return Run(argc, argv);
}
