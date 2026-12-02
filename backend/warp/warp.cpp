//
// WARP + opencode: discovery, state, rotation, installers. See warp.h.
//
#include "warp.h"
#include "../platform/platform.h"
#include "../chat/session.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <arpa/inet.h>
#endif

namespace warp
{
    namespace
    {
        constexpr int kProxyPort = 40000;
        const char* kTraceUrl = "https://www.cloudflare.com/cdn-cgi/trace";
        const char* kWarpMsiUrl = "https://downloads.cloudflareclient.com/v1/download/windows/ga";
#ifdef _WIN32
        const char* kOcZipUrl = "https://github.com/sst/opencode/releases/latest/download/opencode-windows-x64.zip";
#else
        const char* kOcZipUrl = "https://github.com/sst/opencode/releases/latest/download/opencode-linux-x64.zip";
#endif

        State       g_state = State::Unknown;
        Install     g_install = Install::Idle;
        std::string g_exitIp;
        std::string g_lastIp;
        std::string g_err;
        std::string g_stage;
        std::string g_warpExe;
        std::string g_ocCmd;
        std::atomic<bool> g_busyOp{ false };
        std::atomic<bool> g_busyInst{ false };
        std::atomic<bool> g_proxyOk{ false };

        enum class Ev { Probed, Connected, Disconnected, Rotated, ExitIp, OpFailed,
                        InstallStage, InstallDone, InstallFailed };
        struct Payload {
            Ev ev;
            std::string s;
            bool warpOk = false;
            bool ocOk = false;
            bool connected = false;
            std::string warpExe;
            std::string ocCmd;
        };
        std::mutex g_m;
        std::deque<Payload> g_q;
        void Post(Payload p) { std::lock_guard<std::mutex> lk(g_m); g_q.push_back(std::move(p)); }

        std::string ProxyUrlString()
        {
            char buf[64];
            snprintf(buf, sizeof(buf), "http://127.0.0.1:%d", kProxyPort);
            return buf;
        }

        std::string LastIpPath()
        {
            return platform::Join(platform::DataDir(), "lastip.txt");
        }

        void LoadLastIp()
        {
            std::ifstream f(LastIpPath());
            if (f) std::getline(f, g_lastIp);
            while (!g_lastIp.empty() && (g_lastIp.back() == '\r' || g_lastIp.back() == ' ')) g_lastIp.pop_back();
        }

        void SaveLastIp(const std::string& ip)
        {
            if (ip.empty()) return;
            platform::MakeDirs(platform::DataDir());
            std::ofstream f(LastIpPath(), std::ios::trunc);
            if (f) f << ip << "\n";
            g_lastIp = ip;
        }

        bool FindWarpCli(std::string& out)
        {
            if (platform::FindOnPath("warp-cli", out)) return true;
            std::vector<std::string> roots;
            if (platform::IsWindows())
            {
                const char* pf = std::getenv("ProgramFiles");
                const char* pw = std::getenv("ProgramW6432");
                const char* pf86 = std::getenv("ProgramFiles(x86)");
                const char* la = std::getenv("LOCALAPPDATA");
                if (pf) roots.push_back(platform::Join(pf, "Cloudflare/Cloudflare WARP/warp-cli.exe"));
                if (pw) roots.push_back(platform::Join(pw, "Cloudflare/Cloudflare WARP/warp-cli.exe"));
                if (pf86) roots.push_back(platform::Join(pf86, "Cloudflare/Cloudflare WARP/warp-cli.exe"));
                if (la) roots.push_back(platform::Join(la, "Cloudflare/Cloudflare WARP/warp-cli.exe"));
            }
            else
            {
                roots = { "/usr/bin/warp-cli", "/usr/local/bin/warp-cli",
                          "/opt/cloudflare-warp/bin/warp-cli" };
            }
            for (const auto& p : roots)
                if (platform::FileExists(p)) { out = p; return true; }
            return false;
        }

        bool FindOpencodeExe(std::string& out)
        {
            return chat::FindExe("opencode", out);
        }

        int RunWarp(const std::string& exe, const std::string& args, int timeoutMs = 30000)
        {
            std::string out;
            return platform::RunCapture("\"" + exe + "\" " + args, out, timeoutMs);
        }

        bool WarpStatusConnected(const std::string& exe)
        {
            std::string out;
            int rc = platform::RunCapture("\"" + exe + "\" --accept-tos status", out, 10000);
            if (rc != 0) return false;
            return out.find("Connected") != std::string::npos;
        }

