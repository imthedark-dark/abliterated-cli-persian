#include <strings.h>
#include <time.h>
//
// abliterated.cli, built on velo.
//
// Two views in one window:
//   - the launcher: title bar, two tool cards, an options panel that animates
//     between the tools, the launch button, and a typed status line
//   - the chat, for either agent: messages, tool cards with the agent's
//     permission choices, and a composer
// Launching grows the window into the chat (the host resizes it around its
// centre each frame from WindowSize()); Back shrinks it again. Once open, the
// chat can be resized by its edges (SetChatSize). Its sidebar lists the working
// folder and the folder's past sessions; the strip above the messages switches
// model and permission mode live; typing "/" in the composer lists the agent's
// slash commands.
//
// Most of it is hand-drawn with ImDrawList: this app's own furniture. The
// options panel uses velo pages and controls, so the tool switch gets velo's
// staggered transition for free.

#include "velo.h"
#include "ui.h"
#include "../chat/session.h"
#include "../setup/setup.h"
#include "../backend/warp/warp.h"
#include "../backend/platform/platform.h"
#include "../src/i18n_helper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#include <shellapi.h>
#pragma comment(lib, "windowscodecs.lib")
#endif

#include <ctype.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <float.h>
#include <time.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace velo;

namespace
{
    // ---- links shown in the launch prompt — point these at your own
    const char* kRepoUrl    = "https://github.com/braindeadpaster/abliterated.cli";
    const char* kProfileUrl = "https://github.com/braindeadpaster";
    const char* kVersion    = "v1.1";

    // OpenCode's models come from `opencode models`, run on a worker thread the
    // first time the UI draws. The fetch state is heap-held and shared with the
    // thread, so closing the app mid-fetch never frees it under the thread.
    struct ModelFetch
    {
        std::mutex m;
        std::vector<std::string> list;
        bool done = false;
    };
    std::shared_ptr<ModelFetch> g_fetch;
    bool g_modelsReady = false;
    std::vector<std::string> g_models;          // [0] = "Default": OpenCode's own choice
    std::vector<const char*> g_modelPtrs;

    // Labels for velo dropdowns, rebuilt from chat::Choice lists.
    std::vector<const char*> Names(const std::vector<chat::Choice>& list)
    {
        std::vector<const char*> v;
        for (const auto& c : list) v.push_back(c.name.c_str());
        return v;
    }

    // Is each tool's binary installed? Checked once, on the first frame.
    bool g_installed[4] = { true, true, true, true };

    ui::Host     g_host;
    ui::Settings g_set;
    ImFont* g_body = nullptr;
    ImFont* g_mono = nullptr;
    ImFont* g_monoTitle = nullptr;
    ImFont* g_semi = nullptr;

    // ---- layout
    const float kBarH  = 40.0f;
    const float kPad   = 20.0f;
    const float kCardH = 92.0f;
    const float kBtnH  = 44.0f;
    const float kSideW = 268.0f;        // chat sidebar
    const float kColumnW = 820.0f;      // the conversation column (messages + composer), centred
    const float kHeaderH = 52.0f;       // chat header: title, context meter, status
    const ImVec2 kLauncherSize(560.0f, 404.0f);
    const ImVec2 kChatMin(900.0f, 560.0f);
    ImVec2 g_chatSize(1240.0f, 800.0f); // the user can resize the chat; persisted

    // Caption hit-test, recomputed each frame.
    float g_barBottom = 0.0f, g_barButtonsLeft = 0.0f;

    // ---- view switch: 0 = launcher, 1 = chat. Linear progress, eased where used.
    bool  g_chatMode = false;
    float g_expand = 0.0f;
    float g_viewAlpha = 1.0f;           // multiplies every Fade() while a view draws

    // ---- launch prompt
    bool  g_promptOpen = false;
    bool  g_wantSnapshot = false;
    float g_prompt = 0.0f;
    ImTextureID g_blur = 0;
    bool  g_openedStar = false, g_openedFollow = false;

    // ---- status line: typed out a character at a time
    char  g_status[192] = "ready";
    float g_statusT = 0.0f;
    bool  g_statusErr = false;

    // ---- first-run intro (over the launcher): 0 welcome, 1 agents, 2 installing
    bool   g_introOpen = false;
    int    g_introStep = 0;
    double g_introStepAt = 0.0;         // when the current step began, for its entrance
    float  g_introA = 0.0f;             // the whole intro's fade
    bool   g_introPick[setup::Count] = {};

    void IntroGo(int step)
    {
        g_introStep = step;
        g_introStepAt = ImGui::GetTime();
    }

    // Opens the intro on a step and starts a fresh check of what's installed.
    void OpenIntro(int step)
    {
        g_introOpen = true;
        IntroGo(step);
        for (auto& p : g_introPick) p = false;
        setup::Check();
    }

    // ---- chat
    int     g_chatTool = 0;             // the tool the open chat runs
    int     g_startCount = 0;           // bumps per Start(), to key per-session work
    std::string g_input;
    bool    g_focusInput = false;
    bool    g_forceScroll = false;
    int     g_lastRev = -1;
    ImGuiID g_copiedId = 0;
    double  g_copiedAt = -10.0;

    // Composer text set from outside the input (slash completion, file
    // mentions). Written to the buffer directly and again through the input's
    // callback, because an active InputText owns its buffer until it lets go.
    std::string g_pending;
    bool        g_pendingSet = false;

    // Attachments queued for the next send: images pasted (Ctrl+V) or dropped
    // onto the window. Cleared on send; a click on a chip removes it.
    std::vector<chat::Attachment> g_pendingAtts;

    // Messages queued with Ctrl+Enter while the agent works; sent in order as
    // each turn ends.
    struct Queued { std::string text; std::vector<chat::Attachment> atts; };
    std::vector<Queued> g_queue;

    // Plain Enter in the composer, caught by the input's char filter (it never
    // reaches the text). Shift+Enter is a new line; Ctrl+Enter queues.
    bool g_enterHit = false;

    // Inline rename in the chat list.
    std::string g_renameId;
    char        g_renameBuf[200] = "";
    bool        g_renameFocus = false;

    // The configRev the saved effort was last checked against (RestoreEffort).
    int g_effortCheckedRev = -1;

    // Slash-command popup.
    int  g_slashSel = 0, g_slashTop = 0;
    bool g_slashDismissed = false;

    // Sidebar: 0 = files, 1 = chats.
    struct FileNode
    {
        std::string path;
        std::string name;
        bool dir = false, open = false, loaded = false;
        std::vector<FileNode> kids;
    };
    int      g_sideTab = 0;
    FileNode g_root;
    std::string g_rootFor;
    int  g_doneTools = -1;              // finished tool calls, to refresh after edits
    int  g_historyFor = -1;             // g_startCount the history was fetched for

    // OpenCode quota handling: rotate WARP and resume the same session.
    bool        g_quotaHandled = false;
    bool        g_quotaRotating = false;
    std::string g_quotaSession;
    std::string g_quotaPreviousIp;
    bool g_wasBusy = false;

    double g_boot = -1.0;

    // ================================================================ helpers
    float Dt() { return VMin(ImGui::GetIO().DeltaTime, 1.0f / 20.0f); }

    // Startup choreography: each element arrives `delayMs` after launch.
    float Enter(float delayMs, float durMs = 560.0f)
    {
        if (!theme().Animations) return 1.0f;
        float t = (float)(ImGui::GetTime() - g_boot) * 1000.0f - delayMs;
        return EaseF(Ease::OutQuint, Clamp01(t / durMs));
    }

    ImU32 Fade(ImU32 c, float a) { return WithAlpha(c, a * g_viewAlpha); }

    ImVec2 TextSize(ImFont* f, float size, float wrap, const char* s, const char* e = nullptr)
    {
#ifdef ABLITERATED_I18N
        return i18n::Measure(f, size, wrap, s, e);
#else
        return f->CalcTextSizeA(size, FLT_MAX, wrap, s, e);
#endif
    }

    float TextW(ImFont* f, float size, const char* s, const char* e = nullptr)
    {
        return TextSize(f, size, 0.0f, s, e).x;
    }

    void Text(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 col, const char* s, const char* e = nullptr)
    {
        if (!s || s == e) return;
        const std::string visual = FormatRTL(e ? std::string(s, e) : std::string(s));
        dl->AddText(f, size, ImVec2(floorf(p.x + 0.5f), floorf(p.y + 0.5f)), col, visual.c_str());
    }

    // Wrapped text; returns the height it took.
    float Wrapped(ImDrawList* dl, ImFont* f, float size, ImVec2 p, float wrapW, ImU32 col, const char* s, const char* e = nullptr)
    {
        if (!s || s == e || !*s) return 0.0f;
#ifdef ABLITERATED_I18N
        return i18n::DrawWrapped(dl, f, size, ImVec2(floorf(p.x + 0.5f), floorf(p.y + 0.5f)), wrapW, col, s, e);
#else
        ImVec2 sz = f->CalcTextSizeA(size, FLT_MAX, wrapW, s, e);
        dl->AddText(f, size, ImVec2(floorf(p.x + 0.5f), floorf(p.y + 0.5f)), col, s, e, wrapW);
        return sz.y;
#endif
    }

    // Cut `s` with "..." so it fits `maxW`.
    std::string Ellipsize(ImFont* f, float size, const std::string& s, float maxW)
    {
        if (TextW(f, size, s.c_str()) <= maxW) return s;
        std::string out = s;
        while (!out.empty() && TextW(f, size, (out + "...").c_str()) > maxW)
        {
            size_t last = out.size() - 1;
            while (last > 0 && ((unsigned char)out[last] & 0xC0) == 0x80) --last;
            out.resize(last);
        }
        return out + "...";
    }

    // Small uppercase monospace label — the CLI-ish section heading.
    void Caps(ImDrawList* dl, ImVec2 p, const char* s, float a)
    {
        Text(dl, g_mono, 11.0f, p, Fade(theme().TextInactive, a), s);
    }

    // A soft square blink for the block cursors.
    float Blink(float rate = 1.1f)
    {
        float ph = fmodf((float)ImGui::GetTime() * rate, 1.0f);
        float e = ph < 0.5f ? ph / 0.5f : (1.0f - ph) / 0.5f;
        return Clamp01((e - 0.25f) * 3.0f);
    }

    void Spinner(ImDrawList* dl, ImVec2 c, float r, ImU32 col)
    {
        float t = (float)ImGui::GetTime() * 7.0f;
        dl->PathArcTo(c, r, t, t + 4.4f, 18);
        dl->PathStroke(col, 0, 1.6f);
    }

    void SetStatus(bool err, const char* fmt, ...)
    {
        va_list ap; va_start(ap, fmt);
        vsnprintf(g_status, sizeof(g_status), fmt, ap);
        va_end(ap);
        g_statusErr = err;
        g_statusT = 0.0f;
    }

    std::wstring Widen(const char* s) { return platform::Widen(s ? s : ""); }

    // ================================================================ launch
    // Once a frame: start the fetch, adopt its list when it lands, and keep the
    // saved model in the list even if this install no longer offers it.
    void SyncModels()
    {
        if (!g_fetch)
        {
            g_fetch = std::make_shared<ModelFetch>();
            std::shared_ptr<ModelFetch> f = g_fetch;
            std::thread([f] {
                std::vector<std::string> list;
                chat::ListOpenCodeModels(list);
                std::lock_guard<std::mutex> lock(f->m);
                f->list.swap(list);
                f->done = true;
            }).detach();
        }
        if (!g_modelsReady)
        {
            std::lock_guard<std::mutex> lock(g_fetch->m);
            if (g_fetch->done)
            {
                g_modelsReady = true;
                g_models.assign(1, "Default");
                g_models.insert(g_models.end(), g_fetch->list.begin(), g_fetch->list.end());
            }
        }
        if (g_models.empty()) g_models.push_back("Default");
        std::string saved = g_set.opencodeModel;
        if (!saved.empty() && std::find(g_models.begin(), g_models.end(), saved) == g_models.end())
            g_models.push_back(saved);
        g_modelPtrs.clear();
        for (const auto& m : g_models) g_modelPtrs.push_back(m.c_str());
    }

    chat::Backend ToolBackend(int tool)
    {
        switch (tool)
        {
        case ui::Tool_Claude:      return chat::Backend::Claude;
        case ui::Tool_Antigravity: return chat::Backend::Antigravity;
        case ui::Tool_DeepSeek:    return chat::Backend::DeepSeek;
        default:                   return chat::Backend::OpenCode;
        }
    }
    bool IsClaude() { return chat::Get().backend == chat::Backend::Claude; }
    const char* AgentName() { return chat::BackendName(chat::Get().backend); }
    const char* AgentCrumb()
    {
        switch (chat::Get().backend)
        {
        case chat::Backend::Claude:      return "claude";
        case chat::Backend::OpenCode:    return "opencode";
        case chat::Backend::Antigravity: return "antigravity";
        default:                         return "deepseek";
        }
    }

    std::string Narrow(const std::wstring& w) { return platform::Narrow(w); }

    // Starts the chat for the launcher's tool, or restarts the open chat's tool
    // (New chat, or reopening a past session with `resume`).
    bool WarpReady();

    void StartChat(const std::string& resume = std::string())
    {
        int tool = g_chatMode ? g_chatTool : g_set.tool;
        if (!warp::WarpInstalled()) { OpenIntro(1); SetStatus(true, "WARP installation is required"); return; }
        if (tool == ui::Tool_OpenCode && !WarpReady())
        { SetStatus(true, "waiting for a verified WARP connection"); return; }
        chat::Options opt;
        opt.backend = ToolBackend(tool);
        opt.cwd = g_set.folder;
        opt.resumeId = resume;
        if (opt.backend == chat::Backend::Claude)
        {
            const auto& cm = chat::ClaudeModels();
            opt.model = cm[(size_t)VMax(0, VMin(g_set.claudeModel, (int)cm.size() - 1))].value;
            opt.mode = g_set.acceptEdits ? "acceptEdits" : "default";
        }
        else if (opt.backend == chat::Backend::OpenCode)
        {
            opt.model = g_set.opencodeModel;
            if (g_set.planMode) opt.mode = "plan";
            // WARP rotation is opencode-only. UI owns the policy; chat::Start
            // just reads these Options and injects the env on spawn.
            opt.ocSpoof = true;
            opt.ocClientUA = g_set.ocClientUA;
            if (!warp::ProxyUrl(opt.ocProxyUrl))
            { SetStatus(true, "WARP proxy is not ready"); return; }
        }
        std::string err;
        if (!chat::Start(opt, err)) { SetStatus(true, "error: %s", err.c_str()); return; }
        g_chatMode = true;
        g_chatTool = tool;
        g_startCount++;
        g_input.clear();
        g_focusInput = true;
        g_lastRev = -1;
        g_forceScroll = true;
        g_rootFor.clear();
        g_queue.clear();
        g_pendingAtts.clear();
        g_renameId.clear();
        g_effortCheckedRev = -1;
        g_quotaHandled = false;
        g_quotaRotating = false;
        g_quotaSession.clear();
        SetStatus(false, "chat open");
    }

    // Live model / mode changes from the chat strip also update the launcher's
    // saved choice, so the next chat starts the same way.
    void ChooseModel(const std::string& value)
    {
        chat::SetModel(value);
        chat::Backend b = chat::Get().backend;
        if (b == chat::Backend::Claude)
        {
            const auto& cm = chat::ClaudeModels();
            for (size_t i = 0; i < cm.size(); i++) if (cm[i].value == value) g_set.claudeModel = (int)i;
        }
        else if (b == chat::Backend::OpenCode)
            snprintf(g_set.opencodeModel, sizeof(g_set.opencodeModel), "%s", value.c_str());
    }

    void ChooseMode(const std::string& value)
    {
        chat::SetMode(value);
        chat::Backend b = chat::Get().backend;
        if (b == chat::Backend::Claude) g_set.acceptEdits = (value == "acceptEdits");
        else if (b == chat::Backend::OpenCode) g_set.planMode = (value == "plan");
    }

    // Effort is saved per model ("<agent>|<model>") and comes back whenever
    // that model is picked again.
    std::string EffortKey() { return std::string(AgentCrumb()) + "|" + chat::Get().modelValue; }

    void ChooseEffort(const std::string& value)
    {
        chat::SetEffort(value);
        std::string key = EffortKey();
        for (auto& e : g_set.efforts)
            if (e.first == key) { e.second = value; return; }
        g_set.efforts.emplace_back(key, value);
    }

    // Once a frame. The agent re-sends its config after startup and after every
    // model switch (each bumps configRev), with that model's own effort list;
    // that's when a saved effort is put back.
    void RestoreEffort()
    {
        const chat::State& st = chat::Get();
        if (IsClaude() || !st.ready || st.configRev == g_effortCheckedRev) return;
        g_effortCheckedRev = st.configRev;
        if (st.efforts.empty() || st.modelValue.empty()) return;
        std::string key = EffortKey();
        for (const auto& e : g_set.efforts)
        {
            if (e.first != key) continue;
            if (e.second == st.effortValue) return;
            for (const auto& c : st.efforts)
                if (c.value == e.second) { chat::SetEffort(e.second); return; }
            return;
        }
    }

    // OpenCode free-tier quota: rotate WARP, then resume the same session.
    // Mirrors opencode2.txt's :quota_rotate -> :auto_rotate -> :run loop.
    void HandleQuotaRotation()
    {
        chat::State& st = chat::Get();
        if (st.backend != chat::Backend::OpenCode) return;

        if (g_quotaRotating)
        {
            if (WarpReady())
            {
                g_quotaRotating = false;
                if (warp::ExitIp() == g_quotaPreviousIp)
                { SetStatus(true, "WARP exit IP did not change; session was not resumed"); return; }
                std::string resume = g_quotaSession;
                auto draft = g_input;
                auto attachments = g_pendingAtts;
                auto queued = g_queue;
                const int starts = g_startCount;
                StartChat(resume);
                g_input = std::move(draft); g_pendingAtts = std::move(attachments); g_queue = std::move(queued);
                if (g_startCount != starts) SetStatus(false, "rotated IP - resuming");
            }
            else if (warp::GetState() == warp::State::Failed)
            {
                g_quotaRotating = false;
                SetStatus(true, "IP rotation failed: %s", warp::Error().c_str());
            }
            return;
        }

        if (st.quotaHit && !g_quotaHandled)
        {
            // A periodic status probe may still own the worker. Leave this
            // quota pending until Rotate can actually start.
            if (warp::Busy()) return;
            g_quotaHandled = true;
            g_quotaSession = st.sessionId;
            g_quotaPreviousIp = warp::ExitIp();
            g_quotaRotating = true;
            SetStatus(false, "quota hit - rotating IP");
            chat::Stop(true);
            warp::Rotate();
        }
    }

    void DoLaunch() { StartChat(); }

    // ================================================================ title bar
    // A square icon button the height of the bar. Returns true on click.
    bool BarButton(const char* id, ImVec2 mn, ImVec2 mx, bool invertOnHover, float a, float* outHot)
    {
        const Theme& t = theme();
        ImGui::SetCursorScreenPos(mn);
        // Change the native geometry only after release: changing it on press
        // can invalidate SDL's captured pointer position before button-up.
        bool clicked = ImGui::InvisibleButton(id, ImVec2(mx.x - mn.x, mx.y - mn.y));
        bool hov = ImGui::IsItemHovered();
        char hid[48]; snprintf(hid, sizeof(hid), "%s##hot", id);
        float hot = Anim(ImGui::GetID(hid), hov ? 1.0f : 0.0f, 16.0f);
        ImGui::GetWindowDrawList()->AddRectFilled(mn, mx, Fade(invertOnHover ? t.Accent : t.ElementHover, a * hot));
        *outHot = hot;
        return clicked;
    }

