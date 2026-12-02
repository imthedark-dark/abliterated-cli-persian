//
// Cross-platform helpers. See platform.h.
//
#include "platform.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
#include <cerrno>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <objbase.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <signal.h>
#include <limits.h>
#include <pthread.h>
#endif

namespace platform
{
    std::string QuoteArg(const std::string& s)
    {
#ifdef _WIN32
        std::string out = "\"";
        size_t slashes = 0;
        for (char c : s) {
            if (c == '\\') { ++slashes; continue; }
            out.append(slashes * (c == '"' ? 2 : 1), '\\');
            slashes = 0;
            if (c == '"') out += '\\';
            out += c;
        }
        out.append(slashes * 2, '\\');
        return out + '"';
#else
        std::string out = "'";
        for (char c : s) out += c == '\'' ? "'\"'\"'" : std::string(1, c);
        return out + '\'';
#endif
    }
    bool IsWindows()
    {
#ifdef _WIN32
        return true;
#else
        return false;
#endif
    }

    bool IsLinux()
    {
#ifdef __linux__
        return true;
#else
        return false;
#endif
    }

    // ================================================================ paths

    std::string ExePath()
    {
#ifdef _WIN32
        wchar_t buf[MAX_PATH] = {};
        ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
        return Narrow(buf);
#else
        char buf[PATH_MAX] = {};
        ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n > 0) { buf[n] = 0; return std::string(buf); }
        return std::string();
#endif
    }

    std::string ExeDir()
    {
        std::string p = ExePath();
        size_t slash = p.find_last_of("\\/");
        return slash == std::string::npos ? std::string(".") : p.substr(0, slash);
    }

    std::string HomeDir()
    {
#ifdef _WIN32
        wchar_t buf[MAX_PATH] = {};
        if (::GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH)) return Narrow(buf);
        return std::string();
#else
        const char* h = std::getenv("HOME");
        return h ? std::string(h) : std::string();
#endif
    }

    std::string ConfigDir()
    {
#ifdef _WIN32
        wchar_t buf[MAX_PATH] = {};
        if (::GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH))
            return Join(Narrow(buf), "abliterated.cli");
        return Join(HomeDir(), "abliterated.cli");
#else
        const char* x = std::getenv("XDG_CONFIG_HOME");
        std::string base = (x && *x) ? std::string(x) : Join(HomeDir(), ".config");
        return Join(base, "abliterated.cli");
#endif
    }

    std::string DataDir()
    {
#ifdef _WIN32
        wchar_t buf[MAX_PATH] = {};
        if (::GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH))
            return Join(Narrow(buf), "abliterated.cli");
        return Join(HomeDir(), "abliterated.cli");
#else
        const char* x = std::getenv("XDG_DATA_HOME");
        std::string base = (x && *x) ? std::string(x) : Join(HomeDir(), ".local/share");
        return Join(base, "abliterated.cli");
#endif
    }

    std::string DesktopDir()
    {
#ifdef _WIN32
        PWSTR p = nullptr;
        if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p)) && p)
        {
            std::string s = Narrow(p);
            ::CoTaskMemFree(p);
            return s;
        }
        return Join(HomeDir(), "Desktop");
#else
        std::string out;
        if (RunCapture("xdg-user-dir DESKTOP 2>/dev/null", out, 3000) == 0)
        {
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
            if (!out.empty()) return out;
        }
        return Join(HomeDir(), "Desktop");
#endif
    }

    std::string OpencodeBinDir()
    {
#ifdef _WIN32
        const char* la = std::getenv("LOCALAPPDATA");
        std::string base = la ? std::string(la) : Join(HomeDir(), ".local");
        return Join(base, "opencode/bin");
#else
        return Join(HomeDir(), ".local/share/opencode/bin");
#endif
    }

    // ================================================================ utf

    std::string Narrow(const std::wstring& w)
    {
        if (w.empty()) return std::string();
#ifdef _WIN32
        int n = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        std::string s((size_t)n, '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
        return s;
#else
        std::string out;
        for (wchar_t wc : w)
        {
            unsigned cp = (unsigned)wc;
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
            else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        }
        return out;
#endif
    }

    std::wstring Widen(const std::string& s)
    {
        if (s.empty()) return std::wstring();
#ifdef _WIN32
        int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        std::wstring w((size_t)n, L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
        return w;
#else
        std::wstring out;
        size_t i = 0;
        while (i < s.size())
        {
            unsigned char c = (unsigned char)s[i++];
            unsigned cp = c;
            if (c >= 0xF0) { cp = (c & 7u) << 18; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u) << 12; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u) << 6; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u); }
            else if (c >= 0xE0) { cp = (c & 15u) << 12; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u) << 6; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u); }
            else if (c >= 0xC0) { cp = (c & 31u) << 6; if (i < s.size()) cp |= ((unsigned char)s[i++] & 63u); }
            out += (wchar_t)cp;
        }
        return out;
