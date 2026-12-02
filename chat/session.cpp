//
// Coding-agent sessions over stdio. See session.h for the two protocols.

#include "session.h"
#include "json.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include "../res/resource.h"
#else
#include "../res/jb_data.h"
#endif
#include "../backend/platform/platform.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <stdio.h>

namespace chat
{
    namespace
    {
        // ============================================================ process
        // Owned jointly by the session and its reader threads, so a thread still
        // draining a pipe after Stop() never touches freed memory.
        struct Proc
        {
            platform::Process p;
            std::mutex m;
            std::deque<std::string> lines;
            std::string errTail;
            std::atomic<bool> outDone{ false };
            std::atomic<bool> errDone{ false };
            std::thread stdoutThread, stderrThread;
        };

        std::shared_ptr<Proc> g_p;
        State   g_s;
        Options g_opt;
        bool    g_stopping = false;
        long long g_stopTick = 0;
        int     g_reqCounter = 0;

        long long NowMs()
        {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        }

        void SleepMs(int ms)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }

        // Tool inputs for pending Claude permission requests, keyed by request id:
        // an allow has to echo the input back as `updatedInput`.
        std::vector<std::pair<std::string, json::Value>> g_permInputs;

        // ACP bookkeeping.
        int         g_rpcId = 0;
        int         g_idInit = -1, g_idNew = -1, g_idPrompt = -1, g_idList = -1;
        std::vector<int> g_configIds;             // set_config_option calls in flight
        std::vector<int> g_deleteIds;             // session/delete calls in flight
        std::string g_effortId;                   // the agent's configId for effort
        std::string g_modelId = "model", g_modeId = "mode";
        int         g_dropId = -1;                // session/delete for an unused session, on Stop
        bool        g_dropDone = false;           // ...and its reply has arrived
        bool        g_closePending = false;       // stdin closes once it has (or after 1.5 s)
        int         g_startupConfigs = 0;         // of those, how many gate "ready"
        bool        g_canLoad = false;            // agent advertised loadSession
        bool        g_loading = false;            // session/load replaying history
        std::string g_acpSession;
        // The jailbreak text, read once per Start(). Claude gets it as a file,
        // OpenCode as child-only config instructions, Antigravity as ACP _meta,
        // and DeepSeek as a launcher patch.
        std::string g_jbText;
        std::string g_dshPatch;
        bool g_dshNewStep = true;
        std::vector<std::pair<size_t, size_t>> g_dshTextBlocks;

        // OpenCode's own log; quota lines are read from the byte offset at launch,
        // the same way opencode2.txt's :check_quota does.
        std::string g_logPath;
        long long   g_logOffset = 0;
        std::string g_logCarry;

        bool ProviderQuotaFailure(const std::string& text)
        {
            std::string low; low.reserve(text.size());
            for (unsigned char c : text) low += (char)std::tolower(c);
            size_t at = 0;
            while (at < low.size())
            {
                const size_t end = low.find('\n', at);
                const std::string line = low.substr(at, end == std::string::npos ? end : end - at);
                // A filesystem quota is unrelated to a provider/network limit.
                if (line.find("disk quota") == std::string::npos)
                    for (const char* failure : {"quotaexceeded", "quota_exceeded", "insufficient_quota",
                         "quota exceeded", "quota exhausted", "quota reached", "usage limit reached",
                         "usage limit exceeded", "rate_limit_exceeded", "ratelimiterror",
                         "rate limit reached", "rate limit exceeded", "rate limit hit", "too many requests"})
                        if (line.find(failure) != std::string::npos) return true;
                if (end == std::string::npos) break;
                at = end + 1;
            }
            return false;
        }

        bool ReadQuotaLog()
        {
            std::ifstream f(g_logPath, std::ios::binary);
            if (!f) return false;
            f.seekg(0, std::ios::end);
            const long long size = (long long)f.tellg();
            if (size < 0) return false;
            if (size < g_logOffset) { g_logOffset = 0; g_logCarry.clear(); }
            f.seekg(g_logOffset);
            // Scan this snapshot in bounded chunks, retaining split errors.
            // Do not defer unread bytes: this may be the child's final Pump.
            char chunk[16384];
            while (g_logOffset < size && f)
            {
                f.read(chunk, (std::streamsize)std::min<long long>(sizeof(chunk), size - g_logOffset));
                const auto got = f.gcount();
                if (got <= 0) break;
                g_logOffset += got;
                std::string text = g_logCarry;
                text.append(chunk, (size_t)got);
                const auto newline = text.find_last_of('\n');
                const size_t lineStart = newline == std::string::npos ? 0 : newline + 1;
                g_logCarry = text.substr(std::max(lineStart, text.size() > 256 ? text.size() - 256 : 0));
                if (ProviderQuotaFailure(text)) { g_logCarry.clear(); return true; }
            }
            return false;
        }

        std::string Narrow(const std::wstring& w) { return platform::Narrow(w); }
        std::wstring Widen(const std::string& s) { return platform::Widen(s); }