    void TitleBar(ImDrawList* dl, ImVec2 o, float W)
    {
        const Theme& t = theme();
        float a = Enter(0.0f);

        float size = 15.0f;
        float lh = size;
        ImVec2 p(o.x + kPad, o.y + (kBarH - lh) * 0.5f - 1.0f - (1.0f - a) * 4.0f);

        Text(dl, g_monoTitle, size, p, Fade(t.Text, a), "abliterated");
        float x = p.x + TextW(g_monoTitle, size, "abliterated");
        Text(dl, g_monoTitle, size, ImVec2(x, p.y), Fade(t.TextInactive, a), ".cli");
        x += TextW(g_monoTitle, size, ".cli");

        // In the chat, a breadcrumb fades in after the name.
        float ce = EaseF(Ease::OutCubic, Clamp01((g_expand - 0.4f) / 0.6f));
        if (ce > 0.01f)
        {
            Text(dl, g_monoTitle, size, ImVec2(x + 8.0f - (1.0f - ce) * 6.0f, p.y), Fade(t.TextInactive, a * ce * 0.7f), "/");
            const char* crumb = AgentCrumb();
            Text(dl, g_monoTitle, size, ImVec2(x + 22.0f - (1.0f - ce) * 6.0f, p.y), Fade(t.Text, a * ce), crumb);
            x += 22.0f + TextW(g_monoTitle, size, crumb);
        }
        x += 5.0f;
        dl->AddRectFilled(ImVec2(x, p.y + 2.0f), ImVec2(x + 8.0f, p.y + lh + 1.0f),
                          Fade(t.Text, a * (0.15f + 0.85f * Blink())));

        // Window buttons: square, full bar height. Close inverts to white. In the
        // chat a Back button joins them on the left.
        const float bw = 40.0f;
        int kinds[5], count = 0;
        if (g_chatMode) kinds[count++] = 0;
        if (g_host.ToggleFullscreen) kinds[count++] = 4;
        kinds[count++] = 1;
        if (g_host.ToggleMaximize) kinds[count++] = 3;
        kinds[count++] = 2;
        g_barButtonsLeft = o.x + W - bw * count;
        g_barBottom = o.y + kBarH;
        for (int i = 0; i < count; i++)
        {
            int kind = kinds[i]; // back, minimise, close, maximise, fullscreen
            ImVec2 mn(o.x + W - bw * (count - i), o.y), mx(mn.x + bw, o.y + kBarH - 1.0f);
            char id[24]; snprintf(id, sizeof(id), "##bar%d", kind);
            float hot = 0.0f;
            bool clicked = BarButton(id, mn, mx, kind == 2, a, &hot);
            ImU32 ic = (kind == 2) ? LerpCol(t.TextInactive, t.AccentText, hot) : LerpCol(t.TextInactive, t.Text, hot);
            ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
            if (kind == 2)
            {
                float r = 4.5f;
                dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), Fade(ic, a), 1.2f);
                dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), Fade(ic, a), 1.2f);
                if (clicked && g_host.Close) g_host.Close();
            }
            else if (kind == 1)
            {
                dl->AddLine(ImVec2(c.x - 5.0f, c.y + 0.5f), ImVec2(c.x + 5.0f, c.y + 0.5f), Fade(ic, a), 1.2f);
                if (clicked && g_host.Minimize) g_host.Minimize();
            }
            else if (kind == 3)
            {
                bool restore = (g_host.WindowMaximized && g_host.WindowMaximized()) ||
                               (g_host.IsFullscreen && g_host.IsFullscreen());
                if (restore) {
                    dl->AddRect(ImVec2(c.x-2,c.y-5), ImVec2(c.x+5,c.y+2), Fade(ic,a));
                    dl->AddRect(ImVec2(c.x-5,c.y-2), ImVec2(c.x+2,c.y+5), Fade(ic,a));
                } else dl->AddRect(ImVec2(c.x-5,c.y-5), ImVec2(c.x+5,c.y+5), Fade(ic,a));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(restore ? "Restore window" : "Maximize");
                if (clicked) g_host.ToggleMaximize();
            }
            else if (kind == 4)
            {
                bool full = g_host.IsFullscreen && g_host.IsFullscreen();
                for (int sx : {-1,1}) for (int sy : {-1,1})
                {
                    float corner = full ? 2.0f : 6.0f, tip = full ? 6.0f : 2.0f;
                    ImVec2 q(c.x+sx*corner,c.y+sy*corner);
                    dl->AddLine(q,ImVec2(c.x+sx*tip,q.y),Fade(ic,a));
                    dl->AddLine(q,ImVec2(q.x,c.y+sy*tip),Fade(ic,a));
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(full ? "Exit fullscreen (F11 / Esc)" : "Fullscreen (F11)");
                if (clicked) g_host.ToggleFullscreen();
            }
            else
            {
                float nudge = -2.0f * hot;
                dl->AddLine(ImVec2(c.x - 6.0f + nudge, c.y), ImVec2(c.x + 6.0f, c.y), Fade(ic, a), 1.3f);
                dl->AddLine(ImVec2(c.x - 6.0f + nudge, c.y), ImVec2(c.x - 1.5f + nudge, c.y - 4.5f), Fade(ic, a), 1.3f);
                dl->AddLine(ImVec2(c.x - 6.0f + nudge, c.y), ImVec2(c.x - 1.5f + nudge, c.y + 4.5f), Fade(ic, a), 1.3f);
                if (clicked)
                {
                    chat::Stop();
                    g_chatMode = false;
                    SetStatus(false, "session ended");
                }
            }
        }

        dl->AddLine(ImVec2(o.x, o.y + kBarH - 0.5f), ImVec2(o.x + W, o.y + kBarH - 0.5f), Fade(t.Border, a));
    }

    // ================================================================ cards
    struct CardInfo { const char* name; const char* desc; Glyph icon; };
    const CardInfo kCards[4] = {
        { "OpenCode",   "open-source agent", Glyph::Code     },
        { "Claude CLI", "Anthropic's agent", Glyph::Terminal },
        { "Antigravity", "Google's agent",   Glyph::Globe    },
        { "DeepSeek",   "harness agent",     Glyph::Terminal },
    };

    float ToolCards(ImDrawList* dl, ImVec2 o, float W, float y)
    {
        const Theme& t = theme();
        Caps(dl, ImVec2(o.x + kPad, y), "TOOL", Enter(80.0f));
        y += 18.0f;

        const float gap = 12.0f;
        float cw = (W - kPad * 2.0f - gap * 3.0f) / 4.0f;
        float selX = Anim(ImGui::GetID("##selx"), o.x + kPad + g_set.tool * (cw + gap), 12.0f);
        float selA = Enter(260.0f);

        for (int i = 0; i < 4; i++)
        {
            float a = Enter(140.0f + i * 70.0f);
            ImVec2 mn(o.x + kPad + i * (cw + gap), y + (1.0f - a) * 12.0f);
            ImVec2 mx(mn.x + cw, mn.y + kCardH);

            ImGui::SetCursorScreenPos(mn);
            ImGui::PushID(i);
            ImGui::InvisibleButton("##card", ImVec2(cw, kCardH));
            bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && g_set.tool != i) g_set.tool = i;
            float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 14.0f);
            float sel = Anim(ImGui::GetID("##sel"), g_set.tool == i ? 1.0f : 0.0f, 12.0f);
            ImGui::PopID();

            float lift = hot * 2.0f;
            mn.y -= lift; mx.y -= lift;
            dl->AddRectFilled(mn, mx, Fade(LerpCol(t.Section, t.Element, hot * 0.7f), a));
            dl->AddRect(mn, mx, Fade(LerpCol(t.Border, Lighten(t.Border, 0.22f), hot), a));

            ImVec2 imn(mn.x + 16.0f, mn.y + 16.0f), imx(imn.x + 30.0f, imn.y + 30.0f);
            dl->AddRectFilled(imn, imx, Fade(LerpCol(t.Element, t.Accent, sel), a));
            dl->AddRect(imn, imx, Fade(LerpCol(t.Border, t.Accent, sel), a));
            DrawGlyph(dl, kCards[i].icon, ImVec2(imn.x + 7.0f, imn.y + 7.0f), ImVec2(imx.x - 7.0f, imx.y - 7.0f),
                      Fade(LerpCol(t.Text, t.AccentText, sel), a));

            Text(dl, g_body, 15.0f, ImVec2(mn.x + 16.0f, mn.y + 52.0f), Fade(t.Text, a), kCards[i].name);
            Text(dl, g_body, 12.5f, ImVec2(mn.x + 16.0f, mn.y + 70.0f), Fade(g_installed[i] ? t.TextInactive : t.Risky, a),
                 g_installed[i] ? kCards[i].desc : "not installed");

            ImVec2 rmn(mx.x - 30.0f, mn.y + 16.0f), rmx(rmn.x + 14.0f, rmn.y + 14.0f);
            dl->AddRect(rmn, rmx, Fade(LerpCol(t.Border, t.Accent, VMax(sel, hot * 0.5f)), a));
            float in = 7.0f * (1.0f - EaseF(Ease::OutBack, sel));
            if (sel > 0.01f)
                dl->AddRectFilled(ImVec2(rmn.x + 3.0f + in, rmn.y + 3.0f + in),
                                  ImVec2(rmx.x - 3.0f - in, rmx.y - 3.0f - in), Fade(t.Accent, a * sel));
        }

        dl->AddRect(ImVec2(selX, y), ImVec2(selX + cw, y + kCardH), Fade(t.Accent, selA));
        return y + kCardH;
    }

    // ================================================================ buttons
    // Outlined at rest. On hover a white fill wipes across from the left and the
    // label inverts exactly under it — drawn twice, clipped either side of the
    // wipe edge. A faint shine sweeps across every few seconds while idle.
    // `primary` starts filled; `enabled = false` dims it and ignores clicks.
    bool WipeButton(const char* id, ImVec2 mn, ImVec2 mx, const char* label, float a, bool primary,
                    Glyph icon = Glyph::None, bool arrow = false, float fontSize = 15.0f, bool enabled = true)
    {
        const Theme& t = theme();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        ImGui::SetCursorScreenPos(mn);
        ImGui::InvisibleButton(id, ImVec2(VMax(1.0f, mx.x - mn.x), VMax(1.0f, mx.y - mn.y)));
        bool hov = enabled && ImGui::IsItemHovered();
        bool held = enabled && ImGui::IsItemActive();
        bool clicked = enabled && ImGui::IsItemClicked(ImGuiMouseButton_Left);
        char hid[64]; snprintf(hid, sizeof(hid), "%s##hot", id);
        char pid[64]; snprintf(pid, sizeof(pid), "%s##press", id);
        float hot = Anim(ImGui::GetID(hid), hov ? 1.0f : 0.0f, 10.0f);
        float press = Anim(ImGui::GetID(pid), held ? 1.0f : 0.0f, 26.0f);
        if (!enabled) a *= 0.4f;

        float sh = press * 1.5f;
        mn.x += sh; mn.y += sh; mx.x -= sh; mx.y -= sh;

        float fill = primary ? 1.0f : EaseF(Ease::OutCubic, hot);
        float wipeX = mn.x + (mx.x - mn.x) * fill;

        ImU32 border = primary ? t.Accent : LerpCol(LerpCol(t.Border, t.Accent, 0.45f), t.Accent, hot);
        if (fill > 0.0f)
            dl->AddRectFilled(mn, ImVec2(wipeX, mx.y), Fade(primary ? LerpCol(t.Accent, Darken(t.Accent, 0.12f), hot) : t.Accent, a));
        dl->AddRect(mn, mx, Fade(border, a));

        if (!primary && enabled && hot < 0.05f && t.Animations)
        {
            float ph = fmodf((float)ImGui::GetTime(), 4.5f) / 0.9f;
            if (ph < 1.0f)
            {
                float w = 70.0f, cx = mn.x - w + (mx.x - mn.x + w * 2.0f) * EaseF(Ease::InOutCubic, ph);
                ImU32 c0 = IM_COL32(255, 255, 255, 0), c1 = Fade(IM_COL32(255, 255, 255, 26), a);
                dl->PushClipRect(mn, mx, true);
                dl->AddRectFilledMultiColor(ImVec2(cx - w * 0.5f, mn.y), ImVec2(cx, mx.y), c0, c1, c1, c0);
                dl->AddRectFilledMultiColor(ImVec2(cx, mn.y), ImVec2(cx + w * 0.5f, mx.y), c1, c0, c0, c1);
                dl->PopClipRect();
            }
        }

        float iconSz = (icon != Glyph::None) ? fontSize + 1.0f : 0.0f;
        float lw = TextW(g_body, fontSize, label);
        float arrowW = arrow ? 16.0f : 0.0f;
        float total = iconSz + (iconSz > 0 && label[0] ? 8.0f : 0.0f) + lw + (arrow ? 10.0f + arrowW : 0.0f);
        float x = (mn.x + mx.x) * 0.5f - total * 0.5f;
        float cy = (mn.y + mx.y) * 0.5f;
        float nudge = 4.0f * EaseF(Ease::OutCubic, hot);

        for (int pass = 0; pass < 2; pass++)
        {
            ImU32 col = pass == 0 ? t.Text : t.AccentText;
            ImVec2 cmn = pass == 0 ? ImVec2(wipeX, mn.y) : mn;
            ImVec2 cmx = pass == 0 ? mx : ImVec2(wipeX, mx.y);
            if (cmx.x <= cmn.x) continue;
            dl->PushClipRect(cmn, cmx, true);
            float px = x;
            if (iconSz > 0.0f)
            {
                DrawGlyph(dl, icon, ImVec2(px, cy - iconSz * 0.5f), ImVec2(px + iconSz, cy + iconSz * 0.5f), Fade(col, a));
                px += iconSz + (label[0] ? 8.0f : 0.0f);
            }
            Text(dl, g_body, fontSize, ImVec2(px, cy - fontSize * 0.5f - 1.0f), Fade(col, a), label);
            px += lw + 10.0f;
            if (arrow)
            {
                float ax = px + nudge, ay = cy;
                dl->AddLine(ImVec2(ax, ay), ImVec2(ax + arrowW, ay), Fade(col, a), 1.4f);
                dl->AddLine(ImVec2(ax + arrowW - 5.0f, ay - 5.0f), ImVec2(ax + arrowW, ay), Fade(col, a), 1.4f);
                dl->AddLine(ImVec2(ax + arrowW - 5.0f, ay + 5.0f), ImVec2(ax + arrowW, ay), Fade(col, a), 1.4f);
            }
            dl->PopClipRect();
        }
        return clicked;
    }

    // ================================================================ options
    double g_nextWarpCheck = 0.0;
    warp::State g_warpObservedState = warp::State::Unknown;

    bool WarpReady()
    {
        std::string proxy;
        return warp::GetState() == warp::State::Connected && !warp::ExitIp().empty() && warp::ProxyUrl(proxy);
    }

    void PumpAutomaticWarp()
    {
        g_set.ocRotateIp = true;
        const auto state = warp::GetState();
        if (state != g_warpObservedState)
        {
            g_nextWarpCheck = ImGui::GetTime() + (state == warp::State::Failed || state == warp::State::Connected ? 30.0 : 0.0);
            g_warpObservedState = state;
        }
        if (WarpReady() && strcmp(g_status, "waiting for a verified WARP connection") == 0)
            SetStatus(false, "WARP ready");
        if (state == warp::State::NotInstalled)
        {
            if (!g_introOpen) OpenIntro(1);
            else if (g_introStep == 0) IntroGo(1);
            if (ImGui::GetTime() >= g_nextWarpCheck && !warp::Busy())
            { g_nextWarpCheck = ImGui::GetTime() + 30.0; warp::Probe(); }
            return;
        }
        if (state == warp::State::Unknown || state == warp::State::Connecting ||
            g_quotaRotating || warp::Busy()) return;
        const double now = ImGui::GetTime();
        if (now < g_nextWarpCheck) return;
        g_nextWarpCheck = now + 30.0;
        if (WarpReady()) warp::Probe();
        else warp::Connect();
    }

    void WarpStatus(float width)
    {
        const auto state = warp::GetState();
        const bool ready = WarpReady();
        const bool failed = state == warp::State::Failed;
        const char* label = state == warp::State::Unknown ? "WARP: checking..." :
            state == warp::State::NotInstalled ? "WARP: installation required" :
            state == warp::State::Connecting ? (g_quotaRotating ? "WARP: changing IP..." : "WARP: connecting...") :
            ready ? "WARP connected" : failed ? "WARP: connection failed" : "WARP: waiting to reconnect";
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float a = PageFade();
        ImU32 color = Fade(failed ? theme().Risky : ready ? theme().Text : theme().TextInactive, a);
        if (ready) DrawGlyph(dl, Glyph::Check, ImVec2(p.x, p.y+8), ImVec2(p.x+14, p.y+22), color);
        else if (state == warp::State::Connecting || state == warp::State::Unknown)
            Spinner(dl, ImVec2(p.x+7, p.y+15), 5.5f, color);
        Text(dl, g_body, 12.5f, ImVec2(p.x+22, p.y+7), color, label);
        ImGui::Dummy(ImVec2(width, 30));
        if (ImGui::IsItemHovered())
        {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize()*30);
            const std::string detail = ready ? "WARP IP: " + warp::ExitIp() :
                failed ? warp::Error() + "\nRetrying automatically." : "WARP connects automatically when the application starts.";
            ImGui::TextUnformatted(FormatRTL(detail).c_str());
            ImGui::PopTextWrapPos();ImGui::EndTooltip();
        }
    }

    PageOpts OptionsPage()
    {
        PageOpts o;
        o.Transition = PageTransition::FadeSlide;
        o.SlideFrom = SlideOrigin::Auto;
        o.SlideDistance = 16.0f;
        o.DurationMs = 340.0f;
        o.FadeOutMs = 120.0f;
        o.StaggerMs = 40.0f;
        o.Curve = Ease::OutQuint;
        return o;
    }

    void PageCaps(const char* s)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        Caps(dl, ImGui::GetCursorScreenPos(), s, PageFade());
        ImGui::Dummy(ImVec2(1.0f, 16.0f));
    }

    // Working folder: the path in a box, Browse beside it.
    void FolderRow(float w)
    {
        const Theme& t = theme();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float a = PageFade();
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = 30.0f, bw = 92.0f;
        ImVec2 mn = p, mx(p.x + w - bw - 8.0f, p.y + h);
        dl->AddRectFilled(mn, mx, Fade(t.Element, a));
        dl->AddRect(mn, mx, Fade(t.Border, a));
        std::string shown = g_set.folder[0] ? Ellipsize(g_mono, 12.5f, g_set.folder, mx.x - mn.x - 20.0f) : "(home folder)";
        Text(dl, g_mono, 12.5f, ImVec2(mn.x + 10.0f, mn.y + 8.0f), Fade(g_set.folder[0] ? t.Text : t.TextInactive, a), shown.c_str());
        if (WipeButton("##browse", ImVec2(mx.x + 8.0f, p.y), ImVec2(p.x + w, p.y + h), "Browse", a, false,
                       Glyph::Folder, false, 13.0f) && g_host.PickFolder)
        {
            char out[520];
            if (g_host.PickFolder(out, (int)sizeof(out)))
                snprintf(g_set.folder, sizeof(g_set.folder), "%s", out);
        }
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(w, h));
    }

    float Options(ImVec2 o, float W, float y)
    {
        const Theme& t = theme();
        float a = Enter(320.0f) * g_viewAlpha;
        float cw = W - kPad * 2.0f;
        const float h = 120.0f;    // includes the WARP row without clipping or overlapping Launch
        ImGui::SetCursorScreenPos(ImVec2(o.x + kPad, y + (1.0f - a) * 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * a);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 4.0f));
        ImGui::BeginChild("##options", ImVec2(cw, h), 0,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        float half = (cw - 12.0f) * 0.5f;
        if (BeginPage("p_opencode", ui::Tool_OpenCode, g_set.tool, OptionsPage()))
        {
            PageCaps("WORKING FOLDER");
            FolderRow(cw);
            ImGui::BeginChild("##om", ImVec2(half, 30.0f), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
            int idx = 0;
            for (int i = 1; i < (int)g_models.size(); i++)
                if (g_models[i] == g_set.opencodeModel) idx = i;
            if (Dropdown("##ocmodel", &idx, g_modelPtrs.data(), (int)g_modelPtrs.size()))
                snprintf(g_set.opencodeModel, sizeof(g_set.opencodeModel), "%s", idx > 0 ? g_models[idx].c_str() : "");
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 12.0f);
            ImGui::BeginChild("##pm", ImVec2(half, 30.0f), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
            ImGui::SetCursorPosY(5.0f);
            Checkbox(g_modelsReady ? "Plan mode (read-only)" : "Plan mode (loading models)", &g_set.planMode);
            ImGui::EndChild();

            // Connection and rotation are automatic; this row is status only.
            WarpStatus(cw);

            EndPage();
        }
        if (BeginPage("p_claude", ui::Tool_Claude, g_set.tool, OptionsPage()))
        {
            PageCaps("WORKING FOLDER");
            FolderRow(cw);
            ImGui::Dummy(ImVec2(1.0f, 4.0f));
            ImGui::BeginChild("##cm", ImVec2(half, 30.0f), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
            std::vector<const char*> cm = Names(chat::ClaudeModels());
            Dropdown("##claudemodel", &g_set.claudeModel, cm.data(), (int)cm.size());
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 12.0f);
            ImGui::BeginChild("##ae", ImVec2(half, 30.0f), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
            ImGui::SetCursorPosY(5.0f);
            Checkbox("Auto-accept edits", &g_set.acceptEdits);
            ImGui::EndChild();
            EndPage();
        }
        if (BeginPage("p_agy", ui::Tool_Antigravity, g_set.tool, OptionsPage()))
        {
            PageCaps("WORKING FOLDER");
            FolderRow(cw);
            ImGui::Dummy(ImVec2(1.0f, 4.0f));
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            if (g_installed[ui::Tool_Antigravity])
            {
                Text(pdl, g_mono, 12.0f, ImVec2(p.x, p.y + 8.0f), Fade(t.TextInactive, PageFade()),
                     "model and mode are picked inside the chat");
                ImGui::Dummy(ImVec2(cw, 30.0f));
            }
            else
            {
                // Not installed: the line opens setup on its agents step.
                const char* msg = "not installed - click to set it up";
                ImGui::InvisibleButton("##agysetup", ImVec2(cw, 30.0f));
                bool hov = ImGui::IsItemHovered();
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) OpenIntro(1);
                Text(pdl, g_mono, 12.0f, ImVec2(p.x, p.y + 8.0f), Fade(hov ? t.Text : t.Risky, PageFade()), msg);
            }
            EndPage();
        }
        if (BeginPage("p_dsh", ui::Tool_DeepSeek, g_set.tool, OptionsPage()))
        {
            PageCaps("WORKING FOLDER");
            FolderRow(cw);
            ImGui::Dummy(ImVec2(1.0f, 4.0f));
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            if (g_installed[ui::Tool_DeepSeek])
            {
                Text(pdl, g_mono, 12.0f, ImVec2(p.x, p.y + 8.0f), Fade(t.TextInactive, PageFade()),
                     "headless profile; model is set in DeepSeek Harness");
                ImGui::Dummy(ImVec2(cw, 30.0f));
            }
            else
            {
                const char* msg = "not installed - click to set it up";
                ImGui::InvisibleButton("##dshsetup", ImVec2(cw, 30.0f));
                bool hov = ImGui::IsItemHovered();
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) OpenIntro(1);
                Text(pdl, g_mono, 12.0f, ImVec2(p.x, p.y + 8.0f), Fade(hov ? t.Text : t.Risky, PageFade()), msg);
            }
            EndPage();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        (void)t;
        return y + h;
    }

    // ================================================================ status line
    void StatusLine(ImDrawList* dl, ImVec2 o, float W, float y)
    {
        const Theme& t = theme();
        float a = Enter(440.0f);
        g_statusT += Dt();

        int len = (int)strlen(g_status);
        int shown = t.Animations ? VMin(len, (int)(g_statusT * 70.0f)) : len;
        while (shown > 0 && shown < len && (static_cast<unsigned char>(g_status[shown]) & 0xC0) == 0x80) --shown;
        char buf[192]; memcpy(buf, g_status, shown); buf[shown] = 0;

        float size = 12.0f;
        float x = o.x + kPad;
        Text(dl, g_mono, size, ImVec2(x, y), Fade(t.TextInactive, a * 0.7f), ">");
        x += TextW(g_mono, size, "> ");
        Text(dl, g_mono, size, ImVec2(x, y), Fade(g_statusErr ? t.Risky : t.TextInactive, a), buf);
        x += TextW(g_mono, size, buf) + 2.0f;
        dl->AddRectFilled(ImVec2(x, y + 2.0f), ImVec2(x + 6.0f, y + size + 1.0f),
                          Fade(t.TextInactive, a * (0.1f + 0.7f * Blink(1.4f))));

        float vw = TextW(g_mono, size, kVersion);
        Text(dl, g_mono, size, ImVec2(o.x + W - kPad - vw, y), Fade(t.TextInactive, a * 0.6f), kVersion);

        // "setup" beside the version: reopens the intro on its agents step.
        const char* sl = "setup";
        float sw = TextW(g_mono, size, sl);
        ImVec2 smn(o.x + W - kPad - vw - 16.0f - sw, y - 3.0f);
        ImGui::SetCursorScreenPos(smn);
        ImGui::InvisibleButton("##setuplink", ImVec2(sw, size + 6.0f));
        bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !g_chatMode) OpenIntro(1);
        float hot = Anim(ImGui::GetID("##setuphot"), hov ? 1.0f : 0.0f, 16.0f);
        Text(dl, g_mono, size, ImVec2(smn.x, y), Fade(LerpCol(t.TextInactive, t.Text, hot), a * (0.6f + 0.4f * hot)), sl);
        dl->AddLine(ImVec2(smn.x, y + size + 2.0f), ImVec2(smn.x + sw * hot, y + size + 2.0f), Fade(t.Text, a * hot));
    }

    // The launcher body, laid out in a 560x404 box centred in the window so it
    // stays put while the window grows around it.
    void LauncherView(ImDrawList* dl, ImVec2 wo, float W, float H)
    {
        ImVec2 o(floorf(wo.x + (W - kLauncherSize.x) * 0.5f), floorf(wo.y + (H - kLauncherSize.y) * 0.5f));
        float LW = kLauncherSize.x, LH = kLauncherSize.y;

        float y = ToolCards(dl, o, LW, o.y + kBarH + 18.0f);
        Options(o, LW, y + 20.0f);

        float statusY = o.y + LH - 30.0f;
        ImVec2 bmn(o.x + kPad, statusY - 16.0f - kBtnH), bmx(o.x + LW - kPad, statusY - 16.0f);
        float ba = Enter(380.0f);
        bmn.y += (1.0f - ba) * 10.0f; bmx.y += (1.0f - ba) * 10.0f;
        char label[64];
        snprintf(label, sizeof(label), "Launch %s", kCards[g_set.tool].name);
        const bool launchReady = warp::WarpInstalled() && (g_set.tool != ui::Tool_OpenCode || WarpReady());
        if (!launchReady) snprintf(label, sizeof(label), "Waiting for WARP...");
        if (WipeButton("##launch", bmn, bmx, label, ba, false, Glyph::None, true, 15.0f, launchReady) && !g_chatMode)
        {
            if (g_set.skipPrompt) DoLaunch();
            else
            {
                g_promptOpen = true;
                g_wantSnapshot = true;
                g_openedStar = g_openedFollow = false;
            }
        }
        StatusLine(dl, o, LW, statusY);
    }

    // ================================================================ first-run intro
    // Three steps laid over the launcher box: a welcome, the agents (found or not,
    // with a box to install each missing one), and the installs as they run.
    // setup:: does the work on its own thread; this only reads Snapshot().

    void FinishIntro()
    {
        if (!warp::WarpInstalled()) { IntroGo(1); return; }
        g_introOpen = false;
        g_set.introDone = true;
        // Whatever was just installed is now findable: refresh the tool cards, and
        // fetch OpenCode's models again in case it's new.
        setup::RefreshPath();
        for (int i = 0; i < 4; i++)
        {
            std::string exe;
            g_installed[i] = chat::FindExe(chat::BackendExe(ToolBackend(i)), exe);
        }
        g_fetch.reset();
        g_modelsReady = false;
        g_models.clear();
        SetStatus(false, "setup done");
    }

    bool IsHere(setup::Status s) { return s == setup::Status::Installed || s == setup::Status::Done; }

    // The tick box: a square that fills from the centre, like the prompt's.
    void TickBox(ImDrawList* dl, ImVec2 mn, float on, float hot, float a, bool locked)
    {
        const Theme& t = theme();
        ImVec2 mx(mn.x + 16.0f, mn.y + 16.0f);
        dl->AddRect(mn, mx, Fade(LerpCol(t.Border, t.Accent, VMax(on, hot * 0.6f)), a * (locked ? 0.6f : 1.0f)));
        float in = 7.0f * (1.0f - EaseF(Ease::OutBack, on));
        if (on > 0.01f)
            dl->AddRectFilled(ImVec2(mn.x + 3.0f + in, mn.y + 3.0f + in), ImVec2(mx.x - 3.0f - in, mx.y - 3.0f - in),
                              Fade(t.Accent, a * on * (locked ? 0.6f : 1.0f)));
    }

    // Small uppercase step label and a title under it.
    void IntroHeader(ImDrawList* dl, ImVec2 p, const char* caps, const char* title, const char* sub, float a)
    {
        const Theme& t = theme();
        Caps(dl, p, caps, a);
        Text(dl, g_semi, 18.0f, ImVec2(p.x, p.y + 15.0f), Fade(t.Text, a), title);
        if (sub) Text(dl, g_body, 12.5f, ImVec2(p.x, p.y + 41.0f), Fade(t.TextInactive, a), sub);
    }

    void IntroView(ImDrawList* dl, ImVec2 wo, float W, float H, float a)
    {
        const Theme& t = theme();
        ImVec2 o(floorf(wo.x + (W - kLauncherSize.x) * 0.5f), floorf(wo.y + (H - kLauncherSize.y) * 0.5f));
        float LW = kLauncherSize.x, LH = kLauncherSize.y;
        float since = (float)(ImGui::GetTime() - g_introStepAt);
        // Staggered entrance within a step.
        auto In = [&](float delayMs) {
            if (!t.Animations) return a;
            return a * EaseF(Ease::OutCubic, Clamp01((since * 1000.0f - delayMs) / 420.0f));
        };

        setup::Item it[setup::Count];
        setup::Snapshot(it);
        bool busy = setup::Busy();
        const float btnH = 36.0f;
        float footY = o.y + LH - 18.0f - btnH;

        if (g_introStep == 0)
        {
            // ---------------------------------------------------- welcome
            float cx = o.x + LW * 0.5f;
            float y = o.y + kBarH + 54.0f;
            float a0 = In(0.0f);
            float cw = TextW(g_mono, 11.0f, "WELCOME");
            Caps(dl, ImVec2(cx - cw * 0.5f, y - (1.0f - a0) * 6.0f), "WELCOME", a0);

            // The name types itself out, with the block cursor after it.
            const char* full = "abliterated.cli";
            const int nameLen = 11;                         // "abliterated"
            int total = (int)strlen(full);
            int shown = t.Animations ? VMin(total, (int)VMax(0.0f, (since - 0.15f) * 24.0f)) : total;
            const float ts = 30.0f;
            float fw = TextW(g_monoTitle, ts, full);
            float tx = floorf(cx - fw * 0.5f), ty = y + 22.0f;
            int a1 = VMin(shown, nameLen);
            Text(dl, g_monoTitle, ts, ImVec2(tx, ty), Fade(t.Text, a), full, full + a1);
            float x = tx + TextW(g_monoTitle, ts, full, full + a1);
            if (shown > nameLen)
            {
                Text(dl, g_monoTitle, ts, ImVec2(x, ty), Fade(t.TextInactive, a), full + nameLen, full + shown);
                x += TextW(g_monoTitle, ts, full + nameLen, full + shown);
            }
            dl->AddRectFilled(ImVec2(x + 4.0f, ty + 4.0f), ImVec2(x + 18.0f, ty + ts + 2.0f),
                              Fade(t.Text, a * (0.15f + 0.85f * Blink())));

            float a2 = In(420.0f), a3 = In(520.0f);
            const char* s1 = "One clean home for your coding agents.";
            const char* s2 = "First, let's check which ones you have.";
            Text(dl, g_body, 15.0f, ImVec2(floorf(cx - TextW(g_body, 15.0f, s1) * 0.5f), ty + 52.0f + (1.0f - a2) * 6.0f), Fade(t.Text, a2), s1);
            Text(dl, g_body, 13.0f, ImVec2(floorf(cx - TextW(g_body, 13.0f, s2) * 0.5f), ty + 76.0f + (1.0f - a3) * 6.0f), Fade(t.TextInactive, a3), s2);

            float a4 = In(640.0f);
            ImVec2 bmn(floorf(cx - 110.0f), o.y + LH - 112.0f + (1.0f - a4) * 8.0f), bmx(bmn.x + 220.0f, bmn.y + 44.0f);
            if (WipeButton("##introgo", bmn, bmx, "Get started", a4, true, Glyph::None, true, 14.5f) && a4 > 0.5f)
                IntroGo(1);

            const char* skip = "skip setup";
            float sw = TextW(g_mono, 11.0f, skip);
            ImVec2 smn(o.x + LW - kPad - sw, o.y + LH - 30.0f);
            ImGui::SetCursorScreenPos(ImVec2(smn.x, smn.y - 3.0f));
            ImGui::InvisibleButton("##introskip", ImVec2(sw, 18.0f));
            bool sh = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) FinishIntro();
            Text(dl, g_mono, 11.0f, smn, Fade(sh ? t.Text : t.TextInactive, a4 * 0.9f), skip);
        }
        else if (g_introStep == 1)
        {
            // ---------------------------------------------------- the agents
            IntroHeader(dl, ImVec2(o.x + kPad, o.y + kBarH + 16.0f), "STEP 1 OF 2", "Your coding agents",
                        "WARP is required. Choose any additional coding agents.", In(0.0f));

            bool nodeMissing = !IsHere(it[setup::Node].status);
            bool npmPicked = false;
            for (int i = 0; i < setup::Count; i++)
                if (g_introPick[i] && setup::Describe(i).viaNpm && !IsHere(it[i].status)) npmPicked = true;
            bool nodeForced = nodeMissing && npmPicked;

            const float rh = 42.0f;
            float y0 = o.y + kBarH + 80.0f;
            ImGui::SetCursorScreenPos(ImVec2(o.x+kPad,y0));
            ImGui::BeginChild("##agentlist",ImVec2(LW-kPad*2,footY-y0-8),0,ImGuiWindowFlags_NoBackground);
            dl = ImGui::GetWindowDrawList();
            y0 = ImGui::GetCursorScreenPos().y;
            float listW = ImGui::GetContentRegionAvail().x;
            int picks = 0;
            for (int row = 0; row < setup::Count; row++)
            {
                const int i = row == 0 ? setup::Warp : row-1;
                const setup::Info& info = setup::Describe(i);
                setup::Status s = it[i].status;
                bool checking = (s == setup::Status::Checking || s == setup::Status::Unknown);
                bool missing = (s == setup::Status::Missing || s == setup::Status::Failed);
                bool forced = (i == setup::Warp || (i == setup::Node && nodeForced));
                if (!missing) g_introPick[i] = false;
                bool on = forced || g_introPick[i];
                if (on && missing) picks++;

                float ra = In(90.0f + row * 55.0f);
                ImVec2 mn(o.x + kPad + (1.0f - ra) * 10.0f, y0 + row * rh), mx(mn.x + listW, mn.y + rh - 5.0f);
                float cy = (mn.y + mx.y) * 0.5f;

                ImGui::PushID(i);
                ImGui::SetCursorScreenPos(mn);
                ImGui::InvisibleButton("##agent", ImVec2(mx.x - mn.x, mx.y - mn.y));
                bool hov = ImGui::IsItemHovered() && missing && !forced;
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && missing && !forced && !busy) g_introPick[i] = !g_introPick[i];
                float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 16.0f);
                float onA = Anim(ImGui::GetID("##on"), on ? 1.0f : 0.0f, 16.0f);
                ImGui::PopID();

                dl->AddRectFilled(mn, mx, Fade(LerpCol(t.Section, t.Element, hot * 0.7f + onA * 0.3f), ra));
                dl->AddRect(mn, mx, Fade(LerpCol(t.Border, Lighten(t.Border, 0.25f), VMax(hot, onA * 0.6f)), ra));

                // Left: tick box (missing), check (here), or spinner (checking).
                ImVec2 bp(mn.x + 13.0f, cy - 8.0f);
                if (checking) Spinner(dl, ImVec2(bp.x + 8.0f, cy), 5.5f, Fade(t.TextInactive, ra));
                else if (missing) TickBox(dl, bp, onA, hot, ra, forced);
                else DrawGlyph(dl, Glyph::Check, ImVec2(bp.x + 1.0f, cy - 7.0f), ImVec2(bp.x + 15.0f, cy + 7.0f), Fade(t.Text, ra));

                float nx = mn.x + 42.0f;
                Text(dl, g_body, 14.0f, ImVec2(nx, cy - 16.0f), Fade(t.Text, ra), info.name);
                Text(dl, g_mono, 11.0f, ImVec2(nx, cy + 2.0f), Fade(t.TextInactive, ra * 0.85f), info.how);

                // Right: what we found.
                std::string right;
                ImU32 rc = t.TextInactive;
                if (checking) right = "checking";
                else if (missing) { right = forced ? "required" : on ? "will install" : "not installed"; if (on) rc = t.Text; }
                else right = it[i].version.empty() ? "installed" : it[i].version;
                right = Ellipsize(g_mono, 11.5f, right, 150.0f);
                float rw = TextW(g_mono, 11.5f, right.c_str());
                Text(dl, g_mono, 11.5f, ImVec2(mx.x - 14.0f - rw, cy - 7.0f), Fade(rc, ra), right.c_str());
            }

            ImGui::EndChild();
            dl = ImGui::GetWindowDrawList();

            // Footer: what's about to happen, Skip, and Install / Continue.
            float fa = In(420.0f);
            char note[96];
            if (busy) snprintf(note, sizeof(note), "checking this machine...");
            else if (picks > 0) snprintf(note, sizeof(note), "accepts each installer's licence terms");
            else snprintf(note, sizeof(note), "nothing to install");
            std::string nshow = Ellipsize(g_mono, 11.0f, note, LW - kPad * 2.0f - 240.0f);
            Text(dl, g_mono, 11.0f, ImVec2(o.x + kPad, footY + 12.0f), Fade(t.TextInactive, fa), nshow.c_str());

            ImVec2 g1(o.x + LW - kPad, footY + btnH), g0(g1.x - 132.0f, footY);
            ImVec2 s1(g0.x - 8.0f, g1.y), s0(s1.x - 84.0f, footY);
            if (WipeButton("##introskip1", s0, s1, "Skip", fa, false, Glyph::None, false, 13.5f, !busy && warp::WarpInstalled())) FinishIntro();
            char label[32];
            if (picks > 0) snprintf(label, sizeof(label), "Install (%d)", picks);
            else snprintf(label, sizeof(label), "Continue");
            if (WipeButton("##introinstall", g0, g1, label, fa, true, Glyph::None, picks > 0, 13.5f, !busy))
            {
                if (picks > 0)
                {
                    bool want[setup::Count];
                    for (int i = 0; i < setup::Count; i++) want[i] = g_introPick[i];
                    if (nodeForced) want[setup::Node] = true;
                    want[setup::Warp] = !warp::WarpInstalled();
                    setup::Install(want);
                    IntroGo(2);
                }
                else FinishIntro();
            }
        }
        else
        {
            // ---------------------------------------------------- installing
            int queued = 0, finished = 0, failed = 0;
            bool nodeQueued = false;
            for (int i = 0; i < setup::Count; i++)
            {
                setup::Status s = it[i].status;
                bool mine = (s == setup::Status::Waiting || s == setup::Status::Installing ||
                             s == setup::Status::Done || s == setup::Status::Failed);
                if (!mine) continue;
                queued++;
                if (s == setup::Status::Done) finished++;
                if (s == setup::Status::Failed) { finished++; failed++; }
                if (i == setup::Node && (s == setup::Status::Waiting || s == setup::Status::Installing)) nodeQueued = true;
            }
            const char* title = busy ? "Installing" : failed ? "Finished, with problems" : "All set";
            const char* sub = busy ? (nodeQueued ? "Node.js may ask for administrator permission."
                                                 : "This can take a minute or two. Keep the app open.")
                                   : failed ? "You can try again from setup, beside the version number."
                                            : "Everything you picked is ready to launch.";
            IntroHeader(dl, ImVec2(o.x + kPad, o.y + kBarH + 16.0f), "STEP 2 OF 2", title, sub, In(0.0f));

            const float rh = 40.0f;
            float y = o.y + kBarH + 80.0f;
            ImGui::SetCursorScreenPos(ImVec2(o.x+kPad,y));
            ImGui::BeginChild("##installlist",ImVec2(LW-kPad*2,footY-y-8),0,ImGuiWindowFlags_NoBackground);
            dl = ImGui::GetWindowDrawList();
            y = ImGui::GetCursorScreenPos().y;
            float listW = ImGui::GetContentRegionAvail().x;
            int row = 0;
            for (int i = 0; i < setup::Count; i++)
            {
                setup::Status s = it[i].status;
                if (!(s == setup::Status::Waiting || s == setup::Status::Installing ||
                      s == setup::Status::Done || s == setup::Status::Failed)) continue;
                const setup::Info& info = setup::Describe(i);
                float ra = In(90.0f + row * 55.0f);
                ImVec2 mn(o.x + kPad + (1.0f - ra) * 10.0f, y + row * rh), mx(mn.x + listW, mn.y + rh - 5.0f);
                float cy = (mn.y + mx.y) * 0.5f;
                row++;

                bool active = (s == setup::Status::Installing);
                float pulse = active ? 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 4.0f) : 0.0f;
                dl->AddRectFilled(mn, mx, Fade(active ? t.Element : t.Section, ra));
                dl->AddRect(mn, mx, Fade(active ? LerpCol(Lighten(t.Border, 0.2f), t.Accent, pulse * 0.6f) : t.Border, ra));

                ImVec2 ic(mn.x + 21.0f, cy);
                if (s == setup::Status::Installing) Spinner(dl, ic, 5.5f, Fade(t.Text, ra));
                else if (s == setup::Status::Done)
                    DrawGlyph(dl, Glyph::Check, ImVec2(ic.x - 7.0f, ic.y - 7.0f), ImVec2(ic.x + 7.0f, ic.y + 7.0f), Fade(t.Text, ra));
                else if (s == setup::Status::Failed)
                    DrawGlyph(dl, Glyph::Cross, ImVec2(ic.x - 6.0f, ic.y - 6.0f), ImVec2(ic.x + 6.0f, ic.y + 6.0f), Fade(t.Risky, ra));
                else
                    dl->AddRect(ImVec2(ic.x - 4.0f, ic.y - 4.0f), ImVec2(ic.x + 4.0f, ic.y + 4.0f), Fade(t.TextInactive, ra * 0.7f));

                float nx = mn.x + 42.0f, maxW = mx.x - 14.0f - nx;
                Text(dl, g_body, 14.0f, ImVec2(nx, cy - 17.0f), Fade(t.Text, ra), info.name);
                std::string detail;
                ImU32 dc = t.TextInactive;
                if (s == setup::Status::Waiting) detail = "waiting";
                else if (s == setup::Status::Installing) detail = it[i].line.empty() ? "starting..." : it[i].line;
                else if (s == setup::Status::Done) detail = it[i].version.empty() ? "installed" : "installed  " + it[i].version;
                else { detail = it[i].error; dc = t.Risky; }
                detail = Ellipsize(g_mono, 11.0f, detail, maxW);
                Text(dl, g_mono, 11.0f, ImVec2(nx, cy + 2.0f), Fade(dc, ra), detail.c_str());
            }

            ImGui::EndChild();
            dl = ImGui::GetWindowDrawList();

            float fa = In(300.0f);
            char prog[48];
            snprintf(prog, sizeof(prog), "%d of %d done", finished, queued);
            Text(dl, g_mono, 11.0f, ImVec2(o.x + kPad, footY + 12.0f), Fade(t.TextInactive, fa), prog);
            ImVec2 g1(o.x + LW - kPad, footY + btnH), g0(g1.x - 132.0f, footY);
            if (WipeButton("##introfinish", g0, g1, warp::WarpInstalled() ? "Finish" : "Retry setup", fa, true, Glyph::None, true, 13.5f, !busy))
            { if (warp::WarpInstalled()) FinishIntro(); else OpenIntro(1); }
        }

        // Step dots, bottom centre (the welcome has room for them).
        if (g_introStep == 0)
        {
            float cx = o.x + LW * 0.5f, dy = o.y + LH - 26.0f;
            for (int k = 0; k < 3; k++)
            {
                float on = (k == g_introStep) ? 1.0f : 0.0f;
                float w = 6.0f + 10.0f * on;
                float x = cx - 22.0f + k * 14.0f + (k > g_introStep ? 10.0f : 0.0f);
                dl->AddRectFilled(ImVec2(x, dy), ImVec2(x + w, dy + 4.0f), Fade(on > 0.5f ? t.Text : t.Border, a));
            }
        }
    }

    // ================================================================ chat: content
    Glyph ToolGlyph(const std::string& n)
    {
        if (n == "Bash" || n == "PowerShell") return Glyph::Terminal;
        if (n == "Read") return Glyph::Eye;
        if (n == "Write" || n == "Edit" || n == "MultiEdit" || n == "NotebookEdit") return Glyph::Code;
        if (n == "Glob" || n == "Grep") return Glyph::Search;
        if (n == "Patch") return Glyph::Code;
        if (n == "List") return Glyph::Folder;
        if (n == "WebFetch" || n == "WebSearch" || n == "Webfetch" || n == "Websearch") return Glyph::Globe;
        if (n == "Task" || n == "Agent") return Glyph::Users;
        if (n == "TodoWrite" || n == "Todowrite" || n == "Todoread") return Glyph::List;
        return Glyph::Wrench;
    }

    // Directional isolates are render-only. Inline code must not change the
    // paragraph direction or pull adjacent punctuation into its Latin run.
    // Unicode UAX #9 section 2.4: https://unicode.org/reports/tr9/#Explicit_Directional_Isolates
    std::string CleanInline(const std::string& s)
    {
        std::string out;
        out.reserve(s.size());
        bool isolate = false;
#ifdef ABLITERATED_I18N
        isolate = i18n::HasRTL(s);
#endif
        for (size_t i = 0; i < s.size();)
        {
            if (s[i] == '`')
            {
                size_t length = 1;
                while (i + length < s.size() && s[i + length] == '`') ++length;
                const std::string delimiter(length, '`');
                size_t begin = i + length, end = begin;
                while ((end = s.find(delimiter, end)) != std::string::npos)
                {
                    if ((end == 0 || s[end-1] != '`') &&
                        (end + length == s.size() || s[end+length] != '`')) break;
                    ++end;
                }
                // During streaming, close the display isolate at the line end.
                const bool closed = end != std::string::npos;
                if (!closed) end = s.size();
                if (isolate) out += "\xE2\x81\xA8"; // FSI
                out.append(s, begin, end - begin);
                if (isolate) out += "\xE2\x81\xA9"; // PDI
                i = closed ? end + length : end;
                continue;
            }
            if ((s[i] == '*' || s[i] == '_') && i + 1 < s.size() && s[i+1] == s[i])
            { i += 2; continue; }
            out += s[i++];
        }
        return out;
    }

    float CodeBlock(ImDrawList* dl, ImVec2 p, float w, const std::string& code, float a, ImGuiID id)
    {
        const Theme& t = theme();
        const float pad = 12.0f, size = 12.5f;
        float textWidth = w - pad * 2.0f;
#ifdef ABLITERATED_I18N
        // Right-aligned Persian comments must not sit under the copy button.
        if (i18n::HasRTL(code)) textWidth = VMax(1.0f, textWidth - TextW(g_mono, 11.0f, "copied") - 24.0f);
#endif
        float th = TextSize(g_mono, size, textWidth, code.c_str()).y;
        float h = th + pad * 2.0f;
        ImVec2 mn = p, mx(p.x + w, p.y + h);
        dl->AddRectFilled(mn, mx, Fade(t.Element, a));
        dl->AddRect(mn, mx, Fade(t.Border, a));
        Wrapped(dl, g_mono, size, ImVec2(mn.x + pad, mn.y + pad), textWidth, Fade(t.Text, a), code.c_str());

        // Copy, top right.
        bool copied = (g_copiedId == id) && (ImGui::GetTime() - g_copiedAt < 1.4);
        const char* lbl = copied ? "copied" : "copy";
        float lw = TextW(g_mono, 11.0f, lbl);
        ImVec2 bmn(mx.x - lw - 16.0f, mn.y + 6.0f), bmx(mx.x - 6.0f, mn.y + 24.0f);
        ImGui::SetCursorScreenPos(bmn);
        ImGui::PushID((int)id);
        ImGui::InvisibleButton("##copy", ImVec2(bmx.x - bmn.x, bmx.y - bmn.y));
        bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { ImGui::SetClipboardText(code.c_str()); g_copiedId = id; g_copiedAt = ImGui::GetTime(); }
        ImGui::PopID();
        dl->AddRectFilled(bmn, bmx, Fade(hov ? t.ElementHover : t.Section, a));
        Text(dl, g_mono, 11.0f, ImVec2(bmn.x + 5.0f, bmn.y + 2.0f), Fade(hov || copied ? t.Text : t.TextInactive, a), lbl);
        return h;
    }

    float Prose(ImDrawList* dl, ImVec2 p, float w, const std::string& text, float a, ImGuiID baseId)
    {
        const Theme& t = theme();
        float y = p.y;
        const float size = 15.0f, lineGap = 5.0f;
        size_t i = 0;
        int codeIndex = 0;
        bool first = true;
        while (i <= text.size())
        {
            size_t nl = text.find('\n', i);
            if (nl == std::string::npos) nl = text.size();
            std::string line = text.substr(i, nl - i);
            i = nl + 1;

            if (line.compare(0, 3, "```") == 0)
            {
                // Collect until the closing fence (or the end, mid-stream).
                std::string code;
                while (i <= text.size())
                {
                    size_t n2 = text.find('\n', i);
                    if (n2 == std::string::npos) n2 = text.size();
                    std::string l2 = text.substr(i, n2 - i);
                    i = n2 + 1;
                    if (l2.compare(0, 3, "```") == 0) break;
                    if (!code.empty()) code += '\n';
                    code += l2;
                    if (n2 >= text.size()) break;
                }
                if (!first) y += 4.0f;
                y += CodeBlock(dl, ImVec2(p.x, y), w, code, a, baseId * 31u + (ImGuiID)(codeIndex++)) + 8.0f;
                first = false;
                continue;
            }

            if (line.empty()) { if (!first) y += 6.0f; if (nl >= text.size()) break; continue; }

            ImFont* f = g_body;
            float sz = size;
            float indent = 0.0f;
            std::string marker;
            bool quote = false;
            ImU32 col = Fade(t.Text, a);
            std::string body = line;

            size_t hashes = 0;
            while (hashes < body.size() && body[hashes] == '#') hashes++;
            if (hashes > 0 && hashes <= 4 && hashes < body.size() && body[hashes] == ' ')
            {
                f = g_semi; sz = hashes == 1 ? 18.0f : hashes == 2 ? 16.0f : 15.0f;
                body = body.substr(hashes + 1);
                if (!first) y += 6.0f;
            }
            else if (body.size() > 2 && (body[0] == '-' || body[0] == '*') && body[1] == ' ')
            {
                marker = "\xE2\x80\xA2";
                indent = 18.0f;
                body = body.substr(2);
            }
            else if (body.size() > 2 && body[0] == '>' && body[1] == ' ')
            {
                body = body.substr(2);
                indent = 14.0f; quote = true;
                col = Fade(t.TextInactive, a);
            }
            else
            {
                // "12. " numbered lists keep their number, hung like a bullet.
                size_t d = 0;
                while (d < body.size() && body[d] >= '0' && body[d] <= '9') d++;
                if (d > 0 && d + 1 < body.size() && body[d] == '.' && body[d + 1] == ' ')
                {
                    marker = body.substr(0, d + 1);
                    indent = VMax(22.0f, TextW(g_body, size, marker.c_str()) + 8.0f);
                    body = body.substr(d + 2);
                }
            }

            std::string clean = CleanInline(body);
            bool rtl = false;
#ifdef ABLITERATED_I18N
            if (i18n::Ready() && i18n::HasRTL(clean))
                rtl = i18n::LayoutText(clean, sz, w - indent)->lines.front().rtl;
#endif
            if (!marker.empty())
            {
                float mx = rtl ? p.x + w - TextW(g_body, size, marker.c_str()) - 4.0f : p.x;
                Text(dl, g_body, size, ImVec2(mx, y), col, marker.c_str());
            }
            float h = Wrapped(dl, f, sz, ImVec2(p.x + (rtl ? 0.0f : indent), y), w - indent, col, clean.c_str());
            if (quote) {
                float qx = rtl ? p.x + w - 4.0f : p.x + 2.0f;
                dl->AddRectFilled(ImVec2(qx, y), ImVec2(qx + 2.0f, y + h), Fade(t.Border, a));
            }
            y += h + lineGap;
            first = false;
            if (nl >= text.size()) break;
        }
        return y - p.y;
    }

    // Tool call card: one line collapsed; expands to show the input and result,
    // and opens itself with the agent's choices when it asks permission.
    float ToolCard(ImDrawList* dl, ImVec2 p, float w, chat::Block& b, float a, ImGuiID id)
    {
        const Theme& t = theme();
        const float headH = 34.0f;
        bool pending = (b.perm == chat::Perm::Pending);
        ImGui::PushID((int)id);

        // Header (click to expand).
        ImGui::SetCursorScreenPos(p);
        ImGui::InvisibleButton("##hdr", ImVec2(w, headH));
        bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) b.expanded = !b.expanded;
        float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 16.0f);
        float ex = Anim(ImGui::GetID("##ex"), b.expanded ? 1.0f : 0.0f, 14.0f);

        // Body content, measured first so the card can animate open to it.
        const float pad = 12.0f, csz = 12.0f;
        float innerW = w - pad * 2.0f;
        std::string detail = b.detail.empty() ? b.summary : b.detail;
        float dh = detail.empty() ? 0.0f : TextSize(g_mono, csz, innerW, detail.c_str()).y;
        float rh = b.result.empty() ? 0.0f : TextSize(g_mono, csz, innerW, b.result.c_str()).y;
        const float maxPart = 260.0f;
        dh = VMin(dh, maxPart); rh = VMin(rh, maxPart);
        float permH = pending ? 78.0f : 0.0f;
        float bodyH = pad + (dh > 0 ? dh + 10.0f : 0.0f) + (rh > 0 ? 16.0f + rh + 10.0f : 0.0f) + permH;
        float h = headH + bodyH * EaseF(Ease::OutCubic, ex);

        ImVec2 mn = p, mx(p.x + w, p.y + h);
        float pulse = pending ? 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 4.0f) : 0.0f;
        dl->AddRectFilled(mn, mx, Fade(LerpCol(t.Section, t.Element, hot * 0.6f), a));
        ImU32 border = pending ? LerpCol(Lighten(t.Border, 0.3f), t.Accent, pulse) : LerpCol(t.Border, Lighten(t.Border, 0.2f), hot);
        dl->AddRect(mn, mx, Fade(border, a));

        // Status mark.
        ImVec2 sc(mn.x + 17.0f, mn.y + headH * 0.5f);
        if (pending)                DrawGlyph(dl, Glyph::Info, ImVec2(sc.x - 7, sc.y - 7), ImVec2(sc.x + 7, sc.y + 7), Fade(t.Accent, a));
        else if (!b.done)           Spinner(dl, sc, 5.5f, Fade(t.Text, a));
        else if (b.error)           DrawGlyph(dl, Glyph::Cross, ImVec2(sc.x - 6, sc.y - 6), ImVec2(sc.x + 6, sc.y + 6), Fade(t.Risky, a));
        else                        DrawGlyph(dl, Glyph::Check, ImVec2(sc.x - 6, sc.y - 6), ImVec2(sc.x + 6, sc.y + 6), Fade(t.TextInactive, a));

        float x = mn.x + 34.0f;
        DrawGlyph(dl, ToolGlyph(b.toolName), ImVec2(x, sc.y - 7.0f), ImVec2(x + 14.0f, sc.y + 7.0f), Fade(t.TextInactive, a));
        x += 22.0f;
        Text(dl, g_body, 13.5f, ImVec2(x, sc.y - 8.0f), Fade(t.Text, a), b.toolName.c_str());
        x += TextW(g_body, 13.5f, b.toolName.c_str()) + 10.0f;

        const char* tag = b.perm == chat::Perm::Allowed ? "allowed" : b.perm == chat::Perm::Denied ? "denied" : "";
        float tagW = tag[0] ? TextW(g_mono, 11.0f, tag) + 12.0f : 0.0f;
        float chevX = mx.x - 20.0f;
        std::string sum = Ellipsize(g_mono, 12.0f, b.summary, chevX - 10.0f - tagW - x);
        Text(dl, g_mono, 12.0f, ImVec2(x, sc.y - 7.0f), Fade(t.TextInactive, a), sum.c_str());
        if (tag[0])
            Text(dl, g_mono, 11.0f, ImVec2(chevX - 10.0f - tagW + 6.0f, sc.y - 6.0f),
                 Fade(b.perm == chat::Perm::Denied ? t.Risky : t.TextInactive, a), tag);

        // Chevron: right when closed, down when open.
        float ang = ex * 1.5707963f;
        auto R = [&](float lx, float ly) { return ImVec2(chevX + lx * cosf(ang) - ly * sinf(ang), sc.y + lx * sinf(ang) + ly * cosf(ang)); };
        dl->AddLine(R(-2.5f, -4.5f), R(2.5f, 0.0f), Fade(t.TextInactive, a), 1.3f);
        dl->AddLine(R(2.5f, 0.0f), R(-2.5f, 4.5f), Fade(t.TextInactive, a), 1.3f);

        // Body, revealed as the card opens.
        if (ex > 0.01f)
        {
            ImVec2 bmn(mn.x + 1.0f, mn.y + headH), bmx(mx.x - 1.0f, mx.y - 1.0f);
            dl->PushClipRect(bmn, bmx, true);
            float by = mn.y + headH;
            dl->AddLine(ImVec2(mn.x, by), ImVec2(mx.x, by), Fade(t.Border, a));
            by += pad;
            float ba = a * Clamp01(ex * 1.4f - 0.2f);
            if (dh > 0)
            {
                dl->PushClipRect(ImVec2(mn.x, by), ImVec2(mx.x, by + dh), true);
                Wrapped(dl, g_mono, csz, ImVec2(mn.x + pad, by), innerW, Fade(t.TextInactive, ba), detail.c_str());
                dl->PopClipRect();
                by += dh + 10.0f;
            }
            if (rh > 0)
            {
                Caps(dl, ImVec2(mn.x + pad, by), b.error ? "ERROR" : "RESULT", ba);
                by += 16.0f;
                dl->PushClipRect(ImVec2(mn.x, by), ImVec2(mx.x, by + rh), true);
                Wrapped(dl, g_mono, csz, ImVec2(mn.x + pad, by), innerW, Fade(b.error ? t.Risky : t.Text, ba), b.result.c_str());
                dl->PopClipRect();
                by += rh + 10.0f;
            }
            dl->PopClipRect();

            if (pending && ex > 0.6f)
            {
                char q[160];
                snprintf(q, sizeof(q), "Allow %s to use %s?", AgentName(), b.toolName.c_str());
                Text(dl, g_body, 13.5f, ImVec2(mn.x + pad, by), Fade(t.Text, ba), q);
                if (!b.permText.empty())
                {
                    std::string pt = Ellipsize(g_body, 12.5f, b.permText, innerW);
                    Text(dl, g_body, 12.5f, ImVec2(mn.x + pad, by + 18.0f), Fade(t.TextInactive, ba), pt.c_str());
                }
                // One button per choice the agent offers; the first "allow" is primary.
                const float bh2 = 28.0f, byy = by + 40.0f;
                float bx = mn.x + pad;
                bool primaryUsed = false;
                int picked = -1;
                for (int oi = 0; oi < (int)b.permOptions.size(); oi++)
                {
                    const chat::PermOption& po = b.permOptions[oi];
                    bool allowKind = po.kind.compare(0, 5, "allow") == 0;
                    bool primary = allowKind && !primaryUsed;
                    primaryUsed |= primary;
                    float bw = VMax(84.0f, TextW(g_body, 13.0f, po.name.c_str()) + 32.0f);
                    char bid[24]; snprintf(bid, sizeof(bid), "##perm%d", oi);
                    if (WipeButton(bid, ImVec2(bx, byy), ImVec2(bx + bw, byy + bh2), po.name.c_str(), ba, primary,
                                   Glyph::None, false, 13.0f))
                        picked = oi;
                    bx += bw + 8.0f;
                }
                if (picked >= 0) chat::Respond(b.permId, picked);
            }
        }

        ImGui::PopID();
        return h;
    }

    // "working" / "thinking" with three dots that rise in turn.
    float Working(ImDrawList* dl, ImVec2 p, float a, bool thinking)
    {
        const Theme& t = theme();
        for (int i = 0; i < 3; i++)
        {
            float ph = (float)ImGui::GetTime() * 5.0f - i * 0.7f;
            float k = 0.5f + 0.5f * sinf(ph);
            dl->AddRectFilled(ImVec2(p.x + i * 9.0f, p.y + 7.0f - k * 3.0f), ImVec2(p.x + i * 9.0f + 5.0f, p.y + 12.0f - k * 3.0f),
                              Fade(t.Text, a * (0.35f + 0.65f * k)));
        }
        Text(dl, g_mono, 12.0f, ImVec2(p.x + 34.0f, p.y + 2.0f), Fade(t.TextInactive, a), thinking ? "thinking" : "working");
        return 22.0f;
    }

    std::string MessageCopyText(const chat::Message& message)
    {
        if (message.role != chat::Message::Assistant) return message.text;
        std::string text;
        for (const auto& block : message.blocks)
            if (block.kind == chat::Block::Text && !block.text.empty())
            {
                if (!text.empty()) text += '\n';
                text += block.text;
            }
        return text;
    }

    void MessageTextMenu(const chat::Message& message, int index)
    {
        // Keep the formatted chat intact; a snapshot allows selecting raw text
        // even while the assistant continues streaming the original message.
        static std::vector<char> snapshot;
        if (ImGui::BeginItemTooltip())
        {
            ImGui::TextUnformatted("Right-click to select or copy text");
            ImGui::EndTooltip();
        }
        ImGui::PushID(index);
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        {
            const std::string text = MessageCopyText(message);
            snapshot.assign(text.begin(), text.end()); snapshot.push_back(0);
            ImGui::OpenPopup("Select / copy text");
        }
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowSize(ImVec2(VMin(650.0f, display.x - 30), VMin(360.0f, display.y - 30)));
        if (ImGui::BeginPopup("Select / copy text"))
        {
            if (snapshot.empty()) snapshot.push_back(0);
            if (ImGui::Button("Copy all")) ImGui::SetClipboardText(snapshot.data());
            ImGui::SameLine();
            ImGui::TextUnformatted("Drag to select; Ctrl+C to copy");
#ifdef ABLITERATED_I18N
            i18n::InputTextMultiline("##messagecopy", snapshot.data(), snapshot.size(), ImGui::GetContentRegionAvail(), ImGuiInputTextFlags_ReadOnly);
#else
            ImGui::InputTextMultiline("##messagecopy", snapshot.data(), snapshot.size(), ImGui::GetContentRegionAvail(), ImGuiInputTextFlags_ReadOnly);
#endif
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    // The scrolling area spans the main pane (so its scrollbar sits at the
    // edge); the conversation is a `colW` column centred in it.
    void Messages(ImVec2 mn, ImVec2 mx, float viewA, float colW)
    {
        const Theme& t = theme();
        chat::State& st = chat::Get();

        ImGui::SetCursorScreenPos(mn);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ImGui::ColorConvertU32ToFloat4(t.Border));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ImGui::ColorConvertU32ToFloat4(Lighten(t.Border, 0.2f)));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ImGui::ColorConvertU32ToFloat4(t.TextInactive));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::BeginChild("##msgs", ImVec2(mx.x - mn.x, mx.y - mn.y), 0, ImGuiWindowFlags_NoBackground);
        bool stick = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 30.0f;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float full = ImGui::GetWindowWidth();
        float w = VMin(colW, full - 28.0f);                     // room for the scrollbar
        ImVec2 o = ImGui::GetCursorScreenPos();
        o.x = floorf(ImGui::GetWindowPos().x + (full - w) * 0.5f);
        float dt = Dt();

        ImGui::SetCursorScreenPos(o);
        ImGui::Dummy(ImVec2(w, 14.0f));
        for (size_t mi = 0; mi < st.msgs.size(); mi++)
        {
            chat::Message& m = st.msgs[mi];
            m.appear = theme().Animations ? Approach(m.appear, 1.0f, 9.0f, dt) : 1.0f;
            float e = EaseF(Ease::OutCubic, m.appear);
            float a = e * viewA;
            ImVec2 p = ImGui::GetCursorScreenPos();
            p.y += (1.0f - e) * 10.0f;
            float h = 0.0f;

            if (m.role == chat::Message::User)
            {
                // A full-width block across the column, the way an agent harness
                // shows the prompt a turn answers.
                const float pad = 14.0f, size = 14.0f;
                float tw = w - pad * 2.0f;
                ImVec2 ts = TextSize(g_body, size, tw, m.text.c_str());
                float extra = m.attachments.empty() ? 0.0f : 24.0f;
                float bh = VMax(ts.y, size) + pad * 2.0f - 2.0f + extra;
                ImVec2 bmn(o.x, p.y), bmx(o.x + w, p.y + bh);
                dl->AddRectFilled(bmn, bmx, Fade(t.Element, a));
                dl->AddRect(bmn, bmx, Fade(Lighten(t.Border, 0.15f), a));
                Wrapped(dl, g_body, size, ImVec2(bmn.x + pad, bmn.y + pad - 1.0f), tw, Fade(t.Text, a), m.text.c_str());
                if (!m.attachments.empty())
                {
                    char att[48];
                    snprintf(att, sizeof(att), "%d image%s attached", (int)m.attachments.size(), m.attachments.size() == 1 ? "" : "s");
                    Text(dl, g_mono, 11.0f, ImVec2(bmn.x + pad, bmx.y - pad - 12.0f), Fade(t.TextInactive, a), att);
                }
                h = bh;
            }
            else if (m.role == chat::Message::Notice)
            {
                float tw = TextW(g_mono, 11.5f, m.text.c_str());
                if (tw > w) tw = w;
                float x = o.x + (w - tw) * 0.5f;
                h = Wrapped(dl, g_mono, 11.5f, ImVec2(x, p.y), w, Fade(m.error ? t.Risky : t.TextInactive, a), m.text.c_str());
            }
            else
            {
                // Assistant turn: a small label, then its blocks in order.
                std::string who = AgentName();
                for (auto& c : who) c = (char)toupper((unsigned char)c);
                Caps(dl, ImVec2(o.x, p.y), who.c_str(), a);
                float y = p.y + 18.0f;
                for (size_t bi = 0; bi < m.blocks.size(); bi++)
                {
                    chat::Block& b = m.blocks[bi];
                    ImGuiID id = (ImGuiID)(mi * 131 + bi + 1);
                    if (b.kind == chat::Block::Text)
                    {
                        if (b.text.empty()) continue;
                        y += Prose(dl, ImVec2(o.x, y), w, b.text, a, id) + 4.0f;
                    }
                    else if (b.kind == chat::Block::Tool)
                        y += ToolCard(dl, ImVec2(o.x, y), w, b, a, id) + 8.0f;
                }
                h = y - p.y;
            }

            ImGui::SetCursorScreenPos(ImVec2(o.x, p.y));
            ImGui::Dummy(ImVec2(w, h + 16.0f));
            MessageTextMenu(m, int(mi));
        }

        // Working indicator, while nothing is visibly streaming.
        if (st.busy)
        {
            bool streamingText = !st.msgs.empty() && st.msgs.back().role == chat::Message::Assistant &&
                                 !st.msgs.back().blocks.empty() && st.msgs.back().blocks.back().kind == chat::Block::Text &&
                                 !st.thinking;
            if (!streamingText)
            {
                ImGui::SetCursorScreenPos(ImVec2(o.x, ImGui::GetCursorScreenPos().y));
                ImVec2 p = ImGui::GetCursorScreenPos();
                float h = Working(dl, p, viewA, st.thinking);
                ImGui::Dummy(ImVec2(w, h + 10.0f));
            }
        }
        else if (st.running && !st.ready)
        {
            ImGui::SetCursorScreenPos(ImVec2(o.x, ImGui::GetCursorScreenPos().y));
            ImVec2 p = ImGui::GetCursorScreenPos();
            Spinner(dl, ImVec2(p.x + 6.0f, p.y + 8.0f), 5.0f, Fade(t.TextInactive, viewA));
            char starting[64];
            snprintf(starting, sizeof(starting), "starting %s", AgentCrumb());
            Text(dl, g_mono, 12.0f, ImVec2(p.x + 20.0f, p.y + 1.0f), Fade(t.TextInactive, viewA), starting);
            ImGui::Dummy(ImVec2(w, 30.0f));
        }

        if ((st.revision != g_lastRev && stick) || g_forceScroll) ImGui::SetScrollHereY(1.0f);
        g_lastRev = st.revision;
        g_forceScroll = false;

        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(4);
    }

    // ================================================================ chat: composer
    // Puts `text` in the composer (replacing it, or appended) and focuses it.
    void ComposerSet(const std::string& text, bool append)
    {
        std::string next = append ? std::string(g_input) + text : text;
        g_input = next;
        g_pending = next;
        g_pendingSet = true;
        g_focusInput = true;
    }

    enum class ComposerEdit { None, Cut, Paste, SelectAll };
    ComposerEdit g_composerEdit = ComposerEdit::None;
    int g_compSelectionStart = 0, g_compSelectionEnd = 0;
    std::string g_compPaste;

    int ComposeCallback(ImGuiInputTextCallbackData* d)
    {
        if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
        {
            g_input.resize(d->BufTextLen);
            d->Buf = g_input.data();
            return 0;
        }
        if (d->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
        {
            // Clipboard newlines also pass through this filter. Only an actual
            // unmodified Enter key may send; pasted text must remain verbatim.
            const auto& io = ImGui::GetIO();
            if (d->EventChar == '\n' && !io.KeyShift && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper &&
                (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
            { g_enterHit = true; return 1; }
            return 0;
        }
        if (g_pendingSet)
        {
            d->DeleteChars(0, d->BufTextLen);
            d->InsertChars(0, g_pending.c_str());
            g_pendingSet = false;
        }
        if (g_composerEdit == ComposerEdit::SelectAll)
            d->SelectAll();
        else if (g_composerEdit == ComposerEdit::Cut || g_composerEdit == ComposerEdit::Paste)
        {
            int start = VMin(g_compSelectionStart, g_compSelectionEnd);
            int end = VMax(g_compSelectionStart, g_compSelectionEnd);
            start = VMax(0, VMin(start, d->BufTextLen));
            end = VMax(start, VMin(end, d->BufTextLen));
            d->DeleteChars(start, end - start);
            if (g_composerEdit == ComposerEdit::Paste)
            {
                size_t count = g_compPaste.size();
                d->InsertChars(start, g_compPaste.data(), g_compPaste.data() + count);
            }
        }
        g_composerEdit = ComposerEdit::None;
        g_compSelectionStart = d->SelectionStart;
        g_compSelectionEnd = d->SelectionEnd;
        return 0;
    }

    bool PasteClipboardImage();

    void ComposerContextMenu(bool canType)
    {
        if (!ImGui::BeginPopupContextItem("##composemenu")) return;
        int start = VMax(0, VMin(g_compSelectionStart, g_compSelectionEnd));
        int end = VMin(int(g_input.size()), VMax(g_compSelectionStart, g_compSelectionEnd));
        bool selected = end > start;
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, selected))
            ImGui::SetClipboardText(std::string(g_input.c_str() + start, end - start).c_str());
        if (ImGui::MenuItem("Cut", "Ctrl+X", false, canType && selected))
        {
            ImGui::SetClipboardText(std::string(g_input.c_str() + start, end - start).c_str());
            g_composerEdit = ComposerEdit::Cut; g_focusInput = true;
        }
        if (ImGui::MenuItem("Paste", "Ctrl+V", false, canType))
        {
            const char* text = ImGui::GetClipboardText();
            if (text && *text)
            { g_compPaste = text; g_composerEdit = ComposerEdit::Paste; g_focusInput = true; }
            PasteClipboardImage();
        }
        if (ImGui::MenuItem("Select all", "Ctrl+A", false, g_input[0] != 0))
        { g_composerEdit = ComposerEdit::SelectAll; g_focusInput = true; }
        ImGui::EndPopup();
    }

    // ------------------------------------------------------- image attachments
    // Pulls a PNG off the clipboard. Windows prefers a raw CF_PNG blob and
    // falls back to CF_BITMAP via WIC; Linux tries wl-paste then xclip.
    bool PasteClipboardImage()
    {
        std::vector<unsigned char> png = platform::ClipboardImagePng();
        if (png.empty()) return false;
        chat::Attachment a;
        a.mime = "image/png";
        a.bytes = std::move(png);
        g_pendingAtts.push_back(std::move(a));
        return true;
    }

    // Reads an image file as-is (no re-encode) when its extension is one the
    // target protocols accept. Cap at 20 MB so a mis-dropped giant file never
    // stalls the UI.
    bool AttachFromFile(const std::string& path)
    {
        std::string lower = path;
        for (auto& c : lower) c = (char)tolower((unsigned char)c);
        auto ends = [&](const char* ext) -> bool {
            size_t n = strlen(ext);
            return lower.size() > n && lower.compare(lower.size() - n, n, ext) == 0;
        };
        std::string mime;
        if      (ends(".png"))                  mime = "image/png";
        else if (ends(".jpg") || ends(".jpeg")) mime = "image/jpeg";
        else if (ends(".webp"))                 mime = "image/webp";
        else if (ends(".gif"))                  mime = "image/gif";
        else return false;

        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        std::streamoff n = f.tellg();
        if (n <= 0 || n > 20 * 1024 * 1024) return false;
        f.seekg(0, std::ios::beg);
        chat::Attachment a;
        a.mime = std::move(mime);
        a.bytes.resize((size_t)n);
        f.read((char*)a.bytes.data(), n);
        if (!f) return false;
        g_pendingAtts.push_back(std::move(a));
        return true;
    }

    std::string FirstLineOf(const std::string& s)
    {
        size_t nl = s.find('\n');
        return nl == std::string::npos ? s : s.substr(0, nl);
    }

    bool ContainsNoCase(const std::string& hay, const char* needle)
    {
        std::string h = hay, n = needle;
        for (auto& c : h) c = (char)tolower((unsigned char)c);
        for (auto& c : n) c = (char)tolower((unsigned char)c);
        return h.find(n) != std::string::npos;
    }

    // Commands matching what's typed after "/": prefix matches first, then any
    // that merely contain it.
    std::vector<int> SlashMatches(const chat::State& st, const char* typed)
    {
        std::vector<int> pre, mid;
        size_t n = strlen(typed);
        for (int i = 0; i < (int)st.commands.size(); i++)
        {
            const std::string& name = st.commands[i].name;
            if (strncasecmp(name.c_str(), typed, n) == 0) pre.push_back(i);
            else if (n > 0 && ContainsNoCase(name, typed)) mid.push_back(i);
        }
        pre.insert(pre.end(), mid.begin(), mid.end());
        return pre;
    }

    // The command list, in its own top-level window above the composer so it
    // draws over the messages and takes clicks. Returns a clicked command's
    // index into st.commands, or -1.
    int SlashPopup(const chat::State& st, const std::vector<int>& m, ImVec2 anchor, float w, float a)
    {
        const Theme& t = theme();
        const int maxRows = 8;
        const float rh = 30.0f, footH = 24.0f;
        int rows = VMin((int)m.size(), maxRows);
        if (g_slashSel < g_slashTop) g_slashTop = g_slashSel;
        if (g_slashSel >= g_slashTop + rows) g_slashTop = g_slashSel - rows + 1;
        g_slashTop = VMax(0, VMin(g_slashTop, (int)m.size() - rows));

        float h = rows * rh + footH + 2.0f;
        ImGui::SetNextWindowPos(ImVec2(anchor.x, anchor.y - h - 6.0f));
        ImGui::SetNextWindowSize(ImVec2(w, h));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##slash", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoScrollWithMouse);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 o = ImGui::GetWindowPos();
        dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), Fade(t.Section, a));
        dl->AddRect(o, ImVec2(o.x + w, o.y + h), Fade(Lighten(t.Border, 0.15f), a));

        int clicked = -1;
        float nameW = 0.0f;
        for (int r = 0; r < rows; r++)
            nameW = VMax(nameW, TextW(g_mono, 12.5f, ("/" + st.commands[m[g_slashTop + r]].name).c_str()));
        nameW = VMin(nameW, w * 0.45f);

        for (int r = 0; r < rows; r++)
        {
            int k = g_slashTop + r;
            const chat::Command& c = st.commands[m[k]];
            ImVec2 rmn(o.x + 1.0f, o.y + 1.0f + r * rh), rmx(o.x + w - 1.0f, rmn.y + rh);
            ImGui::SetCursorScreenPos(rmn);
            ImGui::PushID(k);
            ImGui::InvisibleButton("##cmd", ImVec2(rmx.x - rmn.x, rh));
            if (ImGui::IsItemHovered() && (ImGui::GetIO().MouseDelta.x != 0.0f || ImGui::GetIO().MouseDelta.y != 0.0f))
                g_slashSel = k;
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) clicked = m[k];
            ImGui::PopID();

            bool sel = (k == g_slashSel);
            if (sel)
            {
                dl->AddRectFilled(rmn, rmx, Fade(t.Element, a));
                dl->AddRectFilled(rmn, ImVec2(rmn.x + 2.0f, rmx.y), Fade(t.Accent, a));
            }
            float cy = rmn.y + rh * 0.5f;
            std::string name = Ellipsize(g_mono, 12.5f, "/" + c.name, nameW);
            Text(dl, g_mono, 12.5f, ImVec2(rmn.x + 14.0f, cy - 7.5f), Fade(sel ? t.Text : LerpCol(t.TextInactive, t.Text, 0.7f), a), name.c_str());
            float dx = rmn.x + 14.0f + nameW + 18.0f;
            std::string desc = c.hint.empty() ? c.desc : c.hint + "   " + c.desc;
            desc = Ellipsize(g_body, 12.5f, FirstLineOf(desc), rmx.x - 12.0f - dx);
            Text(dl, g_body, 12.5f, ImVec2(dx, cy - 8.0f), Fade(t.TextInactive, a), desc.c_str());
        }

        // Footer: how many, and the keys.
        float fy = o.y + 1.0f + rows * rh;
        dl->AddLine(ImVec2(o.x, fy + 0.5f), ImVec2(o.x + w, fy + 0.5f), Fade(t.Border, a));
        char info[64];
        snprintf(info, sizeof(info), "%d command%s", (int)m.size(), m.size() == 1 ? "" : "s");
        Text(dl, g_mono, 11.0f, ImVec2(o.x + 14.0f, fy + 6.0f), Fade(t.TextInactive, a * 0.8f), info);
        const char* keys = "up/down  enter to pick  esc";
        Text(dl, g_mono, 11.0f, ImVec2(o.x + w - 14.0f - TextW(g_mono, 11.0f, keys), fy + 6.0f), Fade(t.TextInactive, a * 0.8f), keys);

        if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.0f)
            g_slashSel = VMax(0, VMin((int)m.size() - 1, g_slashSel - (int)ImGui::GetIO().MouseWheel));

        ImGui::End();
        ImGui::PopStyleVar(2);
        return clicked;
    }

    // Sends a message, or runs one of the app's own commands (offered to ACP
    // agents, see AddLocalCommands), which never reach the agent.
    void Submit(const std::string& msg, const std::vector<chat::Attachment>& atts)
    {
        if (!IsClaude() && msg == "/new") { StartChat(); return; }
        if (!IsClaude() && msg == "/sessions") { g_sideTab = 1; g_historyFor = -1; return; }
        if (chat::Get().backend == chat::Backend::DeepSeek && !atts.empty()) {
            // Keep the draft and images: headless has no image transport.
            ComposerSet(msg, false);
            g_pendingAtts = atts;
            chat::Send(msg, atts); // visible explanation, no backend request
            return;
        }
        chat::Send(msg, atts);
        g_forceScroll = true;
    }

    // A velo dropdown in its own small child (so its popup and animation IDs
    // are scoped), advancing `x`. `prefix` is put in front of every label.
    void Picker(ImDrawList* dl, float& x, float y, const char* id, const std::vector<chat::Choice>& list,
                const std::string& cur, float pw, void (*choose)(const std::string&), float a, const char* prefix)
    {
        const Theme& t = theme();
        if (list.empty())
        {
            // An ACP agent's lists arrive with its session.
            if (!chat::Get().ready)
            {
                Text(dl, g_mono, 11.5f, ImVec2(x + 6.0f, y + 8.0f), Fade(t.TextInactive, a), "...");
                x += 36.0f;
            }
            return;
        }
        std::vector<std::string> labels;
        for (const auto& c : list) labels.push_back(prefix ? std::string(prefix) + c.name : c.name);
        std::vector<const char*> names;
        for (const auto& l : labels) names.push_back(l.c_str());
        int idx = -1;
        for (size_t i = 0; i < list.size(); i++) if (list[i].value == cur) idx = (int)i;
        std::string placeholder = std::string(prefix ? prefix : "") + (cur.empty() ? "default" : cur);

        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * a);
        ImGui::BeginChild(id, ImVec2(pw, 30.0f), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
        int before = idx;
        if (Dropdown(id, &idx, names.data(), (int)names.size(), placeholder.c_str()) && idx != before && idx >= 0)
            choose(list[(size_t)idx].value);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        x += pw + 8.0f;
    }

    void Composer(ImVec2 mn, ImVec2 mx, float a)
    {
        const Theme& t = theme();
        chat::State& st = chat::Get();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // One card: pending images along the top, the input, and a footer with
        // the model / mode / effort pickers and send. bmn / bmx is the card.
        const float footH = 44.0f;
        ImVec2 bmn = mn, bmx = mx;
        bool canType = st.running;
        bool wasActive = ImGui::GetStateStorage()->GetBool(ImGui::GetID("##composeactive"));
        float focus = Anim(ImGui::GetID("##composefocus"), wasActive ? 1.0f : 0.0f, 14.0f);

        // Frame first: the input draws its own text on top (a stock ImGui widget).
        dl->AddRectFilled(bmn, bmx, Fade(t.Element, a));
        dl->AddRect(bmn, bmx, Fade(LerpCol(Lighten(t.Border, 0.1f), t.Accent, focus * 0.8f), a));

        // Attachment chips row along the top of the frame, if any are pending.
        // The input underneath is shifted down and shortened by chipRowH.
        float chipRowH = 0.0f;
        if (!g_pendingAtts.empty())
        {
            chipRowH = 30.0f;
            float cx = bmn.x + 12.0f;
            float cy = bmn.y + 8.0f;
            for (size_t i = 0; i < g_pendingAtts.size();)
            {
                char label[64];
                snprintf(label, sizeof(label), "image . %.0f KB  x", g_pendingAtts[i].bytes.size() / 1024.0f);
                float tw = TextW(g_body, 11.5f, label);
                float chipW = tw + 14.0f;
                if (cx + chipW > bmx.x - 10.0f) break;
                ImVec2 cmn(cx, cy), cmx(cx + chipW, cy + 20.0f);
                bool hover = ImGui::IsMouseHoveringRect(cmn, cmx);
                dl->AddRectFilled(cmn, cmx, Fade(hover ? t.Risky : t.Border, a * (hover ? 0.6f : 0.5f)));
                Text(dl, g_body, 11.5f, ImVec2(cmn.x + 7.0f, cmn.y + 3.0f), Fade(t.Text, a), label);
                if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    g_pendingAtts.erase(g_pendingAtts.begin() + i);
                    continue;
                }
                cx += chipW + 6.0f;
                i++;
            }
        }

        ImVec2 inMn(bmn.x + 13.0f, bmn.y + 11.0f + chipRowH);
        ImVec2 inputSize(bmx.x - inMn.x - 13.0f, VMax(20.0f, bmx.y - footH - 4.0f - inMn.y));
        ui::ComposerEvents nativeEvents;
        bool wasNative = ImGui::GetStateStorage()->GetBool(ImGui::GetID("##nativecompose"));
        bool native = g_host.Compose &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
            g_host.Compose(inMn, inputSize, g_input, canType, g_focusInput || (!wasNative && wasActive), nativeEvents);
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("##nativecompose"), native);
        if (native)
        {
            g_focusInput = false; g_pendingSet = false;
            if (g_host.ToggleFullscreen && (nativeEvents.fullscreen ||
                (nativeEvents.exitFullscreen && g_host.IsFullscreen && g_host.IsFullscreen())))
                g_host.ToggleFullscreen();
            wasActive = nativeEvents.active;
        }

        // Ctrl+V: if the clipboard holds an image, queue it as an attachment.
        // The InputText still runs its own text-paste in the same frame — if
        // the clipboard has both bytes and text (common for web copies), both
        // land, which is what we want.
        if (canType && (nativeEvents.pasteImage || (!native && wasActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false))))
            PasteClipboardImage();

        if (!native && !g_input[0])
        {
            char hint[128];
            snprintf(hint, sizeof(hint), "Ask %s anything.   @ a file from the sidebar, / for commands", AgentName());
            std::string shown = Ellipsize(g_body, 14.5f, canType ? hint : "session ended - Back to start a new one", bmx.x - bmn.x - 28.0f);
            Text(dl, g_body, 14.5f, ImVec2(bmn.x + 15.0f, bmn.y + 13.0f + chipRowH), Fade(t.TextInactive, a * 0.8f), shown.c_str());
        }

        // Slash commands: "/" plus a word, no space yet.
        if (g_input[0] != '/') g_slashDismissed = false;
        std::vector<int> matches;
        bool slash = false;
        if (canType && wasActive && !g_slashDismissed && g_input[0] == '/' && !strpbrk(g_input.c_str(), " \t\r\n"))
        {
            matches = SlashMatches(st, g_input.c_str() + 1);
            slash = !matches.empty();
        }
        if (slash)
        {
            if (nativeEvents.up || ImGui::IsKeyPressed(ImGuiKey_UpArrow))   g_slashSel--;
            if (nativeEvents.down || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) g_slashSel++;
            if (nativeEvents.escape || ImGui::IsKeyPressed(ImGuiKey_Escape))    g_slashDismissed = true;
            g_slashSel = VMax(0, VMin((int)matches.size() - 1, g_slashSel));
        }
        else
            g_slashSel = g_slashTop = 0;

        bool ctrlEnter = nativeEvents.queue, enter = nativeEvents.send;
        if (!native)
        {
            ImGui::SetCursorScreenPos(inMn);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Fade(t.Text, a)));
            ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 2.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::PushFont(g_body, 14.5f);
            if (g_focusInput) { ImGui::SetKeyboardFocusHere(); g_focusInput = false; }
            // Keys: plain Enter is caught by the char filter (ComposeCallback) and
            // sends; Shift+Enter gets through as a new line; Ctrl+Enter validates
            // the input (the return value) and queues.
            g_enterHit = false;
