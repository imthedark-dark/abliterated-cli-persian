//
// Small cross-platform layer: paths, process pipes, downloads, clipboard,
// folder picker. Windows uses Win32; Linux uses POSIX + curl/zenity/xclip.
//
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace platform
{
    bool IsWindows();
    bool IsLinux();

    std::string ExePath();
    std::string ExeDir();
    std::string HomeDir();
    std::string ConfigDir();   // settings.txt / titles.txt
    std::string DataDir();     // jb.md / lastip.txt
    std::string DesktopDir();
    std::string OpencodeBinDir();

    std::string Narrow(const std::wstring& w);
    std::wstring Widen(const std::string& s);

    bool FileExists(const std::string& p);
    bool DirExists(const std::string& p);
    bool MakeDirs(const std::string& p);
    std::string Join(const std::string& a, const std::string& b);
    std::string BaseName(const std::string& p);
    // One literal argument for Spawn's platform command line (never a command).
    std::string QuoteArg(const std::string& s);

    // Finds name.exe / name.cmd / name.bat on PATH (Windows) or an executable
    // named `name` on PATH (Linux).
    bool FindOnPath(const std::string& name, std::string& out);

    // Runs a command hidden and captures stdout. Returns the exit code, or -1.
    int RunCapture(const std::string& cmd, std::string& out, int timeoutMs = 30000);

    // Downloads a URL to a file. bypassProxy ignores HTTP(S)_PROXY for the
    // download itself (the WARP proxy cannot fetch its own installer).
    bool Download(const std::string& url, const std::string& path, bool bypassProxy,
                  const std::function<void(unsigned long long, unsigned long long)>& cb,
                  std::string& err);

    // GET a URL, optionally through an HTTP proxy. Returns the body.
    bool HttpGet(const std::string& url, const std::string& proxy, std::string& body);

    bool PickFolder(std::string& out);
    void OpenUrl(const std::string& url);
    std::vector<unsigned char> ClipboardImagePng();

    // One spawned child with stdin/stdout/stderr pipes.
    struct Process
    {
        void* inW  = nullptr;   // write end of stdin
        void* outR = nullptr;   // read end of stdout
        void* errR = nullptr;   // read end of stderr
        void* proc = nullptr;   // process handle (Windows) / pid (Linux)
        void* job  = nullptr;   // Windows kill-on-close job
        int   exitCode = -1;    // set by Wait()/Alive()
    };

    bool Spawn(const std::string& exe, const std::string& cmd, const std::string& cwd,
               Process& p, std::string& err,
               const std::vector<std::string>& extraEnv = {},
               const std::string& pathAppend = {});

    int  ReadSome(Process& p, char* buf, int n, bool isErr);
    bool WriteAll(Process& p, const char* data, size_t n);
    void CloseWrite(Process& p);
    void CloseRead(Process& p, bool isErr);
    void CloseReads(Process& p);
    void CloseAll(Process& p);
    bool Wait(Process& p, int timeoutMs);
    void Kill(Process& p);
    bool Alive(Process& p);
    int  ExitCode(Process& p);
}