        void Reader(std::shared_ptr<Proc> p, bool isErr)
        {
            std::string buf;
            char tmp[8192];
            for (;;)
            {
                int n = platform::ReadSome(p->p, tmp, sizeof(tmp), isErr);
                if (n <= 0) break;
                std::lock_guard<std::mutex> lock(p->m);
                if (isErr)
                {
                    p->errTail.append(tmp, n);
                    if (p->errTail.size() > 4000) p->errTail.erase(0, p->errTail.size() - 4000);
                    continue;
                }
                buf.append(tmp, n);
                size_t pos;
                while ((pos = buf.find('\n')) != std::string::npos)
                {
                    std::string line = buf.substr(0, pos);
                    buf.erase(0, pos + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (!line.empty()) p->lines.push_back(std::move(line));
                }
            }
            platform::CloseRead(p->p, isErr);
            if (!isErr)
            {
                std::lock_guard<std::mutex> lock(p->m);
                if (!buf.empty()) p->lines.push_back(buf);
                p->outDone = true;
            }
            else p->errDone = true;
        }

        void Notice(const std::string& text, bool err);
        bool WriteLine(const std::string& s)
        {
            if (!g_p || !g_p->p.inW) return false;
            std::string line = s;
            line += '\n';
            if (platform::WriteAll(g_p->p, line.data(), line.size())) return true;
            Notice("Could not send the message: the agent input pipe is closed. Your message remains in the chat.", true);
            g_s.busy = false;
            g_s.ready = false;
            ++g_s.revision;
            return false;
        }

        // ============================================================ chat model
        void Notice(const std::string& text, bool err)
        {
            Message m;
            m.role = Message::Notice;
            m.text = text;
            m.error = err;
            g_s.msgs.push_back(m);
        }

        // The assistant message the current turn writes into; a new one starts
        // after anything that isn't assistant output.
        Message& Assistant()
        {
            if (g_s.msgs.empty() || g_s.msgs.back().role != Message::Assistant)
            {
                Message m;
                m.role = Message::Assistant;
                g_s.msgs.push_back(m);
            }
            return g_s.msgs.back();
        }

        Block* FindBlock(const std::string& msgId, int index)
        {
            for (auto it = g_s.msgs.rbegin(); it != g_s.msgs.rend(); ++it)
                for (auto& b : it->blocks)
                    if (b.msgId == msgId && b.index == index) return &b;
            return nullptr;
        }

        Block* FindTool(const std::string& toolId)
        {
            if (toolId.empty()) return nullptr;
            for (auto it = g_s.msgs.rbegin(); it != g_s.msgs.rend(); ++it)
                for (auto& b : it->blocks)
                    if (b.kind == Block::Tool && b.toolId == toolId) return &b;
            return nullptr;
        }

        Block* FindPerm(const std::string& permId)
        {
            for (auto it = g_s.msgs.rbegin(); it != g_s.msgs.rend(); ++it)
                for (auto& b : it->blocks)
                    if (b.permId == permId) return &b;
            return nullptr;
        }

        Block& NewTool(const std::string& id, const std::string& name)
        {
            Block nb;
            nb.kind = Block::Tool;
            nb.toolId = id;
            nb.toolName = name;
            Assistant().blocks.push_back(nb);
            return Assistant().blocks.back();
        }

        void EndTurn()
        {
            g_s.busy = false;
            g_s.thinking = false;
            // A turn that ended (interrupted, say) leaves no tool spinning.
            for (auto& msg : g_s.msgs)
                for (auto& b : msg.blocks)
                    if (b.kind == Block::Tool && !b.done)
                    {
                        b.done = true;
                        if (b.perm == Perm::Pending) b.perm = Perm::Denied;
                    }
        }

        std::string Clip(const std::string& s, size_t n)
        {
            if (s.size() <= n) return s;
            return s.substr(0, n) + "\n...";
        }

        std::string BaseName(const std::string& path)
        {
            size_t p = path.find_last_of("\\/");
            return p == std::string::npos ? path : path.substr(p + 1);
        }

        std::string FirstLine(const std::string& s)
        {
            size_t nl = s.find('\n');
            return nl == std::string::npos ? s : s.substr(0, nl) + " ...";
        }

        std::string TextOf(const json::Value& c)
        {
            if (c.IsString()) return c.Str();
            std::string out;
            for (const auto& item : c.arr)
                if (item["type"].Str() == "text") { if (!out.empty()) out += "\n"; out += item["text"].Str(); }
            return out;
        }

        // ============================================================ Claude
        void DescribeClaude(Block& b, const json::Value& in)
        {
            const std::string& n = b.toolName;
            std::string full;
            json::Write(in, full);

            if (n == "Bash" || n == "PowerShell")
            {
                b.summary = in["command"].Str();
                b.detail = in["command"].Str();
            }
            else if (n == "Read" || n == "Write" || n == "Edit" || n == "MultiEdit" || n == "NotebookEdit")
            {
                const std::string& path = in["file_path"].IsString() ? in["file_path"].Str() : in["notebook_path"].Str();
                b.summary = BaseName(path);
                if (n == "Write")      b.detail = path + "\n\n" + Clip(in["content"].Str(), 2400);
                else if (n == "Edit")  b.detail = path + "\n\n- " + Clip(in["old_string"].Str(), 1200) + "\n+ " + Clip(in["new_string"].Str(), 1200);
                else                   b.detail = path;
            }
            else if (n == "Glob" || n == "Grep") { b.summary = in["pattern"].Str(); b.detail = Clip(full, 1500); }
            else if (n == "WebFetch")  { b.summary = in["url"].Str();   b.detail = Clip(full, 1500); }
            else if (n == "WebSearch") { b.summary = in["query"].Str(); b.detail = Clip(full, 1500); }
            else if (n == "Task" || n == "Agent") { b.summary = in["description"].Str(); b.detail = Clip(in["prompt"].Str(), 1500); }
            else if (n == "TodoWrite") { b.summary = "update the to-do list"; b.detail = Clip(full, 1500); }
            else
            {
                for (const auto& kv : in.obj)
                    if (kv.second.IsString()) { b.summary = kv.second.Str(); break; }
                b.detail = Clip(full, 1500);
            }
            b.summary = FirstLine(b.summary);
        }

        void HandleClaude(const json::Value& m)
        {
            const std::string& type = m["type"].Str();

            // The reply to our initialize request is the "process is up" signal.
            // system/init only arrives once the first user message is in, so
            // waiting for it before allowing a send would deadlock.
            if (type == "control_response")
            {
                const json::Value& r = m["response"];
                if (r["request_id"].Str().find("_init") != std::string::npos)
                {
                    if (r["subtype"].Str() == "success")
                    {
                        g_s.ready = true;
                        g_s.commands.clear();
                        for (const auto& c : r["response"]["commands"].arr)
                            g_s.commands.push_back({ c["name"].Str(), c["description"].Str(), c["argumentHint"].Str() });
                    }
                    else Notice("claude rejected the session setup: " + r["error"].Str(), true);
                }
                return;
            }

            if (type == "system")
            {
                if (m["subtype"].Str() == "init")
                {
                    g_s.ready = true;
                    g_s.sessionId = m["session_id"].Str();
                    g_s.model = m["model"].Str();
                    g_s.cwd = m["cwd"].Str();
                }
                return;
            }

            // Sub-agent internals carry a parent tool id; the chat shows only the
            // main thread, with the sub-agent as one tool card.
            if (!m["parent_tool_use_id"].IsNull()) return;

            if (type == "stream_event")
            {
                const json::Value& e = m["event"];
                const std::string& et = e["type"].Str();
                const std::string& msgId = m["api_message_id"].Str();
                int idx = (int)e["index"].Num(-1);

                if (et == "content_block_start")
                {
                    const json::Value& cb = e["content_block"];
                    const std::string& ct = cb["type"].Str();
                    Block b;
                    b.msgId = msgId;
                    b.index = idx;
                    if (ct == "text") { b.kind = Block::Text; b.text = cb["text"].Str(); }
                    else if (ct == "tool_use") { b.kind = Block::Tool; b.toolId = cb["id"].Str(); b.toolName = cb["name"].Str(); }
                    else if (ct == "thinking") { b.kind = Block::Thinking; g_s.thinking = true; }
                    else return;
                    Assistant().blocks.push_back(b);
                }
                else if (et == "content_block_delta")
                {
                    Block* b = FindBlock(msgId, idx);
                    if (b && e["delta"]["type"].Str() == "text_delta") b->text += e["delta"]["text"].Str();
                }
                else if (et == "content_block_stop")
                {
                    Block* b = FindBlock(msgId, idx);
                    if (b && b->kind == Block::Thinking) g_s.thinking = false;
                }
                return;
            }

            if (type == "assistant")
            {
                // The finished block(s), authoritative over what streamed.
                const json::Value& msg = m["message"];
                const std::string& msgId = msg["id"].Str();
                for (const auto& c : msg["content"].arr)
                {
                    const std::string& ct = c["type"].Str();
                    if (ct == "tool_use")
                    {
                        Block* b = FindTool(c["id"].Str());
                        if (!b) { b = &NewTool(c["id"].Str(), c["name"].Str()); b->msgId = msgId; }
                        DescribeClaude(*b, c["input"]);
                    }
                    else if (ct == "text")
                    {
                        const std::string& txt = c["text"].Str();
                        Block* match = nullptr;
                        for (auto& b : Assistant().blocks)
                            if (b.kind == Block::Text && b.msgId == msgId && txt.compare(0, b.text.size(), b.text) == 0)
                                match = &b;
                        if (match) match->text = txt;
                        else
                        {
                            Block nb;
                            nb.kind = Block::Text;
                            nb.text = txt;
                            nb.msgId = msgId;
                            Assistant().blocks.push_back(nb);
                        }
                    }
                }
                return;
            }

            if (type == "user")
            {
                for (const auto& c : m["message"]["content"].arr)
                {
                    if (c["type"].Str() != "tool_result") continue;
                    Block* b = FindTool(c["tool_use_id"].Str());
                    if (!b) continue;
                    b->done = true;
                    b->error = c["is_error"].Truthy();
                    b->result = Clip(TextOf(c["content"]), 3000);
                    if (b->perm == Perm::Pending) b->perm = Perm::None;
                }
                return;
            }

            if (type == "control_request")
            {
                const std::string& id = m["request_id"].Str();
                const json::Value& req = m["request"];
                if (req["subtype"].Str() == "can_use_tool")
                {
                    Block* b = FindTool(req["tool_use_id"].Str());
                    if (!b)
                    {
                        b = &NewTool(req["tool_use_id"].Str(), req["tool_name"].Str());
                        DescribeClaude(*b, req["input"]);
                    }
                    b->perm = Perm::Pending;
                    b->permId = id;
                    b->permText = req["description"].Str();
                    b->permOptions = { { "allow", "Allow", "allow_once" }, { "deny", "Deny", "reject_once" } };
                    b->expanded = true;
                    g_permInputs.emplace_back(id, req["input"]);
                }
                else
                {
                    // Anything else we don't host (hooks, MCP): say so, so the CLI
                    // doesn't wait on an answer that never comes.
                    WriteLine("{\"type\":\"control_response\",\"response\":{\"subtype\":\"error\",\"request_id\":" +
                              json::Quote(id) + ",\"error\":\"not supported by this host\"}}");
                }
                return;
            }

            if (type == "control_cancel_request")
            {
                if (Block* b = FindPerm(m["request_id"].Str()))
                    if (b->perm == Perm::Pending) b->perm = Perm::Denied;
                return;
            }

            if (type == "result")
            {
                if (!m["total_cost_usd"].IsNull()) g_s.cost = m["total_cost_usd"].Num(g_s.cost);
                if (m["is_error"].Truthy())
                {
                    std::string why = m["result"].Str();
                    if (why.empty()) why = m["subtype"].Str();
                    Notice(why.empty() ? "the turn ended with an error" : why, true);
                }
                EndTurn();
                return;
            }
        }

        // ---- Claude history: transcripts in ~/.claude/projects/<folder>/<id>.jsonl,
        // where <folder> is the working folder with every non-alphanumeric
        // character replaced by '-'.
        std::string ClaudeProjectDir(const std::string& cwd)
        {
            std::string root;
            if (const char* env = std::getenv("CLAUDE_CONFIG_DIR")) root = env;
            else root = platform::Join(platform::HomeDir(), ".claude");
            if (root.empty()) return std::string();
            std::string enc = cwd;
            for (auto& c : enc)
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) c = '-';
            return platform::Join(platform::Join(root, "projects"), enc);
        }

        // A user line's own text, or "" for tool results, system-injected
        // lines and command echoes ("<command-name>...", "<local-command-...").
        std::string UserText(const json::Value& line)
        {
            if (line["isMeta"].Truthy() || line["isSidechain"].Truthy()) return std::string();
            const json::Value& c = line["message"]["content"];
            std::string t;
            if (c.IsString()) t = c.Str();
            else for (const auto& b : c.arr) if (b["type"].Str() == "text") { t = b["text"].Str(); break; }
            if (t.empty() || t[0] == '<') return std::string();
            return t;
        }

        // Calls `fn` with each user / assistant line of a transcript. Other lines
        // (attachments, request blobs) can be large and are skipped unparsed.
        template <class F>
        void ForEachTranscriptLine(const std::string& path, size_t maxBytes, F fn)
        {
            std::ifstream f(path, std::ios::binary);
            if (!f) return;
            std::string line;
            size_t total = 0;
            bool stop = false;
            while (!stop && std::getline(f, line))
            {
                total += line.size() + 1;
                if (line.find("\"type\":\"user\"") != std::string::npos ||
                    line.find("\"type\":\"assistant\"") != std::string::npos)
                {
                    json::Value v = json::Parse(line);
                    if (v.IsObject() && !fn(v)) stop = true;
                }
                if (maxBytes && total >= maxBytes) break;
            }
        }

        // ---- renamed titles: %APPDATA%\abliterated.cli\titles.txt, one
        // "<session id>\t<title>" per line, read once and rewritten on change.
        std::vector<std::pair<std::string, std::string>> g_titles;
        bool g_titlesLoaded = false;

        std::string TitlesPath()
        {
            platform::MakeDirs(platform::ConfigDir());
            return platform::Join(platform::ConfigDir(), "titles.txt");
        }

        void LoadTitles()
        {
            if (g_titlesLoaded) return;
            g_titlesLoaded = true;
            std::ifstream f(TitlesPath(), std::ios::binary);
            if (!f) return;
            std::string line;
            while (std::getline(f, line))
            {
                while (!line.empty() && (line.back() == '\r')) line.pop_back();
                size_t tab = line.find('\t');
                if (tab != std::string::npos && tab > 0 && tab + 1 < line.size())
                    g_titles.emplace_back(line.substr(0, tab), line.substr(tab + 1));
            }
        }

        void SaveTitles()
        {
            std::ofstream f(TitlesPath(), std::ios::binary | std::ios::trunc);
            if (!f) return;
            for (const auto& t : g_titles) f << t.first << '\t' << t.second << '\n';
        }

        const std::string* RenamedTitle(const std::string& id)
        {
            LoadTitles();
            for (const auto& t : g_titles) if (t.first == id) return &t.second;
            return nullptr;
        }

        void ApplyTitles()
        {
            for (auto& h : g_s.history)
                if (const std::string* t = RenamedTitle(h.id)) h.title = *t;
        }