#ifdef ABLITERATED_I18N
            ctrlEnter = i18n::InputTextMultiline("##compose", g_input,
#else
            ctrlEnter = ImGui::InputTextMultiline("##compose", g_input.data(), g_input.capacity() + 1,
#endif
                                                       ImVec2(bmx.x - inMn.x - 13.0f, VMax(20.0f, bmx.y - footH - 4.0f - inMn.y)),
                                                       ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways |
                                                       ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackResize |
                                                       (canType ? 0 : ImGuiInputTextFlags_ReadOnly), ComposeCallback);
            enter = g_enterHit;
            ImGui::GetStateStorage()->SetBool(ImGui::GetID("##composeactive"), ImGui::IsItemActive());
            ComposerContextMenu(canType);
            ImGui::PopFont();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(3);
        }
        else ImGui::GetStateStorage()->SetBool(ImGui::GetID("##composeactive"), nativeEvents.active);

        if (slash)
        {
            int picked = SlashPopup(st, matches, bmn, VMin(620.0f, bmx.x - bmn.x), a);
            if (picked >= 0) ComposerSet("/" + st.commands[picked].name + " ", false);
            // Enter on a partly typed command completes it; on a complete one it sends.
            if (enter && std::string(g_input.c_str() + 1) != st.commands[matches[g_slashSel]].name)
            {
                ComposerSet("/" + st.commands[matches[g_slashSel]].name + " ", false);
                enter = false;
                g_focusInput = true;
            }
        }

        // Footer: pickers on the left; key hints and send / stop on the right.
        float fy = bmx.y - footH;
        float px = bmn.x + 8.0f;
        Picker(dl, px, fy + 7.0f, "##ftmodel", st.models, st.modelValue, 230.0f, ChooseModel, a, nullptr);
        Picker(dl, px, fy + 7.0f, "##ftmode", st.modes, st.modeValue, IsClaude() ? 170.0f : 120.0f, ChooseMode, a, nullptr);
        // Only when the agent offers effort for the current model.
        if (!IsClaude() && !st.efforts.empty())
            Picker(dl, px, fy + 7.0f, "##fteffort", st.efforts, st.effortValue, 136.0f, ChooseEffort, a, "effort: ");

        bool busy = st.busy;
        bool hasText = false;
        for (const char* c = g_input.c_str(); *c; c++) if (*c != ' ' && *c != '\n' && *c != '\r' && *c != '\t') { hasText = true; break; }
        bool hasContent = hasText || !g_pendingAtts.empty();
        bool canSend = canType && st.ready && !busy && hasContent;
        const float sb = 30.0f;
        ImVec2 smn(bmx.x - 8.0f - sb, fy + 7.0f), smx(smn.x + sb, smn.y + sb);
        bool clicked = WipeButton("##send", smn, smx, "", a, canSend || busy, Glyph::None, false, 14.0f, canSend || busy);
        // Icon over the button: an up arrow to send, a square to stop.
        ImVec2 c((smn.x + smx.x) * 0.5f, (smn.y + smx.y) * 0.5f);
        ImU32 ic = Fade((canSend || busy) ? t.AccentText : t.TextInactive, a * ((canSend || busy) ? 1.0f : 0.5f));
        if (busy) dl->AddRectFilled(ImVec2(c.x - 4.0f, c.y - 4.0f), ImVec2(c.x + 4.0f, c.y + 4.0f), ic);
        else
        {
            dl->AddLine(ImVec2(c.x, c.y + 6.0f), ImVec2(c.x, c.y - 6.0f), ic, 1.6f);
            dl->AddLine(ImVec2(c.x - 4.5f, c.y - 1.5f), ImVec2(c.x, c.y - 6.0f), ic, 1.6f);
            dl->AddLine(ImVec2(c.x + 4.5f, c.y - 1.5f), ImVec2(c.x, c.y - 6.0f), ic, 1.6f);
        }
        const char* keys = busy ? "ctrl+enter queue" : "enter send   ctrl+enter queue";
        float kw = TextW(g_mono, 10.5f, keys);
        if (smn.x - 14.0f - kw > px + 6.0f)
            Text(dl, g_mono, 10.5f, ImVec2(smn.x - 14.0f - kw, fy + 15.0f), Fade(t.TextInactive, a * 0.7f), keys);

        // Trailing newlines and spaces never go out.
        std::string msg;
        if (enter || clicked || ctrlEnter)
        {
            msg = g_input;
            while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();
        }

        if (busy && clicked) chat::Interrupt();
        else if (ctrlEnter && canType && hasContent)
        {
            // Queue while the agent works (or is still starting); send at once otherwise.
            std::vector<chat::Attachment> atts;
            atts.swap(g_pendingAtts);
            ComposerSet("", false);
            if (busy || !st.ready) g_queue.push_back({ msg, atts });
            else Submit(msg, atts);
        }
        else if ((enter || clicked) && canSend)
        {
            std::vector<chat::Attachment> atts;
            atts.swap(g_pendingAtts);
            ComposerSet("", false);
            Submit(msg, atts);
        }
        if (ctrlEnter) g_focusInput = true;  // Ctrl+Enter validates the input, which drops focus
    }

    // ================================================================ chat: sidebar
    // A scrolling child with the app's thin square scrollbar.
    void BeginScroll(const char* id, ImVec2 mn, ImVec2 mx)
    {
        const Theme& t = theme();
        ImGui::SetCursorScreenPos(mn);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ImGui::ColorConvertU32ToFloat4(t.Border));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ImGui::ColorConvertU32ToFloat4(Lighten(t.Border, 0.2f)));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ImGui::ColorConvertU32ToFloat4(t.TextInactive));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::BeginChild(id, ImVec2(VMax(1.0f, mx.x - mn.x), VMax(1.0f, mx.y - mn.y)), 0, ImGuiWindowFlags_NoBackground);
    }

    void EndScroll()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(4);
    }

    bool LessNode(const FileNode& a, const FileNode& b)
    {
        if (a.dir != b.dir) return a.dir;
        std::string an = a.name, bn = b.name;
        for (auto& c : an) c = (char)tolower((unsigned char)c);
        for (auto& c : bn) c = (char)tolower((unsigned char)c);
        return an < bn;
    }

    // Lists one folder. Folders that were open stay open and are re-read, so a
    // refresh keeps the tree as the user left it.
    void LoadDir(FileNode& n)
    {
        std::vector<FileNode> prev;
        prev.swap(n.kids);
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(n.path, ec))
        {
            if (ec) break;
            std::string nm = entry.path().filename().string();
            if (nm.empty() || nm == "." || nm == ".." || nm == ".git") continue;
            if (nm[0] == '.') continue;   // hidden on POSIX; .git already skipped
            FileNode k;
            k.path = entry.path().string();
            k.name = nm;
            k.dir = entry.is_directory();
            n.kids.push_back(std::move(k));
            if (n.kids.size() >= 600) break;
        }
        std::sort(n.kids.begin(), n.kids.end(), LessNode);
        for (auto& k : n.kids)
            for (auto& o : prev)
                if (k.dir && o.open && o.name == k.name) { k.open = true; LoadDir(k); break; }
        n.loaded = true;
    }

    // A page with a folded corner.
    void FileIcon(ImDrawList* dl, ImVec2 c, ImU32 col)
    {
        const float w = 9.0f, h = 11.0f, f = 3.0f;
        ImVec2 p(floorf(c.x - w * 0.5f) + 0.5f, floorf(c.y - h * 0.5f) + 0.5f);
        ImVec2 pts[5] = { p, ImVec2(p.x + w - f, p.y), ImVec2(p.x + w, p.y + f), ImVec2(p.x + w, p.y + h), ImVec2(p.x, p.y + h) };
        dl->AddPolyline(pts, 5, col, ImDrawFlags_Closed, 1.0f);
        dl->AddLine(ImVec2(p.x + w - f, p.y), ImVec2(p.x + w - f, p.y + f), col);
        dl->AddLine(ImVec2(p.x + w - f, p.y + f), ImVec2(p.x + w, p.y + f), col);
    }

    // A pencil at 45 degrees: the body, and a filled tip at the lower left.
    void PencilIcon(ImDrawList* dl, ImVec2 c, ImU32 col)
    {
        dl->AddLine(ImVec2(c.x - 2.0f, c.y + 2.0f), ImVec2(c.x + 4.0f, c.y - 4.0f), col, 2.6f);
        dl->AddTriangleFilled(ImVec2(c.x - 5.0f, c.y + 5.0f), ImVec2(c.x - 3.6f, c.y + 1.2f), ImVec2(c.x - 1.2f, c.y + 3.6f), col);
    }

    void Chevron(ImDrawList* dl, ImVec2 c, float open, ImU32 col)
    {
        float ang = open * 1.5707963f;
        auto R = [&](float lx, float ly) { return ImVec2(c.x + lx * cosf(ang) - ly * sinf(ang), c.y + lx * sinf(ang) + ly * cosf(ang)); };
        dl->AddLine(R(-1.8f, -3.5f), R(1.8f, 0.0f), col, 1.2f);
        dl->AddLine(R(1.8f, 0.0f), R(-1.8f, 3.5f), col, 1.2f);
    }

    // The tree. Clicking a folder opens it; clicking a file mentions it in the
    // composer as @path, relative to the working folder.
    void FileRows(ImDrawList* dl, FileNode& n, int depth, float w, float a, const std::string& root)
    {
        const Theme& t = theme();
        const float rh = 24.0f;
        for (size_t i = 0; i < n.kids.size(); i++)
        {
            FileNode& k = n.kids[i];
            ImGui::PushID((int)i);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##row", ImVec2(w, rh));
            bool hov = ImGui::IsItemHovered();
            bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 20.0f);
            if (hot > 0.01f) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rh), Fade(t.ElementHover, a * hot));

            float x = p.x + 10.0f + depth * 14.0f, cy = p.y + rh * 0.5f;
            ImU32 ic = Fade(LerpCol(t.TextInactive, t.Text, hot), a);
            if (k.dir)
            {
                float ex = Anim(ImGui::GetID("##ex"), k.open ? 1.0f : 0.0f, 18.0f);
                Chevron(dl, ImVec2(x + 3.0f, cy), ex, ic);
                DrawGlyph(dl, Glyph::Folder, ImVec2(x + 11.0f, cy - 6.5f), ImVec2(x + 24.0f, cy + 6.5f), ic);
            }
            else
                FileIcon(dl, ImVec2(x + 17.5f, cy), ic);
            float tx = x + 31.0f;
            std::string label = Ellipsize(g_body, 13.0f, k.name, p.x + w - tx - 8.0f);
            Text(dl, g_body, 13.0f, ImVec2(tx, cy - 8.0f),
                 Fade(k.dir ? t.Text : LerpCol(t.TextInactive, t.Text, 0.55f + 0.45f * hot), a), label.c_str());

            if (clicked)
            {
                if (k.dir) { k.open = !k.open; if (k.open) LoadDir(k); }
                else
                {
                    std::string rel = k.path.size() > root.size() ? k.path.substr(root.size()) : k.path;
                    while (!rel.empty() && (rel[0] == '\\' || rel[0] == '/')) rel.erase(0, 1);
                    for (auto& ch : rel) if (ch == '\\') ch = '/';
                    size_t len = g_input.size();
                    bool gap = len == 0 || g_input[len - 1] == ' ' || g_input[len - 1] == '\n';
                    ComposerSet(std::string(gap ? "" : " ") + "@" + rel + " ", true);
                }
            }
            if (k.dir && k.open) FileRows(dl, k, depth + 1, w, a, root);
            ImGui::PopID();
        }
    }

    void FilesTab(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float a)
    {
        const Theme& t = theme();
        chat::State& st = chat::Get();
        std::string root = st.cwd;
        if (g_rootFor != st.cwd)
        {
            g_root = FileNode();
            g_root.path = root;
            g_root.dir = true;
            LoadDir(g_root);
            g_rootFor = st.cwd;
            g_doneTools = -1;
        }
        // Re-read the tree whenever the agent finishes a tool call: it may have
        // written or moved files.
        int done = 0;
        for (const auto& m : st.msgs)
            for (const auto& b : m.blocks)
                if (b.kind == chat::Block::Tool && b.done) done++;
        if (done != g_doneTools) { if (g_doneTools >= 0) LoadDir(g_root); g_doneTools = done; }

        // Header: the folder's name, and a refresh link.
        size_t slash = st.cwd.find_last_of("\\/");
        std::string name = slash == std::string::npos ? st.cwd : st.cwd.substr(slash + 1);
        if (name.empty()) name = st.cwd;
        const char* rl = "refresh";
        float rw = TextW(g_mono, 11.0f, rl);
        ImVec2 rmn(mx.x - 14.0f - rw - 6.0f, mn.y + 6.0f), rmx(mx.x - 8.0f, mn.y + 28.0f);
        ImGui::SetCursorScreenPos(rmn);
        ImGui::InvisibleButton("##refresh", ImVec2(rmx.x - rmn.x, rmx.y - rmn.y));
        bool rh = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) LoadDir(g_root);
        Text(dl, g_mono, 11.0f, ImVec2(rmn.x + 3.0f, mn.y + 11.0f), Fade(rh ? t.Text : t.TextInactive, a), rl);
        std::string shown = Ellipsize(g_semi, 13.5f, name, rmn.x - mn.x - 22.0f);
        Text(dl, g_semi, 13.5f, ImVec2(mn.x + 14.0f, mn.y + 9.0f), Fade(t.Text, a), shown.c_str());

        BeginScroll("##files", ImVec2(mn.x, mn.y + 34.0f), mx);
        float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        if (g_root.kids.empty())
            Text(cdl, g_mono, 11.5f, ImVec2(mn.x + 14.0f, ImGui::GetCursorScreenPos().y + 6.0f), Fade(t.TextInactive, a), "empty folder");
        FileRows(cdl, g_root, 0, w, a, root);
        ImGui::Dummy(ImVec2(w, 8.0f));
        EndScroll();
    }

    // Chats sort into five buckets by when they were last touched. Returns the
    // bucket index for a sortKey in unix seconds, measured against the local
    // day's start computed in `todayStart`.
    enum { Bk_Today = 0, Bk_Yesterday, Bk_Week, Bk_Month, Bk_Older, Bk_Count };
    const char* kBucketLabel[Bk_Count] = { "TODAY", "YESTERDAY", "LAST 7 DAYS", "LAST 30 DAYS", "OLDER" };

    int BucketOf(long long when, long long todayStart)
    {
        if (when >= todayStart)                   return Bk_Today;
        if (when >= todayStart - 86400LL)         return Bk_Yesterday;
        if (when >= todayStart - 7LL  * 86400LL)  return Bk_Week;
        if (when >= todayStart - 30LL * 86400LL)  return Bk_Month;
        return Bk_Older;
    }

    long long LocalTodayStart()
    {
        time_t now = time(nullptr);
        struct tm lt;
#ifdef _WIN32
        if (localtime_s(&lt, &now) != 0) return (long long)now;
#else
        if (!localtime_r(&now, &lt)) return (long long)now;
#endif
        lt.tm_hour = 0; lt.tm_min = 0; lt.tm_sec = 0;
        return (long long)mktime(&lt);
    }

    void ChatsTab(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float a)
    {
        const Theme& t = theme();
        chat::State& st = chat::Get();
        // Claude's history is files on disk; an ACP agent answers once it's up.
        if (g_historyFor != g_startCount && (IsClaude() || st.ready))
        {
            chat::RefreshHistory();
            g_historyFor = g_startCount;
        }

        if (WipeButton("##newchat", ImVec2(mn.x + 12.0f, mn.y + 10.0f), ImVec2(mx.x - 12.0f, mn.y + 42.0f), "New chat", a, false,
                       Glyph::Plus, false, 13.0f))
            StartChat();

        BeginScroll("##chats", ImVec2(mn.x, mn.y + 52.0f), mx);
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        float w = ImGui::GetContentRegionAvail().x;
        if (st.history.empty())
            Text(cdl, g_mono, 11.5f, ImVec2(mn.x + 14.0f, ImGui::GetCursorScreenPos().y + 6.0f), Fade(t.TextInactive, a),
                 "no past chats in this folder");

        const float rh = 48.0f;
        const long long today = LocalTodayStart();
        int lastBucket = -1;
        std::string pendingDelete, pendingRename;
        static std::string armedDelete;     // the row whose trash was clicked once

        // The open chat, until something is sent in it: it's deleted if left
        // empty (chat::Stop), so it isn't listed.
        bool openUnused = true;
        for (const auto& m : st.msgs) if (m.role == chat::Message::User) { openUnused = false; break; }

        for (size_t i = 0; i < st.history.size(); i++)
        {
            const chat::SessionInfo& h = st.history[i];
            if (openUnused && !IsClaude() && h.id == st.sessionId) continue;

            int bk = BucketOf(h.sortKey, today);
            if (bk != lastBucket)
            {
                // Bucket header: a thin uppercase label with a hairline under it.
                ImVec2 hp = ImGui::GetCursorScreenPos();
                if (lastBucket != -1) ImGui::Dummy(ImVec2(w, 8.0f));
                hp = ImGui::GetCursorScreenPos();
                Text(cdl, g_mono, 10.5f, ImVec2(hp.x + 14.0f, hp.y + 10.0f), Fade(t.TextInactive, a * 0.75f), kBucketLabel[bk]);
                cdl->AddLine(ImVec2(hp.x + 14.0f, hp.y + 26.0f), ImVec2(hp.x + w - 14.0f, hp.y + 26.0f), Fade(t.Border, a * 0.6f));
                ImGui::Dummy(ImVec2(w, 30.0f));
                lastBucket = bk;
            }

            if (g_renameId == h.id)
            {
                // Renaming: the row is an input. No row button underneath, so
                // the input gets every click. Enter or clicking away saves; Esc
                // cancels; an empty name goes back to the agent's title.
                ImGui::PushID((int)i);
                ImVec2 p = ImGui::GetCursorScreenPos();
                cdl->AddRectFilled(p, ImVec2(p.x + w, p.y + rh), Fade(t.Element, a));
                cdl->AddRectFilled(p, ImVec2(p.x + 2.0f, p.y + rh), Fade(t.Accent, a));
                ImGui::SetCursorScreenPos(ImVec2(p.x + 10.0f, p.y + 5.0f));
                ImGui::SetNextItemWidth(w - 20.0f);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(t.Content));
                ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(t.Accent));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.Text));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
                ImGui::PushFont(g_body, 13.0f);
                if (g_renameFocus) { ImGui::SetKeyboardFocusHere(); g_renameFocus = false; }
