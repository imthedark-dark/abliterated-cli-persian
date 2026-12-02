#pragma once
#include "../backend/warp/warp.h"

// Redirect only ui.cpp's facade calls. Tests must never install software,
// connect the host VPN, rotate its IP, or contact a model provider.
namespace test_warp
{
    using State = warp::State;
    using Install = warp::Install;
    inline State state = State::Unknown;
    inline Install install = Install::Idle;
    inline bool installed = false, opencodeInstalled = true, proxyReady = false;
    inline int connects = 0, installs = 0, installAll = 0, rotations = 0, ensures = 0;
    inline std::string error, stage, ip;
    inline State GetState() { return state; }
    inline Install InstallState() { return install; }
    inline bool WarpInstalled() { return installed; }
    inline bool OpencodeInstalled() { return opencodeInstalled; }
    inline const std::string& Error() { return error; }
    inline const std::string& InstallStage() { return stage; }
    inline const std::string& ExitIp() { return ip; }
    inline void Pump() {}
    inline void Connect() { ++connects; state = State::Connecting; }
    inline void InstallWarp() { ++installs; install = Install::Downloading; }
    inline void InstallAll() { ++installAll; install = Install::Downloading; }
    inline void EnsureNewIp() { ++ensures; state = State::Connecting; }
    inline void Rotate() { ++rotations; state = State::Connecting; }
    inline bool ProxyUrl(std::string& out)
    {
        if (state != State::Connected || !proxyReady) return false;
        out = "http://127.0.0.1:40000";
        return true;
    }
}
