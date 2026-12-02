//
// First-run setup: detection and installs. See setup.h.

#include "setup.h"
#include "../chat/json.h"
#include "../backend/platform/platform.h"
#include "../backend/warp/warp.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <stdio.h>

namespace setup
{
    namespace
    {
        const Info kInfo[Count] = {
            { "Node.js",          "runtime the npm-based agents need",  "winget  OpenJS.NodeJS.LTS",        false },
            { "Claude Code",      "Anthropic's coding agent",           "npm  @anthropic-ai/claude-code",   true  },
            { "OpenCode",         "open-source coding agent",           "npm  @opencode/cli",               true  },
            { "Freebuff",         "free, ad-supported coding agent",    "npm  freebuff",                    true  },
            { "Antigravity CLI",  "Google's agent in the terminal",     "winget  Google.AntigravityCLI",    false },
            { "DeepSeek Harness", "DeepSeek's agent harness",           "install the DeepSeek Harness app", false },
            { "Cloudflare WARP",  "required automatic connection",     "system package - required", false },
        };

        // What each one is called on PATH, and its npm package (npm items only).
        const char* kExe[Count] = { "node", "claude", "opencode", "freebuff", "agy", "dsh", "warp-cli" };
        const char* kPkg[Count] = { nullptr, "@anthropic-ai/claude-code", "@opencode/cli", "freebuff", nullptr, nullptr, nullptr };
        const char* kWinget[Count] = { "OpenJS.NodeJS.LTS", nullptr, nullptr, nullptr, "Google.AntigravityCLI", nullptr, nullptr };

        // Shared with the worker thread; heap-held so a worker still running when
        // the app exits never touches freed memory.
        struct Shared
        {
            std::mutex m;
            Item items[Count];
            bool busy = false;
        };
        std::shared_ptr<Shared> g = std::make_shared<Shared>();

        void Set(const std::shared_ptr<Shared>& s, int id, const std::function<void(Item&)>& fn)
        {
            std::lock_guard<std::mutex> lock(s->m);
            fn(s->items[id]);
        }

        // name.exe / name.cmd on PATH (Windows), or an executable on PATH (Linux).
        bool OnPath(const std::string& name, std::string* found = nullptr)
        {
            std::string p;
            if (platform::FindOnPath(name, p))
            {
                if (found) *found = p;
                return true;
            }
            return false;
        }

        // Installer output is for a person at a terminal: colour codes, \r-redrawn
        // progress bars and spinner frames. Strip it down to readable lines.
        std::string Clean(const std::string& in)
        {
            std::string o;
            for (size_t i = 0; i < in.size(); i++)
            {
                unsigned char c = (unsigned char)in[i];
                if (c == 0x1b)
                {
                    // ESC [ ... final byte
                    if (i + 1 < in.size() && in[i + 1] == '[')
                    {
                        i += 2;
                        while (i < in.size() && !((in[i] >= '@' && in[i] <= '~'))) i++;
                    }
                    continue;
                }
                if (c < 0x20 && c != '\t') continue;
                o += (char)c;
            }
            size_t a = o.find_first_not_of(" \t-\\|/");
            if (a == std::string::npos) return std::string();
            size_t b = o.find_last_not_of(" \t");
            return o.substr(a, b - a + 1);
        }

        // Runs `cmd` hidden, stdout and stderr merged, handing each cleaned line
        // to onLine. Returns the exit code, or -1 if it couldn't start.
        int Run(const std::string& cmd, const std::function<void(const std::string&)>& onLine, int timeoutMs = 0)
        {
            std::string out;
            int rc = platform::RunCapture(cmd, out, timeoutMs > 0 ? timeoutMs : 900000);
            size_t start = 0;
            for (size_t i = 0; i <= out.size(); i++)
            {
                if (i == out.size() || out[i] == '\n' || out[i] == '\r')
                {
                    std::string l = Clean(out.substr(start, i - start));
                    if (l.size() > 2) onLine(l);
                    start = i + 1;
                }
            }
            return rc;
        }

        // The global npm package's own version, from its package.json.
        std::string NpmVersion(const char* pkg)
        {
            if (!pkg) return std::string();
            std::string root;
            if (platform::RunCapture("npm root -g", root, 10000) != 0) return std::string();
            while (!root.empty() && (root.back() == '\n' || root.back() == '\r' || root.back() == ' ')) root.pop_back();
            std::string path = platform::Join(root, std::string(pkg) + "/package.json");
            std::ifstream f(path, std::ios::binary);
            if (!f) return std::string();
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            return json::Parse(text)["version"].Str();
        }