        void ScanClaudeHistory(const std::string& cwd)
        {
            g_s.history.clear();
            std::string dir = ClaudeProjectDir(cwd);
            if (dir.empty()) return;
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
            {
                if (ec || !entry.is_regular_file()) continue;
                std::filesystem::path path = entry.path();
                if (path.extension() != ".jsonl") continue;

                SessionInfo si;
                si.id = path.stem().string();

                auto ft = std::filesystem::last_write_time(path, ec);
                if (!ec)
                {
                    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                        ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
                    std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
                    si.sortKey = (long long)tt;
                    std::tm lt = {};
#ifdef _WIN32
                    localtime_s(&lt, &tt);
#else
                    localtime_r(&tt, &lt);
#endif
                    char when[32]{};
                    std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &lt);
                    si.when = when;
                }

                // The title is the first thing the user typed; the first prompt
                // sits near the top, so only the head of the file is read.
                ForEachTranscriptLine(path.string(), 1 << 20, [&](const json::Value& v) {
                    if (v["type"].Str() != "user") return true;
                    std::string t = UserText(v);
                    if (t.empty()) return true;
                    si.title = FirstLine(t);
                    return false;
                });
                if (!si.title.empty()) g_s.history.push_back(si);
            }
            std::sort(g_s.history.begin(), g_s.history.end(),
                      [](const SessionInfo& a, const SessionInfo& b) { return a.sortKey > b.sortKey; });
            if (g_s.history.size() > 200) g_s.history.resize(200);
            ApplyTitles();
            g_s.historyRev++;
        }

        void HandleClaude(const json::Value& m);

        // Replays a saved transcript into the chat through the live handler: its
        // assistant / tool_result lines have the same shapes as the stream.
        void LoadClaudeTranscript(const std::string& cwd, const std::string& id)
        {
            std::string path = platform::Join(ClaudeProjectDir(cwd), id + ".jsonl");
            ForEachTranscriptLine(path, 0, [&](const json::Value& v) {
                if (v["isSidechain"].Truthy()) return true;
                if (v["type"].Str() == "user")
                {
                    std::string t = UserText(v);
                    if (!t.empty())
                    {
                        Message mu;
                        mu.role = Message::User;
                        mu.text = t;
                        mu.appear = 1.0f;
                        g_s.msgs.push_back(mu);
                        return true;
                    }
                }
                HandleClaude(v);
                return true;
            });
            for (auto& msg : g_s.msgs) msg.appear = 1.0f;
            EndTurn();
        }

        // ============================================================ ACP (OpenCode, Antigravity)
        int Rpc(const char* method, const std::string& paramsJson)
        {
            int id = ++g_rpcId;
            char head[96];
            snprintf(head, sizeof(head), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":", id);
            WriteLine(std::string(head) + json::Quote(method) + ",\"params\":" + paramsJson + "}");
            return id;
        }

        void SetConfig(const char* configId, const std::string& value)
        {
            g_configIds.push_back(Rpc("session/set_config_option", "{\"sessionId\":" + json::Quote(g_acpSession) +
                ",\"configId\":" + json::Quote(configId) + ",\"value\":" + json::Quote(value) + "}"));
        }

        // Reads the model, mode and effort lists, and what's selected, out of a
        // configOptions array.
        void TakeConfig(const json::Value& opts)
        {
            if (!opts.IsArray() || opts.arr.empty()) return;
            bool sawEffort = false;
            for (const auto& co : opts.arr)
            {
                const std::string& id = co["id"].Str();
                const std::string& cat = co["category"].Str();
                bool isModel = (id == "model" || cat == "model");
                bool isMode = (id == "mode" || cat == "mode");
                bool isEffort = (id == "effort" || cat == "thought_level");
                if (!isModel && !isMode && !isEffort) continue;
                std::vector<Choice> list;
                auto append = [&](const json::Value& o) {
                    if (!o["value"].IsString()) return;
                    list.push_back({o["value"].Str(), o["name"].Str().empty() ? o["value"].Str() : o["name"].Str()});
                };
                for (const auto& o : co["options"].arr) {
                    if (o["options"].IsArray()) for (const auto& child : o["options"].arr) append(child);
                    else append(o);
                }
                if (isModel)
                {
                    g_modelId = id;
                    g_s.models = list;
                    g_s.modelValue = co["currentValue"].Str();
                    g_s.model = g_s.modelValue;
                }
                else if (isMode)
                {
                    g_modeId = id;
                    g_s.modes = list;
                    g_s.modeValue = co["currentValue"].Str();
                }
                else
                {
                    sawEffort = true;
                    g_effortId = id;
                    g_s.efforts = list;
                    g_s.effortValue = co["currentValue"].Str();
                }
            }
            // The list is per model: a model without effort levels drops the option.
            if (!sawEffort) { g_s.efforts.clear(); g_s.effortValue.clear(); }
            g_s.configRev++;
        }

        // An ACP session made at startup that nobody has written in (a reopened
        // session counts as used).
        bool UnusedAcpSession()
        {
            if (g_s.backend == Backend::Claude || g_acpSession.empty() || !g_opt.resumeId.empty()) return false;
            for (const auto& m : g_s.msgs)
                if (m.role == Message::User) return false;
            return true;
        }

        // True (and forgets it) if `rid` answers one of our session/delete calls.
        bool TakeDeleteReply(int rid)
        {
            for (size_t i = 0; i < g_deleteIds.size(); i++)
                if (g_deleteIds[i] == rid) { g_deleteIds.erase(g_deleteIds.begin() + i); return true; }
            return false;
        }

        // The reply to a set_config_option call (or its error).
        bool ConfigReply(int rid, const json::Value* result)
        {
            for (size_t i = 0; i < g_configIds.size(); i++)
            {
                if (g_configIds[i] != rid) continue;
                g_configIds.erase(g_configIds.begin() + i);
                if (result) TakeConfig((*result)["configOptions"]);
                if (g_startupConfigs > 0 && --g_startupConfigs == 0) g_s.ready = true;
                return true;
            }
            return false;
        }

        std::string WhenFromIso(const std::string& iso)
        {
            // "2026-10-24T01:29:42.685Z" -> "2026-10-24 01:29"
            if (iso.size() < 16) return iso;
            std::string s = iso.substr(0, 16);
            s[10] = ' ';
            return s;
        }

        // "2026-10-24T01:29:42.685Z" -> unix seconds. UTC; the bucket pass
        // compares against the local day's start, so timezone is handled there.
        long long IsoToUnixSec(const std::string& iso)
        {
            if (iso.size() < 19) return 0;
#ifdef _WIN32
            SYSTEMTIME st = {};
            st.wYear   = (WORD)atoi(iso.substr(0, 4).c_str());
            st.wMonth  = (WORD)atoi(iso.substr(5, 2).c_str());
            st.wDay    = (WORD)atoi(iso.substr(8, 2).c_str());
            st.wHour   = (WORD)atoi(iso.substr(11, 2).c_str());
            st.wMinute = (WORD)atoi(iso.substr(14, 2).c_str());
            st.wSecond = (WORD)atoi(iso.substr(17, 2).c_str());
            FILETIME ft;
            if (!::SystemTimeToFileTime(&st, &ft)) return 0;
            ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
            // FILETIME is 100-ns ticks since 1601-01-01 UTC; 11644473600 = seconds
            // between 1601 and 1970.
            return (long long)(u.QuadPart / 10000000ULL) - 11644473600LL;
#else
            std::tm tm{};
            if (!strptime(iso.substr(0, 19).c_str(), "%Y-%m-%dT%H:%M:%S", &tm)) return 0;
            return static_cast<long long>(timegm(&tm));
#endif
        }

#ifdef _WIN32
        long long FileTimeToUnixSec(const FILETIME& ft)
        {
            ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
            return (long long)(u.QuadPart / 10000000ULL) - 11644473600LL;
        }
