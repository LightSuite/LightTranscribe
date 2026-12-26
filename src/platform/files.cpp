#include "platform/win.h"

#include <shlobj.h>

std::wstring wide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    if (n)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

std::string utf8(const std::wstring& w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

bool is_spanish()
{
    // Many people with the regional format of a Spanish country keep Windows in English.
    static const bool yes = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH ||
                            PRIMARYLANGID(LANGIDFROMLCID(GetUserDefaultLCID())) == LANG_SPANISH;
    return yes;
}

std::wstring full_path(const std::wstring& path)
{
    std::wstring s(32768, L'\0');
    const DWORD n = GetFullPathNameW(path.c_str(), DWORD(s.size()), &s[0], nullptr);
    if (!n || n >= s.size())
        return path;
    s.resize(n);
    return s;
}

static std::wstring known(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)))
        out = std::wstring(p) + L"\\LightTranscribe";
    CoTaskMemFree(p);
    return out;
}
std::wstring data_dir() { return known(FOLDERID_LocalAppData); }
std::wstring documents_dir() { return known(FOLDERID_Documents); }

bool make_dirs(const std::wstring& path)
{
    if (path.empty())
        return false;
    const int r = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    return r == ERROR_SUCCESS || dir_exists(path);
}
bool file_exists(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool dir_exists(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

void remove_tree(const std::wstring& dir)
{
    if (dir.size() < 4)
        return;
    WIN32_FIND_DATAW d;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &d);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = d.cFileName;
            if (n == L"." || n == L"..")
                continue;
            const std::wstring p = dir + L"\\" + n;
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                if (d.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            } else if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                RemoveDirectoryW(p.c_str());
            } else {
                remove_tree(p);
            }
        } while (FindNextFileW(f, &d));
        FindClose(f);
    }
    RemoveDirectoryW(dir.c_str());
}

static std::vector<std::wstring> list(const std::wstring& dir, bool dirs)
{
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW d;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &d);
    if (f == INVALID_HANDLE_VALUE)
        return out;
    do {
        const std::wstring n = d.cFileName;
        if (((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == dirs && n != L"." && n != L"..")
            out.push_back(n);
    } while (FindNextFileW(f, &d));
    FindClose(f);
    return out;
}

std::vector<std::wstring> list_files(const std::wstring& dir) { return list(dir, false); }
std::vector<std::wstring> list_dirs(const std::wstring& dir) { return list(dir, true); }

bool read_file(const std::wstring& path, std::string& out)
{
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    char b[65536];
    DWORD n = 0;
    bool ok = true;
    while ((ok = ReadFile(h, b, sizeof b, &n, nullptr) != 0) && n)
        out.append(b, n);
    CloseHandle(h);
    return ok;
}

bool write_new_file(const std::wstring& path, const std::string& data)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD n = 0;
    const bool ok = WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size();
    CloseHandle(h);
    if (!ok)
        DeleteFileW(path.c_str());
    return ok;
}

bool append_file(const std::wstring& path, const std::string& data)
{
    // Another copy of the program may be writing: wait for it.
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 50 && h == INVALID_HANDLE_VALUE; ++i) {
        h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            Sleep(100);
    }
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    DWORD n = 0;
    bool ok = GetFileSizeEx(h, &size) && SetFilePointerEx(h, size, nullptr, FILE_BEGIN) &&
              WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size();
    if (!ok && SetFilePointerEx(h, size, nullptr, FILE_BEGIN)) // never leave half a line
        SetEndOfFile(h);
    CloseHandle(h);
    return ok;
}

double file_age_hours(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d))
        return 1e9;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    auto v = [](FILETIME t) { return (long long)(((unsigned long long)t.dwHighDateTime << 32) | t.dwLowDateTime); };
    return double(v(now) - v(d.ftLastWriteTime)) / 36e9;
}

std::wstring find_in_path(const wchar_t* exe)
{
    std::wstring path(32768, L'\0');
    path.resize(GetEnvironmentVariableW(L"PATH", &path[0], DWORD(path.size())));
    size_t pos = 0;
    while (pos < path.size()) {
        size_t end = path.find(L';', pos);
        if (end == std::wstring::npos)
            end = path.size();
        std::wstring d = path.substr(pos, end - pos);
        pos = end + 1;
        if (d.size() > 2 && d[0] == L'"')
            d = d.substr(1, d.size() - 2);
        if (d.size() > 2 && (d[1] == L':' || d[0] == L'\\') && file_exists(d + L"\\" + exe))
            return d + L"\\" + exe;
    }
    return std::wstring();
}