        // First line of `<exe> --version`, for the ones that aren't npm packages.
        std::string AskVersion(const std::string& exe)
        {
            std::string first;
            std::string cmd = "\"" + exe + "\" --version";
#ifdef _WIN32
            if (exe.size() > 4 && _stricmp(exe.c_str() + exe.size() - 4, ".cmd") == 0)
                cmd = "cmd.exe /d /s /c \"" + cmd + "\"";
#endif
            Run(cmd, [&](const std::string& l) { if (first.empty()) first = l; }, 8000);
            if (first.size() > 40) first.resize(40);
            return first;
        }

        // DeepSeek Harness ships `dsh` inside the Desktop app, not on PATH.
        bool FindDsh(std::string& out)
        {
            if (OnPath("dsh", &out)) return true;
            if (!platform::IsWindows()) return false;
            std::string la = std::getenv("LOCALAPPDATA") ? std::getenv("LOCALAPPDATA") : "";
            if (!la.empty())
            {
                std::string p = platform::Join(la, "Programs/DeepSeek Harness/resources/runtime/cli/bin/dsh.cmd");
                if (platform::FileExists(p)) { out = p; return true; }
            }
            std::string pf = std::getenv("ProgramFiles") ? std::getenv("ProgramFiles") : "";
            if (!pf.empty())
            {
                std::string p = platform::Join(pf, "DeepSeek Harness/resources/runtime/cli/bin/dsh.cmd");
                if (platform::FileExists(p)) { out = p; return true; }
            }
            return false;
        }

        void Detect(const std::shared_ptr<Shared>& s, int id)
        {
            std::string exe;
            bool found = OnPath(kExe[id], &exe);
            if (id == Warp) found = warp::FindInstalled(exe);
            if (!found && id == DeepSeek) found = FindDsh(exe);
            std::string version;
            if (found)
            {
                if (kPkg[id]) version = NpmVersion(kPkg[id]);
                if (version.empty()) version = AskVersion(exe);
            }
            Set(s, id, [&](Item& it) {
                it.status = found ? Status::Installed : Status::Missing;
                it.version = version;
            });
        }

        // The npm that came with Node: on PATH, or in its default folder.
        bool FindNpm(std::string& npm)
        {
            if (OnPath("npm", &npm)) return true;
#ifdef _WIN32
            std::string pf = std::getenv("ProgramFiles") ? std::getenv("ProgramFiles") : "";
            if (!pf.empty())
            {
                npm = platform::Join(pf, "nodejs/npm.cmd");
                if (platform::FileExists(npm)) return true;
            }
#endif
            return false;
        }

        // Runs one install, streaming its output into the item, then re-detects:
        // the tool being found afterwards is what counts, not the exit code (winget
        // returns non-zero for "already installed", npm warns on success, ...).
        void InstallOne(const std::shared_ptr<Shared>& s, int id)
        {
            Set(s, id, [](Item& it) { it.status = Status::Installing; it.line = "starting..."; it.error.clear(); });

            if (id == Warp)
            {
                Set(s, id, [](Item& it) { it.line = "approve the system administrator dialog"; });
                std::string err;
                bool ok = warp::InstallRequired(err);
                Set(s, id, [&](Item& it) { it.status = ok ? Status::Done : Status::Failed; it.error = err; it.line.clear(); });
                return;
            }

            std::string cmd;
            if (kInfo[id].viaNpm)
            {
                std::string npm;
                if (!FindNpm(npm))
                {
                    Set(s, id, [](Item& it) { it.status = Status::Failed; it.error = "needs Node.js, which isn't installed"; });
                    return;
                }
#ifdef _WIN32
                // npm is a .cmd shim, so it runs through cmd.exe.
                cmd = "cmd.exe /d /s /c \"\"" + npm + "\" install -g " + kPkg[id] + " --no-fund --no-audit\"";
#else
                cmd = "\"" + npm + "\" install -g " + kPkg[id] + " --no-fund --no-audit";
#endif
            }
            else
            {
                if (!kWinget[id])
                {
                    Set(s, id, [](Item& it) {
                        it.status = Status::Failed;
                        it.error = "install this one manually";
                    });
                    return;
                }
#ifdef _WIN32
                if (!OnPath("winget"))
                {
                    Set(s, id, [](Item& it) {
                        it.status = Status::Failed;
                        it.error = "winget isn't available - install App Installer from the Microsoft Store";
                    });
                    return;
                }
                cmd = "winget.exe install --id " + std::string(kWinget[id]) +
                      " -e --silent --accept-package-agreements --accept-source-agreements --disable-interactivity";
#else
                std::string pkg = id == Node ? "nodejs npm" : std::string(kWinget[id]);
                cmd = "sudo -n apt-get install -y " + pkg;
#endif
            }

            std::vector<std::string> tail;
            int code = Run(cmd, [&](const std::string& l) {
                tail.push_back(l);
                if (tail.size() > 3) tail.erase(tail.begin());
                Set(s, id, [&](Item& it) { it.line = l; });
            });

            RefreshPath();
            std::string exe;
            bool found = OnPath(kExe[id], &exe);
            if (!found && id == DeepSeek) found = FindDsh(exe);
            std::string version;
            if (found)
            {
                if (kPkg[id]) version = NpmVersion(kPkg[id]);
                if (version.empty()) version = AskVersion(exe);
            }
            Set(s, id, [&](Item& it) {
                it.line.clear();
                if (found) { it.status = Status::Done; it.version = version; return; }
                it.status = Status::Failed;
                char buf[48];
                snprintf(buf, sizeof(buf), "installer exited with code %d", code);
                it.error = tail.empty() ? std::string(code == -1 ? "couldn't start the installer" : buf) : tail.back();
            });
        }
    }