#endif
    }

    // ================================================================ files

    bool FileExists(const std::string& p)
    {
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::path(p), ec);
    }

    bool DirExists(const std::string& p)
    {
        std::error_code ec;
        return std::filesystem::is_directory(std::filesystem::path(p), ec);
    }

    bool MakeDirs(const std::string& p)
    {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(p), ec);
        return !ec;
    }

    std::string Join(const std::string& a, const std::string& b)
    {
        if (a.empty()) return b;
        if (b.empty()) return a;
        char last = a.back();
        if (last == '/' || last == '\\') return a + b;
#ifdef _WIN32
        return a + "\\" + b;
#else
        return a + "/" + b;
#endif
    }

    std::string BaseName(const std::string& p)
    {
        size_t slash = p.find_last_of("\\/");
        return slash == std::string::npos ? p : p.substr(slash + 1);
    }

    // ================================================================ PATH

    bool FindOnPath(const std::string& name, std::string& out)
    {
#ifdef _WIN32
        const wchar_t* exts[] = { L".exe", L".cmd", L".bat" };
        wchar_t buf[MAX_PATH] = {};
        for (const wchar_t* e : exts)
        {
            if (::SearchPathW(nullptr, Widen(name).c_str(), e, MAX_PATH, buf, nullptr))
            {
                out = Narrow(buf);
                return true;
            }
        }
        return false;
#else
        const char* path = std::getenv("PATH");
        if (!path) return false;
        std::string p = path;
        size_t start = 0;
        while (start <= p.size())
        {
            size_t end = p.find(':', start);
            std::string dir = p.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!dir.empty())
            {
                std::string candidate = Join(dir, name);
                if (::access(candidate.c_str(), X_OK) == 0 && !DirExists(candidate))
                {
                    out = candidate;
                    return true;
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return false;
#endif
    }

    // ================================================================ run

    int RunCapture(const std::string& cmd, std::string& out, int timeoutMs)
    {
        out.clear();
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
        HANDLE rd = nullptr, wr = nullptr;
        if (!::CreatePipe(&rd, &wr, &sa, 1 << 16)) return -1;
        ::SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = wr;
        si.hStdError = wr;
        PROCESS_INFORMATION pi = {};
        std::wstring wcmd = Widen(cmd);
        std::vector<wchar_t> buf(wcmd.begin(), wcmd.end()); buf.push_back(0);
        BOOL ok = ::CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
        ::CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE) ::CloseHandle(nul);
        if (!ok) { ::CloseHandle(rd); return -1; }
        ::CloseHandle(pi.hThread);

        char tmp[4096];
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        bool timedOut = false;
        for (;;)
        {
            DWORD available = 0, n = 0;
            if (!::PeekNamedPipe(rd, nullptr, 0, nullptr, &available, nullptr)) break;
            if (available && ::ReadFile(rd, tmp, (DWORD)std::min<size_t>(sizeof(tmp), available), &n, nullptr) && n)
                out.append(tmp, n);
            else if (::WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) break;
            if (std::chrono::steady_clock::now() >= deadline) { timedOut = true; break; }
            if (!available) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ::CloseHandle(rd);
        DWORD code = 1;
        if (timedOut) { ::TerminateProcess(pi.hProcess, 1); ::WaitForSingleObject(pi.hProcess, 1000); }
        else if (::WaitForSingleObject(pi.hProcess, (DWORD)std::max<long long>(0,
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count())) == WAIT_OBJECT_0)
            ::GetExitCodeProcess(pi.hProcess, &code);
        else { ::TerminateProcess(pi.hProcess, 1); timedOut = true; }
        ::CloseHandle(pi.hProcess);
        if (timedOut) return -1;
        return (int)code;
#else
        int fd[2];
        if (::pipe(fd) != 0) return -1;
        ::fcntl(fd[0], F_SETFD, FD_CLOEXEC); ::fcntl(fd[1], F_SETFD, FD_CLOEXEC);
        pid_t pid = ::fork();
        if (pid < 0) { ::close(fd[0]); ::close(fd[1]); return -1; }
        if (pid == 0)
        {
            ::setpgid(0, 0);
            ::dup2(fd[1], 1); ::dup2(fd[1], 2);
            ::close(fd[0]); ::close(fd[1]);
            ::execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
            ::_exit(127);
        }
        ::setpgid(pid, pid);
        ::close(fd[1]);
        ::fcntl(fd[0], F_SETFL, ::fcntl(fd[0], F_GETFL) | O_NONBLOCK);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        char tmp[4096]; int status = 0; bool exited = false;
        for (;;)
        {
            ssize_t n = ::read(fd[0], tmp, sizeof(tmp));
            if (n > 0) out.append(tmp, (size_t)n);
            if (!exited)
            {
                pid_t result = ::waitpid(pid, &status, WNOHANG);
                if (result == pid) exited = true;
                else if (result < 0 && errno != EINTR) { ::close(fd[0]); return -1; }
            }
            if (exited && n <= 0) break;
            if (std::chrono::steady_clock::now() >= deadline)
            {
                ::kill(-pid, SIGKILL); ::kill(pid, SIGKILL);
                if (!exited) while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
                ::close(fd[0]); return -1;
            }
            if (n <= 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ::close(fd[0]);
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
    }

    // ================================================================ http

    bool Download(const std::string& url, const std::string& path, bool bypassProxy,
                  const std::function<void(unsigned long long, unsigned long long)>& cb,
                  std::string& err)
    {
#ifdef _WIN32
        URL_COMPONENTS uc = { sizeof(uc) };
        wchar_t host[256] = {}, urlPath[2048] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = urlPath; uc.dwUrlPathLength = 2048;
        if (!::WinHttpCrackUrl(Widen(url).c_str(), 0, 0, &uc)) { err = "bad URL"; return false; }
        bool https = (uc.nScheme == INTERNET_SCHEME_HTTPS);

        HINTERNET sess = ::WinHttpOpen(L"abliterated.cli/1.0",
            bypassProxy ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!sess) { err = "WinHttpOpen failed"; return false; }
        ::WinHttpSetTimeouts(sess, 30000, 30000, 60000, 300000);

        HINTERNET conn = ::WinHttpConnect(sess, host, uc.nPort, 0);
        if (!conn) { ::WinHttpCloseHandle(sess); err = "connect failed"; return false; }
        HINTERNET req = ::WinHttpOpenRequest(conn, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0);
        if (!req) { ::WinHttpCloseHandle(conn); ::WinHttpCloseHandle(sess); err = "request failed"; return false; }

        bool ok = false;
        if (::WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            ::WinHttpReceiveResponse(req, nullptr))
        {
            DWORD status = 0, sz = sizeof(status);
            ::WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status >= 200 && status < 400)
            {
                unsigned long long total = 0;
                wchar_t lenBuf[64] = {};
                DWORD lenSz = sizeof(lenBuf);
                if (::WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                          lenBuf, &lenSz, WINHTTP_NO_HEADER_INDEX))
                    total = _wcstoui64(lenBuf, nullptr, 10);

                std::ofstream f(path, std::ios::binary);
                if (f)
                {
                    unsigned long long got = 0;
                    unsigned char buf[16 * 1024];
                    DWORD avail = 1;
                    while (avail > 0 && ::WinHttpQueryDataAvailable(req, &avail) && avail > 0)
                    {
                        DWORD read = 0;
                        if (!::WinHttpReadData(req, buf, (DWORD)sizeof(buf), &read) || read == 0) break;
                        f.write((const char*)buf, read);
                        got += read;
                        if (cb) cb(got, total);
                    }
                    f.close();
                    ok = true;
                }
            }
        }
        ::WinHttpCloseHandle(req);
        ::WinHttpCloseHandle(conn);
        ::WinHttpCloseHandle(sess);
        if (!ok) err = "download failed";
        return ok;
#else
        std::string cmd = "curl -L -f -s --max-time 900";
        if (bypassProxy) cmd += " --noproxy \"*\"";
        cmd += " -o \"" + path + "\" \"" + url + "\"";
        std::string out;
        int rc = RunCapture(cmd, out, 900000);
        if (rc != 0) { err = "download failed (curl exit " + std::to_string(rc) + ")"; return false; }
        if (cb) cb(0, 0);
        return true;
#endif
    }

    bool HttpGet(const std::string& url, const std::string& proxy, std::string& body)
    {
        body.clear();
#ifdef _WIN32
        wchar_t proxyW[128] = {};
        if (!proxy.empty())
            swprintf_s(proxyW, L"http=%s;https=%s", Widen(proxy).c_str(), Widen(proxy).c_str());

        HINTERNET sess = ::WinHttpOpen(L"abliterated.cli/1.0",
            proxy.empty() ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
            proxy.empty() ? WINHTTP_NO_PROXY_NAME : proxyW, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!sess) return false;
        ::WinHttpSetTimeouts(sess, 5000, 5000, 5000, 5000);

        URL_COMPONENTS uc = { sizeof(uc) };
        wchar_t host[256] = {}, urlPath[2048] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = urlPath; uc.dwUrlPathLength = 2048;
        if (!::WinHttpCrackUrl(Widen(url).c_str(), 0, 0, &uc)) { ::WinHttpCloseHandle(sess); return false; }
        bool https = (uc.nScheme == INTERNET_SCHEME_HTTPS);

        HINTERNET conn = ::WinHttpConnect(sess, host, uc.nPort, 0);
        if (!conn) { ::WinHttpCloseHandle(sess); return false; }
        HINTERNET req = ::WinHttpOpenRequest(conn, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0);
        bool ok = false;
        if (req &&
            ::WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            ::WinHttpReceiveResponse(req, nullptr))
        {
            char buf[4096];
            DWORD avail = 1;
            while (avail && ::WinHttpQueryDataAvailable(req, &avail) && avail)
            {
                DWORD read = 0;
                if (!::WinHttpReadData(req, buf, (DWORD)sizeof(buf), &read) || read == 0) break;
                body.append(buf, buf + read);
            }
            ok = !body.empty();
        }
        if (req) ::WinHttpCloseHandle(req);
        ::WinHttpCloseHandle(conn);
        ::WinHttpCloseHandle(sess);
        return ok;
#else
        std::string cmd = "curl --fail --silent --show-error --connect-timeout 5 --max-time 10";
        if (!proxy.empty()) cmd += " --noproxy \"\" --proxy \"" + proxy + "\"";
        cmd += " \"" + url + "\"";
        std::string out;
        int rc = RunCapture(cmd, out, 12000);
        if (rc != 0) return false;
        body = out;
        return !body.empty();
#endif
    }

    // ================================================================ ui

    bool PickFolder(std::string& out)
    {
#ifdef _WIN32
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
            return false;
        bool ok = false;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Choose the working folder");
        if (SUCCEEDED(dlg->Show(nullptr)))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)))
            {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                {
                    out = Narrow(path);
                    ::CoTaskMemFree(path);
                    ok = true;
                }
                item->Release();
            }
        }
        dlg->Release();
        return ok;