#ifdef ABLITERATED_I18N
                bool commit = i18n::InputText("##rename", g_renameBuf, sizeof(g_renameBuf),
#else
                bool commit = ImGui::InputText("##rename", g_renameBuf, sizeof(g_renameBuf),
#endif
                                               ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape) && (ImGui::IsItemActive() || ImGui::IsItemDeactivated());
                bool left = ImGui::IsItemDeactivated();
                ImGui::PopFont();
                ImGui::PopStyleVar(3);
                ImGui::PopStyleColor(3);
                Text(cdl, g_mono, 10.5f, ImVec2(p.x + 14.0f, p.y + 31.0f), Fade(t.TextInactive, a * 0.8f),
                     "enter to save   esc to cancel");
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rh));
                ImGui::PopID();
                if (esc) g_renameId.clear();
                else if (commit || left) { pendingRename = h.id; g_renameId.clear(); }
                continue;
            }

            ImGui::PushID((int)i);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##chat", ImVec2(w, rh));
            bool hov = ImGui::IsItemHovered();
            bool cur = !st.sessionId.empty() && h.id == st.sessionId;
            bool rowClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 20.0f);
            ImVec2 rmx(p.x + w, p.y + rh);
            if (cur) cdl->AddRectFilled(p, rmx, Fade(t.Element, a));
            else if (hot > 0.01f) cdl->AddRectFilled(p, rmx, Fade(t.ElementHover, a * hot));
            if (cur) cdl->AddRectFilled(p, ImVec2(p.x + 2.0f, rmx.y), Fade(t.Accent, a));

            // Trash, revealed on hover. It's hit-tested inside the row's own
            // button: a second, overlapping button never gets the click (ImGui
            // gives hover to the item submitted first, so the row opened
            // instead), and placing one moves the layout cursor, which stacked
            // every later row 13px too high. Deleting is permanent, so the first
            // click arms it and a second deletes; leaving the row disarms. The
            // open chat has no trash.
            const float tbSz = 22.0f;
            ImVec2 tbMn(rmx.x - tbSz - 10.0f, p.y + (rh - tbSz) * 0.5f);
            ImVec2 tbMx(tbMn.x + tbSz, tbMn.y + tbSz);
            bool canDel = !cur;
            bool overDel = canDel && hov && ImGui::IsMouseHoveringRect(tbMn, tbMx);
            if (armedDelete == h.id && !hov) armedDelete.clear();
            bool armed = canDel && armedDelete == h.id;
            float delHot = Anim(ImGui::GetID("##delhot"), overDel ? 1.0f : 0.0f, 16.0f);
            float reveal = canDel ? VMax(hot, armed ? 1.0f : 0.0f) : 0.0f;
            float armW = 0.0f;
            if (reveal > 0.01f)
            {
                ImU32 box = armed ? t.Risky : LerpCol(t.ElementHover, t.Element, delHot);
                cdl->AddRectFilled(tbMn, tbMx, Fade(box, a * reveal));
                DrawGlyph(cdl, Glyph::Trash, ImVec2(tbMn.x + 4.0f, tbMn.y + 4.0f), ImVec2(tbMx.x - 4.0f, tbMx.y - 4.0f),
                          Fade(armed ? t.AccentText : LerpCol(t.TextInactive, t.Text, delHot), a * reveal));
                if (armed)
                {
                    const char* q = "delete?";
                    armW = TextW(g_mono, 11.0f, q) + 8.0f;
                    Text(cdl, g_mono, 11.0f, ImVec2(tbMn.x - armW, tbMn.y + 4.0f), Fade(t.Risky, a), q);
                }
            }
            if (rowClicked && overDel)
            {
                if (armed) { pendingDelete = h.id; armedDelete.clear(); }
                else armedDelete = h.id;
                rowClicked = false;
            }

            // Pencil, left of the trash (or in its place on the open chat):
            // renames in place. Hit-tested inside the row like the trash.
            ImVec2 pnMn(canDel ? tbMn.x - tbSz - 4.0f : tbMn.x, tbMn.y);
            ImVec2 pnMx(pnMn.x + tbSz, pnMn.y + tbSz);
            bool overPen = hov && !armed && ImGui::IsMouseHoveringRect(pnMn, pnMx);
            float penReveal = armed ? 0.0f : hot;
            if (penReveal > 0.01f)
            {
                cdl->AddRectFilled(pnMn, pnMx, Fade(overPen ? t.Element : t.ElementHover, a * penReveal));
                PencilIcon(cdl, ImVec2((pnMn.x + pnMx.x) * 0.5f, (pnMn.y + pnMx.y) * 0.5f),
                           Fade(overPen ? t.Text : t.TextInactive, a * penReveal));
            }
            if (rowClicked && overPen)
            {
                g_renameId = h.id;
                snprintf(g_renameBuf, sizeof(g_renameBuf), "%s", h.title == "(untitled)" ? "" : h.title.c_str());
                g_renameFocus = true;
                rowClicked = false;
            }

            float titleMaxW = (penReveal > 0.01f ? pnMn.x - p.x - 22.0f - armW : w - 28.0f);
            std::string title = Ellipsize(g_body, 13.0f, h.title, titleMaxW);
            Text(cdl, g_body, 13.0f, ImVec2(p.x + 14.0f, p.y + 8.0f), Fade(cur || hov ? t.Text : LerpCol(t.TextInactive, t.Text, 0.7f), a), title.c_str());
            Text(cdl, g_mono, 11.0f, ImVec2(p.x + 14.0f, p.y + 27.0f), Fade(t.TextInactive, a * 0.8f), h.when.c_str());

            ImGui::PopID();

            if (rowClicked && !cur) { StartChat(h.id); break; }
        }

        // After the loop: deleting erases from st.history, which is being
        // iterated above. The row is dropped at once; an ACP agent's list is
        // re-read when its reply lands (see chat::DeleteSession).
        if (!pendingDelete.empty()) chat::DeleteSession(pendingDelete);
        if (!pendingRename.empty()) chat::RenameSession(pendingRename, g_renameBuf);

        ImGui::Dummy(ImVec2(w, 8.0f));
        EndScroll();
    }

    void Sidebar(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float a)
    {
        const Theme& t = theme();
        float w = mx.x - mn.x;
        dl->AddRectFilled(mn, mx, Fade(t.Section, a));
        dl->AddLine(ImVec2(mx.x - 0.5f, mn.y), ImVec2(mx.x - 0.5f, mx.y), Fade(t.Border, a));

        // Two tabs, with an indicator that slides between them.
        const float th = 38.0f;
        const char* tabs[2] = { "FILES", "CHATS" };
        float tw = w * 0.5f;
        for (int i = 0; i < 2; i++)
        {
            ImVec2 tmn(mn.x + i * tw, mn.y);
            ImGui::SetCursorScreenPos(tmn);
            ImGui::PushID(i);
            ImGui::InvisibleButton("##sidetab", ImVec2(tw, th));
            bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) g_sideTab = i;
            float hot = Anim(ImGui::GetID("##hot"), hov ? 1.0f : 0.0f, 16.0f);
            float on = Anim(ImGui::GetID("##on"), g_sideTab == i ? 1.0f : 0.0f, 16.0f);
            ImGui::PopID();
            float lw = TextW(g_mono, 11.5f, tabs[i]);
            Text(dl, g_mono, 11.5f, ImVec2(tmn.x + (tw - lw) * 0.5f, tmn.y + 13.0f),
                 Fade(LerpCol(t.TextInactive, t.Text, VMax(on, hot * 0.6f)), a), tabs[i]);
        }
        float ix = Anim(ImGui::GetID("##sideind"), mn.x + g_sideTab * tw, 16.0f);
        dl->AddLine(ImVec2(mn.x, mn.y + th - 0.5f), ImVec2(mx.x, mn.y + th - 0.5f), Fade(t.Border, a));
        dl->AddRectFilled(ImVec2(ix + 22.0f, mn.y + th - 2.0f), ImVec2(ix + tw - 22.0f, mn.y + th), Fade(t.Accent, a));

        ImVec2 cmn(mn.x, mn.y + th), cmx(mx.x - 1.0f, mx.y);
        if (g_sideTab == 0) FilesTab(dl, cmn, cmx, a);
        else ChatsTab(dl, cmn, cmx, a);
    }

    // ================================================================ chat: header
    // The chat's title and agent / model on the left; context meter, cost and
    // state on the right.
    void Header(ImDrawList* dl, ImVec2 mn, float w, float a)
    {
        const Theme& t = theme();
        const chat::State& st = chat::Get();
        float cy = mn.y + kHeaderH * 0.5f;

        // Right side, laid out from the edge inward.
        float rx = mn.x + w - kPad;
        const char* state = !st.running ? "ended" : !st.ready ? "starting" : st.busy ? "working" : "ready";
        float sw = TextW(g_mono, 11.5f, state);
        Text(dl, g_mono, 11.5f, ImVec2(rx - sw, cy - 7.0f), Fade(st.busy ? t.Text : t.TextInactive, a), state);
        rx -= sw + 10.0f;
        float k = st.busy ? 0.4f + 0.6f * (0.5f + 0.5f * sinf((float)ImGui::GetTime() * 5.0f)) : 1.0f;
        ImU32 dot = !st.running ? t.Risky : st.ready ? t.Text : t.TextInactive;
        dl->AddRectFilled(ImVec2(rx - 6.0f, cy - 3.0f), ImVec2(rx, cy + 3.0f), Fade(dot, a * k));
        rx -= 6.0f + 20.0f;

        char cost[32];
        snprintf(cost, sizeof(cost), "$%.4f", st.cost);
        float cw = TextW(g_mono, 11.5f, cost);
        Text(dl, g_mono, 11.5f, ImVec2(rx - cw, cy - 7.0f), Fade(t.TextInactive, a), cost);
        rx -= cw + 20.0f;

        if (st.ctxSize > 0)
        {
            // Context use: a thin meter and its percentage.
            float frac = Clamp01((float)((double)st.ctxUsed / (double)st.ctxSize));
            const float mw = 72.0f;
            dl->AddRectFilled(ImVec2(rx - mw, cy - 2.0f), ImVec2(rx, cy + 2.0f), Fade(t.Border, a));
            dl->AddRectFilled(ImVec2(rx - mw, cy - 2.0f), ImVec2(rx - mw + mw * frac, cy + 2.0f), Fade(frac > 0.85f ? t.Risky : t.Text, a));
            rx -= mw + 8.0f;
            char pct[24];
            snprintf(pct, sizeof(pct), "ctx %d%%", (int)(frac * 100.0f + 0.5f));
            float pw = TextW(g_mono, 11.5f, pct);
            Text(dl, g_mono, 11.5f, ImVec2(rx - pw, cy - 7.0f), Fade(t.TextInactive, a), pct);
            rx -= pw + 20.0f;
        }

        // Left: title, then "<agent>  ·  <model>" under it.
        std::string title = chat::SessionTitle();
        if (title.empty()) title = "New chat";
        float lx = mn.x + kPad, maxW = rx - lx - 10.0f;
        if (maxW > 40.0f)
        {
            std::string shown = Ellipsize(g_semi, 15.0f, title, maxW);
            Text(dl, g_semi, 15.0f, ImVec2(lx, cy - 18.0f), Fade(t.Text, a), shown.c_str());
            std::string model = st.modelValue;
            for (const auto& c : st.models) if (c.value == st.modelValue) model = c.name;
            std::string sub = std::string(AgentCrumb()) + (model.empty() ? "" : "  .  " + model);
            sub = Ellipsize(g_mono, 11.0f, sub, maxW);
            Text(dl, g_mono, 11.0f, ImVec2(lx, cy + 3.0f), Fade(t.TextInactive, a), sub.c_str());
        }
    }

    // ================================================================ chat: queue
    const float kQueueRowH = 30.0f;
    const int   kQueueShown = 4;

    float QueueHeight()
    {
        if (g_queue.empty()) return 0.0f;
        int rows = VMin((int)g_queue.size(), kQueueShown) + ((int)g_queue.size() > kQueueShown ? 1 : 0);
        return rows * (kQueueRowH + 4.0f);
    }

    // Queued messages stacked above the composer, oldest (next to go) at the
    // top. The x on each removes it.
    void QueueRows(ImDrawList* dl, ImVec2 mn, float w, float a)
    {
        const Theme& t = theme();
        int shown = VMin((int)g_queue.size(), kQueueShown);
        int remove = -1;
        for (int i = 0; i < shown; i++)
        {
            ImVec2 p(mn.x, mn.y + i * (kQueueRowH + 4.0f)), q(mn.x + w, p.y + kQueueRowH);
            dl->AddRectFilled(p, q, Fade(t.Section, a));
            dl->AddRect(p, q, Fade(t.Border, a));
            Caps(dl, ImVec2(p.x + 12.0f, p.y + 9.0f), i == 0 ? "NEXT" : "QUEUED", a);
            const Queued& qm = g_queue[(size_t)i];
            std::string text = qm.text.empty() ? std::string("(image)") : FirstLineOf(qm.text);
            if (!qm.atts.empty() && !qm.text.empty()) text += "   + image";
            text = Ellipsize(g_body, 13.0f, text, w - 120.0f);
            Text(dl, g_body, 13.0f, ImVec2(p.x + 72.0f, p.y + 7.0f), Fade(t.Text, a), text.c_str());

            ImVec2 xmn(q.x - 28.0f, p.y + 3.0f), xmx(q.x - 4.0f, q.y - 3.0f);
            ImGui::SetCursorScreenPos(xmn);
            ImGui::PushID(i);
            ImGui::InvisibleButton("##unqueue", ImVec2(xmx.x - xmn.x, xmx.y - xmn.y));
            bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) remove = i;
            ImGui::PopID();
            ImVec2 c((xmn.x + xmx.x) * 0.5f, (xmn.y + xmx.y) * 0.5f);
            ImU32 xc = Fade(hov ? t.Text : t.TextInactive, a);
            dl->AddLine(ImVec2(c.x - 4.0f, c.y - 4.0f), ImVec2(c.x + 4.0f, c.y + 4.0f), xc, 1.3f);
            dl->AddLine(ImVec2(c.x - 4.0f, c.y + 4.0f), ImVec2(c.x + 4.0f, c.y - 4.0f), xc, 1.3f);
        }
        if ((int)g_queue.size() > kQueueShown)
        {
            char more[32];
            snprintf(more, sizeof(more), "+%d more queued", (int)g_queue.size() - kQueueShown);
            Text(dl, g_mono, 11.0f, ImVec2(mn.x + 12.0f, mn.y + shown * (kQueueRowH + 4.0f) + 8.0f), Fade(t.TextInactive, a), more);
        }
        if (remove >= 0) g_queue.erase(g_queue.begin() + remove);
    }

    // ================================================================ chat view
    void ChatView(ImDrawList* dl, ImVec2 o, float W, float H, float a)
    {
        const Theme& t = theme();
        chat::State& st = chat::Get();
        float top = o.y + kBarH;

        Sidebar(dl, ImVec2(o.x + 1.0f, top), ImVec2(o.x + kSideW, o.y + H - 1.0f), a);

        float x0 = o.x + kSideW, mw = W - kSideW;
        Header(dl, ImVec2(x0, top), mw, a);
        dl->AddLine(ImVec2(x0, top + kHeaderH - 0.5f), ImVec2(o.x + W, top + kHeaderH - 0.5f), Fade(t.Border, a));

        // The conversation column: messages, queued messages, then the composer card.
        float colW = VMin(kColumnW, mw - 48.0f);
        float cx = floorf(x0 + (mw - colW) * 0.5f);
        float cardH = 124.0f + (g_pendingAtts.empty() ? 0.0f : 30.0f);
        float rise = (1.0f - a) * 16.0f;
        float cardTop = o.y + H - 18.0f - cardH + rise;
        float qh = QueueHeight();

        // Before anyone has written: what the composer can do, in the middle.
        bool empty = true;
        for (const auto& m : st.msgs) if (m.role != chat::Message::Notice) { empty = false; break; }
        if (empty && st.ready)
        {
            float my = top + kHeaderH + (cardTop - qh - top - kHeaderH) * 0.42f;
            char head[64];
            snprintf(head, sizeof(head), "%s is ready", AgentName());
            float hw = TextW(g_semi, 20.0f, head);
            Text(dl, g_semi, 20.0f, ImVec2(floorf(x0 + (mw - hw) * 0.5f), my - 24.0f), Fade(t.Text, a), head);
            const char* sub = "Ask about this folder. Click a file in the sidebar to mention it, or type / for commands.";
            float sw = TextW(g_body, 13.5f, sub);
            Text(dl, g_body, 13.5f, ImVec2(floorf(x0 + (mw - sw) * 0.5f), my + 6.0f), Fade(t.TextInactive, a), sub);
        }

        Messages(ImVec2(x0 + 1.0f, top + kHeaderH), ImVec2(o.x + W - 1.0f, cardTop - qh - 10.0f), a, colW);
        if (qh > 0.0f) QueueRows(dl, ImVec2(cx, cardTop - qh - 4.0f), colW, a);
        Composer(ImVec2(cx, cardTop), ImVec2(cx + colW, cardTop + cardH), a);

        // Queued messages go out one per finished turn, oldest first.
        if (!g_queue.empty() && st.running && st.ready && !st.busy)
        {
            Queued next = g_queue.front();
            g_queue.erase(g_queue.begin());
            Submit(next.text, next.atts);
        }

        RestoreEffort();

        // A finished turn may have renamed or added a session.
        if (g_wasBusy && !st.busy) g_historyFor = -1;
        g_wasBusy = st.busy;
    }

    // ================================================================ prompt
    void Prompt()
    {
        const Theme& t = theme();
        ImGuiIO& io = ImGui::GetIO();

        g_prompt = t.Animations ? Approach(g_prompt, g_promptOpen ? 1.0f : 0.0f, 9.0f, Dt())
                                : (g_promptOpen ? 1.0f : 0.0f);
        if (!g_promptOpen && g_prompt < 0.003f) { g_prompt = 0.0f; return; }

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##prompt", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        g_viewAlpha = 1.0f;

        float e = EaseF(Ease::OutCubic, g_prompt);
        ImVec2 disp = io.DisplaySize;
        if (g_blur)
            dl->AddImage(g_blur, ImVec2(0, 0), disp, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * e)));
        dl->AddRectFilled(ImVec2(0, 0), disp, IM_COL32(0, 0, 0, (int)(120 * e)));

        const float bw = 384.0f, bh = 220.0f;
        float rise = (1.0f - EaseF(Ease::OutBack, g_prompt)) * 14.0f;
        ImVec2 mn(floorf((disp.x - bw) * 0.5f), floorf((disp.y - bh) * 0.5f + rise));
        ImVec2 mx(mn.x + bw, mn.y + bh);
        dl->AddRectFilled(mn, mx, Fade(t.Section, e));
        dl->AddRect(mn, mx, Fade(t.Accent, e * 0.9f));

        auto Step = [&](float k) { return Clamp01((g_prompt - k) / (1.0f - k)); };
        float a0 = Step(0.15f), a1 = Step(0.3f), a2 = Step(0.45f), a3 = Step(0.6f);

        Caps(dl, ImVec2(mn.x + 22.0f, mn.y + 20.0f), "BEFORE YOU LAUNCH", a0);
        Text(dl, g_body, 18.0f, ImVec2(mn.x + 22.0f, mn.y + 38.0f), Fade(t.Text, a0), "Enjoying abliterated.cli?");
        Text(dl, g_body, 13.0f, ImVec2(mn.x + 22.0f, mn.y + 68.0f), Fade(t.TextInactive, a1), "A star on the repo and a follow on GitHub");
        Text(dl, g_body, 13.0f, ImVec2(mn.x + 22.0f, mn.y + 86.0f), Fade(t.TextInactive, a1), "help keep this going. Thank you.");

        bool live = g_promptOpen && g_prompt > 0.6f;

        float half = (bw - 44.0f - 10.0f) * 0.5f;
        ImVec2 s0(mn.x + 22.0f, mn.y + 118.0f), s1(s0.x + half, s0.y + 34.0f);
        ImVec2 f0(s1.x + 10.0f, s0.y), f1(f0.x + half, s1.y);
        if (WipeButton("##star", s0, s1, g_openedStar ? "Opened" : "Star the repo", a2, false,
                       g_openedStar ? Glyph::Check : Glyph::Star, false, 13.5f) && live)
        {
            if (g_host.OpenUrl) g_host.OpenUrl(kRepoUrl);
            g_openedStar = true;
        }
        if (WipeButton("##follow", f0, f1, g_openedFollow ? "Opened" : "Follow on GitHub", a2, false,
                       g_openedFollow ? Glyph::Check : Glyph::User, false, 13.5f) && live)
        {
            if (g_host.OpenUrl) g_host.OpenUrl(kProfileUrl);
            g_openedFollow = true;
        }

        float by = mx.y - 22.0f - 34.0f;
        {
            ImVec2 cmn(mn.x + 22.0f, by + 10.0f), cmx(cmn.x + 14.0f, cmn.y + 14.0f);
            const char* lbl = "Don't ask again";
            float lw = TextW(g_body, 12.5f, lbl);
            ImGui::SetCursorScreenPos(ImVec2(cmn.x, by));
            ImGui::InvisibleButton("##skip", ImVec2(14.0f + 8.0f + lw, 34.0f));
            bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && live) g_set.skipPrompt = !g_set.skipPrompt;
            float on = Anim(ImGui::GetID("##skipon"), g_set.skipPrompt ? 1.0f : 0.0f, 16.0f);
            float hot = Anim(ImGui::GetID("##skiphot"), hov ? 1.0f : 0.0f, 16.0f);
            dl->AddRect(cmn, cmx, Fade(LerpCol(t.Border, t.Accent, VMax(on, hot * 0.6f)), a3));
            float in = 6.0f * (1.0f - EaseF(Ease::OutBack, on));
            if (on > 0.01f)
                dl->AddRectFilled(ImVec2(cmn.x + 3.0f + in, cmn.y + 3.0f + in), ImVec2(cmx.x - 3.0f - in, cmx.y - 3.0f - in),
                                  Fade(t.Accent, a3 * on));
            Text(dl, g_body, 12.5f, ImVec2(cmx.x + 8.0f, cmn.y - 1.0f), Fade(LerpCol(t.TextInactive, t.Text, hot), a3), lbl);
        }

        ImVec2 l1(mx.x - 22.0f, by + 34.0f), l0(l1.x - 118.0f, by);
        ImVec2 c1(l0.x - 8.0f, l1.y), c0(c1.x - 84.0f, by);
        bool cancel = WipeButton("##cancel", c0, c1, "Cancel", a3, false, Glyph::None, false, 13.5f) && live;
        bool go = WipeButton("##go", l0, l1, "Launch", a3, true, Glyph::None, true, 13.5f) && live;

        if (live && ImGui::IsKeyPressed(ImGuiKey_Escape)) cancel = true;
        if (live && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) go = true;

        if (cancel) { g_promptOpen = false; SetStatus(false, "cancelled"); }
        if (go)     { g_promptOpen = false; DoLaunch(); }

        ImGui::End();
        ImGui::PopStyleVar(2);
    }
}

