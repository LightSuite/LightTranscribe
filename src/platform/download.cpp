#include "platform/win.h"

#include <bcrypt.h>
#include <winhttp.h>

namespace {
// Asynchronous: it is the only mode of WinHTTP where a call that waits for the network can be left at any moment.
struct Http {
    HINTERNET s = nullptr, c = nullptr, r = nullptr;
    HANDLE answered = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false; // of the last call
    DWORD got = 0;   // bytes in data
    std::vector<char> data = std::vector<char>(256 * 1024);

    ~Http()
    {
        if (r) {
            WinHttpCloseHandle(r);
            WaitForSingleObject(closed, INFINITE); // until then WinHTTP may write here
        }
        for (HINTERNET h : { c, s })
            if (h)
                WinHttpCloseHandle(h);
        for (HANDLE h : { answered, closed })
            if (h)
                CloseHandle(h);
    }
    static void CALLBACK on_status(HINTERNET, DWORD_PTR context, DWORD what, void*, DWORD size)
    {
        Http* h = reinterpret_cast<Http*>(context);
        if (!h)
            return;
        if (what == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            SetEvent(h->closed);
            return;
        }
        if (what == WINHTTP_CALLBACK_STATUS_READ_COMPLETE)
            h->got = size;
        else if (what != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE && what != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE &&
                 what != WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
            return;
        h->ok = what != WINHTTP_CALLBACK_STATUS_REQUEST_ERROR;
        SetEvent(h->answered);
    }
    bool wait(BOOL started, const std::atomic<bool>& cancel)
    {
        while (started && !cancel)
            if (WaitForSingleObject(answered, 50) != WAIT_TIMEOUT)
                return ok;
        return false;
    }
    // The next bytes, in data. At the end there are 0.
    bool read(const std::atomic<bool>& cancel)
    {
        return wait(WinHttpReadData(r, data.data(), DWORD(data.size()), nullptr), cancel);
    }
};

bool open(Http& h, const std::wstring& url, unsigned long long from, DWORD& status, unsigned long long& length,
          const std::atomic<bool>& cancel)
{
    wchar_t host[256];
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwUrlPathLength = DWORD(-1);
    u.dwExtraInfoLength = DWORD(-1);
    if (!h.answered || !h.closed || !WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS)
        return false;
    h.s = WinHttpOpen(L"LightTranscribe", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, WINHTTP_FLAG_ASYNC);
    if (!h.s || WinHttpSetStatusCallback(h.s, Http::on_status, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                         0) == WINHTTP_INVALID_STATUS_CALLBACK)
        return false;
    WinHttpSetTimeouts(h.s, 15000, 15000, 30000, 30000);
    h.c = WinHttpConnect(h.s, host, u.nPort, 0);
    // The default policy never goes from HTTPS to HTTP.
    HINTERNET r = h.c ? WinHttpOpenRequest(h.c, L"GET", u.lpszUrlPath, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&h);
    if (!r || !WinHttpSetOption(r, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context)) {
        if (r)
            WinHttpCloseHandle(r);
        return false;
    }
    h.r = r;
    const std::wstring range = from ? L"Range: bytes=" + std::to_wstring(from) + L"-" : L"";
    if (!h.wait(WinHttpSendRequest(r, from ? range.c_str() : nullptr, from ? DWORD(-1) : 0, nullptr, 0, 0, context), cancel) ||
        !h.wait(WinHttpReceiveResponse(r, nullptr), cancel))
        return false;
    DWORD n = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    wchar_t len[32] = {};
    n = sizeof len;
    length = WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &n, nullptr) ? wcstoull(len, nullptr, 10) : 0;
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
    bool resumed = file_exists(part); // it may be a piece of another version
    for (int attempt = 0; attempt < 5 && !cancel; ++attempt) {
        for (int i = 0; i < 20 * attempt && !cancel; ++i)
            Sleep(50);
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
        if (open(h, url, (unsigned long long)at.QuadPart, status, length, cancel)) {
            if (status == 416) {
                done = true; // nothing is left: the hash decides
            } else if (status == 200 || status == 206) {
                if (status == 200)
                    at.QuadPart = 0;
                SetFilePointerEx(f, at, nullptr, FILE_BEGIN);
                SetEndOfFile(f);
                const unsigned long long all = length ? length + (unsigned long long)at.QuadPart : 0;
                unsigned long long have = (unsigned long long)at.QuadPart;
                DWORD w = 0;
                bool ok = true;
                while ((ok = h.read(cancel)) && h.got) {
                    if (!WriteFile(f, h.data.data(), h.got, &w, nullptr) || w != h.got) {
                        CloseHandle(f);
                        DeleteFileW(part.c_str());
                        error = tr(L"No hay espacio en el disco.", L"The disk is full.");
                        return false;
                    }
                    have += h.got;
                    if (progress && all)
                        progress(int(have * 100 / all));
                }
                done = ok && (!all || have == all);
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
            if (!resumed) // a whole one again would be the same
                return false;
            resumed = false;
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
    DWORD status = 0;
    unsigned long long length = 0;
    bool ok = open(h, url, 0, status, length, cancel) && status == 200;
    while (ok && out.size() < (1 << 20) && (ok = h.read(cancel)) && h.got)
        out.append(h.data.data(), h.got);
    if (!ok)
        error = tr(L"No se pudo descargar. Revisa la conexión.", L"Could not download. Check the connection.");
    return ok && !cancel;
}