    const Info& Describe(int id) { return kInfo[(id >= 0 && id < Count) ? id : 0]; }

    void RefreshPath()
    {
#ifdef _WIN32
        auto Read = [](HKEY root, const wchar_t* sub) {
            wchar_t raw[32767];
            DWORD size = sizeof(raw);
            if (::RegGetValueW(root, sub, L"Path", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                               nullptr, raw, &size) != ERROR_SUCCESS) return std::wstring();
            wchar_t out[32767];
            DWORD n = ::ExpandEnvironmentStringsW(raw, out, 32767);
            return (n > 0 && n <= 32767) ? std::wstring(out) : std::wstring(raw);
        };
        std::wstring machine = Read(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment");
        std::wstring user = Read(HKEY_CURRENT_USER, L"Environment");
        wchar_t cur[32767];
        DWORD n = ::GetEnvironmentVariableW(L"PATH", cur, 32767);
        // Registry first (where installers write), then what this process had.
        std::wstring path = machine + L";" + user + L";" + std::wstring(cur, (n > 0 && n < 32767) ? n : 0);
        ::SetEnvironmentVariableW(L"PATH", path.c_str());
#endif
    }

    void Check()
    {
        std::shared_ptr<Shared> s = g;
        {
            std::lock_guard<std::mutex> lock(s->m);
            if (s->busy) return;
            s->busy = true;
            for (auto& it : s->items) { it.status = Status::Checking; it.version.clear(); it.error.clear(); it.line.clear(); }
        }
        std::thread([s] {
            RefreshPath();
            for (int i = 0; i < Count; i++) Detect(s, i);
            std::lock_guard<std::mutex> lock(s->m);
            s->busy = false;
        }).detach();
    }

    void Install(const bool want[Count])
    {
        std::shared_ptr<Shared> s = g;
        bool pick[Count];
        {
            std::lock_guard<std::mutex> lock(s->m);
            if (s->busy) return;
            // Node.js goes first when ticked, or when an npm item needs it and
            // it isn't here.
            bool nodeMissing = s->items[Node].status != Status::Installed && s->items[Node].status != Status::Done;
            bool npmWanted = false;
            for (int i = 0; i < Count; i++) if (want[i] && kInfo[i].viaNpm) npmWanted = true;
            for (int i = 0; i < Count; i++) pick[i] = want[i];
            if (s->items[Warp].status != Status::Installed && s->items[Warp].status != Status::Done)
                pick[Warp] = true;
            if (npmWanted && nodeMissing) pick[Node] = true;
            bool any = false;
            for (int i = 0; i < Count; i++)
                if (pick[i]) { s->items[i].status = Status::Waiting; s->items[i].line.clear(); s->items[i].error.clear(); any = true; }
            if (!any) return;
            s->busy = true;
        }
        std::thread([s, pick] {
            if (pick[Node]) InstallOne(s, Node);
            bool nodeOk;
            {
                std::lock_guard<std::mutex> lock(s->m);
                Status ns = s->items[Node].status;
                nodeOk = (ns == Status::Installed || ns == Status::Done);
            }
            for (int i = 0; i < Count; i++)
            {
                if (!pick[i] || i == Node) continue;
                if (kInfo[i].viaNpm && !nodeOk)
                {
                    Set(s, i, [](Item& it) { it.status = Status::Failed; it.error = "skipped - Node.js didn't install"; });
                    continue;
                }
                InstallOne(s, i);
            }
            std::lock_guard<std::mutex> lock(s->m);
            s->busy = false;
        }).detach();
    }

    bool Busy()
    {
        std::lock_guard<std::mutex> lock(g->m);
        return g->busy;
    }

    void Snapshot(Item out[Count])
    {
        std::lock_guard<std::mutex> lock(g->m);
        for (int i = 0; i < Count; i++) out[i] = g->items[i];
    }
}