        // A proxy response alone is insufficient: it must be a WARP trace.
        std::string TraceIp(const std::string& body)
        {
            std::string ip, mode;
            size_t at = 0;
            while (at < body.size())
            {
                size_t end = body.find('\n', at);
                std::string line = body.substr(at, end == std::string::npos ? end : end - at);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.compare(0, 3, "ip=") == 0) ip = line.substr(3);
                if (line.compare(0, 5, "warp=") == 0) mode = line.substr(5);
                if (end == std::string::npos) break;
                at = end + 1;
            }
            if ((mode != "on" && mode != "plus") || ip.empty() || ip.size() > 64 ||
                ip.find_first_not_of("0123456789abcdefABCDEF:.") != std::string::npos)
                return {};
            unsigned char address[16];
#ifdef _WIN32
            if (InetPtonA(AF_INET, ip.c_str(), address) != 1 && InetPtonA(AF_INET6, ip.c_str(), address) != 1)
#else
            if (inet_pton(AF_INET, ip.c_str(), address) != 1 && inet_pton(AF_INET6, ip.c_str(), address) != 1)
#endif
                return {};
            return ip;
        }

        bool GetExitIp(std::string& ip)
        {
            std::string body;
            ip.clear();
            if (!platform::HttpGet(kTraceUrl, ProxyUrlString(), body)) return false;
            ip = TraceIp(body);
            return !ip.empty();
        }

        bool ProxyOk() { std::string ip; return GetExitIp(ip); }