// ===================================================================== api
void ui::SetHost(const Host& host) { g_host = host; }
ui::Settings& ui::GetSettings() { return g_set; }
void ui::SetFonts(ImFont* body, ImFont* mono, ImFont* monoTitle, ImFont* semibold)
{
    g_body = body; g_mono = mono; g_monoTitle = monoTitle; g_semi = semibold ? semibold : body;
}
void ui::SetBlur(ImTextureID tex, ImVec2) { g_blur = tex; }

namespace { ImVec2 g_launcherSize = kLauncherSize; }
bool ui::IsChatView() { return g_chatMode; }
void ui::PreferredWindowSize(float* w, float* h)
{
    ImVec2 size = g_chatMode ? g_chatSize : g_launcherSize;
    *w = size.x; *h = size.y;
}
void ui::MinWindowSize(float* w, float* h)
{
    ImVec2 size = g_chatMode ? kChatMin : kLauncherSize;
    *w = size.x; *h = size.y;
}
void ui::SetWindowSize(float w, float h)
{
    if (g_chatMode) SetChatSize(w,h);
    else g_launcherSize = ImVec2(VMax(kLauncherSize.x,w), VMax(kLauncherSize.y,h));
}
bool ui::Resizable() { return g_chatMode && g_expand >= 1.0f; }