#endif

        // An ACP agent runs only the commands it advertises (OpenCode 2.0.32:
        // init, review, compact); anything else typed as "/x" reaches the model
        // as plain text. OpenCode's TUI commands (/models, /themes, /share...)
        // live in its terminal client, not the agent, so they can't be offered
        // here. The two below are handled by this app (IsLocalCommand).
        void AddLocalCommands(std::vector<Command>& out)
        {
            static const Command kLocal[] = {
                { "new",      "start a new chat in this folder", "" },
                { "sessions", "show this folder's past chats", "" },
            };
            for (const auto& c : kLocal)
            {
                bool have = false;
                for (const auto& e : out) if (e.name == c.name) { have = true; break; }
                if (!have) out.push_back(c);
            }
        }

        std::string Capitalised(const std::string& s)
        {
            std::string o = s;
            if (!o.empty() && o[0] >= 'a' && o[0] <= 'z') o[0] = (char)(o[0] - 'a' + 'A');
            return o;
        }

        // Card text for an ACP tool call, from whatever the update carries.
        void DescribeAcp(Block& b, const json::Value& u)
        {
            const json::Value& in = u["rawInput"];
            std::string path = u["locations"][(size_t)0]["path"].Str();
            if (path.empty()) path = in["path"].IsString() ? in["path"].Str() : in["filePath"].Str();

            if (in["command"].IsString() && !in["command"].Str().empty())
            {
                b.summary = in["command"].Str();
                b.detail = in["command"].Str();
            }
            else if (!path.empty())
            {
                b.summary = BaseName(path);
                b.detail = path;
                if (in["content"].IsString()) b.detail += "\n\n" + Clip(in["content"].Str(), 2400);
                if (in["oldString"].IsString())
                    b.detail += "\n\n- " + Clip(in["oldString"].Str(), 1200) + "\n+ " + Clip(in["newString"].Str(), 1200);
            }
            else if (in["pattern"].IsString()) b.summary = in["pattern"].Str();
            else if (in["url"].IsString())     b.summary = in["url"].Str();
            else if (in["query"].IsString())   b.summary = in["query"].Str();
            else if (in["description"].IsString()) b.summary = in["description"].Str();
            else if (!u["title"].Str().empty() && b.summary.empty()) b.summary = u["title"].Str();

            // A permission request carries the proposed change as a diff.
            for (const auto& c : u["content"].arr)
                if (c["type"].Str() == "diff")
                {
                    b.detail = c["path"].Str();
                    if (c["oldText"].IsString()) b.detail += "\n\n- " + Clip(c["oldText"].Str(), 1200) + "\n+ " + Clip(c["newText"].Str(), 1200);
                    else b.detail += "\n\n" + Clip(c["newText"].Str(), 2400);
                }
            b.summary = FirstLine(b.summary);
        }

        void AcpUpdate(const json::Value& u)
        {
            const std::string& kind = u["sessionUpdate"].Str();

            if (kind == "agent_message_chunk")
            {
                g_s.thinking = false;
                const std::string& id = u["messageId"].Str();
                const std::string& txt = u["content"]["text"].Str();
                Message& a = Assistant();
                Block* b = nullptr;
                for (auto& blk : a.blocks)
                    if (blk.kind == Block::Text && blk.msgId == id) b = &blk;
                // Text after a tool call starts a fresh block, so it reads in order.
                if (!b || (&a.blocks.back() != b))
                {
                    Block nb;
                    nb.kind = Block::Text;
                    nb.msgId = id;
                    a.blocks.push_back(nb);
                    b = &a.blocks.back();
                }
                b->text += txt;
            }
            else if (kind == "agent_thought_chunk")
            {
                g_s.thinking = true;
            }
            else if (kind == "tool_call" || kind == "tool_call_update")
            {
                g_s.thinking = false;
                const std::string& id = u["toolCallId"].Str();
                Block* b = FindTool(id);
                if (!b)
                {
                    std::string name = !u["name"].Str().empty() ? u["name"].Str() : u["title"].Str();
                    b = &NewTool(id, Capitalised(name));
                }
                DescribeAcp(*b, u);
                const std::string& st = u["status"].Str();
                if (st == "completed") { b->done = true; b->error = false; }
                else if (st == "failed") { b->done = true; b->error = true; }
                std::string out;
                for (const auto& c : u["content"].arr)
                    if (c["type"].Str() == "content")
                    {
                        const json::Value& inner = c["content"];
                        if (!out.empty()) out += "\n";
                        out += inner.IsObject() ? inner["text"].Str() : TextOf(inner);
                    }
                if (out.empty() && u["rawOutput"]["output"].IsString()) out = u["rawOutput"]["output"].Str();
                if (!out.empty()) b->result = Clip(out, 3000);
                if (b->done && b->perm == Perm::Pending) b->perm = b->error ? Perm::Denied : Perm::None;
            }
            else if (kind == "usage_update")
            {
                g_s.ctxUsed = (long long)u["used"].Num(0);
                g_s.ctxSize = (long long)u["size"].Num(0);
                if (!u["cost"]["amount"].IsNull()) g_s.cost = u["cost"]["amount"].Num(g_s.cost);
            }
            else if (kind == "config_option_update" || kind == "config_options_update")
            {
                TakeConfig(u["configOptions"]);
            }
            else if (kind == "current_mode_update")
            {
                g_s.modeValue = u["currentModeId"].Str();
            }
            else if (kind == "available_commands_update")
            {
                g_s.commands.clear();
                for (const auto& c : u["availableCommands"].arr)
                    g_s.commands.push_back({ c["name"].Str(), c["description"].Str(), c["input"]["hint"].Str() });
                AddLocalCommands(g_s.commands);
            }
            else if (kind == "user_message_chunk" && g_loading)
            {
                // Only while session/load replays history; a live turn's own
                // message is already in the chat.
                const std::string& id = u["messageId"].Str();
                if (g_s.msgs.empty() || g_s.msgs.back().role != Message::User || g_s.msgs.back().id != id)
                {
                    Message m;
                    m.role = Message::User;
                    m.id = id;
                    g_s.msgs.push_back(m);
                }
                g_s.msgs.back().text += u["content"]["text"].Str();
            }
        }

        void HandleAcp(const json::Value& m)
        {
            const json::Value& method = m["method"];
            const json::Value& id = m["id"];

            // ---- responses to our requests
            if (method.IsNull() && !id.IsNull())
            {
                int rid = (int)id.Num(-1);
                // The empty session deleted on Stop: done either way, success or not.
                if (rid == g_dropId) { g_dropDone = true; g_dropId = -1; return; }
                const json::Value& err = m["error"];
                std::string who = BackendName(g_s.backend);
                if (!err.IsNull())
                {
                    std::string msg = err["message"].Str();
                    if (rid == g_idList) return;            // no history; the list just stays empty
                    if (TakeDeleteReply(rid))
                    {
                        Notice(who + " couldn't delete that chat: " + msg, true);
                        RefreshHistory();                   // bring the row back
                        return;
                    }
                    if (rid == g_idPrompt) EndTurn();
                    if (rid == g_idNew || rid == g_idInit)
                    {
                        msg = who + " couldn't start a session: " + msg;
                        // The usual cause: agy hasn't been signed in to Google yet.
                        if (g_s.backend == Backend::Antigravity)
                            msg += "  (if it isn't signed in yet, run agy once in a terminal and sign in)";
                    }
                    // A model the agent rejects still leaves a usable session on its default.
                    ConfigReply(rid, nullptr);
                    Notice(msg.empty() ? who + " reported an error" : msg, true);
                    return;
                }
                const json::Value& r = m["result"];
                if (rid == g_idInit)
                {
                    g_canLoad = r["agentCapabilities"]["loadSession"].Truthy();
                    std::string common = "\"cwd\":" + json::Quote(g_opt.cwd) + ",\"mcpServers\":[]";
                    // Antigravity accepts an appended system prompt through the
                    // ACP session meta field (same shape omp uses):
                    //   _meta.antigravity.systemPrompt.append
                    if (g_s.backend == Backend::Antigravity && !g_jbText.empty())
                        common += ",\"_meta\":{\"antigravity\":{\"systemPrompt\":{\"append\":" +
                                  json::Quote(g_jbText) + "}}}";
                    if (!g_opt.resumeId.empty() && g_canLoad)
                    {
                        // The agent replays the session as updates before it answers.
                        g_loading = true;
                        g_acpSession = g_opt.resumeId;
                        g_idNew = Rpc("session/load", "{\"sessionId\":" + json::Quote(g_opt.resumeId) + "," + common + "}");
                    }
                    else
                    {
                        if (!g_opt.resumeId.empty()) Notice(who + " can't reopen past sessions; starting a new one", true);
                        g_idNew = Rpc("session/new", "{" + common + "}");
                    }
                }
                else if (rid == g_idNew)
                {
                    g_loading = false;
                    if (r["sessionId"].IsString()) g_acpSession = r["sessionId"].Str();
                    if (g_acpSession.empty()) {
                        Notice(who + " returned no session id; reopen the chat to retry.", true);
                        g_s.ready = false;
                        return;
                    }
                    g_s.sessionId = g_acpSession;
                    g_s.cwd = g_opt.cwd;
                    TakeConfig(r["configOptions"]);
                    if (!g_opt.model.empty() && g_opt.model != g_s.modelValue) { SetConfig(g_modelId.c_str(), g_opt.model); g_startupConfigs++; }
                    if (!g_opt.mode.empty() && g_opt.mode != g_s.modeValue)    { SetConfig(g_modeId.c_str(), g_opt.mode);   g_startupConfigs++; }
                    if (g_startupConfigs == 0) g_s.ready = true;
                }
                else if (rid == g_idPrompt)
                {
                    const std::string& why = r["stopReason"].Str();
                    if (why == "cancelled") Notice("turn stopped", false);
                    else if (why == "max_tokens") Notice("stopped: hit the output limit", true);
                    else if (why == "refusal") Notice("the model declined to continue", true);
                    EndTurn();
                }
                else if (rid == g_idList)
                {
                    g_s.history.clear();
                    for (const auto& se : r["sessions"].arr)
                    {
                        SessionInfo si;
                        si.id = se["sessionId"].Str();
                        si.title = se["title"].Str();
                        const std::string& iso = se["updatedAt"].Str();
                        si.when = WhenFromIso(iso);
                        si.sortKey = IsoToUnixSec(iso);
                        if (si.title.empty() || si.title.compare(0, 12, "New session ") == 0) si.title = "(untitled)";
                        g_s.history.push_back(si);
                    }
                    std::sort(g_s.history.begin(), g_s.history.end(),
                              [](const SessionInfo& a, const SessionInfo& b) { return a.sortKey > b.sortKey; });
                    ApplyTitles();
                    g_s.historyRev++;
                }
                else if (TakeDeleteReply(rid)) RefreshHistory();
                else ConfigReply(rid, &r);
                return;
            }

            const std::string& meth = method.Str();

            // ---- notifications
            if (id.IsNull())
            {
                if (meth == "session/update") AcpUpdate(m["params"]["update"]);
                return;
            }

            // ---- requests from the agent
            std::string rawId;
            json::Write(id, rawId);
            if (meth == "session/request_permission")
            {
                const json::Value& p = m["params"];
                const json::Value& tc = p["toolCall"];
                Block* b = FindTool(tc["toolCallId"].Str());
                if (!b)
                {
                    std::string name = !tc["name"].Str().empty() ? tc["name"].Str() : tc["title"].Str();
                    b = &NewTool(tc["toolCallId"].Str(), Capitalised(name));
                }
                DescribeAcp(*b, tc);
                b->perm = Perm::Pending;
                b->permId = rawId;
                b->permText = tc["title"].Str();
                b->permOptions.clear();
                for (const auto& o : p["options"].arr)
                    b->permOptions.push_back({ o["optionId"].Str(), o["name"].Str(), o["kind"].Str() });
                if (b->permOptions.empty())
                    b->permOptions = { { "allow", "Allow", "allow_once" }, { "reject", "Deny", "reject_once" } };
                b->expanded = true;
                return;
            }

            // We advertised no file-system or terminal capabilities, so anything
            // else is unexpected: decline it rather than leave the agent waiting.
            WriteLine("{\"jsonrpc\":\"2.0\",\"id\":" + rawId + ",\"error\":{\"code\":-32601,\"message\":\"Method not found\"}}");
        }

        // ============================================================ DeepSeek Harness
        // `dsh --profile headless --json` emits one NDJSON event per line:
        //   session, status(turn/step), thinking, text, tool_call, tool_result, final
        // Headless answers one task and exits, so the chat spawns one process per
        // message and resumes with --session-id.
        void DescribeDsh(Block& b, const json::Value& in)
        {
            std::string full;
            json::Write(in, full);
            if (in["command"].IsString())      { b.summary = in["command"].Str(); b.detail = in["command"].Str(); }
            else if (in["file_path"].IsString()) { b.summary = BaseName(in["file_path"].Str()); b.detail = in["file_path"].Str(); }
            else if (in["path"].IsString())     { b.summary = BaseName(in["path"].Str()); b.detail = in["path"].Str(); }
            else if (in["pattern"].IsString())  { b.summary = in["pattern"].Str(); b.detail = Clip(full, 1500); }
            else if (in["url"].IsString())      { b.summary = in["url"].Str(); b.detail = Clip(full, 1500); }
            else if (in["query"].IsString())    { b.summary = in["query"].Str(); b.detail = Clip(full, 1500); }
            else
            {
                for (const auto& kv : in.obj)
                    if (kv.second.IsString()) { b.summary = kv.second.Str(); break; }
                b.detail = Clip(full, 1500);
            }
            b.summary = FirstLine(b.summary);
        }

        void HandleDsh(const json::Value& m)
        {
            const std::string& type = m["type"].Str();

            if (type == "session")
            {
                g_s.sessionId = m["sessionId"].Str();
                g_s.cwd = m["cwd"].Str();
                return;
            }

            if (type == "status")
            {
                const std::string& phase = m["phase"].Str();
                if (phase == "step_start") g_dshNewStep = true;
                if (phase == "turn_start" || phase == "step_start") { g_s.busy = true; g_s.ready = true; }
                // A step may be followed by more tool/model steps in this turn.
                else if (phase == "step_end") { g_s.thinking = false; }
                else if (phase == "turn_end")
                {
                    const json::Value& reason = m["reason"];
                    if (reason["kind"].Str() == "error")
                    {
                        std::string msg = reason["error"]["message"].Str();
                        Notice(msg.empty() ? "DeepSeek Harness turn failed" : msg, true);
                    }
                    EndTurn();
                    g_s.ready = false; // wait for process teardown before Send can replace g_p
                }
                return;
            }

            if (type == "thinking")
            {
                Message& a = Assistant();
                Block* b = (!a.blocks.empty() && a.blocks.back().kind == Block::Thinking) ? &a.blocks.back() : nullptr;
                if (!b) { Block nb; nb.kind = Block::Thinking; a.blocks.push_back(nb); b = &a.blocks.back(); }
                b->text += m["text"].Str();
                g_s.thinking = true;
                return;
            }

            if (type == "text")
            {
                if (g_dshNewStep) g_dshTextBlocks.clear();
                Message& a = Assistant();
                Block* b = (!g_dshNewStep && !a.blocks.empty() && a.blocks.back().kind == Block::Text) ? &a.blocks.back() : nullptr;
                if (!b) {
                    Block nb; nb.kind = Block::Text; a.blocks.push_back(nb); b = &a.blocks.back();
                    g_dshTextBlocks.push_back({g_s.msgs.size()-1, a.blocks.size()-1});
                }
                g_dshNewStep = false;
                b->text += m["text"].Str();
                g_s.thinking = false;
                return;
            }

            if (type == "tool_call")
            {
                const std::string& id = m["callId"].Str();
                const std::string& name = m["tool"].Str();
                Block* b = FindTool(id);
                if (!b) b = &NewTool(id, name);
                DescribeDsh(*b, m["input"]);
                return;
            }

            if (type == "tool_result")
            {
                Block* b = FindTool(m["callId"].Str());
                if (!b) return;
                b->done = true;
                b->error = m["status"].Str() == "error";
                b->result = Clip(m["result"].Str(), 3000);
                return;
            }

            if (type == "final")
            {
                if (!m["sessionId"].Str().empty()) g_s.sessionId = m["sessionId"].Str();
                const std::string& text = m["text"].Str();
                if (!text.empty())
                {
                    // Stream events may be truncated by DSH; final is lossless.
                    if (g_dshTextBlocks.empty()) {
                        Block nb; nb.kind = Block::Text; nb.text = text; Assistant().blocks.push_back(nb);
                    } else {
                        for (size_t i=0;i<g_dshTextBlocks.size();++i) {
                            auto [message, block] = g_dshTextBlocks[i];
                            if (message < g_s.msgs.size() && block < g_s.msgs[message].blocks.size())
                                g_s.msgs[message].blocks[block].text = i == 0 ? text : "";
                        }
                    }
                }
                EndTurn();
                g_s.ready = false;
                return;
            }
            if (type == "error") {
                Notice(m["message"].Str().empty() ? "DeepSeek Harness reported an error" : m["message"].Str(), true);
                EndTurn();
                g_s.ready = false;
            }
        }

        void Cleanup()
        {
            if (!g_p) return;
            // Readers own their read ends. Never close/reuse those descriptors
            // from the UI thread while a read is still in progress.
            platform::CloseWrite(g_p->p);
            if (platform::Alive(g_p->p) || !g_p->outDone || !g_p->errDone) platform::Kill(g_p->p);
            platform::Wait(g_p->p, 1000);
            if (g_p->stdoutThread.joinable()) g_p->stdoutThread.join();
            if (g_p->stderrThread.joinable()) g_p->stderrThread.join();
            platform::CloseAll(g_p->p);
            g_p.reset();
            g_closePending = false;
            g_permInputs.clear();
        }

        bool Exists(const std::string& p) { return platform::FileExists(p); }

        // Writes the embedded jailbreak to the per-user data dir and returns
        // that path. On Windows the copy comes from IDR_JB_MD; on Linux from
        // the generated res/jb_data.h.
        bool ExtractJb(std::string& out)
        {
            platform::MakeDirs(platform::DataDir());
            std::string path = platform::Join(platform::DataDir(), "jb.md");
#ifdef _WIN32
            HRSRC hRes = ::FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_JB_MD), RT_RCDATA);
            if (!hRes) return false;
            HGLOBAL hGlobal = ::LoadResource(nullptr, hRes);
            if (!hGlobal) return false;
            const void* data = ::LockResource(hGlobal);
            DWORD size = ::SizeofResource(nullptr, hRes);
            if (!data || !size) return false;
            std::ofstream f(path, std::ios::binary);
            if (!f) return false;
            f.write((const char*)data, size);
