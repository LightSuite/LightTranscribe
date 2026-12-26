#include "platform/win.h"

static std::wstring quote(const std::wstring& a)
{
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out.push_back(c);
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

// The variables of this program, with the folder of temporary files changed.
static std::wstring environment(const std::wstring& temp)
{
    std::wstring out;
    wchar_t* all = GetEnvironmentStringsW();
    for (const wchar_t* p = all; p && *p; p += wcslen(p) + 1) {
        out += !_wcsnicmp(p, L"TEMP=", 5) ? L"TEMP=" + temp : !_wcsnicmp(p, L"TMP=", 4) ? L"TMP=" + temp : std::wstring(p);
        out.push_back(L'\0');
    }
    if (all)
        FreeEnvironmentStringsW(all);
    out.push_back(L'\0');
    return out;
}

RunResult run(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
              const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& line)
{
    RunResult res;
    std::wstring cmd = quote(exe);
    for (const std::wstring& a : args)
        cmd += L" " + quote(a);
    std::wstring env = environment(cwd);

    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return res;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);

    // The child gets these two handles and no other.
    HANDLE give[2] = { nul, wr };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> mem(size);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(mem.data());
    PROCESS_INFORMATION pi{};
    if (InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size)) {
        if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, give, sizeof give,
                                      nullptr, nullptr))
            res.started = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT |
                                             EXTENDED_STARTUPINFO_PRESENT, &env[0],
                                         cwd.c_str(), &si.StartupInfo, &pi) != 0;
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    CloseHandle(wr);
    CloseHandle(nul);
    if (res.started) {
        AssignProcessToJobObject(job, pi.hProcess); // before its first instruction
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        std::string pending;
        char b[4096];
        bool killed = false;
        for (;;) {
            if (cancel && !killed) {
                TerminateJobObject(job, 1);
                killed = true;
            }
            DWORD ready = 0, n = 0;
            if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &ready, nullptr))
                break;
            if (!ready) {
                if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
                    if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &ready, nullptr) || !ready)
                        break;
                }
                continue;
            }
            if (!ReadFile(rd, b, sizeof b, &n, nullptr) || !n)
                break;
            res.output.append(b, n);
            if (res.output.size() > 128 * 1024)
                res.output.erase(0, res.output.size() - 64 * 1024);
            for (DWORD i = 0; i < n; ++i) {
                if (b[i] != '\n' && b[i] != '\r') {
                    pending.push_back(b[i]);
                } else if (!pending.empty()) {
                    if (line)
                        line(pending);
                    pending.clear();
                }
            }
        }
        if (line && !pending.empty())
            line(pending);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &res.code);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(rd);
    CloseHandle(job);
    return res;
}