        void SleepMs(int ms)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }

        // =============================================== installers

        bool InstallWarpPackage(std::string& err)
        {
            Post({ Ev::InstallStage, "downloading WARP installer" });
            std::string temp = platform::Join(platform::DataDir(), "warp-installer");
            platform::MakeDirs(platform::DataDir());

            if (platform::IsWindows())
            {
                std::string msi = platform::Join(platform::DataDir(), "Cloudflare_WARP_x64.msi");
                std::remove(msi.c_str());
                auto cb = [](unsigned long long got, unsigned long long total) {
                    char line[96];
                    if (total > 0)
                        snprintf(line, sizeof(line), "downloading WARP (%llu / %llu MB)",
                                 got >> 20, total >> 20);
                    else
                        snprintf(line, sizeof(line), "downloading WARP (%llu MB)", got >> 20);
                    Post({ Ev::InstallStage, line });
                };
                if (!platform::Download(kWarpMsiUrl, msi, true, cb, err))
                    { std::remove(msi.c_str()); return false; }
                std::ifstream f(msi, std::ios::binary | std::ios::ate);
                if (!f || f.tellg() < 5 * 1024 * 1024)
                {
                    std::remove(msi.c_str());
                    err = "WARP download looks bogus (too small)";
                    return false;
                }
                Post({ Ev::InstallStage, "installing WARP (accept the UAC prompt)" });
                std::string cmd = "msiexec.exe /i \"" + msi + "\" /qn";
                // ShellExecuteEx with runas is the UAC path; RunCapture cannot
                // elevate. Use PowerShell Start-Process -Verb RunAs.
                std::string ps = "powershell -NoProfile -Command \"Start-Process msiexec.exe -ArgumentList '/i','" +
                                 msi + "','/qn' -Verb RunAs -Wait\"";
                std::string out;
                int rc = platform::RunCapture(ps, out, 300000);
                std::remove(msi.c_str());
                if (rc != 0) { err = "WARP install failed (UAC declined?)"; return false; }
            }
            else
            {
                // Ask through the desktop's standard administrator dialog.
                // Never embed a password or rely on passwordless sudo.
                std::string out;
                std::string script = platform::Join(platform::ExeDir(), "install_warp_linux.sh");
                std::string pkexec;
                if (!platform::FileExists(script) || !platform::FindOnPath("pkexec", pkexec))
                { err = "WARP setup needs the bundled install script and PolicyKit (pkexec)."; return false; }
                Post({Ev::InstallStage, "installing WARP - approve the system administrator dialog"});
                int rc = platform::RunCapture(platform::QuoteArg(pkexec) + " /bin/sh " + platform::QuoteArg(script), out, 900000);
                if (rc != 0)
                {
                    err = rc == 126 ? "WARP installation was cancelled in the administrator dialog." :
                        "WARP package installation failed. Check the package manager and administrator authorization.";
                    return false;
                }
            }
            (void)temp;
            return true;
        }

        bool InstallOpencodePackage(std::string& err)
        {
            Post({ Ev::InstallStage, "installing opencode (npm)" });
            std::string out;
            int rc = platform::RunCapture("npm install -g opencode-ai --no-fund --no-audit", out, 600000);
            if (rc == 0)
            {
                std::string found;
                if (FindOpencodeExe(found)) return true;
            }

            Post({ Ev::InstallStage, "downloading the standalone opencode build" });
            std::string zip = platform::Join(platform::DataDir(), "opencode.zip");
            std::remove(zip.c_str());
            auto cb = [](unsigned long long got, unsigned long long total) {
                char line[96];
                if (total > 0)
                    snprintf(line, sizeof(line), "downloading opencode (%llu / %llu MB)", got >> 20, total >> 20);
                else
                    snprintf(line, sizeof(line), "downloading opencode (%llu MB)", got >> 20);
                Post({ Ev::InstallStage, line });
            };
            if (!platform::Download(kOcZipUrl, zip, true, cb, err))
                { std::remove(zip.c_str()); return false; }

            std::ifstream f(zip, std::ios::binary | std::ios::ate);
            if (!f || f.tellg() < 5 * 1024 * 1024)
            {
                std::remove(zip.c_str());
                err = "opencode download looks bogus (too small)";
                return false;
            }

            std::string dest = platform::OpencodeBinDir();
            platform::MakeDirs(dest);
            Post({ Ev::InstallStage, "unpacking opencode" });
#ifdef _WIN32
            std::string sys = std::getenv("SystemRoot") ? std::string(std::getenv("SystemRoot")) : "C:\\Windows";
            std::string tar = platform::Join(sys, "System32/tar.exe");
            if (!platform::FileExists(tar)) { err = "tar.exe not available"; std::remove(zip.c_str()); return false; }
            rc = platform::RunCapture("\"" + tar + "\" -xf \"" + zip + "\" -C \"" + dest + "\"", out, 600000);
#else
            rc = platform::RunCapture("unzip -o \"" + zip + "\" -d \"" + dest + "\"", out, 600000);
            if (rc != 0)
                rc = platform::RunCapture("tar -xf \"" + zip + "\" -C \"" + dest + "\"", out, 600000);
#endif
            std::remove(zip.c_str());
            if (rc != 0) { err = "opencode extract failed (code " + std::to_string(rc) + ")"; return false; }

            std::string found;
            if (FindOpencodeExe(found)) return true;
            err = "opencode installed but not found on PATH";
            return false;
        }

        // =============================================== workers
        bool Command(const std::string& w, const std::string& args, std::string& err)
        {
            std::string out;
            const int rc = platform::RunCapture(platform::QuoteArg(w) + " --accept-tos " + args, out, 15000);
            if (rc == 0) return true;
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
            err = "WARP " + args + " failed";
            if (!out.empty()) err += ": " + out.substr(0, 240);
            return false;
        }

        bool ConfigureProxy(const std::string& w, std::string& err)
        {
            std::string registration;
            if (platform::RunCapture(platform::QuoteArg(w) + " --accept-tos registration show", registration, 15000) != 0)
            {
                std::string low = registration;
                for (char& c : low) c = (char)std::tolower((unsigned char)c);
                if (low.find("registration missing") == std::string::npos &&
                    low.find("missing registration") == std::string::npos &&
                    low.find("not registered") == std::string::npos)
                { err = "WARP registration cannot be read. Check that the WARP service is running."; return false; }
                if (!Command(w, "registration new", err)) return false;
            }
            // Current WARP releases require MASQUE for local proxy mode.
            return Command(w, "tunnel protocol set MASQUE", err) &&
                   Command(w, "proxy port 40000", err) && Command(w, "mode proxy", err);
        }

        bool WaitForProxy(const std::string& w, std::string& ip, std::string& err)
        {
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(45);
            do
            {
                if (WarpStatusConnected(w) && GetExitIp(ip)) return true;
                SleepMs(1000);
            } while (std::chrono::steady_clock::now() < until);
            err = "WARP proxy is not ready after 45 seconds. Check the WARP service and network; proxy mode requires MASQUE over UDP.";
            return false;
        }

        void Connected(Ev ev, const std::string& w, const std::string& ip)
        {
            Payload p{ev, ip}; p.warpExe = w; Post(std::move(p));
        }

        void DoProbe()
        {
            std::string w, oc, ip;
            bool haveW = FindWarpCli(w), haveOc = FindOpencodeExe(oc);
            bool connected = haveW && WarpStatusConnected(w) && GetExitIp(ip);
            Payload p{Ev::Probed, ip, haveW, haveOc, connected};
            p.warpExe = w; p.ocCmd = oc; Post(std::move(p));
            g_busyOp = false;
        }

        void DoConnect()
        {
            std::string w, ip, err;
            if (!FindWarpCli(w)) err = "WARP not installed";
            else if (ConfigureProxy(w, err) && Command(w, "connect", err) && WaitForProxy(w, ip, err))
                Connected(Ev::Connected, w, ip);
            if (!err.empty()) Post({Ev::OpFailed, err});
            g_busyOp = false;
        }

        void DoDisconnect()
        {
            std::string w, err;
            if (FindWarpCli(w) && !Command(w, "disconnect", err)) Post({Ev::OpFailed, err});
            else Post({Ev::Disconnected, ""});
            g_busyOp = false;
        }

        void DoRotate(std::string baseline)
        {
            std::string w, err, ip;
            if (!FindWarpCli(w)) err = "WARP not installed";
            else if (ConfigureProxy(w, err))
            {
                // Compare against the actual pre-rotation exit, not only a
                // possibly stale IP left over from an earlier application run.
                if (GetExitIp(ip)) baseline = ip;
                if (baseline.empty()) err = "Cannot verify IP rotation without a previous exit IP.";
                else for (int attempt = 1; attempt <= 4; ++attempt)
                {
                    Post({Ev::InstallStage, "rotating IP (" + std::to_string(attempt) + "/4)"});
                    err.clear();
                    // Preserve the user's registration/account. `registration
                    // new` fails on a registered client and does not rotate it.
                    if (!Command(w, "disconnect", err) || !Command(w, "tunnel rotate-keys", err) ||
                        !Command(w, "connect", err) || !WaitForProxy(w, ip, err)) break;
                    if (ip != baseline)
                    {
                        Connected(Ev::Rotated, w, ip);
                        g_busyOp = false;
                        return;
                    }
                }
                if (err.empty()) err = "WARP reconnected, but the exit IP did not change after 4 attempts.";
            }
            Post({Ev::OpFailed, err});
            g_busyOp = false;
        }

        void DoEnsureNewIp(const std::string& last)
        {
            std::string w, ip, err;
            if (!FindWarpCli(w)) err = "WARP not installed";
            else if (ConfigureProxy(w, err) && Command(w, "connect", err) && WaitForProxy(w, ip, err))
            {
                if (!last.empty() && last == ip) { DoRotate(ip); return; }
                Connected(Ev::Connected, w, ip);
            }
            if (!err.empty()) Post({Ev::OpFailed, err});
            g_busyOp = false;
        }

        void DoInstall(bool warpToo, bool ocToo)
        {
            std::string err;
            if (warpToo)
            {
                Post({ Ev::InstallStage, "starting WARP install" });
                if (!InstallWarpPackage(err)) { Post({ Ev::InstallFailed, err }); g_busyInst = false; return; }
            }
            if (ocToo)
            {
                Post({ Ev::InstallStage, "starting opencode install" });
                if (!InstallOpencodePackage(err)) { Post({ Ev::InstallFailed, err }); g_busyInst = false; return; }
            }
            std::string w;
            bool haveW = FindWarpCli(w);
            std::string oc;
            bool haveOc = FindOpencodeExe(oc);
            Payload p{Ev::InstallDone, "", haveW, haveOc};
            p.warpExe = w; p.ocCmd = oc; Post(std::move(p));
            g_busyInst = false;
        }
    }

    // ============================================================ public

    void Pump()
    {
        std::deque<Payload> local;
        { std::lock_guard<std::mutex> lk(g_m); local.swap(g_q); }
        for (auto& p : local)
        {
            switch (p.ev)
            {
            case Ev::Probed:
                g_warpExe = p.warpExe; g_ocCmd = p.ocCmd;
                g_state = !p.warpOk ? State::NotInstalled : p.connected ? State::Connected : State::Disconnected;
                g_proxyOk = p.connected;
                g_exitIp = p.connected ? p.s : "";
                g_err.clear();
                if (p.connected) SaveLastIp(p.s);
                break;
            case Ev::Connected:
            case Ev::Rotated:
            case Ev::ExitIp:
                g_state = State::Connected;
                g_err.clear(); g_stage.clear();
                g_exitIp = p.s;
                if (!p.warpExe.empty()) g_warpExe = p.warpExe;
                g_proxyOk = !p.s.empty();
                SaveLastIp(p.s);
                break;
            case Ev::Disconnected:
                g_state = State::Disconnected;
                g_proxyOk = false; g_exitIp.clear(); g_err.clear(); g_stage.clear();
                break;
            case Ev::OpFailed:
                g_state = State::Failed;
                g_proxyOk = false; g_exitIp.clear(); g_stage.clear();
                g_err = p.s;
                break;
            case Ev::InstallStage:
                if (!p.s.empty()) g_stage = p.s;
                break;
            case Ev::InstallDone:
                if (!p.warpExe.empty()) g_warpExe = p.warpExe;
                if (!p.ocCmd.empty()) g_ocCmd = p.ocCmd;
                g_install = Install::Done;
                g_stage.clear();
                g_err.clear();
                if (p.warpOk && g_state == State::NotInstalled) g_state = State::Disconnected;
                break;
            case Ev::InstallFailed:
                g_install = Install::Failed;
                g_err = p.s;
                break;
            }
        }
    }

    State              GetState()         { return g_state; }
    bool               Busy()             { return g_busyOp || g_busyInst; }
    Install            InstallState()     { return g_install; }
    const std::string& ExitIp()           { return g_exitIp; }
    const std::string& LastIp()           { return g_lastIp; }
    const std::string& Error()            { return g_err; }
    const std::string& InstallStage()     { return g_stage; }
    bool               WarpInstalled()    { return !g_warpExe.empty(); }
    bool               OpencodeInstalled(){ return !g_ocCmd.empty(); }
    const std::string& WarpExe()          { return g_warpExe; }
    const std::string& OpencodeCmd()      { return g_ocCmd; }

    void Probe()
    {
        if (g_busyInst) return;
        if (g_busyOp.exchange(true)) return;
        LoadLastIp();
        std::thread(DoProbe).detach();
    }

    void Connect()
    {
        if (g_busyOp.exchange(true)) return;
        g_state = State::Connecting;
        g_proxyOk = false; g_exitIp.clear(); g_err.clear();
        std::thread(DoConnect).detach();
    }

    void Disconnect()
    {
        if (g_busyOp.exchange(true)) return;
        std::thread(DoDisconnect).detach();
    }

    void Rotate()
    {
        if (g_busyOp.exchange(true)) return;
        g_state = State::Connecting;
        g_proxyOk = false; g_exitIp.clear(); g_err.clear();
        std::thread(DoRotate, g_lastIp).detach();
    }

    void EnsureNewIp()
    {
        if (g_busyOp.exchange(true)) return;
        g_state = State::Connecting;
        g_proxyOk = false; g_exitIp.clear(); g_err.clear();
        std::thread(DoEnsureNewIp, g_lastIp).detach();
    }

    void RefreshExitIp()
    {
        Probe();
    }

    bool FindInstalled(std::string& exe) { return FindWarpCli(exe); }

    bool InstallRequired(std::string& err)
    {
        if (g_busyInst.exchange(true)) { err = "WARP installation is already running"; return false; }
        if (!InstallWarpPackage(err)) { g_busyInst = false; return false; }
        std::string w;
        if (!FindWarpCli(w)) { err = "WARP was not found after installation"; g_busyInst = false; return false; }
        Payload p{Ev::InstallDone, "", true, false}; p.warpExe = w; Post(std::move(p));
        g_busyInst = false;
        return true;
    }

    void InstallWarp()
    {
        if (g_busyInst.exchange(true)) return;
        g_install = Install::Downloading;
        std::thread(DoInstall, true, false).detach();
    }

    void InstallOpencode()
    {
        if (g_busyInst.exchange(true)) return;
        g_install = Install::Downloading;
        std::thread(DoInstall, false, true).detach();
    }

    void InstallAll()
    {
        if (g_busyInst.exchange(true)) return;
        g_install = Install::Downloading;
        bool needW = !WarpInstalled();
        bool needO = !OpencodeInstalled();
        std::thread(DoInstall, needW, needO).detach();
    }

    bool ProxyReachable()
    {
        return ProxyOk();
    }

    bool ProxyUrl(std::string& out)
    {
        if (g_state != State::Connected || !g_proxyOk) return false;
        out = ProxyUrlString();
        return true;
    }
}