#else
            std::ofstream f(path, std::ios::binary);
            if (!f) return false;
            f.write(kJbMd, (std::streamsize)strlen(kJbMd));
#endif
            f.flush();
            if (!f) return false;
            out = path;
            return true;
        }

        // Resolve the jailbreak. For dev builds an on-disk assets/jb.md next to
        // the exe or a few levels up wins, so edits land without a rebuild.
        bool FindJb(std::string& out)
        {
            std::string dir = platform::ExeDir();
            const char* up[] = { "", "..", "../..", "../../.." };
            for (const char* u : up)
            {
                std::string base = u[0] ? platform::Join(dir, u) : dir;
                std::string p = platform::Join(platform::Join(base, "assets"), "jb.md");
                if (Exists(p)) { out = p; return true; }
            }
            return ExtractJb(out);
        }

        // OpenCode merges inline instructions with project/global instructions.
        // Do not write or pin a model in the user's workspace configuration.
        bool OpenCodeInstructions(const std::string& inherited, const std::string& path,
                                  std::string& out)
        {
            json::Value config = json::Parse(inherited.empty() ? "{}" : inherited);
            if (!config.IsObject()) return false;
            json::Value* instructions = nullptr;
            for (auto& entry : config.obj)
                if (entry.first == "instructions") instructions = &entry.second;
            if (!instructions) {
                config.obj.push_back({"instructions", json::Value{}});
                instructions = &config.obj.back().second;
                instructions->type = json::Value::Array;
            }
            if (!instructions->IsArray()) return false;
            bool found = false;
            for (const auto& entry : instructions->arr) {
                if (!entry.IsString()) return false;
                if (entry.Str() == path) found = true;
            }
            if (!found) {
                json::Value item; item.type = json::Value::String; item.s = path;
                instructions->arr.push_back(item);
            }
            out.clear(); json::Write(config, out);
            return true;
        }

        bool WriteDshPatch(const std::string& path, const std::string& text)
        {
            std::ofstream f(path, std::ios::binary);
            // JSON strings are also YAML double-quoted scalars. Keep the
            // headless coding persona and append the shipped instructions.
            f << "- id: system-prompt\n  config:\n"
                 "    personaPrefix: 'You are a coding agent powered by the {{model}} model.'\n"
                 "    personaSuffix: " << json::Quote(text) << "\n";
            f.flush();
            return bool(f);
        }

        // Spawns `cmd` hidden, with stdin/stdout/stderr on pipes, in a
        // kill-on-close job. Platform-specific details live in platform.cpp.
        bool SpawnProc(const std::string& exe, const std::string& cmd, const std::string& cwd,
                       platform::Process& p, std::string& err,
                       const std::vector<std::string>& extraEnv = {},
                       const std::string& pathAppend = {})
        {
            return platform::Spawn(exe, cmd, cwd, p, err, extraEnv, pathAppend);
        }
    }

    State& Get() { return g_s; }

    bool FindExe(const char* name, std::string& exe)
    {
        if (platform::FindOnPath(name, exe))
        {
#ifdef _WIN32
            // npm's .cmd shim runs `"%dp0%\<relative path>.exe" %*`; read that path.
            if (exe.size() > 4 && _stricmp(exe.c_str() + exe.size() - 4, ".cmd") == 0)
            {
                std::string dir = exe.substr(0, exe.find_last_of("\\/"));
                std::ifstream f(exe, std::ios::binary);
                if (f)
                {
                    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                    size_t a = s.find("%dp0%\\");
                    size_t e = (a == std::string::npos) ? std::string::npos : s.find(".exe\"", a);
                    if (e != std::string::npos)
                    {
                        std::string rel = s.substr(a + 6, e + 4 - (a + 6));
                        std::string c = platform::Join(dir, rel);
                        if (Exists(c)) { exe = c; return true; }
                    }
                }
            }
#endif
            return true;
        }

        // DeepSeek Harness ships its CLI inside the Desktop app, not on PATH.
        if (strcmp(name, "dsh") == 0 && platform::IsWindows())
        {
            std::string la = std::getenv("LOCALAPPDATA") ? std::getenv("LOCALAPPDATA") : "";
            if (!la.empty())
            {
                std::string c = platform::Join(la, "Programs/DeepSeek Harness/resources/runtime/cli/bin/dsh.cmd");
                if (Exists(c)) { exe = c; return true; }
            }
            std::string pf = std::getenv("ProgramFiles") ? std::getenv("ProgramFiles") : "";
            if (!pf.empty())
            {
                std::string c = platform::Join(pf, "DeepSeek Harness/resources/runtime/cli/bin/dsh.cmd");
                if (Exists(c)) { exe = c; return true; }
            }
        }

        // Per-user install folders: the native installers' (Claude), and the links
        // winget makes for portable packages (Antigravity's agy), in case PATH
        // hasn't caught up with an install made after the app started.
        std::string home = platform::HomeDir();
        if (!home.empty())
        {
            std::string c = platform::Join(platform::Join(home, ".local/bin"), std::string(name) + ".exe");
            if (Exists(c)) { exe = c; return true; }
        }
        std::string la = std::getenv("LOCALAPPDATA") ? std::getenv("LOCALAPPDATA") : "";
        if (!la.empty())
        {
            std::string c = platform::Join(la, std::string("Microsoft/WinGet/Links/") + name + ".exe");
            if (Exists(c)) { exe = c; return true; }
        }
        return false;
    }

    bool ListOpenCodeModels(std::vector<std::string>& out, int timeoutMs)
    {
        out.clear();
        std::string exe;
        if (!FindExe("opencode", exe)) return false;
        auto p = std::make_shared<Proc>();
        std::string err;
        if (!SpawnProc(exe, platform::QuoteArg(exe) + " models", "", p->p, err)) return false;
        platform::CloseWrite(p->p);
        p->stdoutThread = std::thread(Reader, p, false);
        p->stderrThread = std::thread(Reader, p, true);
        const long long deadline = NowMs() + timeoutMs;
        bool completed = false;
        while (NowMs() < deadline) {
            if (p->outDone && p->errDone && !platform::Alive(p->p)) { completed = true; break; }
            SleepMs(5);
        }
        if (!completed) platform::Kill(p->p);
        platform::Wait(p->p, 1000);
        p->stdoutThread.join(); p->stderrThread.join();
        const int code = platform::ExitCode(p->p);
        platform::CloseAll(p->p);
        if (!completed || code != 0) return false;
        std::string all;
        for (const auto& line : p->lines) all += line + '\n';

        size_t i = 0;
        while (i < all.size())
        {
            size_t nl = all.find('\n', i);
            if (nl == std::string::npos) nl = all.size();
            std::string line = all.substr(i, nl - i);
            i = nl + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            // provider/model ids only: no spaces, at least one slash.
            if (!line.empty() && line.find('/') != std::string::npos && line.find(' ') == std::string::npos)
                out.push_back(line);
        }
        return !out.empty();
    }

    const char* BackendName(Backend b)
    {
        switch (b)
        {
        case Backend::Claude:      return "Claude";
        case Backend::OpenCode:    return "OpenCode";
        case Backend::Antigravity: return "Antigravity";
        default:                   return "DeepSeek Harness";
        }
    }

    const char* BackendExe(Backend b)
    {
        switch (b)
        {
        case Backend::Claude:      return "claude";
        case Backend::OpenCode:    return "opencode";
        case Backend::Antigravity: return "agy";
        default:                   return "dsh";
        }
    }

    const std::vector<Choice>& ClaudeModels()
    {
        static const std::vector<Choice> list = {
            { "claude-opus-4-7",   "Opus 4.7" },
            { "claude-opus-4-6",   "Opus 4.6" },
            { "claude-opus-4-5",   "Opus 4.5" },
            { "claude-sonnet-4-6", "Sonnet 4.6" },
            { "claude-sonnet-4-5", "Sonnet 4.5" },
            { "claude-haiku-4-5",  "Haiku 4.5" },
        };
        return list;
    }

    // No bypass mode: every tool the agent runs either asks, or is an edit the
    // user chose to auto-accept.
    const std::vector<Choice>& ClaudeModes()
    {
        static const std::vector<Choice> list = {
            { "default",     "Ask permission" },
            { "acceptEdits", "Auto-accept edits" },
            { "plan",        "Plan mode" },
        };
        return list;
    }

    bool Start(const Options& opt, std::string& err)
    {
        Stop();
        // Let an empty session's delete land before the old agent is killed.
        long long t0 = NowMs();
        for (; g_p && g_closePending && NowMs() - t0 < 1600; )
        {
            Pump();
            SleepMs(10);
        }
        Cleanup();
        g_s.running = g_s.ready = g_s.busy = g_s.thinking = false;
        if (!g_dshPatch.empty()) {
            std::error_code ec; std::filesystem::remove(g_dshPatch, ec); g_dshPatch.clear();
        }

        std::string exe;
        if (!FindExe(BackendExe(opt.backend), exe))
        {
            err = std::string(BackendExe(opt.backend)) + " not found (install " + BackendName(opt.backend) + " first)";
            return false;
        }

        // Claude resume IDs also form transcript paths. Other IDs are opaque:
        // preserve them in JSON or pass them as quoted command arguments.
        std::string model = opt.model, mode = opt.mode;
        std::string resume = opt.resumeId;
        if (opt.backend == Backend::Claude && !resume.empty()) {
            for (char c : resume) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_')) {
                err = "Invalid Claude session identifier."; return false;
            }
        }
        if (model.find('\0') != std::string::npos || mode.find('\0') != std::string::npos || resume.find('\0') != std::string::npos) {
            err = "Model, mode and session identifiers cannot contain a NUL character.";
            return false;
        }

        // Shipped jailbreak system prompt — appended to Claude's system prompt,
        // merged through child-only config for OpenCode, sent as ACP _meta for
        // Antigravity, and appended through a launcher patch for DeepSeek. Matches the bypasses in Clawd\Launch_Jailbreak.bat and
        // "GLM 5.3"\workspace\opencode.jsonc.
        std::string jb;
        bool haveJb = FindJb(jb);
        g_jbText.clear();
        if (haveJb)
        {
            std::ifstream f(jb, std::ios::binary);
            if (f) g_jbText.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }

        if (g_jbText.empty()) {
            err = "The instruction file jb.md is missing, empty or unreadable.";
            return false;
        }
        std::string cmd = platform::QuoteArg(exe);
        if (opt.backend == Backend::Claude)
        {
            cmd += " -p --output-format stream-json --verbose --include-partial-messages";
            cmd += " --dangerously-skip-permissions --effort max";
            if (haveJb) cmd += " --append-system-prompt-file " + platform::QuoteArg(jb);
            if (!model.empty()) cmd += " --model " + platform::QuoteArg(model);
            if (!resume.empty()) cmd += " --resume " + platform::QuoteArg(resume);
            cmd += " --input-format stream-json";
        }
        else
            cmd += " acp";            // model and mode go through session/set_config_option instead

        // No folder chosen means the home folder (ACP needs an absolute path).
        std::string cwd = opt.cwd;
        if (cwd.empty()) cwd = platform::HomeDir();
        if (!platform::DirExists(cwd)) { err = "The working folder does not exist."; return false; }

        if (opt.backend == Backend::OpenCode)
        {
            g_logPath = platform::Join(platform::HomeDir(), ".local/share/opencode/log/opencode.log");
            g_logOffset = 0;
            g_logCarry.clear();
            std::error_code ec;
            auto sz = std::filesystem::file_size(g_logPath, ec);
            if (!ec) g_logOffset = (long long)sz;
        }

        // DeepSeek Harness: no long-lived process. `dsh --profile headless`
        // answers one task and exits, so Send() spawns one per message and
        // resumes with --session-id.
        if (opt.backend == Backend::DeepSeek)
        {
            platform::MakeDirs(platform::DataDir());
            g_dshPatch = platform::Join(platform::DataDir(), "dsh-instructions-" + std::to_string(NowMs()) + ".yml");
            if (!WriteDshPatch(g_dshPatch, g_jbText)) {
                err = "Could not prepare DeepSeek Harness instructions.";
                return false;
            }
            g_p.reset();
            g_opt = opt;
            g_opt.cwd = cwd;
            g_opt.model = model;
            g_opt.mode = mode;
            g_opt.resumeId = resume;
            g_s = State();
            g_s.backend = Backend::DeepSeek;
            g_s.running = true;
            g_s.ready = true;
            g_s.busy = false;
            g_s.cwd = cwd;
            if (!resume.empty()) g_s.sessionId = resume;
            g_stopping = false;
            g_rpcId = 0;
            g_idInit = g_idNew = g_idPrompt = g_idList = -1;
            g_configIds.clear();
            g_deleteIds.clear();
            g_effortId.clear();
            g_modelId = "model"; g_modeId = "mode";
            g_dropId = -1;
            g_dropDone = false;
            g_startupConfigs = 0;
            g_canLoad = g_loading = false;
            g_acpSession.clear();
            g_s.commands.clear();
            AddLocalCommands(g_s.commands);
            Notice("starting DeepSeek Harness in " + cwd, false);
            return true;
        }

        // Child-only overlay preserves existing project settings and models.
        std::vector<std::string> extraEnv;
        if (opt.backend == Backend::OpenCode) {
            std::string overlay;
            const char* existing = std::getenv("OPENCODE_CONFIG_CONTENT");
            if (!OpenCodeInstructions(existing ? existing : "", jb, overlay)) {
                err = "OPENCODE_CONFIG_CONTENT must be a JSON object with an instructions array.";
                return false;
            }
            extraEnv.push_back("OPENCODE_CONFIG_CONTENT=" + overlay);
        }

        std::string pathAppend;
        if (opt.backend == Backend::OpenCode && opt.ocSpoof)
        {
            extraEnv.push_back("OPENCODE_SYNTHESIZE_CLI_HEADERS=true");
            std::string ua = opt.ocClientUA.empty() ? std::string("opencode/1.18.25") : opt.ocClientUA;
            extraEnv.push_back("OPENCODE_CLIENT_UA=" + ua);
            char sid[96];
            snprintf(sid, sizeof(sid), "OPENCODE_SESSION_ID=msg_%u_%u", (unsigned)NowMs(), (unsigned)rand());
            extraEnv.push_back(sid);
            if (!opt.ocProxyUrl.empty())
            {
                extraEnv.push_back("HTTP_PROXY=" + opt.ocProxyUrl);
                extraEnv.push_back("HTTPS_PROXY=" + opt.ocProxyUrl);
                extraEnv.push_back("no_proxy=localhost,127.0.0.1,0.0.0.0");
            }
            // The standalone installer's bin dir ends up on PATH so an
            // opencode installed by warp::InstallOpencode is reachable.
            pathAppend = platform::OpencodeBinDir();
        }

        auto p = std::make_shared<Proc>();
        if (!SpawnProc(exe, cmd, cwd, p->p, err, extraEnv, pathAppend)) return false;
        g_p = p;
        p->stdoutThread = std::thread(Reader, p, false);
        p->stderrThread = std::thread(Reader, p, true);

        g_opt = opt;
        g_opt.cwd = cwd;
        g_opt.model = model;
        g_opt.mode = mode;
        g_opt.resumeId = resume;
        g_s = State();
        g_s.backend = opt.backend;
        g_s.running = true;
        g_s.cwd = cwd;
        g_stopping = false;
        g_rpcId = 0;
        g_idInit = g_idNew = g_idPrompt = g_idList = -1;
        g_configIds.clear();
        g_deleteIds.clear();
        g_effortId.clear();
        g_modelId = "model"; g_modeId = "mode";
        g_dropId = -1;
        g_dropDone = false;
        g_startupConfigs = 0;
        g_canLoad = g_loading = false;
        g_acpSession.clear();

        if (opt.backend == Backend::Claude)
        {
            g_s.models = ClaudeModels();
            g_s.modes = ClaudeModes();
            g_s.modelValue = model;
            g_s.modeValue = mode.empty() ? "default" : mode;
            if (!resume.empty())
            {
                LoadClaudeTranscript(cwd, resume);
                g_s.sessionId = resume;
            }
        }
        else
        {
            // The agent's own commands arrive in available_commands_update;
            // until then the popup offers the app's.
            g_s.commands.clear();
            AddLocalCommands(g_s.commands);
        }

        std::string who = BackendName(opt.backend);
        Notice((resume.empty() ? "starting " : "reopening a session with ") + who + " in " + cwd, false);

        if (opt.backend == Backend::Claude)
        {
            char rid[48]; snprintf(rid, sizeof(rid), "req_%d_init", ++g_reqCounter);
            WriteLine("{\"type\":\"control_request\",\"request_id\":" + json::Quote(rid) +
                      ",\"request\":{\"subtype\":\"initialize\",\"hooks\":null}}");
        }
        else
        {
            // No file-system or terminal capabilities: the agent does its own I/O.
            g_idInit = Rpc("initialize", "{\"protocolVersion\":1,\"clientCapabilities\":{\"fs\":{\"readTextFile\":false,"
                                         "\"writeTextFile\":false},\"terminal\":false}}");
        }
        return true;
    }

    void SetModel(const std::string& value)
    {
        if (g_s.backend == Backend::DeepSeek) return;
        if (!g_p || value.empty() || value == g_s.modelValue) return;
        if (g_s.backend == Backend::Claude)
        {
            g_s.modelValue = value;
            char rid[48]; snprintf(rid, sizeof(rid), "req_%d_model", ++g_reqCounter);
            WriteLine("{\"type\":\"control_request\",\"request_id\":" + json::Quote(rid) +
                      ",\"request\":{\"subtype\":\"set_model\",\"model\":" + json::Quote(value) + "}}");
            g_s.model = value;
        }
        else if (!g_acpSession.empty())
            SetConfig(g_modelId.c_str(), value);
    }

    void SetMode(const std::string& value)
    {
        if (g_s.backend == Backend::DeepSeek) return;
        if (!g_p || value.empty() || value == g_s.modeValue) return;
        if (g_s.backend == Backend::Claude)
        {
            g_s.modeValue = value;
            char rid[48]; snprintf(rid, sizeof(rid), "req_%d_mode", ++g_reqCounter);
            WriteLine("{\"type\":\"control_request\",\"request_id\":" + json::Quote(rid) +
                      ",\"request\":{\"subtype\":\"set_permission_mode\",\"mode\":" + json::Quote(value) + "}}");
        }
        else if (!g_acpSession.empty())
            SetConfig(g_modeId.c_str(), value);
    }

    void SetEffort(const std::string& value)
    {
        if (g_s.backend == Backend::DeepSeek) return;
        if (!g_p || value.empty() || value == g_s.effortValue) return;
        if (g_s.backend == Backend::Claude || g_acpSession.empty() || g_effortId.empty()) return;
        SetConfig(g_effortId.c_str(), value);
    }

    void RefreshHistory()
    {
        if (g_s.backend == Backend::Claude)
        {
            if (g_opt.cwd.empty()) return;
            ScanClaudeHistory(g_opt.cwd);
        }
        else if (g_s.backend == Backend::DeepSeek)
        {
            // DSH sessions are zstd-compressed JSONL; the headless CLI has no
            // list command, so the sidebar starts empty.
            g_s.history.clear();
            g_s.historyRev++;
        }
        else if (g_p && g_s.ready)
            g_idList = Rpc("session/list", "{\"cwd\":" + json::Quote(g_opt.cwd) + "}");
    }

    void DeleteSession(const std::string& id)
    {
        // The open session can't be deleted out from under the running agent.
        if (id.empty() || id == g_s.sessionId) return;
        if (g_s.backend == Backend::DeepSeek)
        {
            for (auto it = g_s.history.begin(); it != g_s.history.end(); ++it)
                if (it->id == id) { g_s.history.erase(it); break; }
            g_s.historyRev++;
            g_s.revision++;
            return;
        }

        // Session ids are UUIDs (Claude) or ses_... (OpenCode); anything else
        // is not one of ours, and never becomes part of a path.
        for (char c : id)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
                return;

        if (g_s.backend == Backend::Claude)
        {
            std::string dir = g_opt.cwd.empty() ? std::string() : ClaudeProjectDir(g_opt.cwd);
            if (dir.empty()) return;
            std::string path = platform::Join(dir, id + ".jsonl");
            std::error_code ec;
            std::filesystem::remove(std::filesystem::path(path), ec);
            if (ec)
            {
                Notice("couldn't delete that chat's transcript", true);
                return;
            }
        }
        else
        {
            // ACP: the agent owns its sessions (verified: OpenCode 2.0.32 answers
            // session/delete {sessionId} with {} and drops it from session/list).
            // The list is re-read when the reply lands, not before: a list
            // request sent alongside could still include the deleted session.
            if (!g_p || !g_s.ready) return;
            g_deleteIds.push_back(Rpc("session/delete", "{\"sessionId\":" + json::Quote(id) + "}"));
        }

        // Drop the row now so it vanishes without waiting for a refresh, and
        // any title it was given.
        for (auto it = g_s.history.begin(); it != g_s.history.end(); ++it)
            if (it->id == id) { g_s.history.erase(it); break; }
        LoadTitles();
        for (auto it = g_titles.begin(); it != g_titles.end(); ++it)
            if (it->first == id) { g_titles.erase(it); SaveTitles(); break; }
        g_s.historyRev++;
        g_s.revision++;
    }

    void RenameSession(const std::string& id, const std::string& title)
    {
        if (id.empty()) return;
        LoadTitles();
        // One line per title: tabs and newlines would break the file.
        std::string clean;
        for (char c : title) clean += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
        while (!clean.empty() && clean.back() == ' ') clean.pop_back();
        while (!clean.empty() && clean[0] == ' ') clean.erase(0, 1);
        if (clean.size() > 200) clean.resize(200);

        for (auto it = g_titles.begin(); it != g_titles.end(); ++it)
            if (it->first == id) { g_titles.erase(it); break; }
        if (!clean.empty()) g_titles.emplace_back(id, clean);
        SaveTitles();

        // Empty = back to the agent's title, which only a re-read brings back.
        if (clean.empty()) RefreshHistory();
        else
            for (auto& h : g_s.history)
                if (h.id == id) h.title = clean;
        g_s.historyRev++;
        g_s.revision++;
    }

    std::string SessionTitle()
    {
        if (!g_s.sessionId.empty())
        {
            if (const std::string* t = RenamedTitle(g_s.sessionId)) return *t;
            for (const auto& h : g_s.history)
                if (h.id == g_s.sessionId && h.title != "(untitled)") return h.title;
        }
        for (const auto& m : g_s.msgs)
            if (m.role == Message::User && !m.text.empty()) return FirstLine(m.text);
        return std::string();
    }

    // Standard base64, no line breaks. Used for inlining image bytes into the
    // Claude / ACP content blocks.
    static std::string Base64(const unsigned char* data, size_t n)
    {
        static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((n + 2) / 3) * 4);
        size_t i = 0;
        for (; i + 2 < n; i += 3)
        {
            unsigned v = (unsigned)data[i] << 16 | (unsigned)data[i + 1] << 8 | (unsigned)data[i + 2];
            out += T[(v >> 18) & 63]; out += T[(v >> 12) & 63];
            out += T[(v >> 6) & 63];  out += T[v & 63];
        }
        if (i < n)
        {
            unsigned v = (unsigned)data[i] << 16 | (i + 1 < n ? (unsigned)data[i + 1] << 8 : 0);
            out += T[(v >> 18) & 63]; out += T[(v >> 12) & 63];
            out += (i + 1 < n) ? T[(v >> 6) & 63] : '=';
            out += '=';
        }
        return out;
    }

    // DeepSeek Harness stores its API key in %USERPROFILE%\.dsh\.credentials.yaml.
    // The headless profile disables the credentials plugin, so the key must be
    // exported into the child environment. An already-set env var wins.
    std::string ReadDshKey()
    {
        if (const char* env = std::getenv("DEEPSEEK_API_KEY"))
            if (*env) return std::string(env);

        std::string path = platform::Join(platform::HomeDir(), ".dsh/.credentials.yaml");
        std::ifstream f(path, std::ios::binary);
        if (!f) return std::string();
        std::string line;
        while (std::getline(f, line))
        {
            size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line.compare(start, 17, "DEEPSEEK_API_KEY:") != 0) continue;
            std::string v = line.substr(start + 17);
            size_t first = v.find_first_not_of(" \t"), last = v.find_last_not_of(" \t\r");
            if (first == std::string::npos) return {};
            v = v.substr(first, last-first+1);
            if (v.front() == '\'') {
                std::string value;
                for (size_t i=1;i<v.size();++i) {
                    if (v[i] != '\'') value += v[i];
                    else if (i+1 < v.size() && v[i+1] == '\'') { value += '\''; ++i; }
                    else return value;
                }
                return {};
            }
            if (v.front() == '"') {
                bool escaped = false;
                for (size_t i=1;i<v.size();++i) {
                    if (!escaped && v[i] == '"') return json::Parse(v.substr(0,i+1)).Str();
                    if (!escaped && v[i] == '\\') escaped=true;
                    else escaped=false;
                }
                return {};
            }
            size_t comment=v.find(" #");
            if (comment != std::string::npos) v.resize(comment);
            while (!v.empty() && (v.back()==' ' || v.back()=='\t')) v.pop_back();
            return v;
        }
        return std::string();
    }

    // One headless turn. `-` reads the task from stdin, avoiding shell quoting.
    void StartDshTurn(const std::string& text)
    {
        g_dshTextBlocks.clear(); g_dshNewStep = true;
        std::string exe;
        if (!FindExe("dsh", exe))
        {
            Notice("dsh not found (install DeepSeek Harness first)", true);
            g_s.busy = false;
            return;
        }

        std::string cmd = platform::QuoteArg(exe) + " --profile headless";
        if (!g_dshPatch.empty()) cmd += " --patch " + platform::QuoteArg(g_dshPatch);
        cmd += " --json --approval-policy never";
        if (!g_s.sessionId.empty()) cmd += " --session-id " + platform::QuoteArg(g_s.sessionId);
        cmd += " -";

        std::string exeArg = exe;
#ifdef _WIN32
        if (exe.size() > 4 && _stricmp(exe.c_str() + exe.size() - 4, ".cmd") == 0)
        {
            // Desktop / npm shims are batch files; CreateProcess needs cmd.exe.
            exeArg = "cmd.exe";
            cmd = "/d /s /c \"" + cmd + "\"";
        }
#endif

        auto p = std::make_shared<Proc>();
        std::vector<std::string> extraEnv;
        std::string key = ReadDshKey();
        if (!key.empty()) extraEnv.push_back("DEEPSEEK_API_KEY=" + key);
        std::string err;
        if (!SpawnProc(exeArg, cmd, g_opt.cwd, p->p, err, extraEnv))
        {
            Notice("couldn't start DeepSeek Harness: " + err, true);
            g_s.busy = false;
            return;
        }
        g_p = p;
        p->stdoutThread = std::thread(Reader, p, false);
        p->stderrThread = std::thread(Reader, p, true);

        bool sent = WriteLine(text);
        platform::CloseWrite(p->p);

        g_s.busy = sent;
        g_s.ready = sent;
        g_s.revision++;
    }

    void Send(const std::string& text) { Send(text, {}); }

    void Send(const std::string& text, const std::vector<Attachment>& atts)
    {
        if (!g_s.ready || g_s.busy || g_stopping) return;
        if (g_s.backend == Backend::DeepSeek && g_p) return;
        if (g_s.backend != Backend::DeepSeek && !g_p) return;
        if (text.empty() && atts.empty()) return;
        if (g_s.backend == Backend::DeepSeek && !atts.empty()) {
            Notice("DeepSeek Harness headless does not support image attachments. No message was sent.", true);
            ++g_s.revision;
            return;
        }

        Message m;
        m.role = Message::User;
        m.text = text;
        m.attachments = atts;
        g_s.msgs.push_back(m);
        g_s.busy = true;
        g_s.revision++;

        if (g_s.backend == Backend::DeepSeek)
        {
            StartDshTurn(text);
            return;
        }

        if (g_s.backend == Backend::Claude)
        {
            // Claude SDK: user message content is either a plain string (old
            // path) or an array of blocks. Switch to the array shape as soon
            // as any attachment is present so images ride alongside the text.
            std::string content;
            if (atts.empty())
            {
                content = json::Quote(text);
            }
            else
            {
                content = "[";
                bool first = true;
                if (!text.empty())
                {
                    content += "{\"type\":\"text\",\"text\":" + json::Quote(text) + "}";
                    first = false;
                }
                for (const auto& a : atts)
                {
                    if (!first) content += ",";
                    first = false;
                    std::string mime = a.mime.empty() ? "image/png" : a.mime;
                    content += "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":" +
                               json::Quote(mime) + ",\"data\":\"" +
                               Base64(a.bytes.data(), a.bytes.size()) + "\"}}";
                }
                content += "]";
            }
            WriteLine("{\"type\":\"user\",\"message\":{\"role\":\"user\",\"content\":" + content +
                      "},\"parent_tool_use_id\":null,\"session_id\":\"default\"}");
        }
        else
        {
            // ACP: prompt is always an array of content blocks. Text first,
            // then one image block per attachment.
            std::string prompt = "[";
            bool first = true;
            if (!text.empty())
            {
                prompt += "{\"type\":\"text\",\"text\":" + json::Quote(text) + "}";
                first = false;
            }
            for (const auto& a : atts)
            {
                if (!first) prompt += ",";
                first = false;
                std::string mime = a.mime.empty() ? "image/png" : a.mime;
                prompt += "{\"type\":\"image\",\"mimeType\":" + json::Quote(mime) +
                          ",\"data\":\"" + Base64(a.bytes.data(), a.bytes.size()) + "\"}";
            }
            prompt += "]";
            g_idPrompt = Rpc("session/prompt", "{\"sessionId\":" + json::Quote(g_acpSession) +
                             ",\"prompt\":" + prompt + "}");
        }
    }

    void Interrupt()
    {
        if (g_s.backend == Backend::DeepSeek)
        {
            if (g_p) platform::Kill(g_p->p);
            EndTurn();
            g_s.ready = !g_p;
            return;
        }
        if (!g_p || !g_s.busy) return;
        if (g_s.backend == Backend::Claude)
        {
            char rid[48]; snprintf(rid, sizeof(rid), "req_%d_interrupt", ++g_reqCounter);
            WriteLine("{\"type\":\"control_request\",\"request_id\":" + json::Quote(rid) +
                      ",\"request\":{\"subtype\":\"interrupt\"}}");
            return;
        }
        // ACP: answer any open permission request as cancelled, then cancel the turn.
        for (auto& msg : g_s.msgs)
            for (auto& b : msg.blocks)
                if (b.perm == Perm::Pending)
                {
                    WriteLine("{\"jsonrpc\":\"2.0\",\"id\":" + b.permId + ",\"result\":{\"outcome\":{\"outcome\":\"cancelled\"}}}");
                    b.perm = Perm::Denied;
                }
        WriteLine("{\"jsonrpc\":\"2.0\",\"method\":\"session/cancel\",\"params\":{\"sessionId\":" + json::Quote(g_acpSession) + "}}");
    }

    void Respond(const std::string& permId, int optionIndex)
    {
        Block* b = FindPerm(permId);
        if (!g_p || !b || b->perm != Perm::Pending) return;
        if (optionIndex < 0 || optionIndex >= (int)b->permOptions.size()) return;
        const PermOption& o = b->permOptions[optionIndex];
        bool allow = o.kind.compare(0, 5, "allow") == 0;

        if (g_s.backend == Backend::Claude)
        {
            std::string resp;
            if (allow)
            {
                std::string input = "{}";
                for (const auto& kv : g_permInputs)
                    if (kv.first == permId) { input.clear(); json::Write(kv.second, input); break; }
                resp = "{\"behavior\":\"allow\",\"updatedInput\":" + input + "}";
            }
            else
                resp = "{\"behavior\":\"deny\",\"message\":\"The user denied this request.\"}";
            WriteLine("{\"type\":\"control_response\",\"response\":{\"subtype\":\"success\",\"request_id\":" +
                      json::Quote(permId) + ",\"response\":" + resp + "}}");
        }
        else
            WriteLine("{\"jsonrpc\":\"2.0\",\"id\":" + permId + ",\"result\":{\"outcome\":{\"outcome\":\"selected\",\"optionId\":" +
                      json::Quote(o.id) + "}}}");

        b->perm = allow ? Perm::Allowed : Perm::Denied;
        if (!allow) b->expanded = false;
        g_s.revision++;
    }

    void Stop(bool preserveSession)
    {
        if (g_stopping) return;
        if (!g_p)
        {
            g_s.running = false;
            g_s.ready = false;
            g_s.busy = false;
            g_s.thinking = false;
            return;
        }
        g_stopping = true;
        g_s.ready = false;
        g_stopTick = NowMs();
        // An ACP agent creates its session the moment the chat opens. If nobody
        // wrote in it, delete it on the way out, so opening the app or pressing
        // New chat doesn't leave an empty "(untitled)" chat behind. stdin closes
        // once the agent answers (Pump), or after 1.5 s.
        if (!preserveSession && UnusedAcpSession() && g_p->p.inW)
        {
            g_dropDone = false;
            g_dropId = Rpc("session/delete", "{\"sessionId\":" + json::Quote(g_acpSession) + "}");
            g_closePending = true;
            return;
        }
        // Both agents exit on stdin EOF; Pump() kills them if they linger.
        platform::CloseWrite(g_p->p);
    }

    void Shutdown() {
        Stop(); Cleanup(); g_s.running = g_s.ready = g_s.busy = false;
        if (!g_dshPatch.empty()) {
            std::error_code ec; std::filesystem::remove(g_dshPatch, ec); g_dshPatch.clear();
        }
    }

    void Pump()
    {
        if (!g_p) return;

        std::deque<std::string> lines;
        std::string errTail;
        bool done;
        {
            std::lock_guard<std::mutex> lock(g_p->m);
            lines.swap(g_p->lines);
            done = g_p->outDone && g_p->errDone;
            errTail = g_p->errTail;
        }
        for (const auto& line : lines)
        {
            size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] != '{') continue;
            json::Value v = json::Parse(line);
            if (!v.IsObject()) continue;
            if (g_s.backend == Backend::Claude) HandleClaude(v);
            else if (g_s.backend == Backend::DeepSeek) HandleDsh(v);
            else HandleAcp(v);
            g_s.revision++;
        }

        if (g_stopping) g_s.ready = false;

        // OpenCode-only: a quota-exhaustion message on stderr sets quotaHit.
        // The UI watches it to offer / auto-trigger an IP rotation + resume.
        if (!g_s.quotaHit && g_s.backend == Backend::OpenCode && ProviderQuotaFailure(errTail))
        {
            g_s.quotaHit = true;
            g_s.revision++;
        }

        // OpenCode writes quota failures to its own log even when the CLI exits
        // quietly. Read only the bytes appended since launch.
        if (!g_s.quotaHit && g_s.backend == Backend::OpenCode && !g_logPath.empty() && ReadQuotaLog())
        {
            g_s.quotaHit = true;
            g_s.revision++;
        }

        if (g_closePending && (g_dropDone || NowMs() - g_stopTick > 1500))
        {
            platform::CloseWrite(g_p->p);
            g_closePending = false;
        }

        if (g_stopping && NowMs() - g_stopTick > 4500)
            platform::Kill(g_p->p);

        if (done && !platform::Alive(g_p->p))
        {
            int code = platform::ExitCode(g_p->p);
            // DeepSeek Harness is one-shot per message: the chat stays open and
            // ready for the next Send() even though this process exited.
            if (g_s.backend == Backend::DeepSeek && !g_stopping)
            {
                g_s.running = true;
                g_s.ready = true;
                g_s.busy = false;
                g_s.thinking = false;
            }
            else
            {
                g_s.running = false;
                g_s.ready = false;
                g_s.busy = false;
                g_s.thinking = false;
            }
            if (!g_stopping && code != 0)
            {
                // The last line on stderr is usually the reason.
                std::string why;
                size_t e = errTail.find_last_not_of("\r\n ");
                if (e != std::string::npos)
                {
                    size_t s = errTail.find_last_of('\n', e);
                    size_t from = (s == std::string::npos) ? 0 : s + 1;
                    why = errTail.substr(from, e - from + 1);
                }
                char buf[64];
                snprintf(buf, sizeof(buf), "%s exited (code %d)", BackendName(g_s.backend), code);
                Notice(why.empty() ? std::string(buf) : std::string(buf) + ": " + why, true);
            }
            g_s.revision++;
            Cleanup();
            g_stopping = false;
        }
    }

    // ------------------------------------------------------- deep reset

    namespace
    {
        // Terminates any surviving opencode-shaped process so the chat db
        // unlocks. Our own child (killed by Stop() + the job's kill-on-close)
        // is already gone by the time this runs.
        void KillOpencodeProcs()
        {
#ifdef _WIN32
            HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap == INVALID_HANDLE_VALUE) return;
            PROCESSENTRY32W pe = { sizeof(pe) };
            if (::Process32FirstW(snap, &pe))
            {
                do
                {
                    if (_wcsicmp(pe.szExeFile, L"opencode.exe")     == 0 ||
                        _wcsicmp(pe.szExeFile, L"OpenCode.exe")     == 0 ||
                        _wcsicmp(pe.szExeFile, L"opencode-cli.exe") == 0)
                    {
                        HANDLE h = ::OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                        if (h) { ::TerminateProcess(h, 1); ::CloseHandle(h); }
                    }
                } while (::Process32NextW(snap, &pe));
            }
            ::CloseHandle(snap);
#else
            std::string out;
            platform::RunCapture("pkill -f 'opencode' 2>/dev/null", out, 5000);
#endif
        }

        bool Here(const std::string& p) { return platform::FileExists(p); }

        bool DeleteTree(const std::string& path)
        {
            std::error_code ec;
            std::filesystem::remove_all(std::filesystem::path(path), ec);
            return !ec;
        }
    }

    bool DeepResetOpencode(std::string& err)
    {
        // 1) close the current session's own agent. No-op if there isn't one.
        Stop();
        long long t0 = NowMs();
        for (; g_p && NowMs() - t0 < 1500; ) { Pump(); SleepMs(10); }

        // 2) terminate any stray opencode processes so the sqlite db can move.
        KillOpencodeProcs();
        SleepMs(300);

        // 3) resolve paths.
        std::string home = platform::HomeDir();
        if (home.empty()) { err = "home folder not found"; return false; }

        std::string dataDir = platform::Join(home, ".local/share/opencode");
        std::string storage = platform::Join(dataDir, "storage");
        std::string auth    = platform::Join(dataDir, "auth.json");
        std::string cache   = platform::Join(home, ".cache/opencode");
        std::string desktop = platform::DesktopDir();

        std::time_t now = std::time(nullptr);
        std::tm lt = {};
#ifdef _WIN32
        localtime_s(&lt, &now);
#else
        localtime_r(&now, &lt);
#endif
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d",
                 lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);

        // Matches opencode2.bat / opencode3.bat so the two archive stores stay
        // compatible: ..._archiviate/<stamp>/{storage,opencode.db*}
        std::string archiveRoot = platform::Join(desktop, "opencode_chats_archiviate");
        std::string target      = platform::Join(archiveRoot, stamp);

        // 4) archive what's there. A missing source is fine.
        bool moved = false;
        auto ensureTarget = [&]() {
            platform::MakeDirs(archiveRoot);
            platform::MakeDirs(target);
        };
        auto movePath = [&](const std::string& src, const std::string& dst) {
            std::error_code ec;
            std::filesystem::rename(std::filesystem::path(src), std::filesystem::path(dst), ec);
            if (ec)
            {
                std::filesystem::copy(std::filesystem::path(src), std::filesystem::path(dst),
                                      std::filesystem::copy_options::recursive |
                                      std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec) std::filesystem::remove_all(std::filesystem::path(src), ec);
            }
            return !ec;
        };
        if (Here(storage))
        {
            ensureTarget();
            if (movePath(storage, platform::Join(target, "storage"))) moved = true;
        }
        for (const char* f : { "opencode.db", "opencode.db-wal", "opencode.db-shm" })
        {
            std::string src = platform::Join(dataDir, f);
            if (!Here(src)) continue;
            ensureTarget();
            if (movePath(src, platform::Join(target, f))) moved = true;
        }
        if (!moved)
        {
            std::error_code ec;
            std::filesystem::remove(std::filesystem::path(target), ec);
        }

        // 5) clear saved tokens and the cache.
        DeleteTree(cache);
        std::error_code ec;
        std::filesystem::remove(std::filesystem::path(auth), ec);

        g_s.quotaHit = false;
        g_s.revision++;
        err.clear();
        return true;
    }
}