#else
        std::string cmd = "zenity --file-selection --directory 2>/dev/null";
        std::string res;
        int rc = RunCapture(cmd, res, 120000);
        if (rc != 0 || res.empty())
        {
            cmd = "kdialog --getexistingdirectory 2>/dev/null";
            rc = RunCapture(cmd, res, 120000);
        }
        while (!res.empty() && (res.back() == '\n' || res.back() == '\r')) res.pop_back();
        if (rc != 0 || res.empty()) return false;
        out = res;
        return true;
#endif
    }

    void OpenUrl(const std::string& url)
    {
#ifdef _WIN32
        ::ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
        std::string out;
        RunCapture("xdg-open \"" + url + "\" >/dev/null 2>&1", out, 5000);
#endif
    }

    std::vector<unsigned char> ClipboardImagePng()
    {
        std::vector<unsigned char> out;
#ifdef _WIN32
        if (!::OpenClipboard(nullptr)) return out;
        static const UINT cfPng = ::RegisterClipboardFormatW(L"PNG");
        if (cfPng && ::IsClipboardFormatAvailable(cfPng))
        {
            HGLOBAL hg = (HGLOBAL)::GetClipboardData(cfPng);
            if (hg)
            {
                void* src = ::GlobalLock(hg);
                SIZE_T n = ::GlobalSize(hg);
                if (src && n > 8) out.assign((unsigned char*)src, (unsigned char*)src + n);
                if (src) ::GlobalUnlock(hg);
            }
        }
        if (out.empty() && ::IsClipboardFormatAvailable(CF_BITMAP))
        {
            HBITMAP hbmp = (HBITMAP)::GetClipboardData(CF_BITMAP);
            if (hbmp)
            {
                IWICImagingFactory* factory = nullptr;
                if (SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(&factory))))
                {
                    IWICBitmap* wic = nullptr;
                    if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUsePremultipliedAlpha, &wic)))
                    {
                        IStream* stream = nullptr;
                        if (SUCCEEDED(::CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
                        {
                            IWICBitmapEncoder* enc = nullptr;
                            if (SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                                SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)))
                            {
                                IWICBitmapFrameEncode* frame = nullptr;
                                IPropertyBag2* props = nullptr;
                                if (SUCCEEDED(enc->CreateNewFrame(&frame, &props)))
                                {
                                    frame->Initialize(props);
                                    UINT w = 0, h = 0; wic->GetSize(&w, &h);
                                    frame->SetSize(w, h);
                                    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                                    frame->SetPixelFormat(&pf);
                                    if (SUCCEEDED(frame->WriteSource(wic, nullptr)) &&
                                        SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()))
                                    {
                                        LARGE_INTEGER zero = {};
                                        stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                                        STATSTG st = {};
                                        if (SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)))
                                        {
                                            out.resize((size_t)st.cbSize.QuadPart);
                                            ULONG read = 0;
                                            if (SUCCEEDED(stream->Read(out.data(), (ULONG)out.size(), &read)) && read == out.size())
                                            { /* ok */ }
                                        }
                                    }
                                    if (props) props->Release();
                                    frame->Release();
                                }
                                enc->Release();
                            }
                            stream->Release();
                        }
                        wic->Release();
                    }
                    factory->Release();
                }
            }
        }
        ::CloseClipboard();
