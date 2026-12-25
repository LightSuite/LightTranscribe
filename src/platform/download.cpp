#include "platform/win.h"

#include <bcrypt.h>
#include <winhttp.h>

namespace {
struct Http {
    HINTERNET s = nullptr, c = nullptr, r = nullptr;
    ~Http()
    {
        for (HINTERNET h : { r, c, s })
            if (h)
                WinHttpCloseHandle(h);
    }
};

bool open(Http& h, const std::wstring& url, unsigned long long from, DWORD& status, unsigned long long& length)
{
    wchar_t host[256];
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwUrlPathLength = DWORD(-1);
    u.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS)
        return false;
    h.s = WinHttpOpen(L"LightTranscribe", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!h.s)
        return false;
    WinHttpSetTimeouts(h.s, 15000, 15000, 30000, 30000);
    h.c = WinHttpConnect(h.s, host, u.nPort, 0);
    // The default policy never goes from HTTPS to HTTP.
    h.r = h.c ? WinHttpOpenRequest(h.c, L"GET", u.lpszUrlPath, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    if (!h.r)
        return false;
    const std::wstring range = from ? L"Range: bytes=" + std::to_wstring(from) + L"-" : L"";
    if (!WinHttpSendRequest(h.r, from ? range.c_str() : nullptr, from ? DWORD(-1) : 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(h.r, nullptr))
        return false;
    DWORD n = sizeof status;
    WinHttpQueryHeaders(h.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    wchar_t len[32] = {};
    n = sizeof len;
    length = WinHttpQueryHeaders(h.r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &n, nullptr) ? wcstoull(len, nullptr, 10) : 0;
    return true;
}

bool sha256_file(const std::wstring& path, std::string& hex, const std::atomic<bool>& cancel)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    std::vector<UCHAR> b(1 << 20);
    DWORD n = 0;
    while (ok && !cancel && (ok = ReadFile(f, b.data(), DWORD(b.size()), &n, nullptr) != 0) && n)
        ok = BCryptHashData(h, b.data(), n, 0) >= 0;
    UCHAR d[32];
    ok = ok && !cancel && BCryptFinishHash(h, d, 32, 0) >= 0;
    if (h)
        BCryptDestroyHash(h);
    if (a)
        BCryptCloseAlgorithmProvider(a, 0);
    CloseHandle(f);
    hex.clear();
    for (int i = 0; ok && i < 32; ++i) {
        hex.push_back("0123456789abcdef"[d[i] >> 4]);
        hex.push_back("0123456789abcdef"[d[i] & 15]);
    }
    return ok;
}
} // namespace

bool download(const std::wstring& url, const std::wstring& dest, const std::string& sha256,
              const std::atomic<bool>& cancel, const Progress& progress, std::wstring& error)
{
    const std::wstring part = dest + L".part";
    error = tr(L"No se pudo descargar. Revisa la conexión.", L"Could not download. Check the connection.");
    for (int attempt = 0; attempt < 5 && !cancel; ++attempt) {
        if (attempt)
            Sleep(1000 * attempt);
        HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            error = tr(L"No se puede escribir en la carpeta de la aplicación.", L"Cannot write in the folder of the program.");
            return false;
        }
        LARGE_INTEGER at{};
        GetFileSizeEx(f, &at);
        Http h;
        DWORD status = 0;
        unsigned long long length = 0;
        bool done = false;
        if (open(h, url, (unsigned long long)at.QuadPart, status, length)) {
            if (status == 416) {
                done = true; // nothing is left: the hash decides
            } else if (status == 200 || status == 206) {
                if (status == 200)
                    at.QuadPart = 0;
                SetFilePointerEx(f, at, nullptr, FILE_BEGIN);
                SetEndOfFile(f);
                const unsigned long long all = length ? length + (unsigned long long)at.QuadPart : 0;
                unsigned long long have = (unsigned long long)at.QuadPart;
                std::vector<char> b(256 * 1024);
                DWORD n = 0, w = 0;
                bool ok = true;
                while (!cancel && (ok = WinHttpReadData(h.r, b.data(), DWORD(b.size()), &n) != 0) && n) {
                    if (!WriteFile(f, b.data(), n, &w, nullptr) || w != n) {
                        CloseHandle(f);
                        DeleteFileW(part.c_str());
                        error = tr(L"No hay espacio en el disco.", L"The disk is full.");
                        return false;
                    }
                    have += n;
                    if (progress && all)
                        progress(int(have * 100 / all));
                }
                done = ok && !cancel && (!all || have == all);
            }
        }
        CloseHandle(f);
        if (!done)
            continue;
        std::string hex;
        if (sha256_file(part, hex, cancel) && hex == sha256) {
            if (MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                error.clear();
                return true;
            }
            error = tr(L"No se pudo reemplazar un archivo en uso.", L"Could not replace a file in use.");
            return false;
        }
        if (!cancel) {
            DeleteFileW(part.c_str());
            error = tr(L"La descarga no coincide con su SHA-256 y se descartó.",
                       L"The download does not match its SHA-256 and was discarded.");
        }
    }
    if (cancel)
        error = tr(L"Cancelado.", L"Cancelled.");
    return false;
}

bool download_text(const std::wstring& url, std::string& out, const std::atomic<bool>& cancel, std::wstring& error)
{
    out.clear();
    Http h;
    DWORD status = 0, n = 0;
    unsigned long long length = 0;
    char b[8192];
    bool ok = open(h, url, 0, status, length) && status == 200;
    while (ok && !cancel && out.size() < (1 << 20) && (ok = WinHttpReadData(h.r, b, sizeof b, &n) != 0) && n)
        out.append(b, n);
    if (!ok)
        error = tr(L"No se pudo descargar. Revisa la conexión.", L"Could not download. Check the connection.");
    return ok && !cancel;
}
