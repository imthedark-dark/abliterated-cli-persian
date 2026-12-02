//
// WARP + opencode integration. One UI-thread-only facade over Cloudflare WARP
// (`warp-cli`) and `opencode`: detection, state, IP rotation, exit IP through
// the 127.0.0.1:40000 proxy, and installers.
//
// Modeled on opencode2.txt / opencode3.txt:
//   - the proxy is only handed to opencode after an HTTPS trace succeeds;
//   - rotation reconnects with fresh tunnel keys and verifies an exit IP change
//     (max 4 attempts), while retaining the user's registration;
//   - the last verified exit IP is persisted as a comparison baseline;
//   - WARP/opencode downloads bypass the proxy they are installing;
//   - quota lines are read from opencode's own log, not just stderr.
//
// Every public operation returns immediately; work happens on short-lived
// std::threads that queue results. Pump() promotes them on the UI thread.
//
#pragma once
#include <string>

namespace warp
{
    enum class State
    {
        Unknown,
        NotInstalled,
        Disconnected,
        Connecting,
        Connected,
        Failed,
    };

    enum class Install
    {
        Idle,
        Downloading,
        Installing,
        Done,
        Failed,
    };

    void Pump();
    bool Busy();

    State              GetState();
    Install            InstallState();
    const std::string& ExitIp();
    const std::string& LastIp();
    const std::string& Error();
    const std::string& InstallStage();
    bool               WarpInstalled();
    bool               OpencodeInstalled();
    const std::string& WarpExe();
    const std::string& OpencodeCmd();

    void Probe();
    void Connect();
    void Disconnect();
    void Rotate();          // disconnect + fresh tunnel keys + connect; verifies IP changed
    void EnsureNewIp();     // rotate only if the current IP equals the persisted last IP
    void RefreshExitIp();

    void InstallWarp();
    void InstallOpencode();
    void InstallAll();
    bool FindInstalled(std::string& exe);
    bool InstallRequired(std::string& error); // blocking; setup worker only

    // True only when warp-cli is connected AND an HTTPS request through the
    // proxy answered. This is the gate before HTTP_PROXY is handed to opencode.
    bool ProxyReachable();
    bool ProxyUrl(std::string& out);   // "http://127.0.0.1:40000"
}