#else
        std::string data;
        int rc = RunCapture("wl-paste --type image/png 2>/dev/null", data, 8000);
        if (rc != 0 || data.empty())
            rc = RunCapture("xclip -selection clipboard -t image/png -o 2>/dev/null", data, 8000);
        if (rc == 0 && !data.empty()) out.assign(data.begin(), data.end());
#endif
        return out;
    }

    // ================================================================ process

    bool Spawn(const std::string& exe, const std::string& cmd, const std::string& cwd,
               Process& p, std::string& err,
               const std::vector<std::string>& extraEnv,
               const std::string& pathAppend)
    {
        p = Process();
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
        HANDLE inR = nullptr, outW = nullptr, errW = nullptr;
        if (!::CreatePipe(&inR, (HANDLE*)&p.inW, &sa, 1 << 20) ||
            !::CreatePipe((HANDLE*)&p.outR, &outW, &sa, 1 << 20) ||
            !::CreatePipe((HANDLE*)&p.errR, &errW, &sa, 1 << 16))
        {
            err = "couldn't create pipes";
            return false;
        }
        ::SetHandleInformation((HANDLE)p.inW, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation((HANDLE)p.outR, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation((HANDLE)p.errR, HANDLE_FLAG_INHERIT, 0);

        std::vector<std::wstring> stripKeys = { L"CLAUDECODE" };
        for (const auto& kv : extraEnv)
        {
            size_t eq = kv.find('=');
            if (eq != std::string::npos) stripKeys.push_back(Widen(kv.substr(0, eq)));
        }
        auto startsWithKey = [](const wchar_t* line, const std::wstring& key) -> bool {
            size_t n = key.size();
            if (_wcsnicmp(line, key.c_str(), (int)n) != 0) return false;
            return line[n] == L'=';
        };

        std::wstring env;
        if (wchar_t* block = ::GetEnvironmentStringsW())
        {
            for (wchar_t* e = block; *e; e += wcslen(e) + 1)
            {
                bool strip = false;
                for (const auto& k : stripKeys) if (startsWithKey(e, k)) { strip = true; break; }
                if (strip) continue;
                if (!pathAppend.empty() && _wcsnicmp(e, L"PATH=", 5) == 0)
                {
                    std::wstring pp = e;
                    if (pp.size() > 5 && pp.back() != L';') pp += L';';
                    pp += Widen(pathAppend);
                    env += pp; env += L'\0';
                }
                else { env += e; env += L'\0'; }
            }
            ::FreeEnvironmentStringsW(block);
        }
        for (const auto& kv : extraEnv) { env += Widen(kv); env += L'\0'; }
        env += L'\0';

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inR;
        si.hStdOutput = outW;
        si.hStdError = errW;
        PROCESS_INFORMATION pi = {};
        std::wstring wcmd = Widen(cmd);
        std::vector<wchar_t> cmdBuf(wcmd.begin(), wcmd.end()); cmdBuf.push_back(0);
        BOOL ok = ::CreateProcessW(Widen(exe).c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                                   (void*)env.c_str(), cwd.empty() ? nullptr : Widen(cwd).c_str(), &si, &pi);
        ::CloseHandle(inR);
        ::CloseHandle(outW);
        ::CloseHandle(errW);
        if (!ok)
        {
            ::CloseHandle((HANDLE)p.inW); ::CloseHandle((HANDLE)p.outR); ::CloseHandle((HANDLE)p.errR);
            p = Process();
            char buf[96]; snprintf(buf, sizeof(buf), "couldn't start the agent (error %lu)", ::GetLastError());
            err = buf;
            return false;
        }
        HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (job)
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
            ::AssignProcessToJobObject(job, pi.hProcess);
        }
        ::ResumeThread(pi.hThread);
        ::CloseHandle(pi.hThread);
        p.proc = pi.hProcess;
        p.job = job;
        return true;
#else
        int inPipe[2]{-1,-1}, outPipe[2]{-1,-1}, errPipe[2]{-1,-1};
        if (::pipe2(inPipe, O_CLOEXEC) != 0 || ::pipe2(outPipe, O_CLOEXEC) != 0 || ::pipe2(errPipe, O_CLOEXEC) != 0)
        {
            for (int fd : {inPipe[0], inPipe[1], outPipe[0], outPipe[1], errPipe[0], errPipe[1]})
                if (fd >= 0) ::close(fd);
            err = "couldn't create pipes";
            return false;
        }
        pid_t pid = ::fork();
        if (pid < 0)
        {
            ::close(inPipe[0]); ::close(inPipe[1]);
            ::close(outPipe[0]); ::close(outPipe[1]);
            ::close(errPipe[0]); ::close(errPipe[1]);
            err = "fork failed";
            return false;
        }
        if (pid == 0)
        {
            ::setsid();
            ::dup2(inPipe[0], 0);
            ::dup2(outPipe[1], 1);
            ::dup2(errPipe[1], 2);
            ::close(inPipe[0]); ::close(inPipe[1]);
            ::close(outPipe[0]); ::close(outPipe[1]);
            ::close(errPipe[0]); ::close(errPipe[1]);
            if (!cwd.empty() && ::chdir(cwd.c_str()) != 0) {
                static const char message[] = "couldn't open the working folder\n";
                const auto ignored = ::write(2, message, sizeof(message)-1);
                (void)ignored;
                ::_exit(126);
            }
            for (const auto& kv : extraEnv)
            {
                size_t eq = kv.find('=');
                if (eq != std::string::npos)
                    ::setenv(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str(), 1);
            }
            if (!pathAppend.empty())
            {
                const char* old = ::getenv("PATH");
                std::string p = old ? std::string(old) : std::string();
                if (!p.empty()) p += ':';
                p += pathAppend;
                ::setenv("PATH", p.c_str(), 1);
            }
            ::execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
            ::_exit(127);
        }
        ::close(inPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[1]);
        p.inW = (void*)(intptr_t)inPipe[1];
        p.outR = (void*)(intptr_t)outPipe[0];
        p.errR = (void*)(intptr_t)errPipe[0];
        p.proc = (void*)(intptr_t)pid;
        return true;
#endif
    }

    int ReadSome(Process& p, char* buf, int n, bool isErr)
    {
#ifdef _WIN32
        HANDLE h = (HANDLE)(isErr ? p.errR : p.outR);
        DWORD read = 0;
        if (!h || !::ReadFile(h, buf, (DWORD)n, &read, nullptr)) return 0;
        return (int)read;
#else
        int fd = (int)(intptr_t)(isErr ? p.errR : p.outR);
        if (!p.proc || !(isErr ? p.errR : p.outR)) return 0;
        ssize_t r;
        do { r = ::read(fd, buf, (size_t)n); } while (r < 0 && errno == EINTR);
        return r > 0 ? (int)r : 0;
#endif
    }

    bool WriteAll(Process& p, const char* data, size_t n)
    {
#ifdef _WIN32
        HANDLE h = (HANDLE)p.inW;
        DWORD wrote = 0;
        return h && ::WriteFile(h, data, (DWORD)n, &wrote, nullptr) && wrote == n;
#else
        int fd = (int)(intptr_t)p.inW;
        if (!p.inW) return false;
        // A closed agent pipe must report failure, not terminate the GUI.
        sigset_t blocked, previous, pending;
        sigemptyset(&blocked); sigaddset(&blocked, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &blocked, &previous);
        sigpending(&pending);
        bool wasPending = sigismember(&pending, SIGPIPE);
        size_t off = 0;
        bool ok = true;
        while (off < n)
        {
            ssize_t w = ::write(fd, data + off, n - off);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { ok = false; break; }
            off += (size_t)w;
        }
        if (!wasPending) {
            timespec zero{};
            while (sigtimedwait(&blocked, nullptr, &zero) < 0 && errno == EINTR) {}
        }
        pthread_sigmask(SIG_SETMASK, &previous, nullptr);
        return ok;
#endif
    }

    void CloseWrite(Process& p)
    {
#ifdef _WIN32
        if (p.inW) { ::CloseHandle((HANDLE)p.inW); p.inW = nullptr; }
#else
        if (p.inW) { ::close((int)(intptr_t)p.inW); p.inW = nullptr; }
#endif
    }

    void CloseRead(Process& p, bool isErr)
    {
#ifdef _WIN32
        if (isErr) { if (p.errR) { ::CloseHandle((HANDLE)p.errR); p.errR = nullptr; } }
        else       { if (p.outR) { ::CloseHandle((HANDLE)p.outR); p.outR = nullptr; } }
#else
        if (isErr) { if (p.errR) { ::close((int)(intptr_t)p.errR); p.errR = nullptr; } }
        else       { if (p.outR) { ::close((int)(intptr_t)p.outR); p.outR = nullptr; } }
#endif
    }

    void CloseReads(Process& p)
    {
        CloseRead(p, false);
        CloseRead(p, true);
    }

    void CloseAll(Process& p)
    {
        CloseWrite(p);
        CloseReads(p);
#ifdef _WIN32
        if (p.proc) { ::CloseHandle((HANDLE)p.proc); p.proc = nullptr; }
        if (p.job) { ::CloseHandle((HANDLE)p.job); p.job = nullptr; }
#else
        p.proc = nullptr;
        p.job = nullptr;
#endif
    }

    bool Wait(Process& p, int timeoutMs)
    {
#ifdef _WIN32
        if (!p.proc) return true;
        if (::WaitForSingleObject((HANDLE)p.proc, (DWORD)timeoutMs) == WAIT_OBJECT_0)
        {
            DWORD code = 0;
            ::GetExitCodeProcess((HANDLE)p.proc, &code);
            p.exitCode = (int)code;
            return true;
        }
        return false;
#else
        pid_t pid = (pid_t)(intptr_t)p.proc;
        if (pid <= 0) return true;
        int waited = 0;
        for (;;)
        {
            int status = 0;
            pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid) { p.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 1; return true; }
            if (r < 0) return true;
            if (waited >= timeoutMs) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            waited += 20;
        }
#endif
    }

    void Kill(Process& p)
    {
#ifdef _WIN32
        if (p.job) ::TerminateJobObject((HANDLE)p.job, 1);
        else if (p.proc) ::TerminateProcess((HANDLE)p.proc, 1);
#else
        pid_t pid = (pid_t)(intptr_t)p.proc;
        if (pid > 0) ::kill(-pid, SIGKILL);
#endif
    }

    bool Alive(Process& p)
    {
#ifdef _WIN32
        if (!p.proc) return false;
        if (::WaitForSingleObject((HANDLE)p.proc, 0) == WAIT_TIMEOUT) return true;
        DWORD code = 0;
        ::GetExitCodeProcess((HANDLE)p.proc, &code);
        p.exitCode = (int)code;
        return false;
#else
        pid_t pid = (pid_t)(intptr_t)p.proc;
        if (pid <= 0) return false;
        int status = 0;
        pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) { p.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 1; return false; }
        return r == 0;
#endif
    }

    int ExitCode(Process& p) { return p.exitCode; }
}
