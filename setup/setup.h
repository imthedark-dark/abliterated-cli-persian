//
// First-run setup: finds which coding-agent CLIs are installed, and installs the
// ones the user ticks, with their dependency (Node.js for the npm-based ones).
//
//   Node.js          winget  OpenJS.NodeJS.LTS
//   Claude Code      npm     @anthropic-ai/claude-code
//   OpenCode         npm     @opencode/cli
//   Freebuff         npm     freebuff
//   Antigravity CLI  winget  Google.AntigravityCLI   (binary: agy)
//   DeepSeek Harness detect  (binary: dsh)
//
// Package ids checked 2026-11-30 against winget's catalogue (publisher Google /
// OpenJS) and the npm registry (CodebuffAI's freebuff).
//
// Everything runs on one worker thread; the UI reads a copy of the state with
// Snapshot() each frame. Installer processes are hidden and are NOT killed if the
// app closes mid-install: stopping msiexec or npm half-way leaves a broken install.

#pragma once
#include <string>

namespace setup
{
    enum Id { Node, Claude, OpenCode, Freebuff, Antigravity, DeepSeek, Warp, Count };

    enum class Status
    {
        Unknown,        // not checked yet
        Checking,
        Installed,      // found on this machine
        Missing,
        Waiting,        // queued for install
        Installing,
        Done,           // installed by us just now
        Failed,
    };

    struct Item
    {
        Status status = Status::Unknown;
        std::string version;    // what's installed, when known
        std::string line;       // latest installer output while installing
        std::string error;      // why it failed
    };

    struct Info
    {
        const char* name;       // "Claude Code"
        const char* blurb;      // one line about it
        const char* how;        // "npm  @anthropic-ai/claude-code"
        bool viaNpm;            // needs Node.js
    };

    const Info& Describe(int id);

    // Starts a detection pass (async). Ignored while one is already running.
    void Check();

    // Installs the ticked items (async), Node.js first when it's ticked or when an
    // npm item needs it and it's missing. Ignored while busy.
    void Install(const bool want[Count]);

    bool Busy();
    void Snapshot(Item out[Count]);

    // Re-reads PATH from the registry into this process, so tools installed after
    // the app started are found (by setup and by the chat's FindExe).
    void RefreshPath();
}