void ui::SetChatSize(float w, float h)
{
    g_chatSize = ImVec2(VMax(kChatMin.x, w), VMax(kChatMin.y, h));
    g_set.chatW = (int)g_chatSize.x;
    g_set.chatH = (int)g_chatSize.y;
}

void ui::MinChatSize(float* w, float* h) { *w = kChatMin.x; *h = kChatMin.y; }

bool ui::WantsSnapshot()
{
    bool w = g_wantSnapshot;
    g_wantSnapshot = false;
    return w;
}

bool ui::HitTestCaption(float x, float y)
{
    return y >= 0.0f && y < g_barBottom && x < g_barButtonsLeft;
}

void ui::WindowSize(float* w, float* h)
{
    // Ease the size, not the progress, so the window glides and settles.
    float e = EaseF(Ease::InOutCubic, g_expand);
    *w = floorf(kLauncherSize.x + (g_chatSize.x - kLauncherSize.x) * e + 0.5f);
    *h = floorf(kLauncherSize.y + (g_chatSize.y - kLauncherSize.y) * e + 0.5f);
}

void ui::Draw()
{
    if (g_boot < 0.0)
    {
        g_boot = ImGui::GetTime();
        for (int i = 0; i < 4; i++)
        {
            std::string exe;
            g_installed[i] = chat::FindExe(chat::BackendExe(ToolBackend(i)), exe);
        }
        // 960x680 was the previous default, and it got saved without the user
        // ever resizing; read it as unset so the larger default applies.
        bool oldDefault = (g_set.chatW == 960 && g_set.chatH == 680);
        if (g_set.chatW > 0 && g_set.chatH > 0 && !oldDefault) ui::SetChatSize((float)g_set.chatW, (float)g_set.chatH);
        // First install: the intro comes up over the launcher.
        if (!g_set.introDone) { OpenIntro(0); g_introA = 1.0f; }
    }
    if (g_set.tool < 0 || g_set.tool > 3) g_set.tool = 0;
    if (g_set.claudeModel < 0 || g_set.claudeModel >= (int)chat::ClaudeModels().size()) g_set.claudeModel = 0;

    chat::Pump();
    warp::Pump();
    HandleQuotaRotation();
    PumpAutomaticWarp();
    SyncModels();

    // Window growth: ~0.55s each way.
    float target = g_chatMode ? 1.0f : 0.0f;
    if (!theme().Animations) g_expand = target;
    else if (g_expand < target) g_expand = VMin(target, g_expand + Dt() / 0.55f);
    else if (g_expand > target) g_expand = VMax(target, g_expand - Dt() / 0.45f);

    const Theme& t = theme();
    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(t.Content));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(t.Outline));

    // NoBringToFrontOnFocus keeps the prompt — a separate window submitted after
    // this one — on top, even when the launcher behind it is clicked.
    ImGui::Begin("##app", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 o = ImGui::GetWindowPos();
        float W = ImGui::GetWindowSize().x, H = ImGui::GetWindowSize().y;

        ImGui::BeginDisabled(g_promptOpen);
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);

        g_viewAlpha = 1.0f;
        TitleBar(dl, o, W);

        // Launcher fades out over the first part of the growth, chat in over the last;
        // the intro, when open, takes the launcher's place.
        g_introA = theme().Animations ? Approach(g_introA, g_introOpen ? 1.0f : 0.0f, 9.0f, Dt()) : (g_introOpen ? 1.0f : 0.0f);
        float la = (1.0f - Clamp01(g_expand * 2.2f)) * (1.0f - g_introA);
        float ca = EaseF(Ease::OutCubic, Clamp01((g_expand - 0.45f) / 0.55f));
        if (la > 0.001f)
        {
            g_viewAlpha = la;
            ImGui::BeginDisabled(g_chatMode || g_introOpen);
            LauncherView(dl, o, W, H);
            ImGui::EndDisabled();
        }
        if (g_introA > 0.001f && !g_chatMode)
        {
            g_viewAlpha = 1.0f;
            ImGui::BeginDisabled(!g_introOpen);
            IntroView(dl, o, W, H, EaseF(Ease::OutCubic, g_introA));
            ImGui::EndDisabled();
        }
        if (ca > 0.001f)
        {
            g_viewAlpha = 1.0f;
            ChatView(dl, o, W, H, ca);
        }
        g_viewAlpha = 1.0f;

        ImGui::PopStyleVar();
        ImGui::EndDisabled();
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    Prompt();
}

void ui::OnFilesDropped(const std::vector<std::string>& paths)
{
    for (const auto& p : paths) AttachFromFile(p);
}
