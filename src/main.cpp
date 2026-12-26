#include "app_version.h"
#include "ui/window.h"

#include <shellapi.h>

namespace {
void print(DWORD which, const std::string& s)
{
    DWORD n = 0;
    HANDLE h = GetStdHandle(which);
    if (h && h != INVALID_HANDLE_VALUE)
        WriteFile(h, s.data(), DWORD(s.size()), &n, nullptr);
}

std::atomic<bool> g_cancel{ false };
BOOL WINAPI on_ctrl(DWORD) { g_cancel = true; return TRUE; }

const char kHelp[] =
    "LightTranscribe " APP_VERSION_A "\n\n"
    "LightTranscribe.exe --auto [options] <link, list, file or folder>...\n\n"
    "  --lang <code>      es, en, pt... (default: auto)\n"
    "  --out <folder>     default: Documents\\LightTranscribe\n"
    "  --list <file>      more links or files, one per line\n"
    "  --firefox          use the session of Firefox\n"
    "  --cookies <file>   use a cookies.txt\n"
    "  --model <file>     another whisper.cpp model\n"
    "  --cpu              do not use the graphics card\n"
    "  --download         allow the download of what is missing\n\n"
    "Writes one line of JSON for each video. Exit code: 0 all done, 1 some failed, 2 wrong use, 3 tools missing.\n";

int automatic(const std::vector<std::wstring>& args)
{
    if (!GetStdHandle(STD_OUTPUT_HANDLE))
        AttachConsole(ATTACH_PARENT_PROCESS);
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    Options o;
    std::string lines;
    bool allow = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        const bool value = a == L"--lang" || a == L"--out" || a == L"--list" || a == L"--cookies" || a == L"--model";
        if (value && i + 1 >= args.size()) {
            print(STD_ERROR_HANDLE, kHelp);
            return 2;
        }
        if (a == L"--lang") {
            o.language = utf8(args[++i]);
        } else if (a == L"--out" || a == L"--model") {
            (a == L"--out" ? o.out_dir : o.model) = full_path(args[i + 1]);
            ++i;
        } else if (a == L"--list") {
            std::string s;
            if (!read_file(args[++i], s)) {
                print(STD_ERROR_HANDLE, "The list could not be read.\n");
                return 2;
            }
            lines += (s.compare(0, 3, "\xEF\xBB\xBF") == 0 ? s.substr(3) : s) + "\n";
        } else if (a == L"--cookies") {
            o.session = Session::File;
            o.cookies = full_path(args[++i]);
        } else if (a == L"--firefox") {
            o.session = Session::Firefox;
        } else if (a == L"--cpu") {
            o.cpu = true;
        } else if (a == L"--download") {
            allow = true;
        } else if (a.compare(0, 2, L"--") == 0) {
            print(STD_ERROR_HANDLE, kHelp);
            return 2;
        } else {
            lines += utf8(a) + "\n";
        }
    }
    const std::vector<std::string> jobs = split_jobs(lines);
    if (jobs.empty() || o.language.empty() || o.language.size() > 12) {
        print(STD_ERROR_HANDLE, kHelp);
        return 2;
    }
    const bool web = any_web(jobs);
    const Missing m = missing_tools(o, web);
    if (m.megabytes && !allow) {
        print(STD_ERROR_HANDLE, "Missing: " + utf8(m.names) + " (" + std::to_string(m.megabytes) + " MB). Add --download to get them.\n");
        return 3;
    }
    std::wstring last;
    const Status status = [&](const std::wstring& s, int) {
        if (s != last)
            print(STD_ERROR_HANDLE, utf8(s) + "\n");
        last = s;
    };
    std::wstring error;
    if (!install_tools(o, web, g_cancel, status, error)) {
        print(STD_ERROR_HANDLE, utf8(error) + "\n");
        return 3;
    }
    size_t total = 0, ended = 0, failed = 0;
    Batch b;
    b.status = status;
    b.items = [&](const std::vector<std::string>& l) { total = l.size(); return true; };
    b.begin = [&](size_t) { last.clear(); };
    b.end = [&](size_t, const Result& r) {
        ++ended;
        failed += !r.ok;
        char num[96];
        snprintf(num, sizeof num, ",\"audio_seconds\":%.1f,\"work_seconds\":%.1f", r.data.seconds, r.work_seconds);
        print(STD_OUTPUT_HANDLE, std::string("{\"ok\":") + (r.ok ? "true" : "false") + ",\"skipped\":" + (r.skipped ? "true" : "false") +
                                     ",\"source\":" + json_quote(r.input) + ",\"title\":" + json_quote(r.data.title) +
                                     ",\"language\":" + json_quote(r.data.language) + ",\"markdown\":" + json_quote(utf8(r.md)) +
                                     ",\"srt\":" + json_quote(utf8(r.srt)) + num + ",\"gpu\":" + (r.gpu ? "true" : "false") +
                                     ",\"warning\":" + json_quote(utf8(r.warning)) + ",\"error\":" + json_quote(utf8(r.error)) + "}\n");
    };
    const bool ok = transcribe_all(jobs, o, g_cancel, b, error);
    if (!error.empty())
        print(STD_ERROR_HANDLE, utf8(error) + "\n");
    if (total > 1 && (failed || ended < total))
        print(STD_ERROR_HANDLE, std::to_string(ended - failed) + " done, " + std::to_string(failed) + " failed, " + std::to_string(total - ended) +
                                    " not started. Run it again to process only what is missing.\n");
    return ok && !failed && error.empty() && !g_cancel ? 0 : 1;
}
} // namespace

int WINAPI wWinMain(HINSTANCE app, HINSTANCE, PWSTR, int show)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int n = 0;
    std::vector<std::wstring> args;
    if (PWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n)) {
        args.assign(v + (n ? 1 : 0), v + n);
        LocalFree(v);
    }
    if (!args.empty() && args[0] == L"--auto")
        return automatic(std::vector<std::wstring>(args.begin() + 1, args.end()));
    return run_window(app, show, args);
}
